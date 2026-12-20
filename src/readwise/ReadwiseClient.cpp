#include "ReadwiseClient.h"

#include <BuildScratch.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "ReadwiseCatalogMatch.h"
#include "ReadwiseCredentialStore.h"
#include "ReadwiseDeviceInfo.h"
#include "ReadwiseReaderListParser.h"
#include "network/HttpDownloader.h"
#include "network/WifiPowerSaveGuard.h"

namespace readwise {
namespace {
constexpr char BOOKS_API_BASE[] = "https://readwise.io/books/api/v1";
constexpr char READER_API_BASE[] = "https://readwise.io/api/v3";
constexpr char READWISE_V2_BASE[] = "https://readwise.io/api/v2";
constexpr char READWISE_DOWNLOAD_DIR[] = "/Readwise";
constexpr char RESP_SPILL_PATH[] = "/.crosspoint/rw_resp.tmp";
constexpr uint32_t HTTP_TIMEOUT_MS = 15000;
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
constexpr size_t MAX_CLOUD_BOOKS = 80;
constexpr int READER_PAGE_LIMIT = 25;
constexpr int BOOKS_PAGE_LIMIT = 25;
constexpr int BOOKS_PASS2_MAX_PAGES = 5;
#else
constexpr size_t MAX_CLOUD_BOOKS = 160;
constexpr int READER_PAGE_LIMIT = 50;
constexpr int BOOKS_PAGE_LIMIT = 100;
constexpr int BOOKS_PASS2_MAX_PAGES = 6;
#endif

struct HalFileJsonReader {
  HalFile& file;
  char* cache = nullptr;
  size_t cap = 0;
  size_t pos = 0;
  size_t len = 0;

  int read() {
    if (pos < len) {
      return static_cast<unsigned char>(cache[pos++]);
    }
    if (cache && cap > 0) {
      const int n = file.read(cache, cap);
      if (n <= 0) return -1;
      len = static_cast<size_t>(n);
      pos = 1;
      return static_cast<unsigned char>(cache[0]);
    }
    uint8_t b = 0;
    return file.read(&b, 1) == 1 ? static_cast<int>(b) : -1;
  }
  size_t readBytes(char* dst, const size_t count) {
    size_t copied = 0;
    if (pos < len) {
      const size_t avail = len - pos;
      const size_t take = std::min(avail, count);
      memcpy(dst, cache + pos, take);
      pos += take;
      copied += take;
    }
    if (copied < count) {
      const int n = file.read(dst + copied, count - copied);
      if (n > 0) copied += static_cast<size_t>(n);
    }
    return copied;
  }
};

std::string sanitizeFilename(const std::string& title, const std::string& fallbackId) {
  std::string out;
  out.reserve(std::min<size_t>(title.size(), 80));
  for (unsigned char c : title) {
    if (out.size() >= 76) break;
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
      continue;
    }
    if (c < 0x20) continue;
    out.push_back(static_cast<char>(c));
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  if (out.empty()) out = "book_" + fallbackId;
  return out + ".epub";
}

std::string urlEncodeParam(const std::string& s) {
  static constexpr char kHexDigits[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHexDigits[(c >> 4) & 0x0F]);
      out.push_back(kHexDigits[c & 0x0F]);
    }
  }
  return out;
}
}  // namespace

ReadwiseClient::ReadwiseClient() {
  ensureBuffer();
  http = makeUniqueNoThrow<freeink::SecureHttpClient>();
  if (http) {
    http->setInsecure();
    http->setTimeout(HTTP_TIMEOUT_MS);
    http->setUserAgent("ReadwiseInk/" CROSSPOINT_VERSION);
    http->setFollowRedirects(3);
  }
}

ReadwiseClient::~ReadwiseClient() {
  close();
#if !(defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3)
  delete[] buffer;
  buffer = nullptr;
#endif
}

bool ReadwiseClient::ensureBuffer() const {
  if (buffer) return true;
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  buffer = reinterpret_cast<char*>(buildscratch::claim(BUFFER_SIZE));
#else
  buffer = makeUniqueNoThrow<char[]>(BUFFER_SIZE).release();
#endif
  return buffer != nullptr;
}

bool ReadwiseClient::ready() const {
  const auto heap = HalMemory::getInternalHeap();
  return ensureBuffer() && http && heap.freeBytes >= 38000 && heap.largestBlockBytes >= 18000;
}

void ReadwiseClient::close() {
  if (http) http->end();
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  if (buffer) {
    buildscratch::release(reinterpret_cast<uint8_t*>(buffer));
    buffer = nullptr;
  }
#endif
}

