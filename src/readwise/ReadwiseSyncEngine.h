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

// What the in-reader sync decided about reading position.
enum class ProgressOutcome : uint8_t {
  InSync = 0,  // this device and Readwise already agree
  Pushed = 1,  // this device's position was sent to Readwise
  Pull = 2,    // Readwise is ahead: jump to remoteProgress (caller applies it)
  Choose = 3,  // positions differ: caller asks the user to push or pull
};

struct BookSyncResult {
  SyncStatus status = SyncStatus::Skipped;
  int sessionsUploaded = 0;
  int highlightsUploaded = 0;
  float localProgress = 0.0f;
  float remoteProgress = -1.0f;  // <0 if unavailable
  float remoteBaseline = -1.0f;  // floor held on Readwise Books (<0 if unavailable)
  ProgressOutcome progressOutcome = ProgressOutcome::InSync;
  int64_t bookId = 0;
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

// Executes Readwise Books sync on sleep: uploads queued reading sessions, pushes the
// reading position when this device moved and Readwise did not pass it, and uploads
// pending highlights. A book that was opened but not read is skipped. The lock-screen
// sync never pulls and never moves Readwise backward past a newer remote position.
// Caller must have Wi-Fi connected (and FrameBufferLoan held on C3).
SyncStatus syncOnSleep();

// Full sync for an open EPUB: uploads queued sessions + highlights, then reconciles
// reading position. In Auto mode it pushes or reports a pull for whichever side is
// ahead. With promptForProgress, or when Settings is Manual, it reports Choose when
// Readwise has a recorded position and leaves the decision to the caller.
BookSyncResult syncBook(const std::string& bookPath, const std::string& title, const std::string& author,
                        const std::string& isbn, float localProgress, bool promptForProgress);

// Sends this device's position (and queued sessions for bookPath) to Readwise after
// the user chose "push".
bool pushChosenProgress(const std::string& bookPath, float localProgress, float knownRemoteBaseline = -1.0f,
                        int* sessionsUploadedOut = nullptr);

// Records the positions both sides hold after a pull so later syncs can tell who moved.
// landedLocalProgress is where this device actually ended up.
void notePulledProgress(const std::string& bookPath, float remoteProgress, float landedLocalProgress);

// Uploads all pending sessions in the queue (used from Settings -> Sync Now).
SyncStatus syncQueuedSessionsOnly(int* uploadedCountOut = nullptr);

}  // namespace readwise
