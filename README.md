# CYD Desktop Hub

A smart desktop companion display for **ESP32-2432S028R (Cheap Yellow Display)** — works completely over Wi-Fi (only USB power needed). Features customizable swipeable screens, interactive charts, live album cover art & media controls, custom color themes, 4-way rotation with adaptive portrait layout, Night Clock, a built-in web panel, and a lightweight Windows companion app.

![Screens](docs/screens.png)

## Features

- **Customizable Screens & Order** — show, hide, or reorder any screen directly from the Windows app:
  - **Weather & Clock:** local time, date, current conditions, feels-like, humidity/wind, and a 3-day forecast via Open-Meteo.
  - **PC Telemetry:** live CPU, GPU, RAM usage, temperatures, and network speed over Wi-Fi. **Tap CPU or GPU** to open a live 2-minute temperature chart.
  - **VALORANT Stats:** built-in minimalist rank icons (Iron 1 → Radiant), RR progress, last-match delta, K/D, HS%, winrate, last 5 games, and **daily session stats** (auto-resets at `00:00`). **Tap stats/session** to open the **Act RR History chart**.
  - **Media Player:** now playing track, artist, **live album cover art**, and progress from Spotify, YouTube Music, or any Windows player, with touch buttons for **Play/Pause, Previous, Next, Volume ±, and Mute**.
  - **Macro Pad (Stream Deck):** 6 customizable touch buttons with a searchable set of 49 preset icons (system, media, and app logos) or **custom uploaded `32×32` PNG/JPG icons**, **Toggle mode where an active button fills with its color and swaps to its "on" icon** (mic → mic-off, play → pause), real Windows CoreAudio sync for **Mic Mute** (`sys:mic_mute`) & **Audio Mute**, plus custom hotkeys (`Win+Shift+S`, `Ctrl+Shift+M`, `Alt+F10`, `Win+L`) and URLs over Wi-Fi.
  - **Market Tickers:** 4 customizable slots supporting **18 crypto coins** (with 24h delta and **tap-to-open 7-day price charts**) or **any world currency pair (`AAA/BBB`)** like `USD/UAH`, `EUR/UAH`, `GBP/UAH`, `CHF/EUR`, `USD/JPY` (works standalone over Wi-Fi).
  - **EcoFlow (optional):** charge, watts in/out, time left, and AC / USB / solar load of a DELTA 2 power station through the EcoFlow cloud. Works with the PC off too.
  - **Bongo Cat Mascot:** animated desktop companion reacting to CPU/GPU load, playing music, and touch taps (tap to pet!).
- **Slideshow:** while the PC is connected, the display can switch its screens by itself with the delay you set in the app (3 s to 1 h per screen). It waits while you touch the display, look at a chart or the Live Match screen follows a match.
- **Themes & Custom Color Palette:** pick from 4 preset themes (*Catppuccin*, *VALORANT*, *Pure Black*, *Nord*) or create your own **Custom** palette with 5 colors in the Windows app.
- **4-Way Rotation (`0° / 90° / 180° / 270°`):** vertical modes (`90°` / `270°`) automatically adapt every screen, chart, Night Clock, and modal to a crisp `240×320` portrait layout with automatic touch remapping.
- **Night Clock & Auto-Dim:** uses the onboard light sensor to dim the screen in the evening or switch to a pure-black, large-digit **Night Clock** in a dark room with configurable night brightness (`1%–50%`, tap to wake for 30 s). Optionally (on by default) the display also switches to the Night Clock 10 seconds after the PC turns off; a tap brings the normal screens back for 5 minutes. With Auto-Dim on, the Night Clock follows the room light.
- **Native ESP-IDF firmware (`esp_http_server` + WebSocket + Hybrid TLS):** persistent WebSocket link between the PC companion and ESP32 gives **<10 ms** button response, binary RGB565 album art & custom icon uploads, and offloads Weather/Tickers/VALORANT HTTPS fetches onto the PC with full TLS (while ESP32 still fetches Weather & Tickers autonomously when your PC is off).
- **Mini Web Panel & Wireless OTA:** lightweight built-in SoftAP Wi-Fi setup (`CYD-Desktop-Setup`), device diagnostics (RSSI, Wi-Fi drops, Crash Log), touch calibration, and raw-binary **Web OTA** with ESP-IDF rollback protection (`http://cyd-desktop-hub.local/`).
- **Native Windows Companion App (Rust):** single ~5 MB `.exe` dark control center + system tray app (0% GPU when hidden) with all board settings (location, themes/palette, 4-way rotation, screen order, Macro Pad + custom icon uploader, tickers, Riot ID / HenrikDev key kept strictly on PC), plus optional Discord and live VALORANT match integrations (both off by default).

![Portrait Mode](docs/portrait.png)
![Charts](docs/charts.png)

## Quick Start

