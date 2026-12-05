#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

inline constexpr int O_WRONLY = 1, O_CREAT = 2, O_TRUNC = 4, O_APPEND = 8, O_RDWR = 16, O_AT_END = 32;

namespace fake {
struct Node {
  std::vector<uint8_t> bytes;
  bool directory = false;
};
inline std::map<std::string, std::shared_ptr<Node>> files;
inline void add(const std::string& path, const std::string& content) {
  auto node = std::make_shared<Node>();
  node->bytes.assign(content.begin(), content.end());
  files[path] = std::move(node);
}
inline void clear() { files.clear(); }
}  // namespace fake

class HalFile {
 public:
  std::shared_ptr<fake::Node> node;
  size_t pos = 0;

  explicit operator bool() const { return node != nullptr; }
  bool isDirectory() const { return node && node->directory; }
  size_t size() const { return node ? node->bytes.size() : 0; }
  bool truncate(size_t size) {
    if (!node) return false;
    if (size < node->bytes.size()) node->bytes.resize(size);
    if (pos > node->bytes.size()) pos = node->bytes.size();
    return true;
  }
  void close() { node.reset(); }
  bool seek(size_t offset) {
    if (!node) return false;
    pos = std::min(offset, node->bytes.size());
    return true;
  }
  int read(void* out, size_t size) {
    if (!node || pos >= node->bytes.size()) return 0;
    const size_t n = std::min(size, node->bytes.size() - pos);
    if (n > 0) std::memcpy(out, node->bytes.data() + pos, n);
    pos += n;
    return static_cast<int>(n);
  }
  size_t write(const uint8_t* data, size_t size) {
    if (!node || size == 0) return 0;
    node->bytes.resize(std::max(node->bytes.size(), pos + size));
    std::memcpy(node->bytes.data() + pos, data, size);
    pos += size;
    return size;
  }
  size_t write(const void* data, size_t size) { return write(static_cast<const uint8_t*>(data), size); }
};

class HalStorage {
 public:
  static HalStorage& getInstance() {
    static HalStorage instance;
    return instance;
  }
  void clear() { fake::clear(); }
  bool exists(const char* path) const { return fake::files.count(path) != 0; }
  bool mkdir(const char* path) {
    if (!exists(path)) fake::add(path, "");
    fake::files[path]->directory = true;
    return true;
  }
  HalFile open(const char* path) {
    HalFile file;
    const auto it = fake::files.find(path);
    if (it != fake::files.end()) file.node = it->second;
    return file;
  }
  HalFile open(const char* path, int flags) {
    if (!exists(path) && (flags & O_CREAT)) fake::add(path, "");
    auto file = open(path);
    if (file && (flags & O_TRUNC)) file.node->bytes.clear();
    if (file && (flags & (O_APPEND | O_AT_END))) file.pos = file.node->bytes.size();
    return file;
  }
  bool openFileForRead(const char*, const char* path, HalFile& file) {
    file = open(path);
    return bool(file);
  }
  bool openFileForRead(const char* mod, const std::string& path, HalFile& file) {
    return openFileForRead(mod, path.c_str(), file);
  }
  bool openFileForWrite(const char*, const char* path, HalFile& file) {
    fake::add(path, "");
    file = open(path);
    return bool(file);
  }
  bool openFileForWrite(const char* mod, const std::string& path, HalFile& file) {
    return openFileForWrite(mod, path.c_str(), file);
  }
  bool remove(const char* path) { return fake::files.erase(path) != 0; }
  bool replaceFile(const char* src, const char* dst) {
    const auto it = fake::files.find(src);
    if (it == fake::files.end()) return false;
    fake::files[dst] = it->second;
    fake::files.erase(it);
    return true;
  }
};

#define Storage HalStorage::getInstance()
