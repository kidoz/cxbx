// ds_voice_properties -- verification that GetVoiceProperties reports a
// voice's mixbin assignment as the XDK documents it. A buffer or stream
// created without mixbins starts on the default mixbin volume pairs (front
// left and front right at volume 0 for mono and stereo), or on the pairs its
// descriptor names; SetMixBins assigns the mixbins given -- up to eight, in
// the order given, none at all when the count is zero, the defaults when
// passed NULL; SetMixBinVolumes changes volumes without reassigning;
// SetFormat resets to the defaults of the new format; and
// GetVoiceProperties returns DS_OK with the active pairs and the pitch: the
// pitch of the format's rate as created and after SetFormat, else the pitch
// last set with SetPitch or SetFrequency.
//
// The defaults themselves come from the XDK: dsound.lib keeps one table per
// channel count (front left and right for one or two channels), and a 3D
// buffer takes the 3D table whatever mixbins its descriptor names.
//
// A pair is reported at the volume the hardware plays it at: its mixbin's
// volume plus the voice's own volume, less its headroom. "The default value
// is zero for 3D voices and submixes, while the default value for 2D voices
// is 600" (IDirectSoundBuffer8::SetHeadroom): nothing set on a 2D voice, its
// pairs are 6 dB down. Volumes are checked exactly: the hardware keeps them
// in 1/64 dB steps and reports them back in hundredths of a decibel, and
// every volume here is a whole step.
//
// The structure is filled with a sentinel before every call, so a handler
// that returns success without filling it cannot pass by luck.
#include "xdk_xtrace.h"

#define PCM_BYTES 32768u

static void zero_format(WAVEFORMATEX* pFormat, DWORD channels, DWORD rate)
{
    ZeroMemory(pFormat, sizeof(*pFormat));
    pFormat->wFormatTag = WAVE_FORMAT_PCM;
    pFormat->nChannels = (WORD)channels;
    pFormat->nSamplesPerSec = rate;
    pFormat->wBitsPerSample = 16;
    pFormat->nBlockAlign = (WORD)(channels * 2);
    pFormat->nAvgBytesPerSec = rate * channels * 2;
}

// A PCM buffer with the given channel count and flags, created on the
// default mixbins or on the given ones.
static LPDIRECTSOUNDBUFFER create_buffer(LPDIRECTSOUND pDS, const DSMIXBINS* pMixBins,
                                         DWORD channels, DWORD flags)
{
    WAVEFORMATEX format;
    zero_format(&format, channels, 22050);

    DSBUFFERDESC dsbd;
    ZeroMemory(&dsbd, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = flags;
    dsbd.dwBufferBytes = PCM_BYTES;
    dsbd.lpwfxFormat = &format;
    dsbd.lpMixBins = pMixBins;
    dsbd.dwInputMixBin = 0;

    LPDIRECTSOUNDBUFFER pBuffer = NULL;
    if(FAILED(IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pBuffer, NULL)))
    {
        return NULL;
    }
    return pBuffer;
}

// A stereo PCM stream, created on the default mixbins or on the given ones.
static LPDIRECTSOUNDSTREAM create_stream(const DSMIXBINS* pMixBins)
{
    WAVEFORMATEX format;
    zero_format(&format, 2, 44100);

    DSSTREAMDESC descriptor;
    ZeroMemory(&descriptor, sizeof(descriptor));
    descriptor.dwMaxAttachedPackets = 2;
    descriptor.lpwfxFormat = &format;
    descriptor.lpMixBins = pMixBins;

    LPDIRECTSOUNDSTREAM pStream = NULL;
    if(FAILED(DirectSoundCreateStream(&descriptor, &pStream)))
    {
        return NULL;
    }
    return pStream;
}

static HRESULT get_buffer_properties(LPDIRECTSOUNDBUFFER pBuffer, DSVOICEPROPS* pProps)
{
    memset(pProps, 0xA5, sizeof(*pProps));
    pProps->dwMixBinCount = 0xFFFFFFFF;
    return IDirectSoundBuffer_GetVoiceProperties(pBuffer, pProps);
}

