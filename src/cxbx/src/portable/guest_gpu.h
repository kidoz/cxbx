// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"
#include "hw/nv2a_device_state.h"
#include "hw/nv2a_software.h"
#include "hw/nv2a_pgraph_semaphore_state.h"

#include <array>
#include <cstdlib>
#include <chrono>
#include <vector>

namespace cxbx::portable
{
class GuestMemory;
// A guest owns its register file, DMA engine and RAMIN for one boot.
class GuestGpu : public GuestCpu
{
  public:
    GuestGpu(uc_engine* engine, GuestMemory& ram);
    ~GuestGpu();
    GuestGpu(const GuestGpu&) = delete;
    GuestGpu& operator=(const GuestGpu&) = delete;
    std::optional<Word> scanout;
    bool submitted{};
    void SubmitKelvin(Word method, Word value) { renderer.Method(method, value); }
    bool Tick(std::chrono::steady_clock::time_point now);

  private:
    GuestMemory& memory;
    bool trace = std::getenv("CXBX_PORTABLE_TRACE") != nullptr;
    Word traceCount{};
    nv2a::DeviceState device;
    nv2a::SoftwareRenderer renderer;
    nv2a::ImageBlitState blit;
    std::span<std::uint8_t> Map(Word instance, Word offset) const;
    nv2a::PgraphSemaphoreState semaphore;
    nv2a::PgraphReportState reports;
    std::array<Word, 8> classes{};
    std::vector<Word> registers;
    std::chrono::steady_clock::time_point vblank = std::chrono::steady_clock::now();
    Word& Reg32(Word offset) { return registers[offset / 4]; }
    Word Pending();
    void Store(Word offset, Word value, Word mask);
    void Push();
    void Method(Word channel, Word method, Word data);
    void DmaWrite(Word instance, Word offset, const void* source, Word size);
};
} // namespace cxbx::portable
