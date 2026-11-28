// Easter egg: the GG logo spinning like a thick coin (the back face is the mirror image).
// Not in the APPS list, so tilting never lands on it. The control page shows it with eggShow(true)
// (cmd "gg"); switching to any app, by tilt or from the page, ends it. See main.cpp.
#include <math.h>
#include "../core.h"
#include "gg.h"   // GG_SIZE, GG_PX: byte-swapped RGB565, 0 = see-through

static inline uint16_t swap16(uint16_t v) { return (v >> 8) | (v << 8); }

// hsl(38deg, 30%, l) as byte-swapped RGB565, the coin's rim (same tone as the page preview)
static uint16_t rimColor(float l) {
  float c = (1 - fabsf(2 * l - 1)) * .3f, x = c * .633f, m = l - c / 2;
  uint8_t r = (c + m) * 255, g = (x + m) * 255, b = m * 255;
  return swap16(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Darken a byte-swapped RGB565 pixel by k/256
static inline uint16_t shade(uint16_t p, uint32_t k) {
  uint16_t v = swap16(p);
  uint32_t r = ((v >> 11) * k) >> 8, g = (((v >> 5) & 63) * k) >> 8, b = ((v & 31) * k) >> 8;
  return swap16((r << 11) | (g << 5) | b);
}

struct GgApp : App {
  uint32_t t0 = 0;
  const char* name() const override { return "GG"; }
  void enter() override { t0 = millis(); }
  void forceRedraw() override {}   // redrawn every frame anyway
  bool draw(LGFX_Sprite& c) override {
    const int W = c.width(), H = c.height(), HALF = GG_SIZE / 2;
    const float t = (millis() - t0) / 1000.f, a = t * 2.1f, co = cosf(a), si = sinf(a);
    float grow = fminf(1, t / .7f); grow = 1 - powf(1 - grow, 3);   // ease out
    const float R = HALF * grow, T = 12 * grow;
    c.fillScreen(TFT_BLACK);
    if (R < 2) return true;

    const float ac = fmaxf(.015f, fabsf(co)), rx = R * ac;
    const float off = T * .5f * si;                     // where the front face sits, left/right of centre
    const float faceOff = co >= 0 ? off : -off;         // the face pointing at the viewer
    const float rimHalf = fabsf(off);
    const float sxk = HALF / (R * (co >= 0 ? ac : -ac)); // source px per screen px; negative = mirrored back
    const float syk = HALF / R;
    const uint32_t k = (uint32_t)(256 * (1 - .4f * (1 - ac)));   // darker as it turns edge-on
    const uint16_t rim = rimColor((58 + 22 * ac) / 100.f);
    const int cx = W / 2, cy = H / 2 + (int)lroundf(sinf(t * 2 * PI / 2.4f) * 4);
    uint16_t* buf = (uint16_t*)c.getBuffer();
    if (!buf) return false;

    for (int dy = -(int)R; dy <= (int)R; dy++) {
      const int y = cy + dy;
      if (y < 0 || y >= H) continue;
      const float q = 1 - (dy / R) * (dy / R);
      if (q <= 0) continue;
      const float hw = rx * sqrtf(q);
      uint16_t* row = buf + y * W;
      // Rim: the union of the coin's slices from back face to front face on this row
      int x0 = max(0, cx + (int)lroundf(-hw - rimHalf)), x1 = min(W - 1, cx + (int)lroundf(hw + rimHalf));
      for (int x = x0; x <= x1; x++) row[x] = rim;
      // Face
      const int sy = constrain(HALF + (int)(dy * syk), 0, GG_SIZE - 1);
      const uint16_t* src = GG_PX + sy * GG_SIZE;
      x0 = max(0, cx + (int)lroundf(faceOff - hw)); x1 = min(W - 1, cx + (int)lroundf(faceOff + hw));
      for (int x = x0; x <= x1; x++) {
        const int sx = constrain(HALF + (int)((x - cx - faceOff) * sxk), 0, GG_SIZE - 1);
        const uint16_t p = src[sx];
        row[x] = (k >= 256 || !p) ? p : shade(p, k);
      }
    }
    return true;
  }
};

static GgApp ggApp;
extern App* const GG_APP = &ggApp;   // extern: a namespace-scope const is otherwise file-local
