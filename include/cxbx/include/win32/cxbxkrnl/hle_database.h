// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->hle_database.h
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#ifndef HLEDATABASE_H
#define HLEDATABASE_H

#include "Xapi.1.0.3911.h"
extern SOOVPA<8> XapiInitProcess_1_0_3729;
#include "Xapi.1.0.4034.h"
#include "Xapi.1.0.4134.h"
#include "Xapi.1.0.4361.h"
#include "Xapi.1.0.4627.h"
#include "Xapi.1.0.5455.h"
#include "D3D8.1.0.3925.h"
#include "D3D8.1.0.4034.h"
#include "D3D8.1.0.4134.h"
#include "D3D8.1.0.4361.h"
#include "D3D8.1.0.4627.h"
#include "DSound.1.0.4361.h"
#include "DSound.1.0.4627.h"
#include "XG.1.0.4361.h"
#include "XG.1.0.4627.h"
#include "XNet.1.0.3911.h"
#include "XOnline.1.0.4361.h"

extern SOOVPA<12> XLaunchNewImageA_1_0_5849;

// ******************************************************************
// * HLEDataBase
// ******************************************************************
extern struct HLEData
{
    const char* Library;

    uint16 MajorVersion;
    uint16 MinorVersion;
    uint16 BuildVersion;

    OOVPATable* OovpaTable;
    uint32 OovpaTableSize;
} HLEDataBase[];

// ******************************************************************
// * HLEDataBaseSize
// ******************************************************************
extern uint32 HLEDataBaseSize;

// ******************************************************************
// * XRefDataBase
// ******************************************************************
extern uint32 XRefDataBase[];

// ******************************************************************
// * UnResolvedXRefs
// ******************************************************************
extern uint32 UnResolvedXRefs;

// ******************************************************************
// * bXRefFirstPass
// ******************************************************************
extern bool bXRefFirstPass;

