/*
 * Cyberdeck ESP32-S3 Animation Sketch
 * Organized: Boot → Telemetry → City → Mountain → Ident → Matrix → Scanner → Radar
 */

#include <Arduino_GFX_Library.h>
#include <SPI.h>
#include <math.h>
#include <Wire.h>
#include <INA226_WE.h>
#include <stdlib.h> // For dtostrf (float to string conversion)

#if !defined(ARDUINO_ARCH_ESP32)
#error "Select Tools > Board > Seeed Studio XIAO ESP32S3"
#endif

#define INA_ADDRESS 0x40
INA226_WE ina(INA_ADDRESS);

// =======================================================
// FORWARD DECLARATIONS (Must be before any function uses them)
// =======================================================

// Enums must be declared before any function uses them
enum AnimMode : uint8_t { ANIM_TELEMETRY = 0, ANIM_CITY = 1, ANIM_MOUNTAIN = 2, ANIM_IDENT = 3, ANIM_MATRIX = 4, ANIM_SCANNER = 5, ANIM_RADAR = 6, ANIM_COUNT };
enum BtnEvent : uint8_t { BTN_NONE = 0, BTN_SHORT = 1, BTN_LONG = 2 };
enum BootMode : uint8_t { BOOT_MODE_BOOT, BOOT_MODE_RAIN, BOOT_MODE_TRANSITION, BOOT_MODE_GLITCH, BOOT_MODE_DONE };
enum BootGlitchItem : uint8_t { BOOT_ITEM_SKULL = 0, BOOT_ITEM_PRE = 1, BOOT_ITEM_TEXT = 2 };

// Structs
struct Pt { int16_t x, y; };
struct Building { int16_t x, w, h; };
struct WindowCell { int16_t x, y; bool on; };
struct Cloud { int16_t x, y, vx, lastDrawnX; };
struct BootIcon { int16_t x, y; uint8_t speed; uint32_t bornMs; uint16_t fadeStartMs; };
struct Star { int16_t x, y; uint8_t level, twRate; };

static void drawTextR180(int16_t x, int16_t y, const char *s, uint16_t col, uint8_t scale);

static uint32_t interactionStartMs = 0;
static const uint16_t INTERACTION_FADE_MS = 1800;
static bool interactionActive = false;

// Thermistor and Power
#define THERM_PIN A0
#define SERIES_RESISTOR 10000.0
#define THERM_BETA 3950.0
#define THERM_R0 10000.0
#define THERM_T0 298.15  // 25C in Kelvin

float tempC = 0.0;
float tempF = 0.0;
uint32_t lastTempRead = 0;
bool useFahrenheit = true;

// --- UI polish state ---
float tempFiltered = 0;
bool tempInitialized = false;

uint32_t lastScanlineTick = 0;
int scanlineY = 0;


uint16_t tempToColor(float t) {

  if (useFahrenheit) {
    if (t < 70) return make565(0, 180, 255);   // cool blue
    if (t < 85) return make565(0, 255, 120);   // green
    if (t < 100) return make565(255, 200, 0);  // yellow
    return make565(255, 40, 0);                // red
  } else {
    if (t < 20) return make565(0, 180, 255);
    if (t < 30) return make565(0, 255, 120);
    if (t < 38) return make565(255, 200, 0);
    return make565(255, 40, 0);
  }
}

float busVoltage = 0;
float current_mA = 0;
float power_mW = 0;
uint32_t lastPowerRead = 0;
bool inaPresent = false;

// Telemetry display cache (used only in ANIM_TELEMETRY to avoid full-frame redraw flicker)
static bool telemetryNeedsFullRedraw = true;
static int32_t telePrevBusCenti = 2147483647L;
static int32_t telePrevCurrent = 2147483647L;
static int32_t telePrevTempTenths = 2147483647L;
static int32_t telePrevFillW = -1;
static bool telePrevUnitF = true;
static int8_t telePrevInaOnline = -1; // -1 forces first draw
static bool teleForceBarRedraw = false;

// =======================================================
// 1. HARDWARE CONFIGURATION
// =======================================================

// Display pins
#define TFT_CS   D1
#define TFT_DC   D2
#define TFT_RST  D3
#define TFT_SCK  D8
#define TFT_MOSI D10
#define TFT_MISO GFX_NOT_DEFINED

// Button
#define BTN_PIN D6
#define BTN_ENABLED true

#define BTN2_PIN D7
#define BTN2_ENABLED true

// INA226 pins
#define INA_SDA D4
#define INA_SCL D5

// Display geometry
#define PHYS_W 170
#define PHYS_H 320
#define X_OFFSET 35
#define Y_OFFSET 0

// Logical canvas (landscape)
#define LOG_W 320
#define LOG_H 170

// =======================================================
// 2. GLOBAL OBJECTS & STATE
// =======================================================

Arduino_DataBus *bus = new Arduino_HWSPI(TFT_DC, TFT_CS, TFT_SCK, TFT_MOSI, TFT_MISO, &SPI, true);
Arduino_GFX *gfx = new Arduino_ST7789(bus, TFT_RST, 0, true, PHYS_W, PHYS_H, X_OFFSET, Y_OFFSET);

AnimMode animMode = ANIM_TELEMETRY;

// =======================================================
// 3. COLOR PALETTE
// =======================================================

static inline uint16_t make565(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

const uint16_t C_BLACK   = 0x0000;
const uint16_t CLOUD_C   = make565(220, 200, 225);
const uint16_t BUILDING  = make565(10, 10, 20);
const uint16_t WINDOW_ON = make565(255, 220, 120);
const uint16_t SKY_BOT   = make565(220, 150, 230);
const uint16_t SKY_TOP   = make565(30, 35, 90);

// Night colors
const uint16_t NIGHT_TOP   = make565(5, 6, 18);
const uint16_t NIGHT_BOT   = make565(22, 24, 55);
const uint16_t MOUNTAIN_C  = make565(6, 7, 16);
const uint16_t MOUNTAIN_C2 = make565(10, 12, 25);
const uint16_t MOON_CORE   = make565(255, 235, 120);
const uint16_t MOON_GLOW1  = make565(180, 160, 70);
const uint16_t MOON_GLOW2  = make565(110, 100, 45);
const uint16_t STAR_DIM    = make565(120, 120, 140);
const uint16_t STAR_BRIGHT = make565(230, 230, 255);

const uint16_t C_WHITE = 0xFFFF;
const uint16_t C_PURP  = make565(180, 40, 220);
const uint16_t C_PWR_NUM = make565(235, 120, 255);
const uint16_t C_GREEN = make565(40, 220, 80);
const uint16_t C_DARK  = make565(40, 40, 60);
const uint16_t BOOT_BG = 0x0000;
const uint16_t BOOT_FG = 0xFFFF;
const uint16_t BOOT_FG_FAINT = make565(120, 120, 140);

// =======================================================
// 4. COORDINATE TRANSFORMATION (Rotation 90° CW)
// =======================================================

static inline int16_t toXP(int16_t x, int16_t y) { (void)x; return y; }
static inline int16_t toYP(int16_t x, int16_t y) { (void)y; return (PHYS_H - 1 - x); }

// =======================================================
// 5. LOW-LEVEL DRAWING PRIMITIVES
// =======================================================

static inline bool clipPhysPixel(int16_t xp, int16_t yp) {
  return ((uint16_t)xp < (uint16_t)PHYS_W) && ((uint16_t)yp < (uint16_t)PHYS_H);
}

static inline bool clipPhysVLine(int16_t x, int16_t &y, int16_t &h) {
  if (h <= 0) return false;
  if (x < 0 || x >= PHYS_W) return false;
  if (y < 0) { h += y; y = 0; }
  if (y + h > PHYS_H) h = PHYS_H - y;
  return (h > 0);
}

static inline bool clipPhysRect(int16_t &x, int16_t &y, int16_t &w, int16_t &h) {
  if (w <= 0 || h <= 0) return false;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > PHYS_W) w = PHYS_W - x;
  if (y + h > PHYS_H) h = PHYS_H - y;
  return (w > 0 && h > 0);
}

// Rotated drawing functions
static inline void drawPixelR(int16_t x, int16_t y, uint16_t c) {
  if ((uint16_t)x >= LOG_W || (uint16_t)y >= LOG_H) return;
  int16_t xp = toXP(x, y);
  int16_t yp = toYP(x, y);
  if (!clipPhysPixel(xp, yp)) return;
  gfx->drawPixel(xp, yp, c);
}

