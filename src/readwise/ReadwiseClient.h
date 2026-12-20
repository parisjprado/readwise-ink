#pragma once

#include <ArduinoJson.h>
#include <SecureHttpClient.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ReadwiseSessionQueue.h"

namespace readwise {

// Low-heap HTTPS client for Readwise Books API v1, Reader API v3, and
// Highlights API v2. Reuses a single keep-alive TLS connection to readwise.io
// and claims scratch RAM on ESP32-C3 (Xteink X3) to avoid OOM.
class ReadwiseClient {
 public:
  static constexpr size_t BUFFER_SIZE = 16384;

  using DownloadProgressCallback = std::function<void(size_t downloaded, size_t total)>;

  ReadwiseClient();
  ~ReadwiseClient();

  ReadwiseClient(const ReadwiseClient&) = delete;
  ReadwiseClient& operator=(const ReadwiseClient&) = delete;

  bool ready() const;
  void close();

  // Validates a personal access token against GET /api/v2/auth/ (204) and
  // checks Readwise Books API v1 access (GET /books/api/v1/books?limit=1).
  bool validateToken(const std::string& token, bool& booksApiAccess, std::string& errorOut);

  // Resolves or adds a book in Readwise Books via POST /books/api/v1/books.
  // Tries ISBN first, then title + author. Returns true and populates bookIdOut.
  bool ensureBook(const std::string& title, const std::string& author, const std::string& isbn, const char* status,
                  int64_t& bookIdOut);

  // Posts 1..10 finished reading sessions to POST /books/api/v1/sessions.
  // acceptedOut has one boolean per input item (true for "created" / "existing").
  bool postSessions(const std::vector<QueuedSession>& batch, std::vector<bool>& acceptedOut);

  // Fetches latest progress (0..1) and catalog word_count for a Readwise Books id.
  bool getBookProgress(int64_t bookId, float& progressOut, int32_t& wordCountOut);

  // Fetches the furthest reading position (0..1) Readwise holds for a book, from Reader
  // (readerDocId) and Readwise Books (bookId). progressOut is <0 when Readwise has no
  // position. wordCountOut, readerProgressOut, and booksProgressOut (all optional) receive
  // the individual values when known. Returns false only when no lookup succeeded.
  bool getRemoteProgress(const std::string& readerDocId, int64_t bookId, float& progressOut,
                         int32_t* wordCountOut = nullptr, float* readerProgressOut = nullptr,
                         float* booksProgressOut = nullptr);

  // Updates book shelf/status (e.g. "finished") via PATCH /books/api/v1/books.
  bool updateBookStatus(int64_t bookId, const char* status, const std::string& finishedAtIso = "");

  // Updates EPUB reading progress in Readwise Reader (0..1) via
  // PATCH /api/v3/update/<readerDocId>/.
  bool updateReaderProgress(const std::string& readerDocId, float progress);

  // Fetches the user's uploaded EPUBs from Reader API v3 (/api/v3/list/?category=epub)
  // and matches them against Readwise Books (/books/api/v1/books) to populate bookId.
  bool fetchCloudBooks(std::vector<CloudBook>& out, std::string& errorOut);

  // Fetches a fresh 1-hour S3 raw_source_url for an uploaded EPUB and streams it
  // to /Readwise/<safe_filename>.epub on the SD card, writing its sidecar JSON.
  bool downloadCloudBook(CloudBook& book, std::string& destPathOut, const DownloadProgressCallback& progress = nullptr,
                         const bool* cancelFlag = nullptr, std::string* errorOut = nullptr);

  // Uploads a single highlight/clipping. When readerDocId is present, tries
  // POST /api/v3/save/ (attaches highlight directly inside the EPUB in Reader &
  // Readwise Books); falls back to POST /api/v2/highlights/ (Readwise Highlights).
  bool uploadHighlight(const std::string& readerDocId, const std::string& title, const std::string& author,
                       const std::string& text, const std::string& note, int location,
                       const std::string& highlightedAtIso);

 private:
  bool ensureBuffer() const;
  int requestJson(const char* method, const std::string& url, const std::string& authHeader, const char* payload,
                  size_t payloadLen, JsonDocument* outDoc, const JsonDocument* filter = nullptr);
  int requestStream(const char* method, const std::string& url, const std::string& authHeader,
                    const std::function<bool(const uint8_t* data, size_t len)>& onChunk);

  mutable char* buffer = nullptr;
  std::unique_ptr<freeink::SecureHttpClient> http;
};

}  // namespace readwise
