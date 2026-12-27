// SPDX-License-Identifier: MIT
#pragma once
#include "mapped_range.h"

inline constexpr auto EmuStatusAccessViolation = static_cast<std::int32_t>(0xc0000005u);
inline constexpr auto EmuStatusInsufficientResources = static_cast<std::int32_t>(0xc000009au);

// These functions operate on native mappings in the current emulator process.
// Translated guest addresses must be resolved by their owning memory adapter.
// A query never pins a mapping. The caller owns its lifetime during direct access.
[[nodiscard]] bool EmuIsWritableMemoryRange(const void* address, std::size_t size) noexcept;
[[nodiscard]] bool EmuIsReadableMemoryRange(const void* address, std::size_t size) noexcept;
[[nodiscard]] std::size_t EmuReadablePrefix(const void* address, std::size_t size) noexcept;
[[nodiscard]] std::size_t EmuReadableRegionSize(const void* address) noexcept;
// Discard destination contents on failure, including a partial native read.
[[nodiscard]] bool EmuReadMemory(const void* source, void* destination, std::size_t size) noexcept;
[[nodiscard]] bool EmuReadMemoryRows(const void* source, std::size_t sourcePitch, void* destination,
                                     std::size_t destinationPitch, std::size_t rows, std::size_t rowBytes) noexcept;