static void drawLineR(int16_t x0, int16_t y0,
                      int16_t x1, int16_t y1,
                      uint16_t c)
{
  int16_t dx = abs(x1 - x0);
  int16_t sx = x0 < x1 ? 1 : -1;
  int16_t dy = -abs(y1 - y0);
  int16_t sy = y0 < y1 ? 1 : -1;
  int16_t err = dx + dy;

  while (true) {
    drawPixelR(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int16_t e2 = 2 * err;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}


static inline void drawFastHLineR(int16_t x, int16_t y, int16_t w, uint16_t c) {
  if (y < 0 || y >= LOG_H || w <= 0) return;
  if (x < 0) { w += x; x = 0; }
  if (x + w > LOG_W) w = LOG_W - x;
  if (w <= 0) return;
  
  int16_t xp = toXP(x, y);
  int16_t yp_start = toYP(x, y);
  int16_t py = yp_start - (w - 1);
  int16_t ph = w;
  
  if (!clipPhysVLine(xp, py, ph)) return;
  gfx->drawFastVLine(xp, py, ph, c);
}

static inline void drawFastVLineR(int16_t x, int16_t y, int16_t h, uint16_t c) {
  if (x < 0 || x >= LOG_W || h <= 0) return;
  if (y < 0) { h += y; y = 0; }
  if (y + h > LOG_H) h = LOG_H - y;
  if (h <= 0) return;
  
  int16_t xp = y;
  int16_t yp = (PHYS_H - 1 - x);
  int16_t w = h;
  
  if (xp < 0) { w += xp; xp = 0; }
  if (xp + w > PHYS_W) w = PHYS_W - xp;
  int16_t hh = 1;
  if (!clipPhysRect(xp, yp, w, hh)) return;
  gfx->drawFastHLine(xp, yp, w, c);
}

static inline void fillRectR(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) {
  if (w <= 0 || h <= 0) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > LOG_W) w = LOG_W - x;
  if (y + h > LOG_H) h = LOG_H - y;
  if (w <= 0 || h <= 0) return;
  
  int16_t px = y;
  int16_t py = (PHYS_H - 1 - (x + w - 1));
  int16_t pw = h;
  int16_t ph = w;
  
  if (!clipPhysRect(px, py, pw, ph)) return;
  gfx->fillRect(px, py, pw, ph, c);
}

static inline void drawRectR(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) {
  if (w <= 0 || h <= 0) return;
  drawFastHLineR(x, y, w, c);
  drawFastHLineR(x, y + h - 1, w, c);
  drawFastVLineR(x, y, h, c);
  drawFastVLineR(x + w - 1, y, h, c);
}

// =======================================================
// 6. UTILITY FUNCTIONS
// =======================================================

static inline uint16_t lerp565(uint16_t a, uint16_t b, uint8_t t) {
  uint8_t ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
  uint8_t br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
  uint8_t rr = (uint8_t)((ar * (255 - t) + br * t) / 255);
  uint8_t rg = (uint8_t)((ag * (255 - t) + bg * t) / 255);
  uint8_t rb = (uint8_t)((ab * (255 - t) + bb * t) / 255);
  return (rr << 11) | (rg << 5) | rb;
}

// Button handling
static const uint16_t BTN_DEBOUNCE_MS = 25;
static const uint16_t BTN_LONG_MS = 900;

BtnEvent buttonEvent() {
  if (!BTN_ENABLED) return BTN_NONE;
  
  static uint8_t stable = HIGH;
  static uint8_t lastRead = HIGH;
  static uint32_t lastChange = 0;
  static uint32_t pressedAt = 0;
  static bool longFired = false;
  
  uint8_t r = digitalRead(BTN_PIN);
  
  if (r != lastRead) {
    lastRead = r;
    lastChange = millis();
  }
  
  if ((uint32_t)(millis() - lastChange) > BTN_DEBOUNCE_MS) {
    if (stable != lastRead) {
      stable = lastRead;
      if (stable == LOW) {
        pressedAt = millis();
        longFired = false;
      } else {
        if (!longFired) return BTN_SHORT;
      }
    }
  }
  
  if (stable == LOW && !longFired) {
    if ((uint32_t)(millis() - pressedAt) >= BTN_LONG_MS) {
      longFired = true;
      return BTN_LONG;
    }
  }
  
  return BTN_NONE;
}

BtnEvent button2Event() {
  if (!BTN2_ENABLED) return BTN_NONE;

  static uint8_t stable = HIGH;
  static uint8_t lastRead = HIGH;
  static uint32_t lastChange = 0;
  static uint32_t pressedAt = 0;
  static bool longFired = false;

  uint8_t r = digitalRead(BTN2_PIN);

  if (r != lastRead) {
    lastRead = r;
    lastChange = millis();
  }

  if ((uint32_t)(millis() - lastChange) > BTN_DEBOUNCE_MS) {
    if (stable != lastRead) {
      stable = lastRead;
      if (stable == LOW) {
        pressedAt = millis();
        longFired = false;
      } else {
        if (!longFired) return BTN_SHORT;
      }
    }
  }

  if (stable == LOW && !longFired) {
    if ((uint32_t)(millis() - pressedAt) >= BTN_LONG_MS) {
      longFired = true;
      return BTN_LONG;
    }
  }

  return BTN_NONE;
}

// =======================================================
// 6.5 Thermistor and Power
// =======================================================

void updateThermistorIfDue() {

  if (millis() - lastTempRead < 500) return;
  lastTempRead = millis();

  const int samples = 15;
  uint32_t sum = 0;

  for (int i = 0; i < samples; i++) {
    sum += analogRead(THERM_PIN);
    delayMicroseconds(200);
  }

  float adc = sum / (float)samples;
  adc = constrain(adc, 1.0f, 4094.0f);

  if (adc <= 0) return;

  float resistance = SERIES_RESISTOR * ((4095.0 / adc) - 1.0);

  float tempK = 1.0 / ( (1.0 / THERM_T0) +
                        (1.0 / THERM_BETA) * log(resistance / THERM_R0) );

  tempC = tempK - 273.15;
  tempF = tempC * 9.0 / 5.0 + 32.0;

  float rawDisplay = useFahrenheit ? tempF : tempC;

  if (!tempInitialized) {
    tempFiltered = rawDisplay;
    tempInitialized = true;
  } else {
    tempFiltered = tempFiltered * 0.90f + rawDisplay * 0.10f;
  }

}

void updateINAIfDue() {

  if (!inaPresent) return;

  if (millis() - lastPowerRead < 500) return;
  lastPowerRead = millis();

  busVoltage = ina.getBusVoltage_V();
  current_mA = ina.getCurrent_mA();
  power_mW = ina.getBusPower();
}

void drawTelemetry() {

  char buf[16];
  const int leftW = (LOG_W * 2) / 3; // 2/3 power panel
  const int rightX = leftW;
  const int rightW = LOG_W - rightX; // 1/3 thermal panel

  const int panelPad = 8;

  const int vLabelY = 34;
  const int vValueY = 50;
  const int cLabelY = 92;
  const int cValueY = 106;
  const int statusY = 150;

  const int tempBarW = 12;
  const int tempBarX = LOG_W - tempBarW - 5; // far-right edge gauge
  const int tempBarY = 26;
  const int tempBarH = LOG_H - 40;
  const int tempInnerW = tempBarW - 2;
  const int tempInnerH = tempBarH - 2;
  const int tempAreaX = rightX + panelPad;
  const int tempAreaW = (tempBarX - 4) - tempAreaX;
  const int tempValueY = 72;

  // ===============================
  // FULL REDRAW
  // ===============================
  if (telemetryNeedsFullRedraw) {

    fillRectR(0, 0, LOG_W, LOG_H, C_BLACK);

    telePrevBusCenti = 2147483647L;
    telePrevCurrent = 2147483647L;
    telePrevTempTenths = 2147483647L;
    telePrevFillW = -1;
    telePrevUnitF = !useFahrenheit;
    telePrevInaOnline = -1;
    teleForceBarRedraw = true;

    telemetryNeedsFullRedraw = false;
  }

  // Repaint static telemetry chrome every frame so scanline erase doesn't leave holes.
  drawFastVLineR(rightX, 0, LOG_H, C_DARK);

  drawTextR(10, 10, "POWER BUS", C_WHITE, 1);
  drawFastHLineR(10, 22, leftW - 20, C_DARK);
  drawTextR(10, vLabelY, "VOLTAGE", C_WHITE, 1);
  drawTextR(10, cLabelY, "CURRENT", C_WHITE, 1);

  drawTextR(rightX + panelPad, 10, "THERMAL", C_WHITE, 1);
  drawFastHLineR(rightX + panelPad, 22, rightW - panelPad * 2, C_DARK);

  drawRectR(tempBarX, tempBarY, tempBarW, tempBarH, C_WHITE);
  for (int i = 1; i < 4; i++) {
    int ty = tempBarY + (tempBarH * i) / 4;
    drawLineR(tempBarX + 3, ty, tempBarX + tempBarW - 4, ty, C_DARK);
  }

  // ===============================
  // POWER
  // ===============================
  int32_t busCenti = (int32_t)lroundf(busVoltage * 100.0f);
  if (busCenti != telePrevBusCenti) {

    fillRectR(10, vValueY, leftW - 20, 30, C_BLACK);
    dtostrf(busVoltage, 1, 2, buf);
    drawTextR180(10, vValueY, buf, C_PWR_NUM, 3);

    int valueLen = strlen(buf);
    int unitX = 10 + (valueLen * 18) + 4;
    drawTextR(unitX, vValueY + 7, "V", C_PWR_NUM, 1);

    telePrevBusCenti = busCenti;
  }

  int32_t currRounded = (int32_t)lroundf(current_mA);
  if (currRounded != telePrevCurrent) {

    fillRectR(10, cValueY, leftW - 20, 26, C_BLACK);
    dtostrf(current_mA, 1, 0, buf);
    drawTextR180(10, cValueY, buf, C_PWR_NUM, 2);

    int valueLen = strlen(buf);
    int unitX = 10 + (valueLen * 12) + 4;
    drawTextR(unitX, cValueY + 4, "MA", C_PWR_NUM, 1);

    telePrevCurrent = currRounded;
  }

  // Status line in power panel (redraw only when state changes to avoid flicker)
  int8_t inaOnlineState = inaPresent ? 1 : 0;
  if (inaOnlineState != telePrevInaOnline) {
    fillRectR(10, statusY, leftW - 20, 10, C_BLACK);
    drawTextR(10, statusY, inaPresent ? "STATUS INA ONLINE" : "STATUS INA OFFLINE", C_DARK, 1);
    telePrevInaOnline = inaOnlineState;
  }

  // ===============================
  // TEMPERATURE (RIGHT PANEL READOUT)
  // ===============================
  float displayTemp = tempFiltered;

  int32_t tempTenths = (int32_t)lroundf(displayTemp * 10.0f);

  if ((tempTenths != telePrevTempTenths) ||
      (telePrevUnitF != useFahrenheit)) {

    fillRectR(tempAreaX, tempValueY, tempAreaW, 34, C_BLACK);

    uint16_t tempColor = tempToColor(displayTemp);

    dtostrf(displayTemp, 1, 1, buf);

    int textWidth = strlen(buf) * 18;
    int tx = tempAreaX + (tempAreaW - textWidth) / 2;

    // Draw temp using 180 glyph orientation to keep numerals upright on this panel mapping.
    drawTextR180(tx + 1, tempValueY + 1, buf, C_BLACK, 3); // shadow
    drawTextR180(tx, tempValueY, buf, tempColor, 3);       // main temp
    // Unit glyphs render correctly with normal rotated text in this panel mapping.
    drawTextR(tx + textWidth + 2, tempValueY + 8,
              useFahrenheit ? "F" : "C",
              tempColor, 1);

    telePrevTempTenths = tempTenths;
    telePrevUnitF = useFahrenheit;
  }

  // ===============================
  // TEMP BAR (VERTICAL RIGHT EDGE)
  // ===============================
  float minT = useFahrenheit ? 60.0f : 15.0f;
  float maxT = useFahrenheit ? 120.0f : 50.0f;
  float range = maxT - minT;

  float pct = (displayTemp - minT) / range;
  pct = constrain(pct, 0.0f, 1.0f);

  int fillH = (int)(tempInnerH * pct);

  uint16_t tempColor = tempToColor(displayTemp);

  // subtle pulse if hot
  if (pct > 0.85f) {
    float pulse = (sin(millis() * 0.005f) + 1.0f) * 0.1f + 0.9f;
    tempColor = gfx->color565(
      (uint8_t)(255 * pulse),
      0,
      0
    );
  }

  if (fillH != telePrevFillW || teleForceBarRedraw) {

    fillRectR(tempBarX + 1, tempBarY + 1, tempInnerW, tempInnerH, C_BLACK);

    if (fillH > 0) {
      int fillY = tempBarY + 1 + (tempInnerH - fillH);
      fillRectR(tempBarX + 1, fillY,
                tempInnerW,
                fillH,
                tempColor);
    }

    telePrevFillW = fillH;
    teleForceBarRedraw = false;
  }

  // ===============================
  // SUBTLE SCANLINE LIFE
  // ===============================
  if (millis() - lastScanlineTick > 32) {
    lastScanlineTick = millis();

    // Full-width scanline test mode.
    int erasedY = scanlineY;
    fillRectR(0, erasedY, LOG_W, 1, C_BLACK);

    scanlineY++;
    if (scanlineY >= LOG_H) scanlineY = 0;

    uint8_t glow = (uint8_t)random(14, 34); // wider variation makes jitter more visible
    if (random(0, 8) == 0) glow = (uint8_t)random(34, 46); // occasional brighter pulse
    drawLineR(0, scanlineY, LOG_W - 1, scanlineY, gfx->color565(glow, glow, glow));

    // Force dynamic blocks to repaint after their row was erased by scanline.
    if (erasedY >= vValueY && erasedY < (vValueY + 30)) telePrevBusCenti = 2147483647L;
    if (erasedY >= cValueY && erasedY < (cValueY + 26)) telePrevCurrent = 2147483647L;
    if (erasedY >= tempValueY && erasedY < (tempValueY + 34)) telePrevTempTenths = 2147483647L;
    if (erasedY >= statusY && erasedY < (statusY + 10)) telePrevInaOnline = -1;
    if (erasedY >= (tempBarY + 1) && erasedY < (tempBarY + 1 + tempInnerH)) teleForceBarRedraw = true;
  }
}

// =======================================================
// 7. FONT & TEXT RENDERING
// =======================================================

static const uint8_t FONT5x7[38][5] PROGMEM = {
  {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
  {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
  {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
  {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
  {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
  {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
  {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
  {0x1F,0x20,0x40,0x20,0x1F}, {0x7F,0x20,0x18,0x20,0x7F}, {0x63,0x14,0x08,0x14,0x63},
  {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
  {0x3E,0x45,0x49,0x51,0x3E}, {0x00,0x21,0x7F,0x01,0x00}, {0x21,0x43,0x45,0x49,0x31},
  {0x42,0x41,0x51,0x69,0x46}, {0x0C,0x14,0x24,0x7F,0x04}, {0x72,0x51,0x51,0x51,0x4E},
  {0x1E,0x29,0x49,0x49,0x06}, {0x40,0x47,0x48,0x50,0x60}, {0x36,0x49,0x49,0x49,0x36},
  {0x30,0x49,0x49,0x4A,0x3C}, {0x00,0x00,0x00,0x00,0x00}, {0x00,0x60,0x60,0x00,0x00}
};

static inline int fontIndex(char ch) {
  if (ch >= 'A' && ch <= 'Z') return ch - 'A';
  if (ch >= '0' && ch <= '9') return 26 + (ch - '0');
  if (ch == ' ') return 36;
  if (ch == '.') return 37;
  return 36;
}

static void drawChar5x7R(int16_t x, int16_t y, char ch, uint16_t col, uint8_t scale) {
  int idx = fontIndex(ch);
  for (int cx = 0; cx < 5; cx++) {
    uint8_t bits = pgm_read_byte(&FONT5x7[idx][cx]);
    for (int cy = 0; cy < 7; cy++) {
      if (bits & (1 << cy)) {
        if (scale == 1) drawPixelR(x + cx, y + cy, col);
        else fillRectR(x + cx * scale, y + cy * scale, scale, scale, col);
      }
    }
  }
}

static void drawTextR(int16_t x, int16_t y, const char *s, uint16_t col, uint8_t scale) {
  int16_t cx = x;
  while (*s) {
    char ch = *s++;
    if (ch >= 'a' && ch <= 'z') ch = ch - 'a' + 'A';
    drawChar5x7R(cx, y, ch, col, scale);
    cx += (6 * scale);
  }
}

static void drawChar5x7R180(int16_t x, int16_t y, char ch, uint16_t col, uint8_t scale) {
  int idx = fontIndex(ch);
  for (int cx = 0; cx < 5; cx++) {
    uint8_t bits = pgm_read_byte(&FONT5x7[idx][cx]);
    for (int cy = 0; cy < 7; cy++) {
      if (bits & (1 << cy)) {
        int16_t px = x + cx * scale;
        int16_t py = y + ((ch == '.') ? cy : (6 - cy)) * scale;
        if (scale == 1) drawPixelR(px, py, col);
        else fillRectR(px, py, scale, scale, col);
      }
    }
  }
}

static void drawTextR180(int16_t x, int16_t y, const char *s, uint16_t col, uint8_t scale) {
  int16_t cx = x;
  while (*s) {
    char ch = *s++;
    if (ch >= 'a' && ch <= 'z') ch = ch - 'a' + 'A';
    drawChar5x7R180(cx, y, ch, col, scale);
    cx += (6 * scale);
  }
}

// =====================
// 8. IDENT (CYBERTHUMM) animation with multiple random modes
// =====================
enum IdentMode : uint8_t {
  IDENT_SCANLINE = 0,
  IDENT_LOCKON   = 1,
  // add more later:
  // IDENT_TYPEIN = 2,
  // IDENT_COLLAPSE = 3,
  IDENT_MODE_COUNT
};

struct IdentState {
  bool active = false;
  IdentMode mode = IDENT_SCANLINE;
  uint32_t startMs = 0;
 

  // shared layout
  int16_t x = 0, y = 0;
  uint8_t scale = 2;

  // scanline state
  int16_t scanY = 0;
  uint8_t pass = 0;
  uint32_t lastTick = 0;
  uint8_t glow = 0;   // 0..255
  uint16_t scanHotCol = 0xFFFF;  // chosen neon color for this scan cycle

  // lock-on state
  bool locked[16];
  uint8_t lockCount = 0;
  uint32_t lastLockTick = 0;
  uint8_t phase[16];   // per-letter phase (0..255)
  uint8_t rate[16];    // per-letter speed

};

static inline bool scanNoiseHit(uint16_t chance = 14) {
  // Lower = more noise (e.g. 8 is heavy, 20 is subtle)
  return random(0, chance) == 0;
}

static IdentState ident;
static uint16_t identBaseColor = make565(190,120,255);
static uint16_t identFlashColor = make565(190,120,255);

static const char *IDENT_TEXT = "CYBERTHUMM";
static const uint8_t IDENT_LEN = 10; // length of "CYBERTHUMM"

static inline void identPickMode() {
  ident.mode = (IdentMode)(random((int)IDENT_MODE_COUNT));
}

static uint16_t randomNeon565() {
  // A small curated palette looks better than pure random RGB
  static const uint16_t pal[] = {
    make565(190, 120, 255), // violet
    make565(120, 255, 160), // mint
    make565(80, 200, 255),  // cyan
    make565(255, 120, 220), // magenta
    make565(255, 210, 120), // amber
    make565(160, 220, 255), // ice
  };
  return pal[random(0, (int)(sizeof(pal) / sizeof(pal[0])) )];
}

static inline void identLayout() {
  // Use your landscape logical resolution
  ident.scale = 3;

  // width approximation: your drawTextR likely uses a 5x7 font scaled.
  // Each char ~6 pixels wide (5 + 1 spacing) at scale 1.
  int16_t charW = 6 * ident.scale;
  int16_t textW = IDENT_LEN * charW;
  int16_t textH = 8 * ident.scale;

  ident.x = (LOG_W - textW) / 2;
  ident.y = (LOG_H - textH) / 2;
}

static void identEnter() {
  ident.active = true;
  ident.startMs = millis();
  identLayout();
  identPickMode();

  // Pick a neon for this run (used by BOTH modes)
  ident.scanHotCol = randomNeon565();
  identBaseColor = ident.scanHotCol;


  // reset scanline state
  ident.scanY = 0;
  ident.pass = 0;
  ident.lastTick = 0;
  ident.glow = 0;

  // reset lock-on state
  ident.lockCount = 0;
  ident.lastLockTick = 0;
  for (int i = 0; i < 16; i++) {
    ident.locked[i] = false;
    ident.phase[i] = random(0, 256);
    ident.rate[i]  = random(4, 11);
  }
}

static void identExit() {
  ident.active = false;
}

static void identRunScanline() {
  // background
  fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);

  // faint "ghost" text
  // Increase glow while scanning
  if (ident.glow < 255) {
    ident.glow = (uint8_t)min(255, (int)ident.glow + 3);
  }

  // Text color ramps from dark violet -> white as glow increases
  uint16_t baseCol = make565(40, 10, 60);   // dark
  uint16_t hotCol  = ident.scanHotCol;              
  uint16_t textCol = lerp565(baseCol, hotCol, ident.glow);

  // Draw the name with current brightness
  drawTextR(ident.x, ident.y, IDENT_TEXT, textCol, ident.scale);


  // animate scanline ~60fps-ish
  uint32_t now = millis();
  if (now - ident.lastTick < 16) return;
  ident.lastTick = now;

  // scan band thickness and speed
  int16_t bandH = 10;
  int16_t y0 = ident.scanY;
  int16_t y1 = ident.scanY + bandH;

  // Scanline uses the same neon as the text, but slightly dimmer looks nicer
  uint8_t pulse = (uint8_t)(120 + (ident.scanY * 80) / LOG_H); // 120..200
  uint16_t scanCol = lerp565(C_BLACK, ident.scanHotCol, pulse);

    // Occasionally dim or brighten the scanline
  if (scanNoiseHit()) {
    scanCol = lerp565(C_BLACK, scanCol, random(80, 160));
  }

  // Occasional horizontal jitter
  int16_t jitter = scanNoiseHit(18) ? random(-2, 3) : 0;

  drawFastHLineR(jitter, y0, LOG_W, scanCol);
  drawFastHLineR(jitter, y1 - 1, LOG_W, scanCol);

  



  // draw scan band
  fillRectR(0, y0, LOG_W, bandH, C_BLACK);      // dark band base
  drawFastHLineR(0, y0, LOG_W, scanCol);        // leading edge
  drawFastHLineR(0, y1 - 1, LOG_W, scanCol);    // trailing edge

  // "decode": redraw main text when scan passes over it
  // (cheap trick: if scan overlaps the text Y, draw it brighter)
  int16_t textTop = ident.y;
  int16_t textBot = ident.y + (8 * ident.scale);
  if (!(y1 < textTop || y0 > textBot)) {
    // optional jitter/noise on early passes
    int16_t jx = 0;
    if (ident.pass == 0) jx = random(-2, 3);
    if (ident.pass == 1) jx = random(-1, 2);

    drawTextR(ident.x + jx, ident.y, IDENT_TEXT, C_WHITE, ident.scale);  // FIXED: removed extra ident.scale argument
  }

  // advance scan
  ident.scanY += 4;
  if (ident.scanY > LOG_H) {
    ident.scanY = 0;
    ident.glow = 0;
    ident.scanHotCol = randomNeon565();
    if (ident.pass < 2) ident.pass++;
    else {
      // finished: hold clean text briefly
      drawTextR(ident.x, ident.y, IDENT_TEXT, C_WHITE, ident.scale);  // FIXED: removed extra ident.scale argument
    }
  }
}  // FIXED: Added missing closing brace for identRunScanline()

static void identRunLockon() {
  fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);

  uint32_t now = millis();

  for (int i = 0; i < IDENT_LEN; i++) {
    ident.phase[i] += ident.rate[i];
  }

  // lock a new letter periodically
  if (now - ident.lastLockTick > 120 && ident.lockCount < IDENT_LEN) {
    ident.lastLockTick = now;
    int tries = 50;
    while (tries--) {
      int idx = random(0, IDENT_LEN);
      if (!ident.locked[idx]) {
        ident.locked[idx] = true;
        ident.lockCount++;
        break;
      }
    }
  }

  // Theme colors (neon-based)
  uint16_t neon = ident.scanHotCol;

  // Locked = strong neon (slightly toward white looks "energized")
  uint16_t lockedCol = lerp565(neon, 0xFFFF, 80); // 0..255 (80 is subtle)

  // Unlocked = dim neon, flickery
  uint16_t dimCol = lerp565(C_BLACK, neon, 90);   // dim base
  uint16_t flickCol = lerp565(C_BLACK, neon, 140); // brighter flicker

  int16_t charW = 6 * ident.scale;

  // FIXED: Moved these variable declarations inside the loop where i is defined
  // and removed the duplicate declarations that were outside the loop scope
  
  for (int i = 0; i < IDENT_LEN; i++) {
    char ch[2] = { (char)IDENT_TEXT[i], 0 };
    int16_t px = ident.x + (i * charW);

    // --- per-letter bounce (ALWAYS running) ---
    uint8_t p = ident.phase[i];
    int16_t tri = (p < 128) ? (p * 2) : (255 - (p - 128) * 2); // 0..255..0
    int16_t bounce = tri - 128; // -128..+127

    int16_t amp = ident.locked[i] ? 1 : 3;   // locked still moves, but subtle
    int16_t by  = (bounce * amp) / 128;      // -amp..+amp
    // -----------------------------------------

    if (ident.locked[i]) {
      if (random(0, 30) == 0) {
        drawTextR(px + random(-1, 2), ident.y + by + random(-1, 2), ch, lockedCol, ident.scale);
      } else {
        drawTextR(px, ident.y + by, ch, lockedCol, ident.scale);
      }
    } else {
      uint16_t col = (random(0, 10) < 3) ? flickCol : dimCol;
      int16_t jx = random(-2, 3);
      int16_t jy = random(-1, 2);
      drawTextR(px + jx, ident.y + by + jy, ch, col, ident.scale);

      if (random(0, 14) == 0) {
        drawTextR(px + random(-3, 4), ident.y + by + random(-2, 3), ch, dimCol, ident.scale);
      }
    }
  }  // FIXED: This closes the for loop, so variables i, px, bounce, etc. are now in scope only within the loop

  // Underline sweep in neon when complete
  if (ident.lockCount >= IDENT_LEN) {
    int16_t underlineY = ident.y + (8 * ident.scale) + 4;
    int16_t w = IDENT_LEN * charW;  // FIXED: charW is still in scope here (declared before the for loop)
    uint32_t phase = (now - ident.startMs) % 900;
    int16_t sweep = (int16_t)(phase * w / 900);

    // faint baseline + bright sweep
    drawFastHLineR(ident.x, underlineY, w, dimCol);
    drawFastHLineR(ident.x, underlineY, sweep, neon);
  }
}  // FIXED: Added missing closing brace for identRunLockon()

static void identRun() {
  // if IDENT got selected without calling identEnter(), fix it
  if (!ident.active) identEnter();

  switch (ident.mode) {
    case IDENT_SCANLINE: identRunScanline(); break;
    case IDENT_LOCKON:   identRunLockon(); break;
    default: identRunScanline(); break;
  }
  
// IDENT color fade
if (interactionActive && animMode == ANIM_IDENT) {

  uint32_t elapsed = millis() - interactionStartMs;

  const uint16_t FLASH_HOLD_MS = 200;

  if (elapsed < FLASH_HOLD_MS) {

    ident.scanHotCol = identFlashColor;

  }
  else if (elapsed < INTERACTION_FADE_MS) {

    uint32_t fadeTime = elapsed - FLASH_HOLD_MS;
    uint32_t fadeDuration = INTERACTION_FADE_MS - FLASH_HOLD_MS;

    float p = 1.0f - ((float)fadeTime / fadeDuration);
    float eased = p * p;

    uint8_t blend = (uint8_t)(255 * eased);

    ident.scanHotCol = lerp565(
        identFlashColor,
        identBaseColor,
        255 - blend
    );
  }
  else {
    interactionActive = false;
    ident.scanHotCol = identBaseColor;
  }
 }
}

// =======================================================
// 8. BITMAPS (Boot Sequence)
// =======================================================

#define PRE_W 50
#define PRE_H 50
const unsigned char pre_bitmap_50[] PROGMEM = {
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x60,0x01,0x80,0x00,0x00,0x00,0x00,0x60,0x01,
  0x80,0x00,0x00,0x00,0x00,0x60,0x01,0x80,0x00,0x00,0x00,0xFF,0x6F,0xFD,0xBF,0xC0,
  0x00,0x00,0xFF,0x6F,0xFD,0xBF,0xC0,0x00,0x00,0xFF,0x6F,0xFD,0xBF,0xC0,0x00,0x00,
  0xFF,0x6F,0xFD,0xBF,0xC0,0x00,0x00,0xFE,0x00,0x00,0x1F,0xC0,0x00,0x00,0xFF,0xFF,
  0xFF,0xFF,0xC0,0x00,0x00,0xFB,0xFF,0xFF,0xF7,0xC0,0x00,0x00,0xFB,0x6F,0xED,0xB7,
  0xC0,0x00,0x00,0xFB,0xFF,0xFF,0xF7,0xC0,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xC0,0x00,
  0x00,0xFE,0x00,0x00,0x1F,0xC0,0x00,0x00,0xFF,0x6F,0xFD,0xBF,0xC0,0x00,0x00,0xFF,
  0x6F,0xFD,0xBF,0xC0,0x00,0x00,0xFF,0x9F,0xFE,0x7F,0xC0,0x00,0x00,0xFF,0xFF,0xFF,
  0xFF,0xC0,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xC0,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xC0,
  0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0xFF,0xFF,0xFF,0xFF,0xC0,0x00,0x00,0xFF,0xFF,0xFF,0xFB,0xC0,0x00,0x00,0xFF,0xFF,
  0xFF,0xFF,0xC0,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xC0,0x00,0x00,0x06,0x07,0xF8,0x00,
  0x00,0x00,0x00,0x06,0x07,0xF8,0x00,0x00,0x00,0x00,0x0E,0x07,0xF8,0x00,0x00,0x00,
  0x07,0xFE,0x07,0xF8,0x00,0x00,0x00,0x07,0xFE,0x00,0x00,0x00,0x00,0x00,0x07,0x00,
  0x3F,0xFF,0x00,0x00,0x00,0x07,0xFE,0x3F,0xFF,0x00,0x00,0x00,0x07,0xFE,0x00,0x00,
  0x00,0x00,0x00,0x00,0x0E,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x1F,0xFF,0xFF,0xFE,0x00,0x00,0x00,
  0x3F,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x7B,0x60,0x01,0xB7,0x80,0x00,0x00,0xFF,0xFF,
  0xFF,0xFF,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0xFF,0xFF,0xFF,0xFF,
  0xE0,0x00,0x01,0xFF,0xFF,0xFF,0xFF,0xE0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
};

#define SKULL_W 40
#define SKULL_H 40
const unsigned char skull_bitmap_40[] PROGMEM = {
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0xC0,0x07,
  0x00,0x00,0x01,0xC0,0x07,0x80,0x00,0x01,0xE0,0x0F,0x00,0x00,0x01,0xF8,0x1F,0x00,
  0x00,0x01,0xFC,0x3F,0x00,0x08,0x03,0xFC,0x3F,0x81,0xFF,0x87,0xDC,0x3F,0xC3,0xFF,
  0xEF,0x80,0x31,0xEF,0xFF,0xF7,0x00,0x00,0xFF,0xFF,0xFE,0x00,0x00,0x7F,0xFF,0xF8,
  0x00,0x00,0x3F,0xFF,0xFC,0x00,0x00,0x3F,0xFF,0xFC,0x00,0x00,0x3F,0xFF,0xFC,0x00,
  0x00,0x3F,0xFF,0xFC,0x00,0x00,0x3F,0xFF,0xFC,0x00,0x00,0x1F,0xFF,0xFC,0x00,0x00,
  0x1B,0xFF,0xEC,0x00,0x00,0x1B,0xCC,0xF8,0x00,0x00,0x0E,0x0C,0x18,0x00,0x00,0x0C,
  0x1C,0x18,0x00,0x00,0x1E,0x36,0x18,0x00,0x00,0x0F,0xF3,0xF8,0x00,0x00,0x0F,0xF3,
  0xF8,0x00,0x00,0x1F,0xF3,0xFC,0x00,0x00,0x3C,0xFF,0x9F,0x00,0x00,0x78,0xFF,0x8F,
  0x98,0x1C,0xF0,0xB5,0x07,0xDC,0x1D,0xE0,0x55,0x01,0xDC,0x1F,0xE0,0x00,0x01,0xFC,
  0x1F,0xC0,0x00,0x00,0xF8,0x0F,0xC0,0x00,0x00,0xF0,0x03,0xC0,0x00,0x01,0xE0,0x01,
  0xC0,0x00,0x00,0xC0,0x00,0x80,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
};

// =======================================================
// 9. BOOT SEQUENCE
// =======================================================

// Boot constants (must be before variables that use them)
#define BOOT_NUM_ICONS 2
static const uint8_t BOOT_TRAIL_LEN = 5;

static BootMode bootMode = BOOT_MODE_BOOT;
static uint32_t bootStartMs = 0, glitchStartMs = 0, transitionStartMs = 0;
static int16_t bootStartX = 0, bootStartY = 0;
static bool bootStartPicked = false;
static const uint8_t BOOT_TEXT_SCALE = 2;

static const uint32_t BOOT_T_HOLD_END = 2000;
static const uint32_t BOOT_FADE_MS = 2000;
static const uint32_t BOOT_T_FADE_END = BOOT_T_HOLD_END + BOOT_FADE_MS;
static const uint32_t BOOT_T_RAIN_END = 9000;
static const uint32_t BOOT_GLITCH_TEXT_ONLY_MS = 3500;
static const uint32_t BOOT_GLITCH_ITEMS_ENABLE_MS = 3500;

static const char BOOT_GLITCH_TEXT[] = "CYBERTHUMM";
static const int16_t BOOT_TEXT_W = 10 * 6 * BOOT_TEXT_SCALE;
static const int16_t BOOT_TEXT_H = 8 * BOOT_TEXT_SCALE;

// Boot variables (must be after constants that define their sizes)
static BootIcon bootIcons[BOOT_NUM_ICONS];
static uint32_t bootNextJumpMs = 0;
static int16_t bootBaseX = 0, bootBaseY = 0;
static const uint16_t BOOT_JUMP_MIN_MS = 750;
static const uint16_t BOOT_JUMP_MAX_MS = 1500;
static int16_t bootTrailX[BOOT_TRAIL_LEN] = {0};
static int16_t bootTrailY[BOOT_TRAIL_LEN] = {0};
static uint8_t bootTrailHead = 0;
static bool bootTrailPrimed = false;

// Boot helpers
static inline int16_t bootClampI(int16_t v, int16_t lo, int16_t hi) {
  return (v < lo) ? lo : (v > hi) ? hi : v;
}

static void bootDrawBitmap1bit(int16_t x0, int16_t y0, const uint8_t *bmp, int16_t w, int16_t h, uint16_t col) {
  int16_t bw = (w + 7) / 8;
  for (int16_t y = 0; y < h; y++) {
    for (int16_t x = 0; x < w; x++) {
      uint8_t b = pgm_read_byte(bmp + y * bw + (x / 8));
      if (b & (0x80 >> (x & 7))) drawPixelR(x0 + x, y0 + y, col);
    }
  }
}

static inline bool bootDitherPass(int16_t x, int16_t y, uint8_t t) {
  static const uint8_t bayer[16] = {0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
  return bayer[((y & 3) << 2) | (x & 3)] < t;
}

static void bootDrawBitmapFaded(int16_t x0, int16_t y0, const uint8_t *bmp, int16_t w, int16_t h, uint8_t threshold, uint16_t col) {
  int16_t bw = (w + 7) / 8;
  for (int16_t y = 0; y < h; y++) {
    for (int16_t x = 0; x < w; x++) {
      if (!bootDitherPass(x, y, threshold)) continue;
      uint8_t b = pgm_read_byte(bmp + y * bw + (x / 8));
      if (b & (0x80 >> (x & 7))) drawPixelR(x0 + x, y0 + y, col);
    }
  }
}

static inline void bootGetItemWH(BootGlitchItem item, int16_t &w, int16_t &h) {
  switch (item) {
    case BOOT_ITEM_SKULL: w = SKULL_W; h = SKULL_H; break;
    case BOOT_ITEM_PRE: w = PRE_W; h = PRE_H; break;
    default: w = BOOT_TEXT_W; h = BOOT_TEXT_H; break;
  }
}

static void bootDrawGlitchText(int16_t x, int16_t y, bool faint) {
  uint16_t col = faint ? BOOT_FG_FAINT : BOOT_FG;
  int16_t tx = x + random(-4, 5);
  int16_t ty = y + random(-2, 3);
  drawTextR(tx, ty, BOOT_GLITCH_TEXT, col, BOOT_TEXT_SCALE);
  if (random(4) == 0) drawTextR(tx + random(-2, 3), ty + random(-1, 2), BOOT_GLITCH_TEXT, col, 1);
}

static void bootDrawItemStrong(BootGlitchItem item, int16_t x, int16_t y) {
  if (item == BOOT_ITEM_SKULL) bootDrawBitmap1bit(x, y, skull_bitmap_40, SKULL_W, SKULL_H, BOOT_FG);
  else if (item == BOOT_ITEM_PRE) bootDrawBitmap1bit(x, y, pre_bitmap_50, PRE_W, PRE_H, BOOT_FG);
  else bootDrawGlitchText(x, y, false);
}

static void bootDrawItemFaint(BootGlitchItem item, int16_t x, int16_t y) {
  if (item == BOOT_ITEM_SKULL) bootDrawBitmapFaded(x, y, skull_bitmap_40, SKULL_W, SKULL_H, 10, BOOT_FG_FAINT);
  else if (item == BOOT_ITEM_PRE) bootDrawBitmapFaded(x, y, pre_bitmap_50, PRE_W, PRE_H, 10, BOOT_FG_FAINT);
  else bootDrawGlitchText(x, y, true);
}

static void bootInitRain() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < BOOT_NUM_ICONS; i++) {
    bootIcons[i].x = random(0, LOG_W - PRE_W);
    bootIcons[i].y = random(-PRE_H, 0);
    bootIcons[i].speed = random(2, 4);
    bootIcons[i].bornMs = now - random(0, 1200);
    bootIcons[i].fadeStartMs = random(1500, 4001);
  }
}

static void bootSetMode(BootMode m) {
  bootMode = m;
  gfx->invertDisplay(false);
  if (m == BOOT_MODE_RAIN) bootInitRain();
  if (m == BOOT_MODE_GLITCH) {
    glitchStartMs = millis();
    bootBaseX = random(0, LOG_W - PRE_W);
    bootBaseY = random(0, LOG_H - PRE_H);
    bootNextJumpMs = millis() + random(BOOT_JUMP_MIN_MS, BOOT_JUMP_MAX_MS + 1);
    bootTrailHead = 0; bootTrailPrimed = false;
    for (uint8_t i = 0; i < BOOT_TRAIL_LEN; i++) { bootTrailX[i] = bootBaseX; bootTrailY[i] = bootBaseY; }
  }
  if (m == BOOT_MODE_TRANSITION) transitionStartMs = millis();
  if (m == BOOT_MODE_DONE) gfx->invertDisplay(false);
}

static void bootPickSeparatedPos(int16_t px, int16_t py, int16_t pw, int16_t ph, int16_t sw, int16_t sh, int16_t &ox, int16_t &oy, int16_t minSep = 55) {
  for (uint8_t t = 0; t < 10; t++) {
    int16_t cx = random(0, LOG_W - sw), cy = random(0, LOG_H - sh);
    if ((abs(cx - px) + abs(cy - py)) >= minSep) { ox = cx; oy = cy; return; }
  }
  ox = random(0, LOG_W - sw); oy = random(0, LOG_H - sh);
}

// Boot phase runners
static void bootRunBoot() {
  uint32_t t = millis() - bootStartMs;
  int16_t cx = (LOG_W - PRE_W) / 2, cy = (LOG_H - PRE_H) / 2;
  
  if (!bootStartPicked) {
    uint8_t edge = random(0, 4);
    if (edge == 0) { bootStartX = random(0, LOG_W - PRE_W); bootStartY = -PRE_H; }
    else if (edge == 1) { bootStartX = random(0, LOG_W - PRE_W); bootStartY = LOG_H + random(0, 10); }
    else if (edge == 2) { bootStartX = -PRE_W; bootStartY = random(0, LOG_H - PRE_H); }
    else { bootStartX = LOG_W + random(0, 10); bootStartY = random(0, LOG_H - PRE_H); }
    bootStartPicked = true;
  }
  
  fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);
  
  if (t < BOOT_T_HOLD_END) {
    int16_t x, y;
    if (t < 1200) {
      float p = (float)t / 1200.0f;
      float e = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
      x = (int16_t)(bootStartX + e * (cx - bootStartX));
      y = (int16_t)(bootStartY + e * (cy - bootStartY));
    } else { x = cx; y = cy; }
    bootDrawBitmap1bit(x, y, pre_bitmap_50, PRE_W, PRE_H, BOOT_FG);
  } else if (t < BOOT_T_FADE_END) {
    uint8_t th = (uint8_t)(16 - ((t - BOOT_T_HOLD_END) * 16) / BOOT_FADE_MS);
    bootDrawBitmapFaded(cx, cy, pre_bitmap_50, PRE_W, PRE_H, th, BOOT_FG);
  } else { bootSetMode(BOOT_MODE_RAIN); return; }
  delay(35);
}

static void bootRunRain() {
  uint32_t now = millis();
  fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);
  for (uint8_t i = 0; i < BOOT_NUM_ICONS; i++) {
    uint32_t age = now - bootIcons[i].bornMs;
    if (age < bootIcons[i].fadeStartMs) bootDrawBitmap1bit(bootIcons[i].x, bootIcons[i].y, pre_bitmap_50, PRE_W, PRE_H, BOOT_FG);
    else if (age < bootIcons[i].fadeStartMs + 450) {
      uint8_t th = (uint8_t)(16 - ((age - bootIcons[i].fadeStartMs) * 16) / 450);
      bootDrawBitmapFaded(bootIcons[i].x, bootIcons[i].y, pre_bitmap_50, PRE_W, PRE_H, th, BOOT_FG);
    }
    bootIcons[i].y += bootIcons[i].speed;
    if (bootIcons[i].y > LOG_H + PRE_H) {
      bootIcons[i].x = random(0, LOG_W - PRE_W);
      bootIcons[i].y = -PRE_H;
      bootIcons[i].speed = random(1, 4);
      bootIcons[i].bornMs = now;
      bootIcons[i].fadeStartMs = random(1500, 4001);
    }
  }
  delay(60);
  if ((now - bootStartMs) >= BOOT_T_RAIN_END) bootSetMode(BOOT_MODE_TRANSITION);
}

static void bootRunTransition() {
  uint32_t t = millis() - transitionStartMs;
  fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);
  int16_t sx = (LOG_W - SKULL_W) / 2 + random(-3, 4);
  int16_t sy = (LOG_H - SKULL_H) / 2 + random(-3, 4);
  if (random(3) != 0) bootDrawBitmap1bit(sx, sy, skull_bitmap_40, SKULL_W, SKULL_H, BOOT_FG);
  if (random(2) == 0) bootDrawGlitchText((LOG_W - BOOT_TEXT_W) / 2 + random(-6, 7), (LOG_H - BOOT_TEXT_H) / 2 + random(-4, 5), false);
  gfx->invertDisplay(random(8) == 0);
  delay(40);
  if (t >= 1600) { gfx->invertDisplay(false); bootSetMode(BOOT_MODE_GLITCH); }
}

static void bootRunGlitch() {
  uint32_t now = millis();
  uint32_t gt = now - glitchStartMs;
  
  if (gt < BOOT_GLITCH_TEXT_ONLY_MS) {
    fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);
    bootDrawGlitchText((LOG_W - BOOT_TEXT_W) / 2 + random(-6, 7), (LOG_H - BOOT_TEXT_H) / 2 + random(-4, 5), false);
    gfx->invertDisplay(false);
    delay(40);
    return;
  }
  
  if (gt < BOOT_GLITCH_ITEMS_ENABLE_MS) { fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG); delay(40); return; }
  
  if (now >= bootNextJumpMs) {
    bootNextJumpMs = now + random(BOOT_JUMP_MIN_MS, BOOT_JUMP_MAX_MS + 1);
    bootBaseX = random(0, LOG_W - PRE_W);
    bootBaseY = random(0, LOG_H - PRE_H);
    bootTrailHead = (bootTrailHead + 1) % BOOT_TRAIL_LEN;
    bootTrailX[bootTrailHead] = bootBaseX;
    bootTrailY[bootTrailHead] = bootBaseY;
    if (!bootTrailPrimed && bootTrailHead == BOOT_TRAIL_LEN - 1) bootTrailPrimed = true;
  }
  
  fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);
  BootGlitchItem primary = (BootGlitchItem)random(0, 3);
  BootGlitchItem secondary = (BootGlitchItem)random(0, 3);
  while (secondary == primary) secondary = (BootGlitchItem)random(0, 3);
  
  int16_t pw, ph, sw, sh;
  bootGetItemWH(primary, pw, ph);
  bootGetItemWH(secondary, sw, sh);
  int16_t x = bootClampI(bootBaseX + random(-12, 13), 0, LOG_W - pw);
  int16_t y = bootClampI(bootBaseY + random(-10, 11), 0, LOG_H - ph);
  
  if (bootTrailPrimed || bootTrailHead > 0) {
    uint8_t idx = (bootTrailHead + BOOT_TRAIL_LEN - 1) % BOOT_TRAIL_LEN;
    bootDrawItemFaint(primary, bootClampI(bootTrailX[idx] + random(-6, 7), 0, LOG_W - pw), bootClampI(bootTrailY[idx] + random(-6, 7), 0, LOG_H - ph));
  }
  
  int16_t sx, sy;
  if (random(3) == 0) { sx = bootClampI(x + random(-10, 11), 0, LOG_W - sw); sy = bootClampI(y + random(-8, 9), 0, LOG_H - sh); }
  else bootPickSeparatedPos(x, y, pw, ph, sw, sh, sx, sy, 60);
  
  bootDrawItemFaint(secondary, sx, sy);
  bootDrawItemStrong(primary, x, y);
  gfx->invertDisplay(random(9) == 0);
  delay(40);
  
  if (gt >= (BOOT_GLITCH_TEXT_ONLY_MS + 4500)) { gfx->invertDisplay(false); bootSetMode(BOOT_MODE_DONE); }
}

