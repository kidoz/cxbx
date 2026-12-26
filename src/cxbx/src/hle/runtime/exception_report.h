// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace cxbx::runtime
{
// A fault while walking the current stack must not recursively dump that
// stack. Other threads may report independent faults at the same time.
class ExceptionReport
{
  public:
    ExceptionReport(std::uint32_t code, std::uint32_t eip) : nested(active)
    {
        if(nested)
            return;
        active = true;
        if(lastCode != code || lastEip != eip)
        {
            lastCode = code;
            lastEip = eip;
            count = 0;
        }
        ++count;
    }

    ExceptionReport(const ExceptionReport&) = delete;
    ExceptionReport& operator=(const ExceptionReport&) = delete;

    ~ExceptionReport()
    {
        if(!nested)
            active = false;
    }

    [[nodiscard]] bool Nested() const { return nested; }
    [[nodiscard]] bool Suppressed() const { return nested || count > 3; }
    [[nodiscard]] std::uint32_t Count() const { return count; }

  private:
    // The handler must be usable without allocating or taking a lock.
    static inline constinit thread_local bool active = false;
    static inline constinit thread_local std::uint32_t lastCode = 0;
    static inline constinit thread_local std::uint32_t lastEip = 0;
    static inline constinit thread_local std::uint32_t count = 0;
    const bool nested;
};
} // namespace cxbx::runtime
