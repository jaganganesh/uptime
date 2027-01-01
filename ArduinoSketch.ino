// ============================================================================
// Arduino Uno 0.96" SSD1306 OLED Dashboard & GitHub/GitLab Heatmap (C64 Font)
// Target: Arduino Uno + WiFi R3 (ATmega328P)
// Wiring: OLED SDA->A4, SCK->A5 | BTN_NEXT->D2, BTN_PREV->D3 (to GND)
// DIP Switches: 3,4 ON to flash Uno | 1,2 ON for normal ESP8266 <-> Uno run
// ============================================================================
#include <Arduino.h>
#include <Wire.h>
#include <avr/pgmspace.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// 1. PINS, TIMERS & CONSTANTS
// ============================================================================
static const uint8_t PIN_BTN_NEXT = 2; // D2: Wake / Next screen / Long=SYNC
static const uint8_t PIN_BTN_PREV = 3; // D3: Wake / Prev screen / Long=SYNC
static const uint32_t UART_BAUD = 9600UL;
static const uint32_t SLEEP_MS = 20000UL; // 20s OLED burn-in auto-sleep
static const uint32_t DEBOUNCE_MS = 35UL;
static const uint32_t LONG_PRESS_MS = 1800UL;
static const uint32_t REDRAW_MIN_MS = 250UL;
static const uint32_t SYNC_BANNER_MS = 3500UL;
static const uint16_t GRID_DAYS = 147;                 // 21 weeks x 7 days
static const uint8_t GRID_BYTES = (GRID_DAYS + 1) / 2; // 74B (2 days/byte)

