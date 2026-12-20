# CXBX branding

[Documentation](../README.md)

| Asset | Use |
|---|---|
| [Cube icon](cxbx-icon.svg) | Scalable artwork for the Windows icon and GitHub avatar. |
| [Windows icon](cxbx.ico) | The launcher and runtime share this file. The launcher also displays it on the welcome screen and in the About dialog. |
| [GitHub avatar](cxbx-github.png) | 1024 × 1024 PNG with padding for a circular crop. |
| [Logo for dark backgrounds](cxbx-logo.svg) | Cube and white-and-lime lettering for the [project README](../../README.md) in dark mode. |
| [Logo for light backgrounds](cxbx-logo-light.svg) | Cube and navy lettering for the README in light mode. |

Both [launcher resources](../../Resource/launcher_resources.rc) and
[runtime resources](../../Resource/runtime_resources.rc) embed `cxbx.ico` as
resource 101. When replacing the icon, keep the 16, 20, 24, 32, 40, 48, 64,
96, 128 and 256 pixel sizes in that one file.
