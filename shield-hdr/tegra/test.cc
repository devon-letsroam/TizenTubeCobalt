// SPDX-License-Identifier: LGPL-2.1-or-later
// Offscreen VP9 probe. Build with -DREFERENCE for the unmodified CPU decoder.
#include "../gpu-probe/ivf.h"
#include <algorithm>
#include <arm_acle.h>
#include <cerrno>
#include <ctime>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
}
#ifndef REFERENCE
#include "runtime.h"
#endif

namespace {
#ifdef REFERENCE
constexpr const char* pipeline = "CPU reference";
constexpr const char* dumpPath = "ref.yuv";
#else
constexpr const char* pipeline = "Tegra translator";
constexpr const char* dumpPath = "gpu.yuv";
#endif
constexpr const char* usage =
    "test clip.ivf [--crc] [--dump N] [--limit N] [--decode-only] [--runs N] [--threads N]";

struct Options {
  int dump = 0, limit = 600, runs = 1, threads = 4;
  bool crc = false, decodeOnly = false;
};

Options parse(int argc, char** argv) {
  require(argc >= 2, usage);
  Options opts;
  for (int i = 2; i < argc; ++i) {
    const char* flag = argv[i];
    if (!strcmp(flag, "--crc")) {
      opts.crc = true;
    } else if (!strcmp(flag, "--decode-only")) {
      opts.decodeOnly = true;
    } else {
      require(++i < argc, usage);
      char* end = nullptr;
      const long n = strtol(argv[i], &end, 10);
      require(*end == 0 && n > 0 && n <= 18000, usage);
      if (!strcmp(flag, "--dump")) opts.dump = n;
      else if (!strcmp(flag, "--limit") && n <= 600) opts.limit = n;
      else if (!strcmp(flag, "--runs") && n <= 30) opts.runs = n;
      else if (!strcmp(flag, "--threads") && n <= 12) opts.threads = n;
      else require(false, usage);
    }
  }
  return opts;
}

void check(int status) {
  if (status >= 0) return;
  char message[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(status, message, sizeof(message));
  require(false, message);
}

// Read visible rows only. Both implementations dump conventional planar
// yuv420p10le, even though U and V share each row in the Vulkan image.
void inspect(const AVFrame* frame, const Options& opts, int index, void* opaque) {
  const bool dump = opts.dump == index;
  if (!opts.crc && !dump) return;
  const int w = frame->width, h = frame->height;
#ifdef REFERENCE
  (void)opaque;
  const uint8_t* planes[] = {frame->data[0], frame->data[1], frame->data[2]};
  const int* strides = frame->linesize;
#else
  const auto* y = reinterpret_cast<const uint8_t*>(gpu_readback(opaque));
  require(y, "GPU readback failed");
  const int pitch = (w + 7) & ~7;
  const auto* u = y + 2 * pitch * ((h + 7) & ~7);
  const uint8_t* planes[] = {y, u, u + pitch};
  const int strides[] = {2 * pitch, 2 * pitch, 2 * pitch};
#endif
  FILE* file = dump ? fopen(dumpPath, "wb") : nullptr;
  require(!dump || file, "open frame dump");
  // Match the other GPU probes' raw CRC-32C accumulator, seeded with zero.
  uint32_t crc[3]{};
  for (int c = 0; c < 3; ++c) {
    const int rows = c ? (h + 1) / 2 : h;
    const size_t bytes = c ? (w + 1) & ~1 : 2 * w;
    require(planes[c] && strides[c] >= int(bytes), "invalid picture layout");
    for (int row = 0; row < rows; ++row) {
      const uint8_t* line = planes[c] + row * strides[c];
      if (file) require(fwrite(line, 1, bytes, file) == bytes, "write frame dump");
      if (opts.crc) {
        size_t i = 0;
        for (; i + 8 <= bytes; i += 8) {
          uint64_t word;
          memcpy(&word, line + i, sizeof(word));
          crc[c] = __crc32cd(crc[c], word);
        }
        for (; i < bytes; ++i) crc[c] = __crc32cb(crc[c], line[i]);
      }
    }
  }
  if (file) require(fclose(file) == 0, "finish frame dump");
  if (opts.crc) printf("frame %d %08x %08x %08x\n", index, crc[0], crc[1], crc[2]);
}
}  // namespace

int main(int argc, char** argv) {
  setbuf(stdout, nullptr);
  const auto opts = parse(argc, argv);
  int w, h;
  const auto packets = readClip(argv[1], w, h, true);
  const int perRun = std::min(int(packets.size()), opts.limit);
  require(opts.dump <= perRun * opts.runs, "dump index exceeds visible frame count");
  const auto* codec = avcodec_find_decoder(AV_CODEC_ID_VP9);
  require(codec, "VP9 decoder missing");
  auto* dec = avcodec_alloc_context3(codec);
  auto* packet = av_packet_alloc();
  auto* frame = av_frame_alloc();
  require(dec && packet && frame, "allocation");
  dec->max_pixels = int64_t((w + 63) & ~63) * ((h + 63) & ~63);
  dec->thread_count = opts.threads;
  dec->thread_type = FF_THREAD_SLICE;
  dec->err_recognition = AV_EF_EXPLODE;
#ifndef REFERENCE
  dec->opaque = gpu_create(w, h, opts.crc || opts.dump != 0, opts.decodeOnly);
  require(dec->opaque, "create translator");
#endif
  check(avcodec_open2(dec, codec, nullptr));
  require(opts.threads == 1 || dec->active_thread_type == FF_THREAD_SLICE, "no slice threading");
  printf("%s %dx%d VP9, %d threads, %d run(s)%s\n", pipeline, w, h, opts.threads,
         opts.runs, opts.crc || opts.dump ? ", timing includes verification" : "");

  int count = 0;
  auto finish = [&]() {
#ifndef REFERENCE
    gpu_drain(dec->opaque);
#endif
  };
  const auto cpu = clock();
  const auto start = Clock::now();
  auto steady = start;
  auto receive = [&](bool draining) {
    for (;;) {
      const int status = avcodec_receive_frame(dec, frame);
      if (status == (draining ? AVERROR_EOF : AVERROR(EAGAIN))) return;
      check(status);
      require(frame->width == w && frame->height == h && frame->format == AV_PIX_FMT_YUV420P10LE,
              "expected fixed-size 10-bit 4:2:0");
      require(!(frame->flags & AV_FRAME_FLAG_CORRUPT) && !frame->decode_error_flags, "corrupt frame");
      inspect(frame, opts, ++count, dec->opaque);
      av_frame_unref(frame);
      if (count == warmup) {
        finish();
        steady = Clock::now();
      }
    }
  };
  for (int run = 0; run < opts.runs; ++run) {
    for (int i = 0; i < perRun; ++i) {
      const auto& bytes = packets[i];
      check(av_new_packet(packet, int(bytes.size())));
      memcpy(packet->data, bytes.data(), bytes.size());
      packet->pts = run * perRun + i;
      check(avcodec_send_packet(dec, packet));
      av_packet_unref(packet);
      receive(false);
    }
    check(avcodec_send_packet(dec, nullptr));
    receive(true);
    require(count == (run + 1) * perRun, "expected one visible frame per packet");
    if (run + 1 < opts.runs) avcodec_flush_buffers(dec);
  }
  finish();
  const auto end = Clock::now();
  const double cpuMs = 1000.0 * (clock() - cpu) / CLOCKS_PER_SEC;
  printf("%d visible frames, %.2f fps overall, ", count,
         count / std::chrono::duration<double>(end - start).count());
  if (count > warmup)
    printf("%.2f fps after %d warmup, ",
           (count - warmup) / std::chrono::duration<double>(end - steady).count(), warmup);
  else
    printf("no post-warmup frames, ");
  printf("%.2f ms CPU/frame\n", cpuMs / count);
  av_frame_free(&frame);
  av_packet_free(&packet);
#ifndef REFERENCE
  void* opaque = dec->opaque;
#endif
  avcodec_free_context(&dec);
#ifndef REFERENCE
  gpu_destroy(opaque);
#endif
  return 0;
}
