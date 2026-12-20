static uint32_t a3_backdrop(A3Window* w, size_t index) {
    uint32_t p = w->pixels[index];
    if (w->visual_n && (p >> 24) != 255) {
        uint32_t base = w->visuals[0].below[index];
        for (int j = 1; j <= w->visual_n; j++) {
            uint32_t q = j < w->visual_n ? w->visuals[j].below[index] : p;
            a3_blend(&base, q, q >> 24);
        }
        p = base;
    }
    unsigned a = p >> 24;
    if (a == 255) return p;
    return (a<<24) | (((((p>>16)&255)*a+127)/255)<<16) |
           (((((p>>8)&255)*a+127)/255)<<8) | (((p&255)*a+127)/255);
}

// 四个 16 位通道一起累加；半径上限 48，单通道最大为 97*255。
static uint64_t a3_lanes(uint32_t p) {
    return (p & 0xff) | ((uint64_t)(p & 0xff00)<<8) |
           ((uint64_t)(p & 0xff0000)<<16) | ((uint64_t)(p & 0xff000000)<<24);
}
static void a3_glass_box(const uint32_t* src, uint32_t* dst, int n, int step, int radius) {
    uint64_t sum = a3_lanes(src[0]) * (radius+1);
    unsigned count = radius*2+1;
    for (int j = 1; j <= radius; j++) sum += a3_lanes(src[(j < n ? j : n-1)*step]);
    for (int i = 0; i < n; i++) {
        uint64_t s = sum + UINT64_C(0x0001000100010001)*radius;
        dst[i*step] = (unsigned)(s&65535)/count | (((unsigned)(s>>16)&65535)/count<<8) |
                      (((unsigned)(s>>32)&65535)/count<<16) | ((unsigned)(s>>48)/count<<24);
        sum -= a3_lanes(src[(i > radius ? i-radius : 0)*step]);
        sum += a3_lanes(src[(i+radius+1 < n ? i+radius+1 : n-1)*step]);
    }
}

static uint32_t a3_glass_lookup(const uint32_t* data, int w, int h, float x, float y) {
    int u = a3_bound((int)(x+.5f), 0, w-1), v = a3_bound((int)(y+.5f), 0, h-1);
    uint32_t p = data[v*w+u];
    unsigned a = p >> 24;
    if (!a || a == 255) return p;
    return (a<<24) | ((((p>>16)&255)*255/a)<<16) | ((((p>>8)&255)*255/a)<<8) | ((p&255)*255/a);
}

int64_t atl_a3_glass_device(int64_t win, int64_t mode) {
    if (mode == -1) {
        int i = a3_win_index(win);
        return i < 0 ? 0 : g.wins[i].glass_device;
    }
    if (mode < 0 || mode > 3) return 0;
    if (g_glass_proc && mode != g_glass_mode) g_glass_proc(-1,0,0);
    g_glass_mode = (int)mode;
    return 1;
}

