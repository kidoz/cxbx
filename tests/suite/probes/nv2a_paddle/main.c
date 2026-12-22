// SPDX-License-Identifier: MIT
// Replay a short paddle rally. Sample guest pixels before and after the
// bounce so a stalled draw or a stale back buffer cannot pass on the score.
#include "xtest.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <hal/video.h>
#include <xboxkrnl/xboxkrnl.h>
#include <pbkit/pbkit.h>
#include <pbkit/nv_regs.h>

enum
{
    Width = 640,
    Height = 480,
    BallRadius = 8,
    PaddleTop = 372,
    PaddleHalf = 48
};
static const uint32_t Ball = 0xFFFFAA22u;
static const uint32_t Paddle = 0xFF22CCFFu;

typedef struct
{
    float x, y, z, w;
    uint32_t color;
} Vertex;

static void rectangle(Vertex* v, int left, int top, int right, int bottom, uint32_t color)
{
    // Clip coordinates with W=2. The viewport must invert Y exactly once.
    const float x0 = (left - 320) / 160.0f;
    const float x1 = (right - 320) / 160.0f;
    const float y0 = (240 - top) / 120.0f;
    const float y1 = (240 - bottom) / 120.0f;
    v[0] = (Vertex){ x0, y0, 0, 2, color };
    v[1] = (Vertex){ x1, y0, 0, 2, color };
    v[2] = (Vertex){ x1, y1, 0, 2, color };
    v[3] = (Vertex){ x0, y1, 0, 2, color };
}

static int draw(uint32_t* surface, uint32_t pitch, const Vertex* vertices)
{
    const uint32_t stride = sizeof(Vertex) << 8;
    const uint32_t address = (uint32_t)(uintptr_t)vertices;
    uint32_t* p = pb_begin();
    p = pb_push1(p, NV097_SET_SURFACE_CLIP_HORIZONTAL, Width << 16);
    p = pb_push1(p, NV097_SET_SURFACE_CLIP_VERTICAL, Height << 16);
    p = pb_push1(p, NV097_SET_SURFACE_PITCH, pitch);
    p = pb_push1(p, NV097_SET_SURFACE_COLOR_OFFSET, (uint32_t)(uintptr_t)surface);
    p = pb_push1(p, NV097_SET_TRANSFORM_EXECUTION_MODE, NV097_SET_TRANSFORM_EXECUTION_MODE_MODE_FIXED);
    for(unsigned i = 0; i < 16; ++i)
    {
        p = pb_push1f(p, NV097_SET_COMPOSITE_MATRIX + 4 * i, i % 5 == 0 ? 1.0f : 0.0f);
    }
    p = pb_push4f(p, NV097_SET_VIEWPORT_OFFSET, 320, 240, 0, 0);
    p = pb_push4f(p, NV097_SET_VIEWPORT_SCALE, 320, -240, 1, 1);
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_OFFSET, address);
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_FORMAT,
                 stride | (4u << 4) | NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F);
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_OFFSET + 3 * 4, address + offsetof(Vertex, color));
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_FORMAT + 3 * 4,
                 stride | (4u << 4) | NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_UB_D3D);
    p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_QUADS);
    p = pb_push1(p, NV097_DRAW_ARRAYS, (8u - 1u) << 24);
    p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_END);
    pb_end(p);
    const DWORD start = GetTickCount();
    while(pb_busy())
    {
        if(GetTickCount() - start > 1000)
        {
            return 0;
        }
    }
    return 1;
}

static void rally(uint32_t* surface, uint32_t pitch, Vertex* vertices)
{
    const unsigned stride = pitch / sizeof(uint32_t);
    const int moves[] = { 0, 64, 64, 0 };
    int paddle = 256, x = 320, y = 300, dy = 32;
    for(unsigned tick = 0; tick < sizeof(moves) / sizeof(moves[0]); ++tick)
    {
        paddle += moves[tick];
        if(y + BallRadius == PaddleTop && abs(x - paddle) <= PaddleHalf)
        {
            dy = -dy;
        }
        memset(surface, 0, Height * pitch);
        rectangle(vertices, paddle - PaddleHalf, PaddleTop, paddle + PaddleHalf, PaddleTop + 16,
                  Paddle);
        rectangle(vertices + 4, x - BallRadius, y - BallRadius, x + BallRadius, y + BallRadius,
                  Ball);
        if(!draw(surface, pitch, vertices))
        {
            xt_check("nv2a_paddle.draw", 0, "busy at tick %u", tick);
            return;
        }
        if(tick == 0)
        {
            xt_check_u32("nv2a_paddle.serve", Ball, surface[300 * stride + 320] | 0xFF000000u);
        }
        if(tick == 2)
        {
            xt_check_u32("nv2a_paddle.contact", Ball, surface[364 * stride + 384] | 0xFF000000u);
            xt_check_u32("nv2a_paddle.moved", Paddle, surface[380 * stride + 384] | 0xFF000000u);
        }
        x += 32;
        y += dy;
    }
    xt_check_u32("nv2a_paddle.return", Ball, surface[332 * stride + 416] | 0xFF000000u);
    xt_check_u32("nv2a_paddle.cleared", 0, surface[364 * stride + 384] & 0x00FFFFFFu);
}

int main(void)
{
    xt_begin("v1", "nv2a_paddle");
    XVideoSetMode(Width, Height, 32, REFRESH_DEFAULT);
    if(!xt_check_bool("nv2a_paddle.init", 1, pb_init() == 0))
    {
        return xt_end();
    }
    uint32_t* surface = (uint32_t*)pb_back_buffer();
    const uint32_t pitch = pb_back_buffer_pitch();
    const int valid = surface && pitch >= Width * 4 && pitch <= 65535 &&
                      pitch % 4 == 0 && pb_back_buffer_height() >= Height;
    if(!xt_check_bool("nv2a_paddle.surface", 1, valid))
    {
        pb_kill();
        return xt_end();
    }
    Vertex* vertices = MmAllocateContiguousMemoryEx(8 * sizeof(Vertex), 0, 0x3ffb000, 0,
                                                    PAGE_READWRITE | PAGE_WRITECOMBINE);
    if(xt_check_bool("nv2a_paddle.vertices", 1, vertices != NULL))
    {
        rally(surface, pitch, vertices);
    }
    pb_kill();
    if(vertices)
    {
        MmFreeContiguousMemory(vertices);
    }
    return xt_end();
}
