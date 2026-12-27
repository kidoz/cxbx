// SPDX-License-Identifier: MIT
#pragma once

#include "core/trace.h"

namespace cxbx::kernel
{
using trace::SyncOp;
using trace::SyncStage;

// Callers enter and finish explicitly on host FS. An alertable native wait
// can reenter a guest wrapper before this operation has returned.
class SyncTrace
{
  public:
    SyncTrace(SyncOp op, const void* caller, std::uint32_t parameter = 0,
              std::uint32_t detail = 0) noexcept
    {
        if(enabled)
        {
            call = trace::RecordDetail(trace::Event::NtBegin, static_cast<std::uint32_t>(op),
                                       reinterpret_cast<std::uintptr_t>(caller), parameter, detail);
        }
    }

    void Operand(const void* handle, std::uint32_t resource) noexcept
    {
        if(enabled)
        {
            trace::RecordDetail(trace::Event::NtOperand, call, operands++,
                                reinterpret_cast<std::uintptr_t>(handle), resource);
        }
    }

    void End(SyncStage stage, std::uint32_t status) const noexcept
    {
        if(enabled)
        {
            trace::RecordDetail(trace::Event::NtEnd, call, static_cast<std::uint32_t>(stage),
                                status, operands);
        }
    }

    static void Change(SyncOp op, const void* caller, const void* object, std::uint32_t value) noexcept
    {
        if(trace::IsEnabled(trace::Channel::Sync))
        {
            trace::RecordDetail(trace::Event::KeChange, static_cast<std::uint32_t>(op),
                                reinterpret_cast<std::uintptr_t>(caller),
                                reinterpret_cast<std::uintptr_t>(object), value);
        }
    }

  private:
    bool enabled = trace::IsEnabled(trace::Channel::Sync);
    std::uint32_t call = 0;
    std::uint32_t operands = 0;
};
} // namespace cxbx::kernel
