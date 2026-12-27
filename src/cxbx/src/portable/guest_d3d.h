// SPDX-License-Identifier: MIT
#pragma once
#include "guest_cpu.h"
#include "core/d3d_diagnostics.h"
#include <array>
#include <map>
#include <span>

namespace cxbx::portable
{
class GuestMemory;
struct GuestImage;

// Patches and guest handles belong to one boot, including warm restarts.
class GuestD3d : private GuestCpu
{
  public:
    GuestD3d(uc_engine* engine, GuestMemory& ram, const GuestImage& image);
    bool Dispatch(Word address);

  private:
    enum class Method;
    struct Entry
    {
        Method method;
        Word address;
        const char* name;
        Word operand;
    };
    GuestMemory& memory;
    std::map<Word, Entry> entries;
    using Tile = std::array<Word, 6>;
    std::array<Tile, 8> tiles{};
    Word deviceGlobal{}, ring{}, boundShader{};
    std::map<Word, bool> shaders;
    bool instrumented{};
    d3d::DebugGlobals globals;
    d3d::PerformanceState performance;
    Word frame{}, push{}, width{}, height{};
    Word Instrumented(Method method, Word stack);
    void ReleaseShader(Word handle);
};
} // namespace cxbx::portable
