#include "ReadwiseSessionQueue.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string_view>

#include "CrossPointSettings.h"

namespace readwise {
namespace {
constexpr char QUEUE_PATH[] = "/.crosspoint/readwise_sessions_queue.jsonl";
constexpr char QUEUE_TMP_PATH[] = "/.crosspoint/readwise_sessions_queue.tmp";
constexpr char ACTIVE_CHECKPOINT_PATH[] = "/.crosspoint/readwise_active_session.json";
constexpr char CLOUD_CACHE_PATH[] = "/.crosspoint/readwise_library.json";
constexpr int CLOUD_CACHE_VERSION = 3;
constexpr char PENDING_HIGHLIGHTS_PATH[] = "/.crosspoint/readwise_pending_highlights.txt";
constexpr char PENDING_HIGHLIGHTS_TMP[] = "/.crosspoint/readwise_pending_highlights.tmp";

constexpr size_t MAX_QUEUE_LINE = 1024;
constexpr size_t MAX_PENDING_HIGHLIGHT_BOOKS = 64;

// Parallel to the named entries (0..48) in src/util/Timezones.cpp.
constexpr const char* IANA_ZONES[] = {
    "Pacific/Midway",       "Pacific/Honolulu",      "America/Anchorage",
    "America/Los_Angeles",  "America/Denver",        "America/Phoenix",
    "America/Chicago",      "America/Mexico_City",   "America/New_York",
    "America/Bogota",       "America/Halifax",       "America/Caracas",
    "America/Santiago",     "America/St_Johns",      "America/Argentina/Buenos_Aires",
    "America/Sao_Paulo",    "Atlantic/Azores",       "UTC",
    "Europe/London",        "Europe/Berlin",         "Africa/Lagos",
    "Europe/Athens",        "Africa/Cairo",          "Asia/Jerusalem",
    "Africa/Johannesburg",  "Europe/Moscow",         "Africa/Nairobi",
    "Asia/Tehran",          "Asia/Dubai",            "Asia/Kabul",
    "Asia/Karachi",         "Asia/Kolkata",          "Asia/Kathmandu",
    "Asia/Dhaka",           "Asia/Yangon",           "Asia/Bangkok",
    "Asia/Shanghai",        "Asia/Singapore",        "Australia/Perth",
    "Asia/Tokyo",           "Australia/Darwin",      "Australia/Adelaide",
    "Australia/Brisbane",   "Australia/Sydney",      "Pacific/Guadalcanal",
    "Pacific/Auckland",     "Pacific/Fiji",          "Pacific/Tongatapu",
    "Pacific/Kiritimati",
};

void sessionToJson(const QueuedSession& s, JsonDocument& doc) {
  doc["path"] = s.bookPath;
  doc["book_id"] = s.bookId;
  doc["reader_doc_id"] = s.readerDocId;
  doc["title"] = s.title;
  doc["author"] = s.author;
  doc["isbn"] = s.isbn;
  doc["started_at"] = s.startedAt;
  doc["ended_at"] = s.endedAt;
  doc["active_s"] = s.activeSeconds;
  doc["paused_s"] = s.pausedSeconds;
  doc["from_bp"] = s.startProgressBp;
  doc["to_bp"] = s.endProgressBp;
  doc["tz"] = s.timezone;
  doc["feed"] = s.publishToFeed;
}

bool sessionFromJson(JsonVariantConst doc, QueuedSession& s) {
  s.bookPath = doc["path"] | "";
  s.bookId = doc["book_id"] | static_cast<int64_t>(0);
  s.readerDocId = doc["reader_doc_id"] | "";
  s.title = doc["title"] | "";
  s.author = doc["author"] | "";
  s.isbn = doc["isbn"] | "";
  s.startedAt = doc["started_at"] | static_cast<int64_t>(0);
  s.endedAt = doc["ended_at"] | static_cast<int64_t>(0);
  s.activeSeconds = doc["active_s"] | static_cast<uint32_t>(0);
  s.pausedSeconds = doc["paused_s"] | static_cast<uint32_t>(0);
  s.startProgressBp = doc["from_bp"] | static_cast<uint16_t>(0);
  s.endProgressBp = doc["to_bp"] | static_cast<uint16_t>(0);
  s.timezone = doc["tz"] | "";
  s.publishToFeed = doc["feed"] | true;
  return !s.bookPath.empty() || s.bookId > 0 || !s.title.empty();
}

bool readLine(HalFile& file, size_t& offset, char* line, const size_t size) {
  size_t next = offset;
  bool overlong = false;
  while (file.seek(next)) {
    const int got = file.read(line, size - 1);
    if (got <= 0) return false;
    if (const void* newline = memchr(line, '\n', static_cast<size_t>(got))) {
      const size_t length = static_cast<const char*>(newline) - line;
      line[overlong ? 0 : length] = '\0';
      offset = next + length + 1;
      return true;
    }
    if (static_cast<size_t>(got) < size - 1) {
      if (!overlong) {
        line[got] = '\0';
        offset = next + static_cast<size_t>(got);
        return got > 0;
      }
      return false;
    }
    overlong = true;
    next += static_cast<size_t>(got);
  }
  return false;
}
}  // namespace

std::string sidecarPathForBook(const std::string& bookPath) { return bookPath + ".readwise.json"; }

bool loadBookSidecar(const std::string& bookPath, BookSidecar& out) {
  if (bookPath.empty()) return false;
  const std::string path = sidecarPathForBook(bookPath);
  if (!Storage.exists(path.c_str())) return false;
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(path.c_str(), doc)) return false;
  out.bookId = doc["book_id"] | static_cast<int64_t>(0);
  out.readerDocId = doc["reader_doc_id"] | "";
  out.title = doc["title"] | "";
  out.author = doc["author"] | "";
  out.isbn = doc["isbn"] | "";
  out.wordCount = doc["word_count"] | static_cast<int32_t>(0);
  out.remoteProgress = doc["remote_progress"] | -1.0f;
  out.syncedLocalProgress = doc["synced_local_progress"] | -1.0f;
  out.lastSyncedAt = doc["last_synced_at"] | static_cast<int64_t>(0);
  return true;
}

