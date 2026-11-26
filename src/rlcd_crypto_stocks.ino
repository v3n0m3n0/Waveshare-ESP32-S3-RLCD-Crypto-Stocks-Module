#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <esp_ota_ops.h>
#include <time.h>
#include <sys/time.h>
#include <math.h>

#include "board_pins.h"
#include "config.h"
#include "ST7305_U8g2.h"
#include "adc_bsp.h"
#include "shtc3.h"
#include "pcf85063.h"

// =============================================================================
// Hardware & Financial Data Structures (NBP Table A + Crypto/Gold Markets)
// =============================================================================
static ST7305_U8g2 display(PIN_RLCD_SCK, PIN_RLCD_MOSI, PIN_RLCD_DC, PIN_RLCD_CS, PIN_RLCD_RST);
static U8G2 *u8g2 = nullptr;
static WebServer server(80);
static SemaphoreHandle_t dataMutex = nullptr;

struct MarketAsset {
    String code;        // e.g. "EUR", "USD", "CHF", "GBP" or "BTC", "ETH", "SOL", "GOLD"
    String pair_label;  // e.g. "EUR / PLN" or "BTC / USD"
    String api_symbol;  // e.g. "eur" for NBP or "BTCUSDT" for Binance
    bool is_fiat_nbp = true;
    bool valid = false;
    float price = 0.0f;
    float price_pln = 0.0f;
    float change_pct = 0.0f;
    float min_30d = 0.0f;
    float max_30d = 0.0f;
    float hist[HIST_POINTS];
    int hist_len = 0;
};

// 8 Tracked Instruments: 0..3 = NBP Official Currencies, 4..7 = Crypto & Gold Markets
static MarketAsset assets[8] = {
    {"EUR",  "EUR / PLN",  "eur",      true,  false, 0, 0, 0, 0, 0, {0}, 0},
    {"USD",  "USD / PLN",  "usd",      true,  false, 0, 0, 0, 0, 0, {0}, 0},
    {"CHF",  "CHF / PLN",  "chf",      true,  false, 0, 0, 0, 0, 0, {0}, 0},
    {"GBP",  "GBP / PLN",  "gbp",      true,  false, 0, 0, 0, 0, 0, {0}, 0},
    {"BTC",  "BTC / USD",  "BTCUSDT",  false, false, 0, 0, 0, 0, 0, {0}, 0},
    {"ETH",  "ETH / USD",  "ETHUSDT",  false, false, 0, 0, 0, 0, 0, {0}, 0},
    {"SOL",  "SOL / USD",  "SOLUSDT",  false, false, 0, 0, 0, 0, 0, {0}, 0},
    {"GOLD", "GOLD / USD", "PAXGUSDT", false, false, 0, 0, 0, 0, 0, {0}, 0}
};

static String nbpEffectiveDate = "LIVE";
static String feedStatus = "Waiting";
static float usdPlnRate = 4.00f;

static int activeView = 0;  // 0: NBP Currency Desk (2x2), 1: Crypto & Gold Desk (2x2), 2: Full-Screen 30D Chart
static int chartAssetIdx = 0; // 0..7 selected instrument in View 2 (cycled via BOOT)
static int cfgPollSec = DEFAULT_POLL_SEC;

static bool wifiConnected = false;
static String wifiIp = "0.0.0.0";
static bool rtcOk = false;
static bool shtc3Ok = false;
static float roomTemp = 0.0f;
static float roomHumi = 0.0f;
static float batVoltage = 0.0f;
static int batPercent = 0;

static volatile bool fetchNowReq = true;
static volatile bool displayDirty = true;
static uint32_t lastSensorRead = 0;
static uint32_t lastBatRead = 0;

// Buttons
static bool lastKeyState = HIGH;
static bool lastBootState = HIGH;
static uint32_t keyPressMs = 0;
static uint32_t bootPressMs = 0;
static bool keyLongHandled = false;

// =============================================================================
// Lifecycle, Config & Demo Seed
// =============================================================================
static void returnToLauncher() {
    Serial.println("[BOOT] Returning to MultiBoot Launcher...");
    if (u8g2) {
        u8g2->clearBuffer();
        u8g2->setDrawColor(1);
        u8g2->setFont(u8g2_font_helvB14_tr);
        u8g2->drawStr(40, 140, "Starting Launcher...");
        u8g2->sendBuffer();
    }
    const esp_partition_t *launcher = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL
    );
    if (launcher) {
        esp_ota_set_boot_partition(launcher);
        delay(200);
        ESP.restart();
    }
}