// Main boot entry point
static void runCyberdeckBootSequence(bool holdUntilPress = false) {
  bootStartMs = millis();
  bootStartPicked = false;

  // --- NEW: run scanline first ---
  ident.mode = IDENT_LOCKON;
  identEnter();

  uint32_t scanStart = millis();
  while (millis() - scanStart < 4500) {
    identRun();
    delay(16);
  }

  // Jump straight to skull transition
  bootSetMode(BOOT_MODE_TRANSITION);

  
  while (bootMode != BOOT_MODE_DONE) {
    if (holdUntilPress && bootMode == BOOT_MODE_GLITCH) {
      for (;;) {
        bootRunGlitch();
        if (digitalRead(BTN_PIN) == LOW) {
          delay(25);
          if (digitalRead(BTN_PIN) == LOW) {
            while (digitalRead(BTN_PIN) == LOW) delay(10);
            bootSetMode(BOOT_MODE_DONE);
            break;
          }
        }
      }
      break;
    }
    switch (bootMode) {
      case BOOT_MODE_TRANSITION: bootRunTransition(); break;
      case BOOT_MODE_GLITCH: bootRunGlitch(); break;
      default: bootSetMode(BOOT_MODE_DONE); break;
    }
  }
  gfx->invertDisplay(false);
  fillRectR(0, 0, LOG_W, LOG_H, BOOT_BG);
}