bool saveBookSidecar(const std::string& bookPath, const BookSidecar& sidecar) {
  if (bookPath.empty()) return false;
  JsonDocument doc;
  doc["book_id"] = sidecar.bookId;
  doc["reader_doc_id"] = sidecar.readerDocId;
  doc["title"] = sidecar.title;
  doc["author"] = sidecar.author;
  doc["isbn"] = sidecar.isbn;
  doc["word_count"] = sidecar.wordCount;
  doc["remote_progress"] = sidecar.remoteProgress;
  doc["synced_local_progress"] = sidecar.syncedLocalProgress;
  doc["last_synced_at"] = sidecar.lastSyncedAt;
  return PersistableStoreBase::writeDocToFile(sidecarPathForBook(bookPath).c_str(), doc);
}

bool saveActiveSessionCheckpoint(const QueuedSession& session) {
  Storage.mkdir("/.crosspoint");
  JsonDocument doc;
  sessionToJson(session, doc);
  return PersistableStoreBase::writeDocToFile(ACTIVE_CHECKPOINT_PATH, doc);
}

void clearActiveSessionCheckpoint() {
  if (Storage.exists(ACTIVE_CHECKPOINT_PATH)) {
    Storage.remove(ACTIVE_CHECKPOINT_PATH);
  }
}

bool recoverActiveSessionCheckpoint() {
  if (!Storage.exists(ACTIVE_CHECKPOINT_PATH)) return false;
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(ACTIVE_CHECKPOINT_PATH, doc)) {
    clearActiveSessionCheckpoint();
    return false;
  }
  QueuedSession session;
  const bool valid = sessionFromJson(doc, session);
  clearActiveSessionCheckpoint();
  if (!valid || session.endProgressBp <= session.startProgressBp) {
    return false;
  }
  LOG_INF("RWS", "Recovered interrupted reading session (%lu s) for %s",
          static_cast<unsigned long>(session.activeSeconds), session.title.c_str());
  return enqueueSession(session);
}

