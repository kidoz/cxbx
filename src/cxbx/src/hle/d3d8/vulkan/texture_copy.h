#pragma once

#include <volk.h>

namespace cxbx::d3d8::vulkan
{
// Source is either a staging range or the current main image in GENERAL.
// The caller owns both images and keeps them alive through submission.
void RecordTextureCopy(VkCommandBuffer commands, VkImage destination, VkExtent3D extent,
                       unsigned int layers, bool uploaded, VkBuffer staging,
                       VkDeviceSize offset, VkImage snapshotSource, unsigned int level = 0);
} // namespace cxbx::d3d8::vulkan