static bool loadSharedWifi(String &ssid, String &pass) {
    const char *ns[] = {"radio", "wifi"};
    Preferences p;
    for (int i = 0; i < 2; i++) {
        p.begin(ns[i], true);
        String s = p.getString("ssid", "");
        String pw = p.getString("pass", "");
        p.end();
        s.trim();
        if (s.length() > 0 && s != "YOUR_WIFI_SSID") {
            ssid = s;
            pass = pw;
            return true;
        }
    }
    return false;
}

static void loadMarketConfig() {
    Preferences p;
    p.begin("markets", true);
    activeView = constrain(p.getInt("view", 0), 0, 2);
    chartAssetIdx = constrain(p.getInt("asset_idx", 0), 0, 7);
    cfgPollSec = constrain(p.getInt("poll_s", DEFAULT_POLL_SEC), 30, 900);
    for (int i = 4; i < 8; ++i) {
        char kCode[12], kSym[12];
        snprintf(kCode, sizeof(kCode), "c%d_cd", i);
        snprintf(kSym, sizeof(kSym), "c%d_sy", i);
        String cd = p.getString(kCode, assets[i].code);
        String sy = p.getString(kSym, assets[i].api_symbol);
        cd.trim(); sy.trim();
        if (!cd.isEmpty() && !sy.isEmpty()) {
            assets[i].code = cd;
            assets[i].pair_label = cd + " / USD";
            assets[i].api_symbol = sy;
        }
    }
    p.end();
}

static void saveStateToNvs() {
    Preferences p;
    p.begin("markets", false);
    p.putInt("view", activeView);
    p.putInt("asset_idx", chartAssetIdx);
    p.end();
}

static void computeStatsFromHistory(MarketAsset &a) {
    if (a.hist_len <= 0) return;
    a.price = a.hist[a.hist_len - 1];
    a.min_30d = a.hist[0];
    a.max_30d = a.hist[0];
    for (int i = 1; i < a.hist_len; ++i) {
        if (a.hist[i] < a.min_30d) a.min_30d = a.hist[i];
        if (a.hist[i] > a.max_30d) a.max_30d = a.hist[i];
    }
    if (a.hist_len >= 2 && a.hist[a.hist_len - 2] > 0.00001f) {
        float prev = a.hist[a.hist_len - 2];
        a.change_pct = ((a.price - prev) / prev) * 100.0f;
    }
    a.valid = true;
}

static void injectDemoData() {
    const float basePrices[8] = {4.3125f, 3.9840f, 4.5890f, 5.1420f, 91450.0f, 3125.0f, 194.5f, 2685.0f};
    const float stepSlopes[8] = {0.0012f, -0.0018f, 0.0021f, 0.0015f, 240.0f, 12.5f, 1.4f, 6.2f};

    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        usdPlnRate = 3.9840f;
        for (int idx = 0; idx < 8; ++idx) {
            MarketAsset &a = assets[idx];
            a.hist_len = HIST_POINTS;
            for (int k = 0; k < HIST_POINTS; ++k) {
                float wave = sinf((float)(k + idx * 2) * 0.45f) * (basePrices[idx] * 0.008f);
                a.hist[k] = basePrices[idx] - (HIST_POINTS - 1 - k) * stepSlopes[idx] + wave;
            }
            computeStatsFromHistory(a);
            a.price_pln = a.is_fiat_nbp ? a.price : (a.price * usdPlnRate);
        }
        nbpEffectiveDate = "DEMO TAB A";
        feedStatus = "DEMO";
        xSemaphoreGive(dataMutex);
    }
    displayDirty = true;
    Serial.println("[DEMO] Populated NBP & Crypto 30-day market data.");
}

