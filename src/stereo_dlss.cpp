#include "stereo_dlss.hpp"
#include "multiview.hpp"
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

namespace x4vr::stereo_dlss {
namespace {
Api api;
Eyes eyes;
std::mutex mutex; // the right eye's tags and what was logged; X4 calls Streamline from several threads
std::atomic_uint64_t left_done, right_done, right_failed, unfiltered, passed_on, presents;

// The right eye's copy of one tagged image. Map nodes keep their address, so what Streamline was given
// stays valid until X4 tags that kind of image for that viewport again.
struct Stored {
    sl::Resource resource{sl::ResourceType::eTex2d, nullptr};
    sl::SubresourceRange range;
};
std::map<std::pair<uint32_t, sl::BufferType>, Stored> stored;
// X4's last colour input and output per viewport, for the unfiltered copy.
struct Pictures { sl::Resource in{sl::ResourceType::eTex2d, nullptr}, out{sl::ResourceType::eTex2d, nullptr}; };
std::map<uint32_t, Pictures> pictures;
std::set<std::string> told;

void write(const std::string& text) { if (eyes.write) eyes.write(text); }
template<class F> void line(F f) { std::ostringstream s; f(s); write(s.str()); }
void once(const std::string& problem) { // a problem is logged the first time it happens
    { std::lock_guard lock(mutex); if (!told.insert(problem).second) return; }
    line([&](auto& s) { s << "{\"event\":\"stereo_dlss_problem\",\"what\":\"" << problem << "\"}"; });
}
bool stereo() { return eyes.active && eyes.active(); }
bool ok(sl::Result r) { return r == sl::Result::eOk; }
sl::ViewportHandle right_of(const sl::ViewportHandle& left) { return sl::ViewportHandle(right_viewport(uint32_t(left))); }
template<class T> bool is(const sl::BaseStructure* s) { return s && s->structType == T::s_structType; }

VkImageAspectFlags aspect_of(uint32_t format) {
    switch (VkFormat(format)) {
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}
// The right eye's tag for one of X4's, or false when its image has no second layer. Under `mutex`.
bool right_tag(uint32_t viewport, const sl::ResourceTag& left, sl::ResourceTag& right) {
    right = left;
    if (!left.resource) return true; // X4 takes a tag back: the same for the right eye
    const auto& from = *left.resource;
    if (from.type != sl::ResourceType::eTex2d || !from.native || !from.view) return false;
    const auto view = eyes.right_view ? eyes.right_view(VkImageView(from.view)) : VK_NULL_HANDLE;
    if (!view) return false;
    auto& mine = stored[{viewport, left.type}];
    mine.resource = from;
    mine.resource.view = view;
    // X4's own subresource range, if it gave one, else the whole first mip; layer 1 in either case.
    mine.range.aspectMask = aspect_of(from.nativeFormat); mine.range.baseMipLevel = 0; mine.range.levelCount = 1;
    const sl::BaseStructure* rest = from.next;
    if (is<sl::SubresourceRange>(rest)) {
        const auto& given = *static_cast<const sl::SubresourceRange*>(rest);
        mine.range.aspectMask = given.aspectMask; mine.range.baseMipLevel = given.baseMipLevel; mine.range.levelCount = given.levelCount;
        rest = rest->next;
    }
    mine.range.baseArrayLayer = 1; mine.range.layerCount = 1;
    mine.range.next = const_cast<sl::BaseStructure*>(rest);
    mine.resource.next = &mine.range;
    right.resource = &mine.resource;
    return true;
}
void remember(uint32_t viewport, const sl::ResourceTag& tag) { // under `mutex`
    if (!tag.resource || tag.resource->type != sl::ResourceType::eTex2d) return;
    if (tag.type == sl::kBufferTypeScalingInputColor) pictures[viewport].in = *tag.resource;
    if (tag.type == sl::kBufferTypeScalingOutputColor) pictures[viewport].out = *tag.resource;
}
// Right-eye copies of a list of tags; false when one of them has no right eye.
bool right_tags(uint32_t left, const sl::ResourceTag* tags, uint32_t count, std::vector<sl::ResourceTag>& out) {
    std::lock_guard lock(mutex);
    bool all = true;
    out.assign(count, *tags);
    for (uint32_t i = 0; i < count; ++i) {
        remember(left, tags[i]);
        all = right_tag(right_viewport(left), tags[i], out[i]) && all;
    }
    return all;
}
// The right eye's unfiltered picture in its output (both X4's layouts kept).
void show_unfiltered(uint32_t left, sl::CommandBuffer* command) {
    Pictures p;
    { std::lock_guard lock(mutex); if (const auto found = pictures.find(left); found != pictures.end()) p = found->second; }
    if (command && p.in.native && p.out.native && eyes.copy_right &&
        eyes.copy_right(VkCommandBuffer(command), VkImage(p.in.native), VkImageLayout(p.in.state), VkImage(p.out.native), VkImageLayout(p.out.state))) ++unfiltered;
    else once("the right eye's unfiltered picture could not be copied");
}
// The right eye for a viewport that has gone wrong too often is left unfiltered until X4 frees it.
constexpr uint32_t give_up_after = 30;
std::map<uint32_t, uint32_t> failures; // under `mutex`
bool given_up(uint32_t left) { std::lock_guard lock(mutex); return failures[left] >= give_up_after; }
void outcome(uint32_t left, bool success, sl::Result result) {
    uint32_t now;
    { std::lock_guard lock(mutex); now = success ? (failures[left] = 0) : ++failures[left]; }
    if (!success) {
        ++right_failed;
        once("the right eye's evaluation returned "+std::to_string(int(result)));
        if (now == give_up_after) line([&](auto& s) { s << "{\"event\":\"stereo_dlss_right_off\",\"viewport\":" << left << ",\"failures\":" << now << "}"; });
    }
}
}

void start(const Api& wanted, const Eyes& supplied) {
    std::lock_guard lock(mutex);
    api = wanted; eyes = supplied;
    stored.clear(); pictures.clear(); told.clear(); failures.clear();
    left_done = right_done = right_failed = unfiltered = passed_on = presents = 0;
}
Counters counters() { return {left_done, right_done, right_failed, unfiltered, passed_on}; }

sl::Result set_tag_for_frame(const sl::FrameToken& frame, const sl::ViewportHandle& viewport, const sl::ResourceTag* tags, uint32_t count, sl::CommandBuffer* command) {
    const multiview::Bypass streamline; // what Streamline creates or binds meanwhile is not X4's
    const auto result = api.set_tag_for_frame(frame, viewport, tags, count, command);
    if (!ok(result) || !stereo() || !tags || !count) return result;
    std::vector<sl::ResourceTag> right;
    if (!right_tags(uint32_t(viewport), tags, count, right)) { once("a tagged image has no right eye"); return result; }
    if (const auto r = api.set_tag_for_frame(frame, right_of(viewport), right.data(), count, command); !ok(r)) once("the right eye's tags returned "+std::to_string(int(r)));
    return result;
}
sl::Result set_tag(const sl::ViewportHandle& viewport, const sl::ResourceTag* tags, uint32_t count, sl::CommandBuffer* command) {
    const multiview::Bypass streamline;
    const auto result = api.set_tag(viewport, tags, count, command);
    if (!ok(result) || !stereo() || !tags || !count) return result;
    std::vector<sl::ResourceTag> right;
    if (!right_tags(uint32_t(viewport), tags, count, right)) { once("a tagged image has no right eye"); return result; }
    if (const auto r = api.set_tag(right_of(viewport), right.data(), count, command); !ok(r)) once("the right eye's tags returned "+std::to_string(int(r)));
    return result;
}
// Jitter, motion vector scale, depth direction and reset are the same for both eyes: one projection draws
// both, each eye's view shifted sideways (spirv_patch.cpp moves the motion vectors with it).
sl::Result set_constants(const sl::Constants& values, const sl::FrameToken& frame, const sl::ViewportHandle& viewport) {
    const auto result = api.set_constants(values, frame, viewport);
    if (ok(result) && stereo())
        if (const auto r = api.set_constants(values, frame, right_of(viewport)); !ok(r)) once("the right eye's constants returned "+std::to_string(int(r)));
    return result;
}
sl::Result set_options(const sl::ViewportHandle& viewport, const sl::DLSSOptions& options) {
    const auto result = api.set_options(viewport, options);
    if (ok(result) && stereo())
        if (const auto r = api.set_options(right_of(viewport), options); !ok(r)) once("the right eye's options returned "+std::to_string(int(r)));
    return result;
}
sl::Result allocate_resources(sl::CommandBuffer* command, sl::Feature feature, const sl::ViewportHandle& viewport) {
    const multiview::Bypass streamline;
    const auto result = api.allocate_resources(command, feature, viewport);
    if (ok(result) && feature == sl::kFeatureDLSS && stereo()) api.allocate_resources(command, feature, right_of(viewport));
    return result;
}
sl::Result free_resources(sl::Feature feature, const sl::ViewportHandle& viewport) {
    const auto result = api.free_resources(feature, viewport);
    if (feature == sl::kFeatureDLSS && stereo()) {
        api.free_resources(feature, right_of(viewport));
        std::lock_guard lock(mutex);
        failures.erase(uint32_t(viewport)); // a new start, possibly with other sizes
    }
    return result;
}
sl::Result evaluate(sl::Feature feature, const sl::FrameToken& frame, const sl::BaseStructure** inputs, uint32_t count, sl::CommandBuffer* command) {
    if (feature != sl::kFeatureDLSS || !stereo()) return api.evaluate(feature, frame, inputs, count, command);
    const multiview::Bypass streamline;
    // The right eye's inputs: its viewport for X4's, and its tags for X4's. Anything else is the same.
    const sl::ViewportHandle* viewport{};
    std::vector<const sl::BaseStructure*> right(inputs, inputs+count);
    std::vector<sl::ResourceTag> tags; tags.reserve(count); // keeps its addresses: reserved
    std::vector<uint32_t> tag_at;
    for (uint32_t i = 0; i < count; ++i) {
        if (is<sl::ViewportHandle>(inputs[i])) viewport = static_cast<const sl::ViewportHandle*>(inputs[i]);
        else if (is<sl::ResourceTag>(inputs[i])) { tags.push_back(*static_cast<const sl::ResourceTag*>(inputs[i])); tag_at.push_back(i); }
    }
    if (!viewport) { ++passed_on; once("DLSS evaluated without a viewport"); return api.evaluate(feature, frame, inputs, count, command); }
    const auto left = uint32_t(*viewport);
    const auto right_viewport_handle = right_of(*viewport);
    bool usable = true;
    std::vector<sl::ResourceTag> right_tags_list;
    if (!tags.empty()) {
        usable = right_tags(left, tags.data(), uint32_t(tags.size()), right_tags_list);
        if (!usable) once("an image passed to DLSS has no right eye");
        for (size_t k = 0; k < tag_at.size(); ++k) right[tag_at[k]] = &right_tags_list[k];
    }
    for (auto& input : right) if (input == static_cast<const sl::BaseStructure*>(viewport)) input = &right_viewport_handle;
    const auto result = api.evaluate(feature, frame, inputs, count, command);
    if (!ok(result)) return result; // X4 handles its own failure; the right eye keeps its last picture
    ++left_done;
    if (usable && !given_up(left)) {
        const auto r = api.evaluate(feature, frame, right.data(), count, command);
        outcome(left, ok(r), r);
        if (ok(r)) { ++right_done; return result; }
    }
    show_unfiltered(left, command);
    return result;
}
namespace {
std::atomic<void*> options_target{};
void hook_options(void* target) { // slDLSSSetOptions, once DLSS is loaded
    if (!target || api.set_options) return;
    void* expected = nullptr;
    if (!options_target.compare_exchange_strong(expected, target)) return;
    void* original{};
    if (MH_CreateHook(target, reinterpret_cast<void*>(&set_options), &original) != MH_OK) { once("slDLSSSetOptions could not be hooked"); return; }
    api.set_options = reinterpret_cast<PFun_slDLSSSetOptions*>(original); // before the hook is live
    if (MH_EnableHook(target) != MH_OK) { MH_RemoveHook(target); api.set_options = nullptr; once("slDLSSSetOptions could not be switched on"); return; }
    write("{\"event\":\"stereo_dlss_options_hooked\"}");
}
}
// X4 asks for slDLSSSetOptions once and keeps the address. Hooking the function itself (not swapping the
// address handed out) works however early X4 asked.
sl::Result feature_function(sl::Feature feature, const char* name, void*& function) {
    const auto result = api.feature_function(feature, name, function);
    if (ok(result) && feature == sl::kFeatureDLSS && name && !std::strcmp(name, "slDLSSSetOptions")) hook_options(function);
    return result;
}

namespace {
bool file_version(HMODULE module, uint32_t& major, uint32_t& minor, uint32_t& patch) {
    const auto found = FindResourceW(module, MAKEINTRESOURCEW(VS_VERSION_INFO), MAKEINTRESOURCEW(16) /* RT_VERSION */);
    const auto loaded = found ? LoadResource(module, found) : nullptr;
    const auto* bytes = loaded ? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
    const DWORD size = bytes ? SizeofResource(module, found) : 0;
    for (DWORD at = 0; at+sizeof(VS_FIXEDFILEINFO) <= size; at += 4) { // VS_VERSIONINFO keeps it 32-bit aligned
        VS_FIXEDFILEINFO info;
        std::memcpy(&info, bytes+at, sizeof(info));
        if (info.dwSignature != VS_FFI_SIGNATURE) continue;
        major = HIWORD(info.dwFileVersionMS); minor = LOWORD(info.dwFileVersionMS); patch = HIWORD(info.dwFileVersionLS);
        return true;
    }
    return false;
}
}
bool install(const Eyes& wanted) {
    static std::mutex installing;
    static bool done{};
    std::lock_guard lock(installing);
    if (done) return true;
    const auto module = GetModuleHandleW(L"sl.interposer.dll");
    if (!module) return false; // not loaded (yet), or X4 runs without DLSS support
    done = true;
    const auto refused = [](const std::string& why) {
        write("{\"event\":\"stereo_dlss_hooks\",\"installed\":false,\"why\":\""+why+"\"}");
        return true;
    };
    eyes = wanted;
    uint32_t major{}, minor{}, patch{};
    if (!file_version(module, major, minor, patch)) return refused("sl.interposer.dll has no version");
    // Every structure is checked by its type; the functions are Streamline 2's.
    if (major != 2) return refused("sl.interposer.dll is version "+std::to_string(major)+", not 2");
    Api found;
    struct Hook { const char* name; void* ours; void** original; bool needed; void* target; };
    Hook hooks[]{
        {"slSetTagForFrame", reinterpret_cast<void*>(&set_tag_for_frame), reinterpret_cast<void**>(&found.set_tag_for_frame), false, nullptr},
        {"slSetTag", reinterpret_cast<void*>(&set_tag), reinterpret_cast<void**>(&found.set_tag), false, nullptr},
        {"slSetConstants", reinterpret_cast<void*>(&set_constants), reinterpret_cast<void**>(&found.set_constants), true, nullptr},
        {"slEvaluateFeature", reinterpret_cast<void*>(&evaluate), reinterpret_cast<void**>(&found.evaluate), true, nullptr},
        {"slAllocateResources", reinterpret_cast<void*>(&allocate_resources), reinterpret_cast<void**>(&found.allocate_resources), true, nullptr},
        {"slFreeResources", reinterpret_cast<void*>(&free_resources), reinterpret_cast<void**>(&found.free_resources), true, nullptr},
        {"slGetFeatureFunction", reinterpret_cast<void*>(&feature_function), reinterpret_cast<void**>(&found.feature_function), true, nullptr}};
    for (auto& h : hooks) {
        h.target = reinterpret_cast<void*>(GetProcAddress(module, h.name));
        if (!h.target && h.needed) return refused(std::string(h.name)+" is missing");
    }
    if (const auto status = MH_Initialize(); status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) return refused("MinHook did not start");
    const auto undo = [&] { for (auto& h : hooks) if (h.target) MH_RemoveHook(h.target); };
    for (auto& h : hooks)
        if (h.target && MH_CreateHook(h.target, h.ours, h.original) != MH_OK) { undo(); return refused(std::string(h.name)+" could not be hooked"); }
    start(found, wanted); // the originals are in place before any hook is live
    for (auto& h : hooks)
        if (h.target && MH_EnableHook(h.target) != MH_OK) { undo(); api = {}; return refused(std::string(h.name)+" could not be switched on"); }
    line([&](auto& s) { s << "{\"event\":\"stereo_dlss_hooks\",\"installed\":true,\"streamline\":\"" << major << '.' << minor << '.' << patch << "\"}"; });
    return true;
}
void presented() {
    const auto n = ++presents;
    // slDLSSSetOptions exists once Streamline has loaded DLSS, which can be after the hooks went in.
    if (api.feature_function && !api.set_options && n % 60 == 1) {
        void* function{};
        if (ok(api.feature_function(sl::kFeatureDLSS, "slDLSSSetOptions", function))) hook_options(function);
    }
    if (left_done && (n == 600 || n % 5400 == 0)) {
        const auto c = counters();
        line([&](auto& s) { s << "{\"event\":\"stereo_dlss\",\"left\":" << c.left << ",\"right\":" << c.right << ",\"right_failed\":" << c.right_failed
                              << ",\"unfiltered\":" << c.unfiltered << ",\"passed_on\":" << c.passed_on << ",\"options\":" << (api.set_options != nullptr) << "}"; });
    }
}
}
