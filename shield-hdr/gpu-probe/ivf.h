#pragma once
#include <vector>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <chrono>

using Packets = std::vector<std::vector<uint8_t>>;
using Clock = std::chrono::steady_clock;
constexpr int warmup = 10;

inline void require(bool ok, const char* reason) {
  if (!ok) {
    fprintf(stderr, "Failed: %s\n", reason);
    // Never unwind the GL context or destroy the pool while the other thread is running.
    std::_Exit(1);
  }
}

inline uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

inline Packets readClip(const char* path, int& w, int& h, bool allowStartupSizes = false) {
  FILE* file = fopen(path, "rb");
  require(file, "open clip");
  uint8_t head[32];
  require(fread(head, 1, 32, file) == 32 && memcmp(head, "DKIF\0\0\x20\0VP90", 12) == 0 &&
              le32(head + 16) && le32(head + 20),
          "expected a VP9 IVF v0 header with a timebase");
  w = head[12] + head[13] * 256;
  h = head[14] + head[15] * 256;
  const bool startup = (w == 2160 && h == 3840) || (w == 1440 && h == 2560) ||
                       (w == 1080 && h == 1920) || (w == 720 && h == 1280) ||
                       (w == h && (h == 2160 || h == 1440 || h == 1080 || h == 720)) ||
                       (w == 1920 && h == 1080) || (w == 1280 && h == 720) ||
                       (w == 854 && h == 480) || (w == 640 && h == 360) ||
                       (w == 426 && h == 240) || (w == 256 && h == 144);
  require((w == 3840 && h == 2160) || (w == 2560 && h == 1440) ||
              (allowStartupSizes && startup), "unsupported IVF dimensions");
  const auto count = le32(head + 24);
  require(count > warmup && count <= 600, "expected 11 to 600 frames");
  Packets packets;
  size_t total = 32;
  while (packets.size() < count) {
    require(fread(head, 1, 12, file) == 12, "short IVF packet header");
    size_t size = le32(head);
    total += 12 + size;
    require(size && size <= 16 * 1024 * 1024 && total <= 64 * 1024 * 1024,
            "invalid IVF packet length");
    packets.emplace_back(size);
    require(fread(packets.back().data(), 1, size, file) == size, "short IVF packet");
  }
  require(fgetc(file) == EOF && !ferror(file), "unexpected IVF trailing data");
  fclose(file);
  return packets;
}
