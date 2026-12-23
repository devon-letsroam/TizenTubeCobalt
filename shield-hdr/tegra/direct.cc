#include "direct.h"
#include <android/data_space.h>
#include <android/hardware_buffer.h>
#include <algorithm>
#include <cstdio>
#include <cassert>
#include <ctime>

namespace {
constexpr VkPipelineStageFlags colorStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
constexpr VkImageSubresourceRange color{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
constexpr int pq = ADATASPACE_BT2020_PQ;

// Same Android 11 layout guard and HDR metadata ABI as hwpresent.cc.
// The production presenter can share these definitions.
struct NativeBase {
    int magic, version;
    void* reserved[4];
    void (*incRef)(NativeBase*);
    void (*decRef)(NativeBase*);
};
struct Window {
    NativeBase common;
    uint32_t flags;
    int minSwapInterval, maxSwapInterval;
    float xdpi, ydpi;
    intptr_t oem[4];
    void (*before[5])();
    int (*perform)(Window*, int, ...);
    void (*after[4])();
};
constexpr int magic = ('_' << 24) | ('w' << 16) | ('n' << 8) | 'd';
struct XY { float x,y; };
struct Mastering { XY r, g, b, white; float maxLum,minLum; };
struct Light { float maxCLL,maxFALL; };
bool tag(ANativeWindow *window, const float *md) {
    auto *w = reinterpret_cast<Window*>(window);
    const bool abi = w->common.magic == magic && w->common.version == sizeof(Window) && w->perform;
    // AOSP 11 advertises only sRGB/P3 for the 10-bit UNORM swapchain.
    // The native producer's dataspace is applied as each buffer is queued.
    // Use the same private fallback as the GL presenter for ImageReader.
    int rc = ANativeWindow_setBuffersDataSpace(window,pq);
    if (rc && abi) rc = w->perform(w,19,pq);
    int space = ANativeWindow_getBuffersDataSpace(window);
    printf("native dataspace rc=%d queried=%d (BT.2020 PQ=%d)\n",rc,space,pq);
    if (rc || space != pq) return false;
    if (md) {
        if (!abi) return false;
        Mastering m{{md[0],md[1]},{md[2],md[3]},{md[4],md[5]},{md[6],md[7]},md[8],md[9]};
        if (w->perform(w,32,&m)) return false;
        Light l{md[10],md[11]};
        if (md[10] > 0 && w->perform(w,33,&l)) return false;
    }
    return true;
}

void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags src, VkPipelineStageFlags dst, VkAccessFlags before, VkAccessFlags after) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout=from;
    b.newLayout=to;
    b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    b.image=image;
    b.subresourceRange=color;
    b.srcAccessMask=before;
    b.dstAccessMask=after;
    vkCmdPipelineBarrier(cmd,src,dst,0,0,nullptr,0,nullptr,1,&b);
}
} // namespace

