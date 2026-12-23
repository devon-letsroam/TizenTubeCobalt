// SPDX-License-Identifier: LGPL-2.1-or-later
// Tegra VP9 translation and display. Each input ring slot owns
// its descriptors until the submitted commands have finished. Decoded images
// are shared across slots and ordered exclusively by the compute queue.
#include "runtime.h"
#include "translation.h"
extern "C" {
#include <libavcodec/avcodec.h>
}
#include "wide.h"
#include "strips.h"
#include "narrow.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <mutex>
#include <vector>
#ifdef TEGRA_PLAYER
#include <exception>
#include <thread>
#include "direct.h"
#include "shaders.h"
#include <android/log.h>
#endif
#if defined(TEGRA_PLAYER) || defined(TEGRA_BENCH)
#include "draw.h"
#endif
#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace {
using Clock = std::chrono::steady_clock;
constexpr int warmup = 10;
void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
void checked(VkResult status, const char *call) {
    if (status == VK_SUCCESS) return;
    char err[256];
    snprintf(err,sizeof(err),"%s failed (%d)",call,status);
    throw std::runtime_error(err);
}
#define VK(call) checked(call, #call)

constexpr int slots = 3;
// The motion UBO contains 4096 four-word records. Its dynamic offset
// is 256-byte aligned. Every other input address stays in storage words.
constexpr int motionWords = 4096*4;
constexpr int alignmentWords = 256/4;
constexpr int stamps = 7;
// Reserve 40 small records per type per superblock plus enough space
// for all 24 16x16 records. Unusual partitions can spill into the existing
// shared command area. These are cumulative word offsets by type.
// A 64x64 superblock holds at most six full 32x32 jobs across Y, U and V.
constexpr int directWords[] = {0,160,320,416,440};
// Keep the original ring size. 64x64 Y plus two 32x32 chroma planes
// have at most 384 independent 4x4 jobs (1536 words) in total, including
// both direct and batched commands. 248 more words allow gaps between
// direct spans on ordinary frames.
constexpr int commandWords = 1536+248;
constexpr int tableWords = TR_DC_BASE + TR_DC_WORDS;
constexpr VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr VkImageSubresourceRange color{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr VkDescriptorType types[] = {
    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
};

struct Record { uint32_t a,b,c,d; };
using Batch = std::vector<Record>;
struct alignas(64) Commands {
    TrTile tile{};
    WideFilters wide;
    int firstCol=0, endCol=0, jobs=0, jobOffset=0;
    std::vector<Batch> batch;
    int used = 0;
    bool failed = false;
    void reset() {
        for (int i=0;i<used;++i) batch[i].clear();
        used=0; failed=false;
    }
};
struct Buffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    uint32_t *words{};
    VkDeviceSize size{};
    void free(VkDevice device) {
        if (!handle) return;
        if (words) vkUnmapMemory(device,memory);
        vkDestroyBuffer(device,handle,nullptr);
        vkFreeMemory(device,memory,nullptr);
    }
};
struct Picture {
    VkImage handle{};
    VkDeviceMemory memory{};
    VkImageView view{}, normalized{};
    bool initialized=false;
    std::atomic<int> held{0};
    void free(VkDevice device) {
        if (!handle) return;
        vkDestroyImageView(device,normalized,nullptr);
        vkDestroyImageView(device,view,nullptr);
        vkDestroyImage(device,handle,nullptr);
        vkFreeMemory(device,memory,nullptr);
    }
};
struct Frame {
    VkDescriptorSet descriptors{},motion{};
    int motionBase=-1;
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkQueryPool query{};
    Buffer input;
    int destination{}, refs[3]{}, mask{}, index{};
    bool busy{}, hidden{}, existing{};
    double parse{}, upload{}, wait{};
    Clock::time_point start;
};
struct Params {
    int width,height,first,count,p0,p1,p2,p3;
};

double ms(Clock::time_point start) {
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}

// Keep only one idle set of device and shader handles. No queue is shared
// between live decoders. Frame images, surfaces, pools and stream data always
// belong to the current session. Plain handles avoid calling into the NVIDIA
// driver from static destructors during Android process shutdown.
struct Programs {
    VkInstance instance{};
    VkDevice dev{};
    VkPhysicalDevice physical{};
    VkPhysicalDeviceMemoryProperties mem{};
    VkQueue queue{}, presentQueue{};
    bool timedPresent=false;
    VkDescriptorSetLayout bindings{},motionBindings{};
    VkPipelineLayout pipelineLayout{};
    VkSampler nearest{},linear{};
    VkPipeline programs[12]{};
#ifdef TEGRA_PLAYER
    static_assert(std::size(compiledShaders) == sizeof(programs) / sizeof(*programs),
                  "shader table and runtime pipeline counts must match");
#endif
    double period{};
    uint64_t atom{};
};
#ifdef TEGRA_PLAYER
std::mutex idleLock;
Programs idle;
#endif

