#pragma once
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <cstdint>
#include <string>

// Native stereo, docs/MULTIVIEW_PLAN.md: X4 records one frame, and the GPU draws it into two-layer
// images through VK_KHR_multiview. Layer 0 is the left eye, layer 1 the right eye.
// These hooks sit below all other hooks of the layer: those call down through get_proc.
namespace x4vr::multiview {
// Switches the multiview feature on in X4's device info, and puts X4's structures back when it
// goes out of scope. on() is false when the GPU has no multiview; X4 then runs unchanged.
class Enable {
public:
    Enable(VkPhysicalDevice physical, PFN_vkGetPhysicalDeviceFeatures2 query, VkDeviceCreateInfo& info);
    ~Enable();
    Enable(const Enable&) = delete;
    Enable& operator=(const Enable&) = delete;
    bool on() const { return on_; }
private:
    VkPhysicalDeviceMultiviewFeatures own_{};
    VkBool32* changed_{};
    VkBool32 before_{};
    bool on_{};
};
struct Options {
    float eye_x[2]{};          // eye positions along camera x in metres; both 0 = two identical eyes
    float nearest = 0;           // SpirvPatchOptions::nearest
    uint32_t compare_every = 0; // log how far both layers of every n-th presented image differ; 0 = never
    void (*write)(const std::string&) = nullptr; // one JSON object per call; must not call Vulkan
};
void device_created(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, PFN_vkGetDeviceProcAddr next,
                    PFN_vkSetDeviceLoaderData loader_data, const Options& options);
bool active();
// The hook for a device function, or the next layer's function. Usable as vkGetDeviceProcAddr.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_proc(VkDevice device, const char* name);
PFN_vkVoidFunction intercept(const char* name); // only the hook, or null
// While one exists, objects created on this thread are not X4's (VR runtimes work on X4's device).
struct Bypass { Bypass(); ~Bypass(); Bypass(const Bypass&) = delete; Bypass& operator=(const Bypass&) = delete; };
}
