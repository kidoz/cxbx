// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_STAGING_BUFFER_H
#define CXBX_STAGING_BUFFER_H

#include <volk.h>

namespace cxbx::d3d8::vulkan
{
struct StagingBuffer
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize size = 0;

    void Release(VkDevice device)
    {
        if(mapped != nullptr)
        {
            vkUnmapMemory(device, memory);
            mapped = nullptr;
        }
        if(buffer != VK_NULL_HANDLE)
        {
            vkDestroyBuffer(device, buffer, nullptr);
            buffer = VK_NULL_HANDLE;
        }
        if(memory != VK_NULL_HANDLE)
        {
            vkFreeMemory(device, memory, nullptr);
            memory = VK_NULL_HANDLE;
        }
        size = 0;
    }

    using Allocate = bool (*)(VkDeviceMemory*, VkDeviceSize, unsigned int, VkMemoryPropertyFlags);

    // Call only after all users of the old buffer have completed. Speculative
    // growth must leave the existing mapping usable on a 32-bit host.
    bool Ensure(VkDevice device, Allocate allocate, VkBufferUsageFlags usage, VkDeviceSize needed)
    {
        if(size >= needed)
        {
            return true;
        }
        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = needed;
        bufferInfo.usage = usage;
        VkBuffer nextBuffer = VK_NULL_HANDLE;
        if(vkCreateBuffer(device, &bufferInfo, nullptr, &nextBuffer) != VK_SUCCESS)
        {
            return false;
        }
        VkMemoryRequirements requirements = {};
        vkGetBufferMemoryRequirements(device, nextBuffer, &requirements);
        VkDeviceMemory nextMemory = VK_NULL_HANDLE;
        if(!allocate(&nextMemory, requirements.size, requirements.memoryTypeBits,
                     VkMemoryPropertyFlags{ VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT } |
                         VkMemoryPropertyFlags{ VK_MEMORY_PROPERTY_HOST_COHERENT_BIT }))
        {
            vkDestroyBuffer(device, nextBuffer, nullptr);
            return false;
        }
        void* nextMapped = nullptr;
        if(vkBindBufferMemory(device, nextBuffer, nextMemory, 0) != VK_SUCCESS ||
           vkMapMemory(device, nextMemory, 0, needed, 0, &nextMapped) != VK_SUCCESS)
        {
            vkDestroyBuffer(device, nextBuffer, nullptr);
            vkFreeMemory(device, nextMemory, nullptr);
            return false;
        }
        Release(device);
        buffer = nextBuffer;
        memory = nextMemory;
        mapped = nextMapped;
        size = needed;
        return true;
    }
};
} // namespace cxbx::d3d8::vulkan

#endif
