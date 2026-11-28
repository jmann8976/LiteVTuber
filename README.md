# LiteVTuber

[![Support on Ko-fi](https://img.shields.io/badge/Support%20on-Ko--fi-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/creaturesdigital)

Lightweight native Windows VTuber desktop app (~60–110 MB RAM standalone / ~100–145 MB with OBS Game Capture @ 60 FPS, depending on avatar resolution & GPU driver) with zero external runtime dependencies, built in native C++17 / Win32 / OpenGL / WASAPI / WebSockets / WinHTTP.

## Screenshots

<table>
  <tr>
    <td align="center"><b>Desktop Avatar Window (HUD On)</b><br/><img src="docs/screenshots/avatar-hud.jpg" alt="LiteVTuber Desktop Window with HUD" width="440"/></td>
    <td align="center"><b>Clean OBS Capture Mode (HUD Off)</b><br/><img src="docs/screenshots/avatar-clean.jpg" alt="LiteVTuber Clean Transparent Window" width="440"/></td>
  </tr>
  <tr>
    <td align="center"><b>Live Config Dashboard &amp; Back FX</b><br/><img src="docs/screenshots/config-main.jpg" alt="LiteVTuber Live Config Dashboard" width="440"/></td>
    <td align="center"><b>Seat &amp; Props + OBS Quick Reference</b><br/><img src="docs/screenshots/config-seats-help.jpg" alt="LiteVTuber Seats and OBS Quick Reference" width="440"/></td>
  </tr>
  <tr>
    <td align="center"><b>Visual Layer Alignment Studio</b><br/><img src="docs/screenshots/config-layer-studio.jpg" alt="LiteVTuber Visual Layer Alignment Studio" width="440"/></td>
    <td align="center"><b>PC Webcam &amp; Android USB Face Tracker</b><br/><img src="docs/screenshots/face-tracker.png" alt="LiteVTuber Face Tracker" width="440"/></td>
  </tr>
</table>

## Features
- **Universal Avatar Engine:** Supports single-PNG PNGTubers and full modular multi-layer avatars (`body`, `head`, `back_hair`, `bangs`, `neck_filler`, `eyebrows`, `glasses`, `blush`, `props_overlay`, split/paired eyes, and 11 mouth expressions including `Eh`, `Ee`, and `F/V` visemes) with automatic transparent-margin trimming and configurable front-to-back layer order.
- **Visual Layer Alignment Studio:** Drag & drop PNGs or folders directly into Live Config (`http://localhost:8765/config`), auto-map filenames, zoom/align layers interactively, preview expressions live, and switch/rename/duplicate avatars in one click.
- **Browser & Phone Face Tracking:** Built-in MediaPipe Face Landmarker works directly on your **PC webcam (keeps tracking even when you switch browser tabs!)** or an **Android phone over USB**.
- **Voice Lip-Sync, Moods & Animated Back FX:** Native WASAPI Microphone & Desktop Stream Loopback audio with Voice-Focus bandpass filter, optional head-to-body motion linking, 5 mood presets, customizable **Animated Back FX** (wings, tails, ribbons, flames, neon tentacles, or any 1–5 custom PNGs in `assets/fx/`), and customizable seats/props.
- **One-Click Auto-Updates:** Automatically checks GitHub Releases and updates in place while preserving your avatars and saved settings.

## Quick Start
1. Double-click **`LiteVTuber.exe`**.
2. **Right-click** the avatar window (or press **`C`**) to open **Live Config** (`http://localhost:8765/config`).
3. Click and drag anywhere on the avatar canvas to move the window; resize freely (window size and Always On Top save automatically).
4. Click **Face Tracker** in Live Config (or visit `http://localhost:8765`) for webcam or Android USB face tracking.

## Hotkeys
| Key / Action | Description |
| :--- | :--- |
| **`Right-Click`** | Full menu (Open Config, Switch Avatar, Audio, BG, Moods, Always On Top, Updates) |
| **`Left-Drag`** | Move the avatar window from anywhere on the canvas |
| **`C`** | Open Live Config & Layer Alignment Studio (`http://localhost:8765/config`) |
| **`M`** | Toggle **STREAM LOOPBACK** ↔ **MICROPHONE** |
| **`V`** | Toggle **Voice-Focus Bandpass Filter** (280–3400 Hz) |
| **`Up` / `Down`** | Adjust audio gain / sensitivity |
| **`1` – `5`** | Moods: `1` Normal, `2` Happy/Blush, `3` Hyped, `4` Cozy, `5` Chaos |
| **`T`** | Toggle Animated Back FX ON / OFF |
| **`B`** | Cycle background: **Dark Preview** → **Transparent (OBS)** → **Chroma Green** |
| **`H`** | Hide / show HUD overlay |
| **`Space`** | Trigger test mouth pulse |
| **`R`** | Hot-reload the active avatar's `rig.cfg` and PNG assets live |
| **`Ctrl+Alt+1–5`** | **Global in-game hotkey:** Switch moods without Alt-Tabbing |
| **`Ctrl+Alt+T`** | **Global in-game hotkey:** Toggle Animated Back FX without Alt-Tabbing |
| **`Ctrl+S`** *(Config)* | Save all changes to the active avatar's `rig.cfg` |

## Face Tracking (PC Webcam or Android USB)
- **PC Webcam:** Open `http://localhost:8765` (or click **Face Tracker** in Live Config) and click **Start Face Tracking**. Tracking continues automatically even if you switch browser tabs; use **Pop Out Window** if you prefer a mini floating window.
- **Android Phone (USB):** Enable USB Debugging on your phone, connect via USB, click **Connect Android USB** in Live Config (or Right-Click menu), then open `http://localhost:8765` in Chrome on your phone.

## OBS Setup (Transparent Background)
1. Press **`H`** to hide the HUD and **`B`** until Background is **Transparent (OBS)** (or toggle them in Live Config).
2. In OBS, add **Game Capture** → *Capture specific window* → select `LiteVTuber.exe` → check **Allow Transparency**.

## Building & Packaging from Source
- **Build:** Run `build.bat` (requires MSVC x64 Build Tools).
- **Release Package:** Run `release.bat <version>` (e.g. `release.bat 1.2.0`) to bump version metadata, compile, verify `--verify`, and create `LiteVTuber-v<version>.zip`.

## Support LiteVTuber
LiteVTuber is free and lightweight for everyone. If it helps your stream and you'd like to support ongoing updates and new features, you can buy me a coffee on Ko-fi:

👉 **[Support Creatures Digital on Ko-fi](https://ko-fi.com/creaturesdigital)**