bool enqueueSession(const QueuedSession& session) {
  if (session.bookPath.empty() && session.bookId <= 0 && session.title.empty()) return false;
  QueuedSession bounded = session;
  if (bounded.title.size() > 160) bounded.title.resize(160);
  if (bounded.author.size() > 120) bounded.author.resize(120);
  if (bounded.bookPath.size() > 240) bounded.bookPath.resize(240);

  JsonDocument doc;
  sessionToJson(bounded, doc);

  const auto buf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 2);
  if (!buf) return false;
  char* line = buf.get() + 1;
  size_t len = serializeJson(doc, line, MAX_QUEUE_LINE);
  if (len == 0 || len >= MAX_QUEUE_LINE) {
    LOG_ERR("RWS", "Serialized session line exceeded %u bytes", static_cast<unsigned>(MAX_QUEUE_LINE));
    return false;
  }
  line[len++] = '\n';

  Storage.mkdir("/.crosspoint");
  HalFile file = Storage.open(QUEUE_PATH, O_RDWR | O_CREAT | O_APPEND);
  if (!file) {
    LOG_ERR("RWS", "Failed to open Readwise session queue");
    return false;
  }
  const size_t sizeBefore = file.size();
  char last = '\n';
  if (sizeBefore > 0 && file.seek(sizeBefore - 1)) {
    file.read(&last, 1);
  }
  if (last != '\n') {
    *--line = '\n';
    ++len;
  }
  const bool ok = file.write(line, len) == len;
  if (!ok) file.truncate(sizeBefore);
  file.close();
  return ok;
}

bool hasPendingSessions() {
  if (!Storage.exists(QUEUE_PATH)) return false;
  HalFile file = Storage.open(QUEUE_PATH);
  if (!file) return false;
  const bool nonEmpty = file.size() > 2;
  file.close();
  return nonEmpty;
}

bool loadPendingSessions(std::vector<QueuedSession>& out, const size_t maxCount) {
  out.clear();
  if (!Storage.exists(QUEUE_PATH)) return true;
  HalFile file = Storage.open(QUEUE_PATH);
  if (!file) return false;

  const auto lineBuf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 1);
  if (!lineBuf) {
    file.close();
    return false;
  }

  out.reserve(std::min<size_t>(maxCount, 16));
  size_t offset = 0;
  while (out.size() < maxCount && readLine(file, offset, lineBuf.get(), MAX_QUEUE_LINE + 1)) {
    if (lineBuf[0] == '\0') continue;
    JsonDocument doc;
    if (deserializeJson(doc, lineBuf.get())) continue;
    QueuedSession s;
    if (sessionFromJson(doc, s)) {
      out.push_back(std::move(s));
    }
  }
  file.close();
  return true;
}

bool markSessionsUploaded(const std::vector<size_t>& acceptedIndices) {
  if (acceptedIndices.empty()) return true;
  if (!Storage.exists(QUEUE_PATH)) return true;

  HalFile in = Storage.open(QUEUE_PATH);
  if (!in) return false;

  const auto lineBuf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 1);
  if (!lineBuf) {
    in.close();
    return false;
  }

  HalFile outFile;
  if (!Storage.openFileForWrite("RWS", QUEUE_TMP_PATH, outFile)) {
    in.close();
    return false;
  }

  size_t offset = 0;
  size_t idx = 0;
  size_t kept = 0;
  bool writeOk = true;
  while (readLine(in, offset, lineBuf.get(), MAX_QUEUE_LINE + 1)) {
    if (lineBuf[0] == '\0') continue;
    JsonDocument doc;
    QueuedSession probe;
    if (deserializeJson(doc, lineBuf.get()) || !sessionFromJson(doc, probe)) continue;

    const bool accepted =
        std::find(acceptedIndices.begin(), acceptedIndices.end(), idx) != acceptedIndices.end();
    ++idx;
    if (accepted) continue;
    const size_t len = strlen(lineBuf.get());
    if (outFile.write(lineBuf.get(), len) != len || outFile.write("\n", 1) != 1) {
      writeOk = false;
      break;
    }
    ++kept;
  }
  in.close();
  outFile.close();

  if (!writeOk) {
    Storage.remove(QUEUE_TMP_PATH);
    return false;
  }
  if (kept == 0) {
    Storage.remove(QUEUE_TMP_PATH);
    Storage.remove(QUEUE_PATH);
    return true;
  }
  return Storage.replaceFile(QUEUE_TMP_PATH, QUEUE_PATH);
}

