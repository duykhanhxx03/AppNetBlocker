# AppNetBlocker

Block the network access of one Windows application and of the processes it starts.

[![Build](https://github.com/duykhanhxx03/AppNetBlocker/actions/workflows/build.yml/badge.svg)](https://github.com/duykhanhxx03/AppNetBlocker/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

AppNetBlocker is a Windows utility that blocks inbound traffic, outbound traffic, or both for an application you
choose. It adds filters through the Windows Filtering Platform (WFP) from user mode, so there is no kernel driver to
install. The interface is WinUI 3 and is currently in Vietnamese only.

Tiếng Việt: [README.md](README.md)

![Main window: the list of blocked applications and the settings of the selected one](docs/screenshots/main.png)

![Picker for a running application, with a search box](docs/screenshots/picker.png)

## Features

- Pick the application from a list of running programs (programs with a window come first, and the list is searchable),
  or browse to any `.exe`.
- Block outbound connections, inbound connections, or both.
- Executables started by a blocked application are detected and blocked as well. You choose whether that covers
  executables inside the application's folder (the default), every child process, or none. Any child executable can be
  excluded individually.
- Loopback traffic stays allowed by default, because many applications talk to themselves over `127.0.0.1`. You can turn
  that off per rule.
- Rules can stay in force while AppNetBlocker is closed and after a reboot.
- Closing the window leaves the program in the tray so it keeps watching for child processes. It can start with Windows.
- `--cleanup`, or the uninstaller, removes every filter the program has added.

## How it works

For every blocked executable AppNetBlocker adds `BLOCK` filters matched on the application identity
(`FWPM_CONDITION_ALE_APP_ID`) at these WFP layers:

| Direction | Layers |
|-----------|--------|
| Outbound  | `FWPM_LAYER_ALE_AUTH_CONNECT_V4` / `_V6` |
| Inbound   | `FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4` / `_V6` |

When the localhost option is on, each filter has a second condition that excludes loopback traffic. All filters belong
to one provider and one sublayer, which is how the program finds and removes them later.

User-mode WFP can match on the path of an executable but has no condition for a process ID. To cover child processes,
AppNetBlocker watches the process tree and adds filters for the executables it finds there. An ETW session on
`Microsoft-Windows-Kernel-Process` reports every process start, including processes that exit within milliseconds. A
process snapshot every 300 ms picks up processes that were already running and still works if the ETW session cannot be
started.

Executables found this way are saved with the rule, so the next time they start their filters already exist.

## Limitations

- A child executable that has never been seen before can connect before its filter exists. In testing, `curl` started
  as a child completed one full request on its first run and was blocked from the second run on. Closing this gap would
  take a kernel-mode WFP callout driver.
- A rule applies to a file wherever it runs. In "every child process" mode, a shared program that the application
  starts (a browser, `cmd.exe`, `msedgewebview2.exe`) loses network access for the whole system until you exclude it in
  the child list.
- New child executables are only discovered while AppNetBlocker is running. Sitting in the tray counts.
- DNS names still resolve. The Windows DNS Client service does the lookup on the application's behalf, and only the
  connections that follow are blocked.
- Store apps (UWP and MSIX containers) are not covered, and neither is traffic that a system service sends for an
  application.
- A program running as administrator can delete the filters, so this does not contain software you do not trust.
- `svchost.exe`, `lsass.exe` and a few other system executables are never added automatically as children, because
  blocking them would cut networking for all of Windows.

## Requirements

- Windows 11, x64. I developed and tested it on Windows 11 and have not tried Windows 10.
- Administrator rights, which WFP requires for adding filters.
- [Windows App Runtime 1.7](https://learn.microsoft.com/windows/apps/windows-app-sdk/downloads). If it is missing, the
  program offers to open the download page when it starts.

## Building

You need Visual Studio 2022 with the "Desktop development with C++" workload, which brings MSVC, the Windows SDK, CMake
and Ninja. The UWP and XAML tooling is not required.

```bat
build.bat
```

The output goes to `build\`:

```
AppNetBlocker.exe
Microsoft.WindowsAppRuntime.Bootstrap.dll
```

Keep the DLL next to the exe. The script passes extra arguments on to CMake. `build.bat -DANB_ASINVOKER=ON` produces a
development build that does not ask for elevation, in which the interface works and blocking does not.

The interface is written with C++/WinRT and has no XAML compiler step. The markup is in [`src/main.cpp`](src/main.cpp)
and is parsed at run time with `XamlReader`. CMake generates the C++/WinRT headers at configure time from the metadata
in [`third_party/windowsappsdk`](third_party/windowsappsdk), using the `cppwinrt.exe` from the Windows SDK. The program
is unpackaged and framework-dependent, and the bootstrapper DLL locates the Windows App Runtime at start-up.

## Installing

After building, run:

```bat
install.bat
```

It asks for elevation, copies the program to `%ProgramFiles%\AppNetBlocker`, adds a Start Menu shortcut and registers
an entry under Settings > Apps > Installed apps.

The "start with Windows" option creates a scheduled task that runs elevated. Standard users cannot write to
`Program Files`, so they cannot replace the executable that task launches. Running the program from a build folder
does not give you that protection.

To uninstall, use Installed apps or run `uninstall.ps1` from the install folder. This removes all filters, the logon
task, the shortcut, the configuration and the program files.

## Usage

1. Start AppNetBlocker and choose "Chặn một ứng dụng" to pick a running application, or "Duyệt file .exe" to browse.
2. Select a rule to change its direction, the localhost option, and how child processes are handled.
3. Use the switch on a row to turn that rule off and on without deleting it.

The window's close button sends the program to the tray. "Thoát", in the window or in the tray menu, quits it.

### Command line

| Option | Effect |
|--------|--------|
| `--tray` | Start hidden in the tray. |
| `--config <file>` | Use another configuration file. An instance started this way runs alongside the normal one. |
| `--cleanup` | Remove every filter, the WFP provider and sublayer, and the logon task, then exit. |
| `--quiet` | With `--cleanup`, show no message box. |
| `--demo` | Interface only: rules look applied but no filter is created. For screenshots and UI work. |

The configuration is stored in `%ProgramData%\AppNetBlocker\config.ini`.

## Project layout

```
src/
  main.cpp       WinUI 3 interface, tray icon, command handling
  wfp.cpp        Windows Filtering Platform: provider, sublayer, filters
  tracker.cpp    Child-process discovery (ETW and process snapshots)
  config.cpp     Configuration file
  common.h       Shared model and declarations
res/             Icon, manifest template, version resource
installer/       Install and uninstall scripts
test/            Test scripts and their helper programs
third_party/     Windows App SDK metadata, headers and bootstrapper
```

## Testing

GitHub Actions builds the project on every push and pull request and keeps the executable as an artifact. CI does not run the tests, because they need administrator rights and a real network and they change firewall filters. Two PowerShell scripts test a real build by hand. Both have to run as administrator, work on copies of
`curl.exe` and `cmd.exe` in `%TEMP%`, and remove what they created.

| Script | What it covers |
|--------|----------------|
| `test\smoke-test.ps1` | Direction, child executables, persistence and `--cleanup`, set up through configuration files. |
| `test\gui-test.ps1` | Operates the controls through UI Automation and checks the effect on real connections. |

`gui-test.ps1` needs two helper programs built into `%TEMP%\AppNetBlockerTest\bin` first. The `cl` command for each is
at the top of [`test/listen.c`](test/listen.c) and [`test/quick.c`](test/quick.c).

The tests use the same WFP provider as an installed copy and delete its filters, so do not run them while you have
rules you want to keep.

## Contributing

Issues and pull requests are welcome. Work that would help most:

- a kernel-mode callout driver, for blocking by process and closing the first-launch gap,
- an English interface,
- remembering the window size and position,
- a packaged installer and signed releases.

In a pull request, say how you tested the change and what you could not test.

## Third-party components

[`third_party/windowsappsdk`](third_party/windowsappsdk) holds files from the Microsoft Windows App SDK 1.7 and the
WebView2 SDK: metadata, headers, and the bootstrapper library and DLL. Microsoft owns them and licenses them under the
terms in `LICENSE.txt` and `LICENSE-WebView2.txt` in that folder. The MIT licence below does not apply to them.

## Licence

AppNetBlocker's own source code is released under the [MIT License](LICENSE).