class Translator : private Programs {
    WaveFilters waves;
    NarrowFilters narrow[2];
    bool compiled=false;
    VkCommandPool pool{};
    VkDescriptorPool descriptors{};
    // VP9 reconstructs full 8x8 luma blocks, including the padded right
    // edge. Reference sampling and presentation stop at the visible width.
    int w,h,visibleWidth,cols,rows,capacity;
    // Inter uses p1/p2 and the loop filters use p2/p3. Keep all three
    // filter pipelines reusable when the next stream has a different size.
    static int inverseBits(int size) {
        float scale=1.0f/size;
        int bits;
        memcpy(&bits,&scale,sizeof(bits));
        return bits;
    }
    const int invW=inverseBits(w),invH=inverseBits(h*3/2);
    bool verify,decodeOnly;
    bool trace=getenv("TR_TRACE");
    std::array<Frame,slots> ring;
    // Eight VP9 reference indices, up to fourteen Media3 output handles and
    // one image under reconstruction. Extra reference images grow on demand.
    static constexpr size_t pictureLimit = 8+14+1;
    std::array<Picture,pictureLimit> pictures;
#ifdef TEGRA_PLAYER
    // Start decoding with a small pool. Populate the remaining images while
    // the first keyframe and the RGB10 output are being prepared. Neither
    // the display thread nor the decoder waits for the entire pool.
    static constexpr int initialPictures=6, preparedPictures=16;
    static_assert(initialPictures < preparedPictures && preparedPictures <= pictureLimit);
    std::thread allocator;
    std::atomic<bool> stopAllocation{false};
    std::mutex creating[preparedPictures-initialPictures];
    bool unusable[preparedPictures-initialPictures]{};
#endif
    bool external = false;
    std::array<int,16> ready{};
    unsigned head=0,tail=0;
    std::mutex submitLock;
#ifdef TEGRA_PLAYER
    int staged=-1; // display thread only
    double firstParse=0, firstWait=0, firstSubmit=0;
    int firstShown=0, firstCount=0;
    struct PresentSlot {
        VkDescriptorSet set{};
        VkCommandBuffer cmd{};
        VkFence fence{};
        bool busy=false;
    };
    DirectPQ output;
    VkCommandPool displayPool{};
    PresentSlot display[slots]{};
    uint32_t displayCount=0;
    ANativeWindow* surface{};
#endif
#if defined(TEGRA_PLAYER) || defined(TEGRA_BENCH)
    PQDraw draw;
#endif
#ifdef TEGRA_BENCH
    const bool fragment = !decodeOnly && std::getenv("TR_FRAGMENT") != nullptr;
#else
    static constexpr bool fragment=false;
#endif
    Picture rgb;
    Buffer readback;
    int dpb[8]{};
    int serial=0,visible=0,tiles=0,samples=0;
    std::vector<uint32_t> depth;
    uint32_t epoch=0;
    std::array<Commands,64> commands;
    std::vector<VkMappedMemoryRange> dirty;
    double sums[stamps+2]{};
    int inputWords() const {
        return (capacity+alignmentWords-1)&~(alignmentWords-1);
    }
    Frame& current() { return ring[serial%slots]; }
    int memoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
        for (unsigned i=0; i<mem.memoryTypeCount; ++i)
            if ((bits&(1u<<i)) && (mem.memoryTypes[i].propertyFlags&flags)==flags)
                return i;
        require(false,"memory type");
        return -1;
    }
    void allocate(Buffer& b, size_t bytes, VkBufferUsageFlags usage) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size=bytes;
        bi.usage=usage;
        VK(vkCreateBuffer(dev,&bi,nullptr,&b.handle));
        VkMemoryRequirements r;
        vkGetBufferMemoryRequirements(dev,b.handle,&r);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=r.size;
        ai.memoryTypeIndex=memoryType(r.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        VK(vkAllocateMemory(dev,&ai,nullptr,&b.memory));
        VK(vkBindBufferMemory(dev,b.handle,b.memory,0));
        b.size=r.size;
        void *map=nullptr;
        VK(vkMapMemory(dev,b.memory,0,VK_WHOLE_SIZE,0,&map));
        b.words=static_cast<uint32_t *>(map);
    }
    void allocate(Picture& p, bool out=false) {
        if (p.handle) return;
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType=VK_IMAGE_TYPE_2D;
        ci.extent={unsigned(out?visibleWidth:w),unsigned(out?h:h*3/2),1};
        ci.mipLevels=ci.arrayLayers=1;
        ci.samples=VK_SAMPLE_COUNT_1_BIT;
        ci.tiling=VK_IMAGE_TILING_OPTIMAL;
        ci.usage=(out && fragment) ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT :
                                     VK_IMAGE_USAGE_STORAGE_BIT;
        ci.format=out?VK_FORMAT_A2B10G10R10_UNORM_PACK32:VK_FORMAT_R16_UINT;
        if (!out) {
            ci.flags=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
            ci.usage|=VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        }
        VK(vkCreateImage(dev,&ci,nullptr,&p.handle));
        VkMemoryRequirements r;
        vkGetImageMemoryRequirements(dev,p.handle,&r);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=r.size;
        ai.memoryTypeIndex=memoryType(r.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VK(vkAllocateMemory(dev,&ai,nullptr,&p.memory));
        VK(vkBindImageMemory(dev,p.handle,p.memory,0));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image=p.handle;
        vi.viewType=VK_IMAGE_VIEW_TYPE_2D;
        vi.subresourceRange=color;
        vi.format=ci.format;
        VK(vkCreateImageView(dev,&vi,nullptr,&p.view));
        if (!out) {
            VkImageViewUsageCreateInfo usage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
            usage.usage=VK_IMAGE_USAGE_SAMPLED_BIT;
            vi.pNext=&usage;
            vi.format=VK_FORMAT_R16_UNORM;
            VK(vkCreateImageView(dev,&vi,nullptr,&p.normalized));
        }
    }
    void preparePicture(int dst) {
#ifdef TEGRA_PLAYER
        if (external && w*h==3840*2160 && dst>=initialPictures && dst<preparedPictures) {
            // A picture can be requested before the background thread gets
            // to it. Serialize just that index. A partial allocation must
            // never be presented or mistaken for a complete picture.
            const int i=dst-initialPictures;
            std::lock_guard<std::mutex> lock(creating[i]);
            require(!unusable[i],"picture allocation failed");
            try { allocate(pictures[dst]); }
            catch (...) { unusable[i]=true; throw; }
            return;
        }
#endif
        allocate(pictures[dst]);
    }
    void transition(VkCommandBuffer cmd, Picture& p) {
        if (p.initialized) return;
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout=layout;
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        b.image=p.handle;
        b.subresourceRange=color;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,compute,0,0,nullptr,0,nullptr,1,&b);
        p.initialized=true;
    }
    void pipeline(int index,const char *name,VkPipelineCache cache=VK_NULL_HANDLE) {
#ifdef TEGRA_PLAYER
        auto& binary=compiledShaders[index];
        VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        si.codeSize=binary.size;
        si.pCode=binary.code;
#else
        FILE *fp=fopen(name,"rb");
        require(fp,name);
        fseek(fp,0,SEEK_END);
        long len=ftell(fp);
        rewind(fp);
        require(len>0 && len<=1024*1024 && !(len&3),"shader length");
        std::vector<uint32_t> buf(len/4);
        require(fread(buf.data(),1,len,fp)==size_t(len),"read SPIR-V");
        fclose(fp);
        VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        si.codeSize=len;
        si.pCode=buf.data();
#endif
        VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pi.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pi.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
        pi.stage.pName="main";
        pi.layout=pipelineLayout;
        VK(vkCreateShaderModule(dev,&si,nullptr,&pi.stage.module));
        auto result=vkCreateComputePipelines(dev,cache,1,&pi,nullptr,programs+index);
        vkDestroyShaderModule(dev,pi.stage.module,nullptr);
        VK(result);
    }
    void initDevice() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion=VK_API_VERSION_1_1;
        app.pApplicationName="VP9 translation";
        VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ii.pApplicationInfo=&app;
#ifdef TEGRA_PLAYER
        if (external) {
            ii.enabledExtensionCount=std::size(DirectPQ::instanceExtensions);
            ii.ppEnabledExtensionNames=DirectPQ::instanceExtensions;
        }
#endif
        VK(vkCreateInstance(&ii,nullptr,&instance));
        uint32_t count=1;
        VK(vkEnumeratePhysicalDevices(instance,&count,&physical));
        require(count==1,"physical device");
        VkPhysicalDeviceSubgroupProperties subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext=&subgroup;
        vkGetPhysicalDeviceProperties2(physical,&properties);
        const auto& props=properties.properties;
        require(subgroup.subgroupSize==32 && (subgroup.supportedStages&VK_SHADER_STAGE_COMPUTE_BIT) &&
            (subgroup.supportedOperations&VK_SUBGROUP_FEATURE_SHUFFLE_BIT),"compute subgroup shuffle");
        if(external) require(props.vendorID==0x10de && strstr(props.deviceName,"Tegra"),
                             "not a Tegra device");
        vkGetPhysicalDeviceMemoryProperties(physical,&mem);
        period=props.limits.timestampPeriod*1e-6;
        atom=props.limits.nonCoherentAtomSize;
        require(props.limits.maxUniformBufferRange>=motionWords*4 &&
            props.limits.minUniformBufferOffsetAlignment<=alignmentWords*4 &&
            props.limits.maxBoundDescriptorSets>=2 &&
            props.limits.maxPerStageDescriptorUniformBuffers>=2 &&
            props.limits.maxDescriptorSetUniformBuffersDynamic>=1 &&
            props.limits.maxStorageBufferRange>=uint32_t(inputWords()*4) &&
            props.limits.maxComputeWorkGroupInvocations>=320 &&
            props.limits.maxComputeWorkGroupSize[0]>=320 &&
            props.limits.maxComputeSharedMemorySize>=24576 && atom<=2048,"Vulkan limits");
        VkQueueFamilyProperties q;
        vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,&q);
        require(count && q.timestampValidBits==64 && (q.queueFlags&VK_QUEUE_COMPUTE_BIT),"compute queue");
        if (external || fragment) require((q.queueFlags&VK_QUEUE_GRAPHICS_BIT)!=0,"graphics queue");
        VkPhysicalDeviceFeatures features{};
        features.shaderStorageImageExtendedFormats=VK_TRUE;
        // Keep reference reconstruction and RGB conversion on one queue.
        // Android's presentation call can block while the display catches up.
        // An independent queue waits on the per-image rendering semaphore.
        const float priorities[]={0.5f,0.5f};
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qi.queueCount=external && q.queueCount>1?2:1;
        qi.pQueuePriorities=priorities;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        di.pEnabledFeatures=&features;