static HRESULT get_stream_properties(LPDIRECTSOUNDSTREAM pStream, DSVOICEPROPS* pProps)
{
    memset(pProps, 0xA5, sizeof(*pProps));
    pProps->dwMixBinCount = 0xFFFFFFFF;
    return IDirectSoundStream_GetVoiceProperties(pStream, pProps);
}

// Checks a reported assignment pair by pair: the mixbins in order, and each
// at the mixbin's volume plus `lVoiceVolume`, what the voice adds to every
// mixbin of its own volume less its headroom.
static void check_pairs(const char* name, const DSVOICEPROPS* pProps,
                        const DSMIXBINS* pExpected, LONG lVoiceVolume)
{
    char label[80];
    xt_chk_u32(name, pExpected->dwMixBinCount, pProps->dwMixBinCount);
    for(DWORD i = 0; i < pExpected->dwMixBinCount; ++i)
    {
        const DSMIXBINVOLUMEPAIR* pPair = &pExpected->lpMixBinVolumePairs[i];
        _snprintf(label, sizeof(label) - 1, "%s_bin%u", name, i);
        label[sizeof(label) - 1] = 0;
        xt_chk_u32(label, pPair->dwMixBin, pProps->MixBinVolumePairs[i].dwMixBin);
        _snprintf(label, sizeof(label) - 1, "%s_vol%u", name, i);
        label[sizeof(label) - 1] = 0;
        xt_chk(label, pPair->lVolume + lVoiceVolume, pProps->MixBinVolumePairs[i].lVolume);
    }
}

// What a 2D voice with nothing set on it adds to each of its mixbins:
// its volume, less the 600 of headroom it starts with.
#define TWO_D_HEADROOM (-600)

static const DSMIXBINVOLUMEPAIR g_defaultPairs[2] = {
    { DSMIXBIN_FRONT_LEFT, 0 },
    { DSMIXBIN_FRONT_RIGHT, 0 },
};
static const DSMIXBINVOLUMEPAIR g_threePairs[3] = {
    { DSMIXBIN_BACK_LEFT, 0 },
    { DSMIXBIN_FRONT_CENTER, 0 },
    { DSMIXBIN_LOW_FREQUENCY, 0 },
};
// The three mixbins above with the low-frequency one attenuated by 10 dB.
static const DSMIXBINVOLUMEPAIR g_threeLowFrequencyAttenuated[3] = {
    { DSMIXBIN_BACK_LEFT, 0 },
    { DSMIXBIN_FRONT_CENTER, 0 },
    { DSMIXBIN_LOW_FREQUENCY, -1000 },
};
static const DSMIXBINVOLUMEPAIR g_reverbAndCenterPairs[2] = {
    { DSMIXBIN_I3DL2, 0 },
    { DSMIXBIN_FRONT_CENTER, 0 },
};
static const DSMIXBINVOLUMEPAIR g_backPairs[2] = {
    { DSMIXBIN_BACK_LEFT, 0 },
    { DSMIXBIN_BACK_RIGHT, 0 },
};
static const DSMIXBINVOLUMEPAIR g_centerPair[1] = {
    { DSMIXBIN_FRONT_CENTER, 0 },
};
// The 3D table, in the order dsound.lib keeps it.
static const DSMIXBINVOLUMEPAIR g_threeDPairs[5] = {
    { DSMIXBIN_3D_FRONT_LEFT, 0 },
    { DSMIXBIN_3D_BACK_LEFT, 0 },
    { DSMIXBIN_3D_FRONT_RIGHT, 0 },
    { DSMIXBIN_3D_BACK_RIGHT, 0 },
    { DSMIXBIN_I3DL2, 0 },
};
// -10 dB and -20 dB on one mixbin each.
static const DSMIXBINVOLUMEPAIR g_lowFrequencyAttenuated[1] = {
    { DSMIXBIN_LOW_FREQUENCY, -1000 },
};
static const DSMIXBINVOLUMEPAIR g_centerAttenuated[1] = {
    { DSMIXBIN_FRONT_CENTER, -2000 },
};

