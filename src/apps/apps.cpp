// Built-in apps + registry. To add an app: write a class deriving from App, add it to APPS below.
#include <WiFi.h>
#include <LittleFS.h>
#include <AnimatedGIF.h>
#include "../core.h"

#include "logos.h"

static constexpr float TAU_F = 6.2831853f;

static void centerText(LGFX_Sprite& c, const char* s, int y, const lgfx::IFont* f, uint16_t col,
                       textdatum_t datum = textdatum_t::middle_center) {
  c.setFont(f);
  c.setTextColor(col);
  c.setTextDatum(datum);
  c.drawString(s, c.width() / 2, y);
}
static uint16_t dimc(uint16_t c, float k) {   // scale an RGB565 colour by 0..1
  k = k < 0 ? 0 : k > 1 ? 1 : k;
  return (uint16_t)(((int)(((c >> 11) & 31) * k) << 11) | ((int)(((c >> 5) & 63) * k) << 5) | (int)((c & 31) * k));
}

// Clock & Weather lives in clock.cpp
extern App* const CLOCK_APP;

// ---------------- Countdown (Eastern time) ----------------
// Auto mode (pref "art" = band slug): the band's logo floats at the top with a few twinkles and the
// countdown sits below. Manual mode (art == ""): the text-title layout with the page-set date.
struct CountdownApp : App {
  static constexpr int LOGO_Y = 64;          // logo vertical centre
  static constexpr int BOB_PX = 5;           // +-5 px float
  static constexpr uint32_t BOB_MS = 2400;   // float period
  static constexpr uint16_t DEF_COL = 0x9CDF;

  bool dirty = true;
  uint32_t loadedAt = 0;
  time_t shown = 0;
  // Prefs are cached here and re-read once a second (the net task may change them at any time),
  // so the 30 fps draw path does no NVS reads or String allocations.
  bool manual = false, hasDate = false;
  const Logo* logo = nullptr;
  uint16_t col = DEF_COL;
  time_t target = 0;
  char title[48] = "", band[48] = "", when[32] = "", info[80] = "";

  const char* name() const override { return "Countdown"; }
  void enter() override { dirty = true; }
  void forceRedraw() override { dirty = true; }

  void load() {
    static const char* const MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    String art = prefs.getString("art", "txt");
    String evn = prefs.getString("evn", "TXT");   // "TXT - New York" (auto) or a page-set title
    String evt = prefs.getString("evt", "");      // "YYYY-MM-DDTHH:MM" Eastern
    manual = !art.length();
    logo = manual ? nullptr : findLogo(art.c_str());
    col = logo ? logo->color : DEF_COL;
    strlcpy(title, evn.c_str(), sizeof title);
    const char* city = "";
    int sep = evn.indexOf(" - ");
    if (sep >= 0) {
      strlcpy(band, evn.c_str(), min((int)sizeof band, sep + 1));
      city = evn.c_str() + sep + 3;
    } else {
      strlcpy(band, evn.c_str(), sizeof band);
    }
    if (!manual && !band[0]) strlcpy(band, logo ? logo->name : art.c_str(), sizeof band);

    hasDate = false; when[0] = 0; info[0] = 0;
    struct tm tm = {};
    if (evt.length() >= 16 && sscanf(evt.c_str(), "%d-%d-%dT%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
                                     &tm.tm_hour, &tm.tm_min) == 5 && tm.tm_mon >= 1 && tm.tm_mon <= 12) {
      int h12 = tm.tm_hour % 12 ? tm.tm_hour % 12 : 12;
      snprintf(when, sizeof when, "%s %d, %d:%02d %s ET", MON[tm.tm_mon - 1], tm.tm_mday, h12, tm.tm_min,
               tm.tm_hour < 12 ? "AM" : "PM");
      tm.tm_year -= 1900; tm.tm_mon -= 1; tm.tm_isdst = -1;
      target = mktime(&tm);   // TZ is America/New_York
      hasDate = true;
      if (*city) {
        snprintf(info, sizeof info, "%s - %s", city, when);
        canvas.setFont(&fonts::Font2);
        if (canvas.textWidth(info) > 232) info[0] = 0;   // too long for one line: date only
      }
      if (!info[0]) strlcpy(info, when, sizeof info);
    }
    loadedAt = millis();
  }