#ifdef TEGRA_PLAYER
        const char* displayExtensions[]={VK_KHR_SWAPCHAIN_EXTENSION_NAME,VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME};
        if (external) {
            uint32_t available=0;
            VK(vkEnumerateDeviceExtensionProperties(physical,nullptr,&available,nullptr));
            std::vector<VkExtensionProperties> ext(available);
            VK(vkEnumerateDeviceExtensionProperties(physical,nullptr,&available,ext.data()));
            for (const auto& e:ext)
                if (!std::strcmp(e.extensionName,VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)) timedPresent=true;
            di.enabledExtensionCount=timedPresent?2u:1u;
            di.ppEnabledExtensionNames=displayExtensions;
        }
#endif
        di.queueCreateInfoCount=1;
        di.pQueueCreateInfos=&qi;
        VK(vkCreateDevice(physical,&di,nullptr,&dev));
        vkGetDeviceQueue(dev,0,0,&queue);
        vkGetDeviceQueue(dev,0,qi.queueCount-1,&presentQueue);
        printf("%s, %dx%d, %d in flight, %s\n",props.deviceName,visibleWidth,h,slots,
               decodeOnly?"decode only":fragment?"decode + PQ fragment":"decode + BT.2020 RGB10");
    }
#ifdef TEGRA_PLAYER
    // Compile the longest programs first. An accepted cache can still
    // lack individual programs after an update. Use the same bounded
    // pool on first open, cached warm-up and a completely cold launch.
    // Each task writes a different handle. The unflagged Vulkan cache is
    // internally synchronized. Never publish or save it before every join.
    template<size_t N, class Task>
    static void runWorkers(Task task) {
        std::thread workers[N-1];
        std::exception_ptr errors[N];
        auto run=[&](size_t id) {
            try { task(id); }
            catch (...) { errors[id]=std::current_exception(); }
        };
        try {
            for (size_t i=1;i<N;++i) workers[i-1]=std::thread(run,i);
        } catch (const std::system_error&) {
            // The calling thread also drains the queue.
        }
        run(0);
        for (auto& t:workers) if (t.joinable()) t.join();
        for (auto& error:errors) if (error) std::rethrow_exception(error);
    }
    void preparePipelines(VkPipelineCache cache) {
        constexpr int order[]={4,7,2,8,1,0,3,6,9,10,11};
        std::atomic_size_t next{0};
        runWorkers<4>([&](size_t) {
            for (;;) {
                auto job=next.fetch_add(1,std::memory_order_relaxed);
                if (job>=std::size(order)) break;
                pipeline(order[job],nullptr,cache);
            }
        });
    }
