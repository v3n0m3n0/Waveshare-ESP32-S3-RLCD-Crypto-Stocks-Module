# Waveshare ESP32-S3 4.2″ RLCD Crypto & Stocks Module

[![Version: v1.0.0](https://img.shields.io/badge/Release-v1.0.0-blue.svg)](https://github.com/v3n0m3n0/Waveshare-ESP32-S3-RLCD-Crypto-Stocks-Module/releases/tag/v1.0.0)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-green.svg)](LICENSE)
[![Hardware: ESP32-S3R8](https://img.shields.io/badge/Hardware-ESP32--S3R8-orange.svg)](https://www.waveshare.com/wiki/ESP32-S3-RLCD-4.2)
[![Display: ST7305 RLCD](https://img.shields.io/badge/Display-ST7305%20400%C3%97300-black.svg)](https://www.waveshare.com/wiki/ESP32-S3-RLCD-4.2)
[![Platform: PlatformIO](https://img.shields.io/badge/Platform-PlatformIO-yellow.svg)](platformio.ini)
[![Ecosystem: MultiBoot](https://img.shields.io/badge/Ecosystem-MultiBoot%20Compliant-purple.svg)](https://github.com/v3n0m3n0/Waveshare-ESP32-S3-RLCD-MultiBoot-Loader)

An autonomous, daylight-readable **NBP Currency Desk, Crypto & Gold Market Ticker, and 30-Day Analyst Charting Terminal** designed specifically for the **Waveshare / Luckfox ESP32-S3 4.2″ Reflective LCD (RLCD) Development Board** (`ESP32-S3-WROOM-1-N16R8`, ST7305 monochrome 1-bit `400×300`, Sensirion SHTC3 climate sensor, PCF85063 RTC, 8 MB Octal PSRAM).

This application runs as a native guest module within the [**Waveshare ESP32-S3 RLCD MultiBoot Loader**](https://github.com/v3n0m3n0/Waveshare-ESP32-S3-RLCD-MultiBoot-Loader) ecosystem (residing in partition `app1` at `0x390000`), or as a standalone single-app firmware.

---

## Architecture & Ecosystem Integration

```mermaid
flowchart TB
    subgraph MultiBootLoader["MultiBoot Loader Ecosystem"]
        MB["MultiBoot Loader (app0 @ 0x10000)"]
        SD["MicroSD (/firmware/rlcd-crypto-stocks.bin)"]
        MB -.->|"Flashes selected module"| APP1
    end

    subgraph GuestModule["Crypto & Stocks Module (This Repository)"]
        APP1["app1 Partition (0x390000)"]
        CORE["ESP32-S3 Dual-Core Engine"]
        RLCD["ST7305 400x300 Reflective Display"]
        FEEDS["NBP Table A + Binance 30D Klines"]
        WEB["Web Config & JSON API (Port 80)"]
        SENSORS["SHTC3 Climate + PCF85063 RTC + Battery ADC"]

        APP1 --> CORE
        CORE --> RLCD
        CORE --> FEEDS
        CORE --> WEB
        CORE --> SENSORS
    end

    APP1 -.->|"Reboot Guard: Hold KEY / /launcher / RST returns to"| MB
```

### MultiBoot Reboot Guard Contract
To preserve device stability and user control, this firmware strictly adheres to the MultiBoot contract:
- Upon boot, it automatically re-arms the OTA boot pointer to `app0` (the MultiBoot Loader).
- Pressing `RST`, triggering `/launcher` in the Web UI, or holding `[KEY]` for 1.8 seconds **always safely returns the device to the MultiBoot Loader menu**.

---

## Key Features

- **NBP Official Currency Desk (Tabela A):**
  - Tracks `EUR / PLN`, `USD / PLN`, `CHF / PLN`, and `GBP / PLN` directly from the Polish Central Bank (`api.nbp.pl`).
  - Displays current mid-rate, 30-day percentage change, and crisp 30-day sparklines in a `2×2` dashboard grid.
- **Crypto & Gold Market Ticker:**
  - Tracks `BTC / USD`, `ETH / USD`, `SOL / USD`, and `GOLD / USD` (`PAXGUSDT`) via Binance daily klines (`api.binance.com`).
  - Automatic `USD / PLN` cross-conversion alongside 30-day sparkline trends.
- **Analyst 30-Day Full-Screen Chart:**
  - Dedicated full-screen `400×300` chart view with 30-day min/max statistics, percentage badge, and high-resolution sparkline.
  - Cycle through all 8 tracked instruments using `[BOOT]`.
- **Onboard Environmental & Power Telemetry:**
  - Live ambient temperature and relative humidity via `SHTC3` (`SDA=13`, `SCL=14`).
  - Hardware `PCF85063` RTC timekeeping and `ADC1_CH3` battery voltage/percentage monitoring.
  - Audio power amplifier (`PA_ENABLE`, GPIO `46`) held LOW to mute and conserve power.
- **Shared Wi-Fi & Embedded Web Portal (Port 80):**
  - Automatically loads Wi-Fi credentials from shared NVS namespaces (`radio` / `wifi`), with automatic SoftAP fallback (`RLCD-CryptoStocks` / `12345678`).
  - Web UI (`/`) for configuring Wi-Fi and polling interval, plus JSON telemetry at `/api/status` and `/launcher` return endpoint.

---

## Hardware Pinout (`ESP32-S3-WROOM-1-N16R8`)

Authoritative pin definitions are located in [`include/board_pins.h`](include/board_pins.h):

| Subsystem | Signal | GPIO | Runtime Notes |
|---|---|---|---|
| **ST7305 RLCD (400×300)** | `SCK` / `MOSI` / `DC` / `CS` / `RST` | `11` / `12` / `5` / `40` / `41` | SPI bus; U8g2 driver (`U8G2_R1` landscape) |
| **I²C Sensor Bus** | `SDA` / `SCL` | `13` / `14` | SHTC3 climate sensor & PCF85063 RTC |
| **Audio Amp (PA)** | `PA_ENABLE` | `46` | Held LOW (muted) to save power |
| **Buttons** | `BOOT` / `KEY` | `0` / `18` | Active LOW; `[KEY]` switches views / hold 1.8s exits |
| **Battery ADC** | `BAT_ADC` | `4` | `ADC1_CH3` resistor divider |

---

## Installation & Deployment

Prebuilt release binaries are available in [`release/`](release/) and on the [GitHub Releases page](https://github.com/v3n0m3n0/Waveshare-ESP32-S3-RLCD-Crypto-Stocks-Module/releases).

### Option A: MicroSD Card via MultiBoot Loader (Recommended)
1. Download `rlcd-crypto-stocks-v1.0.0.bin` from [`release/`](release/).
2. Copy it to `/firmware/rlcd-crypto-stocks.bin` on your FAT32 MicroSD card (or upload it via the MultiBoot Web Device Hub).
3. Select it in the MultiBoot Loader menu to flash into `app1` (`0x390000`) and boot.

### Option B: Direct USB Flashing into `app1` (Dual-Boot with MultiBoot Loader)
```powershell
.\release\flash.ps1 -Port COM11
```
*(Or double-click `release\flash.bat`. Writes directly to `0x390000` without overwriting the MultiBoot Loader in `app0`).*

### Option C: Standalone Flash (Single App in `app0`)
```powershell
.\release\flash.ps1 -Port COM11 -Standalone
```

---

## Building from Source

```bash
# Clone the repository
git clone https://github.com/v3n0m3n0/Waveshare-ESP32-S3-RLCD-Crypto-Stocks-Module.git
cd Waveshare-ESP32-S3-RLCD-Crypto-Stocks-Module

# Build firmware binary using PlatformIO
pio run -e esp32-s3-rlcd-crypto-stocks

# Package release binaries & SHA-256 checksums
python tools/build_release.py
```

---

## Documentation Links
- [**User & Configuration Guide (`docs/guide.md`)**](docs/guide.md)
- [**Release Notes (`RELEASE_NOTES.md`)**](RELEASE_NOTES.md) & [**`v1.0.0` Details**](docs/releases/v1.0.0.md)
- [**Release Policy (`RELEASE.md`)**](RELEASE.md)
- [**Developer & AI Architecture Guide (`AGENTS.md`)**](AGENTS.md)

---

## License & Attribution

- **License:** GNU General Public License v3.0 (`GPL-3.0`). See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE).
- **Author:** Kamil Brokowski ([@v3n0m3n0](https://github.com/v3n0m3n0)).
