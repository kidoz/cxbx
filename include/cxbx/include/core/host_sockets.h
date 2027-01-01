// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <optional>
#include <span>

namespace cxbx::net
{
enum class XNetVersion
{
    Xdk3911,
    Xdk4361,
    Xdk5849,
};

struct XNetConfig
{
    std::uint8_t flags = 0;
    std::uint8_t poolPages = 12;
    std::uint8_t receiveQueue = 8;
    std::uint8_t fragmentCount = 4;
    std::uint8_t fragmentSize256 = 8;
    std::uint8_t maxSockets = 64;
    std::uint8_t receiveKiB = 16;
    std::uint8_t sendKiB = 16;
    std::uint8_t keyLimit = 4;
    std::uint8_t associationLimit = 32;
    std::uint8_t qosWords = 64;
};

constexpr std::size_t XNetParameterSize(XNetVersion version)
{
    return version == XNetVersion::Xdk3911 ? 11 : 12;
}

std::optional<XNetConfig> DecodeXNetConfig(XNetVersion version, std::span<const std::uint8_t> bytes);
void Configure(const XNetConfig& config);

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
int SendTo(Socket handle, const char* data, int length, int flags,
           const void* address, int addressSize);
int ReceiveFrom(Socket handle, char* data, int length, int flags,
                void* address, int* addressSize);
int Listen(Socket handle, int backlog);
int Control(Socket handle, std::uint32_t command, IoValue* value);
int BufferSize(Socket handle, bool receive);
int SetBufferSize(Socket handle, bool receive, int bytes);
int Close(Socket handle);
} // namespace cxbx::net
