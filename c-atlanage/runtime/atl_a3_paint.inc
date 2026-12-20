// 与路径填充共用 a3_put：矩形裁剪、路径掩码和混合模式同样适用。
typedef struct { float position; uint32_t color; } A3GradientStop;
static A3GradientStop g_stops[32];
static int g_stop_count;

int64_t a3_gradient_stop(int64_t position, int64_t color) {
    if (position == -1) { g_stop_count = 0; return 1; }
    if (position < 0 || position > 1000 || g_stop_count == 32) return 0;
    float t = position / 1000.f;
    if (g_stop_count && g_stops[g_stop_count - 1].position > t) return 0;
    g_stops[g_stop_count++] = (A3GradientStop){t, (uint32_t)color};
    return 1;
}

static uint32_t a3_gradient_at(float t) {
    int lo = 0, hi = g_stop_count;
    if (t < g_stops[0].position) return g_stops[0].color;
    while (hi - lo > 1) {
        int mid = (hi + lo) / 2;
        if (t < g_stops[mid].position) hi = mid; else lo = mid;
    }
    if (hi == g_stop_count) return g_stops[lo].color;
    A3GradientStop a = g_stops[lo], b = g_stops[hi];
    return a3_lerp_color(a.color, b.color, (t - a.position) / (b.position - a.position));
}

// 像素中心到圆角矩形的有符号距离。负值在内侧；直边不需要开方。
static float a3_round_distance(int px, int py, int w, int h, int r) {
    float dx = (float)r - (float)(px < w - px ? px : w - 1 - px) - .5f;
    float dy = (float)r - (float)(py < h - py ? py : h - 1 - py) - .5f;
    return ((dx > 0 && dy > 0) ? sqrtf(dx * dx + dy * dy) : (dx > dy ? dx : dy)) - r;
}

static float a3_saturate(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

static int64_t a3_paint_round(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h,
        int64_t r, uint32_t top, int64_t bottom, int64_t alpha, int64_t stroke, int64_t width, int blur) {
    int i = a3_win_index(win);
    if (i < 0 || w <= 0 || h <= 0 || w > 65536 || h > 65536 || alpha <= 0) return 0;
    A3Window* dst = &g.wins[i];
    if (x < -w - blur || y < -h - blur || x >= dst->canvas_w + blur || y >= dst->canvas_h + blur) return 0;
    if (alpha > 255) alpha = 255;
    if (r < 0) r = 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int x0 = x - blur < 0 ? -x : -blur, y0 = y - blur < 0 ? -y : -blur;
    int x1 = x + w + blur > dst->canvas_w ? dst->canvas_w - x : w + blur;
    int y1 = y + h + blur > dst->canvas_h ? dst->canvas_h - y : h + blur;
    for (int row = y0; row < y1; ++row) {
        uint32_t fill = bottom < 0 || h == 1 ? top :
            a3_lerp_color((uint32_t)bottom, top, (float)row / (float)(h - 1));
        for (int col = x0; col < x1; ++col) {
            float d = a3_round_distance(col, row, w, h, r);
            uint32_t color = fill;
            float cov = a3_saturate(.5f - d);
            if (blur) {
                float t = a3_saturate(.5f - d / (2.f * blur));
                cov = t * t * (3 - 2 * t);
            } else if (stroke >= 0 && width > 0) {
                color = a3_lerp_color(fill, (uint32_t)stroke, a3_saturate(d + width + .5f));
            }
            if (cov > 0) a3_put(dst, x + col, y + row, color, (int)(cov * alpha + .5f));
        }
    }
    return 1;
}

int64_t a3_surface(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r,
                   int64_t top, int64_t bottom, int64_t alpha, int64_t stroke, int64_t width) {
    return a3_paint_round(win, x, y, w, h, r, (uint32_t)top, bottom, alpha, stroke, width, 0);
}
int64_t a3_shadow(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r,
                  int64_t blur, int64_t color, int64_t alpha) {
    if (blur < 1 || blur > 256) return 0;
    return a3_paint_round(win, x, y, w, h, r, (uint32_t)color, -1, alpha, -1, 0, (int)blur);
}