// ============================================================================
// 2. PROGMEM ASSETS: C64 8x8 BITMAP FONT & 5x5 HEATMAP CELL PATTERNS
// ============================================================================
static const uint8_t C64_FONT[64][8] PROGMEM = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, // 32 ' '
    {0x18, 0x18, 0x18, 0x18, 0x18, 0x00, 0x18, 0x00}, // 33 '!'
    {0x66, 0x66, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00}, // 34 '"'
    {0x66, 0x66, 0xFF, 0x66, 0xFF, 0x66, 0x66, 0x00}, // 35 '#'
    {0x18, 0x3E, 0x60, 0x3C, 0x06, 0x7C, 0x18, 0x00}, // 36 '$'
    {0x62, 0x66, 0x0C, 0x18, 0x30, 0x66, 0x46, 0x00}, // 37 '%'
    {0x3C, 0x66, 0x3C, 0x38, 0x67, 0x66, 0x3F, 0x00}, // 38 '&'
    {0x18, 0x18, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00}, // 39 '''
    {0x0C, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00}, // 40 '('
    {0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0x00}, // 41 ')'
    {0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00}, // 42 '*'
    {0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00}, // 43 '+'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x30}, // 44 ','
    {0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00}, // 45 '-'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00}, // 46 '.'
    {0x00, 0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x00}, // 47 '/'
    {0x3C, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x3C, 0x00}, // 48 '0'
    {0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x7E, 0x00}, // 49 '1'
    {0x3C, 0x66, 0x06, 0x1C, 0x30, 0x60, 0x7E, 0x00}, // 50 '2'
    {0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0x00}, // 51 '3'
    {0x0C, 0x1C, 0x3C, 0x6C, 0x7E, 0x0C, 0x0C, 0x00}, // 52 '4'
    {0x7E, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0x00}, // 53 '5'
    {0x3C, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x3C, 0x00}, // 54 '6'
    {0x7E, 0x66, 0x0C, 0x18, 0x18, 0x18, 0x18, 0x00}, // 55 '7'
    {0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x3C, 0x00}, // 56 '8'
    {0x3C, 0x66, 0x66, 0x3E, 0x06, 0x0C, 0x38, 0x00}, // 57 '9'
    {0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00}, // 58 ':'
    {0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x30, 0x00}, // 59 ';'
    {0x0E, 0x18, 0x30, 0x60, 0x30, 0x18, 0x0E, 0x00}, // 60 '<'
    {0x00, 0x00, 0x7E, 0x00, 0x7E, 0x00, 0x00, 0x00}, // 61 '='
    {0x70, 0x18, 0x0C, 0x06, 0x0C, 0x18, 0x70, 0x00}, // 62 '>'
    {0x3C, 0x66, 0x06, 0x1C, 0x18, 0x00, 0x18, 0x00}, // 63 '?'
    {0x3C, 0x66, 0x6E, 0x6E, 0x60, 0x62, 0x3C, 0x00}, // 64 '@'
    {0x18, 0x3C, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x00}, // 65 'A'
    {0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x7C, 0x00}, // 66 'B'
    {0x3C, 0x66, 0x60, 0x60, 0x60, 0x66, 0x3C, 0x00}, // 67 'C'
    {0x78, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0x78, 0x00}, // 68 'D'
    {0x7E, 0x60, 0x60, 0x78, 0x60, 0x60, 0x7E, 0x00}, // 69 'E'
    {0x7E, 0x60, 0x60, 0x78, 0x60, 0x60, 0x60, 0x00}, // 70 'F'
    {0x3C, 0x66, 0x60, 0x6E, 0x66, 0x66, 0x3E, 0x00}, // 71 'G'
    {0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x00}, // 72 'H'
    {0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00}, // 73 'I'
    {0x1E, 0x0C, 0x0C, 0x0C, 0x6C, 0x6C, 0x38, 0x00}, // 74 'J'
    {0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x00}, // 75 'K'
    {0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7E, 0x00}, // 76 'L'
    {0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x00}, // 77 'M'
    {0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x00}, // 78 'N'
    {0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00}, // 79 'O'
    {0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0x00}, // 80 'P'
    {0x3C, 0x66, 0x66, 0x66, 0x6A, 0x6C, 0x36, 0x00}, // 81 'Q'
    {0x7C, 0x66, 0x66, 0x7C, 0x6C, 0x66, 0x66, 0x00}, // 82 'R'
    {0x3C, 0x66, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0x00}, // 83 'S'
    {0x7E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00}, // 84 'T'
    {0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00}, // 85 'U'
    {0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x00}, // 86 'V'
    {0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00}, // 87 'W'
    {0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x00}, // 88 'X'
    {0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x00}, // 89 'Y'
    {0x7E, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7E, 0x00}, // 90 'Z'
    {0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3C, 0x00}, // 91 '['
    {0x00, 0x60, 0x30, 0x18, 0x0C, 0x06, 0x03, 0x00}, // 92 '\'
    {0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0x00}, // 93 ']'
    {0x18, 0x3C, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00}, // 94 '^'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF}  // 95 '_'
};

// 5x5 cell column bitmasks (bit 0 = top row, bit 4 = bottom row) for levels 0..4
static const uint8_t CELL_PATTERNS[5][5] PROGMEM = {
    {0x00, 0x00, 0x04, 0x00, 0x00}, // 0: Center dot
    {0x1F, 0x11, 0x11, 0x11, 0x1F}, // 1: Hollow outline
    {0x15, 0x0A, 0x15, 0x0A, 0x15}, // 2: Checkerboard dither
    {0x0E, 0x1F, 0x1F, 0x1F, 0x0E}, // 3: Rounded solid
    {0x1F, 0x1F, 0x1F, 0x1F, 0x1F}  // 4: Full solid 5x5 block
};

// ============================================================================
// 3. RUNTIME STATE (FIXED BUFFERS — ZERO HEAP ALLOCATION)
// ============================================================================
static uint8_t g_oledAddr = 0x3C;
static uint8_t g_pageBuf[128];

static char g_date[12] = "----/--/--";
static char g_uptime[16] = "0D 00:00:00";
static int16_t g_rssi = 0;
static uint16_t g_heapKb = 0;
static uint16_t g_ghStreak = 0;
static uint16_t g_glStreak = 0;
static char g_ghStatus[8] = "BOOT";
static char g_glStatus[8] = "BOOT";
static uint16_t g_ghToday = 0;
static uint16_t g_glToday = 0;

