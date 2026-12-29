/**
 * DualScreen Studio Firmware — Rev 6 (KOReader simpleui + MicroSD + EPUB/PDF + Journal)
 *
 * NOTE: This file (src/main.cpp) is 100% compatible with Arduino IDE (.ino).
 *       For free GitHub Actions builds, keep it at src/main.cpp.
 *       For local Arduino IDE, rename to DualScreen.ino inside a DualScreen/ folder.
 *
 *   4.2" E-Paper :
 *     - HOME (KOReader simpleui style) : Continue Reading hero card + 2x2 tile grid
 *                                        (Library, Journal, Screensaver, Wallpaper)
 *     - LIBRARY (/books/ on MicroSD)   : Lists .epub, .txt, and .pdf files
 *     - READER                         : Full native .txt + ZIP/DEFLATE .epub parser
 *                                        + lightweight text .pdf extractor (with honest
 *                                        Calibre tip for scanned/complex PDFs)
 *     - JOURNAL                        : Multi-line notebook saved to /journal/entry.txt
 *                                        + NVS flash backup. Accepts BLE HID keyboard
 *                                        AND USB Serial typing fallback!
 *     - SCREENSAVER                    : 4 built-in minimalist designs + custom .bmp
 *                                        files from /screensavers/ on MicroSD
 *     - WALLPAPER                      : 4 built-in Home backgrounds + custom .bmp
 *                                        files from /wallpapers/ on MicroSD
 *
 *   2.8" Hidden LCD (Settings Only):
 *     - Boots OFF & completely black (device runs silently).
 *     - Secret wake: tap 4 corners clockwise (TL -> TR -> BR -> BL) within 6s,
 *       OR hold the Red AD button for 1.2s.
 *     - Controls: Bluetooth scan, Wallpaper, Screensaver, Brightness, Library,
 *       Sync E-Ink, and Screen Off.
 *
 * IMPORTANT BLUETOOTH NOTE:
 *   ESP32-S3 hardware includes BLE 4.0/5.0 ONLY (no Bluetooth Classic BR/EDR radio).
 *   Classic-only keyboards cannot pair wirelessly. Keep BLE enabled for BLE keyboards
 *   (e.g. Rii i4 in Fn+Sun mode), or type into Journal over USB-C Serial to test now.
 *
 * EINK_WIRING_MODE:
 *   0 = Zero-Solder (DEFAULT for delivered parts: I2C + P3 + UART + 4-Key AD + MicroSD!)
 *   2 = P3-Only (I2C + P3 only; tie Driver RST to 3.3V; no 4-Key AD keypad)
 *   1 = SD Breakout (IO38-IO48 wired to E-Paper; disables onboard MicroSD slot)
 *
 * MicroSD Folder Structure (FAT32 card):
 *   /books/         -> Put .epub, .txt, .pdf files here
 *   /journal/       -> Auto-saves entry.txt here
 *   /wallpapers/    -> Optional 1-bit or 24-bit .bmp (400x300) Home backgrounds
 *   /screensavers/  -> Optional 1-bit or 24-bit .bmp (400x300) Sleep screens
 */

#include <Arduino.h>
#include <SPI.h>
#include <Preferences.h>
#include <vector>
#include <algorithm>
#include <ctype.h>

// IMPORTANT: Include Adafruit_GFX + GxEPD2 + Fonts BEFORE LovyanGFX.hpp
// so Adafruit_GFX::setFont() binds to ::GFXfont (not lgfx::v1::GFXfont).
#define ENABLE_GxEPD2_GFX 0
#include <Adafruit_GFX.h>
#include <GxEPD2_BW.h>
#include <GxEPD2_3C.h>
#include <Fonts/FreeSerifBold12pt7b.h>
#include <Fonts/FreeSerifBold9pt7b.h>
#include <Fonts/FreeSerif9pt7b.h>

#include <LovyanGFX.hpp>

#ifndef EINK_WIRING_MODE
#define EINK_WIRING_MODE 0
#endif

#ifndef EPD_TRICOLOR
#define EPD_TRICOLOR 0
#endif

#ifndef ENABLE_BLE_KEYBOARD
#define ENABLE_BLE_KEYBOARD 1
#endif

#if ENABLE_BLE_KEYBOARD
  #include <NimBLEDevice.h>
#endif

// Onboard MicroSD slot stays 100% free in Zero-Solder (0) & P3-Only (2) modes!
#if EINK_WIRING_MODE != 1
  #define ENABLE_MICROSD 1
  #include <SD_MMC.h>
  #if __has_include(<rom/miniz.h>)
    #include <rom/miniz.h>
    #define HAS_ROM_MINIZ 1
  #elif __has_include(<esp32s3/rom/miniz.h>)
    #include <esp32s3/rom/miniz.h>
    #define HAS_ROM_MINIZ 1
  #else
    #define HAS_ROM_MINIZ 0
  #endif
#else
  #define ENABLE_MICROSD 0
  #define HAS_ROM_MINIZ  0
#endif

// ── Pin Definitions (Verified for ES3C28P) ───────────────────────────────────
#define PIN_BAT_ADC 9     // ES3C28P internal 1:2 battery divider

// Onboard MicroSD (1-bit SDMMC mode for maximum card reliability)
#define SD_PIN_CLK  38
#define SD_PIN_D0   39
#define SD_PIN_CMD  40

#if EINK_WIRING_MODE == 2
  // Mode 2: P3-Only (no UART cable; tie Driver RST to 3.3V)
  #define USE_AD_KEYPAD 0
  #define EPD_SCK  14
  #define EPD_MOSI 21
  #define EPD_CS    3
  #define EPD_DC    2
  #define EPD_RST  -1
  #define EPD_BUSY -1
#elif EINK_WIRING_MODE == 1
  // Mode 1: SD breakout pins (hardware BUSY; disables MicroSD card slot)
  #define USE_AD_KEYPAD 1
  #define PIN_KEY_ADC 2
  #define EPD_SCK  38
  #define EPD_MOSI 40
  #define EPD_CS   39
  #define EPD_DC   41
  #define EPD_RST  47
  #define EPD_BUSY 48
#else
  // Mode 0: Zero-Solder JST (P3 + I2C power splitters + UART TX0/RX0)
  // Keeps MicroSD slot (IO38-IO48) 100% free for books, journal & wallpapers!
  #define USE_AD_KEYPAD 1
  #define PIN_KEY_ADC 2     // P3 pin 1 -> 4-Key AD Keypad S
  #define EPD_SCK  14       // P3 pin 3 -> Driver SCK
  #define EPD_MOSI 21       // P3 pin 4 -> Driver SDA
  #define EPD_CS    3       // P3 pin 2 -> Driver CS1
  #define EPD_DC   43       // UART TX  -> Driver DC
  #define EPD_RST  44       // UART RX  -> Driver RST
  #define EPD_BUSY -1       // Timed wait in GxEPD2 (leave BUSY & CS2 empty)
#endif

// ── Warm E-Ink Paper Palette for Hidden 2.8" Settings Screen (RGB565) ────────
static const uint16_t PAPER_BG   = 0xF75B;  // #F2EDE2 soft paper cream
static const uint16_t PAPER_ALT  = 0xE6FB;  // Subtle button fill
static const uint16_t PAPER_INK  = 0x18C3;  // #1A1A1A charcoal ink
static const uint16_t PAPER_MUTE = 0x6B4D;  // Muted graphite caption

// ── 4-Key AD Ladder Thresholds (verify via Serial monitor if batch differs) ──
static int kBtnBlueAdc   = 180;   // Prev / Up / Left
static int kBtnGreenAdc  = 950;   // Next / Down / Right
static int kBtnRedAdc    = 1850;  // Open / Select (Hold 1.2s = Settings LCD)
static int kBtnYellowAdc = 2780;  // Home / Back
static const int kBtnTol = 320;

// ── Reader Layout Constants (400x300 FreeSerif9pt7b) ─────────────────────────
static const int kCharsPerLine   = 36;
static const int kLinesPerPage   = 7;
static const int kMaxBooks       = 24;
static const int kMaxMediaFiles  = 12;
static const size_t kMaxBookMem  = 524288;  // 512 KB in PSRAM (capped on non-PSRAM)
static const size_t kMaxJrnChars = 2000;

// ── Built-in Fallback Sample Book (used when no SD card is inserted) ─────────
static const char* kSampleBookTitle = "The Woods (Sample)";
static const char* kSampleBookText =
  "CHAPTER I - Before Dawn\n\n"
  "The cabin held the quiet weight of early winter. Outside, a faint mist "
  "drifted between the cedar trunks and settled softly over the wooden path. "
  "On the desk sat a small paper screen waiting patiently for its first page.\n\n"
  "CHAPTER II - The Woods\n\n"
  "An hour into the morning trail, the trees opened toward a low stone wall. "
  "Sunlight slipped through pine needles, warm and calm against the cool air. "
  "No glare, no rush - just ink on paper and room enough to think clearly.\n\n"
  "TIP: Insert a FAT32 MicroSD card with a /books/ folder containing .epub, "
  ".txt, or .pdf files to read your own library!";

// ── Wallpaper & Screensaver Definitions ──────────────────────────────────────
static const char* kBuiltinWallpapers[] = {
  "Plain Paper",
  "Dot Grid",
  "Fine Rule",
  "Classic Frame"
};
static const int kBuiltinWallpaperCount = 4;

static const char* kBuiltinScreensavers[] = {
  "Quiet Quote",
  "Now Reading",
  "Minimal Book",
  "Resting Badge"
};
static const int kBuiltinScreensaverCount = 4;

// ── LovyanGFX Driver for ES3C28P (4-wire SPI ILI9341V + FT6336G) ─────────────
class LGFX_ES3C28P : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9341 _panel;
  lgfx::Bus_SPI       _bus;
  lgfx::Light_PWM     _light;
  lgfx::Touch_FT5x06  _touch;

public:
  LGFX_ES3C28P() {
    {
      auto cfg = _bus.config();
      cfg.spi_host    = SPI2_HOST;
      cfg.spi_mode    = 0;
      cfg.freq_write  = 40000000;
      cfg.freq_read   = 16000000;
      cfg.spi_3wire   = false;  // True 4-wire SPI on ES3C28P
      cfg.use_lock    = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk    = 12;
      cfg.pin_mosi    = 11;
      cfg.pin_miso    = 13;
      cfg.pin_dc      = 46;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs           = 10;
      cfg.pin_rst          = -1;
      cfg.pin_busy         = -1;
      cfg.memory_width     = 240;
      cfg.memory_height    = 320;
      cfg.panel_width      = 240;
      cfg.panel_height     = 320;
      cfg.readable         = true;
      cfg.invert           = false;
      cfg.rgb_order        = false;
      cfg.dlen_16bit       = false;
      cfg.bus_shared       = false;
      _panel.config(cfg);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl      = 45;
      cfg.invert      = false;
      cfg.freq        = 44100;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    {
      auto cfg = _touch.config();
      cfg.x_min           = 0;
      cfg.x_max           = 239;
      cfg.y_min           = 0;
      cfg.y_max           = 319;
      cfg.pin_int         = -1;    // Direct I2C polling (fixes missed FT6336G taps!)
      cfg.pin_rst         = 18;    // Keep ES3C28P FT6336G RST connected
      cfg.offset_rotation = 0;
      cfg.bus_shared      = true;  // Shared with ES8311 audio codec on I2C0
      cfg.i2c_port        = 0;
      cfg.i2c_addr        = 0x38;  // FT6336G stays alive over I2C when LCD sleeps
      cfg.pin_sda         = 16;
      cfg.pin_scl         = 15;
      cfg.freq            = 100000; // Rock-solid 100kHz (reduces dropped reads)
      _touch.config(cfg);
      _panel.setTouch(&_touch);
    }
    setPanel(&_panel);
  }
};