// =============================================================================
// Core 0 Network Fetchers (NBP REST API + Binance Klines/24h REST API)
// =============================================================================
static bool fetchNbpCurrency(MarketAsset &assetOut, String &dateOut) {
    HTTPClient http;
    http.setTimeout(6000);
    String url = "http://api.nbp.pl/api/exchangerates/rates/a/" + assetOut.api_symbol + "/last/30/?format=json";
    if (!http.begin(url)) return false;

    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[NBP] %s HTTP %d\n", assetOut.code.c_str(), code);
        http.end();
        return false;
    }

    String body = http.getString();
    http.end();

    JsonDocument doc;
    if (deserializeJson(doc, body) != DeserializationError::Ok) return false;
    JsonArray rates = doc["rates"].as<JsonArray>();
    if (rates.isNull() || rates.size() == 0) return false;

    MarketAsset tmp = assetOut;
    tmp.hist_len = 0;
    for (JsonObject r : rates) {
        if (tmp.hist_len < HIST_POINTS) {
            tmp.hist[tmp.hist_len++] = r["mid"] | 0.0f;
            String dt = r["effectiveDate"] | "";
            if (!dt.isEmpty()) dateOut = dt;
        }
    }
    computeStatsFromHistory(tmp);
    tmp.price_pln = tmp.price;
    assetOut = tmp;
    return true;
}

static bool fetchBinanceCrypto(MarketAsset &assetOut, float currentUsdPln) {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(7000);

    String url = "https://api.binance.com/api/v3/klines?symbol=" + assetOut.api_symbol + "&interval=1d&limit=30";
    if (!http.begin(client, url)) return false;

    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[CRYPTO] %s HTTP %d\n", assetOut.api_symbol.c_str(), code);
        http.end();
        return false;
    }

    String body = http.getString();
    http.end();

    JsonDocument doc;
    if (deserializeJson(doc, body) != DeserializationError::Ok) return false;
    JsonArray arr = doc.as<JsonArray>();
    if (arr.isNull() || arr.size() == 0) return false;

    MarketAsset tmp = assetOut;
    tmp.hist_len = 0;
    for (JsonVariant v : arr) {
        JsonArray kline = v.as<JsonArray>();
        if (!kline.isNull() && kline.size() >= 5 && tmp.hist_len < HIST_POINTS) {
            // Kline index 4 is Close price string
            float closePrice = String(kline[4].as<const char *>()).toFloat();
            if (closePrice > 0.0f) {
                tmp.hist[tmp.hist_len++] = closePrice;
            }
        }
    }
    if (tmp.hist_len == 0) return false;
    computeStatsFromHistory(tmp);
    tmp.price_pln = tmp.price * currentUsdPln;
    assetOut = tmp;
    return true;
}

static void netWorkerTask(void *arg) {
    uint32_t lastPollMs = 0;
    while (true) {
        if (wifiConnected && WiFi.status() == WL_CONNECTED) {
            uint32_t now = millis();
            if (fetchNowReq || (lastPollMs == 0) || (now - lastPollMs >= (uint32_t)cfgPollSec * 1000UL)) {
                fetchNowReq = false;
                int okCount = 0;
                String latestDate = nbpEffectiveDate;

                // 1. Fetch 4 NBP Currencies (EUR, USD, CHF, GBP)
                for (int i = 0; i < 4; ++i) {
                    MarketAsset copyA;
                    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
                        copyA = assets[i];
                        xSemaphoreGive(dataMutex);
                    }
                    if (fetchNbpCurrency(copyA, latestDate)) {
                        okCount++;
                        if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(300)) == pdTRUE) {
                            assets[i] = copyA;
                            if (i == 1 && copyA.price > 1.0f) usdPlnRate = copyA.price;
                            nbpEffectiveDate = latestDate;
                            feedStatus = "LIVE";
                            xSemaphoreGive(dataMutex);
                        }
                        displayDirty = true;
                        Serial.printf("[NBP] %s = %.4f PLN (%+.2f%%)\n",
                                      copyA.code.c_str(), copyA.price, copyA.change_pct);
                    }
                }

                // 2. Fetch 4 Crypto/Gold Markets (BTC, ETH, SOL, GOLD/PAXG)
                for (int i = 4; i < 8; ++i) {
                    MarketAsset copyC;
                    float rate = 4.0f;
                    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
                        copyC = assets[i];
                        rate = usdPlnRate;
                        xSemaphoreGive(dataMutex);
                    }
                    if (fetchBinanceCrypto(copyC, rate)) {
                        okCount++;
                        if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(300)) == pdTRUE) {
                            assets[i] = copyC;
                            feedStatus = "LIVE";
                            xSemaphoreGive(dataMutex);
                        }
                        displayDirty = true;
                        Serial.printf("[CRYPTO] %s = %.2f USD / %.0f PLN (%+.2f%%)\n",
                                      copyC.code.c_str(), copyC.price, copyC.price_pln, copyC.change_pct);
                    }
                }

                lastPollMs = millis();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(300));
    }
}

