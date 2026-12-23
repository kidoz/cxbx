// Check position and stop events on a static buffer. Pump DirectSoundDoWork
// between waits so polling implementations also deliver notifications.
#include "xdk_xtrace.h"

#define RATE 22050u
#define SECONDS 2u
#define BUF_BYTES (RATE * 2 * SECONDS) // 16-bit mono: two seconds
#define HALF_BYTES (BUF_BYTES / 2)     // the one-second mark
#define TENTH_SECOND (RATE * 2 / 10)   // 100 ms of the buffer

static short g_pcm[BUF_BYTES / 2];

// Keep a missing event from hanging the probe.
static int WaitFor(HANDLE hEvent, DWORD dwMilliseconds)
{
    const DWORD deadline = GetTickCount() + dwMilliseconds;
    for(;;)
    {
        if(WaitForSingleObject(hEvent, 10) == WAIT_OBJECT_0)
            return 1;
        DirectSoundDoWork();
        if((LONG)(GetTickCount() - deadline) >= 0)
            return 0;
    }
}

void __cdecl main()
{
    xt_begin("ds_notify");

    // The guest implementation would dereference an HLE buffer as a native one.
    const int hooked = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetNotificationPositions);
    xt_chk("ds.notify_hooked", 1, hooked);
    if(!hooked)
        xt_end_and_exit();

    LPDIRECTSOUND pDS = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &pDS, NULL);
    xt_chk("ds.create_hr", 1, SUCCEEDED(hr) && pDS != NULL);
    if(FAILED(hr) || pDS == NULL)
        xt_end_and_exit();

    // Silent PCM exercises the cursor without producing a test tone.
    WAVEFORMATEX wfx;
    ZeroMemory(&wfx, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = RATE * 2;

    DSBUFFERDESC dsbd;
    ZeroMemory(&dsbd, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = DSBCAPS_CTRLPOSITIONNOTIFY;
    dsbd.dwBufferBytes = BUF_BYTES;
    dsbd.lpwfxFormat = &wfx;

    LPDIRECTSOUNDBUFFER pBuf = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pBuf, NULL);
    xt_chk("ds.buffer_ok", 1, SUCCEEDED(hr) && pBuf != NULL);
    if(FAILED(hr) || pBuf == NULL)
        xt_end_and_exit();

    xt_chk("ds.setdata_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetBufferData(pBuf, g_pcm, BUF_BYTES)));

    // Auto-reset, so that every wait stands for one signaling.
    HANDLE hHalf = CreateEvent(NULL, FALSE, FALSE, NULL);
    HANDLE hStop = CreateEvent(NULL, FALSE, FALSE, NULL);
    xt_chk("ds.events_ok", 1, hHalf != NULL && hStop != NULL);
    if(hHalf == NULL || hStop == NULL)
        xt_end_and_exit();

    // Register the stop notification last.
    DSBPOSITIONNOTIFY notifies[2];
    notifies[0].dwOffset = HALF_BYTES;
    notifies[0].hEventNotify = hHalf;
    notifies[1].dwOffset = DSBPN_OFFSETSTOP;
    notifies[1].hEventNotify = hStop;
    hr = IDirectSoundBuffer_SetNotificationPositions(pBuf, 2, notifies);
    xt_chk("ds.set_hr", 1, SUCCEEDED(hr));

    // --- Block A: the mark fires as the cursor reaches it, the stop at the end
    const DWORD dwStart = GetTickCount();
    hr = IDirectSoundBuffer_Play(pBuf, 0, 0, 0);
    xt_chk("ds.play_hr", 1, SUCCEEDED(hr));

    xt_chk("ds.half_not_early", 1, !WaitFor(hHalf, 300));
    xt_chk("ds.half_fired", 1, WaitFor(hHalf, 3000));
    const DWORD dwAtHalf = GetTickCount() - dwStart;
    xt_emitf("EV   ds.half_at_ms=%lu", dwAtHalf);
    xt_chk("ds.half_on_time", 1, dwAtHalf >= 800 && dwAtHalf <= 1400);

    // The cursor is at the mark, or by a moment past it.
    DWORD dwPlay = 0xFFFFFFFF;
    DWORD dwWrite = 0xFFFFFFFF;
    hr = IDirectSoundBuffer_GetCurrentPosition(pBuf, &dwPlay, &dwWrite);
    xt_emitf("EV   ds.at_half play=%lu write=%lu", dwPlay, dwWrite);
    xt_chk("ds.half_cursor", 1, SUCCEEDED(hr) && dwPlay >= HALF_BYTES - TENTH_SECOND && dwPlay < BUF_BYTES);

    xt_chk("ds.stop_not_early", 1, !WaitFor(hStop, 0));
    xt_chk("ds.stop_fired", 1, WaitFor(hStop, 3000));
    const DWORD dwTotal = GetTickCount() - dwStart;
    xt_emitf("EV   ds.total_ms=%lu", dwTotal);
    xt_chk("ds.total_on_time", 1, dwTotal >= 1800 && dwTotal <= 2600);

    DWORD status = 0xFFFFFFFF;
    IDirectSoundBuffer_GetStatus(pBuf, &status);
    xt_chk_u32("ds.ended", 0u, status & DSBSTATUS_PLAYING);

    // --- Block B: Stop signals the stop event --------------------------------
    IDirectSoundBuffer_SetCurrentPosition(pBuf, 0);
    hr = IDirectSoundBuffer_Play(pBuf, 0, 0, 0);
    xt_chk("ds.stop_play_hr", 1, SUCCEEDED(hr));
    Sleep(100);
    hr = IDirectSoundBuffer_Stop(pBuf);
    xt_chk("ds.stop_hr", 1, SUCCEEDED(hr));
    xt_chk("ds.stop_on_stop", 1, WaitFor(hStop, 200));

    // --- Block C: a mark ahead of the cursor does not fire -------------------
    IDirectSoundBuffer_SetCurrentPosition(pBuf, 0);
    IDirectSoundBuffer_Play(pBuf, 0, 0, 0);
    Sleep(300);
    xt_chk("ds.offset_not_early", 1, !WaitFor(hHalf, 0));
    IDirectSoundBuffer_Stop(pBuf);
    xt_chk("ds.stop_on_stop_again", 1, WaitFor(hStop, 200));

    // --- Block D: a looping buffer fires the same mark on every pass ----------
    IDirectSoundBuffer_SetCurrentPosition(pBuf, 0);
    hr = IDirectSoundBuffer_Play(pBuf, 0, 0, DSBPLAY_LOOPING);
    xt_chk("ds.loop_play_hr", 1, SUCCEEDED(hr));
    xt_chk("ds.loop_first", 1, WaitFor(hHalf, 3000));
    xt_chk("ds.loop_second", 1, WaitFor(hHalf, 3000));
    // Not looping to an end, there is no stop to signal.
    xt_chk("ds.loop_stop_not_early", 1, !WaitFor(hStop, 0));
    IDirectSoundBuffer_Stop(pBuf);
    xt_chk("ds.loop_stop_on_stop", 1, WaitFor(hStop, 200));

    // Keep both marks across a shorter region and a bank resize. The
    // notification array belongs to the caller and can change immediately.
    if(!xt_is_hle_patched((const void*)IDirectSoundBuffer_SetPlayRegion))
    {
        xt_chk("ds.region_hook", 1, 0);
        xt_end_and_exit();
    }
    notifies[0].dwOffset = 0;
    notifies[1].hEventNotify = NULL;
    xt_chk("ds.region", 1, SUCCEEDED(IDirectSoundBuffer_SetPlayRegion(pBuf, BUF_BYTES / 4, 0)));
    xt_chk("ds.region_play", 1, SUCCEEDED(IDirectSoundBuffer_Play(pBuf, 0, 0, 0)));
    xt_chk("ds.region_half", 1, WaitFor(hHalf, 2000));
    xt_chk("ds.region_stop", 1, WaitFor(hStop, 1500));
    // A mark outside a short region must be dormant until the bank grows again.
    xt_chk("ds.short_region", 1, SUCCEEDED(IDirectSoundBuffer_SetPlayRegion(pBuf, 0, BUF_BYTES / 4)));
    xt_chk("ds.short_play", 1, SUCCEEDED(IDirectSoundBuffer_Play(pBuf, 0, 0, 0)));
    xt_chk("ds.short_stop", 1, WaitFor(hStop, 1500));
    xt_chk("ds.short_no_half", 1, !WaitFor(hHalf, 0));
    xt_chk("ds.resize", 1, SUCCEEDED(IDirectSoundBuffer_SetBufferData(pBuf, g_pcm, BUF_BYTES)));
    xt_chk("ds.resize_play", 1, SUCCEEDED(IDirectSoundBuffer_Play(pBuf, 0, 0, 0)));
    xt_chk("ds.resize_half", 1, WaitFor(hHalf, 2000));
    xt_chk("ds.resize_stop", 1, WaitFor(hStop, 2000));

    // Removing all marks must also clear the replacement buffer's registrations.
    hr = IDirectSoundBuffer_SetNotificationPositions(pBuf, 0, NULL);
    xt_chk("ds.remove_hr", 1, SUCCEEDED(hr));
    xt_chk("ds.reset_region", 1, SUCCEEDED(IDirectSoundBuffer_SetPlayRegion(pBuf, 0, BUF_BYTES * 3 / 4)));
    IDirectSoundBuffer_SetCurrentPosition(pBuf, 0);
    IDirectSoundBuffer_Play(pBuf, 0, 0, 0);
    Sleep(SECONDS * 1000 + 300);
    xt_chk("ds.removed_half", 1, !WaitFor(hHalf, 0));
    xt_chk("ds.removed_stop", 1, !WaitFor(hStop, 0));

    IDirectSoundBuffer_Release(pBuf);
    CloseHandle(hHalf);
    CloseHandle(hStop);
    pDS->Release();
    xt_end_and_exit();
}