LGFX_ES3C28P lcd;
Preferences  prefs;
SPIClass     epdSPI(HSPI);

// 15 KB 1-bit canvas (400x300) compatible with ALL Adafruit_GFX calls & FreeSerif fonts.
// Drives HINK-E042A13-A0 (SSD1619A) directly over SPI, with UC8176 fallback + live DC/RST swap!
static GFXcanvas1 epd(400, 300);
static const char* kEpdDriverNames[4] = { "SSD1619", "1619-SW", "UC8176", "UC-SWP" };
static int epdDriverMode = 0;  // 0=SSD1619A, 1=SSD1619A (DC<->RST), 2=UC8176, 3=UC8176 (DC<->RST)

static void epdSendCmd(int dcPin, uint8_t cmd) {
  epdSPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(dcPin, LOW);
  digitalWrite(EPD_CS, LOW);
  epdSPI.transfer(cmd);
  digitalWrite(EPD_CS, HIGH);
  epdSPI.endTransaction();
}

static void epdSendData(int dcPin, const uint8_t* data, size_t len) {
  epdSPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(dcPin, HIGH);
  digitalWrite(EPD_CS, LOW);
  for (size_t i = 0; i < len; i++) epdSPI.transfer(data[i]);
  digitalWrite(EPD_CS, HIGH);
  epdSPI.endTransaction();
}

static void epdSendDataByte(int dcPin, uint8_t val) {
  epdSendData(dcPin, &val, 1);
}

static void epdSendFill(int dcPin, uint8_t val, size_t count) {
  epdSPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(dcPin, HIGH);
  digitalWrite(EPD_CS, LOW);
  for (size_t i = 0; i < count; i++) epdSPI.transfer(val);
  digitalWrite(EPD_CS, HIGH);
  epdSPI.endTransaction();
}

static void pushCanvasToEPaper() {
  bool swapPins = (epdDriverMode == 1 || epdDriverMode == 3);
  bool useUc    = (epdDriverMode == 2 || epdDriverMode == 3);
  int activeDc  = swapPins ? EPD_RST : EPD_DC;
  int activeRst = swapPins ? EPD_DC  : EPD_RST;

  pinMode(EPD_CS, OUTPUT);
  digitalWrite(EPD_CS, HIGH);
  if (activeDc >= 0) pinMode(activeDc, OUTPUT);
  if (activeRst >= 0) {
    pinMode(activeRst, OUTPUT);
    digitalWrite(activeRst, HIGH);
    delay(20);
    digitalWrite(activeRst, LOW);
    delay(20);
    digitalWrite(activeRst, HIGH);
    delay(50);
  }

  const uint8_t* buf = epd.getBuffer();
  const size_t totalBytes = (400 / 8) * 300;  // 15,000 bytes

  Serial.printf("[EPD] Pushing %s (SCK=%d MOSI=%d CS=%d DC=%d RST=%d)\n",
                kEpdDriverNames[epdDriverMode], EPD_SCK, EPD_MOSI, EPD_CS, activeDc, activeRst);

  if (!useUc) {
    // Solomon Systech SSD1619A — native controller for HINK-E042A13-A0 (400x300)
    epdSendCmd(activeDc, 0x12);  // SWRESET
    delay(30);
    const uint8_t drvOut[3] = { 0x2B, 0x01, 0x00 };      // 300 gate lines
    epdSendCmd(activeDc, 0x01); epdSendData(activeDc, drvOut, 3);
    epdSendCmd(activeDc, 0x11); epdSendDataByte(activeDc, 0x03);  // X+, Y+
    const uint8_t ramX[2]   = { 0x00, 0x31 };             // 0..49 (400 px)
    epdSendCmd(activeDc, 0x44); epdSendData(activeDc, ramX, 2);
    const uint8_t ramY[4]   = { 0x00, 0x00, 0x2B, 0x01 }; // 0..299
    epdSendCmd(activeDc, 0x45); epdSendData(activeDc, ramY, 4);
    epdSendCmd(activeDc, 0x3C); epdSendDataByte(activeDc, 0x05);  // Border waveform
    epdSendCmd(activeDc, 0x18); epdSendDataByte(activeDc, 0x80);  // Internal temp sensor
    const uint8_t upd1[2]   = { 0x40, 0x00 };             // Bypass RED RAM as 0 (pure B/W)
    epdSendCmd(activeDc, 0x21); epdSendData(activeDc, upd1, 2);
    const uint8_t ptrY[2]   = { 0x00, 0x00 };
    epdSendCmd(activeDc, 0x4E); epdSendDataByte(activeDc, 0x00);
    epdSendCmd(activeDc, 0x4F); epdSendData(activeDc, ptrY, 2);
    epdSendCmd(activeDc, 0x24); epdSendData(activeDc, buf, totalBytes); // 1=white, 0=black
    epdSendCmd(activeDc, 0x4E); epdSendDataByte(activeDc, 0x00);
    epdSendCmd(activeDc, 0x4F); epdSendData(activeDc, ptrY, 2);
    epdSendCmd(activeDc, 0x26); epdSendFill(activeDc, 0x00, totalBytes); // Clear RED RAM
    epdSendCmd(activeDc, 0x22); epdSendDataByte(activeDc, 0xF7);  // Full OTP update
    epdSendCmd(activeDc, 0x20);  // Master Activation
    delay(800);
  } else {
    // UC8176 / IL0398 fallback (GDEW042T2 / GxEPD2_420)
    const uint8_t pwr[4] = { 0x03, 0x00, 0x2B, 0x2B };
    epdSendCmd(activeDc, 0x01); epdSendData(activeDc, pwr, 4);
    const uint8_t bst[3] = { 0x17, 0x17, 0x17 };
    epdSendCmd(activeDc, 0x06); epdSendData(activeDc, bst, 3);
    epdSendCmd(activeDc, 0x04);  // Power ON
    delay(150);
    epdSendCmd(activeDc, 0x00); epdSendDataByte(activeDc, 0x1F);  // KW-BF, OTP LUT
    epdSendCmd(activeDc, 0x50); epdSendDataByte(activeDc, 0x97);  // VCOM/Data interval
    const uint8_t res[4] = { 0x01, 0x90, 0x01, 0x2C };            // 400x300
    epdSendCmd(activeDc, 0x61); epdSendData(activeDc, res, 4);
    epdSendCmd(activeDc, 0x10); epdSendFill(activeDc, 0x00, totalBytes);
    epdSendCmd(activeDc, 0x13);
    epdSPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(activeDc, HIGH);
    digitalWrite(EPD_CS, LOW);
    for (size_t i = 0; i < totalBytes; i++) epdSPI.transfer((uint8_t)~buf[i]); // 0=white, 1=black
    digitalWrite(EPD_CS, HIGH);
    epdSPI.endTransaction();
    epdSendCmd(activeDc, 0x12);  // Display refresh
    delay(500);
  }
}

// ── App State ────────────────────────────────────────────────────────────────
enum PageMode {
  PAGE_HOME        = 0,
  PAGE_LIBRARY     = 1,
  PAGE_READER      = 2,
  PAGE_JOURNAL     = 3,
  PAGE_SCREENSAVER = 4
};
enum KeyCode { KEY_NONE = 0, KEY_BLUE = 1, KEY_GREEN = 2, KEY_RED = 3, KEY_YELLOW = 4 };

struct BookEntry {
  String path;
  String name;
  String ext;  // "EPUB", "TXT", "PDF"
};

static PageMode currentPage = PAGE_HOME;
static int  homeCursor      = 0;  // 0=Continue, 1=Library, 2=Journal, 3=Screensaver, 4=Wallpaper
static int  libCursor       = 0;
static int  activeBookIdx   = -1; // -1 = built-in sample

static bool sdMounted = false;
static std::vector<BookEntry> bookList;
static std::vector<String>    wallpaperFiles;
static std::vector<String>    screensaverFiles;

static int  wallpaperIdx    = 0;  // 0..builtin-1, then SD BMPs
static int  screensaverIdx  = 0;  // 0..builtin-1, then SD BMPs

static String readerTitle   = kSampleBookTitle;
static String readerFormat  = "SAMPLE";
static char*  bookBuf       = nullptr;
static size_t bookLen       = 0;
static std::vector<uint32_t> pageOffsets;
static int    readerPage    = 0;

// Journal state (backed by /journal/entry.txt + NVS flash)
static String journalText     = "Quiet thoughts from today...";
static volatile bool journalDirty = false;
static uint32_t lastJournalSave = 0;

// Hidden 2.8" Settings Screen starts OFF & completely black on boot
static bool lcdHidden = true;
static bool keypadEnabled = false;  // Safe default OFF so unplugged IO2 never triggers phantom presses
static const uint8_t kBrightPresets[3] = { 70, 150, 230 };
static const char*   kBrightNames[3]   = { "LOW", "MID", "HIGH" };
static int brightIdx = 1;

// Secret 4-corner clockwise wake (TL -> TR -> BR -> BL within 6s)
static int      wakeStep      = 0;
static uint32_t wakeStartedAt = 0;
static uint32_t lastTouchAt   = 0;
static uint32_t lastTouchPoll = 0;
static int      lastCornerHit = -1;

// Automatic 3-tap touch orientation test on boot (TL -> TR -> BL solves all 8 modes!)
static bool     calSwap       = false;
static bool     calFlipX      = false;
static bool     calFlipY      = false;
static int      touchTestStep = 0;      // 0=TL, 1=TR, 2=BL, 3=DONE flash, -1=inactive
static uint16_t calRawX[3]    = {0, 0, 0};
static uint16_t calRawY[3]    = {0, 0, 0};
static uint32_t calDoneAt     = 0;
static bool     touchHeld     = false;
static uint16_t lastTx        = 0;
static uint16_t lastTy        = 0;
static bool     lastBootBtn   = true;
static uint32_t lastBootAt    = 0;

static String getCalLabel() {
  String s;
  s += calSwap ? "S" : "-";
  s += calFlipX ? "X" : "-";
  s += calFlipY ? "Y" : "-";
  return s;
}

static void mapTouch(uint16_t rawX, uint16_t rawY, uint16_t& tx, uint16_t& ty) {
  int sx = calSwap ? (int)rawY : (int)rawX;
  int sy = calSwap ? (int)rawX : (int)rawY;
  int maxX = calSwap ? 319 : 239;
  int maxY = calSwap ? 239 : 319;
  int mx = calFlipX ? (maxX - sx) : sx;
  int my = calFlipY ? (maxY - sy) : sy;
  if (calSwap) {
    mx = (mx * 239) / 319;
    my = (my * 319) / 239;
  }
  tx = (uint16_t)constrain(mx, 0, 239);
  ty = (uint16_t)constrain(my, 0, 319);
}

static void drawTouchTarget(int x, int y) {
  lcd.fillCircle(x, y, 18, 0xF800);
  lcd.fillCircle(x, y, 11, PAPER_BG);
  lcd.fillCircle(x, y, 5, 0xF800);
  lcd.drawFastHLine(max(0, x - 24), y, 48, PAPER_INK);
  lcd.drawFastVLine(x, max(0, y - 24), 48, PAPER_INK);
}

