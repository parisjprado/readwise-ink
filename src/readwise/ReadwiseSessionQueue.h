#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace readwise {

// Cached Readwise identity & progress sidecar stored next to each book
// (<bookPath>.readwise.json).
struct BookSidecar {
  int64_t bookId = 0;        // Readwise Books numeric id
  std::string readerDocId;   // Readwise Reader v3 document id (for uploaded EPUBs)
  std::string title;
  std::string author;
  std::string isbn;
  int32_t wordCount = 0;
  float remoteProgress = -1.0f;       // Readwise position at the last sync, 0.0..1.0, or <0 when unknown
  float syncedLocalProgress = -1.0f;  // This device's position at the last sync, or <0 when unknown
  int64_t lastSyncedAt = 0;
};

// One finished reading session waiting to be posted to
// POST https://readwise.io/books/api/v1/sessions.
struct QueuedSession {
  std::string bookPath;
  int64_t bookId = 0;  // 0 if unresolved when recorded offline
  std::string readerDocId;
  std::string title;
  std::string author;
  std::string isbn;
  int64_t startedAt = 0;  // Unix UTC seconds (0 if recorded offline before clock sync)
  int64_t endedAt = 0;    // Unix UTC seconds (0 if recorded offline before clock sync)
  uint32_t activeSeconds = 0;
  uint32_t pausedSeconds = 0;
  uint16_t startProgressBp = 0;  // 0..10000
  uint16_t endProgressBp = 0;    // 0..10000
  std::string timezone;          // IANA timezone (empty = use profile timezone)
  bool publishToFeed = true;
  bool uploaded = false;
};

// Cloud library entry cached in /.crosspoint/readwise_library.json.
enum class ReadingShelf : uint8_t {
  Unknown = 0,
  CurrentlyReading = 1,
  Library = 2,
};

struct CloudBook {
  std::string readerDocId;
  int64_t bookId = 0;
  std::string title;
  std::string author;
  float readingProgress = 0.0f;  // 0..1
  int32_t wordCount = 0;
  std::string localPath;  // non-empty if already downloaded on SD
  ReadingShelf shelf = ReadingShelf::Unknown;
  bool drmProtected = false;
};

// Sidecar helpers (<bookPath>.readwise.json)
std::string sidecarPathForBook(const std::string& bookPath);
bool loadBookSidecar(const std::string& bookPath, BookSidecar& out);
bool saveBookSidecar(const std::string& bookPath, const BookSidecar& sidecar);

// Active session checkpoint (/.crosspoint/readwise_active_session.json)
// Saved silently in the background every couple of minutes while reading so a
// sudden power loss never loses reading time or progress.
bool saveActiveSessionCheckpoint(const QueuedSession& session);
void clearActiveSessionCheckpoint();
// If a previous reading session was interrupted by battery death/crash, move it
// into the upload queue on next boot.
bool recoverActiveSessionCheckpoint();

// Durable upload queue (/.crosspoint/readwise_sessions_queue.jsonl)
bool enqueueSession(const QueuedSession& session);
bool hasPendingSessions();
bool loadPendingSessions(std::vector<QueuedSession>& out, size_t maxCount = 50);
// Rewrites the queue keeping only entries whose index was NOT marked accepted.
bool markSessionsUploaded(const std::vector<size_t>& acceptedIndices);
// Removes queued sessions for bookPath (and any stray zero-progress entries).
bool dropPendingSessionsForBook(const std::string& bookPath);
// Updates bookPath in queued sessions when a finished book moves folders.
void renamePendingSessionBook(const std::string& fromPath, const std::string& toPath);

// Cloud library cache (/.crosspoint/readwise_library.json)
bool loadCloudLibraryCache(std::vector<CloudBook>& out);
bool saveCloudLibraryCache(const std::vector<CloudBook>& books);
bool isCurrentlyReading(const CloudBook& book);
// Orders Currently Reading books alphabetically first, then all remaining Library books alphabetically
// (stripping leading articles "the "/"an "/"a ").
void sortCloudBooks(std::vector<CloudBook>& books);

// Durable cross-book highlight upload list (/.crosspoint/readwise_pending_highlights.txt)
bool notePendingHighlightBook(const std::string& bookPath);
bool hasPendingHighlightBooks();
bool loadPendingHighlightBooks(std::vector<std::string>& out, size_t maxCount = 64);
bool removePendingHighlightBooks(const std::vector<std::string>& donePaths);
void renamePendingHighlightBook(const std::string& fromPath, const std::string& toPath);

// Formatting & timezone utilities
std::string formatIso8601Utc(int64_t epochSeconds);
std::string currentIanaTimezone();

}  // namespace readwise
