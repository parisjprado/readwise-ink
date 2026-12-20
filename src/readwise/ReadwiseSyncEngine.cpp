#include "ReadwiseSyncEngine.h"

#include <Epub.h>
#include <HalStorage.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include "ClippingStore.h"
#include "ReadwiseClient.h"
#include "ReadwiseCredentialStore.h"
#include "ReadwiseProgressPolicy.h"
#include "ReadwiseSessionQueue.h"

namespace readwise {
namespace {

struct SleepBookContext {
  std::string path;
  CrossPointPosition position{};
  float progress = 0.0f;
  std::string title;
  std::string author;
  std::string isbn;
  BookSidecar sidecar;
  bool prepared = false;
  bool sidecarLoaded = false;
  bool movedChecked = false;
  bool moved = false;
};

std::optional<SleepBookContext> sleepContext;

// True when the book's position differs from the one stored at its last sync, so a book
// that was only opened costs no network time. Cached on the SleepBookContext sidecar.
bool sleepBookHasProgress() {
  if (!sleepContext) return false;
  if (!sleepContext->movedChecked) {
    if (!sleepContext->sidecarLoaded) {
      loadBookSidecar(sleepContext->path, sleepContext->sidecar);
      sleepContext->sidecarLoaded = true;
    }
    sleepContext->moved = localProgressMoved(sleepContext->progress, sleepContext->sidecar.syncedLocalProgress);
    sleepContext->movedChecked = true;
  }
  return sleepContext->moved;
}

// Stores the positions both sides now agree on so the next sync can tell who moved.
void recordSyncedProgress(const std::string& bookPath, BookSidecar& sidecar, const float local, const float remote) {
  sidecar.syncedLocalProgress = local;
  sidecar.remoteProgress = remote;
  if (!bookPath.empty()) saveBookSidecar(bookPath, sidecar);
}

enum class PushResult : uint8_t { Sent, NotApplicable, Failed };

// Reader is the only place Readwise accepts a position write. Books without a Reader
// document carry their position through uploaded sessions instead.
PushResult pushLocalProgress(ReadwiseClient& client, const BookSidecar& sidecar, const float local) {
  if (sidecar.readerDocId.empty()) return PushResult::NotApplicable;
  return client.updateReaderProgress(sidecar.readerDocId, local) ? PushResult::Sent : PushResult::Failed;
}

// Since Books progress can only rise via sessions while Reader accepts direct position
// writes, keep the higher of the post-push Reader position and Readwise Books' peak.
float postPushRemoteBaseline(const bool pushedToReader, const float local, const float readerProg,
                             const float booksProg, const float lastSessionEnd) {
  const float afterReader = pushedToReader ? local : readerProg;
  const float afterBooks = std::max(booksProg, lastSessionEnd);
  return std::max(afterReader, afterBooks);
}

// Ensures a book has a Readwise Books numeric book_id, updating its sidecar
// and cross-referencing cached cloud library entries when available.
int64_t resolveBookId(ReadwiseClient& client, const std::string& bookPath, const std::string& title,
                      const std::string& author, const std::string& isbn, BookSidecar& sidecar,
                      const char* desiredStatus) {
  if (sidecar.bookId > 0) return sidecar.bookId;

  // Check if cloud library cache already linked this local path or title.
  if (!bookPath.empty()) {
    std::vector<CloudBook> cached;
    if (loadCloudLibraryCache(cached)) {
      for (const auto& cb : cached) {
        if ((!cb.localPath.empty() && cb.localPath == bookPath) ||
            (!sidecar.readerDocId.empty() && cb.readerDocId == sidecar.readerDocId)) {
          if (cb.bookId > 0) sidecar.bookId = cb.bookId;
          if (sidecar.readerDocId.empty() && !cb.readerDocId.empty()) sidecar.readerDocId = cb.readerDocId;
          if (sidecar.wordCount <= 0 && cb.wordCount > 0) sidecar.wordCount = cb.wordCount;
          break;
        }
      }
    }
  }

  if (sidecar.bookId <= 0) {
    const std::string effectiveTitle = !title.empty() ? title : sidecar.title;
    const std::string effectiveAuthor = !author.empty() ? author : sidecar.author;
    const std::string effectiveIsbn = !isbn.empty() ? isbn : sidecar.isbn;
    int64_t resolvedId = 0;
    if (client.ensureBook(effectiveTitle, effectiveAuthor, effectiveIsbn, desiredStatus, resolvedId) &&
        resolvedId > 0) {
      sidecar.bookId = resolvedId;
      if (sidecar.title.empty()) sidecar.title = effectiveTitle;
      if (sidecar.author.empty()) sidecar.author = effectiveAuthor;
      if (sidecar.isbn.empty()) sidecar.isbn = effectiveIsbn;
    }
  }

  if (sidecar.bookId > 0 && !bookPath.empty()) {
    saveBookSidecar(bookPath, sidecar);
  }
  return sidecar.bookId;
}

void prepareSessionTimings(std::vector<QueuedSession>& pending) {
  const int64_t now = trustedtime::trustedNow();
  // Anchor multiple offline sessions sequentially backward from `now` so
  // their [started_at, ended_at] windows never overlap in a single batch.
  int64_t offlineAnchorEnd = now;
  for (size_t i = pending.size(); i-- > 0;) {
    auto& s = pending[i];
    if ((s.startedAt <= 0 || s.endedAt <= 0) && offlineAnchorEnd > 1700000000) {
      const uint32_t totalSpan = std::max<uint32_t>(s.activeSeconds + s.pausedSeconds, 10);
      s.endedAt = offlineAnchorEnd;
      s.startedAt = offlineAnchorEnd - static_cast<int64_t>(totalSpan);
      offlineAnchorEnd = s.startedAt - 60;
    }
  }

  // Guarantee ended_at > started_at and valid paused_seconds <= (ended - started - 1).
  for (auto& s : pending) {
    if (s.startedAt > 0) {
      if (s.endedAt <= s.startedAt) {
        s.endedAt = s.startedAt + std::max<int64_t>(s.activeSeconds, 10);
      }
      const int64_t span = s.endedAt - s.startedAt;
      if (static_cast<int64_t>(s.pausedSeconds) >= span) {
        s.pausedSeconds = span > 1 ? static_cast<uint32_t>(span - 1) : 0;
      }
    }
  }
}

bool sessionReadyToPost(const QueuedSession& s, const size_t pendingIdx) {
  if (s.bookId > 0 && s.startedAt > 1577836800 && s.endedAt > s.startedAt) {
    return true;
  }
  LOG_INF("RW", "Deferring session[%u]: book_id=%lld started=%lld", static_cast<unsigned>(pendingIdx),
          static_cast<long long>(s.bookId), static_cast<long long>(s.startedAt));
  return false;
}

// Uploads queued reading sessions only for `targetPath` in batches of up to 10.
// Drops stray zero-progress entries (endProgressBp <= startProgressBp) along the way.
bool uploadSessionsForBook(ReadwiseClient& client, const std::string& targetPath, BookSidecar& sidecar,
                           int& uploadedCount, float& lastSessionEndOut) {
  uploadedCount = 0;
  lastSessionEndOut = -1.0f;
  if (targetPath.empty()) return true;

  std::vector<QueuedSession> pending;
  if (!loadPendingSessions(pending, 50)) return false;
  if (pending.empty()) return true;

  prepareSessionTimings(pending);

  std::vector<size_t> completedIndices;
  std::vector<size_t> targetIndices;
  completedIndices.reserve(pending.size());
  targetIndices.reserve(pending.size());
  bool anyFailed = false;

  for (size_t i = 0; i < pending.size(); ++i) {
    auto& s = pending[i];
    if (s.endProgressBp <= s.startProgressBp) {
      completedIndices.push_back(i);
      continue;
    }
    if (s.bookPath != targetPath) continue;

    if (s.bookId <= 0 && sidecar.bookId > 0) s.bookId = sidecar.bookId;
    if (s.readerDocId.empty() && !sidecar.readerDocId.empty()) s.readerDocId = sidecar.readerDocId;
    if (s.bookId <= 0) {
      const char* shelf = s.endProgressBp >= 9950 ? "finished" : "currently_reading";
      s.bookId = resolveBookId(client, s.bookPath, s.title, s.author, s.isbn, sidecar, shelf);
      if (s.readerDocId.empty()) s.readerDocId = sidecar.readerDocId;
    }

    if (sessionReadyToPost(s, i)) {
      targetIndices.push_back(i);
    } else {
      anyFailed = true;
    }
  }

  int64_t finishedBookId = 0;
  int64_t finishedEndedAt = 0;
  size_t cursor = 0;
  while (cursor < targetIndices.size()) {
    const size_t batchCap = std::min<size_t>(10, targetIndices.size() - cursor);
    std::vector<QueuedSession> batch;
    std::vector<size_t> batchIndices;
    batch.reserve(batchCap);
    batchIndices.reserve(batchCap);
    while (cursor < targetIndices.size() && batch.size() < 10) {
      const size_t idx = targetIndices[cursor++];
      batch.push_back(pending[idx]);
      batchIndices.push_back(idx);
    }

    std::vector<bool> accepted;
    if (!client.postSessions(batch, accepted)) {
      anyFailed = true;
      break;
    }

    for (size_t i = 0; i < batch.size() && i < accepted.size(); ++i) {
      if (accepted[i]) {
        completedIndices.push_back(batchIndices[i]);
        ++uploadedCount;
        lastSessionEndOut =
            std::max(lastSessionEndOut, static_cast<float>(batch[i].endProgressBp) / 10000.0f);
        if (batch[i].endProgressBp >= 9950 && batch[i].endedAt > finishedEndedAt) {
          finishedBookId = batch[i].bookId;
          finishedEndedAt = batch[i].endedAt;
        }
      } else {
        anyFailed = true;
      }
    }
  }

  if (finishedBookId > 0) {
    client.updateBookStatus(finishedBookId, "finished", formatIso8601Utc(finishedEndedAt));
  }
  if (!completedIndices.empty()) {
    markSessionsUploaded(completedIndices);
  }
  return !anyFailed;
}

// Uploads queued reading sessions for books other than `skipPath`. Before posting a
// book's sessions, fetches its Readwise position: if Readwise is already ahead,
// drops the stale queued sessions instead of rolling Readwise backward.
bool uploadRemainingQueuedSessions(ReadwiseClient& client, const std::string& skipPath, int& uploadedCount) {
  uploadedCount = 0;
  std::vector<QueuedSession> pending;
  if (!loadPendingSessions(pending, 50)) return false;
  if (pending.empty()) return true;

  prepareSessionTimings(pending);

  struct BookGroup {
    std::string key;
    std::string bookPath;
    int64_t bookId = 0;
    std::string readerDocId;
    int32_t wordCount = 0;
    float prevSyncedLocal = -1.0f;
    float prevRemoteProgress = -1.0f;
    std::vector<size_t> indices;
    float finalEnd = 0.0f;
    float maxSessionEnd = -1.0f;
    int64_t finishedAt = 0;
    float readerProg = -1.0f;
    float booksProg = -1.0f;
    bool wordCountDirty = false;
    bool eligible = false;
    bool allAccepted = true;
  };

  std::vector<size_t> completedIndices;
  std::vector<BookGroup> groups;
  completedIndices.reserve(pending.size());
  groups.reserve(std::min<size_t>(pending.size(), 16));
  bool anyFailed = false;

  for (size_t i = 0; i < pending.size(); ++i) {
    const auto& s = pending[i];
    if (s.endProgressBp <= s.startProgressBp) {
      completedIndices.push_back(i);
      continue;
    }
    if (!skipPath.empty() && s.bookPath == skipPath) continue;

    const std::string key = !s.bookPath.empty() ? s.bookPath : "#" + std::to_string(s.bookId);
    size_t gIdx = groups.size();
    for (size_t j = 0; j < groups.size(); ++j) {
      if (groups[j].key == key) {
        gIdx = j;
        break;
      }
    }
    if (gIdx == groups.size()) {
      BookGroup g;
      g.key = key;
      g.bookPath = s.bookPath;
      g.indices.reserve(4);
      if (!g.bookPath.empty()) {
        BookSidecar sc;
        if (loadBookSidecar(g.bookPath, sc)) {
          g.bookId = sc.bookId;
          g.readerDocId = std::move(sc.readerDocId);
          g.wordCount = sc.wordCount;
          g.prevSyncedLocal = sc.syncedLocalProgress;
          g.prevRemoteProgress = sc.remoteProgress;
        }
      }
      groups.push_back(std::move(g));
    }
    BookGroup& grp = groups[gIdx];
    if (grp.bookId <= 0 && s.bookId > 0) grp.bookId = s.bookId;
    if (grp.readerDocId.empty() && !s.readerDocId.empty()) grp.readerDocId = s.readerDocId;
    grp.indices.push_back(i);
    const float endFrac = static_cast<float>(s.endProgressBp) / 10000.0f;
    grp.finalEnd = endFrac;
    grp.maxSessionEnd = std::max(grp.maxSessionEnd, endFrac);
    if (s.endProgressBp >= 9950 && s.endedAt > grp.finishedAt) {
      grp.finishedAt = s.endedAt;
    }
  }

  std::vector<std::pair<size_t, size_t>> sendQueue;
  sendQueue.reserve(pending.size());
  for (size_t gIdx = 0; gIdx < groups.size(); ++gIdx) {
    BookGroup& g = groups[gIdx];
    const QueuedSession& first = pending[g.indices.front()];
    if (g.bookId <= 0) {
      BookSidecar sc;
      if (!g.bookPath.empty()) loadBookSidecar(g.bookPath, sc);
      if (sc.bookId <= 0 && g.bookId > 0) sc.bookId = g.bookId;
      if (sc.readerDocId.empty() && !g.readerDocId.empty()) sc.readerDocId = g.readerDocId;
      const char* shelf = g.finalEnd >= 0.995f ? "finished" : "currently_reading";
      g.bookId = resolveBookId(client, g.bookPath, first.title, first.author, first.isbn, sc, shelf);
      if (g.readerDocId.empty()) g.readerDocId = std::move(sc.readerDocId);
      if (g.wordCount <= 0 && sc.wordCount > 0) g.wordCount = sc.wordCount;
    }
    for (const size_t idx : g.indices) {
      if (pending[idx].bookId <= 0) pending[idx].bookId = g.bookId;
      if (pending[idx].readerDocId.empty()) pending[idx].readerDocId = g.readerDocId;
    }
    if (g.bookId <= 0) {
      anyFailed = true;
      if (WiFi.status() != WL_CONNECTED || !client.ready()) break;
      continue;
    }

    float remoteProg = -1.0f;
    int32_t wordCount = 0;
    if (!client.getRemoteProgress(g.readerDocId, g.bookId, remoteProg, &wordCount, &g.readerProg, &g.booksProg)) {
      anyFailed = true;
      break;
    }
    if (wordCount > 0 && wordCount != g.wordCount) {
      g.wordCount = wordCount;
      g.wordCountDirty = true;
    }

    if (decideProgress(g.finalEnd, remoteProg, g.prevSyncedLocal, g.prevRemoteProgress) == ProgressAction::Pull) {
      LOG_INF("RW", "Skipping %u stale session(s) for %s: Readwise is ahead (%.3f vs %.3f)",
              static_cast<unsigned>(g.indices.size()), first.title.c_str(), remoteProg, g.finalEnd);
      completedIndices.insert(completedIndices.end(), g.indices.begin(), g.indices.end());
      if (g.wordCountDirty && !g.bookPath.empty()) {
        BookSidecar sc;
        loadBookSidecar(g.bookPath, sc);
        sc.wordCount = g.wordCount;
        saveBookSidecar(g.bookPath, sc);
      }
      continue;
    }

    g.eligible = true;
    for (const size_t idx : g.indices) {
      if (sessionReadyToPost(pending[idx], idx)) {
        sendQueue.push_back({gIdx, idx});
      } else {
        g.allAccepted = false;
        anyFailed = true;
      }
    }
  }

  size_t cursor = 0;
  while (cursor < sendQueue.size()) {
    const size_t batchCap = std::min<size_t>(10, sendQueue.size() - cursor);
    std::vector<QueuedSession> batch;
    std::vector<std::pair<size_t, size_t>> batchMeta;
    batch.reserve(batchCap);
    batchMeta.reserve(batchCap);
    while (cursor < sendQueue.size() && batch.size() < 10) {
      const auto pair = sendQueue[cursor++];
      batch.push_back(pending[pair.second]);
      batchMeta.push_back(pair);
    }

    std::vector<bool> accepted;
    if (!client.postSessions(batch, accepted)) {
      for (const auto& pair : batchMeta) {
        groups[pair.first].allAccepted = false;
      }
      anyFailed = true;
      break;
    }

    for (size_t i = 0; i < batch.size() && i < accepted.size(); ++i) {
      if (accepted[i]) {
        completedIndices.push_back(batchMeta[i].second);
        ++uploadedCount;
      } else {
        groups[batchMeta[i].first].allAccepted = false;
        anyFailed = true;
      }
    }
  }

  const int64_t now = trustedtime::trustedNow();
  bool transportOk = (WiFi.status() == WL_CONNECTED && client.ready());
  for (auto& g : groups) {
    if (!g.eligible || !g.allAccepted) continue;
    bool pushedReader = false;
    if (transportOk && !g.readerDocId.empty()) {
      pushedReader = client.updateReaderProgress(g.readerDocId, g.finalEnd);
      if (!pushedReader) {
        anyFailed = true;
        if (WiFi.status() != WL_CONNECTED || !client.ready()) transportOk = false;
      }
    } else if (!transportOk && !g.readerDocId.empty()) {
      anyFailed = true;
    }
    if (transportOk && g.finishedAt > 0 && g.bookId > 0) {
      if (!client.updateBookStatus(g.bookId, "finished", formatIso8601Utc(g.finishedAt))) {
        if (WiFi.status() != WL_CONNECTED || !client.ready()) transportOk = false;
      }
    }
    if (!g.bookPath.empty()) {
      BookSidecar sc;
      loadBookSidecar(g.bookPath, sc);
      if (sc.bookId <= 0 && g.bookId > 0) sc.bookId = g.bookId;
      if (sc.readerDocId.empty() && !g.readerDocId.empty()) sc.readerDocId = g.readerDocId;
      if (g.wordCount > 0) sc.wordCount = g.wordCount;
      const float afterRemote =
          postPushRemoteBaseline(pushedReader, g.finalEnd, g.readerProg, g.booksProg, g.maxSessionEnd);
      if (now > 0) sc.lastSyncedAt = now;
      recordSyncedProgress(g.bookPath, sc, g.finalEnd, afterRemote);
    }
  }

  if (!completedIndices.empty()) {
    markSessionsUploaded(completedIndices);
  }
  return !anyFailed;
}

// Uploads any un-synced clippings for bookPath to Readwise (Reader v3 -> Highlights v2).
bool uploadBookHighlights(ReadwiseClient& client, const std::string& bookPath, const std::string& title,
                          const std::string& author, const std::string& readerDocId, int& uploadedCount) {
  uploadedCount = 0;
  if (!READWISE_STORE.getSyncHighlights() || bookPath.empty()) return true;

  if (!CLIPPINGS.loadForBook(bookPath, title, author, "epub")) {
    return true;  // No clippings file is not an error.
  }
  if (!CLIPPINGS.hasClippings()) {
    CLIPPINGS.unload();
    return true;
  }

  bool anyPending = false;
  bool allOk = true;
  const size_t count = CLIPPINGS.clippingCount();
  for (size_t i = 0; i < count; ++i) {
    const Clipping* c = CLIPPINGS.clippingAt(i);
    if (!c || !c->pendingUpload) continue;
    anyPending = true;
    std::string text;
    if (!CLIPPINGS.readClippingText(*c, text) || text.empty()) continue;

    const std::string isoTime = c->timestamp > 1577836800 ? formatIso8601Utc(static_cast<int64_t>(c->timestamp)) : "";
    const int loc = static_cast<int>(c->spineIndex) * 1000 + static_cast<int>(c->startPage) + 1;
    if (client.uploadHighlight(readerDocId, title, author, text, "", loc, isoTime)) {
      ++uploadedCount;
    } else {
      allOk = false;
      break;
    }
  }

  if (anyPending && allOk) {
    CLIPPINGS.finishUploads();
  }
  CLIPPINGS.unload();
  return allOk;
}

// Uploads pending highlights recorded for any book edited offline.
bool uploadAllPendingHighlights(ReadwiseClient& client, const std::string& skipPath, const bool skipSucceeded,
                                int& totalUploaded) {
  if (!READWISE_STORE.getSyncHighlights() || !hasPendingHighlightBooks()) return true;
  std::vector<std::string> paths;
  if (!loadPendingHighlightBooks(paths)) return false;
  if (paths.empty()) return true;

  std::vector<std::string> donePaths;
  bool allOk = true;
  for (const auto& path : paths) {
    if (path == skipPath) {
      if (skipSucceeded) donePaths.push_back(path);
      continue;
    }
    if (!Storage.exists(path.c_str())) {
      donePaths.push_back(path);
      continue;
    }
    BookSidecar sidecar;
    loadBookSidecar(path, sidecar);
    std::string title = sidecar.title;
    std::string author = sidecar.author;
    if (title.empty()) {
      // Close any live TLS session before loading EPUB metadata to keep ESP32-C3 heap headroom.
      client.close();
      auto epub = std::make_shared<Epub>(path, "/.crosspoint");
      epub->setupCacheDir();
      if (epub->load(false, true)) {
        title = epub->getTitle();
        author = epub->getAuthor();
      }
    }
    int sent = 0;
    if (uploadBookHighlights(client, path, title, author, sidecar.readerDocId, sent)) {
      totalUploaded += sent;
      donePaths.push_back(path);
    } else {
      allOk = false;
      break;
    }
  }
  if (!donePaths.empty()) {
    removePendingHighlightBooks(donePaths);
  }
  return allOk;
}

// Uploads queued sessions for `bookPath`, pushes `local` to Reader when a document id
// exists, marks finished at >=99.5%, and writes the synced baselines once on success.
bool commitLocalBookPosition(ReadwiseClient& client, const std::string& bookPath, BookSidecar& sidecar,
                             const float local, const float readerProg, const float booksProg, int& sessionsOut,
                             const bool requireRemoteWrite, bool& sidecarDirtyOut) {
  int bookSessions = 0;
  float lastSessionEnd = -1.0f;
  const bool sessOk = uploadSessionsForBook(client, bookPath, sidecar, bookSessions, lastSessionEnd);
  sessionsOut += bookSessions;

  const PushResult pushRes = pushLocalProgress(client, sidecar, local);
  const bool pushedReader = (pushRes == PushResult::Sent);
  if (pushRes == PushResult::Failed) return false;

  if (requireRemoteWrite && pushRes == PushResult::NotApplicable && bookSessions == 0) {
    LOG_INF("RW", "Push failed for %s: no Reader document and no queued sessions", bookPath.c_str());
    return false;
  }

  const int64_t now = trustedtime::trustedNow();
  if (local >= 0.995f && sidecar.bookId > 0) {
    client.updateBookStatus(sidecar.bookId, "finished", formatIso8601Utc(now));
  }

  if (!sessOk) return false;

  const float afterRemote = postPushRemoteBaseline(pushedReader, local, readerProg, booksProg, lastSessionEnd);
  sidecar.syncedLocalProgress = local;
  sidecar.remoteProgress = afterRemote;
  if (now > 0) sidecar.lastSyncedAt = now;
  if (!bookPath.empty()) {
    saveBookSidecar(bookPath, sidecar);
    sidecarDirtyOut = false;
  }
  return true;
}

}  // namespace

void noteSleepBook(const std::string& bookPath, const CrossPointPosition& position, const float progressFraction) {
  SleepBookContext ctx;
  ctx.path = bookPath;
  ctx.position = position;
  ctx.progress = std::clamp(progressFraction, 0.0f, 1.0f);
  sleepContext = std::move(ctx);
}

void sleepBookMoved(const std::string& from, const std::string& to) {
  if (sleepContext && sleepContext->path == from) {
    sleepContext->path = to;
  }
}

void clearSleepBook() { sleepContext.reset(); }

bool hasPendingSleepWork() {
  if (!READWISE_STORE.hasToken() || !READWISE_STORE.getSyncOnSleep()) return false;
  return sleepBookHasProgress() || hasPendingSessions() ||
         (READWISE_STORE.getSyncHighlights() && hasPendingHighlightBooks());
}

bool prepareSleepSync() {
  if (sleepContext && !sleepBookHasProgress()) {
    LOG_INF("RW", "Sleep sync: no reading progress in %s, skipping book sync", sleepContext->path.c_str());
    sleepContext.reset();
  }
  if (!sleepContext) {
    return hasPendingSessions() || (READWISE_STORE.getSyncHighlights() && hasPendingHighlightBooks());
  }

  if (!sleepContext->sidecarLoaded) {
    loadBookSidecar(sleepContext->path, sleepContext->sidecar);
    sleepContext->sidecarLoaded = true;
  }
  auto epub = std::make_shared<Epub>(sleepContext->path, "/.crosspoint");
  epub->setupCacheDir();
  if (epub->load(false, true)) {
    sleepContext->title = epub->getTitle();
    sleepContext->author = epub->getAuthor();
    Epub::SyncMetadata meta;
    if (epub->loadSyncMetadata(meta)) {
      sleepContext->isbn = std::move(meta.isbn);
    }
  } else {
    sleepContext->title = sleepContext->sidecar.title;
    sleepContext->author = sleepContext->sidecar.author;
    sleepContext->isbn = sleepContext->sidecar.isbn;
  }
  sleepContext->prepared = true;
  return true;
}

SyncStatus syncOnSleep() {
  if (!READWISE_STORE.hasToken() || !READWISE_STORE.getSyncOnSleep()) {
    sleepContext.reset();
    return SyncStatus::Skipped;
  }

  std::optional<SleepBookContext> ctx;
  if (sleepBookHasProgress()) ctx = std::move(sleepContext);
  sleepContext.reset();

  if (!ctx && !hasPendingSessions() && !(READWISE_STORE.getSyncHighlights() && hasPendingHighlightBooks())) {
    return SyncStatus::Skipped;
  }

  // Wait briefly for SNTP clock if not yet trusted so timestamps are real UTC.
  if (trustedtime::trustedNow() == 0) {
    trustedtime::syncNow(2000);
  }

  ReadwiseClient client;
  if (!client.ready()) {
    LOG_ERR("RW", "Sleep sync aborted: low heap");
    return SyncStatus::Failed;
  }

  bool ok = true;
  int sessionsSent = 0;
  int highlightsSent = 0;

  // 1. Check Readwise position BEFORE uploading sessions or pushing progress for
  //    the active book so a newer remote position is never overwritten backward.
  BookSidecar sidecar;
  int64_t currentBookId = 0;
  if (ctx) {
    sidecar = ctx->sidecar;
    const int32_t prevWordCount = sidecar.wordCount;
    const char* shelf = ctx->progress >= 0.995f ? "finished" : "currently_reading";
    currentBookId = resolveBookId(client, ctx->path, ctx->title, ctx->author, ctx->isbn, sidecar, shelf);
    if (currentBookId <= 0) {
      LOG_ERR("RW", "Sleep sync: could not resolve Readwise book_id for %s", ctx->title.c_str());
      ok = false;
    }

    float remote = -1.0f;
    float readerProg = -1.0f;
    float booksProg = -1.0f;
    int32_t wordCount = 0;
    if (!client.getRemoteProgress(sidecar.readerDocId, sidecar.bookId, remote, &wordCount, &readerProg, &booksProg)) {
      LOG_ERR("RW", "Sleep sync: could not read Readwise position for %s", ctx->title.c_str());
      ok = false;
    } else {
      bool sidecarDirty = (wordCount > 0 && wordCount != prevWordCount);
      if (wordCount > 0) sidecar.wordCount = wordCount;
      switch (decideProgress(ctx->progress, remote, sidecar.syncedLocalProgress, sidecar.remoteProgress)) {
        case ProgressAction::Pull:
          LOG_INF("RW", "Sleep sync: Readwise is ahead (%.3f vs %.3f), keeping it for a manual sync", remote,
                  ctx->progress);
          dropPendingSessionsForBook(ctx->path);
          if (sidecarDirty) saveBookSidecar(ctx->path, sidecar);
          break;
        case ProgressAction::InSync: {
          int bookSessions = 0;
          float lastSessionEnd = -1.0f;
          const bool sessOk = uploadSessionsForBook(client, ctx->path, sidecar, bookSessions, lastSessionEnd);
          sessionsSent += bookSessions;
          if (!sessOk) {
            ok = false;
            if (sidecarDirty) saveBookSidecar(ctx->path, sidecar);
          } else {
            const float afterRemote = postPushRemoteBaseline(false, ctx->progress, readerProg, booksProg, lastSessionEnd);
            const int64_t now = trustedtime::trustedNow();
            if (now > 0) sidecar.lastSyncedAt = now;
            recordSyncedProgress(ctx->path, sidecar, ctx->progress, afterRemote);
          }
          break;
        }
        case ProgressAction::Push: {
          if (!commitLocalBookPosition(client, ctx->path, sidecar, ctx->progress, readerProg, booksProg, sessionsSent,
                                       /*requireRemoteWrite=*/false, sidecarDirty)) {
            ok = false;
            if (sidecarDirty) saveBookSidecar(ctx->path, sidecar);
          }
          break;
        }
      }
    }
  }

  // 2. Upload queued reading sessions for any other offline books (each checked against remote).
  int otherSessions = 0;
  if (!uploadRemainingQueuedSessions(client, ctx ? ctx->path : std::string(), otherSessions)) {
    ok = false;
  }
  sessionsSent += otherSessions;

  // 3. Upload any new highlights/clippings made in the current book and any other offline books.
  bool ctxHighlightsOk = false;
  if (ctx && READWISE_STORE.getSyncHighlights()) {
    int bookHighlights = 0;
    ctxHighlightsOk =
        uploadBookHighlights(client, ctx->path, ctx->title, ctx->author, sidecar.readerDocId, bookHighlights);
    highlightsSent += bookHighlights;
    if (!ctxHighlightsOk) {
      ok = false;
    }
  }
  if (READWISE_STORE.getSyncHighlights()) {
    if (!uploadAllPendingHighlights(client, ctx ? ctx->path : std::string(), ctxHighlightsOk, highlightsSent)) {
      ok = false;
    }
  }

  // 4. Save latest global sync timestamp.
  if (ok) {
    const int64_t now = trustedtime::trustedNow();
    if (now > 0) {
      READWISE_STORE.setLastSyncEpoch(now);
      READWISE_STORE.saveToFile();
    }
  }

  LOG_INF("RW", "Sleep sync complete: ok=%d sessions=%d highlights=%d book_id=%lld", ok ? 1 : 0, sessionsSent,
          highlightsSent, static_cast<long long>(currentBookId));
  return ok ? SyncStatus::Success : SyncStatus::Failed;
}

BookSyncResult syncBook(const std::string& bookPath, const std::string& title, const std::string& author,
                        const std::string& isbn, const float localProgress, const bool promptForProgress) {
  BookSyncResult result;
  result.localProgress = std::clamp(localProgress, 0.0f, 1.0f);

  if (!READWISE_STORE.hasToken()) {
    result.status = SyncStatus::Failed;
    return result;
  }

  if (trustedtime::trustedNow() == 0) {
    trustedtime::syncNow(3500);
  }

  ReadwiseClient client;
  if (!client.ready()) {
    result.status = SyncStatus::Failed;
    return result;
  }

  BookSidecar sidecar;
  loadBookSidecar(bookPath, sidecar);
  const int32_t prevWordCount = sidecar.wordCount;
  const char* shelf = result.localProgress >= 0.995f ? "finished" : "currently_reading";
  result.bookId = resolveBookId(client, bookPath, title, author, isbn, sidecar, shelf);

  // 1. Fetch Readwise's position BEFORE uploading this book's queued sessions so
  //    stale sessions from this device never push a newer remote position backward.
  float remoteProg = -1.0f;
  float readerProg = -1.0f;
  float booksProg = -1.0f;
  int32_t wordCount = 0;
  if (!client.getRemoteProgress(sidecar.readerDocId, result.bookId, remoteProg, &wordCount, &readerProg, &booksProg)) {
    result.status = SyncStatus::Failed;
    return result;
  }
  result.remoteProgress = remoteProg;
  result.remoteBaseline = booksProg;
  bool sidecarDirty = (wordCount > 0 && wordCount != prevWordCount);
  if (wordCount > 0) sidecar.wordCount = wordCount;

  // 2. Upload highlights and any pending sessions for other offline books.
  bool currentBookOk = (result.bookId > 0 || !sidecar.readerDocId.empty());
  bool otherWorkOk = true;
  const bool bookHighlightsOk =
      uploadBookHighlights(client, bookPath, title, author, sidecar.readerDocId, result.highlightsUploaded);
  if (!bookHighlightsOk) {
    currentBookOk = false;
  }
  int extraHighlights = 0;
  if (!uploadAllPendingHighlights(client, bookPath, bookHighlightsOk, extraHighlights)) {
    otherWorkOk = false;
  }
  result.highlightsUploaded += extraHighlights;

  int otherSessions = 0;
  if (!uploadRemainingQueuedSessions(client, bookPath, otherSessions)) {
    otherWorkOk = false;
  }
  result.sessionsUploaded += otherSessions;

  // 3. Reconcile reading position for this book. Manual mode (or long-pressing Sync
  //    in Auto mode) defers session upload / push / pull until the user chooses,
  //    as long as Readwise actually holds a recorded position.
  const float local = result.localProgress;
  const bool prompt = promptForProgress || READWISE_STORE.isProgressSyncManual();
  if (prompt && remoteProg >= 0.0f) {
    if (currentBookOk) result.progressOutcome = ProgressOutcome::Choose;
    if (sidecarDirty && !bookPath.empty()) saveBookSidecar(bookPath, sidecar);
    result.status = currentBookOk ? SyncStatus::Success : SyncStatus::Failed;
    return result;
  }

  bool sidecarSavedInBranch = false;
  switch (decideProgress(local, remoteProg, sidecar.syncedLocalProgress, sidecar.remoteProgress)) {
    case ProgressAction::Pull:
      if (currentBookOk) result.progressOutcome = ProgressOutcome::Pull;
      if (sidecarDirty && !bookPath.empty()) saveBookSidecar(bookPath, sidecar);
      result.status = currentBookOk ? SyncStatus::Success : SyncStatus::Failed;
      return result;
    case ProgressAction::Push: {
      if (!commitLocalBookPosition(client, bookPath, sidecar, local, readerProg, booksProg, result.sessionsUploaded,
                                   /*requireRemoteWrite=*/false, sidecarDirty)) {
        currentBookOk = false;
      } else {
        if (result.bookId <= 0 && sidecar.bookId > 0) result.bookId = sidecar.bookId;
        sidecarSavedInBranch = true;
        result.progressOutcome = ProgressOutcome::Pushed;
      }
      break;
    }
    case ProgressAction::InSync: {
      int bookSessions = 0;
      float lastSessionEnd = -1.0f;
      const bool sessOk = uploadSessionsForBook(client, bookPath, sidecar, bookSessions, lastSessionEnd);
      if (result.bookId <= 0 && sidecar.bookId > 0) result.bookId = sidecar.bookId;
      result.sessionsUploaded += bookSessions;
      if (!sessOk) {
        currentBookOk = false;
      } else {
        const float afterRemote = postPushRemoteBaseline(false, local, readerProg, booksProg, lastSessionEnd);
        const int64_t now = trustedtime::trustedNow();
        if (now > 0) sidecar.lastSyncedAt = now;
        recordSyncedProgress(bookPath, sidecar, local, afterRemote);
        sidecarDirty = false;
        sidecarSavedInBranch = true;
      }
      result.progressOutcome = ProgressOutcome::InSync;
      break;
    }
  }

  const bool ok = currentBookOk && otherWorkOk;
  if (ok) {
    const int64_t now = trustedtime::trustedNow();
    if (now > 0) {
      if (!sidecarSavedInBranch && !bookPath.empty()) {
        sidecar.lastSyncedAt = now;
        saveBookSidecar(bookPath, sidecar);
      }
      READWISE_STORE.setLastSyncEpoch(now);
      READWISE_STORE.saveToFile();
    } else if (sidecarDirty && !bookPath.empty()) {
      saveBookSidecar(bookPath, sidecar);
    }
  } else if (sidecarDirty && !bookPath.empty()) {
    saveBookSidecar(bookPath, sidecar);
  }

  result.status = ok ? SyncStatus::Success : SyncStatus::Failed;
  return result;
}

bool pushChosenProgress(const std::string& bookPath, const float localProgress, const float knownRemoteBaseline,
                        int* sessionsUploadedOut) {
  if (sessionsUploadedOut) *sessionsUploadedOut = 0;
  if (!READWISE_STORE.hasToken()) return false;
  const float local = std::clamp(localProgress, 0.0f, 1.0f);
  BookSidecar sidecar;
  loadBookSidecar(bookPath, sidecar);

  ReadwiseClient client;
  if (!client.ready()) return false;

  int bookSessions = 0;
  bool sidecarDirty = false;
  const bool ok = commitLocalBookPosition(client, bookPath, sidecar, local, -1.0f, knownRemoteBaseline, bookSessions,
                                          /*requireRemoteWrite=*/true, sidecarDirty);
  if (sessionsUploadedOut) *sessionsUploadedOut = bookSessions;

  if (ok) {
    const int64_t now = trustedtime::trustedNow();
    if (now > 0) {
      READWISE_STORE.setLastSyncEpoch(now);
      READWISE_STORE.saveToFile();
    }
  }
  return ok;
}

void notePulledProgress(const std::string& bookPath, const float remoteProgress, const float landedLocalProgress) {
  dropPendingSessionsForBook(bookPath);
  BookSidecar sidecar;
  loadBookSidecar(bookPath, sidecar);
  const int64_t now = trustedtime::trustedNow();
  if (now > 0) sidecar.lastSyncedAt = now;
  const float savedRemote = remoteProgress < 0.0f ? -1.0f : std::clamp(remoteProgress, 0.0f, 1.0f);
  recordSyncedProgress(bookPath, sidecar, std::clamp(landedLocalProgress, 0.0f, 1.0f), savedRemote);
}

SyncStatus syncQueuedSessionsOnly(int* uploadedCountOut) {
  if (!READWISE_STORE.hasToken()) return SyncStatus::Failed;
  if (trustedtime::trustedNow() == 0) {
    trustedtime::syncNow(3500);
  }
  ReadwiseClient client;
  if (!client.ready()) return SyncStatus::Failed;

  int sent = 0;
  bool ok = uploadRemainingQueuedSessions(client, std::string(), sent);
  if (uploadedCountOut) *uploadedCountOut = sent;
  int extraHighlights = 0;
  if (READWISE_STORE.getSyncHighlights()) {
    if (!uploadAllPendingHighlights(client, std::string(), false, extraHighlights)) {
      ok = false;
    }
  }
  if (ok) {
    const int64_t now = trustedtime::trustedNow();
    if (now > 0) {
      READWISE_STORE.setLastSyncEpoch(now);
      READWISE_STORE.saveToFile();
    }
  }
  return ok ? SyncStatus::Success : SyncStatus::Failed;
}

}  // namespace readwise
