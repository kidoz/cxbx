# Xbox SDK compatibility checks

[Reference](README.md) ? [Game compatibility](compatibility.md)

## Windows release checks on 2026-12-31

The release build passed 113 host tests with GPU testing enabled. The guest
run passed 1,142 checks in 40 probes. Process audio capture passed another
73 checks. The `ds_distance` probe passed its assertions without a stored
baseline. These results describe the tested paths on one Windows machine.

| Area | Observed behavior | Coverage limit |
| --- | --- | --- |
| D3D8 push buffers | A fixup changed the recorded draw to green. Replaying the original produced white. Invalid ranges were rejected. | Host-recorded CPU shader draws support changes to inline data and array elements. Changing command structure or resource bindings remains unsupported. |
| Vulkan fences | Two successive fences had different handles. After a fence wait, readback returned the expected pixel before the explicit idle wait. | One batch can be in flight. Readback can also synchronize. The test allows immediate completion. |
| Controller output | USB control and interrupt output use the same six-byte XID report decoder. Host tests checked both 16-bit motor values, reset and malformed reports. | Tests used injected input and did not measure physical vibration. |
| Utility drives | Boot flags control mounting and formatting. The 5849 guest swapped N: and Z: both ways. A host relaunch retained the selected primary cache. | Invalid secondary mount sequences fail with `ERROR_NOT_READY`. A failed format can leave partial cleanup. |
| XMV | Eight decoded frames had increasing timestamps. After reset the clock advanced across four frames with the audio stream selected. | Short playback does not establish long-term audio and video alignment. |
| XACT | The [5849 source and control tests](xact-hle.md) covered pitch limits, unknown names, invalid ranges and cue ownership. | The probe checks return values. It does not measure source pitch acoustically. |
| XNet | Both 5849 startup variants enforced a two-socket limit, reported 8 KiB receive and 16 KiB send buffers, and accepted a replacement socket after close. | These are local socket checks. Other settings such as QoS are retained for future services. |

## SDK versions

[The version checker](../../tests/suite/check_sdk_versions.py) compiles
layout assertions for XNet, XInput, D3D push buffers and fixups. It then
builds and runs `xapi_video_config` in a fresh directory for each installation.
The three guest checks cover the standard AV pack, NTSC-M and default
video flags. The run used one 5849.17 toolchain with each SDK's own headers
and libraries.

| SDK builds tested | XNet startup bytes | Push buffer bytes | XAPILIB table in the log |
| --- | ---: | ---: | --- |
| 3911 | 11 | 20 | Found |
| 4361, 4627 | 12 | 20 | Found |
| 5344 | 12 | 20 | Skipped |
| 5558, 5558.2, 5659 | 12 | 24 | Found |
| 5788 | 12 | 24 | Skipped |
| 5849, 5849.17, 5933 | 12 | 24 | Found |

All 11 installations passed. The two skipped tables mean the video results
alone cannot confirm HLE dispatch. The later push buffer adds a trailing
interrupt identifier. The allocation size stays at offset 16 in both layouts.

From the repository root in PowerShell, replace the example paths with
local paths. Repeat `--sdk` for each installation, using the integer build
number even for a point release.

```powershell
python -I tests/suite/check_sdk_versions.py --exe 'C:\build\cxbx.exe' `
    --xdk-tools 'C:\kits\5849.17\XDK' `
    --sdk 3911 'C:\kits\3911\XDK' --sdk 5849 'C:\kits\5849.17\XDK'
```

## Title comparisons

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
