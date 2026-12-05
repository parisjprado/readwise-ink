#pragma once

#include <CrossPointPosition.h>

#include <cstdint>
#include <string>

class Epub;

namespace readwise {

enum class SyncStatus : uint8_t {
  Skipped = 0,
  Success = 1,
  Failed = 2,
};

struct BookSyncResult {
  SyncStatus status = SyncStatus::Skipped;
  int sessionsUploaded = 0;
  int highlightsUploaded = 0;
  float localProgress = 0.0f;
  float remoteProgress = -1.0f;  // <0 if unavailable
  int64_t bookId = 0;
  std::string message;
};

// Sleep-sync lifecycle (mirrors CrossPoint's SyncOnSleep memory pattern so
// ESP32-C3 / Xteink X3 frees the reader before wolfSSL runs).
void noteSleepBook(const std::string& bookPath, const CrossPointPosition& position, float progressFraction);
void sleepBookMoved(const std::string& from, const std::string& to);
bool hasPendingSleepWork();
void clearSleepBook();

// Reads EPUB metadata (title, author, ISBN) and sidecar while framebuffer is
// available/loaned, before closing EPUB and starting TLS.
bool prepareSleepSync();

// Executes Readwise Books sync on sleep: uploads queued reading sessions,
// updates Reader EPUB progress, and uploads pending highlights.
// Caller must have Wi-Fi connected (and FrameBufferLoan held on C3).
SyncStatus syncOnSleep();

// Full manual sync for an open EPUB: uploads queued sessions + highlights,
// pushes current progress if ahead, and pulls latest remote progress from
// Readwise Books.
BookSyncResult syncBook(const std::string& bookPath, const std::string& title, const std::string& author,
                        const std::string& isbn, float localProgress);

// Uploads all pending sessions in the queue (used from Settings -> Sync Now).
SyncStatus syncQueuedSessionsOnly(int* uploadedCountOut = nullptr);

}  // namespace readwise
