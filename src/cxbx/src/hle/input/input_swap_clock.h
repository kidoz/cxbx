#ifndef CXBX_INPUT_SWAP_CLOCK_H
#define CXBX_INPUT_SWAP_CLOCK_H

#include <atomic>
#include <cstdint>

namespace HostInput
{
// The renderer publishes a count only. No graphics resources cross threads.
class InputSwapClock
{
  public:
    void Publish(std::uint32_t completed)
    {
        completed_.store(completed, std::memory_order_relaxed);
    }

    // Called under the input injection lock. A title can poll millions of
    // times during startup without advancing the controller sequence.
    std::uint32_t Position()
    {
        const auto now = completed_.load(std::memory_order_relaxed);
        if(!started_)
        {
            origin_ = now;
            started_ = true;
        }
        return now - origin_;
    }

    // Stable after Position() establishes the first port-zero read.
    std::uint32_t Origin() const
    {
        return origin_;
    }

  private:
    std::atomic<std::uint32_t> completed_{ 0 };
    std::uint32_t origin_ = 0;
    bool started_ = false;
};

inline InputSwapClock inputSwapClock;
} // namespace HostInput

#endif