#endif
    void initPipelines(std::vector<uint8_t>* saved) {
        VkDescriptorSetLayoutBinding layoutBindings[8]{};
        for (unsigned i=0;i<7;++i)
            layoutBindings[i]={i,types[i],1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        if (external || fragment) layoutBindings[5].stageFlags|=VK_SHADER_STAGE_FRAGMENT_BIT;
        layoutBindings[7]={7,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount=8;
        li.pBindings=layoutBindings;
        VK(vkCreateDescriptorSetLayout(dev,&li,nullptr,&bindings));
        VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Params)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        VkDescriptorSetLayoutBinding motionBinding{
            0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        li.bindingCount=1;
        li.pBindings=&motionBinding;
        VK(vkCreateDescriptorSetLayout(dev,&li,nullptr,&motionBindings));
        VkDescriptorSetLayout layouts[]={bindings,motionBindings};
        pl.setLayoutCount=2;
        pl.pSetLayouts=layouts;
        pl.pushConstantRangeCount=1;
        pl.pPushConstantRanges=&pc;
        VK(vkCreatePipelineLayout(dev,&pl,nullptr,&pipelineLayout));
        const char *names[]={"inter4.spv","inter8.spv","inter16.spv",
                             "intra.spv","filter.spv","output.spv"};
        // The driver owns the blob format. Accept only a compatible Vulkan
        // header before handing a saved cache to it. A miss is always safe.
        struct Cache {
            VkDevice dev;
            VkPipelineCache handle{};
            ~Cache() { if (handle) vkDestroyPipelineCache(dev,handle,nullptr); }
        } cache{dev};
        size_t accepted=0;
        if (saved) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(physical,&props);
            VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
            VkPipelineCacheHeaderVersionOne header{};
            if (saved->size()>sizeof(header)) {
                memcpy(&header,saved->data(),sizeof(header));
                if (header.headerSize==sizeof(header) &&
                    header.headerVersion==VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
                    header.vendorID==props.vendorID && header.deviceID==props.deviceID &&
                    !memcmp(header.pipelineCacheUUID,props.pipelineCacheUUID,VK_UUID_SIZE)) {
                    ci.initialDataSize=saved->size();
                    ci.pInitialData=saved->data();
                }
            }
            if (vkCreatePipelineCache(dev,&ci,nullptr,&cache.handle)==VK_SUCCESS)
                accepted=ci.initialDataSize;
            else cache.handle=VK_NULL_HANDLE;
        }
#ifdef TEGRA_PLAYER
        if (external) preparePipelines(cache.handle);
        else
#endif
        {
            for (int i=0;i<((external || fragment)?5:6);++i) pipeline(i,names[i],cache.handle);
            pipeline(6,"large.spv",cache.handle);
            pipeline(7,"strips.spv",cache.handle);
            pipeline(8,"narrow.spv",cache.handle);
            pipeline(9,"direct4.spv",cache.handle);
            pipeline(10,"direct8.spv",cache.handle);
            pipeline(11,"direct16.spv",cache.handle);
        }
        if (saved) {
            size_t bytes=0;
            saved->clear();
            if (cache.handle && vkGetPipelineCacheData(dev,cache.handle,&bytes,nullptr)==VK_SUCCESS &&
                bytes>sizeof(VkPipelineCacheHeaderVersionOne) && bytes<=4*1024*1024) {
                saved->resize(bytes);
                if (vkGetPipelineCacheData(dev,cache.handle,&bytes,saved->data())!=VK_SUCCESS)
                    saved->clear();
                else saved->resize(bytes);
            }
#ifdef TEGRA_PLAYER
            __android_log_print(ANDROID_LOG_INFO,"ShieldHDR",
                    "Tegra program cache accepted=%zu bytes saved=%zu",accepted,saved->size());
#endif
        }
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK(vkCreateSampler(dev,&si,nullptr,&nearest));
        si.magFilter=si.minFilter=VK_FILTER_LINEAR;
        VK(vkCreateSampler(dev,&si,nullptr,&linear));
    }
    void initPools() {
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VK(vkCreateCommandPool(dev,&cp,nullptr,&pool));
        const uint32_t count=external?2*slots:slots;
        VkDescriptorPoolSize sizes[]={{types[0],count},{types[1],count*2},{types[2],count*4},
                                     {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,count},
                                     {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,slots}};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets=count+slots;
        dp.poolSizeCount=5;
        dp.pPoolSizes=sizes;
        VK(vkCreateDescriptorPool(dev,&dp,nullptr,&descriptors));
    }
    void initFrame(Frame& f) {
        VkDescriptorSetAllocateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        di.descriptorPool=descriptors;
        di.descriptorSetCount=1;
        di.pSetLayouts=&bindings;
        VK(vkAllocateDescriptorSets(dev,&di,&f.descriptors));
        VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ci.commandPool=pool;
        ci.commandBufferCount=1;
        VK(vkAllocateCommandBuffers(dev,&ci,&f.cmd));
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK(vkCreateFence(dev,&fi,nullptr,&f.fence));
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType=VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount=stamps;
        if (!external) VK(vkCreateQueryPool(dev,&qi,nullptr,&f.query));
        require(inputWords()>=motionWords,"motion input capacity");
        allocate(f.input,inputWords()*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        VkDescriptorBufferInfo weights{f.input.handle,0,TR_DC_BASE*4};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=f.descriptors;
        write.dstBinding=7;
        write.descriptorCount=1;
        write.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo=&weights;
        vkUpdateDescriptorSets(dev,1,&write,0,nullptr);
        di.pSetLayouts=&motionBindings;
        VK(vkAllocateDescriptorSets(dev,&di,&f.motion));
        VkDescriptorBufferInfo motionInfo{f.input.handle,0,motionWords*4};
        write.dstSet=f.motion;
        write.dstBinding=0;
        write.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        write.pBufferInfo=&motionInfo;
        vkUpdateDescriptorSets(dev,1,&write,0,nullptr);
        int32_t *table=reinterpret_cast<int32_t *>(f.input.words);
        tr_filter_table(table);
        for (int i=0;i<16;++i) {
            int32_t *a=table+(48+i)*8;
            std::fill_n(a,8,0);
            a[3]=128-i*8;
            a[4]=i*8;
        }
        // Convert once per ring slot. Each coefficient is an exact binary
        // fraction and the eight-tap dot product stays exact at ten bits.
        for (int i=0;i<TR_DC_BASE;++i) {
            const float coeff=table[i]*(1.f/128.f);
            std::memcpy(table+i,&coeff,sizeof(coeff));
        }
        // Signed-byte residuals with zero pitch repeat this row indefinitely.
        for (unsigned byte=0;byte<256;++byte)
            std::fill_n(f.input.words+TR_DC_BASE+byte*4,4,byte*0x01010101u);
    }
    void bind(Frame& f) {
        f.motionBase=-1;
        Picture& dst=pictures[f.destination];
        transition(f.cmd,dst);
        if (!external && !fragment) transition(f.cmd,rgb);
        VkDescriptorBufferInfo info{f.input.handle,0,VK_WHOLE_SIZE};
        VkDescriptorImageInfo image[7]{};
        image[1]={VK_NULL_HANDLE,dst.view,layout};
        for(int i=0;i<3;++i) image[2+i]={nearest,pictures[f.refs[i]].normalized,layout};
        image[5]={linear,dst.normalized,layout};
        image[6]={VK_NULL_HANDLE,rgb.view,layout};
        VkWriteDescriptorSet writes[7]{};
        for (unsigned i=0;i<7;++i) {
            writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet=f.descriptors;
            writes[i].dstBinding=i;
            writes[i].descriptorCount=1;
            writes[i].descriptorType=types[i];
            writes[i].pBufferInfo=&info;
            writes[i].pImageInfo=image+i;
        }
        vkUpdateDescriptorSets(dev,(external || fragment)?6:7,writes,0,nullptr);
        vkCmdBindDescriptorSets(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelineLayout,0,1,
                                &f.descriptors,0,nullptr);
    }
    static void barrier(VkCommandBuffer cmd) {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,compute,compute,0,1,&b,0,nullptr,0,nullptr);
    }
    static void stamp(Frame& f, int n) {
        if (f.query) vkCmdWriteTimestamp(f.cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,f.query,n);
    }
    void finish(Frame& f) {
        if (!f.busy) return;
        VK(vkWaitForFences(dev,1,&f.fence,VK_TRUE,UINT64_C(10000000000)));
        VK(vkResetFences(dev,1,&f.fence));
        f.busy=false;
        if (!f.query) return;
        uint64_t timestamps[stamps];
        VK(vkGetQueryPoolResults(dev,f.query,0,stamps,sizeof(timestamps),timestamps,
                                  sizeof(uint64_t),VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT));
        double costs[stamps+2]={f.parse,f.upload,f.wait};
        for (int k=1;k<stamps;++k)
            costs[k+2]=double(timestamps[k]-timestamps[k-1])*period;
        if (trace) {
            printf("coded %d%s parse %.2f submit %.2f reuse %.2f inter %.2f intra %.2f filter %.2f RGB %.2f read %.2f\n",
                f.index,f.hidden?" hidden":"",costs[0],costs[1],costs[2],costs[3],
                costs[4],costs[5]+costs[6],costs[7],costs[8]);
        }
        if (f.index>warmup) {
            samples++;
            for (int i=0;i<stamps+2;++i) sums[i]+=costs[i];
        }
    }
    void range(Buffer& b,int first,int end) {
        if (end<=first) return;
        VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        r.memory=b.memory;
        r.offset=uint64_t(first*4)&~(atom-1);
        r.size=std::min((end*4+atom-1)&~(atom-1),b.size)-r.offset;
        if (!dirty.empty() && dirty.back().offset<=r.offset &&
            dirty.back().offset+dirty.back().size>=r.offset)
            dirty.back().size=std::max(dirty.back().size,r.offset+r.size-dirty.back().offset);
        else dirty.push_back(r);
    }
    void dispatch(VkCommandBuffer cmd,const Params& p,int x,int y=1) {
        vkCmdPushConstants(cmd,pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(p),&p);
        vkCmdDispatch(cmd,x,y,1);
    }
    // Offsets are in words except the dynamic offset Vulkan receives.
    // Limit each dispatch to its 64 KiB uniform window. Residual addresses
    // still index the complete storage buffer in set zero.
    void motion(Frame& f,int k,int first,int count,bool direct=false) {
        require(first>=0 && !(first&3) && first<=capacity &&
                count>=0 && count<=(capacity-first)/4,"motion input span");
        // The last full window ends exactly at the allocated buffer end.
        // A short spill batch near that end uses a nonzero record index.
        const int last=inputWords()-motionWords;
        while (count) {
            // Consecutive intra waves generally share the same window.
            // Rebind only if the current span cannot fit.
            if (f.motionBase<0 || first<f.motionBase ||
                first+4*count>f.motionBase+motionWords) {
                f.motionBase=std::min(first&~(alignmentWords-1),last);
                const uint32_t bytes=uint32_t(f.motionBase)*4;
                vkCmdBindDescriptorSets(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelineLayout,
                                        1,1,&f.motion,1,&bytes);
            }
            const int start=first-f.motionBase;
            const int n=std::min(count,(motionWords-start)/4);
            require(start>=0 && n>0,"motion command window");
            // Each direct group covers eight 4x4 jobs, two 8x8 jobs or
            // two 16x16 jobs. General 4x4 jobs still use helper lanes.
            int groups=n;
            if (direct && k==0) groups=(n+7)/8;
            else if (k==0 || direct) groups=(n+1)/2;
            dispatch(f.cmd,{w,h,start,n,visibleWidth,invW,invH},groups);
            first+=n*4;
            count-=n;
        }
    }
    void transfer(Frame& f) {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(f.cmd,compute,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&b,0,nullptr,0,nullptr);
        VkBufferImageCopy copy{};
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent={unsigned(w),unsigned(h*3/2),1};
        vkCmdCopyImageToBuffer(f.cmd,pictures[f.destination].handle,layout,readback.handle,1,&copy);
        b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(f.cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                             0,1,&b,0,nullptr,0,nullptr);
    }
    int offset(int id) const { return tableWords+(id*cols/tiles)*rows*3072; }
    int directOffset(int k,int i=0) const {
        return jobOffset(cols) + cols*rows*directWords[k] +
            (i ? (i*cols/tiles)*rows*(directWords[k+1]-directWords[k]) : 0);
    }
    int maskOffset() const { return offset(tiles); }
    int jobOffset(int column) const { return maskOffset()+(cols+column)*rows*48; }
    // Reuse the tile workers for disjoint spans after the decoder joins.
    // Only the caller records Vulkan commands.
    template<int N, class Job> static int runJobs(AVCodecContext *decoder, Job& action) {
        auto call=[](AVCodecContext*,void *args,int job,int) -> int {
            try { (*static_cast<Job *>(args))(job); return 0; }
            catch (...) { return -1; }
        };
        int status[N];
        std::fill_n(status,N,-1);
        if (decoder->execute2(decoder,call,&action,status,N)<0) return -1;
        for (int result:status) if (result<0) return -1;
        return 0;
    }
    int encode(Frame& f, AVCodecContext *decoder, int level, int sharpness) {
        int batches=3, spill=0;
        dirty.clear();
        range(f.input,0,tableWords);
        for (int i=0;i<tiles;++i) {
            auto& c=commands[i];
            if (c.failed) return -1;
            batches=std::max(batches,c.used);
            for (int k=0;k<c.used;++k) spill+=4*int(c.batch[k].size());
            range(f.input,offset(i),c.tile.pos);
        }
        const int limit=jobOffset(cols)+cols*rows*commandWords;
        int begin=directOffset(4);
        // A nearly all-intra frame can need the full spill area. Drop
        // gaps only in that rare case, moving ranges in forward order
        // so no move can overwrite a later source. No extra allocation.
        const bool compact=spill>limit-begin;
        int packed[4][64];
        if (compact) {
            begin=jobOffset(cols);
            for (int k=0;k<4;++k) for (int i=0;i<tiles;++i) {
                auto& t=commands[i].tile;
                const int src=directOffset(k,i);
                const int len=int(t.next[k]-t.input)-src;
                if (begin>src || len<0 || len>limit-begin) return -1;
                if (len && begin!=src) memmove(t.input+begin,t.input+src,len*4);
                packed[k][i]=begin;
                begin+=len;
                t.next[k]=t.input+begin;
            }
            if (spill>limit-begin) return -1;
        }
        // Multi-megabyte keyframes otherwise copy every tile on one core.
        // Keep short spans inline. Divide larger ones at batch boundaries
        // by word count, preserving the original order and all bounds checks.
        const bool parallel=spill>=256*1024;
        int cuts[5]={0,batches,batches,batches,batches};
        int starts[4]={begin};
        int next=1;
        int cursor=begin;
        int bound=-1;
        int sizes[3]{};
        for (int k=0;k<batches;++k) {
            if (k<3) for (int i=0;i<tiles;++i) {
                const auto& t=commands[i].tile;
                int first=compact?packed[k][i]:directOffset(k,i);
                int count=int(t.next[k]-t.input-first)/4;
                if (!count) continue;
                sizes[k]+=count;
                range(f.input,first,first+count*4);
                // Interior records include stationary pairs for 16x16.
                // Their spills keep the general motion format.
                const int pipeline=k+9;
                if (bound!=pipeline) {
                    vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,programs[pipeline]);
                    bound=pipeline;
                }
                motion(f,k,first,count,true);
            }
            int start=cursor;
            for (int i=0;i<tiles;++i) {
                auto& c=commands[i];
                if (k>=c.used || c.batch[k].empty()) continue;
                const Batch& b=c.batch[k];
                int words=int(b.size())*4;
                if (words>capacity-cursor) return -1;
                if (!parallel) memcpy(f.input.words+cursor,b.data(),words*4);
                cursor+=words;
            }
            if (parallel && next<4 && cursor-begin>=next*(spill/4)) {
                cuts[next]=k+1;
                starts[next++]=cursor;
            }
            int count=(cursor-start)/4;
            if (k<3) sizes[k]+=count;
            if (count) {
                int pipeline=std::min(k,3);
                if (pipeline!=bound) {
                    vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,programs[pipeline]);
                    bound=pipeline;
                }
                if (k>=3) barrier(f.cmd);
                motion(f,k,start,count);
            }
            if (k==2) {
                // Flush the four mapped command spans in increasing address
                // order, before dependent intra blocks read their results.
                for (int i=0;i<tiles;++i) {
                    const auto& t=commands[i].tile;
                    const int first=compact?packed[3][i]:directOffset(3,i);
                    const int count=int(t.next[3]-t.input-first)/4;
                    if (!count) continue;
                    if (bound!=6) {
                        vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,programs[6]);
                        bound=6;
                    }
                    range(f.input,first,first+count*4);
                    motion(f,3,first,count);
                }
                stamp(f,1);
            }
        }
        stamp(f,2);
        if (parallel) {
            auto copy=[&](int job) {
                uint32_t *dst=f.input.words+starts[job];
                for (int k=cuts[job]; k<cuts[job+1]; ++k) {
                    for (int i=0;i<tiles;++i) {
                        const auto& c=commands[i];
                        if (k>=c.used || c.batch[k].empty()) continue;
                        const Batch& b=c.batch[k];
                        memcpy(dst,b.data(),b.size()*sizeof(Record));
                        dst+=4*b.size();
                    }
                }
            };
            if (runJobs<4>(decoder,copy)<0) return -1;
        }
        if (level) {
            const int mask=maskOffset();
            range(f.input,mask,jobOffset(0));
            vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,programs[4]);
            bool needBarrier=true;
            int largeJobs=0;
            for (int i=0;i<tiles;++i) {
                auto& c=commands[i];
                c.jobs=c.wide.finish(f.input.words+mask,w,h,f.input.words+c.jobOffset,
                                     c.firstCol,c.endCol,c.jobs);
                if (c.jobs<0) return -1;
                if (!c.jobs) continue;
                largeJobs+=c.jobs;
                if (needBarrier) { barrier(f.cmd); needBarrier=false; }
                range(f.input,c.jobOffset,c.jobOffset+2*c.jobs);
                dispatch(f.cmd,{w,h,c.jobOffset,c.jobs,sharpness,0,invW,invH},(c.jobs+7)/8);
            }
            const int blocks=cols*rows;
            if (!WaveFilters::supports(cols,rows) ||
                (NarrowFilters::wordsPerSb+WaveFilters::wordsPerSb)*blocks>capacity-cursor) return -1;
            bool split=largeJobs<=blocks*8 && NarrowFilters::supports(w,h);
            uint32_t *m=f.input.words+mask;
            uint32_t *jobs=f.input.words+cursor;
            auto process=[&](int ss) {
                if (ss) {
                    if (split) narrow[1].prepare<1>(m,w,h,jobs+blocks*64);
                    waves.plane<1>(m+32,cols,rows);
                } else {
                    if (split) narrow[0].prepare<0>(m,w,h,jobs);
                    waves.plane<0>(m+16,cols,rows);
                }
            };
            if (blocks>=512) {
                if (runJobs<2>(decoder,process)<0) return -1;
            } else {
                process(0);
                process(1);
            }
            int small=split?NarrowFilters::finish(narrow,jobs,blocks):0;
            if(small){
                if(needBarrier)barrier(f.cmd);
                vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,programs[8]);
                dispatch(f.cmd,{w,h,cursor,small,sharpness,mask,invW,invH},(small+7)/8);
                cursor+=small;
            }
            stamp(f,3);
            int passes=waves.finish(f.input.words+cursor);
            if (trace) printf("waves %d active %d\n",passes,waves.offsets[passes]);
            if (passes) vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,programs[7]);
            for(int d=0;d<passes;++d) {
                const int start=waves.offsets[d], jobs=waves.offsets[d+1]-start;
                if (!jobs) continue;
                barrier(f.cmd);
                // Eight strips of eight invocations per workgroup.
                dispatch(f.cmd,{w,h,mask,jobs,sharpness,cursor+start,invW,invH},(jobs+7)/8);
            }
            cursor+=waves.offsets[passes];
        } else stamp(f,3);
        stamp(f,4);
        range(f.input,begin,cursor);
        VK(vkFlushMappedMemoryRanges(dev,uint32_t(dirty.size()),dirty.data()));
        if (trace) {
            uint64_t bytes=0;
            for (auto& r:dirty) bytes+=r.size;
            printf("submit %d 4:%d 8:%d 16:%d depth %d filter %d input %.2f MiB\n",
                   f.index,sizes[0],sizes[1],sizes[2],batches-3,level,bytes/1048576.);
        }
        return 0;
    }