// =======================================================
// 10. CITY ANIMATION
// =======================================================

// Sky gradient
uint16_t skyLine[LOG_H];
void buildSkyGradientTable() {
  for (int y = 0; y < LOG_H; y++) skyLine[y] = lerp565(SKY_TOP, SKY_BOT, (uint8_t)((y * 255) / (LOG_H - 1)));
}

void drawSkyOnce() {
  for (int y = 0; y < LOG_H; y++) drawFastHLineR(0, y, LOG_W, skyLine[y]);
}

void restoreSkyRect(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (w <= 0 || h <= 0) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > LOG_W) w = LOG_W - x;
  if (y + h > LOG_H) h = LOG_H - y;
  if (w <= 0 || h <= 0) return;
  for (int16_t yy = y; yy < y + h; yy++) drawFastHLineR(x, yy, w, skyLine[yy]);
}

// Buildings
const Building buildings[] = {
  {0, 30, 48}, {26, 45, 66}, {68, 28, 42}, {92, 40, 90},
  {132, 30, 54}, {158, 55, 69}, {210, 32, 95}, {238, 45, 72}, {282, 38, 57}
};
const int BUILDING_COUNT = sizeof(buildings) / sizeof(buildings[0]);

// Windows
const int WIN_W = 4, WIN_H = 6, WIN_GAP_X = 4, WIN_GAP_Y = 5;
WindowCell windows[220];
int windowCount = 0;