bool dropPendingSessionsForBook(const std::string& bookPath) {
  if (!Storage.exists(QUEUE_PATH)) return true;

  HalFile in = Storage.open(QUEUE_PATH);
  if (!in) return false;

  const auto lineBuf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 1);
  if (!lineBuf) {
    in.close();
    return false;
  }

  HalFile outFile;
  if (!Storage.openFileForWrite("RWS", QUEUE_TMP_PATH, outFile)) {
    in.close();
    return false;
  }

  size_t offset = 0;
  size_t kept = 0;
  bool writeOk = true;
  while (readLine(in, offset, lineBuf.get(), MAX_QUEUE_LINE + 1)) {
    if (lineBuf[0] == '\0') continue;
    JsonDocument doc;
    QueuedSession probe;
    if (deserializeJson(doc, lineBuf.get()) || !sessionFromJson(doc, probe)) continue;

    if ((!bookPath.empty() && probe.bookPath == bookPath) || probe.endProgressBp <= probe.startProgressBp) {
      continue;
    }
    const size_t len = strlen(lineBuf.get());
    if (outFile.write(lineBuf.get(), len) != len || outFile.write("\n", 1) != 1) {
      writeOk = false;
      break;
    }
    ++kept;
  }
  in.close();
  outFile.close();

  if (!writeOk) {
    Storage.remove(QUEUE_TMP_PATH);
    return false;
  }
  if (kept == 0) {
    Storage.remove(QUEUE_TMP_PATH);
    Storage.remove(QUEUE_PATH);
    return true;
  }
  return Storage.replaceFile(QUEUE_TMP_PATH, QUEUE_PATH);
}

void renamePendingSessionBook(const std::string& fromPath, const std::string& toPath) {
  if (fromPath.empty() || toPath.empty() || fromPath == toPath || !Storage.exists(QUEUE_PATH)) return;

  HalFile in = Storage.open(QUEUE_PATH);
  if (!in) return;

  const auto lineBuf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 1);
  if (!lineBuf) {
    in.close();
    return;
  }

  HalFile outFile;
  if (!Storage.openFileForWrite("RWS", QUEUE_TMP_PATH, outFile)) {
    in.close();
    return;
  }

  size_t offset = 0;
  bool changed = false;
  bool writeOk = true;
  while (readLine(in, offset, lineBuf.get(), MAX_QUEUE_LINE + 1)) {
    if (lineBuf[0] == '\0') continue;
    JsonDocument doc;
    QueuedSession entry;
    if (deserializeJson(doc, lineBuf.get()) || !sessionFromJson(doc, entry)) continue;

    if (entry.bookPath == fromPath) {
      entry.bookPath = toPath;
      if (entry.bookPath.size() > 240) entry.bookPath.resize(240);
      sessionToJson(entry, doc);
      const size_t len = serializeJson(doc, lineBuf.get(), MAX_QUEUE_LINE);
      if (len == 0 || len >= MAX_QUEUE_LINE) {
        writeOk = false;
        break;
      }
      changed = true;
    }
    const size_t len = strlen(lineBuf.get());
    if (outFile.write(lineBuf.get(), len) != len || outFile.write("\n", 1) != 1) {
      writeOk = false;
      break;
    }
  }
  in.close();
  outFile.close();

  if (!writeOk || !changed) {
    Storage.remove(QUEUE_TMP_PATH);
    return;
  }
  Storage.replaceFile(QUEUE_TMP_PATH, QUEUE_PATH);
}

bool loadCloudLibraryCache(std::vector<CloudBook>& out) {
  out.clear();
  if (!Storage.exists(CLOUD_CACHE_PATH)) return false;
  HalFile file = Storage.open(CLOUD_CACHE_PATH);
  if (!file) return false;

  const auto lineBuf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 1);
  if (!lineBuf) {
    file.close();
    return false;
  }

  out.reserve(32);
  size_t offset = 0;
  while (readLine(file, offset, lineBuf.get(), MAX_QUEUE_LINE + 1)) {
    if (lineBuf[0] == '\0') continue;
    JsonDocument doc;
    if (deserializeJson(doc, lineBuf.get())) continue;
    if ((doc["v"] | 0) < CLOUD_CACHE_VERSION) continue;
    CloudBook b;
    b.readerDocId = doc["doc_id"] | "";
    b.bookId = doc["book_id"] | static_cast<int64_t>(0);
    b.title = doc["title"] | "";
    b.author = doc["author"] | "";
    b.readingProgress = doc["progress"] | 0.0f;
    b.wordCount = doc["words"] | static_cast<int32_t>(0);
    b.localPath = doc["local_path"] | "";
    b.drmProtected = doc["drm"] | false;
    const int rawShelf = doc["shelf"] | 0;
    if (rawShelf >= static_cast<int>(ReadingShelf::Unknown) && rawShelf <= static_cast<int>(ReadingShelf::Library)) {
      b.shelf = static_cast<ReadingShelf>(rawShelf);
    }
    if (!b.localPath.empty() && !Storage.exists(b.localPath.c_str())) {
      b.localPath.clear();
    }
    if (!b.localPath.empty()) {
      b.drmProtected = false;
    }
    if (!b.title.empty() && !b.readerDocId.empty()) {
      out.push_back(std::move(b));
    }
  }
  file.close();
  return !out.empty();
}

