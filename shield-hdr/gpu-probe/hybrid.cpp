// Temporary offscreen decoder only. Use the same cached allocation for
// Vulkan prediction, FFmpeg residuals, future references and GL presentation.
#include "tegra_pool.cc"
#include "ivf.h"
#include <algorithm>
#include <bitset>
#include <vector>

namespace {
struct Tile {
  int x, y, mx, my;
};
struct Push {
  int start, offset, dst, width, height, kernel;
};
struct Plane {
  std::vector<Tile> groups[3];
  int offset, dst, w, h;
};
struct Jobs {
  unsigned mask;
  const uint8_t *dst, *src[8];
  const int16_t (*taps)[16][8];
  Plane planes[8][3];
  std::bitset<3840 * 2160 / 64> done;
};
thread_local Jobs jobs;

void checkVk(VkResult r) {
  if (r != VK_SUCCESS) {
    fprintf(stderr, "Vulkan error %d\n", r);
    std::_Exit(1);
  }
}
constexpr uint32_t spirv[] =
#include "motion.spv.h"
;
struct Engine {
  VkDevice dev;
  VkDescriptorSetLayout resources;
  VkDescriptorPool pool;
  VkDescriptorSet sets[8];
  VkPipelineLayout layout;
  VkPipeline pipeline;
  VkCommandPool commands;
  VkCommandBuffer cmd;
  VkFence fence;
  TegraFrame input;
  int frames = 0;
  size_t samples = 0;
  double ms = 0;

  explicit Engine(TegraDevice& d) : dev(d.device), input(d) {
    require(input.init(1024 * 1024), "allocate command buffer");
    VkDescriptorSetLayoutBinding fields[3]{};
    for (unsigned i = 0; i < 3; ++i)
      fields[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    si.bindingCount = 3;
    si.pBindings = fields;
    checkVk(vkCreateDescriptorSetLayout(dev, &si, nullptr, &resources));
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 24};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 8;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    checkVk(vkCreateDescriptorPool(dev, &pi, nullptr, &pool));
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &resources;
    for (auto& s : sets) checkVk(vkAllocateDescriptorSets(dev, &ai, &s));

    VkPushConstantRange args{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = li.pushConstantRangeCount = 1;
    li.pSetLayouts = &resources;
    li.pPushConstantRanges = &args;
    checkVk(vkCreatePipelineLayout(dev, &li, nullptr, &layout));
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = sizeof spirv;
    mi.pCode = spirv;
    VkShaderModule shader;
    checkVk(vkCreateShaderModule(dev, &mi, nullptr, &shader));
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout = layout;
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.pName = "main";
    ci.stage.module = shader;
    checkVk(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &pipeline));
    vkDestroyShaderModule(dev, shader, nullptr);
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    checkVk(vkCreateCommandPool(dev, &cp, nullptr, &commands));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = commands;
    ca.commandBufferCount = 1;
    checkVk(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    checkVk(vkCreateFence(dev, &fi, nullptr, &fence));
  }

  ~Engine() {
    printf("Vulkan prediction %d coded frames, %zu samples, %.2f ms/frame with sync\n",
           frames, samples, ms / std::max(frames, 1));
    vkDestroyFence(dev, fence, nullptr);
    vkDestroyCommandPool(dev, commands, nullptr);
    vkDestroyPipeline(dev, pipeline, nullptr);
    vkDestroyPipelineLayout(dev, layout, nullptr);
    vkDestroyDescriptorPool(dev, pool, nullptr);
    vkDestroyDescriptorSetLayout(dev, resources, nullptr);
  }

  // FFmpeg holds all references until after pass two. Do not touch any
  // slot before its ProgressFrame has finished its own reconstruction.
  static Slot* find(const uint8_t* plane) {
    std::lock_guard<std::mutex> lock(guard);
    for (const auto& s : slots)
      if (s && s->inUse && s->base == plane) return s.get();
    require(false, "no shared slot for reference");
    return nullptr;
  }
  void run() {
    const auto begin = Clock::now();
    Slot* dest = find(jobs.dst);
    auto range = [](TegraFrame* f) {
      return VkMappedMemoryRange{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr,
                                 f->memory, 0, VK_WHOLE_SIZE};
    };
    std::vector<VkMappedMemoryRange> ranges{range(&input), range(dest)};
    auto* weights = static_cast<int*>(input.base);
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 16; ++j)
        std::copy_n(jobs.taps[i][j], 8, weights + i * 128 + j * 8);
    auto* data = reinterpret_cast<Tile*>(weights + 384);
    checkVk(vkResetCommandPool(dev, commands, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(cmd, &bi));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    int count = 0;
    for (unsigned r = 0; r < 8; ++r) {
      if (!(jobs.mask & (1u << r))) continue;
      Slot* ref = find(jobs.src[r]);
      require(ref != dest, "alias");
      if (std::none_of(ranges.begin(), ranges.end(), [&](auto v){ return v.memory == ref->memory; }))
        ranges.push_back(range(ref));
      VkDescriptorBufferInfo info[] = {{input.buffer, 0, input.bytes},
                                       {ref->buffer, 0, ref->bytes},
                                       {dest->buffer, 0, dest->bytes}};
      VkWriteDescriptorSet writes[3]{};
      for (unsigned i = 0; i < 3; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = sets[r];
        writes[i].dstBinding = i;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].descriptorCount = 1;
        writes[i].pBufferInfo = info + i;
      }
      vkUpdateDescriptorSets(dev, 3, writes, 0, nullptr);
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, sets+r, 0, nullptr);
      for (auto& p : jobs.planes[r]) {
        for (int k = 0; k < 3; ++k) {
          auto& group = p.groups[k];
          if (group.empty()) continue;
          require((count + group.size() + 96) * sizeof(Tile) <= input.bytes, "too many tiles");
          require((p.offset * 2 + p.w * p.h) * 2 <= ref->bytes &&
                  (p.dst * 2 + p.w * p.h) * 2 <= dest->bytes, "offset");
          std::copy(group.begin(), group.end(), data+count);
          Push job{count, p.offset, p.dst, p.w, p.h, k};
          vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof job, &job);
          vkCmdDispatch(cmd, group.size(), 1, 1);
          count += group.size();
        }
      }
    }
    VkMemoryBarrier bar{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    bar.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    bar.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &bar, 0, nullptr, 0, nullptr);
    checkVk(vkEndCommandBuffer(cmd));
    checkVk(vkFlushMappedMemoryRanges(dev, ranges.size(), ranges.data()));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    checkVk(vkResetFences(dev, 1, &fence));
    {
      std::lock_guard<std::mutex> lock(queueLock);
      checkVk(vkQueueSubmit(input.driver.queue, 1, &submit, fence));
    }
    checkVk(vkWaitForFences(dev, 1, &fence, VK_TRUE, 2000000000ull));
    checkVk(vkInvalidateMappedMemoryRanges(dev, 1, &ranges[1]));
    samples += count * 256;
    ++frames;
    ms += std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
  }
};
std::unique_ptr<Engine> engine;
std::mutex jobLock;
}  // namespace

