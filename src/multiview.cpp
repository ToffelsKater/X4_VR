#include "multiview.hpp"
#include "spirv_patch.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace x4vr::multiview {
namespace {
// Intercepted functions. The presenter of the layer and X4 both reach them through get_proc.
#define HOOKED_FUNCTIONS(F) \
    F(DestroyDevice) F(GetDeviceQueue) F(CreateImage) F(DestroyImage) F(GetImageMemoryRequirements) F(GetImageMemoryRequirements2) \
    F(BindImageMemory) F(BindImageMemory2) F(CreateImageView) F(DestroyImageView) F(CreateRenderPass) F(DestroyRenderPass) \
    F(CreateFramebuffer) F(CreateShaderModule) F(DestroyShaderModule) F(CreateGraphicsPipelines) \
    F(CreateDescriptorSetLayout) F(AllocateDescriptorSets) F(UpdateDescriptorSets) \
    F(BeginCommandBuffer) F(CmdBeginRenderPass) F(CmdBindDescriptorSets) F(CmdBindPipeline) F(CmdBindIndexBuffer) \
    F(CmdBindVertexBuffers) F(CmdSetViewport) F(CmdSetScissor) F(CmdSetDepthBias) F(CmdPipelineBarrier) F(CmdCopyImage) F(CmdBlitImage) F(CmdResolveImage) F(CmdClearColorImage) \
    F(CmdClearDepthStencilImage) F(CmdCopyBufferToImage) \
    F(CreateSwapchainKHR) F(DestroySwapchainKHR) F(GetSwapchainImagesKHR) F(QueuePresentKHR)
#define CALLED_FUNCTIONS(F) \
    F(AllocateMemory) F(FreeMemory) F(CreateCommandPool) F(DestroyCommandPool) F(AllocateCommandBuffers) \
    F(EndCommandBuffer) F(QueueSubmit) F(CreateFence) F(DestroyFence) F(WaitForFences) F(ResetFences) F(CreateSemaphore) F(DestroySemaphore) \
    F(CreateBuffer) F(DestroyBuffer) F(GetBufferMemoryRequirements) F(BindBufferMemory) F(MapMemory) F(CmdCopyImageToBuffer)
struct {
    VkDevice device{};
    PFN_vkGetDeviceProcAddr gdpa{};
#define MEMBER(name) PFN_vk##name name{};
    HOOKED_FUNCTIONS(MEMBER)
    CALLED_FUNCTIONS(MEMBER)
#undef MEMBER
} next;
VkPhysicalDeviceMemoryProperties memory_types{};
PFN_vkSetDeviceLoaderData set_loader_data{};
Options options;
std::atomic_bool running{};
thread_local int bypassed = 0;

struct Image { VkDeviceMemory memory{}; bool swapchain{}; VkMemoryRequirements plain{}; VkExtent3D extent{}; VkImageUsageFlags usage{}; }; // an image the layer gave a second layer; plain: what it needs without
struct Twins { VkImageView right{}, both{}; };                // of X4's view: layer 1, and both layers
struct Module { std::shared_ptr<const std::vector<uint32_t>> words; VkShaderModule patched{}; bool tried{}; };
struct Table { uint32_t half{}; uint32_t bindings{}; };       // a bindless set: bit mask of its table bindings
struct Slot { VkImage real{}, ours{}; VkCommandBuffer command{}; VkFence fence{}; VkSemaphore done{}; bool compare{}; };
struct Binding { VkPipelineBindPoint point{}; VkPipelineLayout layout{}; uint32_t first{}; std::vector<VkDescriptorSet> sets; std::vector<uint32_t> offsets; };
struct State { // of a command buffer since its begin
    std::vector<Binding> sets;
    VkPipeline pipelines[2]{}; // graphics, compute
    VkBuffer index{}; VkDeviceSize index_offset{}; VkIndexType index_type{};
    std::array<std::pair<VkBuffer, VkDeviceSize>, 32> vertex{};
    std::vector<VkViewport> viewports; std::vector<VkRect2D> scissors;
    std::optional<std::array<float, 3>> bias;
};
struct Swapchain { std::vector<Slot> slots; VkExtent2D extent{}; VkCommandPool pool{}; VkBuffer buffer{}; VkDeviceMemory memory{}; const uint8_t* pixels{}; };
std::shared_mutex mutex;
std::unordered_map<VkImage, Image> images;
std::unordered_map<VkImageView, Twins> views;
std::unordered_set<VkRenderPass> passes; // drawn for both eyes
std::unordered_map<VkShaderModule, Module> modules;
std::unordered_map<VkDescriptorSetLayout, Table> layouts;
std::unordered_map<VkDescriptorSet, Table> tables;
std::unordered_map<VkQueue, uint32_t> families;
std::unordered_map<VkCommandBuffer, State> states; // one thread at a time records a command buffer
std::unordered_map<VkSwapchainKHR, Swapchain> swapchains;
std::atomic_uint32_t table_half{26653}; // entries per eye; X4 builds its first pipelines before it makes the table

std::atomic_uint64_t doubled, doubled_bytes, single_images, stereo_passes, single_passes, stereo_framebuffers, broken_framebuffers,
    patched_modules, unchanged_modules, refused_modules, mirrored, table_overflow, input_views, wide_barriers, wide_transfers, presents;

void write(const std::string& text) { if (options.write) options.write(text); }
template<class F> void line(F f) { std::ostringstream s; f(s); write(s.str()); }
bool mine() { return running && !bypassed; }
template<class Map, class Key> auto find(const Map& map, Key key) {
    std::shared_lock lock(mutex);
    const auto found = map.find(key);
    return found == map.end() ? typename Map::mapped_type{} : found->second;
}
template<class Map, class Key> bool known(const Map& map, Key key) { std::shared_lock lock(mutex); return map.count(key) != 0; }

VkResult allocate(const VkMemoryRequirements& need, VkMemoryPropertyFlags flags, VkDeviceMemory& memory) {
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    info.allocationSize = need.size;
    for (uint32_t i = 0; i < memory_types.memoryTypeCount; ++i)
        if ((need.memoryTypeBits >> i & 1) && (memory_types.memoryTypes[i].propertyFlags & flags) == flags) {
            info.memoryTypeIndex = i;
            if (const auto r = next.AllocateMemory(next.device, &info, nullptr, &memory); r == VK_SUCCESS) return r;
        }
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

// --- Images. A doubled image gets its own memory, so X4's allocator never sees the larger size:
// its pool refuses images above a limit that depends on the GPU. X4 is told the size of the plain image:
// its texture loader sizes the upload buffer by it (9.00, 0x1031943), so a smaller number crashes it.
// ponytail: X4's own reservation for the plain image stays unused, about 600 MiB at 3840x2160
VkResult create_doubled(const VkImageCreateInfo& info, bool swapchain, VkImage* out) {
    Image image{VK_NULL_HANDLE, swapchain, {}, info.extent, info.usage};
    if (!swapchain) {
        VkImage plain{};
        if (const auto r = next.CreateImage(next.device, &info, nullptr, &plain); r != VK_SUCCESS) return r;
        next.GetImageMemoryRequirements(next.device, plain, &image.plain);
        next.DestroyImage(next.device, plain, nullptr);
    }
    auto twice = info;
    twice.arrayLayers = 2;
    if (const auto r = next.CreateImage(next.device, &twice, nullptr, out); r != VK_SUCCESS) return r;
    VkMemoryRequirements need{};
    next.GetImageMemoryRequirements(next.device, *out, &need);
    auto result = allocate(need, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, image.memory);
    if (result == VK_SUCCESS) result = next.BindImageMemory(next.device, *out, image.memory, 0);
    if (result != VK_SUCCESS) {
        next.DestroyImage(next.device, *out, nullptr);
        if (image.memory) next.FreeMemory(next.device, image.memory, nullptr);
        *out = VK_NULL_HANDLE;
        return result;
    }
    ++doubled; doubled_bytes += need.size;
    std::unique_lock lock(mutex);
    images[*out] = image;
    return VK_SUCCESS;
}
void destroy_doubled(VkImage image) {
    Image data;
    {
        std::unique_lock lock(mutex);
        const auto found = images.find(image);
        if (found == images.end()) return;
        data = found->second;
        images.erase(found);
    }
    next.DestroyImage(next.device, image, nullptr);
    next.FreeMemory(next.device, data.memory, nullptr);
}
VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice d, const VkImageCreateInfo* info, const VkAllocationCallbacks* a, VkImage* out) {
    constexpr auto drawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    // D16 is X4's shadow maps: their passes draw one view, both eyes read the same map.
    bool shared = false; // memory shared with another API keeps its shape
    for (auto* n = static_cast<const VkBaseInStructure*>(info->pNext); n; n = n->pNext) shared |= n->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    const bool wanted = mine() && info->imageType == VK_IMAGE_TYPE_2D && info->arrayLayers == 1 && (info->usage & drawn) &&
        info->format != VK_FORMAT_D16_UNORM && info->tiling == VK_IMAGE_TILING_OPTIMAL && !shared;
    if (wanted && create_doubled(*info, false, out) == VK_SUCCESS) return VK_SUCCESS;
    if (wanted) line([&](auto& s) { s << "{\"event\":\"multiview_image_failed\",\"format\":" << info->format << ",\"width\":" << info->extent.width << ",\"height\":" << info->extent.height << '}'; });
    if (mine() && (info->usage & drawn)) {
        ++single_images;
        if (info->format != VK_FORMAT_D16_UNORM) // a drawn image both eyes share: the right eye sees the left eye's picture in it
            line([&](auto& s) { s << "{\"event\":\"multiview_single_image\",\"format\":" << info->format << ",\"width\":" << info->extent.width << ",\"height\":" << info->extent.height
                                  << ",\"layers\":" << info->arrayLayers << ",\"samples\":" << info->samples << ",\"usage\":" << info->usage << ",\"tiling\":" << info->tiling << ",\"shared\":" << shared << '}'; });
    }
    return next.CreateImage(d, info, a, out);
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice d, VkImage image, const VkAllocationCallbacks* a) {
    if (known(images, image)) destroy_doubled(image);
    else next.DestroyImage(d, image, a);
}
VKAPI_ATTR void VKAPI_CALL GetImageMemoryRequirements(VkDevice d, VkImage image, VkMemoryRequirements* out) {
    if (const auto ours = find(images, image); ours.memory) *out = ours.plain;
    else next.GetImageMemoryRequirements(d, image, out);
}
VKAPI_ATTR void VKAPI_CALL GetImageMemoryRequirements2(VkDevice d, const VkImageMemoryRequirementsInfo2* info, VkMemoryRequirements2* out) {
    next.GetImageMemoryRequirements2(d, info, out);
    if (const auto ours = find(images, info->image); ours.memory) out->memoryRequirements = ours.plain;
}
VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory(VkDevice d, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    return known(images, image) ? VK_SUCCESS : next.BindImageMemory(d, image, memory, offset);
}
VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory2(VkDevice d, uint32_t count, const VkBindImageMemoryInfo* infos) {
    std::vector<VkBindImageMemoryInfo> rest;
    for (uint32_t i = 0; i < count; ++i) if (!known(images, infos[i].image)) rest.push_back(infos[i]);
    return rest.empty() ? VK_SUCCESS : next.BindImageMemory2(d, uint32_t(rest.size()), rest.data());
}
VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice d, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* a, VkImageView* out) {
    if (info->viewType != VK_IMAGE_VIEW_TYPE_2D || !known(images, info->image)) return next.CreateImageView(d, info, a, out);
    auto own = *info;
    own.subresourceRange.layerCount = 1; // X4 may ask for all remaining layers
    if (const auto r = next.CreateImageView(d, &own, a, out); r != VK_SUCCESS) return r;
    Twins twins;
    auto right = own, both = own;
    right.subresourceRange.baseArrayLayer = 1;
    both.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; both.subresourceRange.layerCount = 2;
    if (next.CreateImageView(d, &right, nullptr, &twins.right) != VK_SUCCESS || next.CreateImageView(d, &both, nullptr, &twins.both) != VK_SUCCESS) {
        if (twins.right) next.DestroyImageView(d, twins.right, nullptr);
        next.DestroyImageView(d, *out, a);
        *out = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    std::unique_lock lock(mutex);
    views[*out] = twins;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice d, VkImageView view, const VkAllocationCallbacks* a) {
    const auto twins = find(views, view);
    if (twins.both) {
        { std::unique_lock lock(mutex); views.erase(view); }
        next.DestroyImageView(d, twins.right, nullptr);
        next.DestroyImageView(d, twins.both, nullptr);
    }
    next.DestroyImageView(d, view, a);
}

// --- Render passes, framebuffers and pipelines.
// X4's swapchain images are stood in for by ours, which cannot have the present layout.
VkImageLayout layout_of(VkImageLayout layout) { return layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : layout; }
VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice d, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks* a, VkRenderPass* out) {
    bool stereo = false;
    for (uint32_t i = 0; i < info->subpassCount; ++i) {
        const auto& s = info->pSubpasses[i];
        for (uint32_t k = 0; k < s.colorAttachmentCount; ++k) stereo |= s.pColorAttachments[k].attachment != VK_ATTACHMENT_UNUSED;
        // Depth only: one view for X4's shadow maps (D16), both eyes for the rest. The full-screen depth-only
        // pass (3840x2160 on a two-layer image, 2026-12-14) drew the left eye only: outlines sat beside objects in the right eye.
        if (const auto* depth = s.pDepthStencilAttachment; depth && depth->attachment < info->attachmentCount)
            stereo |= info->pAttachments[depth->attachment].format != VK_FORMAT_D16_UNORM;
    }
    for (auto* n = static_cast<const VkBaseInStructure*>(info->pNext); n; n = n->pNext) stereo &= n->sType != VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO;
    if (!mine() || !stereo) { if (mine()) ++single_passes; return next.CreateRenderPass(d, info, a, out); } // shadow maps
    auto own = *info;
    std::vector<VkAttachmentDescription> attachments(info->pAttachments, info->pAttachments+info->attachmentCount);
    for (auto& t : attachments) { t.initialLayout = layout_of(t.initialLayout); t.finalLayout = layout_of(t.finalLayout); }
    own.pAttachments = attachments.data();
    std::vector<VkSubpassDependency> dependencies(info->pDependencies, info->pDependencies+info->dependencyCount);
    for (auto& p : dependencies) if (p.srcSubpass == p.dstSubpass) p.dependencyFlags |= VK_DEPENDENCY_VIEW_LOCAL_BIT;
    own.pDependencies = dependencies.data();
    const std::vector<uint32_t> masks(info->subpassCount, 3u);
    const uint32_t together = 3;
    VkRenderPassMultiviewCreateInfo multiview{VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO};
    multiview.pNext = info->pNext;
    multiview.subpassCount = info->subpassCount; multiview.pViewMasks = masks.data();
    multiview.correlationMaskCount = 1; multiview.pCorrelationMasks = &together;
    own.pNext = &multiview;
    const auto result = next.CreateRenderPass(d, &own, a, out);
    if (result != VK_SUCCESS) return result;
    ++stereo_passes;
    std::unique_lock lock(mutex);
    passes.insert(*out);
    return result;
}
VKAPI_ATTR void VKAPI_CALL DestroyRenderPass(VkDevice d, VkRenderPass pass, const VkAllocationCallbacks* a) {
    { std::unique_lock lock(mutex); passes.erase(pass); }
    next.DestroyRenderPass(d, pass, a);
}
VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks* a, VkFramebuffer* out) {
    if (info->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) return next.CreateFramebuffer(d, info, a, out);
    if (!known(passes, info->renderPass)) { // one view: only the left eye's layer of a doubled attachment is drawn
        if (mine()) for (uint32_t i = 0; i < info->attachmentCount; ++i)
            if (find(views, info->pAttachments[i]).both) {
                line([&](auto& s) { s << "{\"event\":\"multiview_single_pass_doubled\",\"width\":" << info->width << ",\"height\":" << info->height << ",\"attachments\":" << info->attachmentCount << ",\"doubled\":" << i << '}'; });
                break;
            }
        return next.CreateFramebuffer(d, info, a, out);
    }
    std::vector<VkImageView> both(info->attachmentCount);
    bool complete = true;
    for (uint32_t i = 0; i < info->attachmentCount; ++i) {
        both[i] = find(views, info->pAttachments[i]).both;
        if (!both[i]) { both[i] = info->pAttachments[i]; complete = false; }
    }
    if (complete) ++stereo_framebuffers;
    else { // X4 9.00 never does this; the right eye of such a target is undefined
        ++broken_framebuffers;
        line([&](auto& s) { s << "{\"event\":\"multiview_framebuffer_single\",\"width\":" << info->width << ",\"height\":" << info->height << ",\"attachments\":" << info->attachmentCount << '}'; });
    }
    auto own = *info;
    own.pAttachments = both.data();
    return next.CreateFramebuffer(d, &own, a, out);
}
// --- Command buffer state. A render pass with several views makes all earlier state undefined when it
// begins: bindings, buffers, viewport. X4 sets some of it before its passes. So set it all again after
// each begin. Covers every state command X4 9.00 loads, except push constants: its graphics layout has none.
// What a Bypass thread binds (DLSS, through Streamline, records into X4's command buffers) is not X4's
// state: set again at a later begin, it would bind DLSS's pipelines and sets for X4's draws.
State& state_of(VkCommandBuffer c) { // entries keep their address and are never removed
    thread_local VkCommandBuffer last{};
    thread_local State* state{};
    if (c == last) return *state;
    std::unique_lock lock(mutex);
    last = c;
    return *(state = &states[c]);
}
VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo* info) {
    state_of(c) = {};
    return next.BeginCommandBuffer(c, info);
}
VKAPI_ATTR void VKAPI_CALL CmdBindDescriptorSets(VkCommandBuffer c, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t first,
    uint32_t count, const VkDescriptorSet* sets, uint32_t offset_count, const uint32_t* offsets) {
    next.CmdBindDescriptorSets(c, point, layout, first, count, sets, offset_count, offsets);
    if (bypassed) return;
    auto& list = state_of(c).sets; // in call order: a set with another layout can undo earlier ones
    std::erase_if(list, [&](const Binding& b) { return b.point == point && b.first == first && b.sets.size() == count; });
    list.push_back({point, layout, first, {sets, sets+count}, {offsets, offsets+offset_count}});
}
VKAPI_ATTR void VKAPI_CALL CmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint point, VkPipeline pipeline) {
    next.CmdBindPipeline(c, point, pipeline);
    if (!bypassed && point <= VK_PIPELINE_BIND_POINT_COMPUTE) state_of(c).pipelines[point] = pipeline;
}
VKAPI_ATTR void VKAPI_CALL CmdBindIndexBuffer(VkCommandBuffer c, VkBuffer buffer, VkDeviceSize offset, VkIndexType type) {
    next.CmdBindIndexBuffer(c, buffer, offset, type);
    if (bypassed) return;
    auto& s = state_of(c); s.index = buffer; s.index_offset = offset; s.index_type = type;
}
VKAPI_ATTR void VKAPI_CALL CmdBindVertexBuffers(VkCommandBuffer c, uint32_t first, uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets) {
    next.CmdBindVertexBuffers(c, first, count, buffers, offsets);
    if (bypassed) return;
    auto& s = state_of(c);
    for (uint32_t i = 0; i < count && first+i < s.vertex.size(); ++i) s.vertex[first+i] = {buffers[i], offsets[i]};
}
VKAPI_ATTR void VKAPI_CALL CmdSetViewport(VkCommandBuffer c, uint32_t first, uint32_t count, const VkViewport* list) {
    next.CmdSetViewport(c, first, count, list);
    if (!bypassed && !first) state_of(c).viewports.assign(list, list+count);
}
VKAPI_ATTR void VKAPI_CALL CmdSetScissor(VkCommandBuffer c, uint32_t first, uint32_t count, const VkRect2D* list) {
    next.CmdSetScissor(c, first, count, list);
    if (!bypassed && !first) state_of(c).scissors.assign(list, list+count);
}
VKAPI_ATTR void VKAPI_CALL CmdSetDepthBias(VkCommandBuffer c, float constant, float clamp, float slope) {
    next.CmdSetDepthBias(c, constant, clamp, slope);
    if (!bypassed) state_of(c).bias = {{constant, clamp, slope}};
}
VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer c, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
    next.CmdBeginRenderPass(c, info, contents);
    if (!known(passes, info->renderPass)) return;
    const auto& s = state_of(c);
    for (uint32_t i = 0; i < 2; ++i) if (s.pipelines[i]) next.CmdBindPipeline(c, VkPipelineBindPoint(i), s.pipelines[i]);
    for (const auto& b : s.sets)
        next.CmdBindDescriptorSets(c, b.point, b.layout, b.first, uint32_t(b.sets.size()), b.sets.data(), uint32_t(b.offsets.size()), b.offsets.data());
    if (s.index) next.CmdBindIndexBuffer(c, s.index, s.index_offset, s.index_type);
    for (uint32_t i = 0; i < s.vertex.size(); ++i) if (s.vertex[i].first) next.CmdBindVertexBuffers(c, i, 1, &s.vertex[i].first, &s.vertex[i].second);
    if (!s.viewports.empty()) next.CmdSetViewport(c, 0, uint32_t(s.viewports.size()), s.viewports.data());
    if (!s.scissors.empty()) next.CmdSetScissor(c, 0, uint32_t(s.scissors.size()), s.scissors.data());
    if (s.bias) next.CmdSetDepthBias(c, (*s.bias)[0], (*s.bias)[1], (*s.bias)[2]);
}
VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks* a, VkShaderModule* out) {
    const auto result = next.CreateShaderModule(d, info, a, out);
    if (result != VK_SUCCESS || !mine() || !info->pCode) return result;
    Module module;
    module.words = std::make_shared<const std::vector<uint32_t>>(info->pCode, info->pCode+info->codeSize/4);
    std::unique_lock lock(mutex);
    modules[*out] = std::move(module);
    return result;
}
VKAPI_ATTR void VKAPI_CALL DestroyShaderModule(VkDevice d, VkShaderModule handle, const VkAllocationCallbacks* a) {
    const auto module = find(modules, handle);
    { std::unique_lock lock(mutex); modules.erase(handle); }
    if (module.patched) next.DestroyShaderModule(d, module.patched, nullptr);
    next.DestroyShaderModule(d, handle, a);
}
// The module to use in a two-view pass: patched on first use, or X4's own if it needs no change.
VkShaderModule stereo_module(VkShaderModule handle) {
    const auto module = find(modules, handle);
    if (!module.words) return handle;
    if (module.tried) return module.patched ? module.patched : handle;
    SpirvPatchOptions patch;
    // Every pass, also those without depth: X4 draws the cockpit HUD there, with cameras that follow the
    // head in metres. The shift itself leaves 2D drawing alone, whose matrices are not perspective ones.
    patch.eye_x[0] = options.eye_x[0]; patch.eye_x[1] = options.eye_x[1]; patch.nearest = options.nearest;
    patch.bindless_half = table_half;
    const auto result = patch_spirv(*module.words, patch);
    VkShaderModule patched{};
    if (!result.refused.empty()) {
        ++refused_modules;
        line([&](auto& s) { s << "{\"event\":\"multiview_shader_refused\",\"reason\":\"" << result.refused << "\",\"words\":" << module.words->size() << '}'; });
    } else if (result.words == *module.words) ++unchanged_modules;
    else {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = result.words.size()*4; info.pCode = result.words.data();
        if (next.CreateShaderModule(next.device, &info, nullptr, &patched) == VK_SUCCESS) ++patched_modules;
        else ++refused_modules;
    }
    std::unique_lock lock(mutex);
    const auto found = modules.find(handle);
    if (found == modules.end() || found->second.tried) { // another thread was faster
        if (patched) next.DestroyShaderModule(next.device, patched, nullptr);
        return found != modules.end() && found->second.patched ? found->second.patched : handle;
    }
    found->second.tried = true;
    found->second.patched = patched;
    return patched ? patched : handle;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice d, VkPipelineCache cache, uint32_t count,
    const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks* a, VkPipeline* out) {
    std::vector<VkGraphicsPipelineCreateInfo> own(infos, infos+count);
    std::vector<std::vector<VkPipelineShaderStageCreateInfo>> stages(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (!known(passes, own[i].renderPass)) continue;
        stages[i].assign(own[i].pStages, own[i].pStages+own[i].stageCount);
        for (auto& s : stages[i]) s.module = stereo_module(s.module);
        own[i].pStages = stages[i].data();
    }
    return next.CreateGraphicsPipelines(d, cache, count, own.data(), a, out);
}

