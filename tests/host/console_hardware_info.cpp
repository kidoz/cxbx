// Host coverage for what the kernel reports about the console through
// XboxHardwareInfo: the rule the retail kernel applies to the facts it reads,
// the values the retail flash images produce, and the default console against
// the PCI model it names.
#include "hw/console_hardware_info.h"
#include "hw/pci_config_space.h"

#include <cstdint>
#include <cstdio>

namespace
{

using cxbx::hw::HardwareFacts;
using cxbx::hw::HardwareInfo;
using cxbx::hw::HardwareInfoOf;
namespace flags = cxbx::hw::hardware_flags;

// Facts that set no flag beyond the kernel's own.
constexpr HardwareFacts QuietFacts{ 0u, 0u, 0u, 0x02000000u, 0x5Au, 0xC1u };

bool ExpectFlags(const HardwareFacts& facts, std::uint32_t expected,
                 const char* message) noexcept
{
    const std::uint32_t actual = HardwareInfoOf(facts).Flags;
    if(actual == expected)
    {
        return true;
    }

    std::fprintf(stderr, "%s: expected flags 0x%08X, got 0x%08X\n", message,
                 expected, actual);
    return false;
}

bool ExpectEqual(std::uint32_t actual, std::uint32_t expected,
                 const char* message) noexcept
{
    if(actual == expected)
    {
        return true;
    }

    std::fprintf(stderr, "%s: expected 0x%08X, got 0x%08X\n", message,
                 expected, actual);
    return false;
}

// The kernel's file flags are the start of the result, and the two revision
// bytes are stored whatever the flags are.
bool TestStartAndRevisions() noexcept
{
    bool ok = true;

    for(const std::uint32_t kernelFlags : { 0u, flags::KernelFile200,
                                            flags::KernelFile200 | flags::DevkitKernel,
                                            flags::Arcade })
    {
        HardwareFacts facts = QuietFacts;
        facts.KernelFileFlags = kernelFlags;
        const HardwareInfo info = HardwareInfoOf(facts);
        ok &= ExpectEqual(info.Flags, kernelFlags, "file flags survive untouched");
        ok &= ExpectEqual(info.GpuRevision, facts.GpuId, "GPU revision is the NV2A byte");
        ok &= ExpectEqual(info.McpRevision, facts.McpRevision, "MCP revision is the PCI byte");
        ok &= ExpectEqual(info.Reserved[0], 0u, "reserved byte 0 is clear");
        ok &= ExpectEqual(info.Reserved[1], 0u, "reserved byte 1 is clear");
    }

    // The flag tests set the revision bytes so that they add nothing.
    return ok;
}

bool TestLoaderByte() noexcept
{
    bool ok = true;

    // Below 80h, port 80CEh bit 5 decides.
    for(const std::uint32_t loaderByte : { 0u, 0x10u, 0x60u, 0x7Fu })
    {
        HardwareFacts facts = QuietFacts;
        facts.FlashHeader = loaderByte;
        ok &= ExpectFlags(facts, 0u, "loader byte below 80h, port bit clear");

        facts.Port80Ce = 0x20u;
        ok &= ExpectFlags(facts, flags::Port80CeBit5, "loader byte below 80h, port bit 5 set");

        facts.Port80Ce = 0xDFu;
        ok &= ExpectFlags(facts, 0u, "loader byte below 80h, every port bit but 5");
    }

    // 80h and later: flag 10h, flag 400h only for 90h, and the port is not read.
    for(const std::uint32_t loaderByte : { 0x80u, 0x81u, 0x8Fu, 0x91u, 0xA0u, 0xFFu })
    {
        HardwareFacts facts = QuietFacts;
        facts.FlashHeader = loaderByte;
        facts.Port80Ce = 0x20u;
        ok &= ExpectFlags(facts, flags::LoaderByteAtLeast80, "loader byte 80h or later, but not 90h");
    }

    HardwareFacts facts = QuietFacts;
    facts.FlashHeader = 0x90u;
    facts.Port80Ce = 0x20u;
    ok &= ExpectFlags(facts, flags::LoaderByteAtLeast80 | flags::LoaderByte90,
                      "loader byte 90h");

    // Only the low byte of the dword is the loader byte; 90h in byte 1 adds nothing.
    facts.FlashHeader = 0xFFFF9070u;
    ok &= ExpectFlags(facts, flags::Port80CeBit5, "only the low byte is the loader byte");

    facts.FlashHeader = 0x12345690u;
    ok &= ExpectFlags(facts, flags::LoaderByteAtLeast80 | flags::LoaderByte90,
                      "90h with any bytes above it");

    return ok;
}

bool TestFramebufferRegister() noexcept
{
    bool ok = true;

    for(const std::uint32_t registerValue : { 0u, 0x00FFFFFFu, 0x01FFFFFFu, 0xF9FFFFFFu })
    {
        HardwareFacts facts = QuietFacts;
        facts.FramebufferBoot = registerValue;
        ok &= ExpectFlags(facts, flags::FramebufferConfig0,
                          "NV2A 101000h with bits 26:25 clear");
    }

    for(const std::uint32_t registerValue : { 0x02000000u, 0x04000000u, 0x06000000u,
                                              0x02000001u, 0x86000000u })
    {
        HardwareFacts facts = QuietFacts;
        facts.FramebufferBoot = registerValue;
        ok &= ExpectFlags(facts, 0u, "NV2A 101000h with a bit among 26:25 set");
    }

    return ok;
}

bool TestMcpRevision() noexcept
{
    bool ok = true;

    for(const std::uint8_t revision : { std::uint8_t{ 0x00u }, std::uint8_t{ 0xB2u },
                                        std::uint8_t{ 0xB3u } })
    {
        HardwareFacts facts = QuietFacts;
        facts.McpRevision = revision;
        ok &= ExpectFlags(facts, flags::InternalUsbHub, "MCP revision B3h or lower");
    }

    for(const std::uint8_t revision : { std::uint8_t{ 0xB4u }, std::uint8_t{ 0xD1u },
                                        std::uint8_t{ 0xFFu } })
    {
        HardwareFacts facts = QuietFacts;
        facts.McpRevision = revision;
        ok &= ExpectFlags(facts, 0u, "MCP revision above B3h");
    }

    return ok;
}

// The flags independent rules add are added together.
bool TestCombination() noexcept
{
    bool ok = true;

    HardwareFacts facts{};
    facts.KernelFileFlags = flags::KernelFile200 | flags::DevkitKernel;
    facts.FlashHeader = 0x16CE0090u;
    facts.FramebufferBoot = 0x02000000u;
    facts.McpRevision = 0xB3u;
    ok &= ExpectFlags(facts,
                      flags::KernelFile200 | flags::DevkitKernel |
                          flags::LoaderByteAtLeast80 | flags::LoaderByte90 |
                          flags::InternalUsbHub,
                      "every branch taken once");

    return ok;
}

// The dword the kernel reads in each retail flash image, at the top-bank
// offset 78h, with port 80CEh taken as clear and NV2A register 101000h at
// zero, as for the default console. The word above the loader byte is the
// kernel build where the image carries one.
bool TestRetailFlashImages() noexcept
{
    bool ok = true;

    struct FlashImage
    {
        const char* name;
        std::uint32_t header;
        std::uint32_t expectedFlags;
    };
    constexpr FlashImage images[] = {
        { "5838", 0x16CE0090u, flags::KernelFile200 | flags::LoaderByteAtLeast80 | flags::FramebufferConfig0 | flags::LoaderByte90 },
        { "5101", 0x13ED0080u, flags::KernelFile200 | flags::LoaderByteAtLeast80 | flags::FramebufferConfig0 },
        { "4817", 0x12D10070u, flags::KernelFile200 | flags::FramebufferConfig0 },
        { "4034", 0x00000060u, flags::KernelFile200 | flags::FramebufferConfig0 },
        { "3944", 0x00000060u, flags::KernelFile200 | flags::FramebufferConfig0 },
    };

    for(const FlashImage& image : images)
    {
        HardwareFacts facts = QuietFacts;
        facts.KernelFileFlags = flags::KernelFile200;
        facts.FlashHeader = image.header;
        facts.FramebufferBoot = 0u;
        ok &= ExpectFlags(facts, image.expectedFlags, image.name);
    }

    // The debug kernel's file flags differ from retail by one bit.
    HardwareFacts debugFacts = QuietFacts;
    debugFacts.KernelFileFlags = flags::KernelFile200 | flags::DevkitKernel;
    debugFacts.FlashHeader = 0x16CE0090u;
    debugFacts.FramebufferBoot = 0u;
    ok &= ExpectFlags(debugFacts,
                      flags::KernelFile200 | flags::DevkitKernel |
                          flags::LoaderByteAtLeast80 | flags::LoaderByte90 |
                          flags::FramebufferConfig0,
                      "debug kernel file flags");

    return ok;
}

// The default console is the 5838 console, and its MCP revision is the one
// the PCI model answers with for bus 0, device 1, function 0.
bool TestDefaultConsole() noexcept
{
    bool ok = true;

    const HardwareInfo info = cxbx::hw::DefaultHardwareInfo();
    ok &= ExpectEqual(info.Flags,
                      flags::KernelFile200 | flags::LoaderByteAtLeast80 |
                          flags::FramebufferConfig0 | flags::LoaderByte90,
                      "default flags");
    ok &= ExpectEqual(info.GpuRevision, 0xA1u, "default GPU revision");
    ok &= ExpectEqual(info.Reserved[0], 0u, "default reserved byte 0");
    ok &= ExpectEqual(info.Reserved[1], 0u, "default reserved byte 1");

    cxbx::pci::ConfigSpaceBus bus;
    const std::uint32_t revision = bus.Read(cxbx::pci::ConfigAddress{ 0u, 1u, 0u }, 0x08u, 1u) & 0xFFu;
    ok &= ExpectEqual(info.McpRevision, revision, "default MCP revision equals the PCI model");
    ok &= ExpectEqual(revision, 0xD1u, "PCI model revision of bus 0 device 1");

    return ok;
}

} // namespace

int main()
{
    bool ok = true;

    ok &= TestStartAndRevisions();
    ok &= TestLoaderByte();
    ok &= TestFramebufferRegister();
    ok &= TestMcpRevision();
    ok &= TestCombination();
    ok &= TestRetailFlashImages();
    ok &= TestDefaultConsole();

    if(!ok)
    {
        std::fprintf(stderr, "host-console-hardware-info: FAILED\n");
        return 1;
    }

    std::printf("host-console-hardware-info: all checks passed\n");
    return 0;
}
