# Xbox SDK compatibility checks

[Reference](README.md) / [Game compatibility](compatibility.md)

## Windows release checks on 2027-01-01

A fresh build passed 90 general host tests and 23 opt-in Vulkan GPU scenarios.
All 134 guest probes passed 2,532 checks. Process audio capture passed another
80 checks, and all 279 Python tests passed. The `ds_distance` and `kernel_exit`
probes passed their assertions without stored baselines. These results describe
the tested paths on one Windows machine.

| Area | Observed behavior | Coverage limit |
| --- | --- | --- |
| D3D8 push buffers | A fixup changed white to green without modifying the original. Replay also handled split `DRAW_ARRAYS` packets, blend enable, color and depth masks and a texture stage change. | Texture offsets must identify a live texture bound when replay starts. CPU shader recordings still require the original command structure. |
| Back buffers | With two requested buffers, indices 0 and 1 returned stable, distinct surfaces. Flip mode advanced the implicit target without releasing the old wrapper and preserved the latest and previous colors after three presents. | Other swap effects and offscreen target transitions retain their separate paths. |
| Boot data exports | `kernel_boot_exports` checks three cache partitions, disk model/serial `STRING` layouts and contents, the image-name structure, and the RSA1 public-key control. The public-key export has a compile-time size of 284 bytes. | Values describe the virtual console; runtime use of `MmGlobalData` remains unimplemented. |
| XAPI lifecycle | `xapi_lifecycle` checks unchanged launch-data outputs, section lookup/reference counts and balanced loads/frees, plus page-aligned, rounded `XPhysicalAllocEx` storage. | Launch-data title-ID variants and constrained physical ranges need separate cases. |
| XInput enumeration | `xinput_state` checks first-query insertion, separate removal/reinsertion and an atomic remove/reinsert transition with stale-handle rejection and reopening. | Physical device transitions remain unverified. |
| XMV looping | `xmv_loop` repeated the first decoded frame at frame 310 and continued with the next frame without EOF. | Timestamp progression, audio/video sync and repeated long-run loops remain separate checks. |
| XACT pitch | `xact_pitch` measured 2176.9 Hz at neutral pitch, 4353.7 Hz one octave up and 1088.4 Hz one octave down through a 22.05 kHz PCM source, matching the absolute 48 kHz reference contract. | Other source rates, 3D sources and long-running pitch ramps remain unverified. |
| Vulkan fences | Readback after a fence wait returned the expected pixel. The host test alternated targets across 128 submissions and sampled draw and clear colors. | One batch can be in flight. Readback can also synchronize. The test allows immediate completion. |
| Controller output | USB control and interrupt output share a six-byte XID decoder. Host tests exercised per-port motor values, stop, reconnect and malformed reports. | No physical controller was connected. |
| Utility drives | The 5788 and 5849 guests swapped N: and Z: both ways. Host tests checked repeated launches, formatting and isolation between two titles. | A failed format can leave partial cleanup. |
| XMV | After eight ordered frames and reset, playback reached EOF after 324 frames with audio selected. Reset after EOF returned to the first timestamp. Full-loop playback repeated the first frame at frame 310 and continued without EOF. | The clock check allows 500 ms of drift against elapsed time over one clip. Long-run audio/video sync needs separate coverage. |
| XACT | The [5849 control tests](xact-hle.md) covered an authored volume curve, immediate and deferred steps, source pitch limits and cue ownership. Process audio measured the absolute 48 kHz pitch contract at neutral, +4096 and −4096. | Other source rates, 3D sources and long-running pitch ramps remain unverified. |
| XNet | Both 5849 startup variants enforced a two-socket limit and 8/12 KiB receive/send sizes. Resizing one receive buffer left the other unchanged. Reset restored 16 KiB sends. A guest UDP socket bound to loopback and returned the same four-byte payload through `sendto` and `recvfrom`. | TCP, external peers, DNS and multiplayer sessions remain unverified. |

## HLE signature and title checks

The HLE database has 86 library/version entries. D3D8 5455 uses the shared
5558 table plus three supplemental hooks for `SetFlickerFilter`,
`SetSoftDisplayFilter` and `GetDisplayMode`. Runtime patch addresses matched
independent symbols in Otogi and SoulCalibur II. The 77-entry 5455 DSound
table includes XRef-verified voice, buffer, effects-image and listener chains.

`DownloadEffectsImage` now decodes the XDK image and returns guest-readable
code, state, Y and scratch maps in `DSEFFECTIMAGEDESC`; that structure has no
callback field. `GetEffectData` and `SetEffectData` perform bounded accesses
to effect state. The focused probe passed all 30 checks against HLE and its
stored baseline. The host mixer does not execute the downloaded DSP code.

SoulCalibur II retains native DSound by default because its guest APU voices
require the guest library. `CXBX_HLE_DSOUND=1` selects the diagnostic HLE path
without changing its native graphics profile. Forced-HLE input, save and
reload checks passed with matching 16 KiB `sc2_0.dat` and `sc2_1.dat` files,
and a separate 15-second run stayed alive. Otogi resolved all three display
filters and stayed alive for 15 seconds with HLE D3D8 and native DSound; that
diagnostic needs worker-fault survival and has no meaningful rendered frame.
Its forced-DSound diagnostic also reaches native 3D calculator processing.
These runs do not establish complete 5455 graphics or audio compatibility.