int ReadwiseClient::requestJson(const char* method, const std::string& url, const std::string& authHeader,
                                const char* payload, const size_t payloadLen, JsonDocument* outDoc,
                                const JsonDocument* filter) {
  if (outDoc) outDoc->clear();
  if (!ensureBuffer() || !http) return -1;
  HalPowerManager::Lock powerLock;
  WifiPowerSaveGuard psGuard;
  if (!http->begin(url)) {
    LOG_ERR("RW", "Invalid URL: %s", url.c_str());
    return -1;
  }
  if (!authHeader.empty()) {
    http->addHeader("Authorization", authHeader);
  }
  http->addHeader("Accept", "application/json");
  if (payload && payloadLen > 0) {
    http->addHeader("Content-Type", "application/json");
  }

  size_t received = 0;
  bool spilledToSd = false;
  bool spillFailed = false;
  HalFile spillFile;

  const int status =
      http->sendRequest(method, reinterpret_cast<const uint8_t*>(payload), payloadLen,
                        [&](const uint8_t* data, const size_t len) {
                          if (!outDoc) return true;
                          if (!spilledToSd && len < BUFFER_SIZE - received) {
                            memcpy(buffer + received, data, len);
                            received += len;
                            return true;
                          }
                          // Large paginated responses (>16 KB, e.g. Reader v3 list
                          // with summaries/tags) spill to a temp SD file and stream
                          // through ArduinoJson's filter so RAM stays bounded.
                          if (!spilledToSd) {
                            Storage.mkdir("/.crosspoint");
                            if (!Storage.openFileForWrite("RW", RESP_SPILL_PATH, spillFile)) {
                              spillFailed = true;
                              return false;
                            }
                            if (received > 0 && spillFile.write(buffer, received) != received) {
                              spillFailed = true;
                              return false;
                            }
                            spilledToSd = true;
                          }
                          if (spillFile.write(data, len) != len) {
                            spillFailed = true;
                            return false;
                          }
                          received += len;
                          return true;
                        });
  if (spilledToSd) {
    spillFile.close();
  }
  if (status < 0) {
    if (spilledToSd) Storage.remove(RESP_SPILL_PATH);
    LOG_ERR("RW", "%s %s transport error %d", method, url.c_str(), status);
    return status;
  }
  if (spillFailed || !http->responseComplete()) {
    if (spilledToSd) Storage.remove(RESP_SPILL_PATH);
    LOG_ERR("RW", "%s %s incomplete response (spillFailed=%d complete=%d)", method, url.c_str(), spillFailed ? 1 : 0,
            http->responseComplete() ? 1 : 0);
    return -2;
  }

  if (outDoc && received > 0) {
    DeserializationError err;
    if (spilledToSd) {
      HalFile inFile;
      if (Storage.openFileForRead("RW", RESP_SPILL_PATH, inFile)) {
        // Reuse the idle 16 KB transport buffer for read-ahead so ArduinoJson's
        // single-char Latch loop does not lock StorageMutex on every byte.
        HalFileJsonReader reader{inFile, buffer, BUFFER_SIZE};
        if (filter) {
          err = deserializeJson(*outDoc, reader, DeserializationOption::Filter(*filter));
        } else {
          err = deserializeJson(*outDoc, reader);
        }
        inFile.close();
      } else {
        err = DeserializationError::EmptyInput;
      }
      Storage.remove(RESP_SPILL_PATH);
    } else {
      buffer[received] = '\0';
      if (filter) {
        err = deserializeJson(*outDoc, buffer, received, DeserializationOption::Filter(*filter));
      } else {
        err = deserializeJson(*outDoc, buffer, received);
      }
    }
    if (err && status >= 200 && status < 300) {
      LOG_ERR("RW", "JSON parse failed (%s) for %s", err.c_str(), url.c_str());
      return -4;
    }
  } else if (spilledToSd) {
    Storage.remove(RESP_SPILL_PATH);
  }
  return status;
}

int ReadwiseClient::requestStream(const char* method, const std::string& url, const std::string& authHeader,
                                  const std::function<bool(const uint8_t* data, size_t len)>& onChunk) {
  if (!http) return -1;
  HalPowerManager::Lock powerLock;
  WifiPowerSaveGuard psGuard;
  if (!http->begin(url)) {
    LOG_ERR("RW", "Invalid URL: %s", url.c_str());
    return -1;
  }
  if (!authHeader.empty()) {
    http->addHeader("Authorization", authHeader);
  }
  http->addHeader("Accept", "application/json");

  bool consumerFailed = false;
  const int status = http->sendRequest(method, nullptr, 0, [&](const uint8_t* data, const size_t len) {
    if (onChunk && !onChunk(data, len)) {
      consumerFailed = true;
      return false;
    }
    return true;
  });
  if (status < 0) {
    LOG_ERR("RW", "%s %s transport error %d", method, url.c_str(), status);
    return status;
  }
  if (consumerFailed && status >= 200 && status < 300) {
    return -4;
  }
  if (status >= 200 && status < 300 && !http->responseComplete()) {
    LOG_ERR("RW", "%s %s incomplete response", method, url.c_str());
    return -2;
  }
  return status;
}