// --- Descriptors. X4's bindless tables are less than half full: entry i + half is the right eye's
// texture i. Input attachments need the view of both layers; subpassLoad picks the layer itself.
VKAPI_ATTR VkResult VKAPI_CALL CreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo* info, const VkAllocationCallbacks* a, VkDescriptorSetLayout* out) {
    const auto result = next.CreateDescriptorSetLayout(d, info, a, out);
    if (result != VK_SUCCESS || !mine()) return result;
    Table table;
    for (uint32_t i = 0; i < info->bindingCount; ++i) {
        const auto& b = info->pBindings[i];
        if (b.descriptorCount < 1024 || b.descriptorCount % 2 || b.binding > 31 ||
            (b.descriptorType != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE && b.descriptorType != VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)) continue;
        table.half = b.descriptorCount/2; table.bindings |= 1u << b.binding;
    }
    if (table.half) { // pipelines built before this used the default
        if (table.half != table_half.exchange(table.half)) write("{\"event\":\"multiview_table_changed\"}");
        line([&](auto& s) { s << "{\"event\":\"multiview_table\",\"half\":" << table.half << ",\"bindings\":" << table.bindings << '}'; });
    }
    std::unique_lock lock(mutex);
    if (table.half) layouts[*out] = table; else layouts.erase(*out);
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL AllocateDescriptorSets(VkDevice d, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
    const auto result = next.AllocateDescriptorSets(d, info, out);
    if (result != VK_SUCCESS || !mine()) return result;
    for (uint32_t i = 0; i < info->descriptorSetCount; ++i) {
        const auto table = find(layouts, info->pSetLayouts[i]);
        if (!table.half && !known(tables, out[i])) continue;
        std::unique_lock lock(mutex);
        if (table.half) tables[out[i]] = table; else tables.erase(out[i]); // handles get reused
    }
    return result;
}
VKAPI_ATTR void VKAPI_CALL UpdateDescriptorSets(VkDevice d, uint32_t count, const VkWriteDescriptorSet* writes, uint32_t copies, const VkCopyDescriptorSet* copy) {
    std::vector<VkWriteDescriptorSet> own;
    std::vector<std::unique_ptr<VkDescriptorImageInfo[]>> infos;
    const auto replaced = [&](const VkWriteDescriptorSet& w, uint32_t entries, VkImageView Twins::*twin) {
        auto& list = infos.emplace_back(std::make_unique_for_overwrite<VkDescriptorImageInfo[]>(entries));
        std::memcpy(list.get(), w.pImageInfo, entries*sizeof(VkDescriptorImageInfo));
        std::shared_lock lock(mutex); // once: X4 writes its whole table (10000 entries, twice) every frame
        for (uint32_t i = 0; i < entries; ++i)
            if (const auto found = views.find(list[i].imageView); found != views.end()) list[i].imageView = found->second.*twin;
        auto result = w;
        result.descriptorCount = entries; result.pImageInfo = list.get();
        return result;
    };
    for (uint32_t i = 0; i < count; ++i) {
        const auto& w = writes[i];
        const bool input = w.descriptorType == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
        const bool image = w.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || w.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        const auto table = image ? find(tables, w.dstSet) : Table{};
        const bool mirror = table.half && w.dstBinding < 32 && (table.bindings >> w.dstBinding & 1);
        if (!input && !mirror) { if (!own.empty()) own.push_back(w); continue; }
        if (own.empty()) own.assign(writes, writes+i);
        if (input) { own.push_back(replaced(w, w.descriptorCount, &Twins::both)); input_views += w.descriptorCount; continue; }
        own.push_back(w);
        const auto entries = w.dstArrayElement < table.half ? std::min(w.descriptorCount, table.half-w.dstArrayElement) : 0;
        if (entries < w.descriptorCount && !table_overflow.fetch_add(1)) write("{\"event\":\"multiview_table_overflow\"}");
        if (!entries) continue;
        own.push_back(replaced(w, entries, &Twins::right));
        own.back().dstArrayElement += table.half;
        mirrored += entries;
    }
    if (own.empty()) next.UpdateDescriptorSets(d, count, writes, copies, copy);
    else next.UpdateDescriptorSets(d, uint32_t(own.size()), own.data(), copies, copy);
}

// --- Commands outside render passes: multiview does not cover them, so they get the second layer here.
template<class Range> bool first_layer(const Range& r) { return r.baseArrayLayer == 0 && r.layerCount == 1; }
VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags from, VkPipelineStageFlags to, VkDependencyFlags flags, uint32_t m, const VkMemoryBarrier* memory,
    uint32_t b, const VkBufferMemoryBarrier* buffers, uint32_t n, const VkImageMemoryBarrier* list) {
    std::vector<VkImageMemoryBarrier> own;
    for (uint32_t i = 0; i < n; ++i) {
        bool ours = false, swapchain = false;
        {
            std::shared_lock lock(mutex);
            if (const auto found = images.find(list[i].image); found != images.end()) { ours = true; swapchain = found->second.swapchain; }
        }
        if (!ours || (!first_layer(list[i].subresourceRange) && !swapchain)) continue;
        if (own.empty()) own.assign(list, list+n);
        auto& barrier = own[i];
        if (first_layer(barrier.subresourceRange)) { barrier.subresourceRange.layerCount = 2; ++wide_barriers; }
        if (swapchain) { barrier.oldLayout = layout_of(barrier.oldLayout); barrier.newLayout = layout_of(barrier.newLayout); }
    }
    next.CmdPipelineBarrier(c, from, to, flags, m, memory, b, buffers, n, own.empty() ? list : own.data());
}
// Copies of a whole doubled image into another copy both layers. A part of one is a picture shown on a
// screen in the game (the comm picture, 768x512 out of the main picture), so it stays flat: the left eye
// goes to both layers, like a single-layer source. A single-layer target (cube faces) gets the left eye.
VkExtent3D source_size(const VkImageCopy& r) { return r.extent; }
VkExtent3D source_size(const VkImageResolve& r) { return r.extent; }
VkExtent3D source_size(const VkImageBlit& r) {
    return {uint32_t(std::abs(r.srcOffsets[1].x-r.srcOffsets[0].x)), uint32_t(std::abs(r.srcOffsets[1].y-r.srcOffsets[0].y)), 1};
}
template<class Region> std::vector<Region> both_layers(VkImage from, VkImage to, uint32_t count, const Region* regions) {
    if (!known(images, to)) return {};
    const auto source = find(images, from);
    std::vector<Region> own(regions, regions+count);
    for (uint32_t i = 0; i < count; ++i) {
        if (!first_layer(own[i].dstSubresource) || !first_layer(own[i].srcSubresource)) continue;
        ++wide_transfers;
        const auto size = source_size(own[i]);
        if (source.memory && size.width == source.extent.width && size.height == source.extent.height)
            own[i].srcSubresource.layerCount = own[i].dstSubresource.layerCount = 2;
        else { auto right = own[i]; right.dstSubresource.baseArrayLayer = 1; own.push_back(right); }
    }
    return own;
}
#define TRANSFER(name, Region, EXTRA, PASS) \
VKAPI_ATTR void VKAPI_CALL name(VkCommandBuffer c, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, uint32_t n, const Region* r EXTRA) { \
    const auto own = both_layers(from, to, n, r); \
    next.name(c, from, fl, to, tl, own.empty() ? n : uint32_t(own.size()), own.empty() ? r : own.data() PASS); \
}
#define NOTHING
#define FILTER_PARAMETER , VkFilter filter
#define FILTER_ARGUMENT , filter
TRANSFER(CmdCopyImage, VkImageCopy, NOTHING, NOTHING)
TRANSFER(CmdResolveImage, VkImageResolve, NOTHING, NOTHING)
TRANSFER(CmdBlitImage, VkImageBlit, FILTER_PARAMETER, FILTER_ARGUMENT)
#undef TRANSFER
std::vector<VkImageSubresourceRange> both_layers(VkImage image, uint32_t count, const VkImageSubresourceRange* ranges) {
    if (!known(images, image)) return {};
    std::vector<VkImageSubresourceRange> own(ranges, ranges+count);
    for (auto& r : own) if (first_layer(r)) { r.layerCount = 2; ++wide_transfers; }
    return own;
}
VKAPI_ATTR void VKAPI_CALL CmdClearColorImage(VkCommandBuffer c, VkImage image, VkImageLayout l, const VkClearColorValue* v, uint32_t n, const VkImageSubresourceRange* r) {
    const auto own = both_layers(image, n, r);
    next.CmdClearColorImage(c, image, l, v, n, own.empty() ? r : own.data());
}
VKAPI_ATTR void VKAPI_CALL CmdClearDepthStencilImage(VkCommandBuffer c, VkImage image, VkImageLayout l, const VkClearDepthStencilValue* v, uint32_t n, const VkImageSubresourceRange* r) {
    const auto own = both_layers(image, n, r);
    next.CmdClearDepthStencilImage(c, image, l, v, n, own.empty() ? r : own.data());
}
VKAPI_ATTR void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer c, VkBuffer b, VkImage image, VkImageLayout l, uint32_t n, const VkBufferImageCopy* r) {
    if (!known(images, image)) return next.CmdCopyBufferToImage(c, b, image, l, n, r);
    std::vector<VkBufferImageCopy> own(r, r+n);
    for (uint32_t i = 0; i < n; ++i) if (first_layer(own[i].imageSubresource)) {
        auto right = own[i]; right.imageSubresource.baseArrayLayer = 1; // the same buffer bytes again
        own.push_back(right); ++wide_transfers;
    }
    next.CmdCopyBufferToImage(c, b, image, l, uint32_t(own.size()), own.data());
}