public:
    Translator(int width,int height,bool read,bool raw) :
        w((width+7)&~7),h(height),visibleWidth(width),cols((w+63)/64),rows((h+63)/64),
        capacity(tableWords+cols*rows*(3072+commandWords+2*48+WaveFilters::wordsPerSb+NarrowFilters::wordsPerSb)),verify(read),decodeOnly(raw),
        depth(w*h*3/32) {
        require((width==3840 && h==2160) || (width==2560 && h==1440) ||
                (width==1920 && h==1080) || (width==1280 && h==720) ||
                (width==2160 && h==3840) || (width==1440 && h==2560) ||
                (width==1080 && h==1920) || (width==720 && h==1280) ||
                (width==h && (h==2160 || h==1440 || h==1080 || h==720)) ||
                (width==854 && h==480) || (width==640 && h==360) ||
                (width==426 && h==240) || (width==256 && h==144), "unsupported dimensions");
    }
    void prepare(bool attached, bool warming=false, std::vector<uint8_t>* cache=nullptr) {
        external=attached;
        static std::once_flag once;
        std::call_once(once,tr_init_dsp);
#ifdef TEGRA_PLAYER
        std::unique_lock<std::mutex> lock(idleLock);
        if (external && idle.dev) {
            if (warming) return;
            std::swap(idle,static_cast<Programs&>(*this));
            compiled=true;
            return;
        }
#endif
        initDevice();
        initPipelines(cache);
        compiled=true;
#ifdef TEGRA_PLAYER
        // Publish under idleLock. A decoder waiting for warm-up must not
        // start a second compilation before this temporary object dies.
        if (warming) std::swap(idle,static_cast<Programs&>(*this));
#endif
    }
    void initSlots() {
        initPools();
        for (auto& f:ring) initFrame(f);
#ifdef TEGRA_PLAYER
        if (external) initDisplay();
#endif
    }
    void init(bool attached) {
        prepare(attached);
#ifdef TEGRA_PLAYER
        if (external && w*h==3840*2160) {
            // Only the caller touches command and descriptor pools. The
            // first workers finish before publishing the decoder. The
            // remaining images grow in parallel with normal playback.
            std::atomic_uint next{0};
            runWorkers<3>([&](size_t worker) {
                if (!worker) initSlots();
                for (;;) {
                    unsigned i=next.fetch_add(1,std::memory_order_relaxed);
                    if (i>=initialPictures) break;
                    allocate(pictures[i]);
                }
            });
            try {
                allocator=std::thread([this] {
                    try {
                        for (int i=initialPictures;i<preparedPictures;++i) {
                            if (stopAllocation.load(std::memory_order_relaxed)) break;
                            preparePicture(i);
                        }
                    } catch (...) {
                        // The decoder reports failure if it needs this image.
                    }
                });
            } catch (const std::system_error&) {
                // With no extra thread, allocate on the decode path as usual.
            }
        } else
#endif
        {
            initSlots();
        }
        if (!external) allocate(rgb,true);
#ifdef TEGRA_BENCH
        if (fragment) VK(draw.open(dev,pipelineLayout,visibleWidth,h));
#endif
        if (verify) allocate(readback,w*h*3,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        std::fill_n(dpb,8,-1);
    }
    int begin(int width,int height,int n,int a,int b,int c,int refresh,int hidden,int show=-1) {
        if (visibleWidth!=width || h!=height || n<1 || n>64 || n>cols || unsigned(a)>7 ||
            unsigned(b)>7 || unsigned(c)>7 || show>7 || (show>=0 && dpb[show]<0)) return -1;
        auto start=Clock::now();
        Frame& f=current();
        finish(f);
        f.wait=ms(start);
        f.start=Clock::now();
        f.index=serial+1;
        f.existing=show>=0;
        f.hidden=hidden;
        f.mask=refresh;
        f.refs[0]=dpb[a];
        f.refs[1]=dpb[b];
        f.refs[2]=dpb[c];
        int dst=0;
        if (f.existing) dst=dpb[show];
        else {
            bool busy[pictureLimit]{};
            for (int index:dpb) if (index>=0) busy[index]=true;
            while (dst<int(pictures.size()) && (busy[dst] ||
                pictures[dst].held.load(std::memory_order_acquire))) ++dst;
            if (dst==int(pictures.size())) return -1;
        }
        f.destination=dst;
        preparePicture(dst);
        // On a keyframe without references, these descriptors are unused.
        for (auto& i:f.refs) if (i<0) i=dst;
        tiles=n;
        if (!f.existing) {
            epoch+=1u<<16;
            if (!epoch) {
                std::fill(depth.begin(),depth.end(),0);
                epoch=1u<<16;
            }
            for (int i=0;i<n;++i) {
                auto& stream=commands[i];
                stream.reset();
                stream.tile={f.input.words,offset(i),offset(i+1),w,h,depth.data(),&stream,epoch};
                stream.firstCol=i*cols/n;
                stream.endCol=(i+1)*cols/n;
                stream.jobOffset=jobOffset(stream.firstCol);
                stream.jobs=0;
                stream.tile.filters=f.input.words+maskOffset();
                for (int k=0;k<4;++k) {
                    stream.tile.next[k]=f.input.words+directOffset(k,i);
                    stream.tile.end[k]=f.input.words+directOffset(k,i+1);
                }
            }
        }
        return 0;
    }
    TrTile *tile(int n) { return n<0||n>=tiles?nullptr:&commands[n].tile; }
#ifdef TEGRA_BENCH
    // Same conversion and attachment format as the player. A single
    // offscreen target avoids display pacing and needs no present queue.
    void drawOffscreen(Frame& f) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        b.srcAccessMask=b.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        b.image=rgb.handle;
        b.subresourceRange=color;
        constexpr auto outputStage=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        vkCmdPipelineBarrier(f.cmd,outputStage,outputStage,0,0,nullptr,0,nullptr,1,&b);
        VK(draw.record(f.cmd,f.descriptors,rgb.view));
    }