void drawBuildingsOnce() {
  for (int i = 0; i < BUILDING_COUNT; i++) {
    fillRectR(buildings[i].x, LOG_H - buildings[i].h, buildings[i].w, buildings[i].h, BUILDING);
  }
}

void initWindows() {
  windowCount = 0;
  for (int i = 0; i < BUILDING_COUNT; i++) {
    int bx = buildings[i].x, bw = buildings[i].w, bh = buildings[i].h;
    int topY = LOG_H - bh, bottomY = LOG_H - 5;
    for (int y = topY + 8; y + WIN_H < bottomY; y += (WIN_H + WIN_GAP_Y)) {
      for (int x = bx + 5; x + WIN_W < bx + bw - 5; x += (WIN_W + WIN_GAP_X)) {
        if (windowCount >= 220) return;
        windows[windowCount++] = {(int16_t)x, (int16_t)y, (random(0, 100) < 30)};
      }
    }
  }
}

void drawAllWindowsOnce() {
  for (int i = 0; i < windowCount; i++) {
    fillRectR(windows[i].x, windows[i].y, WIN_W, WIN_H, windows[i].on ? WINDOW_ON : BUILDING);
  }
}

uint32_t lastTwinkle = 0;
void twinkleWindowsPartial() {
  uint32_t now = millis();
  if (now - lastTwinkle < 650) return;
  lastTwinkle = now;
  int flips = random(1, 5);
  for (int i = 0; i < flips; i++) {
    int idx = random(0, windowCount);
    windows[idx].on = !windows[idx].on;
    fillRectR(windows[idx].x, windows[idx].y, WIN_W, WIN_H, windows[idx].on ? WINDOW_ON : BUILDING);
  }
  
  // CITY flash override
  if (interactionActive && animMode == ANIM_CITY) {

    uint32_t elapsed = millis() - interactionStartMs;

    const uint16_t FLASH_HOLD_MS = 300;

    if (elapsed < FLASH_HOLD_MS) {

    // Full blast — ALL windows on
      for (int i = 0; i < windowCount; i++) {
        fillRectR(windows[i].x,
                  windows[i].y,
                  WIN_W,
                  WIN_H,
                  make565(14,167,240));
      }
    }
    else if (elapsed < INTERACTION_FADE_MS) {

      uint32_t fadeTime = elapsed - FLASH_HOLD_MS;
      uint32_t fadeDuration = INTERACTION_FADE_MS - FLASH_HOLD_MS;

      float p = 1.0f - ((float)fadeTime / fadeDuration);
      float eased = p * p;   // smoother fade

      uint8_t intensity = (uint8_t)(255 * eased);

      uint16_t flashCol = lerp565(
          make565(14,167,240),
          WINDOW_ON,
          255 - intensity
      );

      for (int i = 0; i < windowCount; i++) {
        fillRectR(windows[i].x,
                  windows[i].y,
                  WIN_W,
                  WIN_H,
                  flashCol);
      }
    }
    else {
      interactionActive = false;

      // Restore correct window states
      for (int i = 0; i < windowCount; i++) {
        fillRectR(windows[i].x,
                  windows[i].y,
                  WIN_W,
                  WIN_H,
                  windows[i].on ? WINDOW_ON : BUILDING);
      }
    }
  }
}

