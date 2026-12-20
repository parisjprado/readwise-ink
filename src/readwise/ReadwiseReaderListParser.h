#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ReadwiseSessionQueue.h"

class StreamingJsonParser;

namespace readwise {

// Incrementally parses a Readwise Reader API v3 /list/ JSON page via
// StreamingJsonParser (heap-allocated so its 2 KB token buffer stays off the
// ESP32-C3 task stack). Collapses raw_source_url to a boolean on the fly so
// presigned S3 URLs are never retained in memory or spilled to SD.
class ReadwiseReaderListParser {
 public:
  ReadwiseReaderListParser(std::vector<CloudBook>& out, size_t maxBooks);
  ~ReadwiseReaderListParser();

  ReadwiseReaderListParser(const ReadwiseReaderListParser&) = delete;
  ReadwiseReaderListParser& operator=(const ReadwiseReaderListParser&) = delete;

  bool ready() const { return parser != nullptr; }
  bool feed(const char* data, size_t len);
  bool hasError() const;
  bool isComplete() const { return ready() && !hasError() && sawRootObject && depth == 0; }
  const std::string& nextPageCursor() const { return nextCursor; }

 private:
  static void onKeyCb(void* ctx, const char* key, size_t len);
  static void onStringCb(void* ctx, const char* value, size_t len);
  static void onStringPrefixCb(void* ctx, const char* value, size_t len);
  static void onNumberCb(void* ctx, const char* value, size_t len);
  static void onBoolCb(void* ctx, bool value);
  static void onNullCb(void* ctx);
  static void onObjectStartCb(void* ctx);
  static void onObjectEndCb(void* ctx);
  static void onArrayStartCb(void* ctx);
  static void onArrayEndCb(void* ctx);

  void handleStringValue(const char* value, size_t len, bool isPrefix);
  void finishItem();

  std::vector<CloudBook>& out;
  size_t maxBooks = 0;
  std::string nextCursor;
  std::unique_ptr<StreamingJsonParser> parser;

  uint16_t depth = 0;
  bool sawRootObject = false;
  bool inResultsArray = false;
  bool inResultItem = false;
  bool hasParentId = false;
  bool hasRawSourceUrl = false;
  char rootKey[24] = {};
  char itemKey[24] = {};
  CloudBook current;
};

}  // namespace readwise