bool ReadwiseClient::validateToken(const std::string& token, bool& booksApiAccess, std::string& errorOut) {
  booksApiAccess = false;
  errorOut.clear();
  if (token.empty()) {
    errorOut = "Token is empty";
    return false;
  }
  if (!ready()) {
    errorOut = "Low memory";
    return false;
  }
  const std::string auth = "Token " + token;
  const int authStatus = requestJson("GET", std::string(READWISE_V2_BASE) + "/auth/", auth, nullptr, 0, nullptr);
  if (authStatus == 401) {
    errorOut = "Invalid Readwise token";
    return false;
  }
  if (authStatus != 204 && authStatus != 200) {
    errorOut = authStatus < 0 ? "Connection failed" : ("HTTP " + std::to_string(authStatus));
    return false;
  }

  // Also check Readwise Books API access.
  JsonDocument doc;
  JsonDocument filter;
  filter["results"][0]["id"] = true;
  const int booksStatus =
      requestJson("GET", std::string(BOOKS_API_BASE) + "/books?limit=1", auth, nullptr, 0, &doc, &filter);
  if (booksStatus == 200) {
    booksApiAccess = true;
  } else if (booksStatus == 403) {
    LOG_INF("RW", "Token valid, but account does not have Readwise Books enabled (403)");
    booksApiAccess = false;
  }
  return true;
}

bool ReadwiseClient::ensureBook(const std::string& title, const std::string& author, const std::string& isbn,
                                const char* status, int64_t& bookIdOut) {
  bookIdOut = 0;
  if (!READWISE_STORE.hasToken() || !ready()) return false;
  if (isbn.empty() && title.empty()) return false;

  auto tryResolve = [&](const bool useIsbn) -> bool {
    JsonDocument req;
    JsonObject item = req["items"].to<JsonArray>().add<JsonObject>();
    JsonObject product = item["product"].to<JsonObject>();
    if (useIsbn) {
      product["isbn"] = isbn;
    } else {
      product["title"] = title.substr(0, 500);
      product["author"] = author.empty() ? "Unknown" : author.substr(0, 500);
    }
    if (status && status[0] != '\0') {
      item["status"] = status;
    }

    std::string body;
    body.reserve(measureJson(req) + 1);
    serializeJson(req, body);
    req.clear();

    JsonDocument resp;
    const int code = requestJson("POST", std::string(BOOKS_API_BASE) + "/books", READWISE_STORE.getAuthHeader(),
                                 body.c_str(), body.size(), &resp);
    if (code != 200) {
      LOG_ERR("RW", "POST /books failed: HTTP %d", code);
      return false;
    }
    const JsonArrayConst results = resp["results"].as<JsonArrayConst>();
    if (results.isNull() || results.size() == 0) return false;
    const JsonObjectConst first = results[0];
    const char* resStatus = first["status"] | "";
    if (strcmp(resStatus, "created") != 0 && strcmp(resStatus, "existing") != 0) {
      LOG_ERR("RW", "POST /books item status=%s", resStatus);
      return false;
    }
    bookIdOut = first["book_id"] | static_cast<int64_t>(0);
    return bookIdOut > 0;
  };

  if (!isbn.empty() && tryResolve(true)) {
    return true;
  }
  if (!title.empty()) {
    return tryResolve(false);
  }
  return false;
}