// --- Swapchain. X4 draws into our two-layer images; the present copies layer 0 to the window.
void destroy_swapchain(Swapchain& chain) {
    for (auto& s : chain.slots) {
        if (s.fence) { next.WaitForFences(next.device, 1, &s.fence, VK_TRUE, UINT64_MAX); next.DestroyFence(next.device, s.fence, nullptr); }
        if (s.done) next.DestroySemaphore(next.device, s.done, nullptr);
        destroy_doubled(s.ours);
    }
    if (chain.pool) next.DestroyCommandPool(next.device, chain.pool, nullptr);
    if (chain.buffer) next.DestroyBuffer(next.device, chain.buffer, nullptr);
    if (chain.memory) next.FreeMemory(next.device, chain.memory, nullptr);
    chain = {};
}
VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
    if (!mine() || info->imageArrayLayers != 1) return next.CreateSwapchainKHR(d, info, a, out);
    auto real = *info;
    real.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (const auto r = next.CreateSwapchainKHR(d, &real, a, out); r != VK_SUCCESS) return r;
    uint32_t count{};
    next.GetSwapchainImagesKHR(d, *out, &count, nullptr);
    std::vector<VkImage> found(count);
    next.GetSwapchainImagesKHR(d, *out, &count, found.data());
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D; image.format = info->imageFormat; image.extent = {info->imageExtent.width, info->imageExtent.height, 1};
    image.mipLevels = image.arrayLayers = 1; image.samples = VK_SAMPLE_COUNT_1_BIT; image.usage = info->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (info->flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR) image.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    Swapchain chain;
    chain.extent = info->imageExtent;
    auto result = VK_SUCCESS;
    for (const auto real_image : found) {
        auto& slot = chain.slots.emplace_back();
        slot.real = real_image;
        if (result == VK_SUCCESS) result = create_doubled(image, true, &slot.ours);
    }
    if (result != VK_SUCCESS) { destroy_swapchain(chain); next.DestroySwapchainKHR(d, *out, a); *out = VK_NULL_HANDLE; return result; }
    line([&](auto& s) { s << "{\"event\":\"multiview_swapchain\",\"images\":" << count << ",\"width\":" << info->imageExtent.width << ",\"height\":" << info->imageExtent.height << ",\"format\":" << info->imageFormat << '}'; });
    std::unique_lock lock(mutex);
    swapchains[*out] = std::move(chain);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice d, VkSwapchainKHR swapchain, const VkAllocationCallbacks* a) {
    Swapchain chain;
    {
        std::unique_lock lock(mutex);
        if (const auto found = swapchains.find(swapchain); found != swapchains.end()) { chain = std::move(found->second); swapchains.erase(found); }
    }
    destroy_swapchain(chain);
    next.DestroySwapchainKHR(d, swapchain, a);
}
VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice d, VkSwapchainKHR swapchain, uint32_t* count, VkImage* out) {
    const auto result = next.GetSwapchainImagesKHR(d, swapchain, count, out);
    if (!out || result < 0) return result;
    std::shared_lock lock(mutex);
    if (const auto found = swapchains.find(swapchain); found != swapchains.end())
        for (uint32_t i = 0; i < *count; ++i) for (const auto& s : found->second.slots) if (s.real == out[i]) { out[i] = s.ours; break; }
    return result;
}
VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice d, uint32_t family, uint32_t index, VkQueue* out) {
    next.GetDeviceQueue(d, family, index, out);
    std::unique_lock lock(mutex);
    if (*out) families[*out] = family;
}
VkResult prepare_presents(Swapchain& chain, uint32_t family) {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pool.queueFamilyIndex = family;
    auto result = next.CreateCommandPool(next.device, &pool, nullptr, &chain.pool);
    for (auto& s : chain.slots) {
        if (result != VK_SUCCESS) return result;
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool = chain.pool; info.commandBufferCount = 1;
        result = next.AllocateCommandBuffers(next.device, &info, &s.command);
        if (result == VK_SUCCESS && set_loader_data) result = set_loader_data(next.device, s.command);
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (result == VK_SUCCESS) result = next.CreateFence(next.device, &fence, nullptr, &s.fence);
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (result == VK_SUCCESS) result = next.CreateSemaphore(next.device, &semaphore, nullptr, &s.done);
    }
    if (result != VK_SUCCESS || !options.compare_every) return result;
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = VkDeviceSize(chain.extent.width)*chain.extent.height*8; buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    result = next.CreateBuffer(next.device, &buffer, nullptr, &chain.buffer);
    if (result != VK_SUCCESS) return result;
    VkMemoryRequirements need{};
    next.GetBufferMemoryRequirements(next.device, chain.buffer, &need);
    constexpr auto host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    result = allocate(need, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, chain.memory); // uncached reads take seconds
    if (result != VK_SUCCESS) result = allocate(need, host, chain.memory);
    if (result == VK_SUCCESS) result = next.BindBufferMemory(next.device, chain.buffer, chain.memory, 0);
    void* pixels{};
    if (result == VK_SUCCESS) result = next.MapMemory(next.device, chain.memory, 0, VK_WHOLE_SIZE, 0, &pixels);
    chain.pixels = static_cast<const uint8_t*>(pixels);
    return result;
}
// Four bytes per pixel, as X4's swapchain. Waits for the GPU: a diagnostic, not for play.
void report_difference(const Swapchain& chain) {
    const size_t pixels = size_t(chain.extent.width)*chain.extent.height, size = pixels*4;
    size_t different = 0, lit = 0; int largest = 0;
    uint32_t left = chain.extent.width, right = 0, top = chain.extent.height, bottom = 0;
    for (size_t i = 0; i < pixels; ++i) {
        const auto *a = chain.pixels+i*4, *b = a+size;
        lit += a[0] || a[1] || a[2];
        if (!std::memcmp(a, b, 4)) continue;
        ++different;
        for (int k = 0; k < 4; ++k) largest = std::max(largest, std::abs(int(a[k])-int(b[k])));
        const auto x = uint32_t(i % chain.extent.width), y = uint32_t(i / chain.extent.width);
        left = std::min(left, x); right = std::max(right, x); top = std::min(top, y); bottom = std::max(bottom, y);
    }
    line([&](auto& s) {
        s << "{\"event\":\"multiview_compare\",\"present\":" << presents << ",\"pixels\":" << pixels << ",\"lit\":" << lit << ",\"different\":" << different << ",\"largest\":" << largest;
        if (different) s << ",\"area\":[" << left << ',' << top << ',' << right << ',' << bottom << ']';
        s << '}';
    });
}
void counters() {
    line([&](auto& s) {
        s << "{\"event\":\"multiview\",\"present\":" << presents << ",\"doubled_images\":" << doubled << ",\"doubled_mib\":" << doubled_bytes/(1024*1024)
          << ",\"single_images\":" << single_images << ",\"stereo_passes\":" << stereo_passes << ",\"single_passes\":" << single_passes
          << ",\"stereo_framebuffers\":" << stereo_framebuffers << ",\"broken_framebuffers\":" << broken_framebuffers << ",\"patched_modules\":" << patched_modules
          << ",\"unchanged_modules\":" << unchanged_modules << ",\"refused_modules\":" << refused_modules << ",\"mirrored\":" << mirrored
          << ",\"table_overflow\":" << table_overflow << ",\"input_views\":" << input_views << ",\"wide_barriers\":" << wide_barriers << ",\"wide_transfers\":" << wide_transfers << '}';
    });
}
VkResult copy_to_window(Swapchain& chain, Slot& slot, VkQueue queue, const VkPresentInfoKHR& info) {
    if (!chain.pool) {
        uint32_t family{};
        { std::shared_lock lock(mutex); if (const auto f = families.find(queue); f != families.end()) family = f->second; }
        if (const auto r = prepare_presents(chain, family); r != VK_SUCCESS) return r;
    }
    next.WaitForFences(next.device, 1, &slot.fence, VK_TRUE, UINT64_MAX);
    next.ResetFences(next.device, 1, &slot.fence);
    const bool compare = chain.pixels && presents % options.compare_every == 0;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (const auto r = next.BeginCommandBuffer(slot.command, &begin); r != VK_SUCCESS) return r;
    VkImageMemoryBarrier b[2]{};
    for (auto& x : b) {
        x.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER; x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        x.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    }
    b[0].image = slot.ours; b[0].subresourceRange.layerCount = 2;
    b[0].oldLayout = b[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b[1].image = slot.real; b[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    next.CmdPipelineBarrier(slot.command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageCopy copy{};
    copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.extent = {chain.extent.width, chain.extent.height, 1};
    next.CmdCopyImage(slot.command, slot.ours, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.real, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    if (compare) {
        VkBufferImageCopy region{}; region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2}; region.imageExtent = copy.extent;
        next.CmdCopyImageToBuffer(slot.command, slot.ours, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, chain.buffer, 1, &region);
    }
    b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b[1].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b[1].dstAccessMask = 0;
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    next.CmdPipelineBarrier(slot.command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT | (compare ? VK_PIPELINE_STAGE_HOST_BIT : 0), 0, compare, &host, 0, nullptr, 1, &b[1]);
    if (const auto r = next.EndCommandBuffer(slot.command); r != VK_SUCCESS) return r;
    const std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = info.waitSemaphoreCount; submit.pWaitSemaphores = info.pWaitSemaphores; submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = 1; submit.pCommandBuffers = &slot.command; submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &slot.done;
    const auto result = next.QueueSubmit(queue, 1, &submit, slot.fence);
    if (result == VK_SUCCESS && compare) { next.WaitForFences(next.device, 1, &slot.fence, VK_TRUE, UINT64_MAX); report_difference(chain); }
    return result;
}
// ponytail: one extra queue submission per frame; merge it into the presenter's if it ever shows in the frame time
VKAPI_ATTR VkResult VKAPI_CALL QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    Swapchain* chain{};
    if (info->swapchainCount == 1) { // map nodes keep their address; X4 presents and destroys on one thread
        std::shared_lock lock(mutex);
        if (const auto found = swapchains.find(info->pSwapchains[0]); found != swapchains.end()) chain = &found->second;
    }
    if (!chain || info->pImageIndices[0] >= chain->slots.size()) return next.QueuePresentKHR(queue, info);
    auto& slot = chain->slots[info->pImageIndices[0]];
    if (++presents % 600 == 1) counters();
    if (const auto r = copy_to_window(*chain, slot, queue, *info); r != VK_SUCCESS) {
        line([&](auto& s) { s << "{\"event\":\"multiview_present_failed\",\"result\":" << r << '}'; });
        return r;
    }
    auto own = *info;
    own.waitSemaphoreCount = 1; own.pWaitSemaphores = &slot.done;
    return next.QueuePresentKHR(queue, &own);
}
VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice d, const VkAllocationCallbacks* a) {
    if (d == next.device && running.exchange(false)) {
        counters();
        for (auto& [handle, chain] : swapchains) destroy_swapchain(chain);
        for (auto& [handle, module] : modules) if (module.patched) next.DestroyShaderModule(d, module.patched, nullptr);
        swapchains.clear(); modules.clear(); images.clear(); views.clear(); passes.clear(); layouts.clear(); tables.clear(); families.clear();
    }
    next.DestroyDevice(d, a);
}
}

