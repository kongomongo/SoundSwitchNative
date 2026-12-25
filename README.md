# SoundSwitch Native (prototype)

A small native C++20/Win32 replacement prototype for the core SoundSwitch workflow.

## Included
- Active playback and recording endpoint enumeration.
- Cycle playback with `Ctrl+Alt+F11`.
- Cycle recording with `Ctrl+Alt+F7`.
- Tray icon: right-click to select a specific endpoint; double-click to cycle playback.
- No .NET runtime, Qt, Electron, or third-party runtime dependency.

## Build (Windows 10/11, Visual Studio 2022)
Install Visual Studio 2022 with **Desktop development with C++** and CMake.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

The executable is `build\Release\SoundSwitchNative.exe`.

## Important limitations
- This is a first native prototype, not a feature-complete port.
- The policy-config COM interface used to set Windows default endpoints is undocumented. It is commonly used by Windows audio utilities, but is not a supported public API and may change between Windows versions.
- The prototype sets all three default roles (Console, Multimedia, Communications).
- Hotkeys are fixed to the original defaults; there is no settings dialog or persistence yet.
- It does not include profiles, notifications, microphone mute, per-app routing, Bluetooth helpers, CLI, or auto-start.
- The source has not been compiled or run on Windows in this environment. Validate on Windows 10 and 11 before relying on it.

## Memory target
The design avoids a managed runtime and stays event-driven. A <=10 MB idle working set is a measurement goal, not a guarantee: Windows version, loaded system DLLs, endpoint drivers, and process working-set trimming affect the reported value. Measure the Release build in Task Manager or Process Explorer after startup and after opening/closing the tray menu.

## License
The upstream SoundSwitch repository is GPL-3.0. This independent prototype is provided under GPL-3.0-or-later; retain the upstream attribution and license notices if you integrate upstream code.
