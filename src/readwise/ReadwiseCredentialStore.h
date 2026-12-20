#pragma once

#include <ArduinoJson.h>
#include <PersistableStore.h>

#include <cstdint>
#include <string>

// Stores the user's Readwise personal access token and Readwise Books sync
// preferences on the SD card (/.crosspoint/readwise.json). The token is
// XOR-obfuscated with the device secret and base64-encoded before writing.
class ReadwiseCredentialStore : public PersistableStore<ReadwiseCredentialStore> {
 private:
  std::string token;
  bool syncOnSleep = true;
  bool publishToFeed = true;
  bool syncHighlights = true;
  uint8_t progressSyncMode = PROGRESS_SYNC_AUTO;
  int64_t lastSyncEpoch = 0;

  ReadwiseCredentialStore() = default;
  ~ReadwiseCredentialStore() = default;

  friend class PersistableStore<ReadwiseCredentialStore>;

 public:
  // How the reader-menu sync reconciles reading position with Readwise.
  // Auto moves to whichever side is further ahead; Manual always asks push or pull.
  static constexpr uint8_t PROGRESS_SYNC_AUTO = 0;
  static constexpr uint8_t PROGRESS_SYNC_MANUAL = 1;

  static const char* getFilePath() { return "/.crosspoint/readwise.json"; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);

  void setToken(const std::string& newToken);
  void clearToken();
  const std::string& getToken() const { return token; }
  bool hasToken() const { return !token.empty(); }
  std::string getMaskedToken() const;
  std::string getAuthHeader() const;

  void setSyncOnSleep(bool enabled) { syncOnSleep = enabled; }
  bool getSyncOnSleep() const { return syncOnSleep; }

  void setPublishToFeed(bool enabled) { publishToFeed = enabled; }
  bool getPublishToFeed() const { return publishToFeed; }

  void setSyncHighlights(bool enabled) { syncHighlights = enabled; }
  bool getSyncHighlights() const { return syncHighlights; }

  void setProgressSyncMode(uint8_t mode) { progressSyncMode = mode == PROGRESS_SYNC_MANUAL ? mode : PROGRESS_SYNC_AUTO; }
  uint8_t getProgressSyncMode() const { return progressSyncMode; }
  bool isProgressSyncManual() const { return progressSyncMode == PROGRESS_SYNC_MANUAL; }

  void setLastSyncEpoch(int64_t epoch) { lastSyncEpoch = epoch; }
  int64_t getLastSyncEpoch() const { return lastSyncEpoch; }
};

#define READWISE_STORE ReadwiseCredentialStore::getInstance()