bool ReadwiseClient::postSessions(const std::vector<QueuedSession>& batch, std::vector<bool>& acceptedOut) {
  acceptedOut.assign(batch.size(), false);
  if (batch.empty() || !READWISE_STORE.hasToken() || !ready()) return false;

  const size_t count = std::min<size_t>(batch.size(), 10);
  const DeviceMetadata dev = currentDeviceMetadata();

  JsonDocument req;
  JsonArray items = req["items"].to<JsonArray>();
  for (size_t i = 0; i < count; ++i) {
    const QueuedSession& s = batch[i];
    JsonObject obj = items.add<JsonObject>();
    obj["book_id"] = s.bookId;
    obj["started_at"] = formatIso8601Utc(s.startedAt);
    obj["ended_at"] = formatIso8601Utc(s.endedAt);
    obj["paused_seconds"] = s.pausedSeconds;
    obj["format"] = "ebook";
    const double startPct = std::clamp(static_cast<double>(s.startProgressBp) / 10000.0, 0.0, 1.0);
    const double endPct = std::clamp(static_cast<double>(s.endProgressBp) / 10000.0, 0.0, 1.0);
    obj["percent_at_start"] = std::round(startPct * 10000.0) / 10000.0;
    obj["percent_at_end"] = std::round(endPct * 10000.0) / 10000.0;
    if (!s.timezone.empty()) {
      obj["timezone"] = s.timezone;
    }
    JsonObject devObj = obj["device"].to<JsonObject>();
    devObj["model"] = dev.model;
    devObj["type"] = dev.type;
    devObj["vendor"] = dev.vendor;
    obj["publish_to_feed"] = s.publishToFeed;
  }

  std::string body;
  body.reserve(measureJson(req) + 1);
  serializeJson(req, body);

  JsonDocument resp;
  const int code = requestJson("POST", std::string(BOOKS_API_BASE) + "/sessions", READWISE_STORE.getAuthHeader(),
                               body.c_str(), body.size(), &resp);
  if (code != 200) {
    LOG_ERR("RW", "POST /sessions failed: HTTP %d", code);
    return false;
  }
  const JsonArrayConst results = resp["results"].as<JsonArrayConst>();
  if (results.isNull()) return false;

  bool anyAccepted = false;
  for (size_t i = 0; i < count && i < results.size(); ++i) {
    const char* st = results[i]["status"] | "";
    if (strcmp(st, "created") == 0 || strcmp(st, "existing") == 0) {
      acceptedOut[i] = true;
      anyAccepted = true;
    } else {
      const char* errCode = results[i]["error"]["code"] | "unknown";
      const char* errMsg = results[i]["error"]["message"] | "";
      LOG_ERR("RW", "Session[%u] rejected: %s (%s)", static_cast<unsigned>(i), errCode, errMsg);
    }
  }
  return anyAccepted;
}

bool ReadwiseClient::getBookProgress(const int64_t bookId, float& progressOut, int32_t& wordCountOut) {
  progressOut = -1.0f;
  wordCountOut = 0;
  if (bookId <= 0 || !READWISE_STORE.hasToken() || !ready()) return false;

  JsonDocument filter;
  filter["results"][0]["id"] = true;
  filter["results"][0]["progress"] = true;
  filter["results"][0]["product"]["word_count"] = true;

  JsonDocument resp;
  const std::string url = std::string(BOOKS_API_BASE) + "/books?ids=" + std::to_string(bookId);
  const int code = requestJson("GET", url, READWISE_STORE.getAuthHeader(), nullptr, 0, &resp, &filter);
  if (code != 200) return false;
  const JsonArrayConst results = resp["results"].as<JsonArrayConst>();
  if (results.isNull() || results.size() == 0) return false;
  const JsonObjectConst book = results[0];
  if (!book["progress"].isNull()) {
    progressOut = std::clamp(book["progress"].as<float>(), 0.0f, 1.0f);
  }
  if (!book["product"].isNull() && !book["product"]["word_count"].isNull()) {
    wordCountOut = book["product"]["word_count"].as<int32_t>();
  }
  return true;
}

bool ReadwiseClient::getRemoteProgress(const std::string& readerDocId, const int64_t bookId, float& progressOut,
                                       int32_t* wordCountOut, float* readerProgressOut, float* booksProgressOut) {
  progressOut = -1.0f;
  if (wordCountOut) *wordCountOut = 0;
  if (readerProgressOut) *readerProgressOut = -1.0f;
  if (booksProgressOut) *booksProgressOut = -1.0f;
  if ((readerDocId.empty() && bookId <= 0) || !READWISE_STORE.hasToken() || !ready()) return false;

  // Reader and Readwise Books record position separately, and a phone may write
  // to either one. The furthest value is the best view of "where I left off".
  bool anyOk = false;
  float readerProg = -1.0f;
  float booksProg = -1.0f;
  if (!readerDocId.empty()) {
    JsonDocument filter;
    filter["results"][0]["reading_progress"] = true;
    JsonDocument resp;
    const std::string url = std::string(READER_API_BASE) + "/list/?id=" + urlEncodeParam(readerDocId);
    if (requestJson("GET", url, READWISE_STORE.getAuthHeader(), nullptr, 0, &resp, &filter) == 200) {
      anyOk = true;
      const JsonArrayConst results = resp["results"].as<JsonArrayConst>();
      if (!results.isNull() && results.size() > 0 && !results[0]["reading_progress"].isNull()) {
        readerProg = std::clamp(results[0]["reading_progress"].as<float>(), 0.0f, 1.0f);
      }
    }
  }
  if (bookId > 0) {
    int32_t wordCount = 0;
    if (getBookProgress(bookId, booksProg, wordCount)) {
      anyOk = true;
      if (wordCountOut) *wordCountOut = wordCount;
    }
  }
  if (readerProgressOut) *readerProgressOut = readerProg;
  if (booksProgressOut) *booksProgressOut = booksProg;
  progressOut = std::max(readerProg, booksProg);
  return anyOk;
}

