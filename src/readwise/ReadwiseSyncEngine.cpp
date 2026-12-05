#include "ReadwiseSyncEngine.h"

#include <Epub.h>
#include <HalStorage.h>
#include <Logging.h>
#include <TrustedTime.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include "ClippingStore.h"
#include "ReadwiseClient.h"
#include "ReadwiseCredentialStore.h"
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
};

std::optional<SleepBookContext> sleepContext;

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

// Uploads all queued reading sessions in batches of up to 10 (API limit).
bool uploadQueuedSessions(ReadwiseClient& client, int& uploadedCount) {
  uploadedCount = 0;
  std::vector<QueuedSession> pending;
  if (!loadPendingSessions(pending, 50)) return false;
  if (pending.empty()) return true;

  const int64_t now = trustedtime::trustedNow();
  std::vector<size_t> allAccepted;
  bool anyFailed = false;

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

  // Resolve missing book IDs and validate timestamps before batching.
  for (size_t i = 0; i < pending.size(); ++i) {
    auto& s = pending[i];
    if (s.bookId <= 0) {
      BookSidecar sidecar;
      if (!s.bookPath.empty()) loadBookSidecar(s.bookPath, sidecar);
      const char* shelf = s.endProgressBp >= 9950 ? "finished" : "currently_reading";
      s.bookId = resolveBookId(client, s.bookPath, s.title, s.author, s.isbn, sidecar, shelf);
      if (s.readerDocId.empty()) s.readerDocId = sidecar.readerDocId;
    }

    // Guarantee ended_at > started_at and valid paused_seconds <= (ended - started - 1).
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

  // Send valid sessions in batches of up to 10.
  size_t cursor = 0;
  while (cursor < pending.size()) {
    std::vector<QueuedSession> batch;
    std::vector<size_t> batchIndices;
    while (cursor < pending.size() && batch.size() < 10) {
      const auto& s = pending[cursor];
      if (s.bookId > 0 && s.startedAt > 1577836800 && s.endedAt > s.startedAt) {
        batch.push_back(s);
        batchIndices.push_back(cursor);
      } else {
        LOG_INF("RW", "Deferring session[%u]: book_id=%lld started=%lld", static_cast<unsigned>(cursor),
                static_cast<long long>(s.bookId), static_cast<long long>(s.startedAt));
        anyFailed = true;
      }
      ++cursor;
    }

    if (batch.empty()) break;

    std::vector<bool> accepted;
    if (!client.postSessions(batch, accepted)) {
      anyFailed = true;
      break;
    }

    for (size_t i = 0; i < batch.size() && i < accepted.size(); ++i) {
      if (accepted[i]) {
        allAccepted.push_back(batchIndices[i]);
        ++uploadedCount;
        // Also update Reader EPUB progress if linked.
        if (!batch[i].readerDocId.empty()) {
          client.updateReaderProgress(batch[i].readerDocId,
                                      static_cast<float>(batch[i].endProgressBp) / 10000.0f);
        }
        // Mark book finished if reached >= 99.5%.
        if (batch[i].endProgressBp >= 9950) {
          client.updateBookStatus(batch[i].bookId, "finished", formatIso8601Utc(batch[i].endedAt));
        }
      } else {
        anyFailed = true;
      }
    }
  }

  if (!allAccepted.empty()) {
    markSessionsUploaded(allAccepted);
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
  return sleepContext.has_value() || hasPendingSessions() ||
         (READWISE_STORE.getSyncHighlights() && hasPendingHighlightBooks());
}

bool prepareSleepSync() {
  if (!sleepContext) {
    return hasPendingSessions() || (READWISE_STORE.getSyncHighlights() && hasPendingHighlightBooks());
  }

  loadBookSidecar(sleepContext->path, sleepContext->sidecar);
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

  const std::optional<SleepBookContext> ctx = std::move(sleepContext);
  sleepContext.reset();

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

  // 1. Ensure current book is linked & update sidecar.
  BookSidecar sidecar;
  int64_t currentBookId = 0;
  if (ctx) {
    sidecar = ctx->sidecar;
    const char* shelf = ctx->progress >= 0.995f ? "finished" : "currently_reading";
    currentBookId = resolveBookId(client, ctx->path, ctx->title, ctx->author, ctx->isbn, sidecar, shelf);
    if (currentBookId <= 0) {
      LOG_ERR("RW", "Sleep sync: could not resolve Readwise book_id for %s", ctx->title.c_str());
      ok = false;
    }
  }

  // 2. Upload all queued reading sessions (time, words/percent delta, device name).
  if (!uploadQueuedSessions(client, sessionsSent)) {
    ok = false;
  }

  // 3. Always update Reader EPUB progress for current book if linked (covers
  //    short page adjustments where no full session was queued).
  if (ctx && !sidecar.readerDocId.empty()) {
    if (!client.updateReaderProgress(sidecar.readerDocId, ctx->progress)) {
      ok = false;
    }
  }

  // 4. Upload any new highlights/clippings made in the current book and any other offline books.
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

  // 5. Save latest sync metadata.
  if (ok) {
    const int64_t now = trustedtime::trustedNow();
    if (now > 0) {
      READWISE_STORE.setLastSyncEpoch(now);
      READWISE_STORE.saveToFile();
      if (ctx) {
        sidecar.lastSyncedAt = now;
        sidecar.remoteProgress = ctx->progress;
        saveBookSidecar(ctx->path, sidecar);
      }
    }
  }

  LOG_INF("RW", "Sleep sync complete: ok=%d sessions=%d highlights=%d book_id=%lld", ok ? 1 : 0, sessionsSent,
          highlightsSent, static_cast<long long>(currentBookId));
  return ok ? SyncStatus::Success : SyncStatus::Failed;
}

BookSyncResult syncBook(const std::string& bookPath, const std::string& title, const std::string& author,
                        const std::string& isbn, const float localProgress) {
  BookSyncResult result;
  result.localProgress = std::clamp(localProgress, 0.0f, 1.0f);

  if (!READWISE_STORE.hasToken()) {
    result.status = SyncStatus::Failed;
    result.message = "Not signed in to Readwise";
    return result;
  }

  if (trustedtime::trustedNow() == 0) {
    trustedtime::syncNow(3500);
  }

  ReadwiseClient client;
  if (!client.ready()) {
    result.status = SyncStatus::Failed;
    result.message = "Low memory";
    return result;
  }

  BookSidecar sidecar;
  loadBookSidecar(bookPath, sidecar);
  const char* shelf = result.localProgress >= 0.995f ? "finished" : "currently_reading";
  result.bookId = resolveBookId(client, bookPath, title, author, isbn, sidecar, shelf);

  bool ok = result.bookId > 0;
  if (!uploadQueuedSessions(client, result.sessionsUploaded)) {
    ok = false;
  }
  const bool bookHighlightsOk =
      uploadBookHighlights(client, bookPath, title, author, sidecar.readerDocId, result.highlightsUploaded);
  if (!bookHighlightsOk) {
    ok = false;
  }
  int extraHighlights = 0;
  if (!uploadAllPendingHighlights(client, bookPath, bookHighlightsOk, extraHighlights)) {
    ok = false;
  }
  result.highlightsUploaded += extraHighlights;

  // Pull latest remote progress from Readwise Books to support two-way sync.
  float remoteProg = -1.0f;
  int32_t wordCount = 0;
  if (result.bookId > 0 && client.getBookProgress(result.bookId, remoteProg, wordCount)) {
    result.remoteProgress = remoteProg;
    if (wordCount > 0) sidecar.wordCount = wordCount;
    if (remoteProg >= 0.0f) sidecar.remoteProgress = remoteProg;
  }

  // Push Reader EPUB progress when local position is >= remote (or remote unset).
  if (!sidecar.readerDocId.empty() && (remoteProg < 0.0f || result.localProgress >= remoteProg)) {
    client.updateReaderProgress(sidecar.readerDocId, result.localProgress);
  }

  const int64_t now = trustedtime::trustedNow();
  if (ok && now > 0) {
    sidecar.lastSyncedAt = now;
    saveBookSidecar(bookPath, sidecar);
    READWISE_STORE.setLastSyncEpoch(now);
    READWISE_STORE.saveToFile();
  }

  result.status = ok ? SyncStatus::Success : SyncStatus::Failed;
  if (ok) {
    result.message = "Synced with Readwise Books";
  } else if (result.message.empty()) {
    result.message = "Sync failed";
  }
  return result;
}

SyncStatus syncQueuedSessionsOnly(int* uploadedCountOut) {
  if (!READWISE_STORE.hasToken()) return SyncStatus::Failed;
  if (trustedtime::trustedNow() == 0) {
    trustedtime::syncNow(3500);
  }
  ReadwiseClient client;
  if (!client.ready()) return SyncStatus::Failed;

  int sent = 0;
  bool ok = uploadQueuedSessions(client, sent);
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
