// Checks the multiview hooks (src/multiview.cpp) on the GPU. A small renderer that knows nothing of
// multiview draws the way X4 does: shadow map, scene with depth, copies and clears outside render
// passes, a bindless texture table, an input attachment, and a composite into the swapchain.
// With the hooks below it, each layer must equal the picture of a camera that really moved to that
// eye. Runs under the Khronos validation layer if it is found; any error fails the test.
// Skipped without a multiview GPU.
#include "../src/multiview.hpp"
#include "multiview_gpu.hpp"
#include "multiview_fixture.hpp"
#include <functional>
#include <optional>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace {
int failures = 0, validation_errors = 0;
std::vector<std::string> events;
void expect(bool ok, const std::string& what) { if (!ok) { ++failures; std::printf("FAILED: %s\n", what.c_str()); } }
constexpr uint32_t entries = 53306; // X4's table size
using Pixels = std::vector<uint32_t>; // width*height per layer
constexpr uint32_t screen = 48;        // a part of the scene, shown flat in the top left corner

VKAPI_ATTR VkBool32 VKAPI_CALL complain(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (++validation_errors <= 10) std::printf("validation: %s\n", data->pMessage);
    return VK_FALSE;
}

class Renderer {
public:
    explicit Renderer(std::optional<std::array<float, 2>> eyes) : hooked_(eyes.has_value()) {
        const auto library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) throw NoGpu("no Vulkan loader");
        gipa_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(library, "vkGetInstanceProcAddr"));
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_2;
        const auto enumerate = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(gipa_(nullptr, "vkEnumerateInstanceLayerProperties"));
        uint32_t count{}; enumerate(&count, nullptr);
        std::vector<VkLayerProperties> found(count); enumerate(&count, found.data());
        const char* layer = "VK_LAYER_KHRONOS_validation";
        for (const auto& l : found) validated_ |= !std::strcmp(l.layerName, layer);
        std::vector<const char*> extensions{"VK_KHR_surface", "VK_KHR_win32_surface"};
        if (validated_) extensions.push_back("VK_EXT_debug_utils");
        VkDebugUtilsMessengerCreateInfoEXT messenger{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT; messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        messenger.pfnUserCallback = complain;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; info.pApplicationInfo = &app;
        if (validated_) { info.pNext = &messenger; info.enabledLayerCount = 1; info.ppEnabledLayerNames = &layer; }
        info.enabledExtensionCount = uint32_t(extensions.size()); info.ppEnabledExtensionNames = extensions.data();
        if (reinterpret_cast<PFN_vkCreateInstance>(gipa_(nullptr, "vkCreateInstance"))(&info, nullptr, &instance_) != VK_SUCCESS) throw NoGpu("no Vulkan driver");
        if (validated_) check(of<PFN_vkCreateDebugUtilsMessengerEXT>("vkCreateDebugUtilsMessengerEXT")(instance_, &messenger, nullptr, &messenger_), "messenger");
        create_device(eyes);
        create_window();
        create_resources();
    }
    ~Renderer() {
        call<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(device_);
        for (auto d = cleanup_.rbegin(); d != cleanup_.rend(); ++d) (*d)();
        call<PFN_vkDestroyDevice>("vkDestroyDevice")(device_, nullptr);
        of<PFN_vkDestroySurfaceKHR>("vkDestroySurfaceKHR")(instance_, surface_, nullptr);
        DestroyWindow(window_);
        if (messenger_) of<PFN_vkDestroyDebugUtilsMessengerEXT>("vkDestroyDebugUtilsMessengerEXT")(instance_, messenger_, nullptr);
        of<PFN_vkDestroyInstance>("vkDestroyInstance")(instance_, nullptr);
    }
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    bool validated() const { return validated_; }
    // One frame; returns the composited picture, both layers with the hooks.
    Pixels frame(const Matrix& combined, const Matrix& world) {
        Matrix view; view.m[0] = view.m[5] = view.m[10] = view.m[15] = 1;
        const auto put = [&](size_t offset, const Matrix& m) { std::memcpy(static_cast<char*>(uniform_data_)+offset, m.m, 64); };
        put(0, view); put(64, projection); put(128, inverse_projection); put(512, combined); put(576, world);
        uint32_t index{};
        check(call<PFN_vkAcquireNextImageKHR>("vkAcquireNextImageKHR")(device_, swapchain_, UINT64_MAX, acquired_, VK_NULL_HANDLE, &index), "acquire");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(call<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(command_, &begin), "begin");
        record(index);
        check(call<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(command_), "end");
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &acquired_; submit.pWaitDstStageMask = &stage;
        submit.commandBufferCount = 1; submit.pCommandBuffers = &command_; submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &rendered_;
        check(call<PFN_vkQueueSubmit>("vkQueueSubmit")(queue_, 1, &submit, VK_NULL_HANDLE), "submit");
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1; present.pWaitSemaphores = &rendered_; present.swapchainCount = 1; present.pSwapchains = &swapchain_; present.pImageIndices = &index;
        const auto shown = call<PFN_vkQueuePresentKHR>("vkQueuePresentKHR")(queue_, &present);
        expect(shown == VK_SUCCESS || shown == VK_SUBOPTIMAL_KHR, "present: "+std::to_string(shown));
        check(call<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(device_), "idle");
        Pixels pixels(width*height*(hooked_ ? 2 : 1));
        std::memcpy(pixels.data(), readback_data_, pixels.size()*4);
        return pixels;
    }