static void renderTouchTest() {
  lcd.fillScreen(PAPER_BG);
  lcd.setTextColor(PAPER_INK, PAPER_BG);
  lcd.setTextDatum(middle_center);

  if (touchTestStep == 3) {
    lcd.setFont(&fonts::FreeSerifBold12pt7b);
    lcd.drawString("TOUCH READY!", 120, 128);
    lcd.setFont(&fonts::Font2);
    char buf[36];
    snprintf(buf, sizeof(buf), "Mode: %s  (S=%d X=%d Y=%d)",
             getCalLabel().c_str(), calSwap ? 1 : 0, calFlipX ? 1 : 0, calFlipY ? 1 : 0);
    lcd.drawString(buf, 120, 166);
    lcd.setTextColor(PAPER_MUTE, PAPER_BG);
    lcd.drawString("Saved! Opening Settings...", 120, 198);
    return;
  }

  static const int kTgtX[3] = { 32, 208, 32 };
  static const int kTgtY[3] = { 36, 36, 284 };
  static const char* kTgtName[3] = { "TOP-LEFT", "TOP-RIGHT", "BOTTOM-LEFT" };

  int step = constrain(touchTestStep, 0, 2);
  drawTouchTarget(kTgtX[step], kTgtY[step]);

  lcd.setFont(&fonts::FreeSerifBold9pt7b);
  char title[24];
  snprintf(title, sizeof(title), "TOUCH TEST %d/3", step + 1);
  lcd.drawString(title, 120, 134);

  lcd.setFont(&fonts::Font2);
  lcd.drawString("Tap the RED target:", 120, 162);
  lcd.setTextColor(0xF800, PAPER_BG);
  lcd.drawString(kTgtName[step], 120, 184);

  lcd.setTextColor(PAPER_MUTE, PAPER_BG);
  lcd.setFont(&fonts::Font0);
  lcd.drawString("BOOT btn = skip (use saved)", 120, 308);
}

static int      liveAdcValue  = 4095;
static float    batteryVolts  = 4.0f;
static int      batteryPct    = 85;
static volatile bool einkNeedsUpdate = true;
static volatile bool lcdNeedsUpdate  = false;
static volatile bool autoOpenJournal = false;
static volatile bool bookmarkDirty   = false;
static volatile bool bleConnected    = false;
static bool          bleScanning     = false;
static uint32_t      lastBatTick     = 0;

// ── Safe Memory Allocator (uses 8MB OPI PSRAM when available) ────────────────
static void* allocBig(size_t bytes) {
  if (psramFound()) {
    void* p = ps_malloc(bytes);
    if (p) return p;
  }
  if (bytes <= 65536) return malloc(bytes);
  return nullptr;
}

static String asciiClean(const String& in) {
  String out;
  out.reserve(in.length());
  for (size_t i = 0; i < in.length(); i++) {
    uint8_t c = (uint8_t)in[i];
    if (c == '\n' || c == '\r') out += '\n';
    else if (c == '\t') out += ' ';
    else if (c >= 32 && c <= 126) out += (char)c;
    else out += ' ';
  }
  return out;
}

static String shortName(const String& s, size_t maxLen) {
  String clean = asciiClean(s);
  clean.replace("\n", " ");
  if (clean.length() <= maxLen) return clean;
  return clean.substring(0, maxLen - 3) + "...";
}

static String getWallpaperLabel() {
  if (wallpaperIdx < kBuiltinWallpaperCount) return kBuiltinWallpapers[wallpaperIdx];
  int sdIdx = wallpaperIdx - kBuiltinWallpaperCount;
  if (sdIdx >= 0 && sdIdx < (int)wallpaperFiles.size()) {
    String p = wallpaperFiles[sdIdx];
    int slash = p.lastIndexOf('/');
    return shortName(slash >= 0 ? p.substring(slash + 1) : p, 14);
  }
  return kBuiltinWallpapers[0];
}

static String getScreensaverLabel() {
  if (screensaverIdx < kBuiltinScreensaverCount) return kBuiltinScreensavers[screensaverIdx];
  int sdIdx = screensaverIdx - kBuiltinScreensaverCount;
  if (sdIdx >= 0 && sdIdx < (int)screensaverFiles.size()) {
    String p = screensaverFiles[sdIdx];
    int slash = p.lastIndexOf('/');
    return shortName(slash >= 0 ? p.substring(slash + 1) : p, 14);
  }
  return kBuiltinScreensavers[0];
}

static int totalWallpapers()   { return kBuiltinWallpaperCount + (int)wallpaperFiles.size(); }
static int totalScreensavers() { return kBuiltinScreensaverCount + (int)screensaverFiles.size(); }

// ── MicroSD Helpers (Books, Journal, Wallpapers, Screensavers) ───────────────
static String lowerExt(const String& name) {
  int dot = name.lastIndexOf('.');
  if (dot < 0) return "";
  String e = name.substring(dot + 1);
  e.toLowerCase();
  return e;
}

static bool isJunkFile(const String& base) {
  return base.startsWith(".") || base.startsWith("_");
}

// ── Text Pagination Builder (available in all wiring modes) ──────────────────
static void rebuildPagination() {
  pageOffsets.clear();
  if (!bookBuf || bookLen == 0) {
    pageOffsets.push_back(0);
    return;
  }
  size_t pos = 0;
  while (pos < bookLen) {
    pageOffsets.push_back((uint32_t)pos);
    int lines = 0;
    while (pos < bookLen && lines < kLinesPerPage) {
      int col = 0;
      size_t lineStart = pos;
      size_t lastSpace = (size_t)-1;
      while (pos < bookLen && col < kCharsPerLine) {
        char c = bookBuf[pos];
        if (c == '\n') { pos++; break; }
        if (c == ' ') lastSpace = pos;
        col++;
        pos++;
      }
      if (pos < bookLen && col >= kCharsPerLine && bookBuf[pos] != '\n' && bookBuf[pos] != ' ' && lastSpace != (size_t)-1 && lastSpace > lineStart) {
        pos = lastSpace + 1;
      }
      while (pos < bookLen && bookBuf[pos] == ' ' && (pos > lineStart && bookBuf[pos - 1] == '\n')) pos++;
      lines++;
    }
  }
  if (pageOffsets.empty()) pageOffsets.push_back(0);
}

static void freeBookBuf() {
  if (bookBuf) {
    free(bookBuf);
    bookBuf = nullptr;
  }
  bookLen = 0;
  pageOffsets.clear();
}

#if ENABLE_MICROSD
static void ensureSdDirs() {
  if (!sdMounted) return;
  if (!SD_MMC.exists("/books"))        SD_MMC.mkdir("/books");
  if (!SD_MMC.exists("/journal"))      SD_MMC.mkdir("/journal");
  if (!SD_MMC.exists("/wallpapers"))   SD_MMC.mkdir("/wallpapers");
  if (!SD_MMC.exists("/screensavers")) SD_MMC.mkdir("/screensavers");
}

static void scanBooksInDir(const char* dirPath) {
  File dir = SD_MMC.open(dirPath);
  if (!dir || !dir.isDirectory()) return;
  File f = dir.openNextFile();
  while (f && (int)bookList.size() < kMaxBooks) {
    if (!f.isDirectory()) {
      String full = f.path();
      if (!full.startsWith("/")) full = String(dirPath) + "/" + f.name();
      String base = full.substring(full.lastIndexOf('/') + 1);
      if (!isJunkFile(base)) {
        String ext = lowerExt(base);
        if (ext == "epub" || ext == "txt" || ext == "pdf") {
          BookEntry entry;
          entry.path = full;
          entry.name = base.substring(0, base.lastIndexOf('.'));
          entry.ext  = ext;
          entry.ext.toUpperCase();
          bookList.push_back(entry);
        }
      }
    }
    f = dir.openNextFile();
  }
  dir.close();
}

static void scanBmpsInDir(const char* dirPath, std::vector<String>& out) {
  out.clear();
  File dir = SD_MMC.open(dirPath);
  if (!dir || !dir.isDirectory()) return;
  File f = dir.openNextFile();
  while (f && (int)out.size() < kMaxMediaFiles) {
    if (!f.isDirectory()) {
      String full = f.path();
      if (!full.startsWith("/")) full = String(dirPath) + "/" + f.name();
      String base = full.substring(full.lastIndexOf('/') + 1);
      if (!isJunkFile(base) && lowerExt(base) == "bmp") {
        out.push_back(full);
      }
    }
    f = dir.openNextFile();
  }
  dir.close();
  std::sort(out.begin(), out.end());
}

static void initMicroSD() {
  pinMode(SD_PIN_D0, INPUT_PULLUP);
  pinMode(SD_PIN_CMD, INPUT_PULLUP);
  SD_MMC.setPins(SD_PIN_CLK, SD_PIN_CMD, SD_PIN_D0);
  sdMounted = SD_MMC.begin("/sdcard", true, false, SDMMC_FREQ_DEFAULT);
  if (!sdMounted) {
    Serial.println("[SD] No card detected - using built-in sample & NVS flash.");
    return;
  }
  ensureSdDirs();
  bookList.clear();
  scanBooksInDir("/books");
  if (bookList.empty()) scanBooksInDir("/");  // convenient fallback if dropped at root
  std::sort(bookList.begin(), bookList.end(), [](const BookEntry& a, const BookEntry& b) {
    return a.name.compareTo(b.name) < 0;
  });
  scanBmpsInDir("/wallpapers", wallpaperFiles);
  scanBmpsInDir("/screensavers", screensaverFiles);
  Serial.printf("[SD] Mounted! Books: %d | Wallpapers: %d | Screensavers: %d\n",
                (int)bookList.size(), (int)wallpaperFiles.size(), (int)screensaverFiles.size());
}

static void saveJournalToSD() {
  if (!sdMounted) return;
  File f = SD_MMC.open("/journal/entry.txt", FILE_WRITE);
  if (!f) return;
  f.print(journalText);
  f.close();
}

static void loadJournalFromSD() {
  if (!sdMounted || !SD_MMC.exists("/journal/entry.txt")) return;
  File f = SD_MMC.open("/journal/entry.txt", FILE_READ);
  if (!f) return;
  String loaded;
  size_t count = 0;
  while (f.available() && count < kMaxJrnChars) {
    char c = (char)f.read();
    if (c == '\r') continue;
    if (c == '\n' || (c >= 32 && c <= 126)) {
      loaded += c;
      count++;
    }
  }
  f.close();
  if (loaded.length() > 0) journalText = loaded;
}

