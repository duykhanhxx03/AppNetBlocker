# AppNetBlocker

**Cut the network access of one Windows application — and the processes it starts — without touching anything else.**

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
![Platform: Windows 11 x64](https://img.shields.io/badge/platform-Windows%2011%20x64-0078D4)
![Language: C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)

AppNetBlocker is a small native Windows utility that blocks inbound, outbound, or all network traffic of a chosen
application. It uses the Windows Filtering Platform (WFP) directly, needs no kernel driver, and has a WinUI 3
interface that follows the Windows 11 Fluent design language.

*Tiếng Việt: [README.vi.md](README.vi.md)*

> **Note:** the user interface is currently in Vietnamese only.

## Features

- **Per-application blocking** — pick a running application from a list (windowed apps first, searchable) or browse to any `.exe`.
- **Direction control** — block outbound connections, inbound connections, or both.
- **Child processes** — executables started by a blocked application are detected and blocked too. Choose between
  *executables inside the application's folder* (default), *every child process*, or *none*. Individual child
  executables can be excluded.
- **Localhost option** — loopback traffic stays allowed by default, because many applications talk to themselves over `127.0.0.1`.
- **Persistent rules** — rules can stay in force while AppNetBlocker is not running and across reboots.
- **Runs in the tray** — closing the window keeps the watcher alive; optional start with Windows.
- **Clean removal** — one command (or the uninstaller) removes every filter the tool ever added.
- **No driver, no service** — only user-mode WFP filters owned by a dedicated provider and sublayer.

## How it works

For every blocked executable AppNetBlocker adds `BLOCK` filters, matched on the application identity
(`FWPM_CONDITION_ALE_APP_ID`), at these WFP layers:

| Direction | Layers |
|-----------|--------|
| Outbound  | `FWPM_LAYER_ALE_AUTH_CONNECT_V4` / `_V6` |
| Inbound   | `FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4` / `_V6` |

When the localhost option is on, the filters carry an extra condition so that loopback traffic is not matched.

User-mode WFP can match on an executable's **path**, not on a process ID. Child processes are therefore handled by
watching the process tree and adding filters for the executables found in it:

- an ETW session on `Microsoft-Windows-Kernel-Process` reports every process start, including very short-lived ones;
- a process snapshot every 300 ms covers processes that were already running and acts as a fallback.

Executables learned this way are saved with the rule, so they are blocked from the first packet the next time they start.

## Limitations

Please read these before relying on the tool.

- **First launch of a new child executable can leak.** A child executable that has never been seen before may connect
  before its filter exists. In testing, a short-lived child (`curl`) completed one full request on its first run and was
  blocked from the second run on. A kernel-mode WFP callout driver would be required to close this gap.
- **Rules follow the file, not the process.** A blocked child executable is blocked wherever it runs. In
  *every child process* mode, a shared program started by the application (a browser, `cmd.exe`,
  `msedgewebview2.exe`, …) loses network access system-wide until you exclude it in the child list.
- **New child executables are only discovered while AppNetBlocker is running** (the tray counts).
- **DNS still resolves.** Name resolution is performed by the Windows DNS Client service on the application's behalf;
  the connections themselves are blocked.
- **Out of scope:** Store (UWP/MSIX container) apps and traffic that a system service performs for an application.
- **Not a security boundary.** An application running with administrator rights can remove the filters.
- A handful of critical system executables (`svchost.exe`, `lsass.exe`, …) are never added automatically as children.

## Requirements

- Windows 11, x64. Developed and tested on Windows 11 only; Windows 10 is untested.
- Administrator rights (required to add WFP filters).
- [Windows App Runtime 1.7](https://learn.microsoft.com/windows/apps/windows-app-sdk/downloads). If it is missing, the
  application offers to open the download page on first start.

## Building

Prerequisites: Visual Studio 2022 with the **Desktop development with C++** workload (MSVC, Windows SDK, CMake, Ninja).
The UWP/XAML tooling is **not** needed.

```bat
build.bat
```

The output is in `build\`:

```
AppNetBlocker.exe
Microsoft.WindowsAppRuntime.Bootstrap.dll    (must stay next to the exe)
```

Pass CMake options through the script, for example `build.bat -DANB_ASINVOKER=ON` for a development build that does not
request elevation (the UI works, blocking does not).

### Notes on the build

- The UI is WinUI 3 written with C++/WinRT. There is no XAML compiler step: the markup lives in
  [`src/main.cpp`](src/main.cpp) and is loaded at run time with `XamlReader`.
- C++/WinRT projection headers are generated at configure time from the metadata in
  [`third_party/windowsappsdk`](third_party/windowsappsdk) using the `cppwinrt.exe` that ships with the Windows SDK.
- The application is unpackaged and framework-dependent; the bootstrapper DLL locates the Windows App Runtime at start-up.

## Installing

After building:

```bat
install.bat
```

This asks for elevation and then:

- copies the program to `%ProgramFiles%\AppNetBlocker`,
- adds a Start Menu shortcut,
- registers an entry under **Settings → Apps → Installed apps**.

Installing to `Program Files` matters: the optional *start with Windows* task runs elevated, so the executable it
points to should not be writable by standard users.

To uninstall, use **Installed apps**, or run `uninstall.ps1` from the install folder. Uninstalling removes all filters,
the logon task, the shortcut, the configuration and the program files.

## Usage

1. Start AppNetBlocker and choose **Chặn một ứng dụng** to pick a running application, or **Duyệt file .exe** to browse.
2. Select the rule to adjust direction, the localhost option and how child processes are handled.
3. Use the switch on each row to turn a rule on or off without deleting it.

The window's close button sends the application to the tray. **Thoát** (in the window or the tray menu) quits it.

### Command line

| Option | Effect |
|--------|--------|
| `--tray` | Start hidden in the tray. |
| `--config <file>` | Use another configuration file. Such an instance runs alongside the normal one. |
| `--cleanup` | Remove every filter, the WFP provider/sublayer and the logon task, then exit. |
| `--quiet` | With `--cleanup`: no message box. |

Configuration is stored in `%ProgramData%\AppNetBlocker\config.ini`.

## Project layout

```
src/
  main.cpp       WinUI 3 user interface, tray, command handling
  wfp.cpp        Windows Filtering Platform: provider, sublayer, filters
  tracker.cpp    Child-process discovery (ETW + process snapshots)
  config.cpp     Configuration file
  common.h       Shared model and declarations
res/             Icon, manifest template, version resource
installer/       Install / uninstall scripts
test/            Test scripts and their helper programs
third_party/     Windows App SDK metadata, headers and bootstrapper
```

## Testing

There is no automated CI. Two PowerShell scripts exercise a real build; both must run **as administrator**, use copies of
`curl.exe` / `cmd.exe` in `%TEMP%`, and clean up after themselves.

| Script | What it covers |
|--------|----------------|
| `test\smoke-test.ps1` | Direction, child executables, persistence and `--cleanup`, driven through configuration files. |
| `test\gui-test.ps1` | Drives the real controls through UI Automation and checks the effect on actual connections. |

`gui-test.ps1` needs two helper programs built into `%TEMP%\AppNetBlockerTest\bin` first; the `cl` command is at the top
of [`test/listen.c`](test/listen.c) and [`test/quick.c`](test/quick.c).

Do not run the tests while a real instance has rules you care about: they share the same WFP provider and remove its filters.

## Contributing

Issues and pull requests are welcome. Useful directions:

- a kernel-mode callout driver for true per-process blocking,
- UI localisation (English first),
- remembering window size and position,
- a packaged installer and signed releases.

Please keep changes focused, describe how you tested them, and note anything you could not test.

## Third-party components

[`third_party/windowsappsdk`](third_party/windowsappsdk) contains files from the Microsoft Windows App SDK 1.7 and the
WebView2 SDK (metadata, headers, the bootstrapper library and DLL). They are © Microsoft Corporation and distributed
under Microsoft's licence terms, included as `LICENSE.txt` and `LICENSE-WebView2.txt` in that folder — not under this project's licence.

## Licence

AppNetBlocker's own source code is released under the [MIT License](LICENSE).