static uint8_t g_ghGrid[GRID_BYTES];
static uint8_t g_glGrid[GRID_BYTES];
static bool g_hasData = false;

static char g_rxBuf[80];
static uint8_t g_rxPos = 0;
static bool g_rxOverflow = false;

static uint8_t g_screen = 0; // 0=Dashboard, 1=GitHub, 2=GitLab
static bool g_awake = true;
static bool g_dirty = true;
static uint32_t g_wakeMs = 0;
static uint32_t g_lastDrawMs = 0;
static bool g_syncBannerActive = false;
static uint32_t g_syncBannerMs = 0;

struct ButtonState
{
    uint8_t pin;
    bool pressed;
    bool lastRaw;
    uint32_t lastEdgeMs;
    uint32_t pressStartMs;
    bool longFired;
};

static ButtonState g_btnNext = {PIN_BTN_NEXT, false, false, 0, 0, false};
static ButtonState g_btnPrev = {PIN_BTN_PREV, false, false, 0, 0, false};

// ============================================================================
// 4. COMPACT HELPERS (NIBBLE-PACKED HEATMAP & SAFE UNSIGNED PARSER)
// ============================================================================
static inline void gridSet(uint8_t *grid, uint16_t idx, uint8_t level)
{
    if (idx >= GRID_DAYS)
        return;
    uint8_t byteIdx = (uint8_t)(idx >> 1);
    if (idx & 1U)
    {
        grid[byteIdx] = (uint8_t)((grid[byteIdx] & 0x0FU) | ((level & 0x0FU) << 4));
    }
    else
    {
        grid[byteIdx] = (uint8_t)((grid[byteIdx] & 0xF0U) | (level & 0x0FU));
    }
}

static inline uint8_t gridGet(const uint8_t *grid, uint16_t idx)
{
    if (idx >= GRID_DAYS)
        return 0;
    uint8_t val = grid[idx >> 1];
    return (idx & 1U) ? (uint8_t)(val >> 4) : (uint8_t)(val & 0x0FU);
}

static uint16_t parseU16(const char *s)
{
    uint32_t val = 0;
    while (*s == ' ')
        s++;
    while (*s >= '0' && *s <= '9')
    {
        val = val * 10UL + (uint32_t)(*s - '0');
        if (val >= 65535UL)
            return 65535U;
        s++;
    }
    return (uint16_t)val;
}

// ============================================================================
// 5. LIGHTWEIGHT DIRECT SSD1306 I2C DRIVER (128x64, ZERO EXTERNAL LIBRARIES)
// ============================================================================
static void oledCmd(uint8_t c)
{
    Wire.beginTransmission(g_oledAddr);
    Wire.write(0x00);
    Wire.write(c);
    Wire.endTransmission();
}

static void oledPower(bool on)
{
    oledCmd(on ? 0xAF : 0xAE);
}

static void oledInit()
{
    Wire.begin();
    Wire.setClock(400000UL);
#if defined(WIRE_HAS_TIMEOUT)
    Wire.setWireTimeout(3000U, true);
#endif

    // Auto-detect 0x3C (standard) or 0x3D
    Wire.beginTransmission(0x3C);
    g_oledAddr = (Wire.endTransmission() == 0) ? 0x3C : 0x3D;

    static const uint8_t initSeq[] PROGMEM = {
        0xAE,       // Display OFF
        0xD5, 0x80, // Clock divide
        0xA8, 0x3F, // Multiplex 64
        0xD3, 0x00, // Display offset 0
        0x40,       // Start line 0
        0x8D, 0x14, // Enable charge pump
        0x20, 0x02, // Page addressing mode
        0xA1,       // Segment remap
        0xC8,       // COM scan direction
        0xDA, 0x12, // COM pins
        0x81, 0xCF, // Contrast
        0xD9, 0xF1, // Pre-charge
        0xDB, 0x40, // VCOMH deselect
        0xA4,       // Resume RAM display
        0xA6        // Normal (non-inverted) display
    };

    for (uint8_t i = 0; i < sizeof(initSeq); i++)
    {
        oledCmd(pgm_read_byte(&initSeq[i]));
    }
}