bool ReadwiseClient::updateBookStatus(const int64_t bookId, const char* status, const std::string& finishedAtIso) {
  if (bookId <= 0 || !status || !READWISE_STORE.hasToken() || !ready()) return false;

  JsonDocument req;
  JsonObject item = req["items"].to<JsonArray>().add<JsonObject>();
  item["id"] = bookId;
  item["status"] = status;
  if (!finishedAtIso.empty()) {
    item["finished_reading_at"] = finishedAtIso;
  }

  std::string body;
  serializeJson(req, body);

  const int code = requestJson("PATCH", std::string(BOOKS_API_BASE) + "/books", READWISE_STORE.getAuthHeader(),
                               body.c_str(), body.size(), nullptr);
  return code == 200;
}

bool ReadwiseClient::updateReaderProgress(const std::string& readerDocId, const float progress) {
  if (readerDocId.empty() || !READWISE_STORE.hasToken() || !ready()) return false;
  JsonDocument req;
  const double clamped = std::clamp(static_cast<double>(progress), 0.0, 1.0);
  req["reading_progress"] = std::round(clamped * 10000.0) / 10000.0;
  std::string body;
  serializeJson(req, body);

  const std::string url = std::string(READER_API_BASE) + "/update/" + readerDocId + "/";
  const int code = requestJson("PATCH", url, READWISE_STORE.getAuthHeader(), body.c_str(), body.size(), nullptr);
  if (code != 200) {
    LOG_ERR("RW", "PATCH Reader progress failed: HTTP %d", code);
    return false;
  }
  return true;
}