VkResult DirectPQ::open(VkInstance inst, VkPhysicalDevice gpu, VkDevice dev, VkQueue q, uint32_t family,
                        ANativeWindow *win, uint32_t w, uint32_t h, uint32_t slots,
                        float fps, const float* md, bool testReadback) {
    if (device || !win || !w || !h || !slots || slots>8) return VK_ERROR_INITIALIZATION_FAILED;
    device=dev;
    instance=inst;
    queue=q;
    window=win;
    extent={w,h};
    // vkCreateAndroidSurfaceKHR takes its own strong reference to the window.
    VkAndroidSurfaceCreateInfoKHR ac{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    ac.window=window;
    auto fail = [this](const char *where, VkResult r){
        fprintf(stderr,"PQ output: %s failed (%d)\n",where,r);
        close();
        return r;
    };
#define TRY(call) do { VkResult r_ = call; if (r_ != VK_SUCCESS) return fail(#call, r_); } while (0)
    TRY(vkCreateAndroidSurfaceKHR(instance,&ac,nullptr,&surface));
    VkBool32 presentable=VK_FALSE;
    TRY(vkGetPhysicalDeviceSurfaceSupportKHR(gpu,family,surface,&presentable));
    if (!presentable) return fail("compute queue cannot present",VK_ERROR_FEATURE_NOT_PRESENT);
    VkSurfaceCapabilitiesKHR caps{};
    TRY(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu,surface,&caps));
    VkImageUsageFlags need=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (testReadback) need|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    printf("window %ux%u, requested %ux%u, usage=0x%x, images=%u..%u\n",
           caps.currentExtent.width,caps.currentExtent.height,w,h,caps.supportedUsageFlags,
           caps.minImageCount,caps.maxImageCount);
    if ((caps.supportedUsageFlags & need) != need || w<caps.minImageExtent.width ||
        h<caps.minImageExtent.height || w>caps.maxImageExtent.width || h>caps.maxImageExtent.height)
        return fail("window dimensions or usage",VK_ERROR_FORMAT_NOT_SUPPORTED);

    uint32_t n=0;
    TRY(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&n,nullptr));
    std::vector<VkSurfaceFormatKHR> formats(n);
    TRY(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&n,formats.data()));
    bool standard=false, hdr=false;
    for (auto f : formats) {
        if (f.format!=format) continue;
        standard|=f.colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        hdr|=f.colorSpace==VK_COLOR_SPACE_HDR10_ST2084_EXT;
    }
    printf("RGB10A2 UNORM advertised sRGB=%d PQ=%d\n",standard,hdr);
    if (!hdr && !standard) return fail("RGB10A2 format",VK_ERROR_FORMAT_NOT_SUPPORTED);
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface=surface;
    ci.minImageCount=std::max(caps.minImageCount,5u);
    if (caps.maxImageCount) ci.minImageCount=std::min(ci.minImageCount,caps.maxImageCount);
    ci.imageFormat=format;
    ci.imageColorSpace=hdr?VK_COLOR_SPACE_HDR10_ST2084_EXT:VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent=extent;
    ci.imageArrayLayers=1;
    ci.imageUsage=need;
    ci.preTransform=caps.currentTransform;
    ci.compositeAlpha=VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    // The display can hold multiple 10-bit buffers through a mode change.
    // FIFO preserves every frame. Keep enough slots for both the compositor
    // and the decoder without blocking Media3's next output.
    ci.presentMode=VK_PRESENT_MODE_FIFO_KHR;
    ci.clipped=VK_FALSE;
    TRY(vkCreateSwapchainKHR(device,&ci,nullptr,&chain));
    if (ANativeWindow_getFormat(window)!=AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM)
        return fail("10-bit window",VK_ERROR_FORMAT_NOT_SUPPORTED);
    if (!tag(window,md)) return fail("BT.2020 PQ or HDR metadata",VK_ERROR_FORMAT_NOT_SUPPORTED);
    if (fps>0) ANativeWindow_setFrameRate(window,fps,ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
    TRY(vkGetSwapchainImagesKHR(device,chain,&n,nullptr));
    if (!n) return fail("empty swapchain",VK_ERROR_INITIALIZATION_FAILED);
    std::vector<VkImage> handles(n);
    TRY(vkGetSwapchainImagesKHR(device,chain,&n,handles.data()));
    images.resize(n);
    available.resize(slots);
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto &s : available) TRY(vkCreateSemaphore(device,&sem,nullptr,&s));
    for (uint32_t i=0; i<n; ++i) {
        auto& image=images[i];
        image.handle=handles[i];
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image=image.handle;
        vi.viewType=VK_IMAGE_VIEW_TYPE_2D;
        vi.format=format;
        vi.subresourceRange=color;
        TRY(vkCreateImageView(device,&vi,nullptr,&image.view));
        // A slot fence only covers rendering. The presentation engine may
        // still be consuming this semaphore until its image is re-acquired.
        TRY(vkCreateSemaphore(device,&sem,nullptr,&image.done));
    }
    printf("graphics swapchain ready, %u images, %u decoder slots\n",n,slots);
    return VK_SUCCESS;
#undef TRY
}