bool saveCloudLibraryCache(const std::vector<CloudBook>& books) {
  Storage.mkdir("/.crosspoint");
  constexpr char CLOUD_CACHE_TMP[] = "/.crosspoint/readwise_library.tmp";
  HalFile outFile;
  if (!Storage.openFileForWrite("RWS", CLOUD_CACHE_TMP, outFile)) return false;

  const auto lineBuf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 1);
  if (!lineBuf) {
    outFile.close();
    Storage.remove(CLOUD_CACHE_TMP);
    return false;
  }

  bool writeOk = true;
  for (const auto& b : books) {
    JsonDocument doc;
    doc["v"] = CLOUD_CACHE_VERSION;
    doc["doc_id"] = b.readerDocId;
    doc["book_id"] = b.bookId;
    doc["title"] = b.title.size() > 160 ? b.title.substr(0, 160) : b.title;
    doc["author"] = b.author.size() > 120 ? b.author.substr(0, 120) : b.author;
    doc["progress"] = b.readingProgress;
    doc["words"] = b.wordCount;
    doc["local_path"] = b.localPath;
    if (b.drmProtected && b.localPath.empty()) {
      doc["drm"] = true;
    }
    if (b.shelf != ReadingShelf::Unknown) {
      doc["shelf"] = static_cast<uint8_t>(b.shelf);
    }
    size_t len = serializeJson(doc, lineBuf.get(), MAX_QUEUE_LINE);
    if (len == 0 || len >= MAX_QUEUE_LINE) continue;
    lineBuf[len++] = '\n';
    if (outFile.write(lineBuf.get(), len) != len) {
      writeOk = false;
      break;
    }
  }
  outFile.close();
  if (!writeOk) {
    Storage.remove(CLOUD_CACHE_TMP);
    return false;
  }
  return Storage.replaceFile(CLOUD_CACHE_TMP, CLOUD_CACHE_PATH);
}

bool isCurrentlyReading(const CloudBook& book) { return book.shelf == ReadingShelf::CurrentlyReading; }

namespace {
bool isAsciiSpace(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool startsWithCaseInsensitive(const std::string_view s, const std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    if (a != prefix[i]) return false;
  }
  return true;
}

std::string_view stripLeadingArticle(std::string_view title) {
  while (!title.empty() && (isAsciiSpace(title.front()) || title.front() == '"' || title.front() == '\'')) {
    title.remove_prefix(1);
  }
  for (const std::string_view art : {std::string_view("the "), std::string_view("an "), std::string_view("a ")}) {
    if (startsWithCaseInsensitive(title, art)) {
      std::string_view rest = title.substr(art.size());
      while (!rest.empty() && isAsciiSpace(rest.front())) rest.remove_prefix(1);
      if (!rest.empty()) return rest;
    }
  }
  return title;
}

int compareCaseInsensitive(const std::string_view a, const std::string_view b) {
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
    const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
    if (ca != cb) return ca < cb ? -1 : 1;
  }
  if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
  return 0;
}

bool titleLess(const std::string& a, const std::string& b) {
  const int strippedCmp = compareCaseInsensitive(stripLeadingArticle(a), stripLeadingArticle(b));
  if (strippedCmp != 0) return strippedCmp < 0;
  const int fullCmp = compareCaseInsensitive(a, b);
  if (fullCmp != 0) return fullCmp < 0;
  return a < b;
}
}  // namespace

void sortCloudBooks(std::vector<CloudBook>& books) {
  std::stable_sort(books.begin(), books.end(), [](const CloudBook& a, const CloudBook& b) {
    const bool ra = isCurrentlyReading(a);
    const bool rb = isCurrentlyReading(b);
    if (ra != rb) return ra;
    return titleLess(a.title, b.title);
  });
}

namespace {
bool writePendingHighlightList(const std::vector<std::string>& paths) {
  if (paths.empty()) {
    Storage.remove(PENDING_HIGHLIGHTS_TMP);
    Storage.remove(PENDING_HIGHLIGHTS_PATH);
    return true;
  }
  Storage.mkdir("/.crosspoint");
  HalFile outFile;
  if (!Storage.openFileForWrite("RWS", PENDING_HIGHLIGHTS_TMP, outFile)) return false;
  bool writeOk = true;
  for (const auto& p : paths) {
    if (p.empty()) continue;
    if (outFile.write(p.data(), p.size()) != p.size() || outFile.write("\n", 1) != 1) {
      writeOk = false;
      break;
    }
  }
  outFile.close();
  if (!writeOk) {
    Storage.remove(PENDING_HIGHLIGHTS_TMP);
    return false;
  }
  return Storage.replaceFile(PENDING_HIGHLIGHTS_TMP, PENDING_HIGHLIGHTS_PATH);
}
}  // namespace

