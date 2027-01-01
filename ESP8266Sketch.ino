// ============================================================================
// ESP8266 24/7 Git Uptime Logger & GitHub/GitLab Streak Engine (Hardened)
// Target: Arduino Uno + WiFi R3 (Onboard ESP8266, 8MB Flash)
// Required IDE Setting: Tools -> MMU -> 16KB cache + 48KB IRAM and 2nd Heap (shared)
// UART Bridge: 9600 baud (DIP 5,6,7 ON to flash | DIP 1,2 ON for normal run)
// ============================================================================
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecureBearSSL.h>
#include <base64.h>
#include <time.h>

// ============================================================================
// 1. USER CONFIGURATION (FILL IN YOUR WI-FI AND TOKENS)
// ============================================================================
static const char *WIFI_SSID = "WIFI_SSID";
static const char *WIFI_PASS = "WIFI_PASS";

static const char *GH_USER = "GITHUB_USERNAME";   // Example: "jaganganesh"
static const char *GH_REPO = "GITHUB_REPOSITORY"; // Example: "uptime"
static const char *GH_BRANCH = "main";
static const char *GH_TOKEN = "github_pat_xxxx"; // Example: "ghp_your_token_here"
static const char *GH_NAME = "GITHUB_NAME";      // Example: "Jagan Ganesh"
static const char *GH_EMAIL = "GITHUB_EMAIL";    // Example: "jaganganesh@github.com"

static const char *GL_USER = "GITLAB_USERNAME";      // Example: "jaganganesh"
static const char *GL_PROJECT = "GITLAB_PROJECT_ID"; // Numeric ID (e.g., "12345678") or URL-encoded ("user%2Fuptime")
static const char *GL_BRANCH = "main";               // "main" or "master"
static const char *GL_TOKEN = "glpat-xxxx";          // Example: "glpat-your_token_here"
static const char *GL_NAME = "GITLAB_NAME";          // Example: "Jagan Ganesh"
static const char *GL_EMAIL = "GITLAB_EMAIL";        // Example: "jaganganesh@gitlab.com"

static const long TZ_OFFSET_SEC = 19800L; // IST (UTC +5:30)
static const char *TZ_LABEL = "IST";

// ============================================================================
// 2. CONSTANTS & TIMERS
// ============================================================================
static const uint32_t UART_BAUD = 9600UL;
static const uint32_t STAT_INTERVAL_MS = 2000UL;
static const uint32_t SYNC_INTERVAL_MS = 3600000UL; // 1 hour background refresh
static const uint32_t PUSH_RETRY_MS = 300000UL;     // 5 min retry if push fails
static const uint32_t WIFI_RETRY_MS = 10000UL;
static const uint32_t GRID_RESEND_MS = 60000UL; // Re-send cached grids every 60s
static const uint32_t STREAM_TIMEOUT_MS = 6000UL;
static const uint16_t GRID_DAYS = 147; // 21 weeks x 7 days
static const uint16_t STREAK_MAX_DAYS = 365;
static const time_t MIN_VALID_EPOCH = 1700000000L;

// ============================================================================
// 3. RUNTIME STATE & STATIC WORK BUFFERS (KEPT OFF THE 4 KB STACK)
// ============================================================================
static time_t g_bootEpoch = 0;
static int32_t g_lastGhPushDay = -1;
static int32_t g_lastGlPushDay = -1;
static int32_t g_lastCheckedDay = -1;
static uint16_t g_ghStreak = 0;
static uint16_t g_glStreak = 0;
static uint16_t g_ghTodayCount = 0;
static uint16_t g_glTodayCount = 0;

static char g_ghStatus[8] = "WAIT";
static char g_glStatus[8] = "WAIT";
static char g_ghGrid[GRID_DAYS + 1];
static char g_glGrid[GRID_DAYS + 1];

// Shared static buffers prevent stack overflow during BearSSL TLS handshakes
static char g_urlBuf[160];
static char g_queryBuf[320];
static char g_authBuf[144];
static uint8_t g_activeBits[48];

static uint32_t g_lastStatMs = 0;
static uint32_t g_lastSyncMs = 0;
static uint32_t g_lastPushTryMs = 0;
static uint32_t g_lastWifiTryMs = 0;
static uint32_t g_lastGridSendMs = 0;