static void oledFlushPage(uint8_t page)
{
    oledCmd((uint8_t)(0xB0 | (page & 0x07))); // Set page address 0..7
    oledCmd(0x00);                            // Lower column 0
    oledCmd(0x10);                            // Higher column 0

    // Send 128 bytes in 16-byte I2C packets (safe for 32-byte Wire TX buffer)
    for (uint8_t offset = 0; offset < 128; offset += 16)
    {
        Wire.beginTransmission(g_oledAddr);
        Wire.write(0x40);
        Wire.write(&g_pageBuf[offset], 16);
        Wire.endTransmission();
    }
}

// ============================================================================
// 6. C64 TEXT & FAST 21-WEEK HEATMAP RENDERING HELPERS
// ============================================================================
static void drawCharToPage(uint8_t x, char ch, bool invert)
{
    if (x > 120)
        return;
    if (ch >= 'a' && ch <= 'z')
        ch = (char)(ch - 'a' + 'A');
    if (ch < 32 || ch > 95)
        ch = ' ';

    uint8_t idx = (uint8_t)(ch - 32);
    uint8_t rows[8];
    for (uint8_t r = 0; r < 8; r++)
    {
        rows[r] = pgm_read_byte(&C64_FONT[idx][r]);
    }

    for (uint8_t dx = 0; dx < 8; dx++)
    {
        uint8_t colByte = 0;
        uint8_t mask = (uint8_t)(0x80U >> dx);
        for (uint8_t dy = 0; dy < 8; dy++)
        {
            if (rows[dy] & mask)
            {
                colByte |= (uint8_t)(1U << dy);
            }
        }
        g_pageBuf[x + dx] = invert ? (uint8_t)(~colByte) : colByte;
    }
}

static void drawLineToPage(const char *text, bool invert)
{
    memset(g_pageBuf, invert ? 0xFF : 0x00, 128);
    for (uint8_t i = 0; i < 16 && text[i] != '\0'; i++)
    {
        drawCharToPage((uint8_t)(i * 8), text[i], invert);
    }
}

static void drawLineToPageP(const char *progText, bool invert)
{
    memset(g_pageBuf, invert ? 0xFF : 0x00, 128);
    for (uint8_t i = 0; i < 16; i++)
    {
        char c = (char)pgm_read_byte(progText + i);
        if (c == '\0')
            break;
        drawCharToPage((uint8_t)(i * 8), c, invert);
    }
}

static void drawHeatmapCellToPage(uint8_t pageY, uint8_t x0, uint8_t y0, uint8_t level)
{
    if (level > 4)
        level = 4;
    int8_t shift = (int8_t)y0 - (int8_t)pageY;

    for (uint8_t dx = 0; dx < 5; dx++)
    {
        uint8_t colBits = pgm_read_byte(&CELL_PATTERNS[level][dx]);
        uint8_t mapped = (shift >= 0) ? (uint8_t)(colBits << shift)
                                      : (uint8_t)(colBits >> (uint8_t)(-shift));
        g_pageBuf[x0 + dx] |= mapped;
    }
}

