// SPDX-License-Identifier: MIT
#include "core/d3d_diagnostics.h"
#include "core/framebuffer_bitmap.h"
#include "core/profile_clock.h"
#include "launch_files.h"

#include <array>
#include <cstdio>
#include <fstream>

namespace
{
using namespace cxbx::d3d;
constexpr auto info = DescribePushBuffer(0x401000, 4096, 0x100000004ull);
static_assert(info.limit == 0x402000 && info.written == 0x100000004ull && offsetof(PushBufferInfo, written) == 24);

bool CheckCounters()
{
    DebugGlobals globals;
    constexpr std::uint32_t base = 0x10000;
    std::array<std::uint8_t, 22> accessor{ 0xb8, 0, 0x10, 1, 0, 0xc3 };
    std::fill_n(accessor.begin() + 6, 10, 0xcc);
    accessor[16] = 0x55;
    accessor[17] = 0x8b;
    accessor[18] = 0xec;
    globals.Scan(accessor, base, DebugGlobals::StatisticsSize + 0xfff);
    if(globals.Statistics())
    {
        return false;
    }
    globals.Scan(accessor, base, 0x40000);
    if(globals.Statistics() != base + 0x1000)
    {
        return false;
    }
    accessor[2] = 0x20;
    accessor[16] = 0xb8;
    accessor[21] = 0xc3;
    globals.Scan(accessor, base, 0x40000);
    std::array<std::uint8_t, 22> step{ 0xf6, 5, 0xfc, 0xff, 4, 0, 1, 0x74, 0, 0xf6, 0x86, 0xd8, 8, 0, 0, 0xc0 };
    globals.Scan(step, base, 0x40000);
    if(globals.Statistics() != base + 0x2000 || globals.singleStep != 0x4fffc)
    {
        return false;
    }
    PerformanceState state;
    if(state.SetMarker(42) || state.SetMarker(9) != 42 || state.BeginEvent() || state.BeginEvent() != 1 || state.EndEvent() != 1)
    {
        return false;
    }
    state.pushBytes = 12;
    state.Reset();
    return !state.pushBytes && !state.depth && !state.EndEvent() && state.marker == 9;
}

bool CheckBitmap()
{
    using namespace cxbx::display;
    const auto dir = cxbx::frontend::CreateLaunchDirectory(std::filesystem::temp_directory_path(), 75);
    const auto file = dir / "test image.bmp";
    const std::array<std::uint8_t, 12> pixels{ 1, 2, 3, 4, 0, 0, 5, 6, 7, 8, 0, 0 };
    const auto row = [&](unsigned i)
    { return std::span(pixels).subspan(i * 6, 4); };
    bool ok = WriteBitmapRows(file, 1, 2, RowOrder::TopDown, row, true);
    {
        std::ifstream input(file, std::ios::binary);
        std::array<std::uint8_t, 62> data{};
        ok = ok && input.read(reinterpret_cast<char*>(data.data()), data.size()) &&
             data[2] == 62 && data[22] == 254 && data[34] == 8 && data[54] == 1 && data[61] == 8;
    }
    ok = ok && WriteBitmapRows(file, 1, 2, RowOrder::BottomUp, row, false);
    {
        std::ifstream input(file, std::ios::binary);
        std::array<std::uint8_t, 62> data{};
        ok = ok && input.read(reinterpret_cast<char*>(data.data()), data.size()) &&
             data[22] == 2 && !data[34] && data[54] == 5 && data[61] == 4;
    }
    ok = ok && !WriteBitmapRows(file, 2, 1, RowOrder::TopDown, row, true) &&
         !WriteBitmapRows(file, UINT32_MAX, 2, RowOrder::TopDown, row, true);
    // A guarded guest read can fail after earlier rows succeeded.
    ok = ok && !WriteBitmapRows(file, 1, 2, RowOrder::TopDown, [&](unsigned i)
                                { return i == 0 ? row(i) : row(i).first(0); }, false);
    std::filesystem::remove(file);
    std::filesystem::remove(dir);
    return ok;
}
} // namespace

int main()
{
    const auto start = cxbx::ProfileNow();
    if(!CheckCounters() || !CheckBitmap() || cxbx::ProfileNow() < start)
    {
        std::fputs("D3D diagnostics contract failed\n", stderr);
        return 1;
    }
    return 0;
}
