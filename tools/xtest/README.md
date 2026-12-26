# xtest — Xbox conformance suite runner

Builds and runs the probes in `tests/suite/probes/` against an emulator, applies
each probe's self-check verdicts, diffs against per-emulator goldens, and writes a
console report + JUnit XML.

## Usage

```powershell
python xtest.py list                                   # discovered probes
python xtest.py build [probe ...]                      # build XBEs only
python xtest.py run [--emulator cxbx] [--probe NAME]   # build (unless --no-build) + run
python xtest.py run --update-golden                    # snapshot current results as baseline
python xtest.py run --probe nv2a_pfifo `
  --host-channel nv2a --host-channel mmio              # capture decoded host events
python xtest.py run --emulator custom --cmd "emu {xbe} {rundir}"
python xtest.py gate                                   # CI gate: emulator + probes + full suite
```

Options: `--no-build`, `--timeout N`, `--probe NAME` (repeatable),
`--update-golden`, `--capability NAME`, `--all`, `--show-trace`,
`--host-channel NAME` (repeatable), and `--show-host-trace`. Exit code is
non-zero if any probe is not PASS or a requested host capture is malformed
(CI-friendly).

Failed checks are reported with their full `expect=`/`got=` detail (not just the
check name), so a divergence is actionable from the console. `--show-trace` prints
each probe's complete trace after the report for deeper inspection.
`--host-channel` is currently specific to the built-in Cxbx adapter. It enables
the requested runtime channels, captures the binary event stream, validates
continuation groups and per-thread sequences, and writes a decoded text artifact
alongside the normal run outputs. `--show-host-trace` prints that decoded stream.
To inspect a window in `out/<probe>.evt` or compare two producer streams,
see [Inspect host traces](../../docs/how-to/inspect-host-traces.md).

## Configuration — `tools/config.toml`

- Copy `tools/config.toml.example` to `tools/config.toml` and adjust local paths.
  The real config is ignored by git.
- `paths.suite_dir` / `nxdk_dir` / `msys2_bash` — build toolchain locations.
- `emulator.cxbx` — the built-in adapter: `exe`, `run_args` (with `{xbe}`/`{log}`),
  `timeout`, `d_drive` (where the guest `D:` maps, relative to the XBE dir),
  and `build_dir` (the
  emulator's meson/ninja build directory, used by `gate`).

The CXBX adapter requires both a passing trace and a clean launcher exit.
A timeout or nonzero exit fails the run and JUnit case even after a complete
trace. Failed processes cannot update goldens. Only incomplete traces from
clean CXBX exits get a retry. Custom adapters retain their trace-based verdict.

Each attempt gets a separate temporary directory. On timeout, the runner
stops its own launcher. Closing the launcher closes the guest job. Legacy
`kill_names` settings are ignored. Tone checks use the default Windows
endpoint mix unless a different source is requested. That mix includes
other applications. Only `run --keep-audio` saves the selected recording.

To check the guest while another application is playing sound, use

```powershell
uv run python tools/xtest/xtest.py run --all --audio-source process --no-build --timeout 45
```

This mode requires the Cxbx adapter, a configured `build_dir` and
[Windows process loopback](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)
on build 20348 or later. Meson builds `tests/host/process_loopback.exe`
when the SDK provides `audioclientactivationparams.h`. The runner finds
the guest by launcher PID and image name. Attachment counts against the
probe timeout and can miss the beginning of a sound that starts immediately.

Both sources use the same tone checks. Failure to attach, activate or
finish the requested recording fails the audio check. The guest verdict
is still reported. Process capture never switches to the endpoint mix.

## CI — the `gate` command

`python xtest.py gate` is the one-command regression gate, wired into
`.github/workflows/conformance.yml`:

1. Checks generated trace contracts, tests the binary trace decoder, and
   audits kernel thunk ordinals.
2. Configures the emulator build (using the i686 Windows cross file) if `build_dir` has no
   `build.ninja`, then rebuilds it with ninja.
3. Builds every probe XBE.
4. Runs the full suite (`--all`, capability filter bypassed) against the target.
5. Exits non-zero on any failed check, build, probe, or golden comparison.

The gate normally captures the default Windows output mix. To isolate
guest audio on a shared machine, use `python xtest.py gate --audio-source process`.
This uses the same process loopback requirements and tone checks as `run`.

For a mixed XDK build, set `CXBX_XDK_ROOT` to the 5849 SDK and
`CXBX_XDK_4627` to the 4627 SDK. If MSYS2 is installed without Make, run
the following from the project root using Meson with Python 3.15.

```powershell
meson subprojects download msys2-make
$env:CXBX_MSYS2_MAKE = (Resolve-Path 'subprojects/msys2-make/usr/bin/make.exe').Path
```

The gate needs the full local toolchain (meson/ninja + a C++ compiler for the
emulator; MSYS2 make + clang + nxdk for the probe XBEs) with paths set in
`tools/config.toml`, so the workflow targets a self-hosted Windows runner.
GitHub-hosted runners do not have the nxdk toolchain.

## How a run works

1. Build each probe to `probes/<name>/bin/default.xbe` (MSYS2 make + scoop clang).
2. Launch it headlessly via the adapter with a timeout watchdog.
3. Read the probe's `D:\<name>.trace` (for Cxbx, that is `bin/<name>.trace`).
4. Parse `CHK`/`#result`, apply verdicts, diff vs `golden/<emulator>/<name>.golden`.
5. Print a table + write `out/results.xml` (JUnit).

## Adding an emulator adapter

For most emulators the `custom` adapter suffices (no code). For a first-class
adapter, add a class in `xtest.py` mirroring `CxbxAdapter.run(name, timeout) ->
RunResult(trace_path, log_path, exit_code, timed_out)` and select it in
`make_adapter`.
