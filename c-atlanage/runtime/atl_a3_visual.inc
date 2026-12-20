// 一个控件及其子树只合成一次。沿用画布坐标，按实际写入范围清理并复用每层内存。
int64_t atl_a3_visual_push(int64_t win) {
    int i = a3_win_index(win);
    if (i < 0) return 0;
    A3Window* w = &g.wins[i];
    size_t count = (size_t)w->canvas_w * w->canvas_h;
    if (!w->pixels || !count || w->visual_n >= A3_VISUAL_DEPTH ||
        count > 33554432u / (w->visual_n + 1)) return 0;
    if (!w->visuals) w->visuals = (A3Visual*)a3_alloc(A3_VISUAL_DEPTH * sizeof(A3Visual));
    if (!w->visuals) return 0;
    A3Visual* v = &w->visuals[w->visual_n];
    if (!v->surface) v->surface = (uint32_t*)a3_alloc(count * sizeof(uint32_t));
    if (!v->surface) return 0;
    v->below = w->pixels; w->pixels = v->surface;
    v->x0 = w->canvas_w; v->y0 = w->canvas_h; v->x1 = v->y1 = 0;
    v->clip_n = w->clip_n; v->mask_n = w->pclip_n; v->blend = w->blend_mode;
    a3_memcpy(v->clips, w->clips, sizeof(v->clips));
    a3_memcpy(v->masks, w->pclip, sizeof(v->masks));
    w->clip_n = 1; w->pclip_n = 0; w->blend_mode = 0;
    a3_memset(w->pclip, 0, sizeof(w->pclip));
    w->visual_n++;
    return 1;
}

static int a3_bound(int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }

// 双线性采样使用预乘权重，避免透明像素给文字和圆角带来黑边。
static uint32_t a3_visual_sample(A3Window* w, A3Visual* v, float x, float y) {
    int ix = (int)x, iy = (int)y;
    if (ix > x) ix--;
    if (iy > y) iy--;
    int fx = (int)((x - ix) * 256), fy = (int)((y - iy) * 256);
    unsigned a = 0, r = 0, g = 0, b = 0;
    for (int j = 0; j <= 1; j++) {
        if (iy+j < v->y0 || iy+j >= v->y1) continue;
        size_t row = (size_t)(w->canvas_h - 1 - iy - j) * w->canvas_w;
        for (int k = 0; k <= 1; k++) {
            if (ix+k < v->x0 || ix+k >= v->x1) continue;
            uint32_t p = v->surface[row + ix + k];
            unsigned f = (p >> 24) * (k ? fx : 256-fx) * (j ? fy : 256-fy);
            a += f; r += f * ((p>>16)&255); g += f * ((p>>8)&255); b += f * (p&255);
        }
    }
    if (!a) return 0;
    return (((a+32768)>>16)<<24) | ((r/a)<<16) | ((g/a)<<8) | (b/a);
}

// 中心使用二倍坐标保留奇数尺寸的半像素；缩放单位为千分之一。
int64_t atl_a3_visual_pop(int64_t win, int64_t cx2, int64_t cy2, int64_t scale,
                          int64_t dx, int64_t dy, int64_t alpha) {
    int i = a3_win_index(win);
    if (i < 0 || !g.wins[i].visual_n) return 0;
    A3Window* w = &g.wins[i];
    A3Visual* v = a3_restore_visual(w);
    if (v->x1 <= v->x0 || v->y1 <= v->y0) return 1;
    if (alpha > 255) alpha = 255;
    if (scale > 8000) scale = 8000;
    if (scale > 0 && alpha > 0 && cx2 >= -1000000 && cx2 <= 1000000 &&
        cy2 >= -1000000 && cy2 <= 1000000 && dx >= -1000000 && dx <= 1000000 &&
        dy >= -1000000 && dy <= 1000000) {
        float s = (float)scale / 1000.f;
        float ox = dx + cx2 * .5f * (1-s), oy = dy + cy2 * .5f * (1-s);
        int x0 = a3_bound((int)(ox + (v->x0-1)*s)-1, 0, w->canvas_w);
        int y0 = a3_bound((int)(oy + (v->y0-1)*s)-1, 0, w->canvas_h);
        int x1 = a3_bound((int)(ox + (v->x1+1)*s)+1, 0, w->canvas_w);
        int y1 = a3_bound((int)(oy + (v->y1+1)*s)+1, 0, w->canvas_h);
        for (int y = y0; y < y1; y++) {
            float sy = (y+.5f-oy)/s-.5f;
            for (int x = x0; x < x1; x++) {
                uint32_t p;
                if (scale == 1000) {
                    if (x-dx < v->x0 || x-dx >= v->x1 || y-dy < v->y0 || y-dy >= v->y1) continue;
                    p = v->surface[(size_t)(w->canvas_h-1-y+dy)*w->canvas_w + (x-dx)];
                } else p = a3_visual_sample(w, v, (x+.5f-ox)/s-.5f, sy);
                if (p >> 24) a3_put(w, x, y, p & 0xffffff, (int)(((p>>24)*alpha+127)/255));
            }
        }
    }
    for (int y = v->y0; y < v->y1; y++) {
        size_t row = (size_t)(w->canvas_h-1-y)*w->canvas_w;
        a3_memset(v->surface + row + v->x0, 0, (size_t)(v->x1-v->x0)*4);
    }
    return 1;
}
