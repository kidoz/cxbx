#include "texture_copy.h"

namespace cxbx::d3d8::vulkan
{
void RecordTextureCopy(VkCommandBuffer commands, VkImage destination, VkExtent3D extent,
                       unsigned int layers, bool uploaded, VkBuffer staging,
                       VkDeviceSize offset, VkImage snapshotSource, unsigned int level)
{
    VkImageMemoryBarrier toDst = {};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = uploaded ? VK_ACCESS_SHADER_READ_BIT : 0;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                               : VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = destination;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.baseMipLevel = level;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = layers;
    vkCmdPipelineBarrier(commands,
                         uploaded ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                  : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toDst);
    if(!snapshotSource)
    {
        VkBufferImageCopy region = {};
        region.bufferOffset = offset;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = level;
        region.imageSubresource.layerCount = layers;
        region.imageExtent = extent;
        vkCmdCopyBufferToImage(commands, staging, destination,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    else
    {
        VkImageCopy region{};
        region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.srcSubresource.layerCount = 1;
        region.dstSubresource = region.srcSubresource;
        region.extent = extent;
        vkCmdCopyImage(commands, snapshotSource, VK_IMAGE_LAYOUT_GENERAL,
                       destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    VkImageMemoryBarrier toShader = toDst;
    toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // After a snapshot, also order the main image read before its next
    // clear or color attachment write. The source remains in GENERAL.
    VkPipelineStageFlags next = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if(snapshotSource)
    {
        next |= VkPipelineStageFlags{ VK_PIPELINE_STAGE_TRANSFER_BIT } |
                VkPipelineStageFlags{ VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
    }
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         next, 0, 0, nullptr,
                         0, nullptr, 1, &toShader);
}
} // namespace cxbx::d3d8::vulkan