bool ReadwiseClient::fetchCloudBooks(std::vector<CloudBook>& out, std::string& errorOut) {
  out.clear();
  errorOut.clear();
  if (!READWISE_STORE.hasToken()) {
    errorOut = "Sign in to Readwise first";
    return false;
  }
  if (!ready()) {
    errorOut = "Low memory";
    return false;
  }

  std::vector<ReadingShelf> cachedShelves;
  {
    // Scope cached entries and readerFilter to Reader v3 paging so they are freed before Books v1 starts.
    std::vector<CloudBook> cached;
    loadCloudLibraryCache(cached);
    const size_t expected = std::min<size_t>(MAX_CLOUD_BOOKS, std::max<size_t>(cached.size(), 16));
    out.reserve(expected);
    cachedShelves.reserve(expected);

    std::string cursor;
    for (int page = 0; page < 8 && out.size() < MAX_CLOUD_BOOKS; ++page) {
      std::string url = std::string(READER_API_BASE) +
                        "/list/?category=epub&withRawSourceUrl=true&limit=" + std::to_string(READER_PAGE_LIMIT);
      if (!cursor.empty()) {
        url += "&pageCursor=" + urlEncodeParam(cursor);
      }
      const size_t pageStart = out.size();
      ReadwiseReaderListParser parser(out, MAX_CLOUD_BOOKS);
      if (!parser.ready()) {
        errorOut = "Low memory";
        return false;
      }
      const int code = requestStream("GET", url, READWISE_STORE.getAuthHeader(),
                                     [&parser](const uint8_t* data, const size_t len) {
                                       return parser.feed(reinterpret_cast<const char*>(data), len);
                                     });
      if (code == 401) {
        errorOut = "Invalid Readwise token";
        return false;
      }
      if (code != 200) {
        errorOut = code < 0 ? "Connection failed" : ("HTTP " + std::to_string(code));
        return false;
      }
      if (!parser.isComplete()) {
        errorOut = "Connection failed";
        return false;
      }
      for (size_t i = pageStart; i < out.size(); ++i) {
        CloudBook& b = out[i];
        // Preserve verified SD path, cached bookId hints, and prior shelf only for transient fallback.
        ReadingShelf prevShelf = ReadingShelf::Unknown;
        for (const auto& old : cached) {
          if (old.readerDocId == b.readerDocId) {
            if (!old.localPath.empty() && Storage.exists(old.localPath.c_str())) {
              b.localPath = old.localPath;
            }
            if (old.bookId > 0) {
              b.bookId = old.bookId;
            }
            prevShelf = old.shelf;
            break;
          }
        }
        if (b.localPath.empty()) {
          const std::string candidate =
              std::string(READWISE_DOWNLOAD_DIR) + "/" + sanitizeFilename(b.title, b.readerDocId);
          if (Storage.exists(candidate.c_str())) {
            b.localPath = candidate;
          }
        }
        if (!b.localPath.empty()) {
          b.drmProtected = false;
        }
        cachedShelves.push_back(prevShelf);
      }

      if (parser.nextPageCursor().empty()) break;
      cursor = parser.nextPageCursor();
    }
  }

  if (out.empty()) {
    close();
    saveCloudLibraryCache(out);
    return true;
  }

  // Recover bookId hints from downloaded sidecars outside the Reader JSON/cache peak window.
  for (auto& b : out) {
    if (b.bookId <= 0 && !b.localPath.empty()) {
      BookSidecar sidecar;
      if (loadBookSidecar(b.localPath, sidecar) && sidecar.readerDocId == b.readerDocId && sidecar.bookId > 0) {
        b.bookId = sidecar.bookId;
      }
    }
  }

  auto matchScratch = makeUniqueNoThrow<BookMatchScratch>();
  if (!matchScratch) {
    for (size_t i = 0; i < out.size() && i < cachedShelves.size(); ++i) {
      out[i].shelf = cachedShelves[i];
    }
    close();
    sortCloudBooks(out);
    return true;
  }

  std::vector<int64_t> hintBookIds;
  hintBookIds.reserve(out.size());
  for (const auto& b : out) {
    hintBookIds.push_back(b.bookId);
  }
  std::vector<uint8_t> matchScore(out.size(), 0);

  bool booksCrOk = true;
  int booksLastCode = 200;
  {
    // Cross-reference with Readwise Books API v1: Pass 1 fetches the entire "currently_reading"
    // shelf directly; Pass 2 backfills bookId/wordCount/progress for remaining Library books.
    JsonDocument booksFilter;
    booksFilter["next"] = true;
    booksFilter["results"][0]["id"] = true;
    booksFilter["results"][0]["title"] = true;
    booksFilter["results"][0]["author"] = true;
    booksFilter["results"][0]["status"] = true;
    booksFilter["results"][0]["progress"] = true;
    booksFilter["results"][0]["creation_origin"] = true;
    booksFilter["results"][0]["product"]["title"] = true;
    booksFilter["results"][0]["product"]["author"] = true;
    booksFilter["results"][0]["product"]["word_count"] = true;

    auto applyV1Metadata = [](CloudBook& cloud, const int64_t bid, JsonObjectConst obj) {
      cloud.bookId = bid;
      if (!obj["progress"].isNull()) {
        cloud.readingProgress = std::max(cloud.readingProgress, std::clamp(obj["progress"].as<float>(), 0.0f, 1.0f));
      }
      if (!obj["product"].isNull() && !obj["product"]["word_count"].isNull()) {
        const int32_t wc = obj["product"]["word_count"].as<int32_t>();
        if (wc > 0) cloud.wordCount = wc;
      }
    };

    auto runBooksV1Pass = [&](const std::string& initialUrl, const int maxPages, const bool currentlyReadingPass,
                              size_t& remainingUnmatched, size_t& crMatched, int& lastHttpCode) -> bool {
      std::string booksUrl = initialUrl;
      lastHttpCode = 200;
      for (int page = 0; page < maxPages && !booksUrl.empty(); ++page) {
        if (!currentlyReadingPass && remainingUnmatched == 0) break;
        JsonDocument resp;
        const int code = requestJson("GET", booksUrl, READWISE_STORE.getAuthHeader(), nullptr, 0, &resp, &booksFilter);
        if (code != 200) {
          lastHttpCode = code;
          return false;
        }
        const JsonArrayConst results = resp["results"].as<JsonArrayConst>();
        for (JsonObjectConst obj : results) {
          if (!currentlyReadingPass && remainingUnmatched == 0) break;
          const int64_t bid = obj["id"] | static_cast<int64_t>(0);
          const char* st = obj["status"] | "";
          if (bid <= 0) continue;
          if (currentlyReadingPass ? (strcmp(st, "currently_reading") != 0)
                                   : (strcmp(st, "deleted") == 0 || strcmp(st, "currently_reading") == 0)) {
            continue;
          }

          const char* bTitleRaw = obj["title"] | "";
          const char* bAuthorRaw = obj["author"] | "";
          const JsonObjectConst prod = obj["product"].as<JsonObjectConst>();
          const char* pTitleRaw = !prod.isNull() ? (prod["title"] | "") : "";
          const char* pAuthorRaw = !prod.isNull() ? (prod["author"] | "") : "";
          if (bTitleRaw[0] == '\0' && pTitleRaw[0] == '\0') continue;

          const char* origin = obj["creation_origin"] | "";
          BooksV1Candidate cand;
          cand.bookId = bid;
          cand.title = bTitleRaw;
          cand.author = bAuthorRaw;
          cand.productTitle = pTitleRaw;
          cand.productAuthor = pAuthorRaw;
          cand.isEbookOrigin = strcmp(origin, "uploaded_ebook") == 0 || strcmp(origin, "bookstore_ebook") == 0;

          size_t bestIdx = out.size();
          uint8_t bestScore = 0;
          for (size_t idx = 0; idx < out.size(); ++idx) {
            if (!currentlyReadingPass && out[idx].shelf == ReadingShelf::CurrentlyReading) continue;
            const uint8_t s =
                scoreBooksV1Entry(out[idx].title, out[idx].author, hintBookIds[idx], cand, *matchScratch);
            if (s > matchScore[idx] && s > bestScore) {
              bestScore = s;
              bestIdx = idx;
            }
          }
          if (bestIdx >= out.size()) continue;

          if (matchScore[bestIdx] == 0 && remainingUnmatched > 0) --remainingUnmatched;
          matchScore[bestIdx] = bestScore;
          if (currentlyReadingPass) {
            if (out[bestIdx].shelf != ReadingShelf::CurrentlyReading) ++crMatched;
            out[bestIdx].shelf = ReadingShelf::CurrentlyReading;
          }
          applyV1Metadata(out[bestIdx], bid, obj);
        }
        const char* nextUrl = resp["next"] | "";
        booksUrl = nextUrl[0] != '\0' ? std::string(nextUrl) : std::string();
      }
      return true;
    };

    size_t crMatched = 0;
    size_t unusedRemaining = out.size();
    booksCrOk = runBooksV1Pass(
        std::string(BOOKS_API_BASE) + "/books?status=currently_reading&limit=" + std::to_string(BOOKS_PAGE_LIMIT), 5,
        true, unusedRemaining, crMatched, booksLastCode);

    LOG_INF("RW", "Books v1 currently_reading: ok=%d http=%d matched=%u/%u", booksCrOk ? 1 : 0, booksLastCode,
            static_cast<unsigned>(crMatched), static_cast<unsigned>(out.size()));
    if (booksCrOk) {
      for (auto& book : out) {
        if (book.shelf != ReadingShelf::CurrentlyReading) {
          book.shelf = ReadingShelf::Library;
        }
      }
      std::vector<ReadingShelf>().swap(cachedShelves);
    } else {
      if (booksLastCode != 403) {
        for (size_t i = 0; i < out.size() && i < cachedShelves.size(); ++i) {
          if (out[i].shelf == ReadingShelf::Unknown) {
            out[i].shelf = cachedShelves[i];
          }
        }
      }
      std::vector<ReadingShelf>().swap(cachedShelves);
    }

    size_t remainingUnmatched = 0;
    for (const uint8_t s : matchScore) {
      if (s == 0) ++remainingUnmatched;
    }
    if (booksCrOk && remainingUnmatched > 0) {
      size_t unusedCr = 0;
      int pass2Code = 200;
      runBooksV1Pass(std::string(BOOKS_API_BASE) + "/books?limit=" + std::to_string(BOOKS_PAGE_LIMIT),
                     BOOKS_PASS2_MAX_PAGES, false, remainingUnmatched, unusedCr, pass2Code);
    }
  }

  matchScratch.reset();
  std::vector<int64_t>().swap(hintBookIds);
  std::vector<uint8_t>().swap(matchScore);

  // Release wolfSSL TLS session before writing the cache file.
  close();
  sortCloudBooks(out);
  if (booksCrOk || booksLastCode == 403) {
    saveCloudLibraryCache(out);
  }
  return true;
}

