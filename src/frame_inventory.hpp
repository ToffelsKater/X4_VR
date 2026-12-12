#pragma once
#include <vulkan/vulkan.h>
#include <string>

// Diagnostics for docs/MULTIVIEW_PLAN.md, stage 0 (observe.ps1 -Inventory): logs X4's render
// passes, framebuffers, attachment images and descriptor use, and the command order of every kind
// of frame. Off otherwise: none of these functions are intercepted then.
namespace x4vr::inventory {
bool enabled(); // X4VR_CAPTURE_INVENTORY=1
// `write` receives one JSON object per call and must not call back into Vulkan.
void device_created(VkInstance instance, VkPhysicalDevice physical, VkDevice device, const VkDeviceCreateInfo& info,
                    PFN_vkGetInstanceProcAddr gipa, PFN_vkGetDeviceProcAddr gdpa, void (*write)(const std::string&));
// The inventory's own hook for a device function, or null.
PFN_vkVoidFunction intercept(VkDevice device, const char* name);
// Called from the layer's existing hooks.
void descriptor_layout(VkDescriptorSetLayout layout, const VkDescriptorSetLayoutCreateInfo& info);
void descriptor_writes(uint32_t count, const VkWriteDescriptorSet* writes, uint32_t copies);
void memory_allocated(const VkMemoryAllocateInfo& info);
void swapchain_created(VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info);
void presented(uint64_t number);
}