private:
    struct Target { VkImage image{}; VkImageView view{}; VkFormat format{}; };
    template<class F> F of(const char* name) { return reinterpret_cast<F>(gipa_(instance_, name)); }
    template<class F> F call(const char* name) { // as the game: through the hooks
        const auto f = reinterpret_cast<F>(hooked_ ? x4vr::multiview::get_proc(device_, name) : gdpa_(device_, name));
        if (!f) throw std::runtime_error(std::string("missing ")+name);
        return f;
    }
    void create_device(const std::optional<std::array<float, 2>>& eyes) {
        uint32_t count = 1;
        VkPhysicalDevice physical{};
        of<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices")(instance_, &count, &physical);
        if (!count || !physical) throw NoGpu("no Vulkan device");
        physical_ = physical;
        VkPhysicalDeviceProperties properties{}; of<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(physical, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_2 || properties.limits.maxPerStageDescriptorSampledImages < entries) throw NoGpu("no large texture tables");
        // X4's feature chain: the 1.1 structure is there, with multiview off.
        VkPhysicalDeviceVulkan11Features features11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
        VkPhysicalDeviceVulkan12Features features12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES}; features12.pNext = &features11;
        VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; supported.pNext = &features12;
        const auto query = of<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2");
        query(physical, &supported);
        if (!features11.multiview || !features12.descriptorBindingPartiallyBound || !supported.features.shaderSampledImageArrayDynamicIndexing) throw NoGpu("no multiview");
        features11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
        features12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES}; features12.pNext = &features11;
        features12.descriptorIndexing = features12.descriptorBindingPartiallyBound = VK_TRUE;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &features12;
        features.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
        count = 32; VkQueueFamilyProperties families[32];
        of<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties")(physical, &count, families);
        while (family_ < count && !(families[family_].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family_;
        const float priority = 1;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = family_; queue.queueCount = 1; queue.pQueuePriorities = &priority;
        const char* extension = "VK_KHR_swapchain";
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; info.pNext = &features;
        info.queueCreateInfoCount = 1; info.pQueueCreateInfos = &queue; info.enabledExtensionCount = 1; info.ppEnabledExtensionNames = &extension;
        of<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(physical, &memory_);
        const auto create = of<PFN_vkCreateDevice>("vkCreateDevice");
        gdpa_ = of<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
        if (hooked_) {
            {
                x4vr::multiview::Enable enable(physical, query, info);
                expect(enable.on() && features11.multiview, "the multiview feature was not switched on");
                check(create(physical, &info, nullptr, &device_), "vkCreateDevice");
            }
            expect(!features11.multiview, "the caller's feature structure was left changed");
            x4vr::multiview::Options options;
            options.eye_x[0] = (*eyes)[0]; options.eye_x[1] = (*eyes)[1]; options.compare_every = 1;
            options.write = [](const std::string& text) { events.push_back(text); };
            x4vr::multiview::device_created(device_, memory_, gdpa_, nullptr, options);
        } else check(create(physical, &info, nullptr, &device_), "vkCreateDevice");
        call<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(device_, family_, 0, &queue_);
    }
    void create_window() {
        window_ = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        VkWin32SurfaceCreateInfoKHR surface{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR}; surface.hinstance = GetModuleHandleW(nullptr); surface.hwnd = window_;
        check(of<PFN_vkCreateWin32SurfaceKHR>("vkCreateWin32SurfaceKHR")(instance_, &surface, nullptr, &surface_), "surface");
        VkBool32 supported{}; of<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>("vkGetPhysicalDeviceSurfaceSupportKHR")(physical_, family_, surface_, &supported);
        if (!supported) throw NoGpu("the graphics queue cannot present");
        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = surface_; info.minImageCount = 3; info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM; info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        info.imageExtent = {width, height}; info.imageArrayLayers = 1; info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        check(call<PFN_vkCreateSwapchainKHR>("vkCreateSwapchainKHR")(device_, &info, nullptr, &swapchain_), "swapchain");
        cleanup_.push_back([this] { call<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(device_, swapchain_, nullptr); });
        uint32_t count{}; const auto images = call<PFN_vkGetSwapchainImagesKHR>("vkGetSwapchainImagesKHR");
        images(device_, swapchain_, &count, nullptr);
        swap_.resize(count); images(device_, swapchain_, &count, swap_.data());
    }
    template<class Create, class Info, class Handle> void make(const char* create, const char* destroy, const Info& info, Handle& out) {
        check(call<Create>(create)(device_, &info, nullptr, &out), create);
        cleanup_.push_back([this, destroy, handle = out] { call<void(VKAPI_PTR*)(VkDevice, Handle, const VkAllocationCallbacks*)>(destroy)(device_, handle, nullptr); });
    }
    VkDeviceMemory allocate(const VkMemoryRequirements& need, VkMemoryPropertyFlags flags) {
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; info.allocationSize = need.size;
        while (!(need.memoryTypeBits >> info.memoryTypeIndex & 1) || (memory_.memoryTypes[info.memoryTypeIndex].propertyFlags & flags) != flags)
            if (++info.memoryTypeIndex == memory_.memoryTypeCount) throw std::runtime_error("no memory type");
        VkDeviceMemory result{}; make<PFN_vkAllocateMemory>("vkAllocateMemory", "vkFreeMemory", info, result);
        return result;
    }
    VkImageView view(VkImage image, VkFormat format) {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; info.image = image; info.viewType = VK_IMAGE_VIEW_TYPE_2D; info.format = format;
        info.subresourceRange = {aspect(format), 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
        VkImageView result{}; make<PFN_vkCreateImageView>("vkCreateImageView", "vkDestroyImageView", info, result);
        return result;
    }
    static VkImageAspectFlags aspect(VkFormat f) { return f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT; }
    Target target(VkFormat format, uint32_t w, uint32_t h, VkImageUsageFlags usage, uint32_t layers = 1) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; info.imageType = VK_IMAGE_TYPE_2D; info.format = format; info.extent = {w, h, 1};
        info.mipLevels = 1; info.arrayLayers = layers; info.samples = VK_SAMPLE_COUNT_1_BIT; info.usage = usage;
        if (layers == 6) info.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        Target result; result.format = format;
        make<PFN_vkCreateImage>("vkCreateImage", "vkDestroyImage", info, result.image);
        VkMemoryRequirements need{}; call<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(device_, result.image, &need);
        expect(need.size >= VkDeviceSize(w)*h*(format == VK_FORMAT_D16_UNORM ? 2 : 4), "the reported image size is too small for its pixels"); // X4 sizes upload buffers by it
        check(call<PFN_vkBindImageMemory>("vkBindImageMemory")(device_, result.image, allocate(need, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0), "bind image");
        if (layers == 1) result.view = view(result.image, format);
        return result;
    }
    VkBuffer buffer(VkDeviceSize size, VkBufferUsageFlags usage, void*& data) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; info.size = size; info.usage = usage;
        VkBuffer result{}; make<PFN_vkCreateBuffer>("vkCreateBuffer", "vkDestroyBuffer", info, result);
        VkMemoryRequirements need{}; call<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(device_, result, &need);
        const auto memory = allocate(need, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(call<PFN_vkBindBufferMemory>("vkBindBufferMemory")(device_, result, memory, 0), "bind buffer");
        check(call<PFN_vkMapMemory>("vkMapMemory")(device_, memory, 0, VK_WHOLE_SIZE, 0, &data), "map");
        return result;
    }
    struct Attachment { VkFormat format; VkAttachmentLoadOp load; VkImageLayout used, rest; };
    VkRenderPass pass(const std::vector<Attachment>& list, int color, int depth, int input) {
        std::vector<VkAttachmentDescription> descriptions;
        for (const auto& a : list) {
            VkAttachmentDescription d{}; d.format = a.format; d.samples = VK_SAMPLE_COUNT_1_BIT; d.loadOp = a.load; d.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            d.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; d.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; d.initialLayout = a.rest; d.finalLayout = a.rest;
            descriptions.push_back(d);
        }
        const auto reference = [&](int i) { return i < 0 ? VkAttachmentReference{VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED} : VkAttachmentReference{uint32_t(i), list[size_t(i)].used}; };
        const auto c = reference(color), z = reference(depth), n = reference(input);
        VkSubpassDescription subpass{};
        if (color >= 0) { subpass.colorAttachmentCount = 1; subpass.pColorAttachments = &c; }
        if (input >= 0) { subpass.inputAttachmentCount = 1; subpass.pInputAttachments = &n; }
        subpass.pDepthStencilAttachment = &z;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; info.attachmentCount = uint32_t(descriptions.size()); info.pAttachments = descriptions.data();
        info.subpassCount = 1; info.pSubpasses = &subpass;
        VkRenderPass result{}; make<PFN_vkCreateRenderPass>("vkCreateRenderPass", "vkDestroyRenderPass", info, result);
        return result;
    }
    VkFramebuffer framebuffer(VkRenderPass pass, const std::vector<VkImageView>& views, uint32_t w, uint32_t h) {
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; info.renderPass = pass; info.attachmentCount = uint32_t(views.size());
        info.pAttachments = views.data(); info.width = w; info.height = h; info.layers = 1;
        VkFramebuffer result{}; make<PFN_vkCreateFramebuffer>("vkCreateFramebuffer", "vkDestroyFramebuffer", info, result);
        return result;
    }
    VkPipeline pipeline(const Words& vertex_code, const Words& fragment_code, VkRenderPass pass, VkPrimitiveTopology topology, bool depth, uint32_t top = 0) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i = 0; i < 2; ++i) {
            const auto& code = i ? fragment_code : vertex_code;
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; info.codeSize = code.size()*4; info.pCode = code.data();
            stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT; stages[i].pName = "main";
            make<PFN_vkCreateShaderModule>("vkCreateShaderModule", "vkDestroyShaderModule", info, stages[i].module);
        }
        VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology = topology;
        const VkViewport port{0, 0, float(width), float(height), 0, 1}; const VkRect2D scissor{{0, int32_t(top)}, {width, height-top}};
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1; viewport.pViewports = &port; viewport.pScissors = &scissor;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo z{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO}; z.depthTestEnable = z.depthWriteEnable = depth; z.depthCompareOp = VK_COMPARE_OP_GREATER;
        VkPipelineColorBlendAttachmentState all{}; all.colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount = 1; blend.pAttachments = &all;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; info.stageCount = 2; info.pStages = stages; info.pVertexInputState = &input;
        info.pInputAssemblyState = &assembly; info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &samples;
        info.pDepthStencilState = &z; info.pColorBlendState = &blend; info.layout = layout_; info.renderPass = pass;
        VkPipeline result{}; check(call<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(device_, VK_NULL_HANDLE, 1, &info, nullptr, &result), "pipeline");
        cleanup_.push_back([this, result] { call<PFN_vkDestroyPipeline>("vkDestroyPipeline")(device_, result, nullptr); });
        return result;
    }
    void create_resources() {
        constexpr auto sampled = VK_IMAGE_USAGE_SAMPLED_BIT, color = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, depth = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        constexpr auto from = VK_IMAGE_USAGE_TRANSFER_SRC_BIT, to = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        const auto rgba16 = VK_FORMAT_R16G16B16A16_SFLOAT;
        scene_ = target(rgba16, width, height, color | sampled | from | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
        depth_ = target(VK_FORMAT_D32_SFLOAT, width, height, depth | sampled);
        copy_ = target(rgba16, width, height, color | sampled | to);
        cleared_ = target(VK_FORMAT_R8G8B8A8_UNORM, 8, 8, color | sampled | to);
        upload_ = target(VK_FORMAT_R8G8B8A8_UNORM, 8, 8, color | sampled | to);
        shadow_ = target(VK_FORMAT_D16_UNORM, 64, 64, depth | sampled);
        cube_ = target(rgba16, 64, 64, color | sampled | to, 6);
        screen_ = target(rgba16, screen, screen, color | sampled | from | to); // like X4's comm picture
        void* data{};
        staging_ = buffer(8*8*4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, data); std::memset(data, 255, 8*8*4);
        uniforms_ = buffer(1024, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniform_data_);
        readback_ = buffer(width*height*8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, readback_data_);

        const VkDescriptorSetLayoutBinding textures[]{{2, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 58, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                      {5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, entries, VK_SHADER_STAGE_ALL, nullptr}};
        const VkDescriptorSetLayoutBinding uniform{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr};
        const VkDescriptorBindingFlags partly[]{VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT, VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT};
        VkDescriptorSetLayoutBindingFlagsCreateInfo flags{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO}; flags.bindingCount = 2; flags.pBindingFlags = partly;
        std::array<VkDescriptorSetLayout, 4> layouts{};
        for (uint32_t i = 0; i < 4; ++i) {
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; info.bindingCount = i ? 1 : 2; info.pBindings = i ? &uniform : textures;
            if (!i) info.pNext = &flags;
            make<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout", "vkDestroyDescriptorSetLayout", info, layouts[i]);
        }
        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; layout.setLayoutCount = 4; layout.pSetLayouts = layouts.data();
        layout.pushConstantRangeCount = 1; layout.pPushConstantRanges = &push;
        make<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout", "vkDestroyPipelineLayout", layout, layout_);
        const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, entries}, {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 58}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 3}};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pool.maxSets = 4; pool.poolSizeCount = 3; pool.pPoolSizes = sizes;
        VkDescriptorPool descriptors{}; make<PFN_vkCreateDescriptorPool>("vkCreateDescriptorPool", "vkDestroyDescriptorPool", pool, descriptors);
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; allocation.descriptorPool = descriptors;
        allocation.descriptorSetCount = 4; allocation.pSetLayouts = layouts.data();
        check(call<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(device_, &allocation, sets_.data()), "descriptor sets");
        constexpr auto readable = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        // Table entries 4 to 7, in the order of the push constants, written as a range and one by one.
        const VkDescriptorImageInfo table[]{{VK_NULL_HANDLE, shadow_.view, readable}, {VK_NULL_HANDLE, copy_.view, readable}, {VK_NULL_HANDLE, upload_.view, readable}, {VK_NULL_HANDLE, cleared_.view, readable}};
        const VkDescriptorImageInfo input{VK_NULL_HANDLE, scene_.view, readable};
        const VkDescriptorBufferInfo camera{uniforms_, 0, 192}, object{uniforms_, 512, 128};
        std::array<VkWriteDescriptorSet, 5> writes{};
        for (auto& w : writes) { w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w.dstSet = sets_[0]; w.dstBinding = 5; w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; w.descriptorCount = 1; }
        writes[0].dstSet = sets_[1]; writes[0].dstBinding = 0; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[0].pBufferInfo = &camera;
        writes[1].dstArrayElement = 4; writes[1].descriptorCount = 3; writes[1].pImageInfo = table;
        writes[2].dstSet = sets_[3]; writes[2].dstBinding = 0; writes[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[2].pBufferInfo = &object;
        writes[3].dstArrayElement = 7; writes[3].pImageInfo = &table[3];
        writes[4].dstBinding = 2; writes[4].descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT; writes[4].pImageInfo = &input;
        call<PFN_vkUpdateDescriptorSets>("vkUpdateDescriptorSets")(device_, uint32_t(writes.size()), writes.data(), 0, nullptr);

        constexpr auto clear = VK_ATTACHMENT_LOAD_OP_CLEAR;
        constexpr auto drawn = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, deep = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        shadow_pass_ = pass({{shadow_.format, clear, deep, deep}}, -1, 0, -1);
        scene_pass_ = pass({{scene_.format, clear, drawn, drawn}, {depth_.format, clear, deep, deep}}, 0, 1, -1);
        post_pass_ = pass({{VK_FORMAT_B8G8R8A8_UNORM, clear, drawn, drawn}, {scene_.format, VK_ATTACHMENT_LOAD_OP_LOAD, readable, readable}}, 0, -1, 1);
        shadow_frame_ = framebuffer(shadow_pass_, {shadow_.view}, 64, 64);
        scene_frame_ = framebuffer(scene_pass_, {scene_.view, depth_.view}, width, height);
        for (const auto image : swap_) post_frames_.push_back(framebuffer(post_pass_, {view(image, VK_FORMAT_B8G8R8A8_UNORM), scene_.view}, width, height));
        scene_pipeline_ = pipeline(vertex_with_camera, scene_fragment, scene_pass_, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, true);
        post_pipeline_ = pipeline(post_vertex, post_fragment, post_pass_, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false);
        // Like X4's HUD: a perspective camera in a pass without depth. Lower half only, the rest shows the pass above.
        hud_pipeline_ = pipeline(vertex_with_camera, scene_fragment, post_pass_, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, false, height/2);

        VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; commands.queueFamilyIndex = family_; commands.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VkCommandPool command_pool{}; make<PFN_vkCreateCommandPool>("vkCreateCommandPool", "vkDestroyCommandPool", commands, command_pool);
        VkCommandBufferAllocateInfo one{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; one.commandPool = command_pool; one.commandBufferCount = 1;
        check(call<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(device_, &one, &command_), "command buffer");
        const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        make<PFN_vkCreateSemaphore>("vkCreateSemaphore", "vkDestroySemaphore", semaphore, acquired_);
        make<PFN_vkCreateSemaphore>("vkCreateSemaphore", "vkDestroySemaphore", semaphore, rendered_);
    }
    void move(VkImage image, VkFormat format, VkImageLayout from, VkImageLayout to, uint32_t layers = 1) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.oldLayout = from; b.newLayout = to; b.image = image;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.subresourceRange = {aspect(format), 0, 1, 0, layers};
        call<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(command_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    void begin(VkRenderPass pass, VkFramebuffer frame, uint32_t w, uint32_t h, const std::vector<VkClearValue>& clears) {
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; info.renderPass = pass; info.framebuffer = frame; info.renderArea.extent = {w, h};
        info.clearValueCount = uint32_t(clears.size()); info.pClearValues = clears.data();
        call<PFN_vkCmdBeginRenderPass>("vkCmdBeginRenderPass")(command_, &info, VK_SUBPASS_CONTENTS_INLINE);
    }
    void draw(VkPipeline pipeline, uint32_t vertices) {
        call<PFN_vkCmdBindPipeline>("vkCmdBindPipeline")(command_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const int32_t push[]{4, 5, 6, 7};
        call<PFN_vkCmdPushConstants>("vkCmdPushConstants")(command_, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, push);
        call<PFN_vkCmdDraw>("vkCmdDraw")(command_, vertices, 1, 0, 0);
    }
    void end() { call<PFN_vkCmdEndRenderPass>("vkCmdEndRenderPass")(command_); }
    void record(uint32_t index) {
        constexpr auto nothing = VK_IMAGE_LAYOUT_UNDEFINED, source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sink = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        constexpr auto readable = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, drawn = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, deep = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkImageSubresourceLayers first{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        // Like X4: one set per call, before the render passes that use them.
        for (const uint32_t i : {0u, 1u, 3u}) call<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets")(command_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, i, 1, &sets_[i], 0, nullptr);
        move(upload_.image, upload_.format, nothing, sink);
        VkBufferImageCopy upload{}; upload.imageSubresource = first; upload.imageExtent = {8, 8, 1};
        call<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(command_, staging_, upload_.image, sink, 1, &upload);
        move(upload_.image, upload_.format, sink, readable);
        move(cleared_.image, cleared_.format, nothing, sink);
        const VkClearColorValue half{{0.5f, 0, 0, 0}}; const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        call<PFN_vkCmdClearColorImage>("vkCmdClearColorImage")(command_, cleared_.image, sink, &half, 1, &range);
        move(cleared_.image, cleared_.format, sink, readable);

        VkClearValue lit{}, black{}, empty{}; lit.depthStencil.depth = 0.75f;
        move(shadow_.image, shadow_.format, nothing, deep);
        begin(shadow_pass_, shadow_frame_, 64, 64, {lit}); end();
        move(shadow_.image, shadow_.format, deep, readable);

        move(scene_.image, scene_.format, nothing, drawn);
        move(depth_.image, depth_.format, nothing, deep);
        begin(scene_pass_, scene_frame_, width, height, {black, empty});
        draw(scene_pipeline_, 4);
        end();
        move(scene_.image, scene_.format, drawn, source);
        move(copy_.image, copy_.format, nothing, sink);
        VkImageCopy copy{}; copy.srcSubresource = copy.dstSubresource = first; copy.extent = {width, height, 1};
        const auto copy_image = call<PFN_vkCmdCopyImage>("vkCmdCopyImage");
        copy_image(command_, scene_.image, source, copy_.image, sink, 1, &copy);
        move(copy_.image, copy_.format, sink, readable);
        move(cube_.image, cube_.format, nothing, sink, 6); // a cube face stays single-layer
        copy.dstSubresource.baseArrayLayer = 2; copy.extent = {64, 64, 1};
        copy_image(command_, scene_.image, source, cube_.image, sink, 1, &copy);
        move(screen_.image, screen_.format, nothing, sink);
        copy.dstSubresource.baseArrayLayer = 0; copy.srcOffset = {int32_t(width-screen)/2, int32_t(height-screen)/2, 0}; copy.extent = {screen, screen, 1};
        copy_image(command_, scene_.image, source, screen_.image, sink, 1, &copy);
        move(screen_.image, screen_.format, sink, source);
        move(scene_.image, scene_.format, source, readable);

        move(swap_[index], VK_FORMAT_B8G8R8A8_UNORM, nothing, drawn);
        begin(post_pass_, post_frames_[index], width, height, {black, black});
        draw(post_pipeline_, 3);
        draw(hud_pipeline_, 4);
        end();
        move(swap_[index], VK_FORMAT_B8G8R8A8_UNORM, drawn, sink);
        VkImageBlit shown{}; shown.srcSubresource = shown.dstSubresource = first; // the screen picture to the top left corner
        shown.srcOffsets[1] = shown.dstOffsets[1] = {int32_t(screen), int32_t(screen), 1};
        call<PFN_vkCmdBlitImage>("vkCmdBlitImage")(command_, screen_.image, source, swap_[index], sink, 1, &shown, VK_FILTER_NEAREST);
        move(swap_[index], VK_FORMAT_B8G8R8A8_UNORM, sink, source);
        VkBufferImageCopy all{}; all.imageSubresource = first; all.imageSubresource.layerCount = hooked_ ? 2 : 1; all.imageExtent = {width, height, 1};
        call<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(command_, swap_[index], source, readback_, 1, &all);
        move(swap_[index], VK_FORMAT_B8G8R8A8_UNORM, source, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }

    bool hooked_{}, validated_{};
    PFN_vkGetInstanceProcAddr gipa_{}; PFN_vkGetDeviceProcAddr gdpa_{};
    VkInstance instance_{}; VkDebugUtilsMessengerEXT messenger_{}; VkPhysicalDevice physical_{}; VkDevice device_{}; VkQueue queue_{};
    uint32_t family_{}; VkPhysicalDeviceMemoryProperties memory_{};
    HWND window_{}; VkSurfaceKHR surface_{}; VkSwapchainKHR swapchain_{}; std::vector<VkImage> swap_;
    Target scene_, depth_, copy_, cleared_, upload_, shadow_, cube_, screen_;
    VkBuffer staging_{}, uniforms_{}, readback_{}; void *uniform_data_{}, *readback_data_{};
    VkPipelineLayout layout_{}; std::array<VkDescriptorSet, 4> sets_{};
    VkRenderPass shadow_pass_{}, scene_pass_{}, post_pass_{}; VkFramebuffer shadow_frame_{}, scene_frame_{}; std::vector<VkFramebuffer> post_frames_;
    VkPipeline scene_pipeline_{}, post_pipeline_{}, hud_pipeline_{};
    VkCommandBuffer command_{}; VkSemaphore acquired_{}, rendered_{};
    std::vector<std::function<void()>> cleanup_;
};

// Pixels that differ by more than one step of 255 in any channel.
size_t difference(const Pixels& a, size_t layer_a, const Pixels& b, size_t layer_b, bool corner = true) {
    size_t different = 0;
    for (size_t i = 0; i < width*height; ++i) {
        if (!corner && i % width < screen && i / width < screen) continue;
        const uint32_t p = a[layer_a*width*height+i], q = b[layer_b*width*height+i];
        bool far_apart = false;
        for (int k = 0; k < 32; k += 8) far_apart |= std::abs(int(p >> k & 255)-int(q >> k & 255)) > 1;
        different += far_apart;
    }
    return different;
}
bool logged(const char* text) {
    for (const auto& e : events) if (e.find(text) != std::string::npos) return true;
    return false;
}
void tests() {
    const float c = std::cos(0.5f), s = std::sin(0.5f);
    const Matrix quad{{0.9f*c,0,-0.9f*s,0, 0,0.4f,0,0, s,0,c,0, 0.1f,0.05f,2,1}};
    const auto at = [](float x) { return Matrix{{1,0,0,0, 0,1,0,0, 0,0,1,0, -x,0,0,1}}; };
    const std::array<float, 2> eye{-0.032f, 0.032f};
    Pixels plain, moved[2];
    {
        Renderer renderer(std::nullopt);
        std::printf("validation layer: %s\n", renderer.validated() ? "on" : "not found");
        for (size_t e = 0; e < 2; ++e) moved[e] = renderer.frame(projection*at(eye[e])*quad, quad);
        for (int i = 0; i < 4; ++i) plain = renderer.frame(projection*quad, quad);
    }
    expect(!validation_errors, "the test renderer itself is invalid");
    const uint32_t center = plain[(height/2-1)*width+width/2]; // just above the HUD
    expect((center & 255) > 180 && (center & 255) < 200 && (center >> 8 & 0xffff), "the plain picture is wrong: "+std::to_string(center)); // blue: 1/2 uploaded + 1/4 cleared
    size_t equal_error = 0, stereo_error[2]{}, apart = 0, screen_apart = 0, screen_moved = 0, screen_content = 0;
    {
        Renderer renderer(std::array<float, 2>{0, 0});
        for (int i = 0; i < 4; ++i) { // every swapchain image
            const auto both = renderer.frame(projection*quad, quad);
            equal_error = std::max({equal_error, difference(both, 0, both, 1), difference(both, 0, plain, 0)});
        }
    }
    expect(equal_error == 0, "identical eyes differ in "+std::to_string(equal_error)+" pixels");
    expect(logged("\"different\":0,\"largest\":0}"), "the built-in comparison did not report equal eyes");
    events.clear();
    {
        Renderer renderer(eye);
        for (int i = 0; i < 4; ++i) {
            const auto both = renderer.frame(projection*quad, quad);
            apart = difference(both, 0, both, 1);
            for (size_t e = 0; e < 2; ++e) stereo_error[e] = std::max(stereo_error[e], difference(both, e, moved[e], 0, false));
            for (size_t y = 0; y < screen; ++y) for (size_t x = 0; x < screen; ++x) {
                const auto p = y*width+x;
                screen_apart += both[p] != both[width*height+p];
                screen_moved += both[p] != moved[0][p];
                screen_content += moved[0][p] != moved[1][p];
            }
        }
    }
    std::printf("identical eyes: %zu px differ; stereo: eyes %zu px apart, %zu and %zu px from a moved camera\n", equal_error, apart, stereo_error[0], stereo_error[1]);
    expect(apart > 1000, "both eyes see the same picture");
    std::printf("screen picture: %zu px differ between the eyes, %zu from the left eye's camera (%zu would show depth)\n", screen_apart, screen_moved, screen_content);
    expect(screen_content > 100 && !screen_apart && !screen_moved, "a picture copied out of part of the scene is not flat");
    // Interpolated positions round differently, which flips fract() at a few color edges.
    for (size_t e = 0; e < 2; ++e) expect(stereo_error[e] <= 60, "eye "+std::to_string(e)+" differs from a moved camera in "+std::to_string(stereo_error[e])+" pixels");
    expect(logged("\"broken_framebuffers\":0") && logged("\"refused_modules\":0") && !logged("framebuffer_single"), "the hooks report a problem");
    expect(!validation_errors, std::to_string(validation_errors)+" validation errors with the hooks");
    for (const auto& e : events) if (e.find("\"event\":\"multiview\"") != std::string::npos) std::printf("%s\n", e.c_str());
}
}

// Neither this GPU nor the validation layer notices a lost viewport, so a driver made of stubs does:
// whatever the game set before a two-view pass must reach the driver again after the begin.
std::vector<std::string> calls;
template<class... T> void called(const char* name, T... values) { std::ostringstream s; s << name; ((s << ' ' << values), ...); calls.push_back(s.str()); }
PFN_vkVoidFunction VKAPI_CALL stub(VkDevice, const char* name) {
    static const std::unordered_map<std::string_view, PFN_vkVoidFunction> stubs{
#define STUB(name, ...) {"vk" #name, reinterpret_cast<PFN_vkVoidFunction>(static_cast<PFN_vk##name>(__VA_ARGS__))}
        STUB(CreateRenderPass, [](VkDevice, const VkRenderPassCreateInfo*, const VkAllocationCallbacks*, VkRenderPass* out) { *out = VkRenderPass(7); return VK_SUCCESS; }),
        STUB(DestroyDevice, [](VkDevice, const VkAllocationCallbacks*) {}),
        STUB(BeginCommandBuffer, [](VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }),
        STUB(CmdBeginRenderPass, [](VkCommandBuffer, const VkRenderPassBeginInfo*, VkSubpassContents) { calls.clear(); }),
        STUB(CmdBindDescriptorSets, [](VkCommandBuffer, VkPipelineBindPoint p, VkPipelineLayout l, uint32_t f, uint32_t n, const VkDescriptorSet* s, uint32_t m, const uint32_t* o) { called("sets", p, l, f, n, s[0], m, m ? o[0] : 0); }),
        STUB(CmdBindPipeline, [](VkCommandBuffer, VkPipelineBindPoint p, VkPipeline x) { called("pipeline", p, x); }),
        STUB(CmdBindIndexBuffer, [](VkCommandBuffer, VkBuffer b, VkDeviceSize o, VkIndexType t) { called("index", b, o, t); }),
        STUB(CmdBindVertexBuffers, [](VkCommandBuffer, uint32_t f, uint32_t n, const VkBuffer* b, const VkDeviceSize* o) { called("vertex", f, n, b[0], o[0]); }),
        STUB(CmdSetViewport, [](VkCommandBuffer, uint32_t f, uint32_t n, const VkViewport* v) { called("viewport", f, n, v->width, v->height); }),
        STUB(CmdSetScissor, [](VkCommandBuffer, uint32_t f, uint32_t n, const VkRect2D* r) { called("scissor", f, n, r->extent.width, r->extent.height); }),
        STUB(CmdSetDepthBias, [](VkCommandBuffer, float a, float b, float c) { called("bias", a, b, c); }),
#undef STUB
    };
    const auto found = stubs.find(name);
    return found == stubs.end() ? nullptr : found->second;
}
void state_tests() {
    const auto device = VkDevice(1); const auto command = VkCommandBuffer(2);
    x4vr::multiview::device_created(device, {}, stub, nullptr, {});
#define CALL(name) reinterpret_cast<PFN_vk##name>(x4vr::multiview::get_proc(device, "vk" #name))
    VkAttachmentDescription color{}; color.format = VK_FORMAT_R8G8B8A8_UNORM; color.samples = VK_SAMPLE_COUNT_1_BIT;
    const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{}; subpass.colorAttachmentCount = 1; subpass.pColorAttachments = &reference;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; info.attachmentCount = info.subpassCount = 1; info.pAttachments = &color; info.pSubpasses = &subpass;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    CALL(CreateRenderPass)(device, &info, nullptr, &begin.renderPass);
    CALL(BeginCommandBuffer)(command, nullptr);
    const VkDescriptorSet sets[]{VkDescriptorSet(10), VkDescriptorSet(11)}; const uint32_t offset = 256;
    const VkBuffer vertex = VkBuffer(12); const VkDeviceSize at = 64; const VkViewport port{0, 0, 30, 20, 0, 1}; const VkRect2D scissor{{0, 0}, {31, 21}};
    CALL(CmdBindDescriptorSets)(command, VK_PIPELINE_BIND_POINT_GRAPHICS, VkPipelineLayout(14), 0, 1, &sets[0], 0, nullptr);
    calls.clear(); // a bind below replaces that set
    CALL(CmdBindPipeline)(command, VK_PIPELINE_BIND_POINT_GRAPHICS, VkPipeline(13));
    CALL(CmdBindDescriptorSets)(command, VK_PIPELINE_BIND_POINT_GRAPHICS, VkPipelineLayout(14), 0, 1, &sets[1], 1, &offset);
    CALL(CmdBindDescriptorSets)(command, VK_PIPELINE_BIND_POINT_COMPUTE, VkPipelineLayout(15), 2, 1, &sets[0], 0, nullptr);
    CALL(CmdBindIndexBuffer)(command, VkBuffer(16), 32, VK_INDEX_TYPE_UINT32);
    CALL(CmdBindVertexBuffers)(command, 3, 1, &vertex, &at);
    CALL(CmdSetViewport)(command, 0, 1, &port);
    CALL(CmdSetScissor)(command, 0, 1, &scissor);
    CALL(CmdSetDepthBias)(command, 1, 2, 3);
    const auto wanted = calls;
    for (int pass = 0; pass < 2; ++pass) { // the state also carries from one pass into the next
        CALL(CmdBeginRenderPass)(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
        expect(calls == wanted, "state set before a two-view pass is lost in it");
    }
    CALL(BeginCommandBuffer)(command, nullptr);
    CALL(CmdBeginRenderPass)(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
    expect(calls.empty(), "state of an earlier recording leaks into a new one");
    CALL(DestroyDevice)(device, nullptr);
#undef CALL
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (*X4VR_VALIDATION_PATH) SetEnvironmentVariableA("VK_ADD_LAYER_PATH", X4VR_VALIDATION_PATH);
    state_tests();
    try { tests(); }
    catch (const NoGpu& reason) { std::printf("skipped: %s\n", reason.what()); return 0; }
    catch (const std::exception& error) { std::printf("FAILED: %s\n", error.what()); return 1; }
    std::printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