VkResult DirectPQ::begin(VkCommandBuffer cmd, uint32_t slot) {
    if (!chain || acquired || slot>=available.size()) return VK_ERROR_INITIALIZATION_FAILED;
    needsAcquireWait=!retained;
    if (!retained) {
        VkResult r=vkAcquireNextImageKHR(device,chain,100000000ull,available[slot],VK_NULL_HANDLE,&index);
        if (r!=VK_SUCCESS && r!=VK_SUBOPTIMAL_KHR) return r;
    }
    retained=false;
    activeSlot=slot;
    acquired=true;
    // Full overwrite. Chain the first transition to the acquire semaphore.
    barrier(cmd,images[index].handle,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            colorStage,colorStage,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    return VK_SUCCESS;
}

void DirectPQ::end(VkCommandBuffer cmd, VkBuffer testCopy) {
    assert(acquired);
    const auto img=images[index].handle;
    if (testCopy) {
        barrier(cmd,img,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                colorStage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent={extent.width,extent.height,1};
        vkCmdCopyImageToBuffer(cmd,img,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,testCopy,1,&copy);
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                             0,1,&b,0,nullptr,0,nullptr);
        barrier(cmd,img,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,VK_ACCESS_TRANSFER_READ_BIT,0);
    } else {
        barrier(cmd,img,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                colorStage,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,0);
    }
}

void DirectPQ::sync(VkSubmitInfo& submit) {
    assert(acquired && !submit.waitSemaphoreCount && !submit.signalSemaphoreCount);
    if (needsAcquireWait) {
        submit.waitSemaphoreCount=1;
        submit.pWaitSemaphores=&available[activeSlot];
        submit.pWaitDstStageMask=&waitAt;
    }
    submit.signalSemaphoreCount=1;
    submit.pSignalSemaphores=&images[index].done;
}

VkResult DirectPQ::discard(VkFence draw) {
    if (!acquired || !chain || !draw) return VK_ERROR_INITIALIZATION_FAILED;
    // There will be no queuePresent wait on this image. A wait-only submit
    // followed by re-signalling the same binary semaphore can stall Tegra's
    // Android sync fence. Retire only this draw and give the retained image
    // a fresh semaphore before its next complete overwrite.
    VkResult result=vkWaitForFences(device,1,&draw,VK_TRUE,350000000ull);
    if (result!=VK_SUCCESS) return result;
    VkSemaphore next{};
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    result=vkCreateSemaphore(device,&sem,nullptr,&next);
    if (result!=VK_SUCCESS) return result;
    vkDestroySemaphore(device,images[index].done,nullptr);
    images[index].done=next;
    acquired=false;
    retained=true;
    return VK_SUCCESS;
}

VkResult DirectPQ::present(uint64_t deadlineNs) {
    assert(acquired);
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    // Cobalt releases a frame up to 50 ms ahead of the audio clock.
    // Pass its monotonic Android timestamp to the compositor. Never queue
    // a bad timestamp far into the future and block the rest of the video.
    VkPresentTimeGOOGLE time{};
    VkPresentTimesInfoGOOGLE times{VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE};
    // Android 11 keeps the producer's last explicit timestamp until the
    // next nonzero timestamp. Do not reuse a pre-seek time on a late draw.
    if (deadlineNs || presentId) {
        timespec ts{};
        if (clock_gettime(CLOCK_MONOTONIC,&ts)==0) {
            const uint64_t now=uint64_t(ts.tv_sec)*1000000000ull+ts.tv_nsec;
            if (deadlineNs<=now || deadlineNs-now>100000000ull) deadlineNs=now;
            time={++presentId,deadlineNs};
            times.swapchainCount=1;
            times.pTimes=&time;
            pi.pNext=&times;
        }
    }
    pi.waitSemaphoreCount=pi.swapchainCount=1;
    pi.pWaitSemaphores=&images[index].done;
    pi.pSwapchains=&chain;
    pi.pImageIndices=&index;
    acquired=false;
    VkResult r=vkQueuePresentKHR(queue,&pi);
    if (r!=VK_SUCCESS && r!=VK_SUBOPTIMAL_KHR) return r;
    if (ANativeWindow_getBuffersDataSpace(window)!=pq) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return VK_SUCCESS;
}

void DirectPQ::close() {
    if (!device) return;
    if (chain) vkQueueWaitIdle(queue);
    for (auto s : available) if (s) vkDestroySemaphore(device,s,nullptr);
    available.clear();
    for (auto& image : images) {
        if (image.done) vkDestroySemaphore(device,image.done,nullptr);
        if (image.view) vkDestroyImageView(device,image.view,nullptr);
    }
    images.clear();
    if (chain) vkDestroySwapchainKHR(device,chain,nullptr);
    if (surface) vkDestroySurfaceKHR(instance,surface,nullptr);
    chain={};
    surface={};
    device={};
    acquired=retained=needsAcquireWait=false;
    presentId=0;
}