// =============================================================================
// Display Renderers (400x300 1-bit ST7305)
// =============================================================================
static void drawRightAligned(int rx, int y, const char *s) {
    u8g2->drawStr(rx - u8g2->getStrWidth(s), y, s);
}

static void formatPrice(float val, bool isFiat, char *buf, size_t len) {
    if (isFiat) {
        snprintf(buf, len, "%.4f", val);
    } else if (val >= 1000.0f) {
        snprintf(buf, len, "%.0f", val);
    } else if (val >= 10.0f) {
        snprintf(buf, len, "%.2f", val);
    } else {
        snprintf(buf, len, "%.4f", val);
    }
}

static void drawSparkline(int x, int y, int w, int h, const MarketAsset &a) {
    u8g2->drawFrame(x, y, w, h);
    if (!a.valid || a.hist_len < 2) {
        u8g2->setFont(u8g2_font_5x8_tr);
        u8g2->drawStr(x + 8, y + h / 2 + 3, "Loading 30D chart...");
        return;
    }

    int gx = x + 3, gy = y + 3, gw = w - 6, gh = h - 6;
    float span = a.max_30d - a.min_30d;
    if (span < 0.00001f) span = 1.0f;

    // Dotted midline
    for (int px = gx; px < gx + gw; px += 4) {
        u8g2->drawPixel(px, gy + gh / 2);
    }

    for (int i = 1; i < a.hist_len; ++i) {
        int x0 = gx + ((i - 1) * gw) / (a.hist_len - 1);
        int x1 = gx + (i * gw) / (a.hist_len - 1);
        int y0 = gy + gh - (int)(((a.hist[i - 1] - a.min_30d) / span) * gh);
        int y1 = gy + gh - (int)(((a.hist[i]     - a.min_30d) / span) * gh);
        y0 = constrain(y0, gy, gy + gh);
        y1 = constrain(y1, gy, gy + gh);
        u8g2->drawLine(x0, y0, x1, y1);
        u8g2->drawLine(x0, min(gy + gh, y0 + 1), x1, min(gy + gh, y1 + 1));
    }
}

static void drawHeaderFooter(const char *leftTitle, const char *rightFoot) {
    u8g2->setDrawColor(1);
    u8g2->drawBox(0, 0, RLCD_WIDTH, 22);
    u8g2->setDrawColor(0);
    u8g2->setFont(u8g2_font_helvB08_tr);
    u8g2->drawStr(6, 15, leftTitle);

    char rightHdr[48];
    if (shtc3Ok) {
        snprintf(rightHdr, sizeof(rightHdr), "%s | %.1fC %.0f%% | %d%%",
                 nbpEffectiveDate.c_str(), roomTemp, roomHumi, batPercent);
    } else {
        snprintf(rightHdr, sizeof(rightHdr), "%s | Bat:%d%%",
                 nbpEffectiveDate.c_str(), batPercent);
    }
    u8g2->setFont(u8g2_font_6x10_tr);
    drawRightAligned(RLCD_WIDTH - 6, 15, rightHdr);
    u8g2->setDrawColor(1);

    u8g2->drawBox(0, 278, RLCD_WIDTH, 22);
    u8g2->setDrawColor(0);
    u8g2->setFont(u8g2_font_6x10_tr);
    u8g2->drawStr(6, 293, "[KEY] Switch Desk (NBP/Crypto/Chart) | Hold:Exit");
    drawRightAligned(RLCD_WIDTH - 6, 293, rightFoot);
    u8g2->setDrawColor(1);
}

