#pragma once

#include "emulation_runtime.h"
#include "core/dsound_voice_model.h"
#include <memory>

namespace XTL
{
#include "dsound_emulation.h"
}

namespace cxbx::dsound
{
// Xbox flags the buffer paths read by value: DSBCAPS_CTRL3D (which
// DSSTREAMCAPS_CTRL3D shares) and DSBCAPS_MIXIN.
inline constexpr DWORD kXbVoiceCtrl3D = 0x00000010;
inline constexpr DWORD kXbVoiceMixin = 0x00002000;
// Buffer flags for which CDirectSoundBufferSettings::Initialize drops the
// descriptor's mix bins: DSBCAPS_CTRL3D, LOCDEFER, FXIN and FXIN2.
inline constexpr DWORD kXbBufferLocDefer = 0x00040000;
inline constexpr DWORD kXbBufferFxIn = 0x00080000;
inline constexpr DWORD kXbBufferFxIn2 = 0x00100000;
inline constexpr DWORD kXbBufferDefaultMixBins = kXbVoiceCtrl3D | kXbBufferLocDefer |
                                                 kXbBufferFxIn | kXbBufferFxIn2;
HRESULT SetVoicePitch(XTL::X_DSMixBinState* pState, LONG lPitch);
HRESULT AssignMixBins(XTL::X_DSMixBinState* pState,
                      const XTL::X_DSMIXBINS* pMixBins);
HRESULT ResetMixBinsForFormat(XTL::X_DSMixBinState* pState,
                              const WAVEFORMATEX* pWaveFormat);
HRESULT SetMixBinVolumes(XTL::X_DSMixBinState* pState,
                         const XTL::X_DSMIXBINS* pMixBins);
bool CanSpatialize(DWORD flags, WORD channels);
void ApplyVoiceState(XTL::IDirectSoundBuffer* pHostBuffer,
                     const XTL::X_DSMixBinState& state, WORD hostChannels);
void ReadVoiceProperties(const XTL::X_DSMixBinState& state,
                         XTL::X_DSVOICEPROPS* pVoiceProperties);
// Caller holds the routing lock and resolves both buffer identities.
void DisconnectVoice(XTL::X_DSRoutedVoice* pRoute, XTL::X_CDirectSoundBuffer* pOutput);
void RouteVoice(XTL::X_DSRoutedVoice* pRoute, XTL::X_DSMixBinState* pState,
                XTL::X_CDirectSoundBuffer* pPrevious, XTL::X_CDirectSoundBuffer* pOutput);
} // namespace cxbx::dsound
