# Title-run evidence

[Reference](README.md)

`tools/run_title.py` writes `summary.json` beside each `run.log`. It records:

- exact XBE, emulator, profile, and explicit environment overrides;
- guest startup and termination outcome;
- client-area screenshot metrics and capture source;
- the automatically selected representative screenshot;
- exception, fatal, and warning counts;
- `NVCRC|` records and per-frame `NVDRAW|` counts;
- whether the live NV2A overlay produced visible pixels.

New schema 1 summaries additionally record the XBE, launcher and adjacent
runtime DLL hashes, a host identifier, checkout revision and tracked dirty
state, selected effective CXBX options, scenario settings, ordered checkpoints
and 128-swap timing windows when enabled. Checkout state describes the
workspace at launch. Binary hashes identify the actual files selected.

With `--trace-preset` or `--host-channel`, the optional `trace` object records
the requested channels and capture status. For a decoded file it also records
the file and report names, event counts, recorded losses and validation
messages. Capture failures retain the run outcome and include diagnostic
details. See [Inspect host traces](../how-to/inspect-host-traces.md).

`launcher_exit` is null when the runner stopped the launcher.
`log.batch_exit` is the recorded batch exit or null when unavailable.
`log.fatal_lines` retains its historical combined marker count. Use
`log.fatal_messages`, `log.termination_lines` and `stop_reason` to distinguish
cleanup from failures. See [Compare title runs](../how-to/compare-title-runs.md).

The capture helper measures the real Win32 client rectangle. This avoids both
the old hard-coded title-bar offset and false image scores from desktop pixels.

## Visibility threshold

`--until-visible` stops after a frame has at least 1% non-black sampled pixels
and the requested color variation (`--visible-colors`, default 32). This is a
bring-up optimization, not a correctness verdict. Regression gates should use
frame CRCs or golden images.

For collection steps, see [Debug a title](../how-to/debug-title.md).

For replay contracts, see [NV2A capture reference](nv2a-capture.md).