extern "C" void start_jobs() {
  jobs.mask = 0;
  jobs.done.reset();
  for (auto& ref : jobs.planes)
    for (auto& plane : ref)
      for (auto& group : plane.groups) group.clear();
}
extern "C" void add_job(int block, int r, const uint8_t* const* src, const uint8_t* const* dst,
                        int w, int h, int x, int y, int bw, int bh, int mx, int my, int filter,
                        const int16_t (*taps)[16][8]) {
  require(unsigned(block) < jobs.done.size() && unsigned(r)<8 && unsigned(filter)<3, "block");
  jobs.mask |= 1u << r;
  jobs.src[r] = src[0];
  jobs.dst = dst[0];
  jobs.taps = taps;
  jobs.done[block] = true;
  for (int i = 0; i < 3; ++i) {
    auto& p = jobs.planes[r][i];
    int ss = i != 0;
    p.offset = (uintptr_t(src[i]) - uintptr_t(src[0])) / 4;
    p.dst = (uintptr_t(dst[i]) - uintptr_t(dst[0])) / 4;
    p.w = w >> ss;
    p.h = h >> ss;
    for (int j = 0; j < (bh >> ss); j += 16)
      for (int k = 0; k < (bw >> ss); k += 16)
        p.groups[filter].push_back({(x >> ss) + k, (y >> ss) + j,
                                    mx * (2 - ss), my * (2 - ss)});
  }
}
extern "C" int job_done(int id) {
  return unsigned(id) < jobs.done.size() && jobs.done[id];
}
extern "C" unsigned job_refs() { return jobs.mask; }
extern "C" void run_jobs() {
  std::lock_guard<std::mutex> lock(jobLock);
  if (!engine) engine = std::make_unique<Engine>(Engine::find(jobs.dst)->driver);
  engine->run();
}
void finish_hybrid() {
  require(engine && engine->frames > 0, "no eligible GPU blocks");
  engine.reset();
}
