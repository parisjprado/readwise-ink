#include "ReadwiseReaderListParser.h"

#include <StreamingJsonParser.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>

namespace readwise {
namespace {

void storeKey(char* dst, const size_t cap, const char* key, const size_t len) {
  if (len == 0 || len >= cap) {
    dst[0] = '\0';
    return;
  }
  memcpy(dst, key, len);
  dst[len] = '\0';
}

bool parseFloatToken(const char* value, const size_t len, float& out) {
  if (len == 0) return false;
  char buf[32];
  const size_t n = std::min(len, sizeof(buf) - 1);
  memcpy(buf, value, n);
  buf[n] = '\0';
  char* end = nullptr;
  const float v = std::strtof(buf, &end);
  if (end == buf) return false;
  out = v;
  return true;
}

bool parseInt32Token(const char* value, const size_t len, int32_t& out) {
  if (len == 0) return false;
  char buf[32];
  const size_t n = std::min(len, sizeof(buf) - 1);
  memcpy(buf, value, n);
  buf[n] = '\0';
  char* end = nullptr;
  const long long v = std::strtoll(buf, &end, 10);
  if (end == buf) return false;
  out = static_cast<int32_t>(std::clamp<long long>(v, 0, INT32_MAX));
  return true;
}

}  // namespace

ReadwiseReaderListParser::ReadwiseReaderListParser(std::vector<CloudBook>& out, const size_t maxBooks)
    : out(out), maxBooks(maxBooks) {
  JsonCallbacks cb = {};
  cb.ctx = this;
  cb.onKey = &ReadwiseReaderListParser::onKeyCb;
  cb.onString = &ReadwiseReaderListParser::onStringCb;
  cb.onStringPrefix = &ReadwiseReaderListParser::onStringPrefixCb;
  cb.onNumber = &ReadwiseReaderListParser::onNumberCb;
  cb.onBool = &ReadwiseReaderListParser::onBoolCb;
  cb.onNull = &ReadwiseReaderListParser::onNullCb;
  cb.onObjectStart = &ReadwiseReaderListParser::onObjectStartCb;
  cb.onObjectEnd = &ReadwiseReaderListParser::onObjectEndCb;
  cb.onArrayStart = &ReadwiseReaderListParser::onArrayStartCb;
  cb.onArrayEnd = &ReadwiseReaderListParser::onArrayEndCb;
  parser.reset(new (std::nothrow) StreamingJsonParser(cb));
}

ReadwiseReaderListParser::~ReadwiseReaderListParser() = default;

bool ReadwiseReaderListParser::feed(const char* data, const size_t len) {
  if (!parser) return false;
  parser->feed(data, len);
  return !parser->hasError();
}

bool ReadwiseReaderListParser::hasError() const { return !parser || parser->hasError(); }

void ReadwiseReaderListParser::onKeyCb(void* ctx, const char* key, const size_t len) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->depth == 1) {
    storeKey(self->rootKey, sizeof(self->rootKey), key, len);
  } else if (self->inResultItem && self->depth == 3) {
    storeKey(self->itemKey, sizeof(self->itemKey), key, len);
  }
}

void ReadwiseReaderListParser::handleStringValue(const char* value, const size_t len, const bool isPrefix) {
  if (depth == 1) {
    if (!isPrefix && strcmp(rootKey, "nextPageCursor") == 0) {
      nextCursor.assign(value, len);
    }
    rootKey[0] = '\0';
    return;
  }
  if (!inResultItem || depth != 3) return;

  if (strcmp(itemKey, "raw_source_url") == 0) {
    // Only presence/non-emptiness is needed for DRM detection; never copy S3 URL bytes.
    if (len > 0) hasRawSourceUrl = true;
  } else if (strcmp(itemKey, "parent_id") == 0) {
    if (len > 0) hasParentId = true;
  } else if (!isPrefix) {
    if (strcmp(itemKey, "id") == 0) {
      current.readerDocId.assign(value, len);
    } else if (strcmp(itemKey, "title") == 0) {
      current.title.assign(value, len);
    } else if (strcmp(itemKey, "author") == 0) {
      current.author.assign(value, len);
    }
  }
  itemKey[0] = '\0';
}