static void renderGrid2x2(int startIdx, const MarketAsset *list) {
    // 2x2 grid in y = 26..274 (each card: w = 192, h = 120)
    for (int slot = 0; slot < 4; ++slot) {
        const MarketAsset &a = list[startIdx + slot];
        int col = slot % 2;
        int row = slot / 2;
        int cx = 4 + col * 198;
        int cy = 26 + row * 124;

        u8g2->drawFrame(cx, cy, 194, 120);
        u8g2->drawBox(cx, cy, 194, 18);
        u8g2->setDrawColor(0);
        u8g2->setFont(u8g2_font_helvB08_tr);
        u8g2->drawStr(cx + 6, cy + 13, a.pair_label.c_str());

        char chgBuf[20];
        if (a.valid) {
            snprintf(chgBuf, sizeof(chgBuf), "%+.2f%% %s", a.change_pct, a.change_pct >= 0.0f ? "^" : "v");
        } else {
            snprintf(chgBuf, sizeof(chgBuf), "WAIT");
        }
        u8g2->setFont(u8g2_font_6x10_tr);
        drawRightAligned(cx + 188, cy + 13, chgBuf);
        u8g2->setDrawColor(1);

        // Main Price
        char pBuf[28];
        if (a.valid) {
            formatPrice(a.price, a.is_fiat_nbp, pBuf, sizeof(pBuf));
            strcat(pBuf, a.is_fiat_nbp ? " PLN" : " USD");
        } else {
            strcpy(pBuf, "--.----");
        }
        u8g2->setFont(u8g2_font_helvB14_tr);
        u8g2->drawStr(cx + 8, cy + 40, pBuf);

        // Secondary Info (30D Min/Max for NBP, or PLN conversion for Crypto)
        u8g2->setFont(u8g2_font_5x8_tr);
        char subBuf[40];
        if (a.valid) {
            if (a.is_fiat_nbp) {
                snprintf(subBuf, sizeof(subBuf), "30D Min: %.4f | Max: %.4f", a.min_30d, a.max_30d);
            } else {
                snprintf(subBuf, sizeof(subBuf), "=~ %.0f PLN | 30D H:%.0f L:%.0f", a.price_pln, a.max_30d, a.min_30d);
            }
        } else {
            snprintf(subBuf, sizeof(subBuf), "Fetching market data...");
        }
        u8g2->drawStr(cx + 8, cy + 53, subBuf);

        // 30-Session Sparkline
        drawSparkline(cx + 6, cy + 58, 182, 56, a);
    }
}

static void renderViewFullChart(const MarketAsset &a) {
    char footR[32];
    snprintf(footR, sizeof(footR), "[BOOT] Asset %d/8 (%s)", chartAssetIdx + 1, a.code.c_str());
    drawHeaderFooter("ANALYST 30-DAY MARKET CHART", footR);

    // Top Summary Strip (y = 26..70)
    u8g2->drawFrame(6, 26, 388, 44);
    u8g2->setFont(u8g2_font_helvB14_tr);
    u8g2->drawStr(14, 48, a.pair_label.c_str());

    char pStr[32];
    if (a.valid) {
        formatPrice(a.price, a.is_fiat_nbp, pStr, sizeof(pStr));
        strcat(pStr, a.is_fiat_nbp ? " PLN" : " USD");
    } else {
        strcpy(pStr, "Loading...");
    }
    u8g2->drawStr(145, 48, pStr);

    if (a.valid) {
        char chg[20];
        snprintf(chg, sizeof(chg), "%+.2f%%", a.change_pct);
        u8g2->drawBox(322, 32, 64, 20);
        u8g2->setDrawColor(0);
        u8g2->setFont(u8g2_font_helvB10_tr);
        int cw = u8g2->getStrWidth(chg);
        u8g2->drawStr(322 + (64 - cw) / 2, 47, chg);
        u8g2->setDrawColor(1);

        char statsLine[68];
        char minS[16], maxS[16];
        formatPrice(a.min_30d, a.is_fiat_nbp, minS, sizeof(minS));
        formatPrice(a.max_30d, a.is_fiat_nbp, maxS, sizeof(maxS));
        if (a.is_fiat_nbp) {
            snprintf(statsLine, sizeof(statsLine), "NBP Table A (30 Sessions) | 30D Low: %s PLN | 30D High: %s PLN", minS, maxS);
        } else {
            snprintf(statsLine, sizeof(statsLine), "NBP Valuation: %.0f PLN | 30D Low: %s USD | 30D High: %s USD", a.price_pln, minS, maxS);
        }
        u8g2->setFont(u8g2_font_5x8_tr);
        u8g2->drawStr(14, 64, statsLine);
    }

    // Large 30-Day Chart Canvas (y = 74..272)
    drawSparkline(6, 74, 388, 198, a);
}

