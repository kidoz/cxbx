// One producer per trace slot. Only the drainer formats compact diagnostics.
#ifndef CXBX_CORE_TRACE_MMIO_POLL_QUEUE_H
#define CXBX_CORE_TRACE_MMIO_POLL_QUEUE_H

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cinttypes>

namespace cxbx::trace
{

struct MmioComparison
{
    std::uint32_t eip;
    std::uint32_t address;
    std::uint32_t left;
    std::uint32_t right;

    bool operator==(const MmioComparison&) const = default;
};

class MmioPollQueue final
{
    struct Entry
    {
        MmioComparison key{};
        std::atomic<std::uint32_t> count{ 0 };
    };
    static constexpr std::uint32_t kCapacity = 64;
    std::array<Entry, kCapacity> m_Entries{};
    std::atomic<std::uint32_t> m_Head{ 0 };
    std::atomic<std::uint32_t> m_Tail{ 0 };
    std::uint32_t m_Reported = 0; // consumer only

  public:
    [[nodiscard]] bool Push(MmioComparison key) noexcept
    {
        const auto head = m_Head.load(std::memory_order_relaxed);
        const auto tail = m_Tail.load(std::memory_order_acquire);
        // The newest entry remains owned by the producer until a new
        // key is published. Only its atomic count changes in the meantime.
        if(head != tail)
        {
            auto& current = m_Entries[(head - 1) % kCapacity];
            const auto count = current.count.load(std::memory_order_relaxed);
            if(current.key == key && count != UINT32_MAX)
            {
                current.count.store(count + 1, std::memory_order_relaxed);
                return true;
            }
        }
        if(head - tail == kCapacity)
        {
            return false; // caller retains the original full-detail diagnostic
        }
        auto& next = m_Entries[head % kCapacity];
        next.key = key;
        next.count.store(1, std::memory_order_relaxed);
        m_Head.store(head + 1, std::memory_order_release);
        return true;
    }

    bool Drain(std::FILE* output, std::uint32_t tid, bool final) noexcept
    {
        const auto head = m_Head.load(std::memory_order_acquire);
        auto tail = m_Tail.load(std::memory_order_relaxed);
        bool wrote = false;
        while(tail != head)
        {
            const auto& entry = m_Entries[tail % kCapacity];
            const auto count = entry.count.load(std::memory_order_relaxed);
            if(count != m_Reported)
            {
                const auto& key = entry.key;
                std::fprintf(output, "Emu (0x%" PRIX32 "): MMIO poll eip=0x%08" PRIX32 " address=0x%08" PRIX32 " width=4 left=0x%08" PRIX32 " right=0x%08" PRIX32 " count=%" PRIu32 "\n",
                             tid, key.eip, key.address, key.left, key.right, count - m_Reported);
                wrote = true;
                m_Reported = count;
            }
            if(!final && tail + 1 == head)
            {
                break;
            }
            m_Reported = 0;
            ++tail;
        }
        m_Tail.store(tail, std::memory_order_release);
        return wrote;
    }
};

} // namespace cxbx::trace

#endif