// ============================================================================
// 7. THREE-SCREEN UI RENDERER (DASHBOARD / GITHUB MAP / GITLAB MAP)
// ============================================================================
static void renderDashboard()
{
    char line[17];

    // Page 0 (y=0..7): Date + Wi-Fi RSSI (inverted C64 header bar)
    if (g_rssi < 0)
    {
        if (g_rssi <= -100)
        {
            snprintf_P(line, sizeof(line), PSTR("%.10s %d"), g_date, (int)g_rssi);
        }
        else
        {
            snprintf_P(line, sizeof(line), PSTR("%.10s %dDB"), g_date, (int)g_rssi);
        }
    }
    else
    {
        snprintf_P(line, sizeof(line), PSTR("%.10s  WIFI"), g_date);
    }
    drawLineToPage(line, true);
    oledFlushPage(0);

    // Page 1 (y=8..15): Live Uptime
    snprintf_P(line, sizeof(line), PSTR("UP %s"), g_uptime);
    drawLineToPage(line, false);
    oledFlushPage(1);

    // Page 2 (y=16..23): GitHub Streak + Today's count
    snprintf_P(line, sizeof(line), PSTR("GH STK:%3uD +%u"), g_ghStreak, g_ghToday);
    drawLineToPage(line, false);
    oledFlushPage(2);

    // Page 3 (y=24..31): GitLab Streak + Today's count
    snprintf_P(line, sizeof(line), PSTR("GL STK:%3uD +%u"), g_glStreak, g_glToday);
    drawLineToPage(line, false);
    oledFlushPage(3);

    // Page 4 (y=32..39): Last Daily Push Status
    snprintf_P(line, sizeof(line), PSTR("GH:%-4.4s GL:%-4.4s"), g_ghStatus, g_glStatus);
    drawLineToPage(line, false);
    oledFlushPage(4);

    // Page 5 (y=40..47): ESP8266 Free Heap
    snprintf_P(line, sizeof(line), PSTR("ESP HEAP: %3u KB"), g_heapKb);
    drawLineToPage(line, false);
    oledFlushPage(5);

    // Page 6 (y=48..55): Clean 1px divider line
    memset(g_pageBuf, 0x08, 128);
    oledFlushPage(6);

    // Page 7 (y=56..63): Footer / Sync indicator
    if (g_syncBannerActive)
    {
        drawLineToPageP(PSTR("SYNCING ESP8266."), true);
    }
    else
    {
        drawLineToPageP(PSTR("<D3  [1/3]   D2>"), false);
    }
    oledFlushPage(7);
}

static void renderHeatmapScreen(const char *progTitle,
                                uint16_t streak,
                                uint16_t todayCount,
                                uint8_t pageNum,
                                const uint8_t *grid)
{
    char line[17];

    // Page 0 (y=0..7): Platform + Streak (inverted header)
    snprintf_P(line, sizeof(line), PSTR("%-6.6S  STK:%3uD"), progTitle, streak);
    drawLineToPage(line, true);
    oledFlushPage(0);

    // Page 1 (y=8..15): Today's count + Screen index
    if (g_syncBannerActive)
    {
        drawLineToPageP(PSTR("SYNCING ESP8266."), false);
    }
    else
    {
        snprintf_P(line, sizeof(line), PSTR("TODAY:%-3u  [%u/3]"), todayCount, (unsigned)pageNum);
        drawLineToPage(line, false);
    }
    oledFlushPage(1);

    // Pages 2..7 (y=16..63): 21 weeks x 7 days heatmap (126x42 centered)
    for (uint8_t page = 2; page < 8; page++)
    {
        uint8_t pageY = (uint8_t)(page * 8);
        memset(g_pageBuf, 0x00, 128);

        for (uint8_t dow = 0; dow < 7; dow++)
        {
            uint8_t y0 = (uint8_t)(19 + dow * 6);
            // Skip rows that do not intersect this 8-pixel OLED page
            if ((uint8_t)(y0 + 4) < pageY || y0 > (uint8_t)(pageY + 7))
                continue;

            for (uint8_t week = 0; week < 21; week++)
            {
                uint8_t x0 = (uint8_t)(1 + week * 6);
                uint8_t level = gridGet(grid, (uint16_t)(week * 7 + dow));
                drawHeatmapCellToPage(pageY, x0, y0, level);
            }
        }
        oledFlushPage(page);
    }
}

