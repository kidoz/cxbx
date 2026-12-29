#pragma once

#include <volk.h>
#include <compare>
#include <map>
#include <memory>
#include <new>

namespace cxbx::d3d8::vulkan
{
struct PipelineKey
{
    VkPrimitiveTopology topology;
    unsigned int stride;
    unsigned int diffuseOffset;
    unsigned int texCoordOffset;
    VkBool32 blendEnable;
    unsigned int sourceBlend;
    unsigned int destinationBlend;
    unsigned int blendOp;
    unsigned int colorWriteMask;
    unsigned int cullMode;
    unsigned int texCoordSets;
    unsigned int fogOffset;
    unsigned int specularOffset;
    unsigned int spriteSizeOffset;
    unsigned int combiner;
    VkBool32 depthClamp = VK_FALSE;

    auto operator<=>(const PipelineKey&) const = default;
};

// Owned by one renderer device. Reserve a slot before creating the Vulkan
// object so a failed allocation cannot orphan a live pipeline.
class GraphicsPipelines
{
  public:
    template <class Factory>
    VkPipeline Get(const PipelineKey& key, Factory create)
    {
        try
        {
            auto [entry, added] = pipelines.try_emplace(key, VK_NULL_HANDLE);
            if(added)
            {
                entry->second = create();
                if(!entry->second)
                {
                    pipelines.erase(entry);
                    return VK_NULL_HANDLE;
                }
            }
            return entry->second;
        }
        catch(const std::bad_alloc&)
        {
            return VK_NULL_HANDLE;
        }
    }

    void Destroy(VkDevice device);

  private:
    std::map<PipelineKey, VkPipeline> pipelines;
};

struct DrawImages
{
    VkDescriptorImageInfo flat[4];
    VkDescriptorImageInfo cube[4];
    VkDescriptorImageInfo volume[4];

    // Render targets use GENERAL. Route cube and volume views exclusively
    // to the binding of the matching sampler type.
    void SetStage(unsigned stage, VkSampler sampler, VkImageView depth, VkImageView overrideView,
                  VkImageView view, bool isCube, bool isVolume, VkImageView dummy,
                  VkImageView dummyCube, VkImageView dummyVolume)
    {
        const auto target = depth ? depth : overrideView;
        const auto plain = view && !isCube && !isVolume ? view : dummy;
        constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        flat[stage] = { sampler, target ? target : plain, target ? VK_IMAGE_LAYOUT_GENERAL : sampled };
        cube[stage] = { sampler, isCube ? view : dummyCube, sampled };
        volume[stage] = { sampler, isVolume ? view : dummyVolume, sampled };
    }
};

class DrawDescriptors
{
  public:
    static constexpr unsigned Capacity = 1536;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;

    bool Create(VkDevice device);
    bool Full() const { return used >= Capacity; }
    bool Bind(VkDevice device, VkCommandBuffer commands, VkPipelineLayout pipeline,
              const DrawImages& images, const VkDescriptorBufferInfo& combiner, uint32_t offset);
    void ResetAfterFence() { used = 0; }
    void Destroy(VkDevice device);

  private:
    VkDescriptorPool pool = VK_NULL_HANDLE;
    // A set is immutable until its batch fence signals. The next batch
    // rewrites each reused slot before binding it, even for recycled views.
    std::unique_ptr<VkDescriptorSet[]> sets;
    unsigned used = 0;
    DrawImages lastImages{};
    VkDescriptorBufferInfo lastBuffer{};
};

// The caller detaches stage references and waits for submitted users first.
void DestroyImageStorage(VkDevice device, VkImageView view, VkImage image, VkDeviceMemory memory);
} // namespace cxbx::d3d8::vulkan
