#pragma once

#include <utility>

namespace cxbx::d3d8
{
// Borrowed by a synchronous Swap. A submitted frame can spend the time
// before its presentation deadline doing GPU work. An early failure must
// still consume that deadline exactly once. The callback only waits on the
// host clock and must never call back into graphics or the guest.
class PresentPacing
{
  public:
    explicit PresentPacing(void (*wait)()) : wait_(wait) {}
    PresentPacing(const PresentPacing&) = delete;
    PresentPacing& operator=(const PresentPacing&) = delete;

    void Wait()
    {
        if(auto wait = std::exchange(wait_, nullptr))
            wait();
    }

  private:
    void (*wait_)();
};
} // namespace cxbx::d3d8