// ── Minimal Uncompressed 1-bit & 24-bit BMP Drawer onto 400x300 E-Paper ──────
static uint16_t readU16LE(File& f) {
  uint8_t b[2] = {0, 0};
  f.read(b, 2);
  return (uint16_t)(b[0] | (b[1] << 8));
}
static uint32_t readU32LE(File& f) {
  uint8_t b[4] = {0, 0, 0, 0};
  f.read(b, 4);
  return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static int32_t readI32LE(File& f) {
  return (int32_t)readU32LE(f);
}

static bool drawBmpFromSD(const String& path) {
  if (!sdMounted) return false;
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) return false;

  if (readU16LE(f) != 0x4D42) { f.close(); return false; } // "BM"
  readU32LE(f); readU16LE(f); readU16LE(f);
  uint32_t dataOffset = readU32LE(f);
  uint32_t headerSize = readU32LE(f);
  if (headerSize < 40) { f.close(); return false; }
  int32_t  w = readI32LE(f);
  int32_t  h = readI32LE(f);
  uint16_t planes = readU16LE(f);
  uint16_t bpp    = readU16LE(f);
  uint32_t comp   = readU32LE(f);

  if (planes != 1 || comp != 0 || (bpp != 1 && bpp != 24) || w <= 0 || h == 0) {
    f.close();
    return false;
  }

  bool topDown = (h < 0);
  int32_t absH = topDown ? -h : h;
  int32_t rowStride = ((w * bpp + 31) / 32) * 4;
  uint8_t* rowBuf = (uint8_t*)malloc(rowStride);
  if (!rowBuf) { f.close(); return false; }

  int32_t drawW = min((int32_t)400, w);
  int32_t drawH = min((int32_t)300, absH);
  int32_t offX  = (400 - drawW) / 2;
  int32_t offY  = (300 - drawH) / 2;

  for (int32_t dy = 0; dy < drawH; dy++) {
    int32_t srcRow = topDown ? dy : (absH - 1 - dy);
    f.seek(dataOffset + (uint32_t)srcRow * (uint32_t)rowStride);
    if (f.read(rowBuf, rowStride) < rowStride) break;
    for (int32_t dx = 0; dx < drawW; dx++) {
      bool isBlack = false;
      if (bpp == 1) {
        uint8_t bit = (rowBuf[dx >> 3] >> (7 - (dx & 7))) & 1;
        isBlack = (bit == 0);
      } else {
        uint8_t b = rowBuf[dx * 3];
        uint8_t g = rowBuf[dx * 3 + 1];
        uint8_t r = rowBuf[dx * 3 + 2];
        int lum = (r * 30 + g * 59 + b * 11) / 100;
        isBlack = (lum < 140);
      }
      if (isBlack) epd.drawPixel(offX + dx, offY + dy, GxEPD_BLACK);
    }
  }

  free(rowBuf);
  f.close();
  return true;
}

// ── Clean HTML/XHTML to Pure Printable ASCII (for .epub chapters) ────────────
static void appendHtmlText(const uint8_t* src, size_t srcLen, String& dst, size_t maxTotal) {
  bool inTag = false;
  bool skipBlock = false;
  bool lastSpace = false;
  String tagName;

  for (size_t i = 0; i < srcLen && dst.length() < maxTotal; i++) {
    char c = (char)src[i];
    if (c == '<') {
      inTag = true;
      tagName = "";
      continue;
    }
    if (inTag) {
      if (c == '>') {
        inTag = false;
        tagName.toLowerCase();
        if (tagName == "head" || tagName == "style" || tagName == "script") skipBlock = true;
        else if (tagName == "/head" || tagName == "/style" || tagName == "/script") skipBlock = false;
        else if (!skipBlock && (tagName == "p" || tagName == "/p" || tagName == "br" || tagName == "br/" ||
                                tagName == "/div" || tagName == "/h1" || tagName == "/h2" || tagName == "/h3" ||
                                tagName == "/h4" || tagName == "/li")) {
          if (dst.length() > 0 && dst[dst.length() - 1] != '\n') {
            dst += '\n';
            if (tagName == "/p" || tagName == "/h1" || tagName == "/h2") dst += '\n';
          }
          lastSpace = true;
        }
      } else if (tagName.length() < 12 && c != ' ' && c != '\n' && c != '\r' && c != '\t') {
        tagName += c;
      }
      continue;
    }
    if (skipBlock) continue;

    if (c == '&') {
      int endSemi = -1;
      for (int k = 1; k <= 8 && (i + k) < srcLen; k++) {
        if (src[i + k] == ';') { endSemi = k; break; }
      }
      if (endSemi > 0) {
        String ent;
        for (int k = 1; k < endSemi; k++) ent += (char)src[i + k];
        i += endSemi;
        if (ent == "amp") dst += '&';
        else if (ent == "lt") dst += '<';
        else if (ent == "gt") dst += '>';
        else if (ent == "quot" || ent == "ldquo" || ent == "rdquo") dst += '"';
        else if (ent == "apos" || ent == "#39" || ent == "lsquo" || ent == "rsquo") dst += '\'';
        else if (ent == "nbsp") dst += ' ';
        else if (ent == "mdash" || ent == "ndash") dst += '-';
        else if (ent == "hellip") dst += "...";
        else if (ent.startsWith("#")) {
          int code = ent.substring(1).toInt();
          if (code >= 32 && code <= 126) dst += (char)code;
          else if (code == 8212 || code == 8211) dst += '-';
          else if (code == 8216 || code == 8217) dst += '\'';
          else if (code == 8220 || code == 8221) dst += '"';
          else if (code == 8230) dst += "...";
        }
        lastSpace = false;
        continue;
      }
    }

    uint8_t uc = (uint8_t)c;
    if (uc == '\n' || uc == '\r' || uc == '\t' || uc == ' ') {
      if (!lastSpace && dst.length() > 0) {
        dst += ' ';
        lastSpace = true;
      }
    } else if (uc >= 32 && uc <= 126) {
      dst += (char)uc;
      lastSpace = false;
    } else if (uc == 0xE2 && (i + 2) < srcLen) {
      // UTF-8 smart quotes/dashes -> pure ASCII
      uint8_t b1 = src[i + 1], b2 = src[i + 2];
      if (b1 == 0x80 && (b2 == 0x9C || b2 == 0x9D)) dst += '"';
      else if (b1 == 0x80 && (b2 == 0x98 || b2 == 0x99)) dst += '\'';
      else if (b1 == 0x80 && (b2 == 0x93 || b2 == 0x94)) dst += '-';
      else if (b1 == 0x80 && b2 == 0xA6) dst += "...";
      i += 2;
      lastSpace = false;
    }
  }
  dst += "\n\n";
}

// ── Lightweight Native .txt Loader ───────────────────────────────────────────
static bool loadTxtBook(const String& path) {
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) return false;
  size_t sz = min((size_t)f.size(), psramFound() ? kMaxBookMem : (size_t)40000);
  char* buf = (char*)allocBig(sz + 1);
  if (!buf) { f.close(); return false; }

  size_t n = 0;
  while (f.available() && n < sz) {
    uint8_t c = (uint8_t)f.read();
    if (c == '\r') continue;
    if (c == '\n' || (c >= 32 && c <= 126)) buf[n++] = (char)c;
    else if (c == '\t') buf[n++] = ' ';
  }
  buf[n] = '\0';
  f.close();

  freeBookBuf();
  bookBuf = buf;
  bookLen = n;
  rebuildPagination();
  return true;
}

// ── Real .epub ZIP Central-Directory Reader (uses ESP32-S3 ROM miniz!) ───────
struct ZipChapterRef {
  String   name;
  uint16_t method;
  uint32_t compSize;
  uint32_t uncompSize;
  uint32_t localOffset;
};

static bool loadEpubBook(const String& path) {
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) return false;
  uint32_t fSize = f.size();
  if (fSize < 22) { f.close(); return false; }

  // Find End of Central Directory (0x06054B50) in trailing window
  uint32_t scanLen = min(fSize, (uint32_t)65557);
  uint32_t scanStart = fSize - scanLen;
  uint8_t* tail = (uint8_t*)allocBig(scanLen);
  if (!tail) { f.close(); return false; }
  f.seek(scanStart);
  f.read(tail, scanLen);

  int32_t eocdIdx = -1;
  for (int32_t i = (int32_t)scanLen - 22; i >= 0; i--) {
    if (tail[i] == 0x50 && tail[i + 1] == 0x4B && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
      eocdIdx = i;
      break;
    }
  }
  if (eocdIdx < 0) { free(tail); f.close(); return false; }

  uint16_t cdCount  = tail[eocdIdx + 10] | (tail[eocdIdx + 11] << 8);
  uint32_t cdOffset = (uint32_t)tail[eocdIdx + 16] | ((uint32_t)tail[eocdIdx + 17] << 8) |
                      ((uint32_t)tail[eocdIdx + 18] << 16) | ((uint32_t)tail[eocdIdx + 19] << 24);
  free(tail);

  std::vector<ZipChapterRef> chapters;
  f.seek(cdOffset);
  for (uint16_t i = 0; i < cdCount && chapters.size() < 40; i++) {
    uint32_t sig = readU32LE(f);
    if (sig != 0x02014B50) break;
    readU16LE(f); readU16LE(f); readU16LE(f);
    uint16_t method     = readU16LE(f);
    readU16LE(f); readU16LE(f); readU32LE(f);
    uint32_t compSize   = readU32LE(f);
    uint32_t uncompSize = readU32LE(f);
    uint16_t nameLen    = readU16LE(f);
    uint16_t extraLen   = readU16LE(f);
    uint16_t commLen    = readU16LE(f);
    readU16LE(f); readU16LE(f); readU32LE(f);
    uint32_t localOff   = readU32LE(f);

    String entryName;
    entryName.reserve(nameLen);
    for (uint16_t j = 0; j < nameLen; j++) entryName += (char)f.read();
    f.seek(f.position() + extraLen + commLen);

    String low = entryName;
    low.toLowerCase();
    bool isHtml = low.endsWith(".xhtml") || low.endsWith(".html") || low.endsWith(".htm");
    bool isNav  = (low.indexOf("toc") >= 0 || low.indexOf("nav.") >= 0 || low.indexOf("cover") >= 0);
    if (isHtml && !isNav && uncompSize > 0 && uncompSize <= 220000 && compSize <= 180000) {
      ZipChapterRef ref;
      ref.name        = entryName;
      ref.method      = method;
      ref.compSize    = compSize;
      ref.uncompSize  = uncompSize;
      ref.localOffset = localOff;
      chapters.push_back(ref);
    }
  }

  std::sort(chapters.begin(), chapters.end(), [](const ZipChapterRef& a, const ZipChapterRef& b) {
    return a.name.compareTo(b.name) < 0;
  });

  size_t maxOut = psramFound() ? 320000 : 32000;
  String combined;
  combined.reserve(min(maxOut, (size_t)65536));

  for (const auto& ch : chapters) {
    if (combined.length() >= maxOut - 512) break;
    f.seek(ch.localOffset);
    if (readU32LE(f) != 0x04034B50) continue;
    f.seek(ch.localOffset + 26);
    uint16_t lNameLen  = readU16LE(f);
    uint16_t lExtraLen = readU16LE(f);
    uint32_t dataPos   = ch.localOffset + 30 + lNameLen + lExtraLen;
    f.seek(dataPos);

    if (ch.method == 0) {
      uint8_t* raw = (uint8_t*)allocBig(ch.uncompSize);
      if (!raw) continue;
      size_t got = f.read(raw, ch.uncompSize);
      appendHtmlText(raw, got, combined, maxOut);
      free(raw);
    }
#if HAS_ROM_MINIZ
    else if (ch.method == 8) {
      uint8_t* comp = (uint8_t*)allocBig(ch.compSize);
      uint8_t* out  = (uint8_t*)allocBig(ch.uncompSize + 1);
      if (comp && out) {
        size_t got = f.read(comp, ch.compSize);
        size_t dec = tinfl_decompress_mem_to_mem(out, ch.uncompSize, comp, got, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        if (dec != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED && dec > 0) {
          appendHtmlText(out, dec, combined, maxOut);
        }
      }
      if (comp) free(comp);
      if (out)  free(out);
    }
#endif
  }
  f.close();

  if (combined.length() < 12) {
    combined = "Could not extract text from this EPUB file.\n\n"
               "Tip: Re-save as plain .epub or .txt in Calibre (no DRM) and copy into /books/.";
  }

  freeBookBuf();
  bookLen = combined.length();
  bookBuf = (char*)allocBig(bookLen + 1);
  if (!bookBuf) return false;
  memcpy(bookBuf, combined.c_str(), bookLen + 1);
  rebuildPagination();
  return true;
}

