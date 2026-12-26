// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace cxbx::net
{
// Xbox uses the 32-bit Winsock layout even on a 64-bit host.
struct StartupData
{
    std::uint16_t version;
    std::uint16_t highest;
    char description[257];
    char status[129];
    std::uint16_t maxSockets;
    std::uint16_t maxDatagram;
    std::uint32_t vendor;
};
static_assert(sizeof(StartupData) == 400);
// Only the x86 runtime passes this native handle back to the guest.
using Socket = std::uintptr_t;
constexpr Socket Invalid = UINTPTR_MAX;
#ifdef _WIN32
using IoValue = unsigned long;
#else
using IoValue = std::uint32_t;
#endif
static_assert(sizeof(IoValue) == 4);
constexpr std::uint32_t NonBlocking = 0x8004667e;
constexpr std::uint32_t Available = 0x4004667f;

int Startup(std::uint16_t requested, StartupData& data);
void Cleanup();
Socket Open(int family, int type, int protocol);
int Bind(Socket handle, const void* address, int size);
int Listen(Socket handle, int backlog);
int Control(Socket handle, std::uint32_t command, IoValue* value);
int Close(Socket handle);
} // namespace cxbx::net
