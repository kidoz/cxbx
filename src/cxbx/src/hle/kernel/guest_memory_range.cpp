// SPDX-License-Identifier: MIT
#include "guest_memory_range.h"
#include "host_pages.h"

using namespace cxbx::kernel;

bool EmuIsWritableMemoryRange(const void* address, std::size_t size) noexcept
{
    return IsMappedRange(reinterpret_cast<std::uintptr_t>(address), size,
                         MemoryAccess::Write, host::QueryRegion);
}

bool EmuIsReadableMemoryRange(const void* address, std::size_t size) noexcept
{
    return size && EmuReadablePrefix(address, size) == size;
}

std::size_t EmuReadablePrefix(const void* address, std::size_t size) noexcept
{
    return MappedPrefix(reinterpret_cast<std::uintptr_t>(address), size,
                        MemoryAccess::Read, host::QueryRegion);
}

std::size_t EmuReadableRegionSize(const void* address) noexcept
{
    const auto start = reinterpret_cast<std::uintptr_t>(address);
    const auto region = host::QueryRegion(start);
    return region.readable ? region.Remaining(start) : 0;
}

bool EmuReadMemory(const void* source, void* destination, std::size_t size) noexcept
{
    return source && destination && size &&
           size <= UINTPTR_MAX - reinterpret_cast<std::uintptr_t>(source) &&
           size <= UINTPTR_MAX - reinterpret_cast<std::uintptr_t>(destination) &&
           host::ReadBytes(source, destination, size);
}

bool EmuReadMemoryRows(const void* source, std::size_t sourcePitch, void* destination,
                       std::size_t destinationPitch, std::size_t rows, std::size_t rowBytes) noexcept
{
    const auto fits = [=](const void* base, std::size_t pitch)
    {
        const auto room = UINTPTR_MAX - reinterpret_cast<std::uintptr_t>(base);
        return base && pitch >= rowBytes && room >= rowBytes && rows - 1 <= (room - rowBytes) / pitch;
    };
    if(!rows || !rowBytes || !fits(source, sourcePitch) || !fits(destination, destinationPitch))
    {
        return false;
    }
    if(rowBytes == sourcePitch && rowBytes == destinationPitch)
    {
        return EmuReadMemory(source, destination, rows * rowBytes);
    }
    for(std::size_t row = 0; row < rows; ++row)
    {
        if(!EmuReadMemory(static_cast<const std::byte*>(source) + row * sourcePitch,
                          static_cast<std::byte*>(destination) + row * destinationPitch, rowBytes))
        {
            return false;
        }
    }
    return true;
}