static void redrawScreen()
{
    if (!g_awake)
        return;
    if (g_screen == 0)
    {
        renderDashboard();
    }
    else if (g_screen == 1)
    {
        renderHeatmapScreen(PSTR("GITHUB"), g_ghStreak, g_ghToday, 2, g_ghGrid);
    }
    else
    {
        renderHeatmapScreen(PSTR("GITLAB"), g_glStreak, g_glToday, 3, g_glGrid);
    }
    g_dirty = false;
    g_lastDrawMs = millis();
}

// ============================================================================
// 8. UART PARSER (ESP8266 -> ARDUINO UNO)
// ============================================================================
static void parseStatusLine(char *payload)
{
    // Format: DATE|UPTIME|RSSI|HEAP_KB|GH_STK|GL_STK|GH_ST|GL_ST|GH_TD|GL_TD
    char *fields[10];
    uint8_t count = 0;
    char *p = payload;

    while (count < 10)
    {
        fields[count++] = p;
        char *bar = strchr(p, '|');
        if (!bar)
            break;
        *bar = '\0';
        p = bar + 1;
    }
    if (count < 10)
        return;

    uint16_t prevGhStreak = g_ghStreak;
    uint16_t prevGlStreak = g_glStreak;
    uint16_t prevGhToday = g_ghToday;
    uint16_t prevGlToday = g_glToday;

    strncpy(g_date, fields[0], sizeof(g_date) - 1);
    g_date[sizeof(g_date) - 1] = '\0';

    strncpy(g_uptime, fields[1], sizeof(g_uptime) - 1);
    g_uptime[sizeof(g_uptime) - 1] = '\0';

    g_rssi = (int16_t)atoi(fields[2]);
    g_heapKb = parseU16(fields[3]);
    g_ghStreak = parseU16(fields[4]);
    g_glStreak = parseU16(fields[5]);

    strncpy(g_ghStatus, fields[6], sizeof(g_ghStatus) - 1);
    g_ghStatus[sizeof(g_ghStatus) - 1] = '\0';

    strncpy(g_glStatus, fields[7], sizeof(g_glStatus) - 1);
    g_glStatus[sizeof(g_glStatus) - 1] = '\0';

    g_ghToday = parseU16(fields[8]);
    g_glToday = parseU16(fields[9]);

    g_hasData = true;

    // Avoid redundant 8-page I2C redraws when viewing an unchanged heatmap
    if (g_screen == 0 ||
        (g_screen == 1 && (g_ghStreak != prevGhStreak || g_ghToday != prevGhToday)) ||
        (g_screen == 2 && (g_glStreak != prevGlStreak || g_glToday != prevGlToday)))
    {
        g_dirty = true;
    }
}

static void parseGridChunk(uint8_t *destGrid, uint8_t part, const char *data)
{
    if (part > 2)
        return;
    uint16_t offset = (uint16_t)(part * 49);
    for (uint8_t i = 0; i < 49 && data[i] != '\0'; i++)
    {
        char c = data[i];
        uint8_t level = (c >= '0' && c <= '4') ? (uint8_t)(c - '0') : 0U;
        gridSet(destGrid, (uint16_t)(offset + i), level);
    }
    if ((destGrid == g_ghGrid && g_screen == 1) ||
        (destGrid == g_glGrid && g_screen == 2))
    {
        g_dirty = true;
    }
}

static void handleSerialLine(char *line)
{
    if (strncmp_P(line, PSTR("STAT|"), 5) == 0)
    {
        parseStatusLine(line + 5);
    }
    else if (strncmp_P(line, PSTR("GHG"), 3) == 0 &&
             line[3] >= '0' && line[3] <= '2' && line[4] == '|')
    {
        parseGridChunk(g_ghGrid, (uint8_t)(line[3] - '0'), line + 5);
    }
    else if (strncmp_P(line, PSTR("GLG"), 3) == 0 &&
             line[3] >= '0' && line[3] <= '2' && line[4] == '|')
    {
        parseGridChunk(g_glGrid, (uint8_t)(line[3] - '0'), line + 5);
    }
}