// ── Lightweight PDF Text Extractor (uncompressed + FlateDecode streams) ──────
static void extractPdfLiterals(const uint8_t* data, size_t len, String& out, size_t maxOut) {
  bool inStr = false;
  bool escaped = false;
  int  runAdded = 0;

  for (size_t i = 0; i < len && out.length() < maxOut; i++) {
    uint8_t c = data[i];
    if (!inStr) {
      if (c == '(') { inStr = true; escaped = false; runAdded = 0; }
      continue;
    }
    if (escaped) {
      escaped = false;
      if (c == 'n') out += '\n';
      else if (c == 't') out += ' ';
      else if (c == '(' || c == ')' || c == '\\') out += (char)c;
      continue;
    }
    if (c == '\\') { escaped = true; continue; }
    if (c == ')') {
      inStr = false;
      if (runAdded > 1 && out.length() > 0 && out[out.length() - 1] != ' ' && out[out.length() - 1] != '\n') {
        out += ' ';
      }
      continue;
    }
    if (c >= 32 && c <= 126) {
      out += (char)c;
      runAdded++;
    }
  }
}

static bool loadPdfBook(const String& path) {
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) return false;
  size_t sz = min((size_t)f.size(), psramFound() ? (size_t)262144 : (size_t)32000);
  uint8_t* raw = (uint8_t*)allocBig(sz);
  if (!raw) { f.close(); return false; }
  size_t got = f.read(raw, sz);
  f.close();

  String extracted;
  size_t maxOut = psramFound() ? 131072 : 16000;
  extracted.reserve(4096);

  // Extract readable text directly from BT..ET runs or FlateDecode streams
  size_t pos = 0;
  while (pos + 12 < got && extracted.length() < maxOut) {
    if (memcmp(raw + pos, "BT", 2) == 0 && (pos == 0 || isspace(raw[pos - 1])) && isspace(raw[pos + 2])) {
      size_t endBt = pos + 2;
      while (endBt + 2 < got && !(memcmp(raw + endBt, "ET", 2) == 0 && isspace(raw[endBt - 1]))) endBt++;
      extractPdfLiterals(raw + pos, endBt - pos, extracted, maxOut);
      if (extracted.length() > 0) extracted += '\n';
      pos = endBt + 2;
      continue;
    }
#if HAS_ROM_MINIZ
    if (memcmp(raw + pos, "stream", 6) == 0 && (raw[pos + 6] == '\n' || raw[pos + 6] == '\r')) {
      size_t sStart = pos + 6;
      if (raw[sStart] == '\r') sStart++;
      if (raw[sStart] == '\n') sStart++;
      size_t sEnd = sStart;
      while (sEnd + 9 < got && memcmp(raw + sEnd, "endstream", 9) != 0) sEnd++;
      if (sEnd > sStart + 8 && sEnd - sStart < 65536) {
        size_t outCap = 98304;
        uint8_t* decBuf = (uint8_t*)allocBig(outCap);
        if (decBuf) {
          size_t dec = tinfl_decompress_mem_to_mem(
            decBuf, outCap, raw + sStart, sEnd - sStart,
            TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF
          );
          if (dec != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED && dec > 4) {
            extractPdfLiterals(decBuf, dec, extracted, maxOut);
          }
          free(decBuf);
        }
      }
      pos = sEnd + 9;
      continue;
    }
#endif
    pos++;
  }
  free(raw);

  if (extracted.length() < 40) {
    extracted =
      "PDF Preview Notice\n\n"
      "This PDF uses scanned images or custom font encoding that an ESP32-S3 "
      "cannot rasterize crisply in Arduino mode.\n\n"
      "BEST EXPERIENCE:\n"
      "Convert this PDF to .epub or .txt using Calibre (free on PC/Mac) "
      "and drop it into /books/ on your MicroSD card!";
  }

  freeBookBuf();
  bookLen = extracted.length();
  bookBuf = (char*)allocBig(bookLen + 1);
  if (!bookBuf) return false;
  memcpy(bookBuf, extracted.c_str(), bookLen + 1);
  rebuildPagination();
  return true;
}
#endif // ENABLE_MICROSD

static void loadSampleBook() {
  freeBookBuf();
  readerTitle  = kSampleBookTitle;
  readerFormat = "SAMPLE";
  activeBookIdx = -1;
  bookLen = strlen(kSampleBookText);
  bookBuf = (char*)allocBig(bookLen + 1);
  if (bookBuf) {
    memcpy(bookBuf, kSampleBookText, bookLen + 1);
    rebuildPagination();
  }
  readerPage = prefs.getInt("pg_sample", 0);
  if (readerPage >= (int)pageOffsets.size()) readerPage = 0;
}

static void openBookByIndex(int idx) {
#if ENABLE_MICROSD
  if (sdMounted && idx >= 0 && idx < (int)bookList.size()) {
    const BookEntry& e = bookList[idx];
    bool ok = false;
    if (e.ext == "TXT")       ok = loadTxtBook(e.path);
    else if (e.ext == "EPUB") ok = loadEpubBook(e.path);
    else if (e.ext == "PDF")  ok = loadPdfBook(e.path);
    if (ok) {
      activeBookIdx = idx;
      readerTitle   = shortName(e.name, 26);
      readerFormat  = e.ext;
      String key = String("pg_") + String(idx);
      readerPage = prefs.getInt(key.c_str(), 0);
      if (readerPage >= (int)pageOffsets.size()) readerPage = 0;
      prefs.putInt("last_book", idx);
      return;
    }
  }
#endif
  loadSampleBook();
}

static void saveBookmark() {
  if (activeBookIdx < 0) prefs.putInt("pg_sample", readerPage);
  else {
    String key = String("pg_") + String(activeBookIdx);
    prefs.putInt(key.c_str(), readerPage);
  }
}

// ── BLE HID Keyboard (BLE 4.0/5.0 ONLY — ESP32-S3 has no BT Classic radio) ───
#if ENABLE_BLE_KEYBOARD
static bool g_shiftHeld = false;
static char hidToAscii(uint8_t code, bool shift) {
  if (code >= 0x04 && code <= 0x1D) return (shift ? 'A' : 'a') + (code - 0x04);
  if (code >= 0x1E && code <= 0x26) {
    const char* s = "!@#$%^&*(";
    return shift ? s[code - 0x1E] : ('1' + (code - 0x1E));
  }
  if (code == 0x27) return shift ? ')' : '0';
  if (code == 0x2C) return ' ';
  if (code == 0x28) return '\n';
  if (code == 0x2A) return '\b';
  if (code == 0x33) return shift ? ':' : ';';
  if (code == 0x34) return shift ? '"' : '\'';
  if (code == 0x36) return shift ? '<' : ',';
  if (code == 0x37) return shift ? '>' : '.';
  if (code == 0x38) return shift ? '?' : '/';
  if (code == 0x2D) return shift ? '_' : '-';
  return 0;
}

static void appendJournalChar(char ch) {
  if (ch == '\b') {
    if (journalText.length() > 0) journalText.remove(journalText.length() - 1);
  } else if ((ch == '\n' || (ch >= 32 && ch <= 126)) && journalText.length() < kMaxJrnChars) {
    journalText += ch;
  }
  currentPage = PAGE_JOURNAL;
  journalDirty = true;
  einkNeedsUpdate = true;
}

static uint8_t lastKeys[6] = {0};
static void onHidNotify(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  if (len < 8) return;
  g_shiftHeld = (data[0] & 0x22) != 0;
  for (int i = 2; i < 8; i++) {
    uint8_t k = data[i];
    if (k == 0) continue;
    bool wasDown = false;
    for (int j = 0; j < 6; j++) if (lastKeys[j] == k) wasDown = true;
    if (wasDown) continue;

    if (k == 0x29) { // ESC -> Home
      currentPage = PAGE_HOME;
      einkNeedsUpdate = true;
      lcdNeedsUpdate = true;
    } else if (k == 0x50 || k == 0x52) { // Left / Up
      if (currentPage == PAGE_READER && readerPage > 0) {
        readerPage--; bookmarkDirty = true;
      } else if (currentPage == PAGE_HOME) {
        homeCursor = (homeCursor + 4) % 5;
      } else if (currentPage == PAGE_LIBRARY && libCursor > 0) {
        libCursor--;
      }
      einkNeedsUpdate = true;
    } else if (k == 0x4F || k == 0x51) { // Right / Down
      if (currentPage == PAGE_READER && readerPage + 1 < (int)pageOffsets.size()) {
        readerPage++; bookmarkDirty = true;
      } else if (currentPage == PAGE_HOME) {
        homeCursor = (homeCursor + 1) % 5;
      } else if (currentPage == PAGE_LIBRARY && libCursor + 1 < (int)bookList.size()) {
        libCursor++;
      }
      einkNeedsUpdate = true;
    } else {
      char ch = hidToAscii(k, g_shiftHeld);
      if (ch != 0) appendJournalChar(ch);
    }
  }
  memcpy(lastKeys, &data[2], 6);
}

static NimBLEAdvertisedDevice* g_bleTarget = nullptr;
static bool g_doConnect = false;

class BleScanCB : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* dev) override {
    if (dev->isAdvertisingService(NimBLEUUID((uint16_t)0x1812))) {
      NimBLEDevice::getScan()->stop();
      g_bleTarget = dev;
      g_doConnect = true;
    }
  }
};

static void onBleScanDone(NimBLEScanResults) {
  bleScanning = false;
  lcdNeedsUpdate = true;
  Serial.println("[BLE] Scan complete");
}

void startBleScan() {
  static bool inited = false;
  if (!inited) {
    NimBLEDevice::init("DualScreen-Reader");
    inited = true;
  }
  NimBLEScan* scan = NimBLEDevice::getScan();
  if (scan->isScanning()) return;
  scan->setAdvertisedDeviceCallbacks(new BleScanCB());
  scan->setActiveScan(true);
  bleScanning = true;
  // Non-blocking callback overload (NimBLE-Arduino 1.4.x) so touch never freezes!
  scan->start(12, onBleScanDone, false);
  Serial.println("[BLE] Non-blocking scan started (12s)");
  lcdNeedsUpdate = true;
}

void connectBleIfPending() {
  if (!g_doConnect || !g_bleTarget) return;
  g_doConnect = false;
  NimBLEClient* client = NimBLEDevice::createClient();
  if (!client->connect(g_bleTarget)) { bleScanning = false; lcdNeedsUpdate = true; return; }
  NimBLERemoteService* hid = client->getService(NimBLEUUID((uint16_t)0x1812));
  if (!hid) { bleScanning = false; lcdNeedsUpdate = true; return; }
  auto* chars = hid->getCharacteristics(true);
  for (auto* c : *chars) {
    if (c->canNotify() && c->getUUID() == NimBLEUUID((uint16_t)0x2A4D)) {
      c->subscribe(true, onHidNotify);
      bleConnected = true;
      bleScanning = false;
      autoOpenJournal = true;
    }
  }
  lcdNeedsUpdate = true;
  einkNeedsUpdate = true;
}
#endif

