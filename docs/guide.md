# User & Configuration Guide

## First Boot & Wi-Fi Setup

1. On startup, the module checks NVS (`"radio"` and `"wifi"` namespaces) for saved Wi-Fi credentials shared with the MultiBoot Loader / Web Radio module.
2. If no saved network is reachable within 6 seconds, it starts a fallback SoftAP:
   - **SSID:** `RLCD-CryptoStocks`
   - **Password:** `12345678`
3. Connect to the SoftAP (or open the device's LAN IP shown in the top status bar) in a browser at `http://<device-ip>/` to configure Wi-Fi credentials and polling interval (`DEFAULT_POLL_SEC = 120` s).

## On-Device Navigation

| Button | Action | Behavior |
|---|---|---|
| **`[KEY]`** | Short press | Cycles views: **NBP Currency Desk** → **Crypto & Gold Ticker** → **Analyst 30D Chart** |
| **`[KEY]`** | Hold (`>= 1.8 s`) | Safely exits and reboots back into the **MultiBoot Loader** (`app0`) |
| **`[BOOT]`** | Short press (Views 0–1) | Forces an immediate market data refresh |
| **`[BOOT]`** | Short press (View 2) | Cycles through all 8 instruments (`EUR`, `USD`, `CHF`, `GBP`, `BTC`, `ETH`, `SOL`, `GOLD`) |

## HTTP Endpoints (Port 80)

- `GET /` — Web configuration portal (Wi-Fi SSID/password, polling interval, and return-to-launcher button).
- `POST /save` — Saves Wi-Fi credentials and polling interval to NVS and reconnects.
- `GET /api/status` — Returns JSON telemetry (Wi-Fi status, IP, SHTC3 temperature/humidity, battery voltage/percent, and tracked asset prices).
- `GET /launcher` — Arms `app0` and restarts into the MultiBoot Loader.