static void updateDisplay() {
    if (!u8g2) return;
    MarketAsset localAssets[8];
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        for (int i = 0; i < 8; ++i) localAssets[i] = assets[i];
        xSemaphoreGive(dataMutex);
    }

    u8g2->clearBuffer();
    if (activeView == 0) {
        drawHeaderFooter("NBP CURRENCY DESK (TABELA A)", "[BOOT] Refresh");
        renderGrid2x2(0, localAssets);
    } else if (activeView == 1) {
        drawHeaderFooter("CRYPTO & GOLD MARKET TICKER", "[BOOT] Refresh");
        renderGrid2x2(4, localAssets);
    } else {
        renderViewFullChart(localAssets[chartAssetIdx]);
    }
    u8g2->sendBuffer();
    displayDirty = false;
}

// =============================================================================
// WebUI & Serial Commands
// =============================================================================
static void setupWebServer() {
    server.on("/", HTTP_GET, []() {
        String html = "<!DOCTYPE html><html lang='pl'><head><meta charset='utf-8'>";
        html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
        html += "<title>NBP &amp; Crypto Desk | Waveshare RLCD</title>";
        html += "<style>body{font-family:system-ui,sans-serif;background:#0b1020;color:#f1f5f9;margin:0;padding:18px;}";
        html += ".card{max-width:660px;margin:0 auto 16px;background:#131b2e;border:1px solid #26314d;border-radius:12px;padding:18px;}";
        html += "input,button,.btn{width:100%;padding:9px;margin:5px 0 10px;border-radius:8px;border:1px solid #334155;background:#090d16;color:#fff;box-sizing:border-box;}";
        html += "button,.btn{background:#0284c7;border:0;font-weight:600;cursor:pointer;text-align:center;text-decoration:none;display:inline-block;}";
        html += "table{width:100%;border-collapse:collapse;font-size:14px;}th,td{padding:8px;border-bottom:1px solid #26314d;text-align:left;}</style></head><body>";

        html += "<div class='card'><h2>&#128178; Biurkowy Ticker Walut (NBP) i Rynków</h2>";
        html += "<p>Tabela NBP: <strong>" + nbpEffectiveDate + "</strong> | Kurs USD/PLN: <strong>" + String(usdPlnRate, 4) + " PLN</strong></p>";
        html += "<table><tr><th>Instrument</th><th>Kurs</th><th>Wartość PLN</th><th>Zmiana 24h</th></tr>";
        for (int i = 0; i < 8; ++i) {
            html += "<tr><td><strong>" + assets[i].pair_label + "</strong></td>";
            html += "<td>" + (assets[i].valid ? String(assets[i].price, assets[i].is_fiat_nbp ? 4 : 2) : "--") + "</td>";
            html += "<td>" + (assets[i].valid ? String(assets[i].price_pln, assets[i].is_fiat_nbp ? 4 : 0) + " PLN" : "--") + "</td>";
            html += "<td>" + (assets[i].valid ? String(assets[i].change_pct, 2) + "%" : "--") + "</td></tr>";
        }
        html += "</table><br><a class='btn' href='/launcher'>Powrót do MultiBoot Launchera</a></div>";

        html += "<div class='card'><h3>Konfiguracja Instrumentów Rynkowych (Sloty 5..8)</h3><form method='POST' action='/save'>";
        for (int i = 4; i < 8; ++i) {
            html += "<div style='display:grid;grid-template-columns:120px 1fr;gap:8px;'>";
            html += "<input name='c" + String(i) + "_cd' value='" + assets[i].code + "' placeholder='Etykieta (np. BTC)'>";
            html += "<input name='c" + String(i) + "_sy' value='" + assets[i].api_symbol + "' placeholder='Symbol Binance (np. BTCUSDT)'>";
            html += "</div>";
        }
        html += "<button type='submit'>Zapisz i Odśwież</button></form></div></body></html>";
        server.send(200, "text/html", html);
    });

    server.on("/save", HTTP_POST, []() {
        Preferences p;
        p.begin("markets", false);
        for (int i = 4; i < 8; ++i) {
            String kCd = "c" + String(i) + "_cd";
            String kSy = "c" + String(i) + "_sy";
            if (server.hasArg(kCd) && server.hasArg(kSy)) {
                String cd = server.arg(kCd); cd.trim(); cd.toUpperCase();
                String sy = server.arg(kSy); sy.trim(); sy.toUpperCase();
                if (!cd.isEmpty() && !sy.isEmpty()) {
                    assets[i].code = cd;
                    assets[i].pair_label = cd + " / USD";
                    assets[i].api_symbol = sy;
                    p.putString(kCd.c_str(), cd);
                    p.putString(kSy.c_str(), sy);
                }
            }
        }
        p.end();
        fetchNowReq = true;
        displayDirty = true;
        server.sendHeader("Location", "/");
        server.send(302, "text/plain", "");
    });

    server.on("/api/status", HTTP_GET, []() {
        JsonDocument doc;
        doc["nbp_date"] = nbpEffectiveDate;
        doc["usd_pln"] = usdPlnRate;
        doc["view"] = activeView;
        doc["eur_pln"] = assets[0].price;
        doc["btc_usd"] = assets[4].price;
        doc["eth_usd"] = assets[5].price;
        doc["gold_usd"] = assets[7].price;
        doc["bat_pct"] = batPercent;
        String out;
        serializeJson(doc, out);
        server.send(200, "application/json", out);
    });

    server.on("/launcher", HTTP_GET, []() {
        server.send(200, "text/plain", "Returning to MultiBoot Launcher...");
        delay(150);
        returnToLauncher();
    });

    server.begin();
}

