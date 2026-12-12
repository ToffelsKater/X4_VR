#include <windows.h>
#include "frame_inventory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace x4vr::inventory {
namespace {
#define INVENTORY_FUNCTIONS(F) \
    F(CreateImage) F(DestroyImage) F(CreateImageView) F(BindImageMemory) F(BindImageMemory2) F(CreateRenderPass) F(CreateRenderPass2) \
    F(CreateFramebuffer) F(BeginCommandBuffer) F(QueueSubmit) F(QueueSubmit2) F(CmdExecuteCommands) \
    F(CmdBeginRenderPass) F(CmdBeginRenderPass2) F(CmdNextSubpass) F(CmdBeginRendering) F(CmdEndRenderPass) F(CmdClearAttachments) \
    F(CmdDraw) F(CmdDrawIndexed) F(CmdDrawIndirect) F(CmdDrawIndexedIndirect) F(CmdBindPipeline) F(CmdDispatch) F(CmdDispatchIndirect) \
    F(CmdCopyImage) F(CmdBlitImage) F(CmdResolveImage) F(CmdClearColorImage) F(CmdClearDepthStencilImage) \
    F(CmdCopyBufferToImage) F(CmdCopyImageToBuffer) F(CmdPipelineBarrier) F(CmdPipelineBarrier2)
// ponytail: one device. X4 creates exactly one; a second device (a VR runtime's) is not recorded.
struct Next {
    VkDevice device{};
#define MEMBER(name) PFN_vk##name name{};
    INVENTORY_FUNCTIONS(MEMBER)
#undef MEMBER
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements{};
} next;
void (*write_line)(const std::string&){};
template<class T> uint64_t handle(T value) { return reinterpret_cast<uint64_t>(value); }
template<class Writer> void line(Writer writer) noexcept {
    try { std::ostringstream s; writer(s); write_line(s.str()); } catch (...) {}
}

struct Command { const char* kind; std::array<uint64_t, 6> values; uint32_t draws; };
using Commands = std::vector<Command>;
std::mutex mutex; // everything below
std::unordered_map<VkCommandBuffer, Commands> recorded;
Commands frame;                                    // submitted since the last present
std::unordered_map<uint64_t, uint64_t> image_kind; // attachment and storage images: format << 32 | size class
std::unordered_map<VkCommandBuffer, uint64_t> compute_pipeline;
std::set<std::vector<uint64_t>> kinds_written;     // kinds of command in the frames written so far
uint64_t last_written{};
uint32_t frames_written{};
std::map<std::array<uint64_t, 3>, uint32_t> highest; // (binding, type, set) -> highest array element written
bool copies_reported{};

void note(VkCommandBuffer c, const char* kind, std::array<uint64_t, 6> values = {}) {
    std::lock_guard lock(mutex);
    recorded[c].push_back({kind, values, 0});
}
void drawn(VkCommandBuffer c) {
    std::lock_guard lock(mutex);
    auto& commands = recorded[c];
    for (auto i = commands.rbegin(); i != commands.rend(); ++i) // the pass or subpass this draw belongs to
        if (i->kind[0] == 'p' || i->kind[0] == 's') { ++i->draws; return; }
    commands.push_back({"pass_continued", {}, 1}); // secondary command buffer
}
void submitted(VkCommandBuffer c) {
    const auto found = recorded.find(c);
    if (found != recorded.end()) frame.insert(frame.end(), found->second.begin(), found->second.end());
}
uint64_t layers(const VkImageSubresourceLayers& s) { return uint64_t(s.baseArrayLayer) << 32 | s.layerCount; }
uint64_t layers(const VkImageSubresourceRange& s) { return uint64_t(s.baseArrayLayer) << 32 | s.layerCount; }
bool tracked(VkImage image) { std::lock_guard lock(mutex); return image_kind.count(handle(image)) != 0; }

template<class Attachment> void attachment(std::ostream& s, const Attachment& a) {
    s << "{\"format\":" << a.format << ",\"samples\":" << a.samples << ",\"load\":" << a.loadOp << ",\"store\":" << a.storeOp
      << ",\"stencil_load\":" << a.stencilLoadOp << ",\"initial\":" << a.initialLayout << ",\"final\":" << a.finalLayout << '}';
}
template<class References> void references(std::ostream& s, const char* name, uint32_t count, const References* list) {
    s << ",\"" << name << "\":[";
    for (uint32_t i = 0; list && i < count; ++i) s << (i ? "," : "") << int64_t(int32_t(list[i].attachment));
    s << ']';
}
template<class Info> void render_pass(VkRenderPass pass, const Info& info) {
    line([&](auto& s) {
        s << "{\"event\":\"render_pass\",\"pass\":" << handle(pass) << ",\"attachments\":[";
        for (uint32_t i = 0; i < info.attachmentCount; ++i) { if (i) s << ','; attachment(s, info.pAttachments[i]); }
        s << "],\"subpasses\":[";
        for (uint32_t i = 0; i < info.subpassCount; ++i) {
            const auto& p = info.pSubpasses[i];
            s << (i ? "," : "") << "{\"bind_point\":" << p.pipelineBindPoint;
            references(s, "input", p.inputAttachmentCount, p.pInputAttachments);
            references(s, "color", p.colorAttachmentCount, p.pColorAttachments);
            references(s, "resolve", p.colorAttachmentCount, p.pResolveAttachments);
            references(s, "depth", 1, p.pDepthStencilAttachment);
            s << '}';
        }
        s << "],\"dependencies\":" << info.dependencyCount << ",\"next\":[";
        bool first = true;
        for (auto* n = static_cast<const VkBaseInStructure*>(info.pNext); n; n = n->pNext) { s << (first ? "" : ",") << n->sType; first = false; }
        s << "]}";
    });
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice d, const VkImageCreateInfo* info, const VkAllocationCallbacks* a, VkImage* out) {
    const auto result = next.CreateImage(d, info, a, out);
    constexpr auto interesting = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    if (result != VK_SUCCESS || !(info->usage & interesting)) return result;
    VkMemoryRequirements need{};
    next.GetImageMemoryRequirements(d, *out, &need);
    { std::lock_guard lock(mutex); image_kind[handle(*out)] = uint64_t(info->format) << 32 | info->extent.width; }
    line([&](auto& s) {
        s << "{\"event\":\"image\",\"image\":" << handle(*out) << ",\"format\":" << info->format << ",\"type\":" << info->imageType
          << ",\"width\":" << info->extent.width << ",\"height\":" << info->extent.height << ",\"depth\":" << info->extent.depth
          << ",\"mips\":" << info->mipLevels << ",\"layers\":" << info->arrayLayers << ",\"samples\":" << info->samples
          << ",\"usage\":" << info->usage << ",\"flags\":" << info->flags << ",\"tiling\":" << info->tiling << ",\"bytes\":" << need.size
          << ",\"memory_types\":" << need.memoryTypeBits << '}';
    });
    return result;
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice d, VkImage image, const VkAllocationCallbacks* a) {
    bool known;
    { std::lock_guard lock(mutex); known = image_kind.erase(handle(image)) != 0; }
    if (known) line([&](auto& s) { s << "{\"event\":\"image_destroyed\",\"image\":" << handle(image) << '}'; });
    next.DestroyImage(d, image, a);
}
VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice d, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* a, VkImageView* out) {
    const auto result = next.CreateImageView(d, info, a, out);
    // Swapchain images are not in image_kind; their views reach the framebuffer event.
    if (result == VK_SUCCESS && tracked(info->image)) line([&](auto& s) {
        const auto& r = info->subresourceRange;
        s << "{\"event\":\"image_view\",\"view\":" << handle(*out) << ",\"image\":" << handle(info->image) << ",\"type\":" << info->viewType
          << ",\"format\":" << info->format << ",\"aspect\":" << r.aspectMask << ",\"mip\":" << r.baseMipLevel << ",\"mips\":" << int64_t(int32_t(r.levelCount))
          << ",\"layer\":" << r.baseArrayLayer << ",\"layers\":" << int64_t(int32_t(r.layerCount)) << '}';
    });
    return result;
}
void image_bound(VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    if (tracked(image)) line([&](auto& s) { s << "{\"event\":\"image_memory\",\"image\":" << handle(image) << ",\"memory\":" << handle(memory) << ",\"offset\":" << offset << '}'; });
}
VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory(VkDevice d, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    const auto result = next.BindImageMemory(d, image, memory, offset);
    if (result == VK_SUCCESS) image_bound(image, memory, offset);
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory2(VkDevice d, uint32_t count, const VkBindImageMemoryInfo* infos) {
    const auto result = next.BindImageMemory2(d, count, infos);
    if (result == VK_SUCCESS) for (uint32_t i = 0; i < count; ++i) image_bound(infos[i].image, infos[i].memory, infos[i].memoryOffset);
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice d, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks* a, VkRenderPass* out) {
    const auto result = next.CreateRenderPass(d, info, a, out);
    if (result == VK_SUCCESS) render_pass(*out, *info);
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2(VkDevice d, const VkRenderPassCreateInfo2* info, const VkAllocationCallbacks* a, VkRenderPass* out) {
    const auto result = next.CreateRenderPass2(d, info, a, out);
    if (result == VK_SUCCESS) render_pass(*out, *info);
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks* a, VkFramebuffer* out) {
    const auto result = next.CreateFramebuffer(d, info, a, out);
    if (result == VK_SUCCESS) line([&](auto& s) {
        s << "{\"event\":\"framebuffer\",\"framebuffer\":" << handle(*out) << ",\"pass\":" << handle(info->renderPass) << ",\"flags\":" << info->flags
          << ",\"width\":" << info->width << ",\"height\":" << info->height << ",\"layers\":" << info->layers << ",\"views\":[";
        if (!(info->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT))
            for (uint32_t i = 0; i < info->attachmentCount; ++i) s << (i ? "," : "") << handle(info->pAttachments[i]);
        s << "]}";
    });
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo* info) {
    { std::lock_guard lock(mutex); recorded[c].clear(); compute_pipeline.erase(c); }
    return next.BeginCommandBuffer(c, info);
}
VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue q, uint32_t count, const VkSubmitInfo* infos, VkFence fence) {
    {
        std::lock_guard lock(mutex);
        for (uint32_t i = 0; i < count; ++i) for (uint32_t k = 0; k < infos[i].commandBufferCount; ++k) submitted(infos[i].pCommandBuffers[k]);
    }
    return next.QueueSubmit(q, count, infos, fence);
}
VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2(VkQueue q, uint32_t count, const VkSubmitInfo2* infos, VkFence fence) {
    {
        std::lock_guard lock(mutex);
        for (uint32_t i = 0; i < count; ++i) for (uint32_t k = 0; k < infos[i].commandBufferInfoCount; ++k) submitted(infos[i].pCommandBufferInfos[k].commandBuffer);
    }
    return next.QueueSubmit2(q, count, infos, fence);
}
VKAPI_ATTR void VKAPI_CALL CmdExecuteCommands(VkCommandBuffer c, uint32_t count, const VkCommandBuffer* buffers) {
    {
        std::lock_guard lock(mutex);
        auto& into = recorded[c];
        for (uint32_t i = 0; i < count; ++i) if (const auto found = recorded.find(buffers[i]); found != recorded.end()) {
            const auto copy = found->second;
            into.insert(into.end(), copy.begin(), copy.end());
        }
    }
    next.CmdExecuteCommands(c, count, buffers);
}
uint64_t extent(const VkExtent2D& e) { return uint64_t(e.width) << 32 | e.height; }
VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer c, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
    note(c, "pass", {handle(info->renderPass), handle(info->framebuffer), extent(info->renderArea.extent)});
    next.CmdBeginRenderPass(c, info, contents);
}
VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass2(VkCommandBuffer c, const VkRenderPassBeginInfo* info, const VkSubpassBeginInfo* begin) {
    note(c, "pass", {handle(info->renderPass), handle(info->framebuffer), extent(info->renderArea.extent)});
    next.CmdBeginRenderPass2(c, info, begin);
}
VKAPI_ATTR void VKAPI_CALL CmdNextSubpass(VkCommandBuffer c, VkSubpassContents contents) { note(c, "subpass"); next.CmdNextSubpass(c, contents); }
VKAPI_ATTR void VKAPI_CALL CmdBeginRendering(VkCommandBuffer c, const VkRenderingInfo* info) {
    note(c, "pass_dynamic", {info->viewMask, info->layerCount, extent(info->renderArea.extent), info->colorAttachmentCount});
    next.CmdBeginRendering(c, info);
}
VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass(VkCommandBuffer c) { note(c, "end"); next.CmdEndRenderPass(c); }
VKAPI_ATTR void VKAPI_CALL CmdClearAttachments(VkCommandBuffer c, uint32_t count, const VkClearAttachment* attachments, uint32_t rects, const VkClearRect* rect) {
    if (rects) note(c, "clear_attachments", {count, rects, uint64_t(rect->baseArrayLayer) << 32 | rect->layerCount});
    next.CmdClearAttachments(c, count, attachments, rects, rect);
}
VKAPI_ATTR void VKAPI_CALL CmdDraw(VkCommandBuffer c, uint32_t v, uint32_t i, uint32_t fv, uint32_t fi) { drawn(c); next.CmdDraw(c, v, i, fv, fi); }
VKAPI_ATTR void VKAPI_CALL CmdDrawIndexed(VkCommandBuffer c, uint32_t n, uint32_t i, uint32_t f, int32_t o, uint32_t fi) { drawn(c); next.CmdDrawIndexed(c, n, i, f, o, fi); }
VKAPI_ATTR void VKAPI_CALL CmdDrawIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s) { drawn(c); next.CmdDrawIndirect(c, b, o, n, s); }
VKAPI_ATTR void VKAPI_CALL CmdDrawIndexedIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s) { drawn(c); next.CmdDrawIndexedIndirect(c, b, o, n, s); }
VKAPI_ATTR void VKAPI_CALL CmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint point, VkPipeline pipeline) {
    if (point == VK_PIPELINE_BIND_POINT_COMPUTE) { std::lock_guard lock(mutex); compute_pipeline[c] = handle(pipeline); }
    next.CmdBindPipeline(c, point, pipeline);
}
uint64_t compute_of(VkCommandBuffer c) { std::lock_guard lock(mutex); const auto f = compute_pipeline.find(c); return f == compute_pipeline.end() ? 0 : f->second; }
VKAPI_ATTR void VKAPI_CALL CmdDispatch(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z) { note(c, "dispatch", {compute_of(c), x, y, z}); next.CmdDispatch(c, x, y, z); }
VKAPI_ATTR void VKAPI_CALL CmdDispatchIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o) { note(c, "dispatch", {compute_of(c)}); next.CmdDispatchIndirect(c, b, o); }
// Transfers: source image, target image, source layers, target layers (first << 32 | count), regions.
#define TRANSFER(name, kind, Region) \
VKAPI_ATTR void VKAPI_CALL name(VkCommandBuffer c, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, uint32_t n, const Region* r) { \
    if (n && (tracked(from) || tracked(to))) note(c, kind, {handle(from), handle(to), layers(r->srcSubresource), layers(r->dstSubresource), n}); \
    next.name(c, from, fl, to, tl, n, r); \
}
TRANSFER(CmdCopyImage, "copy", VkImageCopy)
TRANSFER(CmdResolveImage, "resolve", VkImageResolve)
#undef TRANSFER
VKAPI_ATTR void VKAPI_CALL CmdBlitImage(VkCommandBuffer c, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, uint32_t n, const VkImageBlit* r, VkFilter filter) {
    if (n && (tracked(from) || tracked(to))) note(c, "blit", {handle(from), handle(to), layers(r->srcSubresource), layers(r->dstSubresource), n});
    next.CmdBlitImage(c, from, fl, to, tl, n, r, filter);
}
VKAPI_ATTR void VKAPI_CALL CmdClearColorImage(VkCommandBuffer c, VkImage image, VkImageLayout l, const VkClearColorValue* v, uint32_t n, const VkImageSubresourceRange* r) {
    if (n && tracked(image)) note(c, "clear_color", {0, handle(image), 0, layers(*r), n});
    next.CmdClearColorImage(c, image, l, v, n, r);
}
VKAPI_ATTR void VKAPI_CALL CmdClearDepthStencilImage(VkCommandBuffer c, VkImage image, VkImageLayout l, const VkClearDepthStencilValue* v, uint32_t n, const VkImageSubresourceRange* r) {
    if (n && tracked(image)) note(c, "clear_depth", {0, handle(image), 0, layers(*r), n});
    next.CmdClearDepthStencilImage(c, image, l, v, n, r);
}
VKAPI_ATTR void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer c, VkBuffer b, VkImage image, VkImageLayout l, uint32_t n, const VkBufferImageCopy* r) {
    if (n && tracked(image)) note(c, "upload", {0, handle(image), 0, layers(r->imageSubresource), n});
    next.CmdCopyBufferToImage(c, b, image, l, n, r);
}
VKAPI_ATTR void VKAPI_CALL CmdCopyImageToBuffer(VkCommandBuffer c, VkImage image, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy* r) {
    if (n && tracked(image)) note(c, "readback", {handle(image), 0, layers(r->imageSubresource), 0, n});
    next.CmdCopyImageToBuffer(c, image, l, b, n, r);
}
template<class Barrier> void barriers(VkCommandBuffer c, uint32_t n, const Barrier* list) {
    for (uint32_t i = 0; i < n; ++i) if (tracked(list[i].image))
        note(c, "barrier", {handle(list[i].image), layers(list[i].subresourceRange), uint64_t(list[i].oldLayout), uint64_t(list[i].newLayout)});
}
VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags from, VkPipelineStageFlags to, VkDependencyFlags flags, uint32_t m, const VkMemoryBarrier* memory,
    uint32_t b, const VkBufferMemoryBarrier* buffers, uint32_t n, const VkImageMemoryBarrier* images) {
    barriers(c, n, images);
    next.CmdPipelineBarrier(c, from, to, flags, m, memory, b, buffers, n, images);
}
VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo* info) {
    barriers(c, info->imageMemoryBarrierCount, info->pImageMemoryBarriers);
    next.CmdPipelineBarrier2(c, info);
}
}

