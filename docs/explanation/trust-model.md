# CXBX trust model

[Explanation](README.md)

## What a title can do

CXBX runs Xbox x86 code directly in a Windows process. Treat an XBE, an ISO
containing a boot XBE, and an exported executable like any other program
you install. Use trusted sources and a standard Windows account. The guest
can read or change files and use other resources available to that account.
Anyone who needs isolation must provide it outside CXBX.

The launcher asks for acknowledgement before the first interactive launch.
The command-line batch runner is unattended. Its caller is responsible for
choosing the input. Acknowledgement records a user decision about the warning.
It does not establish a title's origin or integrity.

## What the launcher controls

| Boundary | Control | Limit |
|---|---|---|
| Opening a document | The launcher checks the XBE and disc layout before conversion. Disc files are read through a document-owned cache. | Parsing and artwork decoding run in the launcher. Use trusted media even when browsing. |
| Guest startup | The launcher prepares the child suspended, supplies a per-launch settings snapshot, and limits explicit handle inheritance to its mapping. | Windows uses the caller's security context. Guest code runs with those permissions. |
| Guest file APIs | HLE translates drive-relative names and checks directory handles against mapped roots. | This governs emulated file calls. Native code can use host APIs independently. |
| Process lifetime | The child belongs to a kill-on-close Windows job. Exit and timeout paths close the owning handle. | Forced termination can lose unsaved progress. Close games normally whenever possible. |
| Diagnostics | Diagnostic captures follow the selected run and probe settings. Audio probes measure the entire render endpoint. | Captures may include title memory, identifying paths or unrelated audio. Review artifacts before sharing them. |

Temporary launches use separate directories. Save data and per-title caches
outlive the child. Saving a disc's XBE separately switches its data directory
to the new location. See [launcher behavior](../reference/launcher.md).

## Isolation options

The job object controls the guest lifetime. The optional
[`CXBX_GUEST_RESTRICTED=1` mode](../reference/launcher.md) adds a
[one-process limit](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-jobobject_basic_limit_information)
and selected [Windows UI restrictions](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-jobobject_basic_ui_restrictions).
The guest retains access to files and network resources under the same
Windows account. These limits apply only to launches through CXBX.

The launcher and guest both
process title data. When separation from the host is required, place the
whole launcher and its inputs in a disposable virtual machine. Keep input
media read-only, save to a private writable directory inside the VM, and
disable networking, clipboard sharing and writable host shares. Export only
reviewed results. Check graphics, input and sound inside that environment
before using it for compatibility measurements.

[Windows Sandbox](https://learn.microsoft.com/en-us/windows/security/application-security/application-isolation/windows-sandbox/)
is a candidate for short sessions. Its [configuration settings](https://learn.microsoft.com/en-us/windows/security/application-security/application-isolation/windows-sandbox/windows-sandbox-configure-using-wsb-file)
need explicit changes for networking and clipboard redirection. A dedicated VM
is a better fit for persistent saves or a repeatable driver configuration.
Neither environment was validated for CXBX here.

A future [AppContainer](https://learn.microsoft.com/en-us/windows/win32/secauthz/appcontainer-isolation)
launcher would need explicit access to title files, private storage and the
launch mapping. Test startup, rendering, audio, input, failure cleanup and
access denial outside the selected directories before offering that mode.
It would still leave launcher-side document parsing outside the guest boundary.

## Verification

A successful game launch establishes compatibility only for the path tested.
Check file mapping and process cleanup separately. For changes to startup,
exercise a trusted, self-terminating probe through both launch paths. Confirm
that cancelling the trust prompt leaves the document open, and cancelling an
exit leaves the running child intact. For batch runs, verify the exit code
as well as the trace. Keep private captures out of public CI artifacts.

See Microsoft's [process creation](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa)
and [job object](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects)
documentation for the Windows contracts.