  // Four tiny sparkles around the logo, each fading in and out on its own period.
  void twinkles(LGFX_Sprite& c, int w, int h, int cy, uint32_t ms) {
    struct Tw { int8_t ax, ay, mx, my; uint16_t per, ph; };   // anchor (-1/0/1 of the half size) + offset
    static const Tw TW[] = {
      {-1,  0, -11, -10, 1900,    0},   // left of the logo
      { 1,  0,  11,  12, 2300,  700},   // right of the logo
      { 1, -1,  -8,  -7, 2900, 1500},   // above the top-right corner
      {-1, -1,  18,  -5, 3400, 2400},   // above the top-left corner
    };
    for (const Tw& t : TW) {
      float b = sinf(((ms + t.ph) % t.per) * (TAU_F / t.per));
      if (b <= 0.08f) continue;
      b *= b;
      int x = constrain(c.width() / 2 + t.ax * (w / 2) + t.mx, 4, c.width() - 5);
      int y = constrain(cy + t.ay * (h / 2) + t.my, 4, 112);
      int l = 1 + (int)(3 * b);
      uint16_t ray = dimc(col, b * 0.6f);
      c.drawFastHLine(x - l, y, 2 * l + 1, ray);
      c.drawFastVLine(x, y - l, 2 * l + 1, ray);
      c.fillCircle(x, y, 1, dimc(col, b));
      if (b > 0.5f) c.drawPixel(x, y, dimc(0xFFFF, b));
    }
  }

  bool drawManual(LGFX_Sprite& c, time_t now) {   // redraws once a second
    if (now == shown && !dirty) return false;
    shown = now; dirty = false;
    c.fillScreen(TFT_BLACK);
    int h = c.height();
    centerText(c, title, 28, &fonts::FreeSansBold12pt7b, DEF_COL);
    if (!hasDate) {
      centerText(c, "Set concert date", h / 2, &fonts::Font4, TFT_LIGHTGREY);
      centerText(c, "on the control page", h / 2 + 26, &fonts::Font2, TFT_DARKGREY);
      return true;
    }
    if (!timeValid()) { centerText(c, "Waiting for time sync", h / 2, &fonts::Font2, TFT_DARKGREY); return true; }
    long left = (long)difftime(target, now);
    char buf[32];
    if (left <= 0) {
      centerText(c, left > -6 * 3600 ? "SHOW TIME!" : "Update the date", h / 2, &fonts::FreeSansBold18pt7b, TFT_MAGENTA);
      return true;
    }
    snprintf(buf, sizeof buf, "%ld", left / 86400);
    centerText(c, buf, h / 2 - 22, &fonts::Font7, TFT_WHITE);
    centerText(c, left / 86400 == 1 ? "day" : "days", h / 2 + 22, &fonts::Font4, DEF_COL);
    snprintf(buf, sizeof buf, "%02ld:%02ld:%02ld", (left % 86400) / 3600, (left % 3600) / 60, left % 60);
    centerText(c, buf, h / 2 + 60, &fonts::Font4, TFT_CYAN);
    centerText(c, when, h - 18, &fonts::Font2, TFT_DARKGREY);
    return true;
  }

  bool draw(LGFX_Sprite& c) override {
    uint32_t ms = millis();
    if (dirty || ms - loadedAt >= 1000) load();
    time_t now = time(nullptr);
    if (manual) return drawManual(c, now);
    dirty = false;

    // Auto mode animates, so it redraws every frame (the main loop caps this at ~30 fps).
    c.fillScreen(TFT_BLACK);
    int ly = LOGO_Y + (int)lroundf(BOB_PX * sinf((ms % BOB_MS) * (TAU_F / BOB_MS)));
    if (logo) {
      c.pushImage(c.width() / 2 - logo->w / 2, ly - logo->h / 2, logo->w, logo->h, logo->px);
      twinkles(c, logo->w, logo->h, ly, ms);
    } else {   // unknown slug: the band name stands in for the logo
      const lgfx::IFont* f = &fonts::FreeSansBold18pt7b;
      c.setFont(f);
      if (c.textWidth(band) > 232) f = &fonts::FreeSansBold12pt7b;
      centerText(c, band, ly, f, col);
      twinkles(c, min((int)c.textWidth(band), 232), 30, ly, ms);
    }

    if (!timeValid()) {
      centerText(c, "Waiting for time sync", 160, &fonts::DejaVu18, TFT_LIGHTGREY);
      return true;
    }
    if (!hasDate) {
      const char* st = concertStatus();
      if (!*st || !strcmp(st, "No dates announced yet")) st = "No US shows yet";
      centerText(c, st, 158, &fonts::DejaVu18, TFT_LIGHTGREY);
      centerText(c, "Checking every hour", 186, &fonts::Font2, TFT_DARKGREY);
      return true;
    }
    long left = (long)difftime(target, now);
    if (left <= 0) {
      if (left > -6 * 3600) {
        float k = 0.6f + 0.4f * sinf((ms % 1200) * (TAU_F / 1200));   // 1.2 s pulse
        const lgfx::IFont* f = &fonts::FreeSansBold18pt7b;
        c.setFont(f);
        if (c.textWidth("SHOW TIME!") > 236) f = &fonts::FreeSansBold12pt7b;
        centerText(c, "SHOW TIME!", 162, f, dimc(col, k));
      } else {   // the net task moves on to the next show within the hour
        centerText(c, "Finding the next show", 162, &fonts::DejaVu18, TFT_LIGHTGREY);
      }
      centerText(c, info, 225, &fonts::Font2, 0xAD55);
      return true;
    }
    char buf[16];
    long days = left / 86400;
    snprintf(buf, sizeof buf, "%ld", days);
    centerText(c, buf, 160, &fonts::DejaVu56, TFT_WHITE, textdatum_t::baseline_center);
    centerText(c, days == 1 ? "day" : "days", 181, &fonts::DejaVu18, col, textdatum_t::baseline_center);
    snprintf(buf, sizeof buf, "%02ld:%02ld:%02ld", (left % 86400) / 3600, (left % 3600) / 60, left % 60);
    centerText(c, buf, 207, &fonts::DejaVu24, 0xDEFB, textdatum_t::baseline_center);
    centerText(c, info, 225, &fonts::Font2, 0xAD55);
    return true;
  }
};