XACT 5659 now covers 41 entries, including XRef-linked cue-name lookup and
wave-bank unregister paths. The 5659 `xact_pitch` probe passed all eight guest
checks and all seven audio assertions. Arx Fatalis resolved the new chains at
the independent symbol addresses and stayed alive for 12 seconds. Burnout 2,
whose profile selects native XACT, also stayed alive for 12 seconds.

A fresh MCPX boot-ROM replay cross-checked all 166 instructions and reproduced
`0:1.0+4Ch = 0000FDDEh`, matching the existing retail PCI table. Register
differences seen only in debug-kernel material remain unapplied.

## SDK versions

[The version checker](../../tests/suite/check_sdk_versions.py) compiles
layout assertions for XNet, XInput, D3D push buffers and fixups. It uses
the 5849.17 tools with each installation's headers and libraries. All 13
installations passed 384 guest checks in total. The log identified the
expected XAPILIB table in every run.

| SDK builds tested | XNet startup bytes | Push buffer bytes | Guest checks per installation |
| --- | ---: | ---: | ---: |
| 3729, 3823, 3911 | 11 | 20 | 5 |
| 4361, 4627 | 12 | 20 | 5 |
| 5344 | 12 | 20 | 69 |
| 5558, 5558.2, 5659 | 12 | 24 | 5 |
| 5788 | 12 | 24 | 260 |
| 5849, 5849.17, 5933 | 12 | 24 | 5 |

Every installation ran `xapi_video_config` in a fresh directory. It checked
the standard AV pack, NTSC-M, default video flags, a nondecreasing counter
and its frequency. The checker required 3,375,000 Hz through 3911 and 733,333,333 Hz
for the later builds tested. The push buffer allocation size stays at offset
16 in both layouts. The larger structure adds an interrupt identifier.

For 5344 and 5788 the checker also required both timer functions to be
patched and ran 34 controller checks. The 5788 run added 24 storage and 164
DirectSound voice checks.

The [startup probe](../../tests/suite/sdk/startup_hooks/main.cpp) checked
30 entry points on 5344 and seven on 5788. The checker verified the linked
D3D8 and DSOUND versions in both logs. The 5344 checks covered render and
texture states, fences, listener settings and buffer release. The 5788
checks covered stream pause, buffer position and distances, pixel shader
constants, texture coordinate selection and culling. These checks verify
hook installation without executing the handlers.

Three more checks on 5788 read the guest state arrays through inline
getters. Before CXBX located the arrays, all three returned zero. At HLE
startup, stage 0 now reports `MODULATE`, stage 1 reports `DISABLE` and
`FOGEND` reads as `1.0f`. This probe does not exercise the native GPU path
used by Burnout 2.

The 5788 run also includes seven [default state checks](../../tests/suite/probes/d3d_default_state/main.cpp)
and 16 [device state checks](../../tests/suite/probes/d3d_state/main.cpp).
These cover a diffuse-colored draw with lighting disabled, multisample
mode readback and the viewport transform before and after a size change.
The multisample helper and viewport getter match the 5849 implementations
after accounting for relocations.

Genma Onimusha links XAPILIB 3911, D3D8 3948 and DSOUND 3936. The 3911
SDK guest checks cover XAPI only. Separate host tests check the early
DirectSound speaker mask, packed volume order and default routing.

Van Helsing uses guest-owned Xbox ADPCM buffers. Its profile lets the
game recover the original allocation through a full-buffer lock. An
unwritten block with an invalid step index produces silence for that
block. The [decoder test](../../tests/host/xbox_adpcm.cpp) checks that the
next valid block stays at its original sample offset. The default decoder
still rejects invalid step indices. Both modes reject undersized output.

From the repository root in PowerShell, replace the example paths with
local paths. Repeat `--sdk` for each installation, using the integer build
number even for a point release.

```powershell
python -I tests/suite/check_sdk_versions.py --exe 'C:\build\cxbx.exe' `
    --xdk-tools 'C:\kits\5849.17\XDK' `
    --sdk 5344 'C:\kits\5344\XDK' --sdk 5788 'C:\kits\5788\XDK'
```

## Title comparisons

See the [longer title runs](compatibility.md#sdk-title-checks-on-2026-12-31)
for timed input and the results across 17 XAPILIB builds.

### Earlier short runs

Each title ran for 16 seconds before and after the changes with isolated
data, the same controller sequence and three screenshots. Both runs stayed
alive until the deadline and reached the same last scripted input poll.
Poll numbers describe how far the input script ran. They do not measure
gameplay progress.

| Title | Last scripted poll in both runs |
| --- | ---: |
| NestopiaX 1.3 | 515 |
| SoulCalibur II | 674 |
| Darkwatch | 176 |
| Turok Evolution | 674 |
| Worms 3D | 0 |

Worms 3D only consumed the initial input. In a separate SoulCalibur II
save and reload test, two fresh processes reached the expected checkpoints
and the checker matched both 16 KiB user data files.