static void handleSerialCommands() {
    if (!Serial.available()) return;
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.isEmpty()) return;

    Serial.printf("[COMMAND] %s\n", line.c_str());
    if (line == "STATUS") {
        Serial.printf("Status: MARKETS_READY | View: %d | NBP: %s | EUR: %.4f | USD: %.4f | CHF: %.4f | GBP: %.4f | BTC: %.0f USD | GOLD: %.1f USD\n",
                      activeView, nbpEffectiveDate.c_str(),
                      assets[0].price, assets[1].price, assets[2].price, assets[3].price,
                      assets[4].price, assets[7].price);
    } else if (line.startsWith("VIEW ")) {
        activeView = constrain(line.substring(5).toInt(), 0, 2);
        saveStateToNvs();
        displayDirty = true;
        Serial.printf("[MARKETS] Switched to View %d\n", activeView);
    } else if (line == "NEXT") {
        chartAssetIdx = (chartAssetIdx + 1) % 8;
        saveStateToNvs();
        displayDirty = true;
        Serial.printf("[MARKETS] Chart asset [%d]: %s\n", chartAssetIdx, assets[chartAssetIdx].pair_label.c_str());
    } else if (line == "FETCH") {
        fetchNowReq = true;
        Serial.println("[MARKETS] Refresh queued.");
    } else if (line == "DEMO") {
        injectDemoData();
    } else if (line == "LAUNCHER") {
        returnToLauncher();
    }
}