Enable::Enable(VkPhysicalDevice physical, PFN_vkGetPhysicalDeviceFeatures2 query, VkDeviceCreateInfo& info) {
    VkPhysicalDeviceMultiviewFeatures supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &supported;
    if (query) query(physical, &features);
    if (!supported.multiview) return;
    on_ = true;
    for (auto* n = static_cast<const VkBaseInStructure*>(info.pNext); n; n = n->pNext) {
        auto* mutable_n = const_cast<VkBaseInStructure*>(n);
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) changed_ = &reinterpret_cast<VkPhysicalDeviceVulkan11Features*>(mutable_n)->multiview;
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES) changed_ = &reinterpret_cast<VkPhysicalDeviceMultiviewFeatures*>(mutable_n)->multiview;
    }
    if (changed_) { before_ = *changed_; *changed_ = VK_TRUE; return; }
    own_ = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
    own_.multiview = VK_TRUE;
    own_.pNext = const_cast<void*>(info.pNext);
    info.pNext = &own_;
}
Enable::~Enable() { if (changed_) *changed_ = before_; }

void device_created(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, PFN_vkGetDeviceProcAddr gdpa,
                    PFN_vkSetDeviceLoaderData loader_data, const Options& wanted) {
    if (running) return; // one game device
    next.device = device; next.gdpa = gdpa;
#define RESOLVE(name) next.name = reinterpret_cast<PFN_vk##name>(gdpa(device, "vk" #name));
    HOOKED_FUNCTIONS(RESOLVE)
    CALLED_FUNCTIONS(RESOLVE)
#undef RESOLVE
    memory_types = memory; set_loader_data = loader_data; options = wanted;
    running = true;
    line([&](auto& s) { s << "{\"event\":\"multiview_on\",\"eye_x\":[" << options.eye_x[0] << ',' << options.eye_x[1] << "]}"; });
}
bool active() { return running; }
VkImageView right_view(VkImageView view) { return running ? find(views, view).right : VK_NULL_HANDLE; }
bool copy_right(VkCommandBuffer command, VkImage from, VkImageLayout from_layout, VkImage to, VkImageLayout to_layout) {
    if (!running || !command) return false;
    const auto source = find(images, from), target = find(images, to);
    if (!source.memory || !target.memory || !(source.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(target.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;
    // Layer 1 of each only, into the transfer layouts and back to X4's.
    VkImageMemoryBarrier there[2]{};
    for (auto& b : there) {
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1, 1}; b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    }
    there[0].image = from; there[0].oldLayout = from_layout; there[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; there[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    there[1].image = to; there[1].oldLayout = to_layout; there[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; there[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    next.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, there);
    VkImageBlit blit{}; // a blit, not a copy: DLSS's input is smaller than its output, and the formats may differ
    blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1};
    blit.srcOffsets[1] = {int32_t(source.extent.width), int32_t(source.extent.height), 1};
    blit.dstOffsets[1] = {int32_t(target.extent.width), int32_t(target.extent.height), 1};
    next.CmdBlitImage(command, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    VkImageMemoryBarrier back[2]{there[0], there[1]};
    for (auto& b : back) { std::swap(b.oldLayout, b.newLayout); b.srcAccessMask = b.dstAccessMask; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; }
    next.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, back);
    return true;
}
PFN_vkVoidFunction intercept(const char* name) {
    if (!running) return nullptr;
#define MATCH(fn) if (next.fn && !std::strcmp(name, "vk" #fn)) return reinterpret_cast<PFN_vkVoidFunction>(fn);
    HOOKED_FUNCTIONS(MATCH)
#undef MATCH
    if (next.GetImageMemoryRequirements2 && !std::strcmp(name, "vkGetImageMemoryRequirements2KHR")) return reinterpret_cast<PFN_vkVoidFunction>(GetImageMemoryRequirements2);
    if (next.BindImageMemory2 && !std::strcmp(name, "vkBindImageMemory2KHR")) return reinterpret_cast<PFN_vkVoidFunction>(BindImageMemory2);
    return nullptr;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_proc(VkDevice device, const char* name) {
    if (device == next.device) if (const auto hook = intercept(name)) return hook;
    return next.gdpa(device, name);
}
Bypass::Bypass() { ++bypassed; }
Bypass::~Bypass() { --bypassed; }
}