#endif
    int submit(AVCodecContext *decoder,int level,int sharpness) {
        Frame& f=current();
        f.parse=ms(f.start);
        auto start=Clock::now();
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(f.cmd,&bi));
        if (f.query) vkCmdResetQueryPool(f.cmd,f.query,0,stamps);
        barrier(f.cmd);
        bind(f);
        stamp(f,0);
        if (f.existing) {
            stamp(f,1);
            stamp(f,2);
            stamp(f,3);
            stamp(f,4);
        } else if (encode(f,decoder,level,sharpness)<0) return -1;
#ifdef TEGRA_BENCH
        if (fragment && !f.hidden) drawOffscreen(f);
        else
#endif
        if (!decodeOnly && !f.hidden) {
            barrier(f.cmd);
            vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_COMPUTE,programs[5]);
            dispatch(f.cmd,{w,h,0,0,visibleWidth},(visibleWidth+31)/32,(h+3)/4);
        }
        stamp(f,5);
        if (verify && !f.hidden) transfer(f);
        stamp(f,6);
        VK(vkEndCommandBuffer(f.cmd));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount=1;
        si.pCommandBuffers=&f.cmd;
#ifdef TEGRA_PLAYER
        if (external && w*h==3840*2160) {
            // Keep the three CPU recording slots, but leave at most two
            // reconstructions ahead of a time-sensitive PQ draw. Finish
            // outside the lock so display submission can pass us here.
            static_assert(slots==3);
            auto before=Clock::now();
            finish(ring[(serial+1)%slots]);
            auto blocked=Clock::now()-before;
            f.wait+=std::chrono::duration<double,std::milli>(blocked).count();
            start+=blocked;
        }