// =============================================================================
// Setup & Loop
// =============================================================================
void setup() {
    Serial.setRxBufferSize(4096);
    Serial.begin(115200);
    uint32_t t0 = millis();
    while (!Serial && (millis() - t0 < 800)) delay(10);

    Serial.println("\n=======================================================");
    Serial.println("  Waveshare ESP32-S3 RLCD 4.2\" NBP & Crypto Desk");
    Serial.println("=======================================================");

    const esp_partition_t *launcher = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    if (launcher) {
        esp_ota_set_boot_partition(launcher);
        Serial.printf("[BOOT] Next boot armed to Launcher (%s)\n", launcher->label);
    }

    pinMode(PIN_PA_ENABLE, OUTPUT);
    digitalWrite(PIN_PA_ENABLE, LOW);
    pinMode(PIN_BTN_BOOT, INPUT_PULLUP);
    pinMode(PIN_BTN_KEY, INPUT_PULLUP);

    dataMutex = xSemaphoreCreateMutex();
    loadMarketConfig();

    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);
    display.begin(0, U8G2_R1);
    u8g2 = display.getU8g2();

    Adc_PortInit();
    batVoltage = Adc_GetBatteryVoltage();
    batPercent = Adc_GetBatteryLevel(batVoltage);

    shtc3Ok = shtc3_init();
    if (shtc3Ok) shtc3_read(&roomTemp, &roomHumi);

    rtcOk = pcf85063_init();
    if (rtcOk) {
        struct tm rt;
        if (pcf85063_read_time(&rt) && rt.tm_year >= 124) {
            time_t t = mktime(&rt);
            struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
            settimeofday(&tv, NULL);
        }
    }

    u8g2->clearBuffer();
    u8g2->setDrawColor(1);
    u8g2->setFont(u8g2_font_helvB14_tr);
    u8g2->drawStr(32, 120, "NBP CURRENCY & CRYPTO DESK");
    u8g2->setFont(u8g2_font_6x10_tr);
    u8g2->drawStr(32, 148, "Fetching NBP Table A & Crypto 30D Charts...");
    u8g2->sendBuffer();

    String ssid, pass;
    if (loadSharedWifi(ssid, pass)) {
        Serial.printf("[WIFI] Connecting to '%s'...\n", ssid.c_str());
        WiFi.mode(WIFI_STA);
        WiFi.begin(ssid.c_str(), pass.c_str());
        uint32_t wt = millis();
        while (WiFi.status() != WL_CONNECTED && (millis() - wt < WIFI_CONNECT_TIMEOUT_MS)) delay(150);
    }
    if (WiFi.status() == WL_CONNECTED) {
        wifiConnected = true;
        wifiIp = WiFi.localIP().toString();
        Serial.printf("[WIFI] Connected! IP: %s\n", wifiIp.c_str());
    } else {
        WiFi.mode(WIFI_AP);
        WiFi.softAP(SOFTAP_SSID, SOFTAP_PASS);
        wifiIp = WiFi.softAPIP().toString();
        feedStatus = "OFFLINE";
        Serial.printf("[WIFI] Fallback AP: %s (IP: %s)\n", SOFTAP_SSID, wifiIp.c_str());
    }

    setupWebServer();
    xTaskCreatePinnedToCore(netWorkerTask, "markets_net", 8192, NULL, 1, NULL, 0);
    updateDisplay();
    Serial.println("[OK] NBP & Crypto Desk ready!");
}

void loop() {
    uint32_t now = millis();
    server.handleClient();
    handleSerialCommands();

    bool keyNow = digitalRead(PIN_BTN_KEY);
    if (keyNow == LOW && lastKeyState == HIGH) {
        keyPressMs = now;
        keyLongHandled = false;
    } else if (keyNow == LOW && lastKeyState == LOW) {
        if (!keyLongHandled && (now - keyPressMs >= 1800)) {
            keyLongHandled = true;
            returnToLauncher();
        }
    } else if (keyNow == HIGH && lastKeyState == LOW) {
        if (!keyLongHandled && (now - keyPressMs >= 35)) {
            activeView = (activeView + 1) % 3;
            saveStateToNvs();
            displayDirty = true;
        }
    }
    lastKeyState = keyNow;

    bool bootNow = digitalRead(PIN_BTN_BOOT);
    if (bootNow == LOW && lastBootState == HIGH) {
        bootPressMs = now;
    } else if (bootNow == HIGH && lastBootState == LOW) {
        if (now - bootPressMs >= 35) {
            if (activeView == 2) {
                chartAssetIdx = (chartAssetIdx + 1) % 8;
                saveStateToNvs();
            } else {
                fetchNowReq = true;
            }
            displayDirty = true;
        }
    }
    lastBootState = bootNow;

    if (now - lastSensorRead >= SENSOR_INTERVAL_MS) {
        lastSensorRead = now;
        if (shtc3Ok) shtc3_read(&roomTemp, &roomHumi);
    }
    if (now - lastBatRead >= BATTERY_INTERVAL_MS) {
        lastBatRead = now;
        float v = Adc_GetBatteryVoltage();
        if (v > 0.5f) {
            batVoltage = 0.85f * batVoltage + 0.15f * v;
            batPercent = Adc_GetBatteryLevel(batVoltage);
        }
    }

    if (displayDirty) {
        updateDisplay();
    }
    delay(15);
}
