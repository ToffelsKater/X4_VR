#pragma once
// A minimal Vulkan renderer for spirv_patch_tests.cpp: draws one quad into a two-layer image
// through a multiview render pass, with X4's descriptor set numbers.
#include <windows.h>
#include <vulkan/vulkan.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using Words = std::vector<uint32_t>;
struct Matrix { float m[16]{}; }; // column-major, like X4's uniform blocks
inline Matrix operator*(const Matrix& a, const Matrix& b) {
    Matrix r;
    for (int c = 0; c < 4; ++c) for (int i = 0; i < 4; ++i) for (int k = 0; k < 4; ++k) r.m[c*4+i] += a.m[k*4+i]*b.m[c*4+k];
    return r;
}
constexpr uint32_t width = 512, height = 256, table_size = 8;
constexpr float sx = 0.942f, sy = -1.778f, near_plane = 0.1f; // X4's main camera, measured (captures of 2026-09-27)
const Matrix projection{{sx,0,0,0, 0,sy,0,0, 0,0,0,1, 0,0,near_plane,0}};
const Matrix inverse_projection{{1/sx,0,0,0, 0,1/sy,0,0, 0,0,0,1/near_plane, 0,0,1,0}};

inline void check(VkResult result, const char* what) { if (result != VK_SUCCESS) throw std::runtime_error(std::string(what)+": "+std::to_string(result)); }
struct NoGpu : std::runtime_error { using runtime_error::runtime_error; };