bool ReadwiseClient::downloadCloudBook(CloudBook& book, std::string& destPathOut,
                                       const DownloadProgressCallback& progress, const bool* cancelFlag,
                                       std::string* errorOut) {
  destPathOut.clear();
  if (errorOut) errorOut->clear();
  if (book.readerDocId.empty() || !READWISE_STORE.hasToken() || !ready()) {
    if (errorOut) *errorOut = "Not ready to download";
    return false;
  }

  JsonDocument filter;
  filter["results"][0]["id"] = true;
  filter["results"][0]["raw_source_url"] = true;

  JsonDocument resp;
  const std::string url =
      std::string(READER_API_BASE) + "/list/?id=" + urlEncodeParam(book.readerDocId) + "&withRawSourceUrl=true";
  const int code = requestJson("GET", url, READWISE_STORE.getAuthHeader(), nullptr, 0, &resp, &filter);
  if (code != 200) {
    if (errorOut) *errorOut = code < 0 ? "Connection failed" : ("HTTP " + std::to_string(code));
    return false;
  }
  const JsonArrayConst results = resp["results"].as<JsonArrayConst>();
  if (results.isNull() || results.size() == 0) {
    if (errorOut) *errorOut = "Book not found in Readwise";
    return false;
  }
  const std::string rawUrl = results[0]["raw_source_url"] | "";
  resp.clear();
  filter.clear();
  if (rawUrl.empty()) {
    book.drmProtected = true;
    if (errorOut) *errorOut = I18N.get(StrId::STR_READWISE_DRM_UNAVAILABLE);
    return false;
  }

  // Close & destroy the readwise.io TLS client BEFORE opening S3 TLS download
  // so only one wolfSSL session is alive at once (critical for ESP32-C3 / Xteink X3).
  close();
  http.reset();

  Storage.mkdir(READWISE_DOWNLOAD_DIR);
  const std::string destPath =
      std::string(READWISE_DOWNLOAD_DIR) + "/" + sanitizeFilename(book.title, book.readerDocId);

  const auto dlErr = HttpDownloader::downloadToFile(rawUrl, destPath, progress, cancelFlag);
  if (dlErr != HttpDownloader::OK) {
    if (errorOut) {
      *errorOut = (dlErr == HttpDownloader::ABORTED) ? "Download cancelled" : "Download failed";
    }
    return false;
  }

  book.localPath = destPath;
  destPathOut = destPath;

  BookSidecar sidecar;
  loadBookSidecar(destPath, sidecar);
  if (book.bookId > 0) sidecar.bookId = book.bookId;
  sidecar.readerDocId = book.readerDocId;
  sidecar.title = book.title;
  sidecar.author = book.author;
  sidecar.wordCount = book.wordCount;
  sidecar.remoteProgress = book.readingProgress;
  saveBookSidecar(destPath, sidecar);
  return true;
}