bool loadPendingHighlightBooks(std::vector<std::string>& out, const size_t maxCount) {
  out.clear();
  if (!Storage.exists(PENDING_HIGHLIGHTS_PATH)) return true;
  HalFile file = Storage.open(PENDING_HIGHLIGHTS_PATH);
  if (!file) return false;
  const auto lineBuf = makeUniqueNoThrow<char[]>(MAX_QUEUE_LINE + 1);
  if (!lineBuf) {
    LOG_ERR("RWS", "OOM allocating %u bytes for pending highlights", static_cast<unsigned>(MAX_QUEUE_LINE + 1));
    file.close();
    return false;
  }
  size_t offset = 0;
  while (out.size() < maxCount && readLine(file, offset, lineBuf.get(), MAX_QUEUE_LINE + 1)) {
    if (lineBuf[0] == '\0') continue;
    const std::string p(lineBuf.get());
    if (std::find(out.begin(), out.end(), p) == out.end()) {
      out.push_back(p);
    }
  }
  file.close();
  return true;
}

bool hasPendingHighlightBooks() {
  if (!Storage.exists(PENDING_HIGHLIGHTS_PATH)) return false;
  HalFile file = Storage.open(PENDING_HIGHLIGHTS_PATH);
  if (!file) return false;
  const bool nonEmpty = file.size() > 1;
  file.close();
  return nonEmpty;
}

bool notePendingHighlightBook(const std::string& bookPath) {
  if (bookPath.empty()) return false;
  std::vector<std::string> paths;
  loadPendingHighlightBooks(paths, MAX_PENDING_HIGHLIGHT_BOOKS);
  if (std::find(paths.begin(), paths.end(), bookPath) != paths.end()) return true;
  if (paths.size() >= MAX_PENDING_HIGHLIGHT_BOOKS) return false;
  paths.push_back(bookPath);
  return writePendingHighlightList(paths);
}

bool removePendingHighlightBooks(const std::vector<std::string>& donePaths) {
  if (donePaths.empty() || !Storage.exists(PENDING_HIGHLIGHTS_PATH)) return true;
  std::vector<std::string> paths;
  if (!loadPendingHighlightBooks(paths, MAX_PENDING_HIGHLIGHT_BOOKS)) return false;
  std::erase_if(paths, [&](const std::string& p) {
    return std::find(donePaths.begin(), donePaths.end(), p) != donePaths.end();
  });
  return writePendingHighlightList(paths);
}

void renamePendingHighlightBook(const std::string& fromPath, const std::string& toPath) {
  if (fromPath.empty() || toPath.empty() || fromPath == toPath || !Storage.exists(PENDING_HIGHLIGHTS_PATH)) return;
  std::vector<std::string> paths;
  if (!loadPendingHighlightBooks(paths, MAX_PENDING_HIGHLIGHT_BOOKS)) return;
  bool changed = false;
  for (auto& p : paths) {
    if (p == fromPath) {
      p = toPath;
      changed = true;
    }
  }
  if (!changed) return;
  // Deduplicate in case target path was already listed
  std::vector<std::string> dedup;
  dedup.reserve(paths.size());
  for (const auto& p : paths) {
    if (std::find(dedup.begin(), dedup.end(), p) == dedup.end()) dedup.push_back(p);
  }
  writePendingHighlightList(dedup);
}

std::string formatIso8601Utc(const int64_t epochSeconds) {
  if (epochSeconds <= 0) return "";
  const time_t t = static_cast<time_t>(epochSeconds);
  struct tm utc{};
  gmtime_r(&t, &utc);
  char buf[32];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
           utc.tm_hour, utc.tm_min, utc.tm_sec);
  return buf;
}

std::string currentIanaTimezone() {
  const uint8_t idx = SETTINGS.clockTimezone;
  if (idx < sizeof(IANA_ZONES) / sizeof(IANA_ZONES[0])) {
    return IANA_ZONES[idx];
  }
  return "";
}

}  // namespace readwise
