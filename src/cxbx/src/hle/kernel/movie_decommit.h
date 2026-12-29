// SPDX-License-Identifier: MIT
#pragma once

#include "guest_virtual_range.h"

namespace cxbx::kernel
{
// Dark Alliance II skips an XMV by decommitting the locked packet data
// and then its decoder workspace. The next DirectSoundDoWork still writes
// packet status into that workspace. Keep only this pair until the next
// virtual memory operation, before either address can be reused.
class MovieDecommit
{
  public:
    constexpr bool Hold(GuestVirtualRange range, std::uint32_t thread, GuestVirtualRange locked)
    {
        const auto data = packets_.size ? packets_ : range;
        if(!locked.size || locked.size > data.size || locked.base < data.base ||
           locked.base - data.base > data.size - locked.size || !range.base || !range.size ||
           CoverGuestPages(range.base, range.size).size != range.size)
        {
            return false;
        }
        if(!packets_.size)
        {
            packets_ = range;
            owner_ = thread;
            return true;
        }
        if(owner_ != thread || workspace_.size ||
           (range.base < packets_.base ? packets_.base - range.base < range.size
                                       : range.base - packets_.base < packets_.size))
        {
            return false;
        }
        workspace_ = range;
        return true;
    }

    constexpr void Drain(auto decommit)
    {
        if(packets_.size)
        {
            decommit(packets_);
            if(workspace_.size)
            {
                decommit(workspace_);
            }
            *this = {};
        }
    }

  private:
    GuestVirtualRange packets_{};
    GuestVirtualRange workspace_{};
    std::uint32_t owner_{};
};
} // namespace cxbx::kernel
