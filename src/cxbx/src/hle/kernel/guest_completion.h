// SPDX-License-Identifier: MIT
#pragma once

#include "guest_file_transfer.h"
#include <cstdint>

namespace cxbx::kernel
{
constexpr std::uint32_t UnmappedError = 317;
constexpr std::uint32_t GuestDosError(std::uint32_t status)
{
    switch(status)
    {
        case 0: return 0;
        case 0x102: return 1460;
        case 0x103: return 997;
        case 0x80000005: return 234;
        case 0x8000001a: return 259;
        case 0xc0000008: return 6;
        case 0xc000000d: return 87;
        case 0xc0000011: return 38;
        case 0xc0000017: return 8;
        case 0xc0000022: return 5;
        case 0xc0000023: return 122;
        case 0xc0000034: return 2;
        case 0xc0000035: return 183;
        case 0xc000003a: return 3;
        case 0xc0000043: return 32;
        case 0xc00000bb: return 50;
        case 0xc0000185: return 1117;
        case 0xc0000120: return 995;
        default: return UnmappedError;
    }
}

// Publish the status before waking the waiter. Queue the APC last, after
// signaling succeeds, so it observes the completed request on either host.
template <class Publish, class Signal, class Queue>
std::uint32_t FinishFileIo(std::uint32_t status, std::uint32_t event, bool hasApc,
                           Publish publish, Signal signal, Queue queue)
{
    publish();
    if(const auto id = FileEvent(event))
    {
        if(const auto error = signal(id))
        {
            return error;
        }
    }
    if(hasApc)
    {
        queue();
    }
    return status;
}

struct IoCompletion
{
    std::uint32_t error;
    std::uint32_t bytes;
};

// Only error severity discards the transfer count. Warnings can carry data.
template <class Translate>
constexpr IoCompletion CompleteIo(std::uint32_t status, std::uint32_t information, Translate translate)
{
    if((status & 0xc0000000u) == 0xc0000000u)
    {
        return { translate(status), 0 };
    }
    return { 0, information };
}
} // namespace cxbx::kernel
