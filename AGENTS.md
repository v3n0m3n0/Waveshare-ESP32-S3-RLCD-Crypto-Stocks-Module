# AGENTS.md — Developer & AI Architecture Guide

This document describes the architecture, hardware contracts, and build/release conventions for **Waveshare ESP32-S3 4.2″ RLCD Crypto & Stocks Module**.

## Project Layout

- `include/board_pins.h` — Authoritative GPIO mapping for ST7305 RLCD, I²C (`SDA=13`, `SCL=14`), `PA_ENABLE=46`, `BOOT=0`, `KEY=18`, `BAT_ADC=4`.
- `include/config.h` — Default polling interval (`DEFAULT_POLL_SEC = 120`), SoftAP credentials (`RLCD-CryptoStocks` / `12345678`), history length (`HIST_POINTS = 30`).
- `src/rlcd_crypto_stocks.ino` — Main application: NBP & Binance fetchers, 3 RLCD views, button handling, WebServer, and MultiBoot Reboot Guard.
- `src/ST7305_U8g2.cpp/.h` — Custom 1-bit `400×300` reflective LCD driver integrated with U8g2 (`U8G2_R1`).
- `src/adc_bsp.cpp/.h` — Battery ADC measurement (`ADC1_CH3`).
- `src/shtc3.cpp/.h` — SHTC3 temperature & relative humidity I²C driver.
- `src/pcf85063.cpp/.h` — PCF85063 hardware RTC I²C driver.
- `partitions.csv` — 16 MB Dual-OTA layout (`app0` @ `0x10000`, `app1` @ `0x390000`, `storage` @ `0x710000`).

## MultiBoot Loader Contract

1. **OTA Partition Target:** Built to run in `app1` (`0x390000`) or standalone `app0` (`0x10000`).
2. **Reboot Guard:** Calls `esp_ota_set_boot_partition()` pointing to `ESP_PARTITION_SUBTYPE_APP_OTA_0` (`app0`) on startup and in `returnToLauncher()` (triggered by holding `[KEY]` >= 1.8s or `GET /launcher`).
3. **Shared NVS Wi-Fi:** Reads `ssid` and `pass` from NVS namespaces `"radio"` and `"wifi"` before falling back to SoftAP (`RLCD-CryptoStocks`).

## Views & Controls

- **View 0:** `NBP CURRENCY DESK (TABELA A)` — 2×2 grid (`EUR/PLN`, `USD/PLN`, `CHF/PLN`, `GBP/PLN`).
- **View 1:** `CRYPTO & GOLD MARKET TICKER` — 2×2 grid (`BTC/USD`, `ETH/USD`, `SOL/USD`, `GOLD/USD`).
- **View 2:** `ANALYST 30-DAY MARKET CHART` — Full-screen 30D sparkline + min/max stats.
- **`[KEY]` (GPIO 18):** Short press cycles `activeView` (`0 -> 1 -> 2 -> 0`); hold >= 1.8s returns to MultiBoot Loader.
- **`[BOOT]` (GPIO 0):** Triggers immediate market refresh in Views 0/1; cycles `chartAssetIdx` (`0..7`) in View 2.

## Build & Release

```bash
pio run -e esp32-s3-rlcd-crypto-stocks
python tools/build_release.py
python tools/publish_release.py
```