// ******************************************************************
// * XRefDataBaseOffset
// ******************************************************************
enum XRefDataBaseOffset
{
    XREF_XNINIT = 0,
    XREF_FCLOSEDEVICE,
    XREF_CLEARSTATEBLOCKFLAGS,
    XREF_RECORDSTATEBLOCK,
    XREF_SETDISTANCEFACTORA,
    XREF_SETDISTANCEFACTORB,
    XREF_SETROLLOFFFACTORA,
    XREF_SETROLLOFFFACTORB,
    XREF_SETDOPPLERFACTOR,
    XREF_SETBUFFERDATA,
    XREF_SETCURRENTPOSITION,
    XREF_SETCURRENTPOSITION2,
    XREF_GETCURRENTPOSITION,
    XREF_GETCURRENTPOSITION2,
    XREF_DSOUNDPLAY,
    XREF_DSOUNDPLAY2,
    XREF_DSOUNDSTOP,
    XREF_DSOUNDSTOP2,
    XREF_DSSETBUFFERDATA,
    XREF_DSSETBUFFERDATA2,
    XREF_DSCREATESOUNDBUFFER,
    XREF_DSCREATESOUNDSTREAM,
    XREF_DSSTREAMPAUSE,
    XREF_DSSTREAMSETVOLUME,
    XREF_DSSETI3DL2LISTENER,
    XREF_DSSETMIXBINHEADROOMA,
    XREF_DSSETMIXBINHEADROOMB,
    XREF_DSSETPOSITIONA,
    XREF_DSSETPOSITIONB,
    XREF_DSSETVELOCITYA,
    XREF_DSSETVELOCITYB,
    XREF_DSSETALLPARAMETERSA,
    XREF_DSSETALLPARAMETERSB,
    XREF_DS3936_MIXBINS,
    XREF_DS3936_SETBUFFERDATA,
    XREF_DSSETI3DL2SOURCE2A,
    XREF_DSBUFFERSETLOOPREGIONA,
    XREF_DSSTREAMSETMAXDISTANCE1A,
    XREF_DSSTREAMSETMAXDISTANCE1B,
    XREF_DSSTREAMSETMAXDISTANCE1C,
    XREF_DSSTREAMSETMINDISTANCE1A,
    XREF_DSSTREAMSETMINDISTANCE1B,
    XREF_DSSTREAMSETMINDISTANCE1C,
    XREF_DSSTREAMSETCONEANGLES1A,
    XREF_DSSTREAMSETCONEANGLES1B,
    XREF_DSSTREAMSETCONEOUTSIDEVOLUME1A,
    XREF_DSSTREAMSETCONEOUTSIDEVOLUME1B,
    XREF_DS3936_VOICE_I3DL2SOURCE,
    XREF_DS3936_MCPX_I3DL2SOURCE,
    XREF_DSSTREAMSETALLPARAMETERS1C,
    XREF_DSSTREAMSETVELOCITY1A,
    XREF_DSSTREAMSETVELOCITY1B,
    XREF_DSSTREAMSETVELOCITY1C,
    XREF_DSSTREAMSETCONEORIENTATION1A,
    XREF_DSSTREAMSETCONEORIENTATION1B,
    XREF_DSSTREAMSETCONEORIENTATION1C,
    XREF_DSSTREAMSETPOSITION1A,
    XREF_DSSTREAMSETPOSITION1B,
    XREF_DSSTREAMSETPOSITION1C,
    XREF_DSSTREAMSETFREQUENCY1A,
    XREF_DSSTREAMSETFREQUENCY1B,
    XREF_DSSTREAMSETROLLOFFFACTOR1A,
    XREF_DSSTREAMSETROLLOFFFACTOR1B,
    XREF_GET2DSURFACEDESCB,
    XREF_COMMITDEFERREDSETTINGSA,
    XREF_COMMITDEFERREDSETTINGSB,
    // XDK 5849 DSOUND internals (CDirectSound methods): saved so the
    // byte-identical IDirectSound_* thin wrappers can be distinguished by
    // their call target (see DSound.1.0.5849.inl).
    XREF_DS5849_CREATESOUNDBUFFER,
    XREF_DS5849_CREATESOUNDSTREAM,
    XREF_DS5849_SETI3DL2LISTENER,
    XREF_DS5849_SETMIXBINHEADROOM,
    XREF_DS5849_SETDISTANCEFACTOR,
    XREF_DS5849_SETROLLOFFFACTOR,
    XREF_DS5849_SETDOPPLERFACTOR,
    XREF_DS5849_SETPOSITION,
    XREF_DS5849_SETVELOCITY,
    XREF_DS5849_COMMITDEFERRED,
    XREF_DS5849_STR_PAUSE_T,
    // XDK 5849 DSOUND buffer-method internals; _T entries are chain leaves
    // (the internal is itself twin-identical and is discriminated by ITS
    // callee -- see gen_oovpa.py --xref-func chained resolution).
    XREF_DS5849_BUF_SETBUFFERDATA,
    XREF_DS5849_BUF_PLAY_T,
    XREF_DS5849_BUF_PLAY,
    XREF_DS5849_BUF_STOP,
    XREF_DS5849_BUF_SETPLAYREGION,
    XREF_DS5849_BUF_SETLOOPREGION,
    XREF_DS5849_BUF_SETVOLUME_T,
    XREF_DS5849_BUF_SETVOLUME,
    XREF_DS5849_BUF_SETCURRENTPOS_T,
    XREF_DS5849_BUF_SETCURRENTPOS,
    XREF_DS5849_BUF_GETCURRENTPOS,
    XREF_DS5849_BUF_LOCK,
    XREF_DS5849_VOICE_SETMIXBINS,
    XREF_DS5849_BUF_SETMIXBINS,
    XREF_DS5849_BUF_GETSTATUS_T,
    XREF_DS5849_BUF_GETSTATUS,
    XREF_DS5849_DOWORK,
    XREF_DS5849_STR_FLUSHEX,
    XREF_DS5849_BUF_SETOUTPUTBUFFER_T,
    XREF_DS5849_BUF_SETOUTPUTBUFFER,
    XREF_DS5849_BUF_USE3DVOICEDATA,
    XREF_DS5849_VOICE_SETPITCH,
    XREF_DS5849_MCPX_GETVOICEPROPS,
    XREF_DS5849_VOICE_GETVOICEPROPS,
    XREF_DS5849_BUF_SETFORMAT_T,
    XREF_DS5849_BUF_SETFORMAT,
    XREF_DS5849_BUF_STOPEX,
    // XDK 5659 DSOUND stream pause internals. The CDirectSoundStream method
    // shares all non-relocated bytes with GetStatus, so its MCPX callee
    // identifies the correct wrapper.
    XREF_DS5659_STREAM_PAUSE,
    // XDK 5659 DSOUND has two byte-identical public SynchPlayback thunks.
    // Their distinct CDirectSound callees identify the IDirectSound wrapper.
    XREF_DS5659_SYNCHPLAYBACK,
    // XDK 5659 DSOUND output-routing internals. The public buffer thunk and
    // CDirectSoundBuffer method require their call targets for disambiguation.
    XREF_DS5659_BUFFER_SETOUTPUTBUFFER_T,
    XREF_DS5659_BUFFER_SETOUTPUTBUFFER,
    XREF_DS5659_BUFFER_USE3DVOICEDATA,
    XREF_DS5659_BUFFER_SETFORMAT_T,
    XREF_DS5659_BUFFER_SETFORMAT,
    XREF_DS5659_BUFFER_STOPEX,
    XREF_DS5659_GETOUTPUTLEVELS,
    XREF_DS5659_BUFFER_SETNOTIFICATIONPOSITIONS,
    // XDK 5849 XAPI input: XID_fCloseDevice internal (the 12-byte
    // XInputClose thin wrapper is matched by its call target).
    XREF_XAPI5849_XINPUTCLOSE,
    // XDK 5558 D3D8: D3D::MakeRequestedSpace internal (the 15-byte
    // MakeSpace thunk is matched by its call target).
    XREF_D3D5558_MAKESPACE,
    // XDK 4627 DSOUND internals (Turok Evolution class); _T entries are
    // chain leaves (see gen_oovpa.py --xref-func chained resolution).
    XREF_DS4627_GETCAPS,
    XREF_DS4627_DS_SETPOSITION,
    XREF_DS4627_DS_SETVELOCITY,
    XREF_DS4627_BUF_SETVOLUME_T,
    XREF_DS4627_BUF_SETVOLUME,
    XREF_DS4627_BUF_SETMIXBINS_T_T,
    XREF_DS4627_BUF_SETMIXBINS_T,
    XREF_DS4627_BUF_SETMIXBINS,
    XREF_DS4627_BUF_SETMIXBINVOLUMES_T_T,
    XREF_DS4627_BUF_SETMIXBINVOLUMES_T,
    XREF_DS4627_BUF_SETMIXBINVOLUMES,
    XREF_DS4627_BUF_PLAY_T,
    XREF_DS4627_BUF_PLAY,
    XREF_DS4627_BUF_GETSTATUS_T,
    XREF_DS4627_BUF_GETSTATUS,
    XREF_DS4627_BUF_GETCURPOS,
    XREF_DS4627_BUF_SETCURPOS_T,
    XREF_DS4627_BUF_SETCURPOS,
    XREF_DS4627_BUF_SETFREQUENCY_T,
    XREF_DS4627_BUF_SETFREQUENCY,
    XREF_DS4627_BUF_SETCONEANGLES,
    XREF_DS4627_BUF_SETI3DL2SRC_T,
    XREF_DS4627_BUF_SETI3DL2SRC,
    XREF_DS4627_BUF_STOP,
    // XDK 5849 D3D8 pushbuffer fence internals: saved so the thin-wrapper
    // fence functions can be distinguished by their call target.
    XREF_SETFENCE,
    XREF_BLOCKONTIME,
    XREF_KICKOFF,
    XREF_KICKOFFANDWAITFORIDLE,
    // XDK 5233 XAPI input: XID_fCloseDevice identifies XInputClose's thunk.
    XREF_XAPI5233_XINPUTCLOSE,
    // XDK 5933 DSOUND static-buffer lifecycle used by NestopiaX.
    XREF_DS5933_CREATESOUNDBUFFER,
    XREF_DS5933_BUF_SETMIXBINS_T,
    XREF_DS5933_BUF_SETMIXBINS,
    XREF_DS5933_BUF_PLAY_T,
    XREF_DS5933_BUF_PLAY,
    XREF_DS5933_BUF_SETVOLUME_T,
    XREF_DS5933_BUF_SETVOLUME,
    XREF_DS5933_BUF_GETCURRENTPOSITION,
    XREF_DS5933_BUF_GETSTATUS_T,
    XREF_DS5933_BUF_GETSTATUS,
    XREF_DS5933_BUF_SETBUFFERDATA,
    XREF_DS5933_BUF_SETCURRENTPOSITION_T,
    XREF_DS5933_BUF_SETCURRENTPOSITION,
    XREF_DS5933_BUF_SETPLAYREGION,
    XREF_DS5933_BUF_SETLOOPREGION,
    XREF_DS5933_BUF_STOPEX_T_T,
    XREF_DS5933_BUF_STOPEX_T,
    XREF_DS5933_BUF_STOPEX,
    XREF_DS5933_BUF_PLAYEX_T,
    XREF_DS5933_BUF_PLAYEX,
    XREF_DS5933_BUF_SETFORMAT_T,
    XREF_DS5933_BUF_SETFORMAT,
    // XDK 5849 XACT: the public engine Release thunk is distinguished by its
    // unique CEngine::Release call target.
    XREF_XACT5849_ENGINE_RELEASE,
    // XDK 5849 XACT bank-method thunks share their non-relocated bytes with
    // sibling methods, so their class-method call targets identify them.
    XREF_XACT5849_CREATE_SOUNDBANK,
    XREF_XACT5849_REGISTER_WAVEBANK,
    XREF_XACT5849_SOUNDBANK_ADDREF,
    XREF_XACT5849_SOUNDBANK_DESTRUCTOR,
    XREF_XACT5849_SOUNDBANK_DELETING_DESTRUCTOR,
    XREF_XACT5849_SOUNDBANK_RELEASE,
    XREF_XACT5849_SOUNDBANK_PREPARE,
    XREF_XACT5849_SOUNDBANK_PLAY,
    XREF_XACT5849_REGISTER_NOTIFICATION,
    XREF_XACT5849_UNREGISTER_NOTIFICATION,
    XREF_XACT5849_FLUSH_NOTIFICATION,
    XREF_XACT5659_SOUNDBANK_GET_CUE_INDEX,
    XREF_XACT5659_UNREGISTER_WAVEBANK,
    XREF_DS5455_DOWNLOADEFFECTSIMAGE,
    XREF_DS5455_GETEFFECTDATA,
    XREF_DS5455_SETEFFECTDATA,
    XREF_DS5455_ENABLEHEADPHONES,
    XREF_DS5455_MCPX_SETLFO,
    XREF_DS5455_VOICE_SETLFO,
    XREF_DS5455_BUF_SETLFO,
    // XDK 5558-5933 DSOUND voice methods. CDirectSoundVoice::SetMixBins is
    // byte-identical to CDirectSoundVoice::SetMixBinVolumes, so a chain can
    // only start at a byte-unique MCPX leaf: MCPX_ = CMcpxVoiceClient
    // method, VOICE_ = CDirectSoundVoice thunk, BUF_ = CDirectSoundBuffer
    // wrapper.
    XREF_DS5849_MCPX_SETMIXBINS,
    XREF_DS5849_MCPX_SETVOLUME,
    XREF_DS5849_VOICE_SETMIXBINVOLUMES,
    XREF_DS5849_BUF_SETMIXBINVOLUMES,
    XREF_DS5849_BUF_GETVOICEPROPS,
    XREF_DS5849_BUF_SETPITCH,
    // XDK 5558-5933 DSOUND Set3DVoiceData. The buffer and stream wrappers are
    // byte-identical to their siblings, so those chains start at the
    // byte-unique CDirectSoundVoice thunk (VOICE_ = that thunk, BUF_ = the
    // CDirectSoundBuffer wrapper).
    XREF_DS5849_VOICE_SET3DVOICEDATA,
    XREF_DS5849_BUF_SET3DVOICEDATA,
    XREF_DS5558_MCPX_SETEG,
    XREF_DS5558_VOICE_SETEG,
    XREF_DS5558_BUF_SETEG,
    XREF_DS5558_MCPX_SETFILTER,
    XREF_DS5558_VOICE_SETFILTER,
    XREF_DS5558_BUF_SETFILTER,
    XREF_DS5558_MCPX_PAUSE,
    XREF_DS5558_BUF_PAUSE,
    XREF_DS5558_VOICE_SETFREQUENCY,
    XREF_DS5558_BUF_SETFREQUENCY,
    XREF_D3D5849_COMMONSETDEBUGREGISTERS,
    XREF_DS5849_VOICE_SETHEADROOM,
    XREF_DS5849_BUF_SETHEADROOM,
    XREF_DS5849_APU_SYNCHPLAYBACK,
    XREF_DS5849_SYNCHPLAYBACK,
    XREF_DS5849_COMMITEFFECTDATA,
    XREF_XACT5849_CREATE_SOURCE,
    XREF_XACT5849_GET_NOTIFICATION,
    XREF_XACT5849_MASTER_VOLUME,
    XREF_DS5849_INTERFACE_SETMIXBINS,
    XREF_DS5849_INTERFACE_SETPITCH,
    XREF_DS5849_INTERFACE_SETMIXBINVOLUMES,
    XREF_DS5233_VOICE_SETMAXDISTANCE,
    XREF_DS5233_BUF_SETMAXDISTANCE,
    XREF_DS5233_VOICE_SETMINDISTANCE,
    XREF_DS5233_BUF_SETMINDISTANCE,
    XREF_DS5233_VOICE_SETMODE,
    XREF_DS5233_BUF_SETMODE,
    XREF_DS5233_VOICE_SETPOSITION,
    XREF_DS5233_BUF_SETPOSITION,
    XREF_DS5233_VOICE_SETROLLOFFFACTOR,
    XREF_DS5233_BUF_SETROLLOFFFACTOR,
    XREF_DS5233_VOICE_SETCONEANGLES,
    XREF_DS5233_BUF_SETCONEANGLES,
    XREF_DS5233_VOICE_SETVELOCITY,
    XREF_DS5233_BUF_SETVELOCITY,
    XREF_DS5233_VOICE_SETDOPPLERFACTOR,
    XREF_DS5233_BUF_SETDOPPLERFACTOR,
    XREF_DS5233_VOICE_SETI3DL2SOURCE,
    XREF_DS5233_BUF_SETI3DL2SOURCE,
    XREF_DS3936_SETDOPPLERFACTOR_T,
    XREF_DS3936_SETDOPPLERFACTOR,
    XREF_DS3936_BUFFER_STOP,
    XREF_DS3936_MIXBINVOLUMES,
    XREF_DS3936_GETCURRENTPOSITION_T,
    XREF_DS3936_GETCURRENTPOSITION,
    XREF_DS3936_SETCURRENTPOSITION_T,
    XREF_DS3936_SETCURRENTPOSITION,
    XREF_DS3936_GETSTATUS_T,
    XREF_DS3936_GETSTATUS,
    XREF_DS3936_LOCK,
    XREF_DS3936_SETHEADROOM,
    XREF_DS3936_BUFFER_POSITION,
    XREF_DS3936_I3DL2LISTENER_A,
    XREF_DS3936_I3DL2LISTENER_B,
    XREF_XACT5849_REGISTER_STREAMED_WAVEBANK,
    XREF_XONLINE5849_SENDTO,
    XREF_XONLINE5849_RECVFROM,
    XREF_XONLINE5849_BIND,
    XREF_XONLINE5849_IOCTLSOCKET
};

#endif