class Gpu { // Vulkan objects live until the process ends
public:
    using Image = std::vector<std::array<float, 4>>; // both layers, one after the other
    Gpu() {
        const auto library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) throw NoGpu("no Vulkan loader");
        const auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(library, "vkGetInstanceProcAddr"));
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; info.pApplicationInfo = &app;
        VkInstance instance{};
        if (reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"))(&info, nullptr, &instance) != VK_SUCCESS) throw NoGpu("no Vulkan driver");
#define INSTANCE(name) const auto name = reinterpret_cast<PFN_vk##name>(gipa(instance, "vk" #name))
        INSTANCE(EnumeratePhysicalDevices); INSTANCE(GetPhysicalDeviceFeatures2); INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
        INSTANCE(GetPhysicalDeviceMemoryProperties); INSTANCE(CreateDevice); INSTANCE(GetPhysicalDeviceProperties);
#undef INSTANCE
        gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
        uint32_t count = 1;
        VkPhysicalDevice physical{};
        EnumeratePhysicalDevices(instance, &count, &physical);
        if (!count || !physical) throw NoGpu("no Vulkan device");
        VkPhysicalDeviceMultiviewFeatures multiview{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &multiview;
        GetPhysicalDeviceFeatures2(physical, &features);
        if (!multiview.multiview || !features.features.shaderSampledImageArrayDynamicIndexing) throw NoGpu("no multiview");
        VkPhysicalDeviceProperties properties{}; GetPhysicalDeviceProperties(physical, &properties);
        std::printf("GPU: %s\n", properties.deviceName);
        GetPhysicalDeviceMemoryProperties(physical, &memory);
        count = 32; VkQueueFamilyProperties families[32]; GetPhysicalDeviceQueueFamilyProperties(physical, &count, families);
        uint32_t family = 0;
        while (family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family;
        if (family == count) throw NoGpu("no graphics queue");
        const float priority = 1;
        VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue_info.queueFamilyIndex = family; queue_info.queueCount = 1; queue_info.pQueuePriorities = &priority;
        features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &multiview;
        features.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
        multiview = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES}; multiview.multiview = VK_TRUE;
        VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        device_info.pNext = &features; device_info.queueCreateInfoCount = 1; device_info.pQueueCreateInfos = &queue_info;
        check(CreateDevice(physical, &device_info, nullptr, &device), "vkCreateDevice");
        call<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(device, family, 0, &queue);
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex = family;
        check(call<PFN_vkCreateCommandPool>("vkCreateCommandPool")(device, &pool, nullptr, &commands), "vkCreateCommandPool");

        target = image(VK_FORMAT_R32G32B32A32_SFLOAT, width, height, 2, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        for (auto& t : table) t = image(VK_FORMAT_R32_SFLOAT, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        uniforms = buffer(1024, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniform_data);
        readback = buffer(width*height*2*16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, readback_data);
        create_pass();
        create_descriptors();
    }
    // Draws the quad once; the render pass repeats it for both views.
    Image draw(const Words& vertex, const Words& fragment, const Matrix& combined, const Matrix& world, float depth_scale = 1) {
        Matrix view; view.m[5] = view.m[10] = view.m[15] = 1; view.m[0] = depth_scale;
        const auto put = [&](size_t offset, const Matrix& m) { std::memcpy(static_cast<char*>(uniform_data)+offset, m.m, 64); };
        put(0, view); put(64, projection); put(128, inverse_projection); put(512, combined); put(576, world);
        const auto pipeline = make_pipeline(vertex, fragment);
        VkCommandBufferAllocateInfo allocate_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate_info.commandPool = commands; allocate_info.commandBufferCount = 1;
        VkCommandBuffer c{}; check(call<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(device, &allocate_info, &c), "vkAllocateCommandBuffers");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(call<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(c, &begin), "vkBeginCommandBuffer");
        fill_table(c);
        const VkClearValue empty{{{NAN, NAN, NAN, NAN}}};
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        info.renderPass = pass; info.framebuffer = framebuffer; info.renderArea.extent = {width, height}; info.clearValueCount = 1; info.pClearValues = &empty;
        call<PFN_vkCmdBeginRenderPass>("vkCmdBeginRenderPass")(c, &info, VK_SUBPASS_CONTENTS_INLINE);
        call<PFN_vkCmdBindPipeline>("vkCmdBindPipeline")(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        call<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets")(c, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 4, sets.data(), 0, nullptr);
        const struct { int32_t entry; float w, h; } push{2, float(width), float(height)};
        call<PFN_vkCmdPushConstants>("vkCmdPushConstants")(c, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 12, &push);
        call<PFN_vkCmdDraw>("vkCmdDraw")(c, 4, 1, 0, 0);
        call<PFN_vkCmdEndRenderPass>("vkCmdEndRenderPass")(c);
        VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2}; copy.imageExtent = {width, height, 1};
        call<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(c, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
        check(call<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(c), "vkEndCommandBuffer");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &c;
        check(call<PFN_vkQueueSubmit>("vkQueueSubmit")(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit");
        check(call<PFN_vkQueueWaitIdle>("vkQueueWaitIdle")(queue), "vkQueueWaitIdle");
        Image pixels(width*height*2);
        std::memcpy(pixels.data(), readback_data, pixels.size()*16);
        return pixels;
    }

private:
    template<class F> F call(const char* name) {
        const auto f = reinterpret_cast<F>(gdpa(device, name));
        if (!f) throw std::runtime_error(std::string("missing ")+name);
        return f;
    }
    void create_pass() {
        VkAttachmentDescription attachment{};
        attachment.format = VK_FORMAT_R32G32B32A32_SFLOAT; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{}; subpass.colorAttachmentCount = 1; subpass.pColorAttachments = &reference;
        const VkSubpassDependency after{0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
        const uint32_t both = 3;
        VkRenderPassMultiviewCreateInfo views{VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO};
        views.subpassCount = 1; views.pViewMasks = &both; views.correlationMaskCount = 1; views.pCorrelationMasks = &both;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; info.pNext = &views;
        info.attachmentCount = 1; info.pAttachments = &attachment; info.subpassCount = 1; info.pSubpasses = &subpass;
        info.dependencyCount = 1; info.pDependencies = &after;
        check(call<PFN_vkCreateRenderPass>("vkCreateRenderPass")(device, &info, nullptr, &pass), "vkCreateRenderPass");
        const auto target_view = view_of(target, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 2);
        VkFramebufferCreateInfo frame{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        frame.renderPass = pass; frame.attachmentCount = 1; frame.pAttachments = &target_view; frame.width = width; frame.height = height; frame.layers = 1;
        check(call<PFN_vkCreateFramebuffer>("vkCreateFramebuffer")(device, &frame, nullptr, &framebuffer), "vkCreateFramebuffer");
    }
    void create_descriptors() { // X4's set numbers: 0 texture table, 1 camera, 3 object
        const VkDescriptorSetLayoutBinding bindings[]{{5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, table_size, VK_SHADER_STAGE_ALL, nullptr},
                                                      {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL, nullptr}};
        std::array<VkDescriptorSetLayout, 4> layouts{};
        for (uint32_t i = 0; i < 4; ++i) {
            VkDescriptorSetLayoutCreateInfo l{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; l.bindingCount = 1; l.pBindings = &bindings[i ? 1 : 0];
            check(call<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(device, &l, nullptr, &layouts[i]), "vkCreateDescriptorSetLayout");
        }
        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 12};
        VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout_info.setLayoutCount = 4; layout_info.pSetLayouts = layouts.data(); layout_info.pushConstantRangeCount = 1; layout_info.pPushConstantRanges = &push;
        check(call<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(device, &layout_info, nullptr, &layout), "vkCreatePipelineLayout");
        const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, table_size}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 3}};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pool.maxSets = 4; pool.poolSizeCount = 2; pool.pPoolSizes = sizes;
        VkDescriptorPool descriptors{}; check(call<PFN_vkCreateDescriptorPool>("vkCreateDescriptorPool")(device, &pool, nullptr, &descriptors), "vkCreateDescriptorPool");
        VkDescriptorSetAllocateInfo allocate_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate_info.descriptorPool = descriptors; allocate_info.descriptorSetCount = 4; allocate_info.pSetLayouts = layouts.data();
        check(call<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(device, &allocate_info, sets.data()), "vkAllocateDescriptorSets");
        std::array<VkDescriptorImageInfo, table_size> images{};
        for (uint32_t i = 0; i < table_size; ++i) images[i] = {VK_NULL_HANDLE, view_of(table[i], VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D, 1), VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorBufferInfo camera{uniforms, 0, 192}, object{uniforms, 512, 128};
        std::array<VkWriteDescriptorSet, 3> writes{};
        for (auto& w : writes) { w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; }
        writes[0].dstSet = sets[0]; writes[0].dstBinding = 5; writes[0].descriptorCount = table_size;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; writes[0].pImageInfo = images.data();
        writes[1].dstSet = sets[1]; writes[1].pBufferInfo = &camera;
        writes[2].dstSet = sets[3]; writes[2].pBufferInfo = &object;
        call<PFN_vkUpdateDescriptorSets>("vkUpdateDescriptorSets")(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }
    void fill_table(VkCommandBuffer c) { // entry i holds the number i
        const auto barrier = call<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
        const auto clear = call<PFN_vkCmdClearColorImage>("vkCmdClearColorImage");
        for (uint32_t i = 0; i < table_size; ++i) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL; b.image = table[i]; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            barrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            const VkClearColorValue number{{float(i), 0, 0, 0}};
            clear(c, table[i], VK_IMAGE_LAYOUT_GENERAL, &number, 1, &b.subresourceRange);
            b.oldLayout = VK_IMAGE_LAYOUT_GENERAL; b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
            barrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        }
    }
    VkDeviceMemory allocate(const VkMemoryRequirements& need, VkMemoryPropertyFlags flags) {
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; info.allocationSize = need.size;
        while (!(need.memoryTypeBits >> info.memoryTypeIndex & 1) || (memory.memoryTypes[info.memoryTypeIndex].propertyFlags & flags) != flags)
            if (++info.memoryTypeIndex == memory.memoryTypeCount) throw std::runtime_error("no memory type");
        VkDeviceMemory result{}; check(call<PFN_vkAllocateMemory>("vkAllocateMemory")(device, &info, nullptr, &result), "vkAllocateMemory");
        return result;
    }
    VkImage image(VkFormat format, uint32_t w, uint32_t h, uint32_t layers, VkImageUsageFlags usage) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D; info.format = format; info.extent = {w, h, 1};
        info.mipLevels = 1; info.arrayLayers = layers; info.samples = VK_SAMPLE_COUNT_1_BIT; info.usage = usage;
        VkImage result{}; check(call<PFN_vkCreateImage>("vkCreateImage")(device, &info, nullptr, &result), "vkCreateImage");
        VkMemoryRequirements need{}; call<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(device, result, &need);
        check(call<PFN_vkBindImageMemory>("vkBindImageMemory")(device, result, allocate(need, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0), "vkBindImageMemory");
        return result;
    }
    VkImageView view_of(VkImage source, VkFormat format, VkImageViewType type, uint32_t layers) {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = source; info.viewType = type; info.format = format; info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
        VkImageView result{}; check(call<PFN_vkCreateImageView>("vkCreateImageView")(device, &info, nullptr, &result), "vkCreateImageView");
        return result;
    }
    VkBuffer buffer(VkDeviceSize size, VkBufferUsageFlags usage, void*& mapped) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; info.size = size; info.usage = usage;
        VkBuffer result{}; check(call<PFN_vkCreateBuffer>("vkCreateBuffer")(device, &info, nullptr, &result), "vkCreateBuffer");
        VkMemoryRequirements need{}; call<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(device, result, &need);
        const auto m = allocate(need, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(call<PFN_vkBindBufferMemory>("vkBindBufferMemory")(device, result, m, 0), "vkBindBufferMemory");
        check(call<PFN_vkMapMemory>("vkMapMemory")(device, m, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
        return result;
    }
    VkPipeline make_pipeline(const Words& vertex, const Words& fragment) {
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        for (int i = 0; i < 2; ++i) {
            const auto& code = i ? fragment : vertex;
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; info.codeSize = code.size()*4; info.pCode = code.data();
            stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT; stages[i].pName = "main";
            check(call<PFN_vkCreateShaderModule>("vkCreateShaderModule")(device, &info, nullptr, &stages[i].module), "vkCreateShaderModule");
        }
        VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        const VkViewport port{0, 0, float(width), float(height), 0, 1};
        const VkRect2D scissor{{0, 0}, {width, height}};
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1; viewport.pViewports = &port; viewport.pScissors = &scissor;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState all{}; all.colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount = 1; blend.pAttachments = &all;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = 2; info.pStages = stages.data(); info.pVertexInputState = &input; info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &samples; info.pColorBlendState = &blend;
        info.layout = layout; info.renderPass = pass;
        VkPipeline result{};
        check(call<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(device, VK_NULL_HANDLE, 1, &info, nullptr, &result), "vkCreateGraphicsPipelines");
        return result;
    }
    PFN_vkGetDeviceProcAddr gdpa{};
    VkDevice device{}; VkQueue queue{}; VkCommandPool commands{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkImage target{}; std::array<VkImage, table_size> table{};
    VkBuffer uniforms{}, readback{}; void *uniform_data{}, *readback_data{};
    VkRenderPass pass{}; VkFramebuffer framebuffer{}; VkPipelineLayout layout{}; std::array<VkDescriptorSet, 4> sets{};
};
