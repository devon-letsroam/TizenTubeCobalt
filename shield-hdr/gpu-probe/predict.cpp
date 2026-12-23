// Replay real VP9 motion instructions on Tegra. FFmpeg supplies the stream
// parser, decoded references and the expected predictors before IDCT addition.
#include "predict.h"

#include <GLES3/gl31.h>

#include <array>
#include <map>

#include "ivf.h"
#include "offscreen.h"
#include "softdec.h"

struct Tile {
  int x, y, mx, my;
};
struct Batch {
  int weights[128];
  std::vector<Tile> commands;
  std::vector<uint16_t> reference;
};
using Plane = const uint8_t*;
static std::map<Plane, GLuint> textures;
static std::map<std::pair<Plane, int>, Batch> batches;
static bool capture;

extern "C" void record_predictor(Plane src, int stride, int w, int h, int x,
                                 int y, int bw, int bh, int mx, int my,
                                 int filter, const int16_t* taps, Plane cpu,
                                 int step) {
  if (!capture || bw < 16 || bh < 16 || x + 16 > w || y + 16 > h) return;
  auto& tex = textures[src];
  if (!tex) {
    require(w > 0 && w <= 3840 && h > 0 && h <= 2160 && stride >= w * 2 &&
                !(stride & 1),
            "reference size");
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R16UI, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / 2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED_INTEGER,
                    GL_UNSIGNED_SHORT, src);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    check(glGetError() == GL_NO_ERROR, "upload reference");
  }
  auto& b = batches[{src, filter}];
  if (b.commands.empty()) std::copy_n(taps, 128, b.weights);
  for (int j = 0; j + 16 <= bh && y + j + 16 <= h; j += 16)
    for (int i = 0; i + 16 <= bw && x + i + 16 <= w; i += 16) {
      b.commands.push_back({x + i, y + j, mx, my});
      for (int r = 0; r < 16; r++) {
        auto line = reinterpret_cast<const uint16_t*>(cpu + (j + r) * step) + i;
        b.reference.insert(b.reference.end(), line, line + 16);
      }
    }
}

void replay(GLuint program, int frame, int w, int h) {
  std::vector<Tile> cmds;
  for (auto& [key, b] : batches)
    cmds.insert(cmds.end(), b.commands.begin(), b.commands.end());
  if (cmds.empty()) return;
  const auto bytes = cmds.size() * 512;
  require(bytes <= size_t(w) * h * 3, "too many samples");
  GLuint buffers[2];
  glGenBuffers(2, buffers);
  constexpr GLenum target = GL_SHADER_STORAGE_BUFFER;
  glBindBuffer(target, buffers[0]);
  glBufferData(target, cmds.size() * sizeof(Tile), cmds.data(), GL_STATIC_DRAW);
  glBindBufferBase(target, 0, buffers[0]);
  glBindBuffer(target, buffers[1]);
  glBufferData(target, bytes, nullptr, GL_STREAM_READ);
  glBindBufferBase(target, 1, buffers[1]);
  GLint taps = glGetUniformLocation(program, "taps[0]"),
        base = glGetUniformLocation(program, "baseCmd");
  std::vector<double> times;
  glFinish();
  for (int k = -2; k < 9; k++) {
    auto start = Clock::now();
    int count = 0;
    for (auto& [key, b] : batches) {
      glBindTexture(GL_TEXTURE_2D, textures.at(key.first));
      glUniform4iv(taps, 32, b.weights);
      glUniform1i(base, count);
      glDispatchCompute(b.commands.size(), 1, 1);
      count += b.commands.size();
    }
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT |
                    GL_BUFFER_UPDATE_BARRIER_BIT);
    glFinish();
    check(glGetError() == GL_NO_ERROR, "predict");
    if (k >= 0)
      times.push_back(
          std::chrono::duration<double, std::milli>(Clock::now() - start)
              .count());
  }
  glBindBuffer(target, buffers[1]);
  auto out = static_cast<const uint16_t*>(
      glMapBufferRange(target, 0, bytes, GL_MAP_READ_BIT));
  check(out, "read predictors");
  for (auto& [key, b] : batches) {
    for (size_t i = 0; i < b.reference.size(); i++)
      if (b.reference[i] != out[i]) {
        const auto& t = b.commands[i / 256];
        fprintf(stderr,
                "frame %d tile %d,%d mv %d,%d sample %zu expected %u got %u\n",
                frame, t.x, t.y, t.mx, t.my, i % 256, b.reference[i], out[i]);
        require(false, "prediction mismatch");
      }
    out += b.reference.size();
  }
  check(glUnmapBuffer(target), "unmap");
  glDeleteBuffers(2, buffers);
  std::sort(times.begin(), times.end());
  printf(
      "Frame %d: %zu verified 10-bit samples (%.1f%% of YUV420), %zu groups, "
      "%.3f ms median GPU prediction\n",
      frame, bytes / 2, 100. * bytes / (w * h * 3), batches.size(), times[4]);
  for (auto& [key, tex] : textures) glDeleteTextures(1, &tex);
  textures.clear();
  batches.clear();
}
int main(int argc, char** argv) {
  setbuf(stdout, nullptr);
  require(argc >= 2, "clip path required");
  int w, h;
  auto packets = readClip(argv[1], w, h);
  Offscreen target(w, h);
  glActiveTexture(GL_TEXTURE0);
  GLuint cs = glCreateShader(GL_COMPUTE_SHADER), program = glCreateProgram();
  glShaderSource(cs, 1, &shader, nullptr);
  glCompileShader(cs);
  GLint ok;
  char log[4096]{};
  glGetShaderiv(cs, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    glGetShaderInfoLog(cs, sizeof log, nullptr, log);
    require(false, log);
  }
  glAttachShader(program, cs);
  glLinkProgram(program);
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    glGetProgramInfoLog(program, sizeof log, nullptr, log);
    require(false, log);
  }
  glUseProgram(program);
  // One decoder thread keeps callbacks on this GL context.
  SdOptions opts = {1, 0, 1, 0, nullptr};
  char msg[128]{};
  auto* dec = sd_open(SD_CODEC_VP9, &opts, msg, sizeof(msg));
  require(dec, msg);
  int runs = 0;
  for (int i = 0; i < std::min<int>(packets.size(), 36); i++) {
    capture = i % 8 == 3;
    auto& pk = packets[i];
    require(sd_send(dec, pk.data(), pk.size(), i) == SD_OK, sd_last_error(dec));
    SdPicture pic;
    while (sd_receive(dec, &pic) == SD_OK) {
      require(pic.bit_depth == 10 && pic.chroma_420 && pic.width == w &&
                  pic.height == h,
              "10-bit 4:2:0 only");
      sd_release_picture(dec, &pic);
    }
    if (!batches.empty()) {
      replay(program, i, w, h);
      runs++;
    }
  }
  sd_close(dec);
  require(runs > 0, "no eligible inter blocks");
}