// ── USB Serial Typing Fallback (Test Journal without any BLE keyboard!) ──────
static void pollSerialTyping() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == 0x7F || c == '\b') {
      if (journalText.length() > 0) journalText.remove(journalText.length() - 1);
      currentPage = PAGE_JOURNAL;
      journalDirty = true;
      einkNeedsUpdate = true;
    } else if (c == '\n' || (c >= 32 && c <= 126)) {
      if (journalText.length() < kMaxJrnChars) journalText += c;
      currentPage = PAGE_JOURNAL;
      journalDirty = true;
      einkNeedsUpdate = true;
    }
  }
}

// ── Hidden LCD Power Control (keeps FT6336G touch alive when black!) ─────────
void setLcdHidden(bool hide) {
  lcdHidden = hide;
  wakeStep = 0;
  lastCornerHit = -1;
  if (hide) {
    lcd.setBrightness(0);
    lcd.fillScreen(0x0000);
  } else {
    lcd.setBrightness(kBrightPresets[brightIdx]);
    lcdNeedsUpdate = true;
  }
}

void updateBattery() {
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) sum += analogReadMilliVolts(PIN_BAT_ADC);
  batteryVolts = ((sum / 8.0f) * 2.0f) / 1000.0f;
  batteryPct = constrain((int)((batteryVolts - 3.30f) / (4.18f - 3.30f) * 100.0f), 0, 100);
}

#if USE_AD_KEYPAD
KeyCode decodeKey(int adc) {
  if (adc > 3650) return KEY_NONE;
  if (abs(adc - kBtnBlueAdc)   < kBtnTol) return KEY_BLUE;
  if (abs(adc - kBtnGreenAdc)  < kBtnTol) return KEY_GREEN;
  if (abs(adc - kBtnRedAdc)    < kBtnTol) return KEY_RED;
  if (abs(adc - kBtnYellowAdc) < kBtnTol) return KEY_YELLOW;
  return KEY_NONE;
}

int readSmoothedAdc() {
  uint32_t acc = 0;
  for (int i = 0; i < 6; i++) acc += analogRead(PIN_KEY_ADC);
  return (int)(acc / 6);
}
#endif

// ── Wallpaper Background Renderer (Home Page) ────────────────────────────────
static void drawWallpaperBackground() {
  epd.fillScreen(GxEPD_WHITE);
#if ENABLE_MICROSD
  if (wallpaperIdx >= kBuiltinWallpaperCount) {
    int sdIdx = wallpaperIdx - kBuiltinWallpaperCount;
    if (sdIdx >= 0 && sdIdx < (int)wallpaperFiles.size()) {
      if (drawBmpFromSD(wallpaperFiles[sdIdx])) return;
    }
  }
#endif
  int style = wallpaperIdx % kBuiltinWallpaperCount;
  if (style == 1) {
    // Dot Grid
    for (int y = 38; y < 274; y += 16)
      for (int x = 18; x < 390; x += 16)
        epd.drawPixel(x, y, GxEPD_BLACK);
  } else if (style == 2) {
    // Fine Rule
    for (int y = 44; y < 272; y += 22)
      for (int x = 16; x < 384; x += 4)
        epd.drawPixel(x, y, GxEPD_BLACK);
  } else if (style == 3) {
    // Classic Editorial Frame
    epd.drawRect(8, 8, 384, 284, GxEPD_BLACK);
    epd.drawRect(12, 12, 376, 276, GxEPD_BLACK);
  }
}

// ── 4.2" E-Paper Renderer (KOReader simpleui Home, Library, Reader, Journal) ─
void renderEPaper() {
  epd.setRotation(0);
  {
    if (currentPage == PAGE_SCREENSAVER) {
      epd.fillScreen(GxEPD_WHITE);
      epd.setTextColor(GxEPD_BLACK);
      bool drewBmp = false;
#if ENABLE_MICROSD
      if (screensaverIdx >= kBuiltinScreensaverCount) {
        int sdIdx = screensaverIdx - kBuiltinScreensaverCount;
        if (sdIdx >= 0 && sdIdx < (int)screensaverFiles.size()) {
          drewBmp = drawBmpFromSD(screensaverFiles[sdIdx]);
        }
      }
#endif
      if (!drewBmp) {
        int ss = screensaverIdx % kBuiltinScreensaverCount;
        epd.drawRect(16, 16, 368, 268, GxEPD_BLACK);
        epd.drawRect(22, 22, 356, 256, GxEPD_BLACK);

        if (ss == 0) {
          epd.setFont(&::FreeSerifBold12pt7b);
          epd.setCursor(74, 126);
          epd.print("Quiet minds read slowly.");
          epd.setFont(&::FreeSerif9pt7b);
          epd.setCursor(126, 162);
          epd.print("Press any key to wake");
        } else if (ss == 1) {
          epd.setFont(&::FreeSerif9pt7b);
          epd.setCursor(142, 94);
          epd.print("NOW READING");
          epd.drawFastHLine(110, 106, 180, GxEPD_BLACK);
          epd.setFont(&::FreeSerifBold12pt7b);
          epd.setCursor(44, 146);
          epd.print(shortName(readerTitle, 24));
          int totalPg = max(1, (int)pageOffsets.size());
          int barW = ((readerPage + 1) * 240) / totalPg;
          epd.drawRect(80, 178, 240, 10, GxEPD_BLACK);
          epd.fillRect(80, 178, barW, 10, GxEPD_BLACK);
          epd.setFont(&::FreeSerif9pt7b);
          epd.setCursor(144, 214);
          epd.printf("Page %d of %d", readerPage + 1, totalPg);
        } else if (ss == 2) {
          // Minimal open book vector illustration
          epd.drawRect(120, 86, 78, 96, GxEPD_BLACK);
          epd.drawRect(198, 86, 78, 96, GxEPD_BLACK);
          for (int l = 0; l < 5; l++) {
            epd.drawFastHLine(134, 108 + l * 14, 50, GxEPD_BLACK);
            epd.drawFastHLine(212, 108 + l * 14, 50, GxEPD_BLACK);
          }
          epd.setFont(&::FreeSerifBold12pt7b);
          epd.setCursor(142, 224);
          epd.print("SLEEPING");
        } else {
          epd.setFont(&::FreeSerifBold12pt7b);
          epd.setCursor(102, 118);
          epd.print("DualScreen Reader");
          epd.setFont(&::FreeSerif9pt7b);
          epd.setCursor(116, 152);
          epd.printf("SD: %s  |  Bat %d%%", sdMounted ? "Ready" : "None", batteryPct);
          epd.setCursor(124, 182);
          epd.print("Press any key to resume");
        }
      }

    } else if (currentPage == PAGE_HOME) {
      drawWallpaperBackground();
      epd.setTextColor(GxEPD_BLACK);

      // KOReader simpleui style top bar
      epd.fillRect(20, 16, 360, 24, GxEPD_WHITE);
      epd.setFont(&::FreeSerifBold9pt7b);
      epd.setCursor(22, 34);
      epd.print("DualScreen");
      epd.setFont(&::FreeSerif9pt7b);
      epd.setCursor(218, 34);
      epd.printf("SD:%s  %s  %d%%", sdMounted ? "OK" : "--", bleConnected ? "BT" : "  ", batteryPct);
      epd.drawFastHLine(20, 42, 360, GxEPD_BLACK);

      // Hero "Continue Reading" card (simpleui top card)
      bool heroSel = (homeCursor == 0);
      if (heroSel) {
        epd.fillRect(20, 56, 360, 68, GxEPD_BLACK);
        epd.setTextColor(GxEPD_WHITE);
      } else {
        epd.fillRect(20, 56, 360, 68, GxEPD_WHITE);
        epd.drawRect(20, 56, 360, 68, GxEPD_BLACK);
        epd.setTextColor(GxEPD_BLACK);
      }
      epd.setFont(&::FreeSerif9pt7b);
      epd.setCursor(34, 76);
      epd.printf("CONTINUE  |  %s", readerFormat.c_str());
      epd.setFont(&::FreeSerifBold12pt7b);
      epd.setCursor(34, 100);
      epd.print(shortName(readerTitle, 24));
      int totalPg = max(1, (int)pageOffsets.size());
      int pw = ((readerPage + 1) * 332) / totalPg;
      uint16_t fg = heroSel ? GxEPD_WHITE : GxEPD_BLACK;
      epd.drawRect(34, 110, 332, 6, fg);
      epd.fillRect(34, 110, pw, 6, fg);

      // 2x2 simpleui tile grid
      const char* tTitle[4] = { "Library", "Journal", "Screensaver", "Wallpaper" };
      char tSub0[28];
      snprintf(tSub0, sizeof(tSub0), "%d book(s) on SD", (int)bookList.size());
      String sub3 = getWallpaperLabel();
      const char* tSub[4] = {
        sdMounted ? tSub0 : "Insert FAT32 SD",
        "Auto-saves entry",
        "Sleep & preview",
        sub3.c_str()
      };
      for (int i = 0; i < 4; i++) {
        int col = i % 2;
        int row = i / 2;
        int tx = 20 + col * 186;
        int ty = 138 + row * 62;
        bool sel = (homeCursor == i + 1);
        if (sel) {
          epd.fillRect(tx, ty, 174, 52, GxEPD_BLACK);
          epd.setTextColor(GxEPD_WHITE);
        } else {
          epd.fillRect(tx, ty, 174, 52, GxEPD_WHITE);
          epd.drawRect(tx, ty, 174, 52, GxEPD_BLACK);
          epd.setTextColor(GxEPD_BLACK);
        }
        epd.setFont(&::FreeSerifBold9pt7b);
        epd.setCursor(tx + 12, ty + 23);
        epd.print(tTitle[i]);
        epd.setFont(&::FreeSerif9pt7b);
        epd.setCursor(tx + 12, ty + 42);
        epd.print(tSub[i]);
      }

      // Quiet footer bar
      epd.fillRect(20, 268, 360, 20, GxEPD_WHITE);
      epd.drawFastHLine(20, 268, 360, GxEPD_BLACK);
      epd.setTextColor(GxEPD_BLACK);
      epd.setFont(&::FreeSerif9pt7b);
      epd.setCursor(22, 285);
      epd.print(USE_AD_KEYPAD ? "B/G:Move  R:Open  Y:Home  Hold R:Set" : "Tap 4 corners on LCD for Settings");

    } else if (currentPage == PAGE_LIBRARY) {
      epd.fillScreen(GxEPD_WHITE);
      epd.setTextColor(GxEPD_BLACK);
      epd.setFont(&::FreeSerifBold12pt7b);
      epd.setCursor(22, 34);
      epd.print("LIBRARY");
      epd.setFont(&::FreeSerif9pt7b);
      epd.setCursor(286, 34);
      epd.printf("%d items", (int)bookList.size());
      epd.drawFastHLine(20, 44, 360, GxEPD_BLACK);

      if (bookList.empty()) {
        epd.setFont(&::FreeSerifBold9pt7b);
        epd.setCursor(28, 96);
        epd.print(sdMounted ? "No books found in /books/" : "MicroSD card not detected");
        epd.setFont(&::FreeSerif9pt7b);
        epd.setCursor(28, 128);
        epd.print("Copy .epub, .txt, or .pdf files into:");
        epd.setCursor(28, 152);
        epd.print("  /books/ on a FAT32 MicroSD card");
        epd.setCursor(28, 196);
        epd.print("Press RED to open the built-in sample.");
      } else {
        int start = (libCursor / 6) * 6;
        for (int i = 0; i < 6 && (start + i) < (int)bookList.size(); i++) {
          int idx = start + i;
          int y = 56 + i * 34;
          bool sel = (idx == libCursor);
          if (sel) {
            epd.fillRect(20, y, 360, 29, GxEPD_BLACK);
            epd.setTextColor(GxEPD_WHITE);
          } else {
            epd.drawRect(20, y, 360, 29, GxEPD_BLACK);
            epd.setTextColor(GxEPD_BLACK);
          }
          epd.setFont(&::FreeSerif9pt7b);
          epd.setCursor(28, y + 19);
          epd.print(shortName(bookList[idx].name, 26));
          epd.setCursor(326, y + 19);
          epd.print(bookList[idx].ext);
        }
      }

      epd.setTextColor(GxEPD_BLACK);
      epd.drawFastHLine(20, 268, 360, GxEPD_BLACK);
      epd.setCursor(22, 285);
      epd.print("B/G: Select  |  R: Read  |  Y: Home");

    } else if (currentPage == PAGE_READER) {
      epd.fillScreen(GxEPD_WHITE);
      epd.setTextColor(GxEPD_BLACK);
      epd.setFont(&::FreeSerifBold9pt7b);
      epd.setCursor(22, 30);
      epd.print(shortName(readerTitle, 28));
      epd.setFont(&::FreeSerif9pt7b);
      epd.setCursor(326, 30);
      epd.print(readerFormat);
      epd.drawFastHLine(20, 38, 360, GxEPD_BLACK);

      if (bookBuf && !pageOffsets.empty()) {
        size_t pos = pageOffsets[readerPage];
        int lines = 0;
        while (pos < bookLen && lines < kLinesPerPage) {
          size_t lineStart = pos;
          int col = 0;
          size_t lastSpace = (size_t)-1;
          while (pos < bookLen && col < kCharsPerLine) {
            char c = bookBuf[pos];
            if (c == '\n') { pos++; break; }
            if (c == ' ') lastSpace = pos;
            col++;
            pos++;
          }
          size_t lineEnd = pos;
          if (pos < bookLen && col >= kCharsPerLine && bookBuf[pos] != '\n' && bookBuf[pos] != ' ' && lastSpace != (size_t)-1 && lastSpace > lineStart) {
            lineEnd = lastSpace;
            pos = lastSpace + 1;
          } else if (lineEnd > lineStart && bookBuf[lineEnd - 1] == '\n') {
            lineEnd--;
          }
          char lineStr[64];
          size_t len = min((size_t)60, lineEnd - lineStart);
          memcpy(lineStr, bookBuf + lineStart, len);
          lineStr[len] = '\0';
          epd.setCursor(22, 68 + lines * 26);
          epd.print(lineStr);
          lines++;
        }
      }

      int totalPg = max(1, (int)pageOffsets.size());
      epd.drawFastHLine(20, 266, 360, GxEPD_BLACK);
      epd.setCursor(22, 285);
      epd.printf("Page %d of %d", readerPage + 1, totalPg);
      int pct = ((readerPage + 1) * 100) / totalPg;
      epd.setCursor(290, 285);
      epd.printf("%3d%% | %d%%", pct, batteryPct);

    } else {
      // Journal App
      epd.fillScreen(GxEPD_WHITE);
      epd.setTextColor(GxEPD_BLACK);
      epd.setFont(&::FreeSerifBold12pt7b);
      epd.setCursor(22, 34);
      epd.print("JOURNAL");
      epd.setFont(&::FreeSerif9pt7b);
      epd.setCursor(256, 34);
      epd.print(sdMounted ? "SD AUTO-SAVE" : "FLASH SAVE");
      epd.drawFastHLine(20, 44, 360, GxEPD_BLACK);

      // Show latest 6 lines of journal text with neat notebook rules
      std::vector<String> lines;
      String cur;
      for (size_t i = 0; i < journalText.length(); i++) {
        char c = journalText[i];
        if (c == '\n' || cur.length() >= 36) {
          lines.push_back(cur);
          cur = "";
          if (c == '\n') continue;
        }
        cur += c;
      }
      lines.push_back(cur);

      int startRow = max(0, (int)lines.size() - 6);
      epd.setFont(&::FreeSerif9pt7b);
      for (int row = 0; row < 6; row++) {
        int lineY = 78 + row * 30;
        epd.drawFastHLine(22, lineY + 8, 356, GxEPD_BLACK);
        int idx = startRow + row;
        if (idx < (int)lines.size()) {
          epd.setCursor(24, lineY);
          epd.print(lines[idx]);
        }
      }

      epd.drawFastHLine(20, 266, 360, GxEPD_BLACK);
      epd.setCursor(22, 285);
      epd.printf("%s | %d ch", bleConnected ? "BLE Ready" : "USB/BLE Wait", (int)journalText.length());
      epd.setCursor(326, 285);
      epd.printf("%3d%%", batteryPct);
    }
  }

  pushCanvasToEPaper();
  einkNeedsUpdate = false;
}