bool ReadwiseClient::uploadHighlight(const std::string& readerDocId, const std::string& title,
                                     const std::string& author, const std::string& text, const std::string& note,
                                     const int location, const std::string& highlightedAtIso) {
  if (text.empty() || !READWISE_STORE.hasToken() || !ready()) return false;

  // Prefer Reader API v3 highlight attachment when this EPUB is in Reader/Books,
  // so highlights show up inline inside Readwise Books as well as Readwise Highlights.
  if (!readerDocId.empty()) {
    JsonDocument req;
    req["parent_id"] = readerDocId;
    req["content"] = text;
    if (!note.empty()) req["notes"] = note;
    req["saved_using"] = "readwise_ink";
    std::string body;
    serializeJson(req, body);

    const int code = requestJson("POST", std::string(READER_API_BASE) + "/save/", READWISE_STORE.getAuthHeader(),
                                 body.c_str(), body.size(), nullptr);
    if (code == 200 || code == 201) {
      return true;
    }
    LOG_INF("RW", "Reader v3 highlight attach returned HTTP %d; falling back to Readwise Highlights v2", code);
  }

  // Fallback / sideloaded books: Readwise Highlights v2 API (auto-dedupes by title/author/text).
  JsonDocument req;
  JsonObject hl = req["highlights"].to<JsonArray>().add<JsonObject>();
  hl["text"] = text;
  if (!title.empty()) hl["title"] = title.substr(0, 500);
  if (!author.empty()) hl["author"] = author.substr(0, 500);
  hl["category"] = "books";
  hl["source_type"] = "readwise_ink";
  if (!note.empty()) hl["note"] = note;
  if (location > 0) {
    hl["location"] = location;
    hl["location_type"] = "order";
  }
  if (!highlightedAtIso.empty()) {
    hl["highlighted_at"] = highlightedAtIso;
  }

  std::string body;
  serializeJson(req, body);

  const int code = requestJson("POST", std::string(READWISE_V2_BASE) + "/highlights/", READWISE_STORE.getAuthHeader(),
                               body.c_str(), body.size(), nullptr);
  if (code == 200 || code == 201) {
    return true;
  }
  LOG_ERR("RW", "POST /api/v2/highlights/ failed: HTTP %d", code);
  return false;
}

}  // namespace readwise
