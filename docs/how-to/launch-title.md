# Launch an Xbox title

[How-to guides](README.md)

Prerequisites: a [built CXBX](build.md), a Windows desktop for the GUI with a
Vulkan 1.3 graphics driver, and either an XBE with its title data or an
original Xbox disc image. Use your own trusted game files.
Run commands from the repository root.

## Launch from the GUI

```powershell
$buildDir = 'C:/cxbx-work/build'
meson devenv -C $buildDir cxbx
```

1. Choose **Open game…** or press **Ctrl+O** and select an `.xbe`, `.iso` or
   `.xiso` file. You can also drop the file on the launcher or select it
   from the library. Press **Ctrl+F** to search by file or folder name.
1. Check the title banner. To limit the title to 64 MB or switch it between
   debug and retail, tick its checkbox. The banner then shows **Modified**.
   For an ISO, leave changes in memory to keep playing from the disc.
   **Save as…** writes a standalone XBE and switches to its folder.
1. Choose **Play** or press **F5**.

The guest runs in its own process and render window, and the launcher shows a
notice that emulation is running. Closing that window stops the guest; the
launcher reports its exit code. Closing the launcher while a guest is running
asks you to **Stop emulation and exit** or **Cancel**. Save game progress
before exiting. The first GUI launch also asks you to confirm that you trust
the title. Cancel keeps the document open without running it.

If launch fails, an error bar names the failure and the **Log** drawer opens
with the details. Use **Settings** to configure video and controller mapping;
Cancel discards the settings working copy. See
[Launcher reference](../reference/launcher.md) for every menu action, the log
drawer, and path constraints.

## Launch from a script

```powershell
$buildDir = 'C:/cxbx-work/build'
meson devenv -C $buildDir cxbx --run 'C:/xbox-titles/example/default.xbe' --log 'C:/cxbx-work/session-output.txt'
meson devenv -C $buildDir cxbx --run 'C:/xbox-titles/Example.iso' --log 'C:/cxbx-work/disc-output.txt'
```

Use an existing parent directory and an absolute log path: the runtime child
resolves relative log paths from its working directory. Wait for the command
to finish and inspect its exit code and log. See
[Automation](../reference/launcher.md#automation) for exit-code meanings.

An Xbox ISO needs an XDVDFS game partition with `default.xbe` in its root.
Keep the image available and allow free space in the Windows temporary
directory for the files the game opens. See [Xbox disc images](../reference/launcher.md#xbox-disc-images).

If startup fails, use [Collect and narrow down a title failure](debug-title.md).
A black render window with `VULKAN| presenter bring-up failed` in the log
means no usable Vulkan device was found; the guest keeps running without
rendering (see [Vulkan host backend](../explanation/vulkan-backend.md)).
