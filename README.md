# v-desktop-selector

A tiny Win32 tray app that adds virtual desktop switcher buttons to the Windows taskbar.

- Uses the current Windows system accent color and updates automatically when it changes.
- Dynamically adds or removes buttons when virtual desktops are created or deleted.
- Hides automatically for fullscreen apps and auto-hidden taskbars.
- Optional right alignment, saved across restarts, positions the buttons before the notification area.

## Build (CMake)

```powershell
cmake -S . -B build
cmake --build build --config Release
```

The executable is produced at `build/Release/v-desktop-selector.exe` (or `build/v-desktop-selector.exe` for single-config generators).
