#include "ReadwiseCredentialStore.h"

#include <Logging.h>
#include <ObfuscationUtils.h>

#include <algorithm>
#include <cctype>

namespace {
constexpr uint8_t CONFIG_VERSION = 1;

std::string trimWhitespace(const std::string& input) {
  size_t start = 0;
  while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) {
    ++start;
  }
  size_t end = input.size();
  while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
    --end;
  }
  return input.substr(start, end - start);
}
}  // namespace

void ReadwiseCredentialStore::toJson(JsonDocument& doc) const {
  doc["cfgVersion"] = CONFIG_VERSION;
  doc["token_obf"] = token.empty() ? "" : obfuscation::obfuscateToBase64(token);
  doc["syncOnSleep"] = syncOnSleep;
  doc["publishToFeed"] = publishToFeed;
  doc["syncHighlights"] = syncHighlights;
  doc["progressSyncMode"] = progressSyncMode;
  doc["lastSyncEpoch"] = lastSyncEpoch;
}

bool ReadwiseCredentialStore::fromJson(JsonVariantConst doc) {
  bool needsResave = false;
  const char* obf = doc["token_obf"] | "";
  if (obf[0] != '\0') {
    token = trimWhitespace(obfuscation::deobfuscateFromBase64(obf));
  } else {
    const char* plain = doc["token"] | "";
    token = trimWhitespace(plain);
    if (!token.empty()) {
      needsResave = true;
    }
  }

  syncOnSleep = doc["syncOnSleep"] | true;
  publishToFeed = doc["publishToFeed"] | true;
  syncHighlights = doc["syncHighlights"] | true;
  setProgressSyncMode(doc["progressSyncMode"] | PROGRESS_SYNC_AUTO);
  lastSyncEpoch = doc["lastSyncEpoch"] | static_cast<int64_t>(0);

  if (needsResave) {
    requestResave();
  }
  return true;
}

void ReadwiseCredentialStore::setToken(const std::string& newToken) {
  token = trimWhitespace(newToken);
}

void ReadwiseCredentialStore::clearToken() {
  token.clear();
  lastSyncEpoch = 0;
}

std::string ReadwiseCredentialStore::getMaskedToken() const {
  if (token.empty()) return "";
  if (token.size() <= 4) return "****";
  return "****" + token.substr(token.size() - 4);
}

std::string ReadwiseCredentialStore::getAuthHeader() const {
  if (token.empty()) return "";
  return "Token " + token;
}
