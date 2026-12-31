// XAPI dashboard video configuration regression coverage.

#include "xdk_xtrace.h"

void __cdecl main()
{
    xt_begin("xapi_video_config");

    xt_chk("xapi.av_pack_standard",
           XC_AV_PACK_STANDARD,
           XGetAVPack());
    xt_chk("xapi.video_standard_ntsc_m",
           XC_VIDEO_STANDARD_NTSC_M,
           XGetVideoStandard());
    xt_chk("xapi.video_flags_default",
           0,
           XGetVideoFlags());

    // Older SDKs can run the native timer functions. Record dispatch
    // separately so the version matrix can require the emulated clock.
    xt_emitf("EV   timer_hooks counter=%d frequency=%d",
             xt_is_hle_patched((const void*)QueryPerformanceCounter),
             xt_is_hle_patched((const void*)QueryPerformanceFrequency));
    LARGE_INTEGER before, after, frequency;
    BOOL valid = QueryPerformanceFrequency(&frequency);
    xt_chk("xapi.timer_frequency", 1, valid &&
           (frequency.QuadPart == 733333333 || frequency.QuadPart == 3375000));
    if(valid)
        xt_emitf("EV   timer_hz=%u", frequency.LowPart);
    xt_chk("xapi.timer_progress", 1, QueryPerformanceCounter(&before) &&
           QueryPerformanceCounter(&after) && after.QuadPart >= before.QuadPart);
    xt_end_and_exit();
}