void ReadwiseReaderListParser::onStringCb(void* ctx, const char* value, const size_t len) {
  static_cast<ReadwiseReaderListParser*>(ctx)->handleStringValue(value, len, false);
}

void ReadwiseReaderListParser::onStringPrefixCb(void* ctx, const char* value, const size_t len) {
  static_cast<ReadwiseReaderListParser*>(ctx)->handleStringValue(value, len, true);
}

void ReadwiseReaderListParser::onNumberCb(void* ctx, const char* value, const size_t len) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->depth == 1) {
    self->rootKey[0] = '\0';
    return;
  }
  if (!self->inResultItem || self->depth != 3) return;

  if (strcmp(self->itemKey, "reading_progress") == 0) {
    float p = 0.0f;
    if (parseFloatToken(value, len, p)) {
      self->current.readingProgress = std::clamp(p, 0.0f, 1.0f);
    }
  } else if (strcmp(self->itemKey, "word_count") == 0) {
    int32_t wc = 0;
    if (parseInt32Token(value, len, wc)) {
      self->current.wordCount = wc;
    }
  } else if (strcmp(self->itemKey, "parent_id") == 0) {
    self->hasParentId = true;
  }
  self->itemKey[0] = '\0';
}

void ReadwiseReaderListParser::onBoolCb(void* ctx, bool) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->depth == 1) {
    self->rootKey[0] = '\0';
  } else if (self->inResultItem && self->depth == 3) {
    self->itemKey[0] = '\0';
  }
}

void ReadwiseReaderListParser::onNullCb(void* ctx) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->depth == 1) {
    self->rootKey[0] = '\0';
  } else if (self->inResultItem && self->depth == 3) {
    self->itemKey[0] = '\0';
  }
}

void ReadwiseReaderListParser::onObjectStartCb(void* ctx) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->depth == 0) {
    self->sawRootObject = true;
  } else if (self->inResultsArray && self->depth == 2) {
    self->inResultItem = true;
    self->hasParentId = false;
    self->hasRawSourceUrl = false;
    self->itemKey[0] = '\0';
    self->current = CloudBook{};
  }
  ++self->depth;
}

void ReadwiseReaderListParser::finishItem() {
  if (!hasParentId && !current.readerDocId.empty() && !current.title.empty() && out.size() < maxBooks) {
    current.drmProtected = !hasRawSourceUrl;
    out.push_back(std::move(current));
  }
  current = CloudBook{};
  inResultItem = false;
  hasParentId = false;
  hasRawSourceUrl = false;
  itemKey[0] = '\0';
}

void ReadwiseReaderListParser::onObjectEndCb(void* ctx) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->inResultItem && self->depth == 3) {
    self->finishItem();
  }
  if (self->depth > 0) --self->depth;
  if (self->depth == 1) {
    self->rootKey[0] = '\0';
  } else if (self->inResultItem && self->depth == 3) {
    self->itemKey[0] = '\0';
  }
}

void ReadwiseReaderListParser::onArrayStartCb(void* ctx) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->depth == 1 && strcmp(self->rootKey, "results") == 0) {
    self->inResultsArray = true;
  }
  ++self->depth;
}

void ReadwiseReaderListParser::onArrayEndCb(void* ctx) {
  auto* self = static_cast<ReadwiseReaderListParser*>(ctx);
  if (self->inResultsArray && self->depth == 2) {
    self->inResultsArray = false;
  }
  if (self->depth > 0) --self->depth;
  if (self->depth == 1) {
    self->rootKey[0] = '\0';
  } else if (self->inResultItem && self->depth == 3) {
    self->itemKey[0] = '\0';
  }
}

}  // namespace readwise
