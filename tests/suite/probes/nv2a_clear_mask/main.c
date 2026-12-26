// SPDX-License-Identifier: MIT
// An explicit color clear must work even when fragment color writes are disabled.
#include "xtest.h"
#include <windows.h>
#include <hal/video.h>
#include <pbkit/pbkit.h>
#include <pbkit/nv_regs.h>

int main(void)
{
    xt_begin("v1", "nv2a_clear_mask");
    XVideoSetMode(640, 480, 32, REFRESH_DEFAULT);
    int status = pb_init();
    xt_check_bool("clear.init", 1, status == 0);
    if(status != 0)
    {
        return xt_end();
    }
    uint32_t* fb = (uint32_t*)XVideoGetFB();
    uint32_t pitch = pb_back_buffer_pitch();
    xt_check_bool("clear.surface", 1, fb != NULL && pitch == 640 * 4);
    if(fb == NULL || pitch != 640 * 4)
    {
        pb_kill();
        return xt_end();
    }

    Sleep(200);
    uint32_t* p = pb_begin();
    p = pb_push1(p, NV097_SET_SURFACE_CLIP_HORIZONTAL, 640u << 16);
    p = pb_push1(p, NV097_SET_SURFACE_CLIP_VERTICAL, 480u << 16);
    p = pb_push1(p, NV097_SET_SURFACE_PITCH, pitch);
    p = pb_push1(p, NV097_SET_SURFACE_COLOR_OFFSET, (uint32_t)(uintptr_t)fb);
    // Keep the border in the recorded command stream for offline pixel replay.
    p = pb_push1(p, NV097_SET_COLOR_CLEAR_VALUE, 0xFF100020);
    p = pb_push1(p, NV097_SET_CLEAR_RECT_HORIZONTAL, 639u << 16);
    p = pb_push1(p, NV097_SET_CLEAR_RECT_VERTICAL, 479u << 16);
    p = pb_push1(p, NV097_CLEAR_SURFACE, NV097_CLEAR_SURFACE_COLOR);
    p = pb_push1(p, NV097_SET_COLOR_MASK, 0);
    p = pb_push1(p, NV097_SET_DEPTH_MASK, 0);
    p = pb_push1(p, NV097_SET_COLOR_CLEAR_VALUE, 0x7F7F7F7F);
    p = pb_push1(p, NV097_SET_CLEAR_RECT_HORIZONTAL, (623u << 16) | 16);
    p = pb_push1(p, NV097_SET_CLEAR_RECT_VERTICAL, (463u << 16) | 16);
    p = pb_push1(p, NV097_CLEAR_SURFACE, NV097_CLEAR_SURFACE_COLOR);
    p = pb_push1(p, NV097_FLIP_STALL, 0);
    pb_end(p);
    DWORD started = GetTickCount();
    while(pb_busy() && GetTickCount() - started < 2000)
    {
    }
    xt_check_bool("clear.completed", 1, !pb_busy());
    *(volatile uint32_t*)0xFD600800u = (uint32_t)(uintptr_t)fb & 0x03FFFFFFu;
    Sleep(200);
    xt_check_u32("clear.center_rgb", 0x007F7F7F, fb[240 * 640 + 320] & 0x00FFFFFF);
    xt_check_u32("clear.border_rgb", 0x00100020, fb[0] & 0x00FFFFFF);
    pb_kill();
    return xt_end();
}
