// Checks the native stereo DLSS hooks (src/stereo_dlss.cpp) against a fake Streamline: every call X4
// makes reaches Streamline once for X4's viewport and once for the right eye's, with the right eye's
// layer of each image; without native stereo, or for other features, calls pass through unchanged.
#include "../src/stereo_dlss.hpp"
#include <cstdio>
#include <string>
#include <vector>

namespace {
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) { ++failures; std::printf("FAILED: %s\n", what.c_str()); }
}
namespace dlss = x4vr::stereo_dlss;

struct Tagged { uint32_t viewport; sl::BufferType type; void* view; uint32_t layer; uint32_t aspect; };
struct Call { std::string what; uint32_t viewport; };
std::vector<Call> calls;
std::vector<Tagged> tags;
bool right_fails = false, stereo = true;
int copies = 0;
VkImage copied_from{}, copied_to{};

void record_tags(const sl::ViewportHandle& viewport, const sl::ResourceTag* list, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        const auto& r = *list[i].resource;
        uint32_t layer = 0, aspect = 0;
        if (r.next && r.next->structType == sl::SubresourceRange::s_structType) {
            const auto& range = *static_cast<const sl::SubresourceRange*>(r.next);
            layer = range.baseArrayLayer; aspect = range.aspectMask;
        }
        tags.push_back({uint32_t(viewport), list[i].type, r.view, layer, aspect});
    }
}
sl::Result fake_tag_for_frame(const sl::FrameToken&, const sl::ViewportHandle& viewport, const sl::ResourceTag* list, uint32_t count, sl::CommandBuffer*) {
    calls.push_back({"tag", uint32_t(viewport)}); record_tags(viewport, list, count); return sl::Result::eOk;
}
sl::Result fake_tag(const sl::ViewportHandle& viewport, const sl::ResourceTag* list, uint32_t count, sl::CommandBuffer*) {
    calls.push_back({"old tag", uint32_t(viewport)}); record_tags(viewport, list, count); return sl::Result::eOk;
}
sl::Result fake_constants(const sl::Constants&, const sl::FrameToken&, const sl::ViewportHandle& viewport) {
    calls.push_back({"constants", uint32_t(viewport)}); return sl::Result::eOk;
}
sl::Result fake_options(const sl::ViewportHandle& viewport, const sl::DLSSOptions&) {
    calls.push_back({"options", uint32_t(viewport)}); return sl::Result::eOk;
}
sl::Result fake_evaluate(sl::Feature, const sl::FrameToken&, const sl::BaseStructure** inputs, uint32_t count, sl::CommandBuffer*) {
    uint32_t viewport = UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i)
        if (inputs[i]->structType == sl::ViewportHandle::s_structType) viewport = uint32_t(*static_cast<const sl::ViewportHandle*>(inputs[i]));
        else if (inputs[i]->structType == sl::ResourceTag::s_structType) record_tags(sl::ViewportHandle(viewport), static_cast<const sl::ResourceTag*>(inputs[i]), 1);
    calls.push_back({"evaluate", viewport});
    return right_fails && viewport == dlss::right_viewport(0) ? sl::Result::eErrorInvalidParameter : sl::Result::eOk;
}
sl::Result fake_allocate(sl::CommandBuffer*, sl::Feature, const sl::ViewportHandle& viewport) { calls.push_back({"allocate", uint32_t(viewport)}); return sl::Result::eOk; }
sl::Result fake_free(sl::Feature, const sl::ViewportHandle& viewport) { calls.push_back({"free", uint32_t(viewport)}); return sl::Result::eOk; }
sl::Result fake_feature_function(sl::Feature, const char*, void*& function) { function = nullptr; return sl::Result::eOk; }

// Views 1..99 are X4's (layer 0); view v+1000 is its right eye. View 99 has none (a single-layer image).
VkImageView right_view(VkImageView view) {
    const auto v = reinterpret_cast<uintptr_t>(view);
    return v && v < 99 ? reinterpret_cast<VkImageView>(v+1000) : VK_NULL_HANDLE;
}
bool copy_right(VkCommandBuffer, VkImage from, VkImageLayout, VkImage to, VkImageLayout) { ++copies; copied_from = from; copied_to = to; return true; }

