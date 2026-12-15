# CYD Desktop Hub

A smart desktop companion display for **ESP32-2432S028R (Cheap Yellow Display)** — works completely over Wi-Fi (only USB power needed). Features customizable swipeable screens, interactive charts, live album cover art & media controls, custom color themes, 4-way rotation with adaptive portrait layout, Night Clock, a built-in web panel, and a lightweight Windows companion app.

![Screens](docs/screens.png)

## Features

- **Customizable Screens & Order** — show, hide, or reorder any screen directly from the web panel:
  - **Weather & Clock:** local time, date, current conditions, feels-like, humidity/wind, and a 3-day forecast via Open-Meteo.
  - **PC Telemetry:** live CPU, GPU, RAM usage, temperatures, and network speed over Wi-Fi. **Tap CPU or GPU** to open a live 2-minute temperature chart.
  - **VALORANT Stats:** built-in minimalist rank icons (Iron 1 → Radiant), RR progress, last-match delta, K/D, HS%, winrate, last 5 games, and **daily session stats** (auto-resets at `00:00`). **Tap stats/session** to open the **Act RR History chart**.
  - **Media Player:** now playing track, artist, **live album cover art**, and progress from Spotify, YouTube Music, or any Windows player, with touch buttons for **Play/Pause, Previous, Next, Volume ±, and Mute**.
  - **Macro Pad (Stream Deck):** 6 customizable touch buttons with a searchable set of 49 preset icons (system, media, and app logos) or **custom uploaded `32×32` PNG/JPG icons**, **Toggle mode where an active button fills with its color and swaps to its "on" icon** (mic → mic-off, play → pause), real Windows CoreAudio sync for **Mic Mute** (`sys:mic_mute`) & **Audio Mute**, plus custom hotkeys (`Win+Shift+S`, `Ctrl+Shift+M`, `Alt+F10`, `Win+L`) and URLs over Wi-Fi.
  - **Market Tickers:** 4 customizable slots supporting **18 crypto coins** (with 24h delta and **tap-to-open 7-day price charts**) or **any world currency pair (`AAA/BBB`)** like `USD/UAH`, `EUR/UAH`, `GBP/UAH`, `CHF/EUR`, `USD/JPY` (works standalone over Wi-Fi).
  - **Bongo Cat Mascot:** animated desktop companion reacting to CPU/GPU load, playing music, and touch taps (tap to pet!).
- **Themes & Custom Color Palette:** pick from 4 preset themes (*Catppuccin*, *VALORANT*, *Pure Black*, *Nord*) or create your own **Custom** palette with 5 live color pickers in the web panel.
- **4-Way Rotation (`0° / 90° / 180° / 270°`):** vertical modes (`90°` / `270°`) automatically adapt every screen, chart, Night Clock, and modal to a crisp `240×320` portrait layout with automatic touch remapping.
- **Night Clock & Auto-Dim:** uses the onboard light sensor to dim the screen in the evening or switch to a pure-black, large-digit **Night Clock** in a dark room with configurable night brightness (`1%–50%`, tap to wake for 30 s).
- **Web Panel, Web OTA & Browser Flasher:** guided 4-step browser wizard (`http://cyd-desktop-hub.local/`) with instant **English / Ukrainian** switching, **wireless OTA firmware updates** right from the browser, and a 1-click **ESP Web Tools** USB flasher (`docs/flash/`).
- **Lightweight Native Windows Companion App (Rust):** single ~5 MB `.exe` dark control center + system tray app with LAN auto-discovery, 4-digit PIN pairing, media controls, optional collapsible Discord RPC & VALORANT Live integrations (both off by default), and driverless telemetry (no admin rights required).

![Portrait Mode](docs/portrait.png)
![Charts](docs/charts.png)

## Quick Start

1. **Flash the firmware.**
   Use the browser-based **Web Flasher** (`docs/flash/index.html` via ESP Web Tools in Chrome/Edge), flash `cyd-desktop-hub-cyd2usb-full.bin` / `cyd-desktop-hub-cyd-full.bin` at address `0x0`, or build locally with PlatformIO:
   ```bash
   pio run -e cyd2usb -t upload
   ```
   Future updates can be installed wirelessly via **Web OTA** (`*-update.bin`) in Step 4 of the web panel.
2. **Connect to Wi-Fi.**
   On first boot, join the `CYD-Desktop-Setup` Wi-Fi network from your phone or PC and choose your home Wi-Fi.
3. **Configure in your browser.**
   Tap the Wi-Fi icon on the display to see its IP (or open `http://cyd-desktop-hub.local/`) and walk through the 4-step setup wizard.
4. **Install the Windows Companion App.**
   Run in PowerShell (**Win + X → Terminal**):
   ```powershell
   irm https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/latest/download/install.ps1 | iex
   ```
   Then click **Show code on display** in the app and enter the 4-digit PIN. To uninstall anytime, use **Settings → Apps** or run:
   ```powershell
   & ([scriptblock]::Create((irm https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/latest/download/install.ps1))) -Uninstall
   ```

![Web Settings](docs/web_admin.png)
![Pairing](docs/pairing.png)
![Windows App](docs/app_pairing.png)

## Tips & Troubleshooting

- **Exact CPU temperature:** works out of the box with no kernel drivers (exact GPU load/temp via Windows/NVML + approximate CPU ACPI fallback shown with `~`). For exact CPU package temp, run **LibreHardwareMonitor** (*Options → Remote Web Server*) or **HWiNFO64** (*Shared Memory Support*) — detected automatically.
- **Discord mute/deafen sync (optional):** expand **Integrations (Optional)** in the PC app if you use the Dock *Mute Discord* / *Deafen Discord* presets. One-time setup: create an app at [discord.com/developers/applications](https://discord.com/developers/applications), under OAuth2 copy the Client ID and Client Secret and add the redirect `http://localhost`, paste both into the app and press **Connect**, then allow access in Discord. The secret stays on the PC; without this, Discord RPC stays idle and the buttons fall back to `Ctrl+Shift+M` / `Ctrl+Shift+D`.
- **Touch calibration:** runs automatically on first boot and survives updates. To recalibrate anytime, hold **BOOT** for 3 seconds or click **Calibrate touch** in the web panel.
- **Inverted colors:** flash the other board revision binary (`cyd` vs `cyd2usb`).
- **Building releases:** pushing a version tag (`git tag v1.0.0 && git push --tags`) triggers `.github/workflows/release.yml` to build `CYD-Desktop-Hub.exe`, test `install.ps1`, compile both ESP32 firmwares, generate `SHA256SUMS.txt`, and publish the GitHub Release.

## Project Structure

| Path | Description |
|---|---|
| `src/`, `include/` | ESP32 firmware (PlatformIO, LVGL 8.3, built-in rank icons & EN/UA fonts) |
| `app/` | Native Rust Windows companion app (`egui` + `tray-icon` + Win32/WinRT) |
| `installer/install.ps1` | One-line Windows installer & uninstaller with SHA-256 verification |
| `.github/workflows/release.yml` | Automated Windows `.exe`, installer tests, and ESP32 firmware releases |
| `scripts/gen_macro_icons.py` | Generates the Dock preset icons (`src/macro_icons.cpp` and the panel picker) from `scripts/macro_icons.json` |

## Credits

Dock preset icons: [Tabler Icons](https://tabler.io/icons) by Paweł Kuna, MIT License.
