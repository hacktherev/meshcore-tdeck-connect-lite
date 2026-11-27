#pragma once
#include <cstdio>
#include <cstdint>
struct File {
  FILE* f = nullptr;
  explicit operator bool() const { return f != nullptr; }
  size_t read(uint8_t* b, size_t n) { return fread(b, 1, n, f); }
  size_t write(const uint8_t* b, size_t n) { return fwrite(b, 1, n, f); }
  void close() { if (f) fclose(f); f = nullptr; }
};
struct FS {
  bool begin(bool) { return true; }
  File open(const char* p, const char* m) { File x; std::string path = std::string("/tmp/fs") + p; x.f = fopen(path.c_str(), m[0]=='w' ? "wb" : "rb"); return x; }
};
static FS LittleFS;