static char g_rxBuf[24];
static uint8_t g_rxPos = 0;
static bool g_rxOverflow = false;
static bool g_syncRequested = false;
static bool g_reqPending = false;

// ============================================================================
// 4. SMALL HELPERS & EXACT CALENDAR ARITHMETIC (HOWARD HINNANT ALGORITHM)
// ============================================================================
static void setStatus(char *dst, size_t dstSize, const char *src)
{
    if (dstSize == 0)
        return;
    strncpy(dst, src, dstSize - 1);
    dst[dstSize - 1] = '\0';
}

static int32_t daysFromCivil(int y, int m, int d)
{
    y -= (m <= 2) ? 1 : 0;
    const int32_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = (uint32_t)(y - era * 400);
    const uint32_t doy = (153U * (uint32_t)(m + (m > 2 ? -3 : 9)) + 2U) / 5U + (uint32_t)d - 1U;
    const uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

static void civilFromDays(int32_t z, int &y, int &m, int &d)
{
    z += 719468;
    const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = (uint32_t)(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
    y = (int)yoe + era * 400;
    const uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    const uint32_t mp = (5U * doy + 2U) / 153U;
    d = (int)(doy - (153U * mp + 2U) / 5U + 1U);
    m = (int)(mp + (mp < 10U ? 3U : -9U));
    y += (m <= 2) ? 1 : 0;
}

static bool parseIsoDate(const char *s, int32_t &outDay)
{
    for (uint8_t i = 0; i < 10; i++)
    {
        if (i == 4 || i == 7)
        {
            if (s[i] != '-')
                return false;
        }
        else if (s[i] < '0' || s[i] > '9')
        {
            return false;
        }
    }
    int y = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
    int m = (s[5] - '0') * 10 + (s[6] - '0');
    int d = (s[8] - '0') * 10 + (s[9] - '0');
    if (m < 1 || m > 12 || d < 1 || d > 31)
        return false;
    outDay = daysFromCivil(y, m, d);
    return true;
}

static char countToLevelChar(uint32_t count)
{
    if (count == 0)
        return '0';
    if (count <= 2)
        return '1';
    if (count <= 5)
        return '2';
    if (count <= 9)
        return '3';
    return '4';
}

// ============================================================================
// 5. UART PROTOCOL (ESP8266 -> ARDUINO UNO)
// ============================================================================
static void formatUptime(uint32_t upSec, char *buf, size_t len)
{
    uint32_t d = upSec / 86400UL;
    uint32_t h = (upSec % 86400UL) / 3600UL;
    uint32_t m = (upSec % 3600UL) / 60UL;
    uint32_t s = upSec % 60UL;
    snprintf(buf, len, "%lud %02lu:%02lu:%02lu",
             (unsigned long)d, (unsigned long)h, (unsigned long)m, (unsigned long)s);
}

static void sendStatusPacket()
{
    char dateBuf[12] = "----/--/--";
    char upBuf[18] = "0d 00:00:00";

    time_t now = time(nullptr);
    if (now >= MIN_VALID_EPOCH && g_bootEpoch >= MIN_VALID_EPOCH)
    {
        struct tm t;
        localtime_r(&now, &t);
        snprintf(dateBuf, sizeof(dateBuf), "%04d-%02d-%02d",
                 t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
        uint32_t upSec = (now >= g_bootEpoch) ? (uint32_t)(now - g_bootEpoch) : 0UL;
        formatUptime(upSec, upBuf, sizeof(upBuf));
    }

    int rssi = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
    uint32_t heapKb = ESP.getFreeHeap() / 1024UL;

    // Format: STAT|DATE|UPTIME|RSSI|HEAP_KB|GH_STK|GL_STK|GH_ST|GL_ST|GH_TD|GL_TD
    Serial.print(F("STAT|"));
    Serial.print(dateBuf);
    Serial.print('|');
    Serial.print(upBuf);
    Serial.print('|');
    Serial.print(rssi);
    Serial.print('|');
    Serial.print(heapKb);
    Serial.print('|');
    Serial.print(g_ghStreak);
    Serial.print('|');
    Serial.print(g_glStreak);
    Serial.print('|');
    Serial.print(g_ghStatus);
    Serial.print('|');
    Serial.print(g_glStatus);
    Serial.print('|');
    Serial.print(g_ghTodayCount);
    Serial.print('|');
    Serial.println(g_glTodayCount);
}

static void sendGridChunked(const char *prefix, const char *grid)
{
    char chunk[50];
    for (uint8_t part = 0; part < 3; part++)
    {
        memcpy(chunk, grid + (part * 49), 49);
        chunk[49] = '\0';
        Serial.print(prefix);
        Serial.print(part);
        Serial.print('|');
        Serial.println(chunk);
        Serial.flush();
        delay(45);
        yield();
    }
}

static void sendAllGrids()
{
    sendGridChunked("GHG", g_ghGrid);
    sendGridChunked("GLG", g_glGrid);
    g_lastGridSendMs = millis();
}

// ============================================================================
// 6. UNIFIED ZERO-ALLOCATION JSON STREAM PARSER (GITHUB GRAPHQL & GITLAB JSON)
// ============================================================================
static bool streamParseContributions(WiFiClient *client,
                                     int32_t todayDay,
                                     int32_t gridStartDay,
                                     char *outGrid,
                                     uint16_t &outStreak,
                                     uint16_t &outTodayCount)
{
    if (!client)
        return false;

    memset(g_activeBits, 0, sizeof(g_activeBits));
    memset(outGrid, '0', GRID_DAYS);
    outGrid[GRID_DAYS] = '\0';

    uint16_t todayCount = 0;
    bool anyParsed = false;

    enum State : uint8_t
    {
        S_SCAN,
        S_QUOTE,
        S_WAIT_COLON,
        S_WAIT_NUM,
        S_READ_NUM
    };
    State state = S_SCAN;
    bool escaped = false;
    char qBuf[12];
    uint8_t qLen = 0;
    int32_t pendingDay = 0;
    uint32_t numVal = 0;

    auto commitEntry = [&](int32_t dayNum, uint32_t count)
    {
        anyParsed = true;
        if (dayNum == todayDay)
        {
            todayCount = (count > 65535UL) ? 65535U : (uint16_t)count;
        }
        if (dayNum >= gridStartDay && dayNum < gridStartDay + GRID_DAYS)
        {
            outGrid[dayNum - gridStartDay] = countToLevelChar(count);
        }
        if (count > 0 && dayNum <= todayDay)
        {
            int32_t ago = todayDay - dayNum;
            if (ago >= 0 && ago < STREAK_MAX_DAYS)
            {
                g_activeBits[ago >> 3] |= (uint8_t)(1U << (ago & 7));
            }
        }
    };

    uint32_t lastByteMs = millis();
    while (millis() - lastByteMs < STREAM_TIMEOUT_MS)
    {
        if (!client->available())
        {
            if (!client->connected())
                break;
            delay(1);
            yield();
            continue;
        }
        lastByteMs = millis();
        int raw = client->read();
        if (raw < 0)
            break;
        char c = (char)raw;

        switch (state)
        {
        case S_SCAN:
            if (c == '"')
            {
                qLen = 0;
                escaped = false;
                state = S_QUOTE;
            }
            break;

        case S_QUOTE:
            if (escaped)
            {
                escaped = false;
            }
            else if (c == '\\')
            {
                escaped = true;
            }
            else if (c == '"')
            {
                qBuf[qLen] = '\0';
                if (qLen == 10 && parseIsoDate(qBuf, pendingDay))
                {
                    state = S_WAIT_COLON;
                }
                else
                {
                    state = S_SCAN;
                }
            }
            else if (qLen < 11)
            {
                qBuf[qLen++] = c;
            }
            break;

        case S_WAIT_COLON:
            if (c == ':')
            {
                state = S_WAIT_NUM;
            }
            else if (c == '}' || c == ']')
            {
                state = S_SCAN;
            }
            break;

        case S_WAIT_NUM:
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            {
            }
            else if (c >= '0' && c <= '9')
            {
                numVal = (uint32_t)(c - '0');
                state = S_READ_NUM;
            }
            else
            {
                state = S_SCAN;
            }
            break;

        case S_READ_NUM:
            if (c >= '0' && c <= '9')
            {
                if (numVal < 100000UL)
                    numVal = numVal * 10UL + (uint32_t)(c - '0');
            }
            else
            {
                commitEntry(pendingDay, numVal);
                if (c == '"')
                {
                    qLen = 0;
                    escaped = false;
                    state = S_QUOTE;
                }
                else
                {
                    state = S_SCAN;
                }
            }
            break;
        }
    }

    if (state == S_READ_NUM)
    {
        commitEntry(pendingDay, numVal);
    }

    if (!anyParsed)
        return false;

    uint16_t startIdx = ((g_activeBits[0] & 1U) != 0) ? 0 : 1;
    uint16_t streak = 0;
    for (uint16_t ago = startIdx; ago < STREAK_MAX_DAYS; ago++)
    {
        if (g_activeBits[ago >> 3] & (uint8_t)(1U << (ago & 7)))
        {
            streak++;
        }
        else
        {
            break;
        }
    }

    outStreak = streak;
    outTodayCount = todayCount;
    return true;
}

// ============================================================================
// 7. HTTPS HELPERS: DAILY MARKDOWN COMMITS (GITHUB & GITLAB)
// ============================================================================
static String buildDailyMarkdownBase64(const char *dateStr, uint32_t upSec)
{
    char upBuf[18];
    formatUptime(upSec, upBuf, sizeof(upBuf));

    char bootBuf[24] = "unknown";
    struct tm bt;
    localtime_r(&g_bootEpoch, &bt);
    snprintf(bootBuf, sizeof(bootBuf), "%04d-%02d-%02d %02d:%02d:%02d",
             bt.tm_year + 1900, bt.tm_mon + 1, bt.tm_mday,
             bt.tm_hour, bt.tm_min, bt.tm_sec);

    String resetInfo = ESP.getResetInfo();
    resetInfo.replace("\r", " ");
    resetInfo.replace("\n", " ");

    String md;
    md.reserve(460);
    md += F("# ESP8266 Daily Uptime — ");
    md += dateStr;
    md += F("\n\n| Metric | Value |\n| --- | --- |\n| **Uptime** | ");
    md += upBuf;
    md += F(" (`");
    md += String(upSec);
    md += F("` s) |\n| **Boot Time (");
    md += TZ_LABEL;
    md += F(")** | ");
    md += bootBuf;
    md += F(" |\n| **Wi-Fi Signal** | ");
    md += String(WiFi.RSSI());
    md += F(" dBm |\n| **Free Heap / Max Block** | ");
    md += String(ESP.getFreeHeap());
    md += F(" / ");
    md += String(ESP.getMaxFreeBlockSize());
    md += F(" bytes |\n| **Reset Reason** | ");
    md += resetInfo;
    md += F(" |\n");

    String b64 = base64::encode(md);
    b64.replace("\n", "");
    b64.replace("\r", "");
    return b64;
}

static bool pushToGitHub(const char *dateStr, const String &b64Content)
{
    setStatus(g_ghStatus, sizeof(g_ghStatus), "PUSH");
    sendStatusPacket();

    snprintf(g_urlBuf, sizeof(g_urlBuf),
             "https://api.github.com/repos/%s/%s/contents/logs/%s.md",
             GH_USER, GH_REPO, dateStr);
    snprintf(g_authBuf, sizeof(g_authBuf), "Bearer %s", GH_TOKEN);

    BearSSL::WiFiClientSecure client;
    client.setInsecure();
    client.setBufferSizes(4096, 1024);

    HTTPClient https;
    https.setReuse(false);
    https.setTimeout(15000);
    https.useHTTP10(true);

    if (!https.begin(client, g_urlBuf))
    {
        setStatus(g_ghStatus, sizeof(g_ghStatus), "ERR");
        return false;
    }

    https.addHeader(F("Authorization"), g_authBuf);
    https.addHeader(F("User-Agent"), F("ESP8266-Uptime-Monitor"));
    https.addHeader(F("Accept"), F("application/vnd.github+json"));
    https.addHeader(F("Content-Type"), F("application/json"));

    String body;
    body.reserve(b64Content.length() + 200);
    body += F("{\"message\":\"chore(uptime): daily log ");
    body += dateStr;
    body += F("\",\"branch\":\"");
    body += GH_BRANCH;
    body += F("\",\"author\":{\"name\":\"");
    body += GH_NAME;
    body += F("\",\"email\":\"");
    body += GH_EMAIL;
    body += F("\"},\"content\":\"");
    body += b64Content;
    body += F("\"}");

    int code = https.PUT(body);
    https.end();
    client.stop();
    delay(150);
    yield();

    if (code == 200 || code == 201 || code == 422)
    {
        setStatus(g_ghStatus, sizeof(g_ghStatus), "OK");
        return true;
    }
    snprintf(g_ghStatus, sizeof(g_ghStatus), "E%d", code > 0 ? code : 0);
    return false;
}

static bool pushToGitLab(const char *dateStr, const String &b64Content)
{
    setStatus(g_glStatus, sizeof(g_glStatus), "PUSH");
    sendStatusPacket();

    snprintf(g_urlBuf, sizeof(g_urlBuf),
             "https://gitlab.com/api/v4/projects/%s/repository/files/logs%%2F%s.md",
             GL_PROJECT, dateStr);

    BearSSL::WiFiClientSecure client;
    client.setInsecure();
    client.setBufferSizes(4096, 1024);

    HTTPClient https;
    https.setReuse(false);
    https.setTimeout(15000);
    https.useHTTP10(true);

    if (!https.begin(client, g_urlBuf))
    {
        setStatus(g_glStatus, sizeof(g_glStatus), "ERR");
        return false;
    }

    https.addHeader(F("PRIVATE-TOKEN"), GL_TOKEN);
    https.addHeader(F("User-Agent"), F("ESP8266-Uptime-Monitor"));
    https.addHeader(F("Content-Type"), F("application/json"));

    String body;
    body.reserve(b64Content.length() + 220);
    body += F("{\"branch\":\"");
    body += GL_BRANCH;
    body += F("\",\"encoding\":\"base64\",\"author_name\":\"");
    body += GL_NAME;
    body += F("\",\"author_email\":\"");
    body += GL_EMAIL;
    body += F("\",\"commit_message\":\"chore(uptime): daily log ");
    body += dateStr;
    body += F("\",\"content\":\"");
    body += b64Content;
    body += F("\"}");

    int code = https.POST(body);
    bool alreadyExists = false;
    if (code == 400)
    {
        String resp = https.getString();
        if (resp.indexOf(F("already exists")) >= 0)
        {
            alreadyExists = true;
        }
    }
    https.end();
    client.stop();
    delay(150);
    yield();

    if (code == 200 || code == 201 || alreadyExists)
    {
        setStatus(g_glStatus, sizeof(g_glStatus), "OK");
        return true;
    }
    snprintf(g_glStatus, sizeof(g_glStatus), "E%d", code > 0 ? code : 0);
    return false;
}

// ============================================================================
// 8. HTTPS HELPERS: STREAK & 21-WEEK HEATMAP FETCHERS
// ============================================================================
static bool fetchGitHubCalendar(int32_t todayDay, int32_t gridStartDay)
{
    int fy, fm, fd, ty, tm_, td;
    civilFromDays(todayDay - 364, fy, fm, fd);
    civilFromDays(todayDay, ty, tm_, td);

    char tzSign = (TZ_OFFSET_SEC < 0) ? '-' : '+';
    long tzAbs = (TZ_OFFSET_SEC < 0) ? -TZ_OFFSET_SEC : TZ_OFFSET_SEC;
    int tzH = (int)(tzAbs / 3600L);
    int tzM = (int)((tzAbs % 3600L) / 60L);

    snprintf(g_queryBuf, sizeof(g_queryBuf),
             "{\"query\":\"{ user(login:\\\"%s\\\") { contributionsCollection("
             "from:\\\"%04d-%02d-%02dT00:00:00%c%02d:%02d\\\",to:\\\"%04d-%02d-%02dT23:59:59%c%02d:%02d\\\") "
             "{ contributionCalendar { weeks { contributionDays { date contributionCount } } } } } }\"}",
             GH_USER,
             fy, fm, fd, tzSign, tzH, tzM,
             ty, tm_, td, tzSign, tzH, tzM);
    snprintf(g_authBuf, sizeof(g_authBuf), "Bearer %s", GH_TOKEN);

    BearSSL::WiFiClientSecure client;
    client.setInsecure();
    // GitHub GraphQL sends full 16 KB TLS records; 4096 causes BearSSL to abort mid-stream
    client.setBufferSizes(16384, 1024);

    HTTPClient https;
    https.setReuse(false);
    https.setTimeout(15000);
    https.useHTTP10(true);

    if (!https.begin(client, F("https://api.github.com/graphql")))
    {
        setStatus(g_ghStatus, sizeof(g_ghStatus), "GBEG");
        return false;
    }
    https.addHeader(F("Authorization"), g_authBuf);
    https.addHeader(F("User-Agent"), F("ESP8266-Uptime-Monitor"));
    https.addHeader(F("Accept-Encoding"), F("identity"));
    https.addHeader(F("Content-Type"), F("application/json"));

    int code = https.POST((uint8_t *)g_queryBuf, strlen(g_queryBuf));
    bool ok = false;
    if (code == 200)
    {
        ok = streamParseContributions(https.getStreamPtr(), todayDay, gridStartDay,
                                      g_ghGrid, g_ghStreak, g_ghTodayCount);
        if (ok)
        {
            if (g_lastGhPushDay == todayDay)
            {
                setStatus(g_ghStatus, sizeof(g_ghStatus), "OK");
            }
        }
        else
        {
            setStatus(g_ghStatus, sizeof(g_ghStatus), "GERR");
        }
    }
    else
    {
        snprintf(g_ghStatus, sizeof(g_ghStatus), "G%d", code);
    }
    https.end();
    client.stop();
    delay(150);
    yield();
    return ok;
}

static bool fetchGitLabCalendar(int32_t todayDay, int32_t gridStartDay)
{
    snprintf(g_urlBuf, sizeof(g_urlBuf), "https://gitlab.com/users/%s/calendar.json", GL_USER);

    BearSSL::WiFiClientSecure client;
    client.setInsecure();
    client.setBufferSizes(4096, 1024);

    HTTPClient https;
    https.setReuse(false);
    https.setTimeout(15000);
    https.useHTTP10(true);

    if (!https.begin(client, g_urlBuf))
        return false;
    https.addHeader(F("User-Agent"), F("ESP8266-Uptime-Monitor"));
    https.addHeader(F("Accept-Encoding"), F("identity"));

    int code = https.GET();
    bool ok = false;
    if (code == 200)
    {
        ok = streamParseContributions(https.getStreamPtr(), todayDay, gridStartDay,
                                      g_glGrid, g_glStreak, g_glTodayCount);
    }
    https.end();
    client.stop();
    delay(150);
    yield();
    return ok;
}

// ============================================================================
// 9. ORCHESTRATION: DAILY PUSH + FULL SYNC
// ============================================================================
static bool getCurrentDayWindow(char *dateStr, size_t dateLen,
                                int32_t &todayDay, int32_t &gridStartDay)
{
    time_t now = time(nullptr);
    if (now < MIN_VALID_EPOCH)
        return false;

    struct tm t;
    localtime_r(&now, &t);
    snprintf(dateStr, dateLen, "%04d-%02d-%02d",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    todayDay = daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    int32_t thisSunday = todayDay - (int32_t)t.tm_wday;
    gridStartDay = thisSunday - (20 * 7);
    return true;
}

static bool runDailyPushIfNeeded()
{
    if (WiFi.status() != WL_CONNECTED)
        return false;

    char dateStr[12];
    int32_t todayDay = 0, gridStartDay = 0;
    if (!getCurrentDayWindow(dateStr, sizeof(dateStr), todayDay, gridStartDay))
        return false;

    bool needGh = (g_lastGhPushDay != todayDay);
    bool needGl = (g_lastGlPushDay != todayDay);
    if (!needGh && !needGl)
        return false;

    time_t now = time(nullptr);
    uint32_t upSec = (now >= g_bootEpoch) ? (uint32_t)(now - g_bootEpoch) : 0UL;
    String b64 = buildDailyMarkdownBase64(dateStr, upSec);

    bool pushedAny = false;
    if (needGh)
    {
        if (pushToGitHub(dateStr, b64))
        {
            g_lastGhPushDay = todayDay;
            pushedAny = true;
        }
    }
    if (needGl)
    {
        if (pushToGitLab(dateStr, b64))
        {
            g_lastGlPushDay = todayDay;
            pushedAny = true;
        }
    }

    g_lastPushTryMs = millis();
    sendStatusPacket();
    return pushedAny;
}

static void runFullSync(bool tryDailyPush)
{
    if (WiFi.status() != WL_CONNECTED)
        return;

    char dateStr[12];
    int32_t todayDay = 0, gridStartDay = 0;
    if (!getCurrentDayWindow(dateStr, sizeof(dateStr), todayDay, gridStartDay))
        return;

    if (tryDailyPush)
    {
        runDailyPushIfNeeded();
    }

    fetchGitHubCalendar(todayDay, gridStartDay);
    fetchGitLabCalendar(todayDay, gridStartDay);

    g_lastSyncMs = millis();
    sendStatusPacket();
    sendAllGrids();
}

static void pollUnoCommands()
{
    while (Serial.available() > 0)
    {
        char c = (char)Serial.read();
        if (c == '\r')
            continue;
        if (c == '\n')
        {
            if (!g_rxOverflow && g_rxPos > 0)
            {
                g_rxBuf[g_rxPos] = '\0';
                if (strcmp(g_rxBuf, "SYNC") == 0)
                {
                    g_syncRequested = true;
                }
                else if (strcmp(g_rxBuf, "REQ") == 0)
                {
                    g_reqPending = true;
                }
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
// 10. SETUP & MAIN LOOP
// ============================================================================
void setup()
{
    Serial.begin(UART_BAUD);
    memset(g_ghGrid, '0', GRID_DAYS);
    g_ghGrid[GRID_DAYS] = '\0';
    memset(g_glGrid, '0', GRID_DAYS);
    g_glGrid[GRID_DAYS] = '\0';

    delay(300);
    setStatus(g_ghStatus, sizeof(g_ghStatus), "WIFI");
    setStatus(g_glStatus, sizeof(g_glStatus), "WIFI");
    sendStatusPacket();

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.persistent(false);
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    while (WiFi.status() != WL_CONNECTED)
    {
        sendStatusPacket();
        delay(1000);
        yield();
    }

    setStatus(g_ghStatus, sizeof(g_ghStatus), "NTP");
    setStatus(g_glStatus, sizeof(g_glStatus), "NTP");
    sendStatusPacket();

    configTime(TZ_OFFSET_SEC, 0, "pool.ntp.org", "time.nist.gov", "time.google.com");
    while (time(nullptr) < MIN_VALID_EPOCH)
    {
        sendStatusPacket();
        delay(500);
        yield();
    }

    g_bootEpoch = time(nullptr);
    setStatus(g_ghStatus, sizeof(g_ghStatus), "SYNC");
    setStatus(g_glStatus, sizeof(g_glStatus), "SYNC");
    sendStatusPacket();

    runFullSync(true);
}

void loop()
{
    pollUnoCommands();

    if (g_reqPending)
    {
        g_reqPending = false;
        sendStatusPacket();
        sendAllGrids();
    }

    uint32_t nowMs = millis();

    if (WiFi.status() != WL_CONNECTED)
    {
        if (nowMs - g_lastWifiTryMs >= WIFI_RETRY_MS)
        {
            g_lastWifiTryMs = nowMs;
            WiFi.reconnect();
        }
        if (nowMs - g_lastStatMs >= STAT_INTERVAL_MS)
        {
            g_lastStatMs = nowMs;
            sendStatusPacket();
        }
        return;
    }

    if (g_syncRequested)
    {
        g_syncRequested = false;
        runFullSync(true);
        return;
    }

    char dateStr[12];
    int32_t todayDay = 0, gridStartDay = 0;
    if (getCurrentDayWindow(dateStr, sizeof(dateStr), todayDay, gridStartDay))
    {
        bool dayRolledOver = (todayDay != g_lastCheckedDay);
        g_lastCheckedDay = todayDay;

        bool pushPending = (g_lastGhPushDay != todayDay) || (g_lastGlPushDay != todayDay);
        if (pushPending && (dayRolledOver || (nowMs - g_lastPushTryMs >= PUSH_RETRY_MS)))
        {
            if (runDailyPushIfNeeded())
            {
                runFullSync(false);
            }
        }
    }

    if (nowMs - g_lastSyncMs >= SYNC_INTERVAL_MS)
    {
        runFullSync(true);
    }

    if (nowMs - g_lastGridSendMs >= GRID_RESEND_MS)
    {
        sendAllGrids();
    }

    if (nowMs - g_lastStatMs >= STAT_INTERVAL_MS)
    {
        g_lastStatMs = nowMs;
        sendStatusPacket();
    }
}