// Clouds
const int16_t CLOUD_W = 40, CLOUD_H = 18;
Cloud c1 = {-50, 24, 1, -999};
Cloud c2 = {300, 46, -1, -999};
uint32_t lastCloudUpdate = 0;

void drawSimpleCloud(int16_t x, int16_t y) {
  fillRectR(x + 5, y + 8, 30, 10, CLOUD_C);
  fillRectR(x + 8, y + 5, 8, 8, CLOUD_C);
  fillRectR(x + 16, y + 3, 12, 10, CLOUD_C);
  fillRectR(x + 24, y + 6, 8, 7, CLOUD_C);
}

void updateClouds() {
  uint32_t now = millis();
  if (now - lastCloudUpdate < 50) return;
  lastCloudUpdate = now;
  
  // Cloud 1
  c1.x += c1.vx;
  if (c1.vx > 0 && c1.x > LOG_W + 20) { c1.x = -CLOUD_W - 20; c1.vx = random(0, 2) ? 1 : -1; }
  else if (c1.vx < 0 && c1.x < -CLOUD_W - 20) { c1.x = LOG_W + 20; c1.vx = random(0, 2) ? 1 : -1; }
  
  // Cloud 2
  c2.x += c2.vx;
  if (c2.vx > 0 && c2.x > LOG_W + 20) { c2.x = -CLOUD_W - 20; c2.vx = random(0, 2) ? 1 : -1; }
  else if (c2.vx < 0 && c2.x < -CLOUD_W - 20) { c2.x = LOG_W + 20; c2.vx = random(0, 2) ? 1 : -1; }
  
  if (c1.x != c1.lastDrawnX || c1.lastDrawnX == -999) {
    if (c1.lastDrawnX != -999) restoreSkyRect(c1.lastDrawnX, c1.y, CLOUD_W, CLOUD_H);
    drawSimpleCloud(c1.x, c1.y);
    c1.lastDrawnX = c1.x;
  }
  if (c2.x != c2.lastDrawnX || c2.lastDrawnX == -999) {
    if (c2.lastDrawnX != -999) restoreSkyRect(c2.lastDrawnX, c2.y, CLOUD_W, CLOUD_H);
    drawSimpleCloud(c2.x, c2.y);
    c2.lastDrawnX = c2.x;
  }
}

void drawStaticSceneOnce() {
  drawSkyOnce();
  drawBuildingsOnce();
  drawAllWindowsOnce();
  drawSimpleCloud(c1.x, c1.y); c1.lastDrawnX = c1.x;
  drawSimpleCloud(c2.x, c2.y); c2.lastDrawnX = c2.x;
}

// =======================================================
// 11. MOUNTAIN ANIMATION
// =======================================================

uint16_t nightSkyLine[LOG_H];
void buildNightGradientTable() {
  for (int y = 0; y < LOG_H; y++) nightSkyLine[y] = lerp565(NIGHT_TOP, NIGHT_BOT, (uint8_t)((y * 255) / (LOG_H - 1)));
}

void drawNightSkyOnce() {
  for (int y = 0; y < LOG_H; y++) drawFastHLineR(0, y, LOG_W, nightSkyLine[y]);
}

static inline void restoreNightPixel(int16_t x, int16_t y) {
  if ((uint16_t)x < LOG_W && (uint16_t)y < LOG_H) drawPixelR(x, y, nightSkyLine[y]);
}

// Shapes
void fillCircleR_fast(int16_t cx, int16_t cy, int16_t r, uint16_t col) {
  if (r <= 0) return;
  int32_t rr = (int32_t)r * r;
  for (int16_t y = -r; y <= r; y++) {
    int16_t dx = (int16_t)sqrtf((float)(rr - (int32_t)y * y));
    drawFastHLineR(cx - dx, cy + y, dx * 2 + 1, col);
  }
}

void drawCrescentMoon(int16_t cx, int16_t cy, int16_t r) {
  fillCircleR_fast(cx, cy, r + 9, MOON_GLOW2);
  fillCircleR_fast(cx, cy, r + 5, MOON_GLOW1);
  int16_t cut = r - 3, off = r / 2 + 2;
  int32_t r2 = (int32_t)r * r, cut2 = (int32_t)cut * cut;
  int16_t x0 = cx - (r + 1), x1 = cx + (r + 1), y0 = cy - (r + 1), y1 = cy + (r + 1);
  for (int16_t y = y0; y <= y1; y++) {
    int32_t dy = (int32_t)(y - cy), dy2 = dy * dy;
    if (dy2 > r2) continue;
    for (int16_t x = x0; x <= x1; x++) {
      int32_t dx = (int32_t)(x - cx), d2 = dx * dx + dy2;
      if (d2 > r2) continue;
      int32_t dx2 = (int32_t)(x - (cx + off)), cutd2 = dx2 * dx2 + dy2;
      if (cutd2 <= cut2) continue;
      drawPixelR(x, y, MOON_CORE);
    }
  }
}

void fillConvexPolyR(const Pt *p, uint8_t n, uint16_t col) {
  if (n < 3) return;
  int16_t yMin = 32767, yMax = -32768;
  for (uint8_t i = 0; i < n; i++) {
    if (p[i].y < yMin) yMin = p[i].y;
    if (p[i].y > yMax) yMax = p[i].y;
  }
  if (yMin < 0) yMin = 0;
  if (yMax >= LOG_H) yMax = LOG_H - 1;
  for (int16_t y = yMin; y <= yMax; y++) {
    int16_t xInts[8];
    uint8_t k = 0;
    for (uint8_t i = 0; i < n; i++) {
      uint8_t j = (i + 1) % n;
      int16_t y0 = p[i].y, y1 = p[j].y, x0 = p[i].x, x1 = p[j].x;
      if (y0 == y1) continue;
      if ((y < (y0 < y1 ? y0 : y1)) || (y >= (y0 > y1 ? y0 : y1))) continue;
      int16_t xi = (int16_t)(x0 + ((int32_t)(y - y0) * (x1 - x0)) / (y1 - y0));
      if (k < 8) xInts[k++] = xi;
    }
    if (k < 2) continue;
    int16_t xa = xInts[0], xb = xInts[1];
    if (xa > xb) { int16_t t = xa; xa = xb; xb = t; }
    if (xb < 0 || xa >= LOG_W) continue;
    if (xa < 0) xa = 0;
    if (xb >= LOG_W) xb = LOG_W - 1;
    drawFastHLineR(xa, y, xb - xa + 1, col);
  }
}

void drawMountainsOnce() {
  const int16_t baseY = 150;
  Pt back[] = {{0, baseY}, {35, 118}, {75, 130}, {110, 105}, {150, 125}, {190, 98}, {230, 128}, {270, 112}, {320, baseY}};
  fillConvexPolyR(back, 9, MOUNTAIN_C2);
  Pt front[] = {{0, baseY}, {55, 132}, {115, 120}, {170, 140}, {225, 118}, {280, 135}, {320, baseY}};
  fillConvexPolyR(front, 7, MOUNTAIN_C);
  fillRectR(0, baseY, LOG_W, LOG_H - baseY, MOUNTAIN_C);
}

// Stars
const uint8_t STAR_COUNT = 70;
Star stars[STAR_COUNT];
uint32_t lastStarUpdate = 0;

static inline bool inMoonZone(int16_t x, int16_t y) {
  const int16_t mx = 260, my = 40, pad = 28;
  return (x > (mx - pad) && x < (mx + pad) && y > (my - pad) && y < (my + pad));
}

void initStarsData() {
  for (uint8_t i = 0; i < STAR_COUNT; i++) {
    int16_t sx, sy;
    do { sx = random(0, LOG_W); sy = random(0, 95); } while (inMoonZone(sx, sy));
    stars[i].x = sx; stars[i].y = sy; stars[i].level = random(0, 3); stars[i].twRate = random(6, 26);
  }
}

static inline void drawStar(uint8_t i) {
  uint16_t c = (stars[i].level == 2) ? STAR_BRIGHT : (stars[i].level == 1) ? STAR_DIM : nightSkyLine[stars[i].y];
  drawPixelR(stars[i].x, stars[i].y, c);
  if (stars[i].level == 2) {
    int16_t x = stars[i].x, y = stars[i].y;
    if (x > 0) drawPixelR(x - 1, y, c);
    if (x < LOG_W - 1) drawPixelR(x + 1, y, c);
    if (y > 0) drawPixelR(x, y - 1, c);
    if (y < LOG_H - 1) drawPixelR(x, y + 1, c);
  }
}

static inline void eraseStar(uint8_t i) {
  int16_t x = stars[i].x, y = stars[i].y;
  restoreNightPixel(x, y);
  if (x > 0) restoreNightPixel(x - 1, y);
  if (x < LOG_W - 1) restoreNightPixel(x + 1, y);
  if (y > 0) restoreNightPixel(x, y - 1);
  if (y < LOG_H - 1) restoreNightPixel(x, y + 1);
}

void drawAllStarsOnce() {
  for (uint8_t i = 0; i < STAR_COUNT; i++) drawStar(i);
}

