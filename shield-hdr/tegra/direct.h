// Standalone Android 11/Tegra prototype, to be used from one producer thread.
// Before constructing the Vulkan instance/device, enable instanceExtensions
// and deviceExtensions below and shaderStorageImageExtendedFormats.
#pragma once
#include <android/native_window.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <vector>

class DirectPQ {
public:
    static constexpr const char *instanceExtensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
        VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME
    };
    static constexpr const char *deviceExtensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    static constexpr VkFormat format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    DirectPQ() = default;
    DirectPQ(const DirectPQ&) = delete;
    DirectPQ& operator=(const DirectPQ&) = delete;
    ~DirectPQ() { close(); }

    // The window must have no other connected producer (including EGL).
    // md uses hwpresent.h order, or nullptr if the stream has no metadata.
    VkResult open(VkInstance, VkPhysicalDevice, VkDevice, VkQueue, uint32_t family,
                  ANativeWindow*, uint32_t w, uint32_t h, uint32_t frameSlots,
                  float fps, const float* md, bool testReadback = false);
    // After the selected decoder ring slot's fence has completed, call begin()
    // on its recording command buffer. Render to view() in COLOR_ATTACHMENT_OPTIMAL.
    VkResult begin(VkCommandBuffer cmd, uint32_t slot, uint64_t timeoutNs=100000000ull);
    VkImageView view() const { return images[index].view; }
    // Call after the render pass. The optional copy is for verification only.
    void end(VkCommandBuffer cmd, VkBuffer testCopy = VK_NULL_HANDLE);
    // Adds acquire + release semaphores to the translator's queue submission.
    // Only call present() after submission succeeds. Do not use for hidden frames.
    void sync(VkSubmitInfo& submit);
    VkResult present(uint64_t deadlineNs=0);
    // Discard a rendered picture while keeping the acquired image for a
    // complete overwrite. Pass the fence associated with that specific draw.
    VkResult discard(VkFence draw);
    void close(); // Before vkDestroyDevice/vkDestroyInstance, never per frame.

private:
    struct Image {
        VkImage handle{};
        VkImageView view{};
        VkSemaphore done{};
    };
    VkInstance instance{};
    VkDevice device{};
    VkQueue queue{};
    ANativeWindow* window{};
    VkSurfaceKHR surface{};
    VkSwapchainKHR chain{};
    VkExtent2D extent{};
    uint32_t index{}, activeSlot{}, presentId{};
    bool acquired{}, retained{};
    std::vector<Image> images;
    std::vector<VkSemaphore> available;
    VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
};