#endif
        {
            std::lock_guard<std::mutex> lock(submitLock);
            VK(vkQueueSubmit(queue,1,&si,f.fence));
        }
        f.busy=true;
        f.upload=ms(start);
#ifdef TEGRA_PLAYER
        if (external && w*h==3840*2160 && serial<120) {
            firstParse+=f.parse;
            firstWait+=f.wait;
            firstSubmit+=f.upload;
            firstShown+=!f.hidden;
            ++firstCount;
            if (serial+1==4 || serial+1==12 || (serial+1)%24==0) {
                __android_log_print(ANDROID_LOG_INFO,"ShieldHDR",
                    "Tegra coded=%d last=%d visible=%d parse %.2f wait %.2f submit %.2f ms/coded",
                    serial+1,firstCount,firstShown,firstParse/firstCount,firstWait/firstCount,firstSubmit/firstCount);
                firstParse=firstWait=firstSubmit=0;
                firstCount=firstShown=0;
            }
        }
#endif
        for (int i=0;i<8;++i) if (f.mask&(1<<i)) dpb[i]=f.destination;
        ++serial;
        if (!f.hidden) {
            ++visible;
            if (external) {
                if(tail-head>=ready.size()) return -1;
                pictures[f.destination].held.fetch_add(1,std::memory_order_relaxed);
                ready[tail++%ready.size()]=f.destination;
            }
        }
        if (verify && !f.hidden) finish(f);
        return 0;
    }
    int show(int slot) {
        if (slot<0 || begin(visibleWidth,h,1,0,0,0,0,0,slot)<0) return -1;
        return submit(nullptr,0,0);
    }
    const uint16_t *read() {
        require(verify && visible>0,"readback not requested");
        VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        r.memory=readback.memory;
        r.size=VK_WHOLE_SIZE;
        VK(vkInvalidateMappedMemoryRanges(dev,1,&r));
        return reinterpret_cast<const uint16_t *>(readback.words);
    }
    void drain() {
        for (int i=0;i<slots;++i) finish(ring[(serial+i)%slots]);
    }
#ifdef TEGRA_PLAYER
    // Presentation has a separate command pool because Media3 schedules it
    // on a different thread. The same queue orders reference reads and writes.
    void initDisplay() {
        VK(draw.open(dev,pipelineLayout,visibleWidth,h));
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VK(vkCreateCommandPool(dev,&cp,nullptr,&displayPool));
        for (auto& slot : display) {
            VkDescriptorSetAllocateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            di.descriptorPool=descriptors;
            di.descriptorSetCount=1;
            di.pSetLayouts=&bindings;
            VK(vkAllocateDescriptorSets(dev,&di,&slot.set));
            VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            ci.commandPool=displayPool;
            ci.commandBufferCount=1;
            VK(vkAllocateCommandBuffers(dev,&ci,&slot.cmd));
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            VK(vkCreateFence(dev,&fi,nullptr,&slot.fence));
        }
    }

    // The display thread may prepare its swapchain while the first
    // keyframe is still being decoded. No picture is queued here.
    bool openOutput(ANativeWindow* window,float rate,const float *md) {
        if (!window || !external) return false;
        if (!surface) {
            auto start=Clock::now();
            {
                // Opening a swapchain does not submit any decode work. The
                // error path may wait for the presentation queue during cleanup.
                std::unique_lock<std::mutex> lock(submitLock,std::defer_lock);
                if (w*h!=3840*2160 || queue==presentQueue) lock.lock();
                VK(output.open(instance,physical,dev,presentQueue,0,window,visibleWidth,h,slots,rate,md));
                surface=window;
            }
            if (w*h==3840*2160) __android_log_print(ANDROID_LOG_INFO,"ShieldHDR",
                "Tegra 4K swapchain %.1fms sharedQueue=%d",ms(start),int(presentQueue==queue));
        }
        return surface==window;
    }
    // Draw one picture ahead. Cobalt still decides whether to present
    // or discard it. Only one acquired image can be outstanding at a time.
    int stage(int index,ANativeWindow* window,float rate,const float *md) {
        if (staged>=0 || unsigned(index)>=pictures.size() || !openOutput(window,rate,md)) return false;
        auto& s=display[displayCount%slots];
        if (s.busy) {
            VK(vkWaitForFences(dev,1,&s.fence,VK_TRUE,UINT64_C(350000000)));
            VK(vkResetFences(dev,1,&s.fence));
            s.busy=false;
        }
        VkCommandBufferBeginInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        ci.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(s.cmd,&ci));
        const auto acquired=output.begin(s.cmd,displayCount%slots);
        if (acquired==VK_TIMEOUT || acquired==VK_NOT_READY) {
            // Android can keep every swapchain image for an extra refresh.
            // No image or semaphore was acquired. Reuse the slot next frame.
            VK(vkEndCommandBuffer(s.cmd));
            return -1;
        }
        VK(acquired);
        VkDescriptorImageInfo info{linear,pictures[index].normalized,layout};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=s.set;
        write.dstBinding=5;
        write.descriptorCount=1;
        write.descriptorType=types[5];
        write.pImageInfo=&info;
        vkUpdateDescriptorSets(dev,1,&write,0,nullptr);
        VK(draw.record(s.cmd,s.set,output.view()));
        output.end(s.cmd);
        VK(vkEndCommandBuffer(s.cmd));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount=1;
        si.pCommandBuffers=&s.cmd;
        output.sync(si);
        std::unique_lock<std::mutex> lock(submitLock);
        VK(vkQueueSubmit(queue,1,&si,s.fence));
        s.busy=true;
        ++displayCount;
        staged=index;
        return true;
    }
    int finishPicture(int index,int64_t deadlineNs) {
        if (staged<0 || index!=staged) return false;
        std::unique_lock<std::mutex> lock(submitLock,std::defer_lock);
        if (deadlineNs>=0 && presentQueue==queue) lock.lock();
        if (deadlineNs<0) VK(output.discard(display[(displayCount-1)%slots].fence));
        else VK(output.present(timedPresent?uint64_t(deadlineNs):0));
        staged=-1;
        return true;
    }
