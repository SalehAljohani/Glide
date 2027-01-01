# Glide

> [!NOTE]
> **AI disclaimer:** Glide was built with the help of AI coding tools (Claude).
> The code was reviewed and tested by the maintainer, but please report anything that looks off in
> [Issues](https://github.com/SalehAljohani/Glide/issues).

A small native dock that replaces the Windows taskbar, on the edge you like: left, right, top or bottom.
It stays hidden until you push the mouse against that edge, on any of your screens, then glides in.

- **Lightweight:** one ~420 KB exe (C++ / Win32 / GDI+ / DWM) plus a small crash helper, no runtime to install.
  While hidden it uses **0 CPU**: no timers and no polling, it only wakes on OS events.
  Measured working set while hidden: about 3 MB.
- **Look:** acrylic blur, rounded glass panel with a soft shadow, labels with a pointer.
  Icons are fetched at the exact size they are drawn, so they stay pixel-sharp.
  Only the icon under the mouse grows. Animations are synced to the display refresh.
  Follows Windows dark/light mode and your accent colour.

## Install

Download the latest build from [Releases](https://github.com/SalehAljohani/Glide/releases):

- **`Glide-<version>-setup.exe`**: installs for your user only (no admin prompt), adds a Start menu entry
  and can start Glide when you sign in. Uninstall from Settings → Apps.
- **`Glide-<version>-portable.zip`**: unzip anywhere and run `Glide.exe`. Turn on "Start with Windows" in its settings if you want.

**Updating:** download the new `setup.exe` and run it. It closes Glide, replaces it in place and starts it again;
your pins and settings are kept.

Needs Windows 11 (x64). Windows SmartScreen may warn because the exe isn't code-signed: choose **More info → Run anyway**.

## Using it

| Where | Click | Right-click | Other |
|---|---|---|---|
| The dock's screen edge | (hover) shows the dock | | **Win + `** toggles it from the keyboard. Over a fullscreen app, hold the pointer at the edge a moment |
| Start logo | Start menu (opens where the Windows taskbar is, see below) | power-user menu, Task Manager, Settings, Taskbar settings | |
| App icon | open; if open, focus it; if focused, minimise; several windows: cycle | recent files, new window, run as admin, keep in / remove from dock, move it along the dock, open file location, close all windows, **End task** (force-ends the app and its helper processes right away, also when it only runs in the tray) | middle-click or Shift+click: new window. Hover: live window previews (click to switch, × or middle-click to close) |
| Downloads (and any pinned folder) | recent-files stack, newest first | open, remove, move | right-click a file in the stack: open / show in folder |
| Recycle Bin | open | empty (Windows asks first) | |
| Network / Bluetooth / Speaker | control centre: Wi-Fi on/off and networks, Ethernet status, Bluetooth on/off, volume slider, mute, output device | the matching Settings page | scroll on the speaker: volume |
| Background apps (grid icon, with a count) | list of apps in the notification area | | click a row: the app's own click action; right-click a row: the app's own menu (Quit…) |
| Clock | calendar and notifications | Date and time settings | |

- **Running apps:** a dot means running, and a pill marks the app in front.
  Apps that are open but not pinned appear under the first divider.
- **Attention:** when an app flashes for attention (for example a Discord message), its dot turns orange.
  While the dock is hidden, a small orange marker pulses on the screen edge at that app's place for a few
  seconds, then goes away so nothing static stays lit (safe for OLED screens).
- **Drag and drop:**
  - Drag a file onto an app to open it there.
  - Hold a dragged file over a running app to bring that app's window forward.
  - Drop an `.exe`, a shortcut or a folder on an empty part of the dock to pin it.
- **Wi-Fi networks:** saved networks connect directly. A new network opens Windows' own network list so it can ask for the password.

## Settings and quitting

Glide has its own icon in the background-apps list. Click it, or right-click the dock → **Glide**, for:
magnify, previews, hide the Windows taskbar, show on every screen, start with Windows and **Quit Glide**.

**Appearance…** there opens a panel where every choice applies right away:

| | |
|---|---|
| Material | **Glass** (see-through blur), **Frosted** (blur you can hardly see through) or **Solid** (plain; black in dark mode) |
| Colours | follow Windows, dark or light |
| Accent | the Windows one, blue, amber or rose |
| Size | 85% to 150%, for icons, text, panels and menus together |
| Font | the Windows one, or another that your PC has |
| Position | left, right, top or bottom |

The settings file is `%APPDATA%\Glide\glide.ini`. Use "Edit settings file…" and then "Reload settings".
That file also has `ShowDelay` and `HideDelay` (ms) and the pin list, and takes any `Size` from 70 to 200,
any installed `Font`, and an `Accent` like `#2f6fed`.
On first run Glide takes over the pins from the old `%APPDATA%\Perch\perch.ini`.

Glide adds itself to the Start menu, so you can start it again from there.

## The Windows taskbar

Put the Windows taskbar on the same edge as the dock if your Windows offers it (Settings → Personalization →
Taskbar → Taskbar behaviors). Then Start, Search and Quick Settings open next to the dock.

While Glide runs it hides the real taskbar and gives its strip back to your windows, so maximised windows reach the edge.
With several screens it does that on each of them, and the dock comes out on whichever screen you push. Turn off
**Show on every screen** to keep the dock on the main screen and the normal taskbar on the others.
It brings both back when it quits. If it crashes or is ended from Task Manager, `GlideGuard.exe`, a small helper that
sleeps until Glide is gone, brings them back instead. Keep it next to `Glide.exe`. If the taskbar is ever missing while
Glide isn't running, run `GlideGuard.exe` yourself.

## Build

```
build.cmd                       # needs VS 2022 Build Tools (C++) and the Windows SDK; makes Glide.exe and GlideGuard.exe
Glide.exe --quit                # closes the running dock cleanly and restores the taskbar
tools\rebuild-and-restart.ps1   # dev loop: quit, rebuild, start
tools\gen-icons.ps1             # regenerates src\icons.h from Fluent UI System Icons SVGs
```

Running `Glide.exe` again while it's already running just shows the dock. `Glide.exe --appearance` opens the appearance panel too.

Limits: emoji in window titles are left out (GDI+ cannot draw them).

## Licence

Glide is free and open source under the [MIT licence](LICENSE): anyone can use, change and share it.
Icons: [Fluent UI System Icons](https://github.com/microsoft/fluentui-system-icons), also MIT (see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)).
