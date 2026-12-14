#pragma once
// DLSS and DLAA in native stereo (multiview.hpp), one temporal history per eye.
//
// X4 9.00 reaches DLSS through NVIDIA Streamline (sl.interposer.dll next to X4.exe) and describes one
// picture. In native stereo its images have two layers and X4's views show layer 0, the left eye. The
// layer repeats every DLSS call X4 makes for a second Streamline viewport, the right eye's: the same
// options and constants, and the same images tagged with their layer 1 views (sl::SubresourceRange,
// baseArrayLayer 1). Streamline keeps one DLSS feature per viewport, so each eye accumulates its own
// history and the eyes never mix. Types and functions: NVIDIA's Streamline headers (external/Streamline,
// MIT). When the right eye cannot be evaluated, its unfiltered picture is copied into its output, so the
// headset never shows a stale image.
#include <vulkan/vulkan.h>
#include <sl.h>
#include <sl_dlss.h>
#include <cstdint>
#include <string>

namespace x4vr::stereo_dlss {
// What native stereo supplies.
struct Eyes {
    bool (*active)() = nullptr;                          // native stereo runs on X4's device
    VkImageView (*right_view)(VkImageView) = nullptr;    // layer 1 of a view of X4's, or null
    // Puts layer 1 of `from` into layer 1 of `to`, scaled; both keep their layouts. False: not possible.
    bool (*copy_right)(VkCommandBuffer, VkImage from, VkImageLayout from_layout, VkImage to, VkImageLayout to_layout) = nullptr;
    void (*write)(const std::string&) = nullptr;         // one JSON object per call
};
// The Streamline functions the hooks pass on to.
struct Api {
    PFun_slSetTag* set_tag{};
    PFun_slSetTagForFrame* set_tag_for_frame{};
    PFun_slSetConstants* set_constants{};
    PFun_slEvaluateFeature* evaluate{};
    PFun_slAllocateResources* allocate_resources{};
    PFun_slFreeResources* free_resources{};
    PFun_slGetFeatureFunction* feature_function{};
    PFun_slDLSSSetOptions* set_options{};
};
struct Counters { uint64_t left, right, right_failed, unfiltered, passed_on; };

// Hooks the Streamline that X4 has loaded. Call when X4's device exists and at each present until it
// returns true; true also when it gave up (another Streamline major version, a hook refused). Logged.
bool install(const Eyes& eyes);
void presented(); // at each present: picks up slDLSSSetOptions once DLSS is loaded, logs now and then

// The right eye's viewport for one of X4's. X4 numbers its viewports from 0; the top bit keeps them apart.
inline uint32_t right_viewport(uint32_t left) { return left ^ 0x80000000u; }

// For tests: the hooks with the given Streamline functions behind them, without MinHook.
void start(const Api& api, const Eyes& eyes);
Counters counters();
sl::Result set_tag(const sl::ViewportHandle& viewport, const sl::ResourceTag* tags, uint32_t count, sl::CommandBuffer* command);
sl::Result set_tag_for_frame(const sl::FrameToken& frame, const sl::ViewportHandle& viewport, const sl::ResourceTag* tags, uint32_t count, sl::CommandBuffer* command);
sl::Result set_constants(const sl::Constants& values, const sl::FrameToken& frame, const sl::ViewportHandle& viewport);
sl::Result evaluate(sl::Feature feature, const sl::FrameToken& frame, const sl::BaseStructure** inputs, uint32_t count, sl::CommandBuffer* command);
sl::Result allocate_resources(sl::CommandBuffer* command, sl::Feature feature, const sl::ViewportHandle& viewport);
sl::Result free_resources(sl::Feature feature, const sl::ViewportHandle& viewport);
sl::Result feature_function(sl::Feature feature, const char* name, void*& function);
sl::Result set_options(const sl::ViewportHandle& viewport, const sl::DLSSOptions& options);
}