void updateStarsTwinkle() {
  uint32_t now = millis();
  if (now - lastStarUpdate < 50) return;
  lastStarUpdate = now;
  for (uint8_t n = 0; n < 6; n++) {
    uint8_t i = random(0, STAR_COUNT);
    if ((uint8_t)random(0, stars[i].twRate) != 0) continue;
    eraseStar(i);
    uint8_t r = random(0, 100);
    if (r < 12) stars[i].level = 0;
    else if (r < 70) stars[i].level = 1;
    else stars[i].level = 2;
    drawStar(i);
  }
  // MOUNTAIN pulse override
  if (interactionActive && animMode == ANIM_MOUNTAIN) {

    uint32_t elapsed = millis() - interactionStartMs;

    const uint16_t FLASH_HOLD_MS = 220;

    if (elapsed < FLASH_HOLD_MS) {

      // Full synchronized white burst
      for (uint8_t i = 0; i < STAR_COUNT; i++) {
        drawPixelR(stars[i].x, stars[i].y, make565(14,167,240));

        // If star was level 2, redraw cross glow too
        if (stars[i].level == 2) {
          int16_t x = stars[i].x;
          int16_t y = stars[i].y;
          if (x > 0) drawPixelR(x - 1, y, make565(14,167,240));
          if (x < LOG_W - 1) drawPixelR(x + 1, y, make565(14,167,240));
          if (y > 0) drawPixelR(x, y - 1, make565(14,167,240));
          if (y < LOG_H - 1) drawPixelR(x, y + 1, make565(14,167,240));
        }
      }
    }
    else if (elapsed < INTERACTION_FADE_MS) {

      uint32_t fadeTime = elapsed - FLASH_HOLD_MS;
      uint32_t fadeDuration = INTERACTION_FADE_MS - FLASH_HOLD_MS;

      float p = 1.0f - ((float)fadeTime / fadeDuration);
      float eased = p * p;

      uint8_t intensity = (uint8_t)(255 * eased);

      uint16_t pulseCol = lerp565(
          make565(14,167,240),
          STAR_BRIGHT,
          255 - intensity
      );

      for (uint8_t i = 0; i < STAR_COUNT; i++) {
        drawPixelR(stars[i].x, stars[i].y, pulseCol);
      }
    }
    else {
      interactionActive = false;

      // Redraw stars normally
      for (uint8_t i = 0; i < STAR_COUNT; i++) {
        drawStar(i);
      }
    }
  }
}

void initMountainSceneOnce() {
  gfx->fillScreen(C_BLACK);
  randomSeed((uint32_t)micros());
  drawNightSkyOnce();
  drawMountainsOnce();
  drawCrescentMoon(260, 40, 12);
  drawAllStarsOnce();
  lastStarUpdate = millis();
}

// =======================================================
// 11.5 MATRIX ANIMATION
// =======================================================

static uint16_t matrixBaseColor = C_GREEN;
static uint16_t matrixFlashColor = C_GREEN;

#define MATRIX_COL_COUNT 42
#define MATRIX_CHAR_SCALE 2
#define MATRIX_HEAD_BRIGHT 255
#define MATRIX_TAIL_BRIGHT 120

struct MatrixColumn {
  int16_t x;
  int16_t row;
  int8_t speed;
  uint8_t length;
  uint32_t lastTick;
};

static MatrixColumn matrixCols[MATRIX_COL_COUNT];
static uint16_t matrixColor = C_GREEN;
static uint32_t matrixLastUpdate = 0;

static void initMatrixScene() {
  gfx->fillScreen(C_BLACK);

  // Pick color: classic green OR neon
  if (random(0, 2) == 0) {
    matrixBaseColor = make565(40, 255, 80); // classic matrix green
  } else {
    matrixBaseColor = randomNeon565();
    
  }

  matrixColor = matrixBaseColor;
  
  for (int i = 0; i < MATRIX_COL_COUNT; i++) {
    matrixCols[i].x = random(0, LOG_W - (6 * MATRIX_CHAR_SCALE));
    matrixCols[i].row = random(-20, 0);
    matrixCols[i].speed = random(2, 5);
    matrixCols[i].length = random(6, 16);
    matrixCols[i].lastTick = millis();
  }
}

static void updateMatrixRain() {
  uint32_t now = millis();
  if (now - matrixLastUpdate < 20) return;
  matrixLastUpdate = now;

  const int16_t charH = 8 * MATRIX_CHAR_SCALE;
  const int16_t charW = 6 * MATRIX_CHAR_SCALE;

  for (int i = 0; i < MATRIX_COL_COUNT; i++) {
    MatrixColumn &c = matrixCols[i];

    uint32_t stepMs = 50 / c.speed;
    if (now - c.lastTick < stepMs) continue;
    c.lastTick = now;

    // erase tail glyph
    int16_t tailRow = c.row - c.length;
    int16_t tailY = tailRow * charH;
    if (tailY >= 0 && tailY < LOG_H) {
      fillRectR(c.x, tailY, charW, charH, C_BLACK);
    }

    // advance ONE ROW
    c.row++;

    // draw head
    int16_t headY = c.row * charH;
    if (headY >= 0 && headY < LOG_H) {
      char ch = (char)random('A', 'Z' + 1);
      drawChar5x7R(c.x, headY, ch, matrixColor, MATRIX_CHAR_SCALE);
    }

    // draw body
    for (uint8_t k = 1; k < c.length; k++) {
      int16_t by = (c.row - k) * charH;
      if (by < 0 || by >= LOG_H) continue;

      uint8_t fade = 200 - (k * (160 / c.length));
      uint16_t col = lerp565(C_BLACK, matrixColor, fade);
      char ch = (char)random('A', 'Z' + 1);
      drawChar5x7R(c.x, by, ch, col, MATRIX_CHAR_SCALE);
    }

    // respawn
    if ((c.row - c.length) * charH > LOG_H) {
      c.row = random(-20, 0);
      c.length = random(6, 16);
      c.speed = random(1, 4);
    }
  }
  if (interactionActive && animMode == ANIM_MATRIX) {

    uint32_t elapsed = millis() - interactionStartMs;

    if (elapsed < INTERACTION_FADE_MS) {
      float p = 1.0f - ((float)elapsed / INTERACTION_FADE_MS);
      float eased = p * p *p;

      int boost = 6 + (int)(6 * eased);

      for (int i = 0; i < MATRIX_COL_COUNT; i++) {
        matrixCols[i].speed = boost;
      }

    } else {
      interactionActive = false;

      for (int i = 0; i < MATRIX_COL_COUNT; i++) {
        matrixCols[i].speed = random(1,3);
      }
    }
  }
  
  // MATRIX color fade
  if (interactionActive && animMode == ANIM_MATRIX) {

    uint32_t elapsed = millis() - interactionStartMs;

    const uint16_t FLASH_HOLD_MS = 450;

    if (elapsed < FLASH_HOLD_MS) {

      // Full color hold
      matrixColor = matrixFlashColor;

    }
    else if (elapsed < INTERACTION_FADE_MS) {

      uint32_t fadeTime = elapsed - FLASH_HOLD_MS;
      uint32_t fadeDuration = INTERACTION_FADE_MS - FLASH_HOLD_MS;

      float p = 1.0f - ((float)fadeTime / fadeDuration);
      float eased = p * p;

      uint8_t blend = (uint8_t)(255 * eased);
  
      matrixColor = lerp565(matrixFlashColor,
                            matrixBaseColor,
                            255 - blend);
  
    }
    else {
      interactionActive = false;
      matrixColor = matrixBaseColor;
    }
  }
}

// =======================================================
// 11.75 SIGNAL SCANNER ANIMATION
// =======================================================

#define SCAN_BIN_COUNT 40
static uint8_t scanLevels[SCAN_BIN_COUNT];
static uint8_t scanPeaks[SCAN_BIN_COUNT];
static uint8_t scanPrevHeights[SCAN_BIN_COUNT];
static int16_t scanSweepX = 0;
static int16_t scanPrevSweepX = -1;
static uint32_t scanLastUpdate = 0;
static uint32_t scanBurstUntil = 0;

static inline uint16_t scannerGridColAtX(int16_t x, int16_t plotX) {
  int16_t rel = x - plotX;
  return (rel % 40 == 0) ? make565(34, 40, 58) : make565(16, 20, 30);
}

static void initSignalScannerScene() {
  gfx->fillScreen(C_BLACK);

  drawTextR(8, 8, "SIGNAL SCANNER", C_WHITE, 1);
  drawFastHLineR(8, 20, LOG_W - 16, C_DARK);
  drawTextR(8, LOG_H - 11, "CH SWEEP", C_DARK, 1);

  const int16_t plotX = 8;
  const int16_t plotY = 26;
  const int16_t plotW = LOG_W - 16;
  const int16_t plotH = LOG_H - 40;

  drawRectR(plotX, plotY, plotW, plotH, C_DARK);
  for (int16_t x = plotX + 1; x < (plotX + plotW - 1); x++) {
    drawFastVLineR(x, plotY + 1, plotH - 2, scannerGridColAtX(x, plotX));
  }
  for (int16_t y = plotY + 16; y < (plotY + plotH - 1); y += 16) {
    drawFastHLineR(plotX + 1, y, plotW - 2, make565(20, 24, 34));
  }

  for (int i = 0; i < SCAN_BIN_COUNT; i++) {
    scanLevels[i] = random(3, 18);
    scanPeaks[i] = scanLevels[i];
    scanPrevHeights[i] = 255; // force first bar repaint
  }

  scanSweepX = plotX + 1;
  scanPrevSweepX = -1;
  scanLastUpdate = 0;
  scanBurstUntil = 0;
}

static void updateSignalScanner() {
  const uint32_t now = millis();
  if (now - scanLastUpdate < 28) return;
  scanLastUpdate = now;

  const int16_t plotX = 8;
  const int16_t plotY = 26;
  const int16_t plotW = LOG_W - 16;
  const int16_t plotH = LOG_H - 40;
  const int16_t innerX = plotX + 1;
  const int16_t innerY = plotY + 1;
  const int16_t innerW = plotW - 2;
  const int16_t innerH = plotH - 2;

  // Restore previous sweep column to grid color.
  if (scanPrevSweepX >= innerX && scanPrevSweepX < (innerX + innerW)) {
    drawFastVLineR(scanPrevSweepX, innerY, innerH, scannerGridColAtX(scanPrevSweepX, plotX));
  }

  // Advance sweep.
  scanSweepX += 3;
  if (scanSweepX >= (innerX + innerW)) scanSweepX = innerX;
  scanPrevSweepX = scanSweepX;
  drawFastVLineR(scanSweepX, innerY, innerH, make565(90, 210, 255));

  bool burstActive = (now < scanBurstUntil);

  // Update levels and peaks.
  for (int i = 0; i < SCAN_BIN_COUNT; i++) {
    int16_t x0 = innerX + (int16_t)((i * innerW) / SCAN_BIN_COUNT);
    int16_t x1 = innerX + (int16_t)(((i + 1) * innerW) / SCAN_BIN_COUNT);
    int16_t center = (x0 + x1) / 2;
    int16_t dist = abs(center - scanSweepX);

    int level = (int)scanLevels[i];
    level -= random(1, 4);
    if (level < 0) level = 0;

    int baseNoise = random(2, 14);
    if (baseNoise > level) level = baseNoise;

    int16_t influence = (x1 - x0) * 2;
    if (influence < 4) influence = 4;
    if (dist < influence) {
      int hit = random(20, 86);
      if (burstActive) hit = random(45, 100);
      if (hit > level) level = hit;
    } else if (random(0, 60) == 0) {
      int spike = random(26, 72);
      if (spike > level) level = spike;
    }

    if (level > 100) level = 100;
    scanLevels[i] = (uint8_t)level;

    if (scanLevels[i] > scanPeaks[i]) {
      scanPeaks[i] = scanLevels[i];
    } else if (scanPeaks[i] > 0 && random(0, 3) == 0) {
      scanPeaks[i]--;
    }
  }

  // Repaint bars.
  for (int i = 0; i < SCAN_BIN_COUNT; i++) {
    int16_t x0 = innerX + (int16_t)((i * innerW) / SCAN_BIN_COUNT);
    int16_t x1 = innerX + (int16_t)(((i + 1) * innerW) / SCAN_BIN_COUNT);
    int16_t bx = x0;
    int16_t bw = (x1 - x0) - 1;
    if (bw < 1) bw = 1;

    uint8_t h = (uint8_t)((scanLevels[i] * (innerH - 2)) / 100);
    if (h != scanPrevHeights[i] || random(0, 12) == 0) {
      fillRectR(bx, innerY, bw, innerH, C_BLACK);

      if (h > 0) {
        int16_t by = innerY + innerH - h;
        uint16_t barCol = lerp565(make565(20, 150, 90), make565(130, 240, 190), scanLevels[i] * 2);
        fillRectR(bx, by, bw, h, barCol);
      }

      uint8_t ph = (uint8_t)((scanPeaks[i] * (innerH - 2)) / 100);
      if (ph > 0) {
        int16_t py = innerY + innerH - ph;
        drawFastHLineR(bx, py, bw, make565(180, 230, 255));
      }
      scanPrevHeights[i] = h;
    }
  }

  drawTextR(80, LOG_H - 11, burstActive ? "BURST" : "TRACK", C_DARK, 1);
}