1. **Flash the firmware.**
   Download `cyd-desktop-hub-cyd2usb-full.bin` (2-USB board) or `cyd-desktop-hub-cyd-full.bin` (1-USB board) from [Releases](https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/latest) and flash at address `0x0` via [esptool-js](https://espressif.github.io/esptool-js/), or build locally with ESP-IDF 5.3 (use `cyd` instead of `cyd2usb` for the 1-USB board):
   ```bash
   cd firmware
   idf.py -B build-cyd2usb -D SDKCONFIG=build-cyd2usb/sdkconfig \
     -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.cyd2usb" build flash
   ```
   Future updates can be installed wirelessly via **Web OTA** (`*-update.bin`) from the board's mini web panel.
2. **Connect to Wi-Fi.**
   On first boot, join the `CYD-Desktop-Setup` Wi-Fi network from your phone or PC, open `http://192.168.4.1`, and choose your home 2.4 GHz Wi-Fi.
3. **Install & Pair the Windows Companion App.**
   Run in PowerShell (**Win + X → Terminal**):
   ```powershell
   irm https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/latest/download/install.ps1 | iex
   ```
   Click **Show code on display** in the app and enter the 4-digit PIN. Configure location, themes, rotation, screens, Macro Pad buttons/icons, tickers, and VALORANT directly in the app. To uninstall anytime, use **Settings → Apps** or run:
   ```powershell
   & ([scriptblock]::Create((irm https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/latest/download/install.ps1))) -Uninstall
   ```

![Windows App](docs/app_pairing.png)
![Pairing](docs/pairing.png)

Mini web panel on the board:

<img src="docs/web_admin.png" alt="Web Panel" width="480">

## Tips & Troubleshooting

- **VALORANT stats key:** open the [HenrikDev dashboard](https://api.henrikdev.xyz/dashboard/), sign in with your Discord account, select **API Keys**, fill out the **Generate New Key** form and paste the key into the **Valorant** tab of the app (**How to get a key** there shows the same steps).
- **Exact CPU temperature:** works out of the box with no kernel drivers (exact GPU load/temp via Windows/NVML + approximate CPU ACPI fallback shown with `~`). For exact CPU package temp, run **LibreHardwareMonitor** (*Options → Remote Web Server*) or **HWiNFO64** (*Shared Memory Support*) — detected automatically.
- **Discord mute/deafen sync (optional):** open the **Discord** tab in the PC app if you use the Dock *Mute Discord* / *Deafen Discord* presets. One-time setup: create an app at [discord.com/developers/applications](https://discord.com/developers/applications), under OAuth2 copy the Client ID and Client Secret and add the redirect `http://localhost`, paste both into the app and press **Connect**, then allow access in Discord (**How to get these** there shows the same steps). The secret stays on the PC; without this, Discord RPC stays idle and the buttons fall back to `Ctrl+Shift+M` / `Ctrl+Shift+D`.
- **EcoFlow station (optional):** open the **EcoFlow** tab in the PC app and paste the Access Key and Secret Key from the [EcoFlow developer site](https://developer-eu.ecoflow.com/) (approval can take several days). The keys are kept on your PC and on the display.
- **Touch calibration:** runs automatically on first boot and survives updates. To recalibrate anytime, hold **BOOT** for 3 seconds or click **Calibrate touch** in the web panel.
- **Inverted colors:** flash the other board revision binary (`cyd` vs `cyd2usb`).
- **Building releases:** pushing a version tag (`git tag vX.Y.Z && git push --tags`) triggers `.github/workflows/release.yml` to build `CYD-Desktop-Hub.exe`, test `install.ps1`, compile both ESP32 firmwares, generate `SHA256SUMS.txt`, and publish the GitHub Release.

## Project Structure

| Path | Description |
|---|---|
| `firmware/` | ESP32 firmware (ESP-IDF 5.3, LVGL 9.2, built-in rank icons & EN/UA fonts); screens are in `firmware/main/ui/` |
| `app/` | Native Rust Windows companion app (`egui` + `tray-icon` + Win32/WinRT) |
| `protocol/schema.json` | Messages between the app and the board. After a change run `scripts/gen_protocol.py`, which writes the C++ and Rust code |
| `web/index.html` | Web panel of the board. After a change run `scripts/embed_web.py`, which packs it into the firmware |
| `installer/install.ps1` | One-line Windows installer & uninstaller with SHA-256 verification |
| `.github/workflows/release.yml` | Automated Windows `.exe`, installer tests, and ESP32 firmware releases |
| `scripts/gen_macro_icons.py` | Generates the Dock preset icons (`firmware/main/macro_icons.cpp` and the app picker) from `scripts/macro_icons.json` |

## Credits

Dock preset icons: [Tabler Icons](https://tabler.io/icons) by Paweł Kuna, MIT License.
