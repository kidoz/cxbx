#include "draw_resources.h"
#include <cstdio>

namespace cxbx::d3d8::vulkan
{
void GraphicsPipelines::Destroy(VkDevice device)
{
    for(const auto& [key, pipeline] : pipelines)
    {
        vkDestroyPipeline(device, pipeline, nullptr);
    }
    pipelines.clear();
}

void DestroyImageStorage(VkDevice device, VkImageView view, VkImage image, VkDeviceMemory memory)
{
    if(view)
    {
        vkDestroyImageView(device, view, nullptr);
    }
    if(image)
    {
        vkDestroyImage(device, image, nullptr);
    }
    if(memory)
    {
        vkFreeMemory(device, memory, nullptr);
    }
}

namespace
{
// Fragment shader bindings 0, 2 and 3 each consume four samplers. Binding
// 1 is the dynamic buffer containing the draw's combiner state.
constexpr VkDescriptorSetLayoutBinding bindings[] = {
    { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
    { 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
    { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
    { 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
};
} // namespace

bool DrawDescriptors::Create(VkDevice device)
{
    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = std::size(bindings);
    info.pBindings = bindings;
    if(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout) != VK_SUCCESS)
    {
        return false;
    }
    const VkDescriptorPoolSize sizes[] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 12 * Capacity },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, Capacity },
    };
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = Capacity;
    poolInfo.poolSizeCount = std::size(sizes);
    poolInfo.pPoolSizes = sizes;
    return vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool) == VK_SUCCESS;
}

bool DrawDescriptors::Bind(VkDevice device, VkCommandBuffer commands, VkPipelineLayout pipeline,
                           const DrawImages& images, const VkDescriptorBufferInfo& combiner, uint32_t offset)
{
    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if(vkAllocateDescriptorSets(device, &alloc, &set) != VK_SUCCESS)
    {
        std::printf("VULKAN| descriptor set allocation failed\n");
        return false;
    }
    ++used;
    VkWriteDescriptorSet writes[std::size(bindings)]{};
    for(const auto& binding : bindings)
    {
        auto& write = writes[binding.binding];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set;
        write.dstBinding = binding.binding;
        write.descriptorCount = binding.descriptorCount;
        write.descriptorType = binding.descriptorType;
    }
    writes[0].pImageInfo = images.flat;
    writes[1].pBufferInfo = &combiner;
    writes[2].pImageInfo = images.cube;
    writes[3].pImageInfo = images.volume;
    vkUpdateDescriptorSets(device, std::size(writes), writes, 0, nullptr);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeline, 0, 1, &set, 1, &offset);
    return true;
}

bool DrawDescriptors::ResetAfterFence(VkDevice device)
{
    if(vkResetDescriptorPool(device, pool, 0) != VK_SUCCESS)
    {
        return false;
    }
    used = 0;
    return true;
}

void DrawDescriptors::Destroy(VkDevice device)
{
    if(pool)
    {
        vkDestroyDescriptorPool(device, pool, nullptr);
    }
    if(layout)
    {
        vkDestroyDescriptorSetLayout(device, layout, nullptr);
    }
    *this = {};
}
} // namespace cxbx::d3d8::vulkan