int64_t atl_a3_glass(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h, int64_t r,
                     int64_t blur, int64_t bend, int64_t tint, int64_t density, int64_t light,
                     int64_t hot_x, int64_t hot_y) {
    int i = a3_win_index(win);
    if (i < 0 || w < 1 || h < 1 || w > 65536 || h > 65536 ||
        blur < 0 || blur > 48 || bend < 0 || bend > 96 ||
        density < 0 || density > 100 || light < 0 || light > 100) return 0;
    A3Window* dst = &g.wins[i];
    if (!dst->pixels || x <= -w || y <= -h || x >= dst->canvas_w || y >= dst->canvas_h) return 0;
    if (r < 0) r = 0;
    if (r > w/2) r = w/2;
    if (r > h/2) r = h/2;
    int left = x < 0 ? 0 : (int)x, bottom = y < 0 ? 0 : (int)y;
    int right = a3_bound((int)(x+w), 0, dst->canvas_w), top = a3_bound((int)(y+h), 0, dst->canvas_h);
    int pad = (int)(blur + bend + 3);
    int x0 = left > pad ? left-pad : 0, y0 = bottom > pad ? bottom-pad : 0;
    int sw = a3_bound(right+pad, 0, dst->canvas_w)-x0;
    int sh = a3_bound(top+pad, 0, dst->canvas_h)-y0;
    size_t n = (size_t)sw*sh;
    if (!n || n > 16777216) return 0;
    size_t need = n * (blur ? 2 : 1);
    if (dst->glass_capacity < need) {
        uint32_t* mem = (uint32_t*)a3_realloc(dst->glass_scratch, need*sizeof(uint32_t));
        if (!mem) return 0;
        dst->glass_scratch = mem; dst->glass_capacity = need;
    }
    uint32_t* image = dst->glass_scratch;
    for (int row = 0; row < sh; row++) {
        size_t idx = (size_t)(dst->canvas_h-1-y0-row)*dst->canvas_w + x0;
        for (int col = 0; col < sw; col++) image[row*sw+col] = a3_backdrop(dst, idx+col);
    }
    // 小控件直接用滑窗，避免往返传输。旧 DLL、设备丢失或缺少编译器时使用同一份采样回退。
    dst->glass_device = 3;
    if (g_glass_mode != 3 && (g_glass_mode || (size_t)(right-left)*(top-bottom) >= 32768)) {
        if (!g_glass_proc && a3_backend_dll_load())
            g_glass_proc = (A3GlassProc)GetProcAddress(g_a3b_dll,"a3b_glass");
        if (g_glass_proc) {
            A3Glass p = {sw,sh,(int)x-x0,(int)y-y0,(int)w,(int)h,(int)r,(int)bend,
                (int)tint,(int)density,(int)light,(int)blur,-1,-1,0,0};
            if (hot_x >= x0 && hot_x < x0+sw && hot_y >= y0 && hot_y < y0+sh) {
                p.hot_x=(int)hot_x-x0; p.hot_y=(int)hot_y-y0;
            }
            int result = g_glass_proc(g_glass_mode == 2 ? 2 : 1,&p,image);
            if (result > 0) {
                dst->glass_device = result;
                for (int py = bottom; py < top; py++) {
                    const uint32_t* row = image+(py-y0)*sw;
                    for (int px = left; px < right; px++) {
                        uint32_t pixel = row[px-x0];
                        if (pixel>>24) a3_put(dst,px,py,pixel&0xffffff,pixel>>24);
                    }
                }
                return 1;
            }
        }
    }
    // 两次可分离滑窗，模糊半径不会给每个像素附加一次邻域遍历。
    for (int radius = (int)(blur+1)/2, pass = 0; pass < 2 && radius; pass++, radius = (int)blur/2) {
        for (int j = 0; j < sh; j++) a3_glass_box(image+j*sw, image+n+j*sw, sw, 1, radius);
        for (int k = 0; k < sw; k++) a3_glass_box(image+n+k, image+k, sh, sw, radius);
    }
    float band = a3_bound((int)(r*3/4+4), 4, 38);
    float power = light * .01f;
    for (int py = bottom; py < top; py++) {
        for (int px = left; px < right; px++) {
            float u = px-x+.5f-w*.5f, v = py-y+.5f-h*.5f;
            float a = (u < 0 ? -u : u)-w*.5f+r, b = (v < 0 ? -v : v)-h*.5f+r;
            float nx = 0, ny = 0, d;
            if (a > 0 && b > 0) {
                float len = sqrtf(a*a+b*b);
                nx = a/len; ny = b/len; d = len-r;
            } else if (a > b) { nx = 1; d = a-r; }
            else { ny = 1; d = b-r; }
            if (d >= .5f) continue;
            if (u < 0) nx = -nx;
            if (v < 0) ny = -ny;
            float rim = a3_saturate(1+d/band);
            float offset = bend * rim * rim;
            float sx = px-x0 - nx*offset, sy = py-y0 - ny*offset;
            uint32_t p = a3_glass_lookup(image, sw, sh, sx, sy);
            if (offset > 1 && (p>>24) == 255) {
                float split = offset * .105f;
                uint32_t red = a3_glass_lookup(image,sw,sh,sx-nx*split,sy-ny*split);
                uint32_t blue = a3_glass_lookup(image,sw,sh,sx+nx*split,sy+ny*split);
                if ((red>>24)==255 && (blue>>24)==255)
                    p = (p&0xff00ff00) | (red&0xff0000) | (blue&255);
            }
            if (density) a3_blend(&p, (uint32_t)tint, (int)((density*255+50)/100));
            if (light) {
                float incidence = (ny*.8f - nx*.6f);
                float edge = a3_saturate(1.85f+d);
                float shine = .045f + .08f*(v/h+.5f) + rim*rim*(.12f+.13f*incidence)
                            + edge*(.32f+.58f*incidence*incidence+.18f*incidence);
                if (hot_x >= 0 && hot_y >= 0) {
                    float hx = px-(float)hot_x, hy = py-(float)hot_y;
                    shine += (.29f + .55f*rim) / (1+(hx*hx+hy*hy)*.00028f);
                }
                a3_blend(&p, 0xffffff, (int)(255*a3_saturate(shine*power)));
            }
            a3_put(dst, px, py, p & 0xffffff, (int)((p>>24)*a3_saturate(.5f-d)+.5f));
        }
    }
    return 1;
}