#endif
    int take() {
        if (head==tail) return -1;
        return ready[head++%ready.size()];
    }
    void release(int index) {
        pictures[index].held.fetch_sub(1,std::memory_order_release);
    }
    void reset() {
        while (head!=tail) release(take());
        std::fill_n(dpb,8,-1);
    }
    ~Translator() {
#ifdef TEGRA_PLAYER
        stopAllocation.store(true,std::memory_order_relaxed);
        if (allocator.joinable()) allocator.join();
#endif
        if (!dev) {
            if (instance) vkDestroyInstance(instance,nullptr);
            return;
        }
#ifndef TEGRA_PLAYER
        try { drain(); } catch (...) {}
#endif
        const bool healthy=vkDeviceWaitIdle(dev)==VK_SUCCESS;
#if defined(TEGRA_PLAYER) || defined(TEGRA_BENCH)
        draw.close();
#endif
#ifdef TEGRA_PLAYER
        output.close();
        if (displayPool) vkDestroyCommandPool(dev,displayPool,nullptr);
        for (auto& s:display) if(s.fence) vkDestroyFence(dev,s.fence,nullptr);
#endif
        if (samples) {
            for (auto& d:sums) d/=samples;
            // Keep TR_TRACE and the total filter time compatible with budget.py.
            printf("Loop filter per coded frame (ms): wide %.3f strips %.3f\n",sums[5],sums[6]);
            printf("%d coded / %d visible. Per coded frame after %d warmup (ms): "
                   "CPU parse+pack %.3f submit %.3f reuse wait %.3f, GPU inter %.3f "
                   "intra %.3f filter %.3f RGB %.3f readback %.3f\n",
                   serial,visible,warmup,sums[0],sums[1],sums[2],sums[3],sums[4],
                   sums[5]+sums[6],sums[7],sums[8]);
        }
        vkDestroyCommandPool(dev,pool,nullptr);
        vkDestroyDescriptorPool(dev,descriptors,nullptr);
        for (auto& f:ring) {
            vkDestroyFence(dev,f.fence,nullptr);
            vkDestroyQueryPool(dev,f.query,nullptr);
            f.input.free(dev);
        }
        for (auto& p:pictures) p.free(dev);
        rgb.free(dev);
        readback.free(dev);
#ifdef TEGRA_PLAYER
        if (external && healthy && compiled) {
            std::lock_guard<std::mutex> lock(idleLock);
            if (!idle.dev) {
                std::swap(idle,static_cast<Programs&>(*this));
                return;
            }
        }
#endif
        for (auto pipeline:programs) vkDestroyPipeline(dev,pipeline,nullptr);
        vkDestroyPipelineLayout(dev,pipelineLayout,nullptr);
        vkDestroyDescriptorSetLayout(dev,motionBindings,nullptr);
        vkDestroyDescriptorSetLayout(dev,bindings,nullptr);
        vkDestroySampler(dev,linear,nullptr);
        vkDestroySampler(dev,nearest,nullptr);
        vkDestroyDevice(dev,nullptr);
        vkDestroyInstance(instance,nullptr);
    }
};
Translator& gpu(void *p) { return *static_cast<Translator *>(p); }
} // namespace

void *gpu_create(int w,int h,bool read,bool raw) {
    auto trans=std::make_unique<Translator>(w,h,read,raw);
    trans->init(false);
    return trans.release();
}
void gpu_drain(void *p) { gpu(p).drain(); }
void gpu_destroy(void *p) { delete &gpu(p); }
const uint16_t *gpu_readback(void *p) { return gpu(p).read(); }

int tr_begin(void *p,int w,int h,int n,int a,int b,int c,int refresh,int hidden) {
    try { return gpu(p).begin(w,h,n,a,b,c,refresh,hidden); }
    catch (...) { return -1; }
}
TrTile *tr_tile(void *p,int n) { return gpu(p).tile(n); }
void tr_emit(TrTile *tile,int k,uint32_t a,uint32_t b,uint32_t c,uint32_t d) {
    auto& s=*static_cast<Commands *>(tile->batches);
    try {
        if (k>=int(s.batch.size())) s.batch.resize(k+1);
        s.used=std::max(s.used,k+1);
        s.batch[k].push_back({a,b,c,d});
    } catch (...) { s.failed=true; }
}
int tr_finish_tile(TrTile *tile) {
    auto& s=*static_cast<Commands *>(tile->batches);
    try {
        s.jobs=s.wide.pack(tile->filters,tile->width,tile->height,
                           tile->input+s.jobOffset,s.firstCol,s.endCol);
        return s.jobs<0?-1:0;
    } catch (...) { return -1; }
}
int tr_submit(void *p,AVCodecContext *decoder,int level,int sharpness) {
    try { return gpu(p).submit(decoder,level,sharpness); } catch (...) { return -1; }
}
int tr_show_existing(void *p,int ref) {
    try { return p?gpu(p).show(ref):-1; } catch (...) { return -1; }
}

#ifdef TEGRA_PLAYER
void gpu_prepare(std::vector<uint8_t>* cache) {
    // Compile once, before the manifest arrives. Device limits are checked
    // for the largest supported format. No frame buffers are allocated.
    auto pending=std::make_unique<Translator>(3840,2160,false,true);
    pending->prepare(true,true,cache);
}
void *gpu_player(int w,int h) {
    auto start=Clock::now();
    auto trans=std::make_unique<Translator>(w,h,false,true);
    trans->init(true);
    if (w*h==3840*2160) __android_log_print(ANDROID_LOG_INFO,"ShieldHDR","Tegra 4K setup %.1fms",ms(start));
    return trans.release();
}
int gpu_take(void *p) {return gpu(p).take();}
void gpu_release(void *p,int index) {gpu(p).release(index);}
void gpu_flush(void *p) {gpu(p).reset();}
int gpu_open_output(void *p,ANativeWindow *window,float fps,const float *md) {
    return gpu(p).openOutput(window,fps,md);
}
int gpu_stage(void *p,int index,ANativeWindow *window,float fps,const float *md) {
    return gpu(p).stage(index,window,fps,md);
}
int gpu_finish(void *p,int index,int64_t deadlineNs) {
    return gpu(p).finishPicture(index,deadlineNs);
}
int gpu_present(void *p,int index,ANativeWindow *window,float fps,const float *md,uint64_t deadlineNs) {
    int result=gpu_stage(p,index,window,fps,md);
    return result==1?gpu_finish(p,index,int64_t(deadlineNs)):result;
}
#endif