// ── Hidden 2.8" LCD: SETTINGS + TOUCH NAV (Warm Paper E-Ink Aesthetic) ───────
void renderLcdSettings() {
  if (lcdHidden) return;
  lcd.fillScreen(PAPER_BG);
  lcd.setTextColor(PAPER_INK, PAPER_BG);

  lcd.setFont(&fonts::FreeSerifBold9pt7b);
  lcd.setTextDatum(top_center);
  lcd.drawString("SETTINGS", 120, 6);
  lcd.drawFastHLine(20, 24, 200, PAPER_INK);

  auto drawRow = [](int y, const char* label, const char* val) {
    lcd.fillRoundRect(14, y, 212, 30, 4, PAPER_ALT);
    lcd.drawRoundRect(14, y, 212, 30, 4, PAPER_INK);
    lcd.setTextColor(PAPER_INK, PAPER_ALT);
    lcd.setTextDatum(middle_left);
    lcd.setFont(&fonts::FreeSerif9pt7b);
    lcd.drawString(label, 22, y + 15);
    lcd.setTextDatum(middle_right);
    lcd.setFont(&fonts::Font2);
    lcd.drawString(val, 218, y + 15);
  };

  drawRow(30, "Bluetooth",
    ENABLE_BLE_KEYBOARD ? (bleConnected ? "PAIRED" : (bleScanning ? "SCAN..." : "SCAN")) : "OFF");

  String wp = getWallpaperLabel();
  drawRow(65, "Wallpaper", wp.c_str());

  String ss = getScreensaverLabel();
  drawRow(100, "Screensaver", ss.c_str());

  drawRow(135, "Brightness", kBrightNames[brightIdx]);

  drawRow(170, "E-Ink IC", kEpdDriverNames[epdDriverMode]);

  // Compact touch navigation bar (< | OK | > | HOME) — works with ZERO keypad wires!
  const char* navLbl[4] = { "<", "OK", ">", "HOME" };
  lcd.setFont(&fonts::Font2);
  lcd.setTextDatum(middle_center);
  for (int i = 0; i < 4; i++) {
    int bx = 14 + i * 54;
    lcd.fillRoundRect(bx, 208, 50, 34, 4, PAPER_ALT);
    lcd.drawRoundRect(bx, 208, 50, 34, 4, PAPER_INK);
    lcd.setTextColor(PAPER_INK, PAPER_ALT);
    lcd.drawString(navLbl[i], bx + 25, 225);
  }

  // Honest compact status strip (shows live touch cal mode & last tap coords)
  lcd.setTextColor(PAPER_MUTE, PAPER_BG);
  lcd.setFont(&fonts::Font0);
  char statusBuf[44];
  String calStr = getCalLabel();
  snprintf(statusBuf, sizeof(statusBuf), "SD:%s %d%% C:%s T:%u,%u",
           sdMounted ? "OK" : "--", batteryPct, calStr.c_str(), lastTx, lastTy);
  lcd.drawString(statusBuf, 120, 254);

  // Bottom 3 controls: BOOKS | SYNC | OFF
  lcd.setFont(&fonts::Font2);
  lcd.fillRoundRect(14, 266, 66, 42, 4, PAPER_ALT);
  lcd.drawRoundRect(14, 266, 66, 42, 4, PAPER_INK);
  lcd.setTextColor(PAPER_INK, PAPER_ALT);
  lcd.drawString("BOOKS", 47, 287);

  lcd.fillRoundRect(87, 266, 66, 42, 4, PAPER_ALT);
  lcd.drawRoundRect(87, 266, 66, 42, 4, PAPER_INK);
  lcd.drawString("SYNC", 120, 287);

  lcd.fillRoundRect(160, 266, 66, 42, 4, PAPER_INK);
  lcd.setTextColor(PAPER_BG, PAPER_INK);
  lcd.drawString("OFF", 193, 287);

  lcdNeedsUpdate = false;
}

// ── Secret 4-Corner Wake Detector (TL -> TR -> BR -> BL within 6s) ───────────
int cornerFromTouch(uint16_t x, uint16_t y) {
  const uint16_t pad = 105;
  if (x < pad && y < pad) return 0;
  if (x > 240 - pad && y < pad) return 1;
  if (x > 240 - pad && y > 320 - pad) return 2;
  if (x < pad && y > 320 - pad) return 3;
  return -1;
}

void checkSecretWake(uint16_t tx, uint16_t ty, uint32_t now) {
  if (now - lastTouchAt < 180) return;
  lastTouchAt = now;
  int corner = cornerFromTouch(tx, ty);
  if (corner < 0 || corner == lastCornerHit) return;
  lastCornerHit = corner;
  if (now - wakeStartedAt > 6000) wakeStep = 0;
  if (corner == wakeStep) {
    if (wakeStep == 0) wakeStartedAt = now;
    wakeStep++;
    if (wakeStep >= 4) setLcdHidden(false);
  } else {
    wakeStep = (corner == 0) ? 1 : 0;
    if (wakeStep == 1) wakeStartedAt = now;
  }
}