// ---------------- GIF player (plays from PSRAM, draws straight to LCD) ----------------
static AnimatedGIF gif;
static int gifX, gifY;
static void gifDraw(GIFDRAW* p) {
  static uint16_t line[480];
  int w = min(p->iWidth, (int)min(lcd.width(), 480));
  int y = gifY + shiftY + p->iY + p->y;
  if (y < 0 || y >= lcd.height()) return;
  uint8_t* s = p->pPixels;
  uint16_t* pal = p->pPalette;
  if (p->ucDisposalMethod == 2) {
    for (int x = 0; x < w; x++) if (s[x] == p->ucTransparent) s[x] = p->ucBackground;
    p->ucHasTransparency = 0;
  }
  int x0 = gifX + shiftX + p->iX;
  if (!p->ucHasTransparency) {
    for (int x = 0; x < w; x++) line[x] = pal[s[x]];
    lcd.pushImage(x0, y, w, 1, line);
    return;
  }
  int x = 0;
  while (x < w) {  // push runs of opaque pixels
    while (x < w && s[x] == p->ucTransparent) x++;
    int st = x, n = 0;
    while (x < w && s[x] != p->ucTransparent) line[n++] = pal[s[x++]];
    if (n) lcd.pushImage(x0 + st, y, n, 1, line);
  }
}

struct GifApp : App {
  uint8_t* buf = nullptr;
  size_t len = 0;
  bool opened = false, stale = true, active = false;
  uint32_t nextAt = 0;
  const char* name() const override { return "GIF Player"; }
  bool direct() const override { return true; }
  void begin() override { gif.begin(BIG_ENDIAN_PIXELS); }  // LovyanGFX treats uint16_t* pixels as byte-swapped RGB565
  void reload() { stale = true; if (active) { lcd.fillScreen(TFT_BLACK); load(); forceRedraw(); } }
  void load() {
    stale = false;
    if (opened) { gif.close(); opened = false; }
    free(buf); buf = nullptr; len = 0;
    File f = LittleFS.open(GIF_PATH, "r");
    if (!f) return;
    len = f.size();
    buf = (uint8_t*)ps_malloc(len);
    if (!buf || f.read(buf, len) != len) { free(buf); buf = nullptr; len = 0; return; }
    if (gif.open(buf, len, gifDraw)) {
      opened = true;
      gifX = (lcd.width() - gif.getCanvasWidth()) / 2;
      gifY = (lcd.height() - gif.getCanvasHeight()) / 2;
    }
  }
  void enter() override {
    active = true;
    if (stale || !opened) load();
    else gif.reset();
    nextAt = 0;
    forceRedraw();
  }
  void exit() override { active = false; }
  void forceRedraw() override {
    if (opened) { gif.reset(); nextAt = 0; return; }
    lcd.fillScreen(TFT_BLACK);
    lcd.setTextColor(TFT_LIGHTGREY);
    lcd.setTextDatum(textdatum_t::middle_center);
    lcd.drawString("No GIF yet", lcd.width() / 2, lcd.height() / 2 - 12, &fonts::Font4);
    lcd.drawString("Upload one from the control page", lcd.width() / 2, lcd.height() / 2 + 16, &fonts::Font2);
  }
  void update(uint32_t now) override {
    if (stale) { lcd.fillScreen(TFT_BLACK); load(); forceRedraw(); }
    if (!opened || (int32_t)(now - nextAt) < 0) return;
    int d = 0;
    lcd.startWrite();
    int r = gif.playFrame(false, &d);
    lcd.endWrite();
    if (r <= 0) gif.reset();
    nextAt = now + max(d, 20);
  }
};

static GifApp gifApp;
static CountdownApp countdownApp;

void gifReload() { gifApp.reload(); }
void gifUnload() {
  if (gifApp.opened) { gif.close(); gifApp.opened = false; }
  free(gifApp.buf); gifApp.buf = nullptr; gifApp.len = 0;
  gifApp.stale = true;
}

App* const APPS[] = {CLOCK_APP,&gifApp, &countdownApp};
const int APP_COUNT = sizeof(APPS) / sizeof(APPS[0]);
