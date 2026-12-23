// Headless VP9 decode + shared Vulkan/GL presentation. No TV surface or audio.
#include "offscreen.h"
#include "softdec.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

void* tegra_views_create();
void tegra_views_close(void*);
bool tegra_stage(void*, const void* const[3], int, int, GLuint, GLuint);

#include "ivf.h"
#ifdef HYBRID
void finish_hybrid();
#endif
#ifdef CHECKSUM
#include <arm_acle.h>
void checksum(const SdPicture& pic) {
  printf("crc %lld", (long long)pic.pts);
  for (int i = 0; i < 3; ++i) {
    uint32_t crc = 0;
    const int size = pic.strides[i] * (pic.height >> (i != 0));
    for (int j = 0; j < size; j += 8) {
      uint64_t bits;
      memcpy(&bits, pic.planes[i] + j, 8);
      crc = __crc32cd(crc, bits);
    }
    printf(" %08x", crc);
  }
  printf("\n");
}
#endif

// A full queue blocks decode. Pictures are held through glFinish so the decoder
// cannot recycle them while the GPU reads them. A null picture marks EOF.
struct Queue {
  std::deque<SdPicture*> frames;
  std::mutex lock;
  std::condition_variable ready;
  void put(SdPicture* pic) {
    std::unique_lock l(lock);
    ready.wait(l, [&] { return frames.size() < 5; });
    frames.push_back(pic);
    ready.notify_one();
  }
  SdPicture* get() {
    std::unique_lock l(lock);
    ready.wait(l, [&] { return !frames.empty(); });
    auto* pic = frames.front();
    frames.pop_front();
    ready.notify_one();
    return pic;
  }
};

void decodeClip(const Packets& packets, Queue& queue, int w, int h) {
  char msg[256]{};
  SdOptions opts = {4, 0, 1, 0, nullptr};
  auto* dec = sd_open(SD_CODEC_VP9, &opts, msg, sizeof(msg));
  require(dec, msg);
  auto receive = [&](bool draining) {
    SdPicture pic;
    int status;
    while ((status = sd_receive(dec, &pic)) == SD_OK) {
      require(pic.width == w && pic.height == h && pic.bit_depth == 10 && pic.chroma_420,
              "expected fixed-size 10-bit 4:2:0 matching the IVF dimensions");
      for (int i = 0; i < 3; ++i)
        require(pic.planes[i] && pic.strides[i] == (i ? w : w * 2),
                "expected tightly packed planes");
      auto* frame = sd_detach_picture(dec, &pic);
      require(frame, "detach picture");
      queue.put(frame);
    }
    require(status == (draining ? SD_EOF : SD_AGAIN), sd_last_error(dec));
  };
  int index = 0;
  for (const auto& packet : packets) {
    int status;
    while ((status = sd_send(dec, packet.data(), packet.size(), index)) == SD_AGAIN) receive(false);
    require(status == SD_OK, sd_last_error(dec));
    receive(false);
    ++index;
  }
  require(sd_drain(dec) == SD_OK, sd_last_error(dec));
  receive(true);
  queue.put(nullptr);
#ifdef HYBRID
  finish_hybrid();
#endif
  sd_close(dec);
}

void draw(const Offscreen& target) {
  for (int i = 0; i < 2; ++i) {
    glActiveTexture(GL_TEXTURE1 + i);
    glBindTexture(GL_TEXTURE_2D, target.uv[2 + i]);
  }
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glFinish();
  require(glGetError() == GL_NO_ERROR, "draw");
}

void compareRgb(const Offscreen& target, const SdPicture& pic) {
  int w = pic.width, h = pic.height;
  std::vector<uint32_t> a(w * h), b(w * h);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, a.data());
  glUseProgram(target.p[1]);
  for (int i = 0; i < 3; i++) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, i ? target.uv[i - 1] : target.y);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, i ? w / 2 : w, i ? h / 2 : h, GL_RED_INTEGER,
                    GL_UNSIGNED_SHORT, pic.planes[i]);
  }
  draw(target);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, b.data());
  require(glGetError() == GL_NO_ERROR && a == b && a.front() != 0,
          "10-bit RGB mismatch or readback error");
  glUseProgram(target.p[2]);
}

int main(int argc, char** argv) {
  setbuf(stdout, nullptr);
#if defined(HYBRID) || defined(CHECKSUM)
  require(argc == 3, "mode flag");
#else
  require(argc == 2 || (argc == 3 && strcmp(argv[2], "--compare") == 0),
          "playback clip.ivf [--compare]");
#endif
  int w, h;
  auto packets = readClip(argv[1], w, h);
  Offscreen target(w, h);
  auto* views = tegra_views_create();
  require(views, "Tegra views");
  glUseProgram(target.p[2]);
  Queue queue;
  auto start = Clock::now(), steady = start;
  std::thread decode([&] { decodeClip(packets, queue, w, h); });
  int count = 0, checks = 0;
  double stageMs = 0, drawMs = 0;
  while (auto* pic = queue.get()) {
    auto begin = Clock::now();
    const void* planes[] = {pic->planes[0], pic->planes[1], pic->planes[2]};
    require(tegra_stage(views, planes, w, h, target.uv[0], target.uv[1]), "shared stage");
    auto mid = Clock::now();
    draw(target);
    auto end = Clock::now();
    stageMs += std::chrono::duration<double, std::milli>(mid - begin).count();
    drawMs += std::chrono::duration<double, std::milli>(end - mid).count();
#ifdef CHECKSUM
    checksum(*pic);
#endif
    if (argc == 3 && !strcmp(argv[2], "--compare") && count % 17 == 0) {
      compareRgb(target, *pic);
      ++checks;
    }
    sd_free_detached(pic);
    if (++count == warmup) steady = Clock::now();
  }
  auto end = Clock::now();
  decode.join();
  tegra_views_close(views);
  require(size_t(count) == packets.size(), "expected one displayed frame per IVF packet");
  if (checks) printf("%d RGB10 frames matched. Throughput includes comparison overhead.\n", checks);
  printf("%dx%d %d frames %.2f fps steady %.2f fps avg stage %.2fms draw %.2fms\n", w, h, count,
         count / std::chrono::duration<double>(end - start).count(),
         (count - warmup) / std::chrono::duration<double>(end - steady).count(), stageMs / count,
         drawMs / count);
}