// Shared navigation handler (works from BOTH 2.8" touch nav bar AND 4-Key AD keypad)
void handleNavAction(KeyCode key) {
  if (currentPage == PAGE_SCREENSAVER) {
    currentPage = PAGE_HOME;
    einkNeedsUpdate = true;
    if (!lcdHidden) lcdNeedsUpdate = true;
    return;
  }

  if (key == KEY_YELLOW) {
    currentPage = PAGE_HOME;
  } else if (currentPage == PAGE_HOME) {
    if (key == KEY_BLUE) homeCursor = (homeCursor + 4) % 5;
    else if (key == KEY_GREEN) homeCursor = (homeCursor + 1) % 5;
    else if (key == KEY_RED) {
      if (homeCursor == 0) currentPage = PAGE_READER;
      else if (homeCursor == 1) currentPage = PAGE_LIBRARY;
      else if (homeCursor == 2) currentPage = PAGE_JOURNAL;
      else if (homeCursor == 3) currentPage = PAGE_SCREENSAVER;
      else if (homeCursor == 4) {
        wallpaperIdx = (wallpaperIdx + 1) % totalWallpapers();
        prefs.putInt("wp_idx", wallpaperIdx);
      }
    }
  } else if (currentPage == PAGE_LIBRARY) {
    if (key == KEY_BLUE && libCursor > 0) libCursor--;
    else if (key == KEY_GREEN && libCursor + 1 < (int)bookList.size()) libCursor++;
    else if (key == KEY_RED) {
      openBookByIndex(bookList.empty() ? -1 : libCursor);
      currentPage = PAGE_READER;
    }
  } else if (currentPage == PAGE_READER) {
    if (key == KEY_BLUE && readerPage > 0) {
      readerPage--;
      saveBookmark();
    } else if (key == KEY_GREEN && readerPage + 1 < (int)pageOffsets.size()) {
      readerPage++;
      saveBookmark();
    } else if (key == KEY_RED) {
      currentPage = PAGE_LIBRARY;
    }
  } else if (currentPage == PAGE_JOURNAL) {
    if (key == KEY_RED) currentPage = PAGE_HOME;
  }

  einkNeedsUpdate = true;
  if (!lcdHidden) lcdNeedsUpdate = true;
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
#if USE_AD_KEYPAD
  analogSetPinAttenuation(PIN_KEY_ADC, ADC_11db);
  pinMode(PIN_KEY_ADC, INPUT);
#endif

  prefs.begin("dualscreen", false);
  wallpaperIdx   = prefs.getInt("wp_idx", 0);
  screensaverIdx = prefs.getInt("ss_idx", 0);
  brightIdx      = constrain(prefs.getInt("bright", 1), 0, 2);
  keypadEnabled  = prefs.getBool("kp_en", false);
  epdDriverMode  = constrain(prefs.getInt("epd_drv", 0), 0, 3);
  calSwap        = prefs.getBool("t_swap", false);
  calFlipX       = prefs.getBool("t_flx", false);
  calFlipY       = prefs.getBool("t_fly", false);
  pinMode(0, INPUT_PULLUP);  // Onboard BOOT button skips/re-runs touch test

  String savedJrn = prefs.getString("journal", "");
  if (savedJrn.length() > 0) journalText = savedJrn;

  // Explicitly release ES3C28P FT6336G touch controller from reset (GPIO18)
  pinMode(18, OUTPUT);
  digitalWrite(18, LOW);
  delay(15);
  digitalWrite(18, HIGH);
  delay(200);

  // Immediately run the 3-tap touch orientation test on power-on!
  lcd.init();
  lcd.setRotation(0);
  setLcdHidden(false);
  lcdNeedsUpdate = false;
  touchTestStep = 0;
  renderTouchTest();
  Serial.println("[BOOT] 2.8in LCD & FT6336G Touch ready -> 3-tap orientation test active");

  updateBattery();

#if ENABLE_MICROSD
  initMicroSD();
  loadJournalFromSD();
  int lastBook = prefs.getInt("last_book", 0);
  if (!bookList.empty()) openBookByIndex(constrain(lastBook, 0, (int)bookList.size() - 1));
  else loadSampleBook();
#else
  loadSampleBook();
#endif

  if (wallpaperIdx >= totalWallpapers())     wallpaperIdx = 0;
  if (screensaverIdx >= totalScreensavers()) screensaverIdx = 0;

  Serial.println("[BOOT] Initializing 4.2in E-Paper SPI...");
  pinMode(EPD_CS, OUTPUT);
  digitalWrite(EPD_CS, HIGH);
  epdSPI.begin(EPD_SCK, -1, EPD_MOSI, EPD_CS);
  Serial.println("[BOOT] Rendering first E-Paper frame...");
  uint32_t t0 = millis();
  renderEPaper();
  Serial.printf("[BOOT] E-Paper first push finished in %lu ms\n", (unsigned long)(millis() - t0));

  Serial.println("[DualScreen Rev 6] Ready! Tap Bluetooth row to scan BLE, or type here over USB-C for Journal.");
}

void loop() {
  uint32_t now = millis();

  pollSerialTyping();

#if ENABLE_BLE_KEYBOARD
  connectBleIfPending();
#endif

  if (autoOpenJournal) {
    autoOpenJournal = false;
    currentPage = PAGE_JOURNAL;
    einkNeedsUpdate = true;
    if (!lcdHidden) lcdNeedsUpdate = true;
  }

#if USE_AD_KEYPAD
  if (keypadEnabled) {
    static KeyCode rawCand = KEY_NONE;
    static KeyCode activeKey = KEY_NONE;
    static uint32_t candSince = 0;
    static uint32_t downAt = 0;
    static bool longFired = false;

    liveAdcValue = readSmoothedAdc();
    KeyCode k = decodeKey(liveAdcValue);
    if (k != rawCand) {
      rawCand = k;
      candSince = now;
    } else if ((now - candSince) > 45) {
      if (k != KEY_NONE && activeKey == KEY_NONE) {
        activeKey = k;
        downAt = now;
        longFired = false;
      } else if (k == KEY_RED && activeKey == KEY_RED && !longFired && (now - downAt) > 1200) {
        longFired = true;
        setLcdHidden(!lcdHidden);
      } else if (k == KEY_NONE && activeKey != KEY_NONE) {
        if (!longFired) handleNavAction(activeKey);
        activeKey = KEY_NONE;
      }
    }
  }
#endif

  // Finish "TOUCH READY!" splash after 1.2s and open Settings screen
  if (touchTestStep == 3 && (now - calDoneAt > 1200)) {
    touchTestStep = -1;
    lcdNeedsUpdate = true;
  }

  // Physical BOOT button (GPIO0): skip test during boot check, or re-run anytime!
  if (now > 1500) {
    bool bootLevel = digitalRead(0);
    if (!bootLevel && lastBootBtn && (now - lastBootAt > 300)) {
      lastBootAt = now;
      if (touchTestStep >= 0) {
        touchTestStep = -1;
        lcdNeedsUpdate = true;
        Serial.println("[CAL] Skipped -> using saved orientation");
      } else {
        setLcdHidden(false);
        touchTestStep = 0;
        touchHeld = false;
        renderTouchTest();
        Serial.println("[CAL] Restarted 3-tap touch orientation test");
      }
    }
    lastBootBtn = bootLevel;
  }

  // Touch handling: poll FT6336G at ~100Hz (every 10ms) for clean, zero-drop response
  if (now - lastTouchPoll >= 10) {
    lastTouchPoll = now;
    uint16_t rawX = 0, rawY = 0;
    bool down = lcd.getTouch(&rawX, &rawY);
    if (!down) {
      touchHeld = false;
    } else if (touchTestStep >= 0 && touchTestStep < 3) {
      if (!touchHeld && (now - lastTouchAt > 250)) {
        touchHeld = true;
        lastTouchAt = now;
        calRawX[touchTestStep] = rawX;
        calRawY[touchTestStep] = rawY;
        Serial.printf("[CAL] Step %d/3 raw=(%u,%u)\n", touchTestStep + 1, rawX, rawY);
        touchTestStep++;
        if (touchTestStep == 3) {
          int dxH = (int)calRawX[1] - (int)calRawX[0];
          int dyH = (int)calRawY[1] - (int)calRawY[0];
          int dxV = (int)calRawX[2] - (int)calRawX[0];
          int dyV = (int)calRawY[2] - (int)calRawY[0];
          calSwap  = (abs(dyH) > abs(dxH));
          int hx   = calSwap ? dyH : dxH;
          int vy   = calSwap ? dxV : dyV;
          calFlipX = (hx < 0);
          calFlipY = (vy < 0);
          prefs.putBool("t_swap", calSwap);
          prefs.putBool("t_flx", calFlipX);
          prefs.putBool("t_fly", calFlipY);
          calDoneAt = now;
          Serial.printf("[CAL] Solved! swap=%d flipX=%d flipY=%d (dH=%d,%d dV=%d,%d)\n",
                        calSwap ? 1 : 0, calFlipX ? 1 : 0, calFlipY ? 1 : 0, dxH, dyH, dxV, dyV);
        }
        renderTouchTest();
      }
    } else if (touchTestStep < 0) {
      uint16_t tx = 0, ty = 0;
      mapTouch(rawX, rawY, tx, ty);
      lastTx = tx;
      lastTy = ty;

      if (lcdHidden) {
        Serial.printf("[TOUCH-HIDDEN] raw=(%u,%u) mapped=(%u,%u) step=%d\n", rawX, rawY, tx, ty, wakeStep);
        checkSecretWake(tx, ty, now);
      } else if (now - lastTouchAt > 140) {
        Serial.printf("[TOUCH] raw=(%u,%u) mapped=(%u,%u) cal=%s\n", rawX, rawY, tx, ty, getCalLabel().c_str());
        lcd.fillCircle(tx, ty, 5, 0xF800);  // Bright red dot shows exact mapped touch
        lastTouchAt = now;
        if (ty >= 30 && ty <= 60) {
#if ENABLE_BLE_KEYBOARD
          startBleScan();
#endif
        } else if (ty >= 65 && ty <= 95) {
          wallpaperIdx = (wallpaperIdx + 1) % totalWallpapers();
          prefs.putInt("wp_idx", wallpaperIdx);
          currentPage = PAGE_HOME;
          einkNeedsUpdate = true;
          lcdNeedsUpdate = true;
        } else if (ty >= 100 && ty <= 130) {
          screensaverIdx = (screensaverIdx + 1) % totalScreensavers();
          prefs.putInt("ss_idx", screensaverIdx);
          currentPage = PAGE_SCREENSAVER;
          einkNeedsUpdate = true;
          lcdNeedsUpdate = true;
        } else if (ty >= 135 && ty <= 165) {
          brightIdx = (brightIdx + 1) % 3;
          prefs.putInt("bright", brightIdx);
          lcd.setBrightness(kBrightPresets[brightIdx]);
          lcdNeedsUpdate = true;
        } else if (ty >= 170 && ty <= 200) {
          epdDriverMode = (epdDriverMode + 1) % 4;
          prefs.putInt("epd_drv", epdDriverMode);
          Serial.printf("[EPD] Switched driver -> %s\n", kEpdDriverNames[epdDriverMode]);
          einkNeedsUpdate = true;
          lcdNeedsUpdate = true;
        } else if (ty >= 208 && ty <= 242) {
          // Touch Navigation Bar: < | OK | > | HOME
          if (tx < 66)       handleNavAction(KEY_BLUE);
          else if (tx < 120) handleNavAction(KEY_RED);
          else if (tx < 174) handleNavAction(KEY_GREEN);
          else               handleNavAction(KEY_YELLOW);
        } else if (ty >= 266 && ty <= 308) {
          if (tx < 80) {
            currentPage = PAGE_LIBRARY;
            einkNeedsUpdate = true;
          } else if (tx < 156) {
            einkNeedsUpdate = true;
          } else {
            setLcdHidden(true);
          }
        }
      }
    }
  }

  if (bookmarkDirty) {
    bookmarkDirty = false;
    saveBookmark();
  }

  // Persist Journal safely to MicroSD + NVS flash (at most once every 2s)
  if (journalDirty && (now - lastJournalSave > 2000)) {
    journalDirty = false;
    lastJournalSave = now;
    prefs.putString("journal", journalText);
#if ENABLE_MICROSD
    saveJournalToSD();
#endif
  }

  if (now - lastBatTick > 10000) {
    lastBatTick = now;
    updateBattery();
    if (!lcdHidden) lcdNeedsUpdate = true;
  }
  if (!lcdHidden && lcdNeedsUpdate && touchTestStep < 0) renderLcdSettings();
  if (einkNeedsUpdate) {
    if (!lcdHidden && touchTestStep < 0) {
      lcd.fillRect(10, 246, 220, 14, PAPER_BG);
      lcd.setTextColor(PAPER_INK, PAPER_BG);
      lcd.setFont(&fonts::Font0);
      lcd.setTextDatum(middle_center);
      lcd.drawString("Updating E-Ink...", 120, 254);
    }
    uint32_t t0 = millis();
    renderEPaper();
    Serial.printf("[EPD] Render finished in %lu ms\n", (unsigned long)(millis() - t0));
    if (!lcdHidden && touchTestStep < 0) lcdNeedsUpdate = true;
  }
}