static void pollEspSerial()
{
    while (Serial.available() > 0)
    {
        char c = (char)Serial.read();
        if (c == '\r')
            continue;
        if (c == '\n')
        {
            if (!g_rxOverflow && g_rxPos > 4)
            {
                g_rxBuf[g_rxPos] = '\0';
                handleSerialLine(g_rxBuf);
            }
            g_rxPos = 0;
            g_rxOverflow = false;
        }
        else if (g_rxPos < sizeof(g_rxBuf) - 1)
        {
            g_rxBuf[g_rxPos++] = c;
        }
        else
        {
            g_rxOverflow = true;
        }
    }
}

// ============================================================================
// 9. DUAL-BUTTON HANDLER (D2=NEXT, D3=PREV, LONG PRESS=SYNC)
// ============================================================================
static void wakeScreen(bool resetToDashboard)
{
    if (!g_awake)
    {
        g_awake = true;
        oledPower(true);
        if (resetToDashboard)
            g_screen = 0;
        if (!g_hasData)
            Serial.println(F("REQ"));
    }
    g_wakeMs = millis();
    g_dirty = true;
}

static void triggerManualSync()
{
    wakeScreen(false);
    g_syncBannerActive = true;
    g_syncBannerMs = millis();
    Serial.println(F("SYNC"));
    g_dirty = true;
}

static void pollButton(ButtonState &btn, int8_t dir)
{
    uint32_t now = millis();
    bool rawPressed = (digitalRead(btn.pin) == LOW);

    if (rawPressed != btn.lastRaw)
    {
        btn.lastRaw = rawPressed;
        btn.lastEdgeMs = now;
    }

    if ((now - btn.lastEdgeMs) >= DEBOUNCE_MS)
    {
        if (rawPressed != btn.pressed)
        {
            btn.pressed = rawPressed;
            if (btn.pressed)
            {
                btn.pressStartMs = now;
                btn.longFired = false;
            }
            else if (!btn.longFired)
            {
                if (!g_awake)
                {
                    wakeScreen(true);
                }
                else
                {
                    g_screen = (uint8_t)((g_screen + (dir > 0 ? 1 : 2)) % 3);
                    g_wakeMs = now;
                    g_dirty = true;
                }
            }
        }
    }

    if (btn.pressed && !btn.longFired && (now - btn.pressStartMs >= LONG_PRESS_MS))
    {
        btn.longFired = true;
        triggerManualSync();
    }
}

// ============================================================================
// 10. SETUP & MAIN LOOP
// ============================================================================
void setup()
{
    pinMode(PIN_BTN_NEXT, INPUT_PULLUP);
    pinMode(PIN_BTN_PREV, INPUT_PULLUP);

    memset(g_ghGrid, 0, sizeof(g_ghGrid));
    memset(g_glGrid, 0, sizeof(g_glGrid));

    Serial.begin(UART_BAUD);
    oledInit();

    // Wake briefly on boot (20s) so startup can be verified, then auto-sleep 24/7
    g_awake = true;
    g_wakeMs = millis();
    oledPower(true);
    redrawScreen();

    // Ask ESP8266 for cached status & heatmaps immediately
    Serial.println(F("REQ"));
}

void loop()
{
    pollEspSerial();
    pollButton(g_btnNext, +1);
    pollButton(g_btnPrev, -1);

    uint32_t now = millis();

    // Clear sync banner cleanly at 3.5s even if ESP8266 hasn't sent a packet yet
    if (g_syncBannerActive && (now - g_syncBannerMs >= SYNC_BANNER_MS))
    {
        g_syncBannerActive = false;
        g_dirty = true;
    }

    // Auto-sleep OLED after 20 seconds of inactivity
    if (g_awake && (now - g_wakeMs >= SLEEP_MS))
    {
        g_awake = false;
        oledPower(false);
    }

    // Throttled redraw while awake
    if (g_awake && g_dirty && (now - g_lastDrawMs >= REDRAW_MIN_MS))
    {
        redrawScreen();
    }
}