template<class T> T* handle(uintptr_t value) { return reinterpret_cast<T*>(value); }
sl::Resource image(uintptr_t view, VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT) {
    sl::Resource r(sl::ResourceType::eTex2d, handle<void>(view+5000), nullptr, handle<void>(view), uint32_t(VK_IMAGE_LAYOUT_GENERAL));
    r.nativeFormat = uint32_t(format);
    return r;
}
void reset(bool with_stereo = true) {
    dlss::Api api;
    api.set_tag_for_frame = fake_tag_for_frame; api.set_tag = fake_tag; api.set_constants = fake_constants; api.set_options = fake_options;
    api.evaluate = fake_evaluate; api.allocate_resources = fake_allocate; api.free_resources = fake_free; api.feature_function = fake_feature_function;
    dlss::Eyes eyes;
    stereo = with_stereo;
    eyes.active = [] { return stereo; };
    eyes.right_view = right_view; eyes.copy_right = copy_right;
    dlss::start(api, eyes);
    calls.clear(); tags.clear(); copies = 0; right_fails = false;
}
bool called(const std::string& what, std::initializer_list<uint32_t> viewports) {
    std::vector<uint32_t> found;
    for (const auto& c : calls) if (c.what == what) found.push_back(c.viewport);
    return found == std::vector<uint32_t>(viewports);
}
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    alignas(16) unsigned char token_bytes[64]{}; // the fake never reads the frame token
    const auto& frame = *reinterpret_cast<const sl::FrameToken*>(token_bytes);
    const sl::ViewportHandle viewport(0u);
    const auto right = dlss::right_viewport(0);
    expect(right != 0 && dlss::right_viewport(right) == 0, "the right viewport is not distinct from X4's");

    reset();
    auto color = image(1), depth = image(2, VK_FORMAT_D32_SFLOAT_S8_UINT), output = image(3);
    const sl::ResourceTag list[]{{&color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent},
                                 {&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent},
                                 {&output, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent}};
    expect(dlss::set_tag_for_frame(frame, viewport, list, 3, nullptr) == sl::Result::eOk, "tagging failed");
    expect(called("tag", {0, right}), "tags are not set for both eyes");
    expect(tags.size() == 6, "wrong number of tags");
    if (tags.size() == 6) {
        expect(tags[0].view == handle<void>(1) && !tags[0].layer, "X4's tag was changed");
        expect(tags[3].viewport == right && tags[3].view == handle<void>(1001) && tags[3].layer == 1 && tags[3].aspect == VK_IMAGE_ASPECT_COLOR_BIT,
               "the right eye's colour tag is not layer 1 of the right view");
        expect(tags[4].view == handle<void>(1002) && tags[4].layer == 1 && tags[4].aspect == VK_IMAGE_ASPECT_DEPTH_BIT, "the right eye's depth tag is wrong");
    }
    expect(!color.next, "X4's resource was changed");

    tags.clear();
    expect(dlss::set_tag(viewport, list, 1, nullptr) == sl::Result::eOk && called("old tag", {0, right}), "slSetTag is not repeated for the right eye");

    sl::Constants constants;
    dlss::set_constants(constants, frame, viewport);
    expect(called("constants", {0, right}), "constants are not set for both eyes");
    sl::DLSSOptions options;
    dlss::set_options(viewport, options);
    expect(called("options", {0, right}), "options are not set for both eyes");
    dlss::allocate_resources(nullptr, sl::kFeatureDLSS, viewport);
    expect(called("allocate", {0, right}), "resources are not allocated for both eyes");

    // Evaluation with the viewport and a tag among the inputs.
    tags.clear();
    const sl::BaseStructure* inputs[]{&viewport, &list[0]};
    expect(dlss::evaluate(sl::kFeatureDLSS, frame, inputs, 2, handle<sl::CommandBuffer>(7)) == sl::Result::eOk, "evaluation failed");
    expect(called("evaluate", {0, right}), "DLSS is not evaluated for both eyes");
    expect(tags.size() == 2 && tags[1].viewport == right && tags[1].view == handle<void>(1001) && tags[1].layer == 1, "the right eye's evaluation has X4's image");
    expect(inputs[0] == &viewport, "X4's inputs were changed");
    expect(!copies, "a picture was copied although DLSS worked");
    const auto c = dlss::counters();
    expect(c.left == 1 && c.right == 1 && !c.right_failed, "wrong counters");

    // The right eye fails: its unfiltered picture goes to its output instead.
    calls.clear(); right_fails = true;
    expect(dlss::evaluate(sl::kFeatureDLSS, frame, inputs, 2, handle<sl::CommandBuffer>(7)) == sl::Result::eOk, "X4 saw the right eye's failure");
    expect(copies == 1 && copied_from == handle<VkImage_T>(5001) && copied_to == handle<VkImage_T>(5003), "the unfiltered picture was not copied into the output");
    // After many failures the right eye is not tried any more until X4 frees the viewport.
    for (int i = 0; i < 40; ++i) dlss::evaluate(sl::kFeatureDLSS, frame, inputs, 2, handle<sl::CommandBuffer>(7));
    calls.clear();
    dlss::evaluate(sl::kFeatureDLSS, frame, inputs, 2, handle<sl::CommandBuffer>(7));
    expect(called("evaluate", {0}), "a failing right eye is still evaluated");
    dlss::free_resources(sl::kFeatureDLSS, viewport);
    expect(called("free", {0, right}), "resources are not freed for both eyes");
    right_fails = false; calls.clear();
    dlss::evaluate(sl::kFeatureDLSS, frame, inputs, 2, handle<sl::CommandBuffer>(7));
    expect(called("evaluate", {0, right}), "the right eye stays off after X4 freed the viewport");

    // An image without a right eye: X4's call only, and the right eye gets its unfiltered picture.
    calls.clear(); copies = 0;
    auto single = image(99);
    const sl::ResourceTag lone{&single, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent};
    dlss::set_tag_for_frame(frame, viewport, &lone, 1, nullptr);
    expect(called("tag", {0}), "a single-layer image was tagged for the right eye");
    const sl::BaseStructure* lone_inputs[]{&viewport, &lone};
    dlss::evaluate(sl::kFeatureDLSS, frame, lone_inputs, 2, handle<sl::CommandBuffer>(7));
    expect(called("evaluate", {0}), "the right eye was evaluated with a single-layer image");

    // Other features and mono pass through once.
    calls.clear();
    dlss::evaluate(sl::kFeatureDLSS_G, frame, inputs, 2, nullptr);
    expect(called("evaluate", {0}), "another feature was evaluated twice");
    reset(false);
    dlss::set_tag_for_frame(frame, viewport, list, 3, nullptr);
    dlss::set_constants(constants, frame, viewport);
    dlss::evaluate(sl::kFeatureDLSS, frame, inputs, 2, nullptr);
    expect(called("tag", {0}) && called("constants", {0}) && called("evaluate", {0}), "mono calls were repeated");

    if (failures) std::printf("%d check(s) failed\n", failures);
    else std::printf("all checks passed\n");
    return failures ? 1 : 0;
}
