# Release Notes — v1.0.0

## Waveshare ESP32-S3 4.2″ RLCD Crypto & Stocks Module (`v1.0.0`)

Initial production release of the standalone **Crypto & Stocks** guest module for the Waveshare ESP32-S3 4.2″ RLCD board and MultiBoot Loader ecosystem.

### Highlights
- **NBP Official Currency Desk (Tabela A):** 30-day sparklines and live mid-rates for `EUR/PLN`, `USD/PLN`, `CHF/PLN`, and `GBP/PLN`.
- **Crypto & Gold Market Ticker:** 30-day daily klines and PLN/USD values for `BTC`, `ETH`, `SOL`, and `GOLD` (`PAXGUSDT`) via Binance API.
- **Analyst 30-Day Chart View:** Full-screen `400×300` chart with min/max stats and `[BOOT]` instrument selector.
- **Hardware Telemetry:** SHTC3 climate sensing, PCF85063 RTC, and Battery ADC monitoring.
- **MultiBoot Compliance:** Supports `app1` (`0x390000`) guest execution with automatic Reboot Guard (`[KEY]` long-press or `/launcher`).
- **Web Configuration Portal:** Port 80 UI with shared NVS Wi-Fi loading and `RLCD-CryptoStocks` SoftAP fallback.