bool enabled() {
    static const bool on = [] { wchar_t value[8]{}; return GetEnvironmentVariableW(L"X4VR_CAPTURE_INVENTORY", value, 8) == 1 && value[0] == L'1'; }();
    return on;
}
void device_created(VkInstance instance, VkPhysicalDevice physical, VkDevice device, const VkDeviceCreateInfo& info,
                    PFN_vkGetInstanceProcAddr gipa, PFN_vkGetDeviceProcAddr gdpa, void (*write)(const std::string&)) {
    if (!enabled() || next.device) return;
    write_line = write;
#define RESOLVE(name) next.name = reinterpret_cast<PFN_vk##name>(gdpa(device, "vk" #name));
    INVENTORY_FUNCTIONS(RESOLVE)
#undef RESOLVE
    next.GetImageMemoryRequirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(gdpa(device, "vkGetImageMemoryRequirements"));
    next.device = device;
    line([&](auto& s) {
        VkPhysicalDeviceMultiviewFeatures multiview{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &multiview;
        VkPhysicalDeviceMultiviewProperties views{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2}; properties.pNext = &views;
        if (const auto f = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(gipa(instance, "vkGetPhysicalDeviceFeatures2"))) f(physical, &features);
        if (const auto f = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(gipa(instance, "vkGetPhysicalDeviceProperties2"))) f(physical, &properties);
        s << "{\"event\":\"device_features\",\"api\":" << properties.properties.apiVersion << ",\"multiview_supported\":" << multiview.multiview
          << ",\"max_views\":" << views.maxMultiviewViewCount << ",\"max_instance_index\":" << views.maxMultiviewInstanceIndex << ",\"chain\":[";
        int enabled_multiview = -1; // -1: neither structure is in X4's chain
        bool first = true;
        for (auto* n = static_cast<const VkBaseInStructure*>(info.pNext); n; n = n->pNext) {
            s << (first ? "" : ",") << n->sType; first = false;
            if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) enabled_multiview = int(reinterpret_cast<const VkPhysicalDeviceVulkan11Features*>(n)->multiview);
            if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES) enabled_multiview = int(reinterpret_cast<const VkPhysicalDeviceMultiviewFeatures*>(n)->multiview);
        }
        s << "],\"multiview_enabled\":" << enabled_multiview << '}';
    });
}
PFN_vkVoidFunction intercept(VkDevice device, const char* name) {
    if (!enabled() || !next.device || (device && device != next.device)) return nullptr;
#define MATCH(fn) if (next.fn && (!std::strcmp(name, "vk" #fn) || !std::strcmp(name, "vk" #fn "KHR"))) return reinterpret_cast<PFN_vkVoidFunction>(fn);
    INVENTORY_FUNCTIONS(MATCH)
#undef MATCH
    return nullptr;
}
void descriptor_layout(VkDescriptorSetLayout layout, const VkDescriptorSetLayoutCreateInfo& info) {
    if (enabled() && write_line) line([&](auto& s) {
        s << "{\"event\":\"inventory_descriptor_layout\",\"layout\":" << handle(layout) << ",\"flags\":" << info.flags << ",\"bindings\":[";
        for (uint32_t i = 0; i < info.bindingCount; ++i) {
            const auto& b = info.pBindings[i];
            s << (i ? "," : "") << "{\"binding\":" << b.binding << ",\"type\":" << b.descriptorType << ",\"count\":" << b.descriptorCount << ",\"stages\":" << b.stageFlags << '}';
        }
        s << "]}";
    });
}
void descriptor_writes(uint32_t count, const VkWriteDescriptorSet* writes, uint32_t copies) {
    if (!enabled() || !write_line) return;
    std::lock_guard lock(mutex);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& w = writes[i];
        auto& top = highest[{w.dstBinding, uint64_t(w.descriptorType), handle(w.dstSet)}];
        top = std::max(top, w.dstArrayElement+w.descriptorCount); // one past the highest entry
    }
    if (copies && !copies_reported) { copies_reported = true; line([](auto& s) { s << "{\"event\":\"descriptor_copies_used\"}"; }); }
}
void memory_allocated(const VkMemoryAllocateInfo& info) {
    if (!enabled() || !write_line || info.allocationSize < 1024*1024) return;
    bool dedicated = false;
    for (auto* n = static_cast<const VkBaseInStructure*>(info.pNext); n; n = n->pNext) dedicated |= n->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    line([&](auto& s) { s << "{\"event\":\"memory\",\"bytes\":" << info.allocationSize << ",\"type\":" << info.memoryTypeIndex << ",\"dedicated\":" << (dedicated ? "true" : "false") << '}'; });
}
void swapchain_created(VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info) {
    if (enabled() && write_line) line([&](auto& s) {
        s << "{\"event\":\"inventory_swapchain\",\"swapchain\":" << handle(swapchain) << ",\"layers\":" << info.imageArrayLayers << ",\"min_images\":" << info.minImageCount
          << ",\"flags\":" << info.flags << ",\"present_mode\":" << info.presentMode << ",\"width\":" << info.imageExtent.width << ",\"height\":" << info.imageExtent.height << '}';
    });
}
// Writes a frame when it contains a pass, dispatch or transfer that no written frame had, so a
// walk through the game's screens leaves one frame per kind of screen.
void presented(uint64_t number) {
    if (!enabled() || !write_line) return;
    std::unique_lock lock(mutex);
    Commands done;
    done.swap(frame);
    if (number % 600 == 0) {
        line([&](auto& s) {
            s << "{\"event\":\"inventory_summary\",\"present\":" << number << ",\"descriptor_entries\":[";
            bool first = true;
            // Only tables: X4 writes thousands of small uniform sets.
            for (const auto& [k, top] : highest) if (top > 1) { s << (first ? "" : ",") << "{\"binding\":" << k[0] << ",\"type\":" << k[1] << ",\"set\":" << k[2] << ",\"entries\":" << top << '}'; first = false; }
            s << "]}";
        });
    }
    if (done.empty() || number-last_written < 120 || frames_written >= 200) return;
    bool fresh = false;
    for (const auto& c : done) {
        if (c.kind[0] == 'b' && c.kind[1] == 'a') continue; // barriers follow the passes
        if (!std::strcmp(c.kind, "end")) continue;
        std::vector<uint64_t> kind{uint64_t(c.kind[0]) << 8 | uint64_t(c.kind[1])};
        if (c.kind[0] == 'p') { kind.push_back(c.values[0]); kind.push_back(c.values[2]); }
        else if (!std::strncmp(c.kind, "di", 2)) kind.push_back(c.values[0]);
        else for (const int i : {0, 1}) if (const auto k = image_kind.find(c.values[i]); k != image_kind.end()) kind.push_back(k->second);
        fresh |= kinds_written.insert(kind).second;
    }
    if (!fresh) return;
    ++frames_written;
    last_written = number;
    lock.unlock();
    line([&](auto& s) {
        s << "{\"event\":\"frame\",\"present\":" << number << ",\"commands\":[";
        for (size_t i = 0; i < done.size(); ++i) {
            s << (i ? "," : "") << "[\"" << done[i].kind << "\"," << done[i].draws;
            for (const auto v : done[i].values) s << ',' << v;
            s << ']';
        }
        s << "]}";
    });
}
}