static DSMIXBINS mixbins(DWORD count, const DSMIXBINVOLUMEPAIR* pPairs)
{
    DSMIXBINS bins;
    bins.dwMixBinCount = count;
    bins.lpMixBinVolumePairs = pPairs;
    return bins;
}

void __cdecl main()
{
    xt_begin("ds_voice_properties");

    const DSMIXBINS defaults = mixbins(2, g_defaultPairs);
    const DSMIXBINS three = mixbins(3, g_threePairs);
    const DSMIXBINS threeLowFrequencyAttenuated = mixbins(3, g_threeLowFrequencyAttenuated);
    const DSMIXBINS none = mixbins(0, NULL);
    const DSMIXBINS reverbAndCenter = mixbins(2, g_reverbAndCenterPairs);
    const DSMIXBINS back = mixbins(2, g_backPairs);
    const DSMIXBINS center = mixbins(1, g_centerPair);
    const DSMIXBINS lowFrequencyAttenuated = mixbins(1, g_lowFrequencyAttenuated);
    const DSMIXBINS centerAttenuated = mixbins(1, g_centerAttenuated);
    const DSMIXBINS threeD = mixbins(5, g_threeDPairs);

    LPDIRECTSOUND pDS = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &pDS, NULL);
    xt_chk("voice.device_created", 1, SUCCEEDED(hr) && pDS != NULL);
    if(FAILED(hr) || pDS == NULL)
    {
        xt_end_and_exit();
    }

    // A buffer without mixbins starts on the default pairs.
    LPDIRECTSOUNDBUFFER pBuffer = create_buffer(pDS, NULL, 2, 0);
    xt_chk("voice.buffer_created", 1, pBuffer != NULL);
    if(pBuffer == NULL)
    {
        xt_end_and_exit();
    }

    DSVOICEPROPS props;
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_default_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_default", &props, &defaults, TWO_D_HEADROOM);
    // The pairs the voice does not use are reported as unused.
    xt_chk_u32("voice.buffer_default_unused_bin", 0xFFFFFFFFu,
               props.MixBinVolumePairs[2].dwMixBin);
    xt_chk("voice.buffer_default_unused_volume", -10000,
           props.MixBinVolumePairs[2].lVolume);
    // A voice starts at the pitch of its format's rate: XAudioCalculatePitch,
    // 4096 * log2(rate / 48000) rounded, is -4597 for 22050 Hz.
    xt_chk("voice.buffer_default_pitch", -4597, props.lPitch);

    const int frequency = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetFrequency);
    const int headroom = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetHeadroom);
    xt_chk("voice.frequency_hle", 1, frequency);
    xt_chk("voice.headroom_hle", 1, headroom);
    if(!frequency || !headroom)
    {
        xt_end_and_exit();
    }

    // Both setters have the same wrapper bytes. Check independent effects
    // and that frequency zero restores the format's original sample rate.
    xt_chk("voice.frequency_hr", DS_OK, IDirectSoundBuffer_SetFrequency(pBuffer, 48000));
    xt_chk("voice.headroom_hr", DS_OK, IDirectSoundBuffer_SetHeadroom(pBuffer, 0));
    xt_chk("voice.adjusted_hr", DS_OK, get_buffer_properties(pBuffer, &props));
    xt_chk("voice.adjusted_pitch", 0, props.lPitch);
    check_pairs("voice.adjusted", &props, &defaults, 0);
    xt_chk("voice.frequency_reset", DS_OK, IDirectSoundBuffer_SetFrequency(pBuffer, 0));
    xt_chk("voice.headroom_reset", DS_OK, IDirectSoundBuffer_SetHeadroom(pBuffer, 600));
    xt_chk("voice.reset_hr", DS_OK, get_buffer_properties(pBuffer, &props));
    xt_chk("voice.reset_pitch", -4597, props.lPitch);

    // lPitch is the pitch last set. (One octave is 4096.)
    hr = IDirectSoundBuffer_SetPitch(pBuffer, 1024);
    xt_chk("voice.buffer_pitch_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_pitch_properties_hr", 1, hr == DS_OK);
    xt_chk("voice.buffer_pitch", 1024, props.lPitch);

    // SetMixBins assigns the mixbins given, in order.
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, &three);
    xt_chk("voice.buffer_set_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_set_properties_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_set", &props, &three, TWO_D_HEADROOM);

    // SetMixBinVolumes changes one volume and reassigns nothing: the three
    // mixbins stay, in order, the first two at their volumes.
    hr = IDirectSoundBuffer_SetMixBinVolumes(pBuffer, &lowFrequencyAttenuated);
    xt_chk("voice.buffer_volumes_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_volumes_properties_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_volumes", &props, &threeLowFrequencyAttenuated, TWO_D_HEADROOM);

    // A count of zero leaves the voice on no mixbin at all.
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, &none);
    xt_chk("voice.buffer_none_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_none_properties_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_none", &props, &none, TWO_D_HEADROOM);

    // NULL puts the default pairs back.
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, NULL);
    xt_chk("voice.buffer_default_again_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_default_again_properties_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_default_again", &props, &defaults, TWO_D_HEADROOM);

    // SetFormat resets the assignment, and the pitch to that of the new rate.
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, &center);
    xt_chk("voice.buffer_format_set_hr", 1, hr == DS_OK);
    WAVEFORMATEX format;
    zero_format(&format, 2, 22050);
    hr = IDirectSoundBuffer_SetFormat(pBuffer, &format);
    xt_chk("voice.buffer_format_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_format_properties_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_format", &props, &defaults, TWO_D_HEADROOM);
    xt_chk("voice.buffer_format_pitch", -4597, props.lPitch);

    // "The values for SetHeadroom and SetVolume are additive": the voice's
    // volume adds to each of its mixbins.
    hr = IDirectSoundBuffer_SetVolume(pBuffer, -1000);
    xt_chk("voice.buffer_voice_volume_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_voice_volume_properties_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_voice_volume", &props, &defaults, -1600);

    hr = IDirectSoundBuffer_SetVolume(pBuffer, 0);
    xt_chk("voice.buffer_volume_restored_hr", 1, hr == DS_OK);
    hr = get_buffer_properties(pBuffer, &props);
    xt_chk("voice.buffer_volume_restored_properties_hr", 1, hr == DS_OK);
    check_pairs("voice.buffer_volume_restored", &props, &defaults, TWO_D_HEADROOM);

    xt_chk("voice.buffer_release_hr", 1, SUCCEEDED(IDirectSoundBuffer_Release(pBuffer)));

    // A mono buffer defaults to both front speakers too.
    pBuffer = create_buffer(pDS, NULL, 1, 0);
    xt_chk("voice.mono_created", 1, pBuffer != NULL);
    if(pBuffer != NULL)
    {
        hr = get_buffer_properties(pBuffer, &props);
        xt_chk("voice.mono_hr", 1, hr == DS_OK);
        check_pairs("voice.mono", &props, &defaults, TWO_D_HEADROOM);
        xt_chk("voice.mono_release_hr", 1, SUCCEEDED(IDirectSoundBuffer_Release(pBuffer)));
    }

    // A 3D buffer takes the 3D mixbins; its descriptor's mixbins are not used.
    pBuffer = create_buffer(pDS, &reverbAndCenter, 1, DSBCAPS_CTRL3D);
    xt_chk("voice.three_d_created", 1, pBuffer != NULL);
    if(pBuffer != NULL)
    {
        hr = get_buffer_properties(pBuffer, &props);
        xt_chk("voice.three_d_hr", 1, hr == DS_OK);
        check_pairs("voice.three_d", &props, &threeD, 0);
        xt_chk("voice.three_d_release_hr", 1,
               SUCCEEDED(IDirectSoundBuffer_Release(pBuffer)));
    }

    // A buffer created with mixbins starts on those.
    pBuffer = create_buffer(pDS, &reverbAndCenter, 2, 0);
    xt_chk("voice.buffer_assigned_created", 1, pBuffer != NULL);
    if(pBuffer != NULL)
    {
        hr = get_buffer_properties(pBuffer, &props);
        xt_chk("voice.buffer_assigned_hr", 1, hr == DS_OK);
        check_pairs("voice.buffer_assigned", &props, &reverbAndCenter, TWO_D_HEADROOM);
        xt_chk("voice.buffer_assigned_release_hr", 1,
               SUCCEEDED(IDirectSoundBuffer_Release(pBuffer)));
    }

    // The same contract on a stream.
    LPDIRECTSOUNDSTREAM pStream = create_stream(NULL);
    xt_chk("voice.stream_created", 1, pStream != NULL);
    if(pStream != NULL)
    {
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_default_hr", 1, hr == DS_OK);
        check_pairs("voice.stream_default", &props, &defaults, TWO_D_HEADROOM);
        // Created at 44100 Hz: -501.
        xt_chk("voice.stream_default_pitch", -501, props.lPitch);

        hr = IDirectSoundStream_SetMixBins(pStream, &center);
        xt_chk("voice.stream_set_hr", 1, hr == DS_OK);
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_set_properties_hr", 1, hr == DS_OK);
        check_pairs("voice.stream_set", &props, &center, TWO_D_HEADROOM);

        hr = IDirectSoundStream_SetPitch(pStream, -2048);
        xt_chk("voice.stream_pitch_hr", 1, hr == DS_OK);
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_pitch_properties_hr", 1, hr == DS_OK);
        xt_chk("voice.stream_pitch", -2048, props.lPitch);

        hr = IDirectSoundStream_SetMixBinVolumes(pStream, &centerAttenuated);
        xt_chk("voice.stream_volumes_hr", 1, hr == DS_OK);
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_volumes_properties_hr", 1, hr == DS_OK);
        check_pairs("voice.stream_volumes", &props, &centerAttenuated, TWO_D_HEADROOM);

        hr = IDirectSoundStream_SetMixBins(pStream, NULL);
        xt_chk("voice.stream_default_again_hr", 1, hr == DS_OK);
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_default_again_properties_hr", 1, hr == DS_OK);
        check_pairs("voice.stream_default_again", &props, &defaults, TWO_D_HEADROOM);

        // SetFormat resets the mixbin assignment and the pitch.
        hr = IDirectSoundStream_SetMixBins(pStream, &center);
        xt_chk("voice.stream_set_again_hr", 1, hr == DS_OK);
        WAVEFORMATEX format;
        zero_format(&format, 2, 22050);
        hr = IDirectSoundStream_SetFormat(pStream, &format);
        xt_chk("voice.stream_format_hr", 1, hr == DS_OK);
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_format_properties_hr", 1, hr == DS_OK);
        check_pairs("voice.stream_format", &props, &defaults, TWO_D_HEADROOM);
        xt_chk("voice.stream_format_pitch", -4597, props.lPitch);

        hr = IDirectSoundStream_SetVolume(pStream, -1000);
        xt_chk("voice.stream_voice_volume_hr", 1, hr == DS_OK);
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_voice_volume_properties_hr", 1, hr == DS_OK);
        check_pairs("voice.stream_voice_volume", &props, &defaults, -1600);

        xt_chk("voice.stream_release_hr", 1, SUCCEEDED(IDirectSoundStream_Release(pStream)));
    }

    // A stream created with mixbins starts on those.
    pStream = create_stream(&back);
    xt_chk("voice.stream_assigned_created", 1, pStream != NULL);
    if(pStream != NULL)
    {
        hr = get_stream_properties(pStream, &props);
        xt_chk("voice.stream_assigned_hr", 1, hr == DS_OK);
        check_pairs("voice.stream_assigned", &props, &back, TWO_D_HEADROOM);
        xt_chk("voice.stream_assigned_release_hr", 1,
               SUCCEEDED(IDirectSoundStream_Release(pStream)));
    }

    pDS->Release();
    xt_end_and_exit();
}