// =======================================================
// 11.9 RADAR SWEEP ANIMATION
// =======================================================

#define RADAR_BLIP_COUNT 24
struct RadarBlip {
  int16_t deg;
  int16_t radius;
  uint8_t life;
  uint8_t strength;
};

static RadarBlip radarBlips[RADAR_BLIP_COUNT];
static uint32_t radarLastUpdate = 0;
static uint32_t radarBurstUntil = 0;
static int16_t radarSweepDeg = 0;
static int8_t radarSweepDir = 1; // +1 rightward, -1 leftward

static const int16_t RADAR_CX = LOG_W / 2;
static const int16_t RADAR_CY = LOG_H - 2;
static const int16_t RADAR_R = 138;

static inline int16_t radarWrapSemiDeg(int16_t d) {
  while (d < 180) d += 180;
  while (d >= 360) d -= 180;
  return d;
}

static void radarDrawArcApprox(int16_t cx, int16_t cy, int16_t r, uint16_t col) {
  for (int16_t d = 180; d < 360; d += 6) {
    float a = d * 0.0174532925f;
    int16_t x = cx + (int16_t)lroundf(cosf(a) * r);
    int16_t y = cy + (int16_t)lroundf(sinf(a) * r);
    drawPixelR(x, y, col);
  }
}

static void radarSpawnBlip(bool nearSweep, uint8_t lifeBoost) {
  for (int i = 0; i < RADAR_BLIP_COUNT; i++) {
    if (radarBlips[i].life != 0) continue;
    int16_t d = nearSweep ? (radarSweepDeg + random(-16, 17)) : random(180, 360);
    radarBlips[i].deg = radarWrapSemiDeg(d);
    radarBlips[i].radius = random(8, RADAR_R - 3);
    int life = (int)random(38, 92) + (int)lifeBoost;
    if (life > 255) life = 255;
    radarBlips[i].life = (uint8_t)life;
    radarBlips[i].strength = (uint8_t)random(150, 256);
    return;
  }
}

static void initRadarScene() {
  gfx->fillScreen(C_BLACK);
  drawTextR(8, 8, "RADAR SWEEP", C_WHITE, 1);
  drawFastHLineR(8, 20, LOG_W - 16, C_DARK);
  drawTextR(8, LOG_H - 11, "SECTOR A", C_DARK, 1);

  radarSweepDeg = 180; // start at left edge for left->right sweep
  radarSweepDir = 1;
  radarLastUpdate = 0;
  radarBurstUntil = 0;
  for (int i = 0; i < RADAR_BLIP_COUNT; i++) radarBlips[i].life = 0;
  for (int i = 0; i < 7; i++) radarSpawnBlip(false, 0);
}

static void updateRadarSweep() {
  uint32_t now = millis();
  if (now - radarLastUpdate < 60) return; // softer refresh to reduce visible flicker
  radarLastUpdate = now;

  bool burstActive = (now < radarBurstUntil);

  // Clear just upper semicircle viewport.
  fillRectR(RADAR_CX - RADAR_R - 2, RADAR_CY - RADAR_R - 2, (RADAR_R * 2) + 4, RADAR_R + 4, C_BLACK);

  // Radar grid (upper half).
  radarDrawArcApprox(RADAR_CX, RADAR_CY, RADAR_R, make565(30, 90, 70));
  radarDrawArcApprox(RADAR_CX, RADAR_CY, (RADAR_R * 2) / 3, make565(24, 70, 56));
  radarDrawArcApprox(RADAR_CX, RADAR_CY, RADAR_R / 3, make565(20, 58, 46));
  drawLineR(RADAR_CX - RADAR_R, RADAR_CY, RADAR_CX + RADAR_R, RADAR_CY, make565(18, 56, 44));
  drawLineR(RADAR_CX, RADAR_CY - RADAR_R, RADAR_CX, RADAR_CY, make565(18, 56, 44));

  // Ambient blips + burst injection.
  if (random(0, 14) == 0) radarSpawnBlip(false, 0);
  if (burstActive) {
    radarSpawnBlip(true, 28);
    if (random(0, 4) == 0) radarSpawnBlip(true, 20);
  }

  // Draw and decay blips.
  for (int i = 0; i < RADAR_BLIP_COUNT; i++) {
    if (radarBlips[i].life == 0) continue;
    float a = radarBlips[i].deg * 0.0174532925f;
    int16_t x = RADAR_CX + (int16_t)lroundf(cosf(a) * radarBlips[i].radius);
    int16_t y = RADAR_CY + (int16_t)lroundf(sinf(a) * radarBlips[i].radius);
    if (y <= RADAR_CY &&
        (x - RADAR_CX) * (x - RADAR_CX) + (y - RADAR_CY) * (y - RADAR_CY) <= (RADAR_R * RADAR_R)) {
      uint8_t fade = (uint8_t)min(255, ((int)radarBlips[i].life * 3));
      uint8_t mix = (uint8_t)((((uint16_t)fade) * radarBlips[i].strength) / 255);
      uint16_t c = lerp565(C_BLACK, make565(120, 255, 190), mix);
      drawPixelR(x, y, c);
      if (mix > 170) {
        if (x + 1 < LOG_W) drawPixelR(x + 1, y, c);
        if (x > 0) drawPixelR(x - 1, y, c);
        if (y < RADAR_CY) drawPixelR(x, y + 1, c);
        if (y > 0) drawPixelR(x, y - 1, c);
      }
    }
    radarBlips[i].life--;
  }

  // Sweep line with dim tail.
  radarSweepDeg += (int16_t)(radarSweepDir * 2); // slower sweep movement
  if (radarSweepDeg >= 359) {
    radarSweepDeg = 359;
    radarSweepDir = -1;
  } else if (radarSweepDeg <= 180) {
    radarSweepDeg = 180;
    radarSweepDir = 1;
  }
  for (int t = 5; t >= 0; t--) {
    int16_t d = radarSweepDeg - (int16_t)(radarSweepDir * t * 5);
    if (d < 180 || d > 359) continue;
    float a = d * 0.0174532925f;
    int16_t x2 = RADAR_CX + (int16_t)lroundf(cosf(a) * RADAR_R);
    int16_t y2 = RADAR_CY + (int16_t)lroundf(sinf(a) * RADAR_R);
    uint8_t mix = (uint8_t)(170 - t * 22); // dimmer sweep tail to calm shimmer
    drawLineR(RADAR_CX, RADAR_CY, x2, y2, lerp565(C_BLACK, make565(120, 255, 215), mix));
  }
  drawPixelR(RADAR_CX, RADAR_CY, make565(170, 255, 230));

  // Dynamic status label.
  fillRectR(70, LOG_H - 11, 120, 8, C_BLACK);
  drawTextR(70, LOG_H - 11, burstActive ? "BURST LOCK" : "PASSIVE SCAN", C_DARK, 1);
}

// =======================================================
// 12. MODE MANAGEMENT
// =======================================================

void setAnimMode(AnimMode m) {
  animMode = m;
  if (animMode == ANIM_CITY) {
    c1.lastDrawnX = -999; c2.lastDrawnX = -999;
    gfx->fillScreen(C_BLACK);
    drawStaticSceneOnce();
    lastCloudUpdate = millis();
    lastTwinkle = millis();
  } else if (animMode == ANIM_MOUNTAIN) {
    initMountainSceneOnce();
  } else if (animMode == ANIM_IDENT) {
    identEnter();
  } else if (animMode == ANIM_MATRIX) {
    initMatrixScene();
  } else if (animMode == ANIM_SCANNER) {
    initSignalScannerScene();
  } else if (animMode == ANIM_RADAR) {
    initRadarScene();
  } else if (animMode == ANIM_TELEMETRY) {
    telemetryNeedsFullRedraw = true;
    drawTelemetry();
  }
}

void handleAnimInteraction() {

  if (animMode == ANIM_MATRIX) {

    uint16_t newCol;

    if (random(0,2) == 0)
      newCol = C_GREEN;
    else
      newCol = randomNeon565();

    matrixFlashColor = newCol;
    interactionStartMs = millis();
    interactionActive = true;
  }
  else if (animMode == ANIM_SCANNER) {
    scanBurstUntil = millis() + 900;
  }
  else if (animMode == ANIM_RADAR) {
    radarBurstUntil = millis() + 1200;
    for (int i = 0; i < 8; i++) radarSpawnBlip(true, 42);
  }

  else if (animMode == ANIM_CITY) {
    interactionStartMs = millis();
    interactionActive = true;
  }

  else if (animMode == ANIM_MOUNTAIN) {
    interactionStartMs = millis();
    interactionActive = true;
  }

  else if (animMode == ANIM_IDENT) {
    uint16_t newCol = randomNeon565();

    identFlashColor = newCol;
    interactionStartMs = millis();
    interactionActive = true;
  }

  else if (animMode == ANIM_TELEMETRY) {
    useFahrenheit = !useFahrenheit;
  }
}

// =======================================================
// 13. SETUP & LOOP
// =======================================================

void setup() {
  Serial.begin(115200);
  delay(100);

  Wire.begin();   // default D4/D5

  if (ina.init()) {
    Serial.println("INA226 connected.");
    inaPresent = true;
  } else {
    Serial.println("INA226 init failed.");
    inaPresent = false;
  }


  analogReadResolution(12);
  analogSetPinAttenuation(THERM_PIN, ADC_11db);

  gfx->begin();
  Serial.println(gfx->width());
  Serial.println(gfx->height());

  gfx->fillScreen(C_BLACK);
  randomSeed((uint32_t)micros());
    
  pinMode(BTN_PIN, INPUT_PULLUP);
  delay(10);
 
  // Run boot sequence first
  runCyberdeckBootSequence(true);
  
  if (BTN_ENABLED) pinMode(BTN_PIN, INPUT_PULLUP);
  
  // Randomize clouds
  c1.vx = random(0, 2) ? 1 : -1;
  c2.vx = random(0, 2) ? 1 : -1;
  
  // Initialize both scenes
  buildSkyGradientTable();
  initWindows();
  drawStaticSceneOnce();
  buildNightGradientTable();
  initStarsData();
  
  lastCloudUpdate = millis();
  lastTwinkle = millis();
  setAnimMode(ANIM_TELEMETRY);
}

void loop() {
  updateThermistorIfDue();
  updateINAIfDue();

  if (BTN_ENABLED) {
    BtnEvent ev = buttonEvent();
    if (ev == BTN_SHORT) {
      AnimMode prev = animMode;
      AnimMode next = (AnimMode)((animMode + 1) % ANIM_COUNT);
      setAnimMode(next);
      if (animMode == ANIM_CITY) {
        for (int i = 0; i < 12; i++) {
          int idx = random(0, windowCount);
          windows[idx].on = !windows[idx].on;
          fillRectR(windows[idx].x, windows[idx].y, WIN_W, WIN_H, windows[idx].on ? WINDOW_ON : BUILDING);
        }
      }
    } else if (ev == BTN_LONG) {
      runCyberdeckBootSequence(true);
      setAnimMode(animMode);
    }
  }
 
  if (BTN2_ENABLED) {
    BtnEvent ev2 = button2Event();
    if (ev2 == BTN_SHORT) {
      handleAnimInteraction();
    }
  }
    
  if (animMode == ANIM_CITY) {
    updateClouds();
    twinkleWindowsPartial();
  } else if (animMode == ANIM_MOUNTAIN) {
    updateStarsTwinkle();
  } else if (animMode == ANIM_IDENT) {
    identRun();
  } else if (animMode == ANIM_MATRIX) {
    updateMatrixRain();
  } else if (animMode == ANIM_SCANNER) {
    updateSignalScanner();
  } else if (animMode == ANIM_RADAR) {
    updateRadarSweep();
  } else if (animMode == ANIM_TELEMETRY) {
    drawTelemetry();
  }
  
  delay(1);
}
