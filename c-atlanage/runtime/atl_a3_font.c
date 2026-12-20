// AUI3 字体解析与字形光栅化。
#include "atl_a3_font.h"

// 内存挂钩
static void* (*g_malloc)(size_t) = 0;
static void  (*g_free)(void*) = 0;

#ifdef A3F_USE_A3_HEAP
extern void* a3_alloc(size_t);
extern void  a3_free(void*);
#endif

static void* f_malloc(size_t n) {
    if (g_malloc) return g_malloc(n);
#ifdef A3F_USE_A3_HEAP
    return a3_alloc(n);
#else
    {
        extern void* malloc(size_t);
        return malloc(n);
    }
#endif
}

static void f_free(void* p) {
    if (!p) return;
    if (g_free) { g_free(p); return; }
#ifdef A3F_USE_A3_HEAP
    a3_free(p);
#else
    {
        extern void free(void*);
        free(p);
    }
#endif
}

void a3f_set_alloc(void* (*malloc_fn)(size_t), void (*free_fn)(void*)) {
    g_malloc = malloc_fn;
    g_free = free_fn;
}

// 诊断
static char g_errbuf[160] = "ok";
static const char* g_err = "ok";

const char* a3f_last_error(void) { return g_err; }

static int fail(const char* msg) {
    int i = 0;
    while (msg[i] && i < 150) { g_errbuf[i] = msg[i]; i++; }
    g_errbuf[i] = 0;
    g_err = g_errbuf;
    return 0;
}

// 常量
#define A3F_CACHE_SLOTS   1024
#define A3F_PROBE_MAX     8
#define A3F_MAX_EDGES     4096
#define A3F_MAX_POINTS    4096
#define A3F_MAX_CONTOURS  64
#define A3F_SUB_ROWS      5      // 纵向子扫描数
#define A3F_MAX_GLYPH_PX  512
#define A3F_COMPOSITE_DEPTH 4
#define A3F_MAX_FD        32      // CFF Font DICT 上限
#define A3F_SUBR_DEPTH    10      // subr 递归上限
#define A3F_STACK_MAX     48      // Type2 操作数栈
#define A3F_CUBIC_DEPTH   16      // 三次曲线细分上限

// glyf 复合字形标志
#define CF_ARG_WORDS      0x0001
#define CF_ARGS_XY        0x0002
#define CF_HAVE_SCALE     0x0008
#define CF_MORE           0x0020
#define CF_HAVE_XY_SCALE  0x0040
#define CF_HAVE_2X2       0x0080

// 越界安全的 big-endian 读取
typedef struct {
    const unsigned char* b;
    size_t n;
} Blob;

static unsigned rd8(Blob s, size_t o) {
    return (o < s.n) ? (unsigned)s.b[o] : 0u;
}

static unsigned rd16(Blob s, size_t o) {
    if (o + 1 >= s.n) return 0u;
    return ((unsigned)s.b[o] << 8) | (unsigned)s.b[o + 1];
}

static int rd16s(Blob s, size_t o) {
    unsigned v = rd16(s, o);
    return (v & 0x8000u) ? (int)v - 65536 : (int)v;
}

static unsigned long rd32(Blob s, size_t o) {
    if (o + 3 >= s.n) return 0ul;
    return ((unsigned long)s.b[o] << 24) | ((unsigned long)s.b[o + 1] << 16) |
           ((unsigned long)s.b[o + 2] << 8) | (unsigned long)s.b[o + 3];
}

// 字形缓存
typedef struct {
    unsigned key_cp;
    int      key_px;
    int      used;        // 0 = 空槽
    unsigned tick;
    A3GLYPH  g;
} A3Slot;

struct A3FONT {
    Blob data;

    uint32_t off_glyf, len_glyf;
    uint32_t off_loca, len_loca;
    uint32_t off_hmtx, len_hmtx;
    uint32_t off_cmap;
    uint32_t off_head, off_hhea, off_maxp;

    uint32_t numGlyphs;
    int      longLoca;
    uint32_t unitsPerEm;
    int      ascender, descender, lineGap;
    uint32_t numHMetrics;
    uint32_t cmapSub;      // 选中的 cmap 子表偏移（相对文件）
    int      cmapFormat;
    int      isGlyf;       // 1 = glyf/loca；0 = CFF
    int      isCff;        // 1 = CFF（含 CID-keyed）

    // CFF
    uint32_t cffBase;             // CFF 表在文件里的起点：DICT 里的偏移都是相对它的
    uint32_t cffCharStrings;      // CharStrings INDEX 的文件偏移
    uint32_t cffCSN;              // INDEX 里的字形数
    uint32_t cffGSubrs;           // Global Subrs INDEX 偏移
    uint32_t cffGSubrsN;
    uint32_t cffFDSelect;         // FDSelect 偏移（0 = 无，单 FD）
    int      cffFDSelectFmt;
    int      nFD;                 // Font DICT 个数（非 CID 时为 1）
    uint32_t fdSubrs[A3F_MAX_FD]; // 每个 FD 的局部 Subrs INDEX 偏移
    uint32_t fdSubrsN[A3F_MAX_FD];

    A3Slot   slots[A3F_CACHE_SLOTS];
    unsigned tick;
    int      cacheBytes, cacheCount;

    char     info[96];
};

// 表目录
static int find_table(Blob f, const char tag[4], uint32_t* off, uint32_t* len) {
    unsigned n = rd16(f, 4);
    unsigned i;
    if (n == 0 || n > 512) return 0;
    for (i = 0; i < n; i++) {
        size_t rec = 12 + (size_t)i * 16;
        if (rec + 16 > f.n) return 0;
        if (f.b[rec] == (unsigned char)tag[0] && f.b[rec + 1] == (unsigned char)tag[1] &&
            f.b[rec + 2] == (unsigned char)tag[2] && f.b[rec + 3] == (unsigned char)tag[3]) {
            *off = (uint32_t)rd32(f, rec + 8);
            *len = (uint32_t)rd32(f, rec + 12);
            if ((size_t)*off > f.n) return 0;
            return 1;
        }
    }
    return 0;
}

// cmap
// 选子表：优先 (3,10) 格式12，其次 (3,1) 格式4，再退任何 Unicode。
static int pick_cmap(Blob f, uint32_t cmapOff, uint32_t* sub, int* fmt) {
    unsigned n = rd16(f, cmapOff + 2);
    unsigned i;
    int best = -1;
    uint32_t bestOff = 0;
    int bestFmt = 0;
    if (n == 0 || n > 64) return 0;
    for (i = 0; i < n; i++) {
        size_t rec = (size_t)cmapOff + 4 + (size_t)i * 8;
        unsigned plat = rd16(f, rec);
        unsigned enc = rd16(f, rec + 2);
        uint32_t so = cmapOff + (uint32_t)rd32(f, rec + 4);
        unsigned format = rd16(f, so);
        int score = -1;
        if (format != 4 && format != 12) continue;
        if (plat == 3 && enc == 10) score = 100;
        else if (plat == 0 && format == 12) score = 90;
        else if (plat == 3 && enc == 1) score = 80;
        else if (plat == 0) score = 70;
        else if (plat == 3 && enc == 0) score = 20;   // symbol
        if (score > best) { best = score; bestOff = so; bestFmt = (int)format; }
    }
    if (best < 0) return 0;
    *sub = bestOff;
    *fmt = bestFmt;
    return 1;
}

static uint32_t cmap_lookup(A3FONT* fa, unsigned cp) {
    Blob f = fa->data;
    uint32_t so = fa->cmapSub;
    if (fa->cmapFormat == 4) {
        unsigned segX2 = rd16(f, so + 6);
        unsigned seg = segX2 / 2;
        size_t endOff = (size_t)so + 14;
        size_t startOff = endOff + segX2 + 2;
        size_t deltaOff = startOff + segX2;
        size_t rangeOff = deltaOff + segX2;
        unsigned i;
        if (seg == 0 || seg > 20000) return 0;
        for (i = 0; i < seg; i++) {
            unsigned end = rd16(f, endOff + i * 2);
            if (cp > end) continue;
            {
                unsigned start = rd16(f, startOff + i * 2);
                if (cp < start) return 0;
                {
                    int delta = rd16s(f, deltaOff + i * 2);
                    unsigned ro = rd16(f, rangeOff + i * 2);
                    if (ro == 0) return (uint32_t)((int)cp + delta) & 0xFFFFu;
                    {
                        size_t addr = rangeOff + i * 2 + ro + (cp - start) * 2;
                        unsigned g = rd16(f, addr);
                        if (g == 0) return 0;
                        return (uint32_t)((int)g + delta) & 0xFFFFu;
                    }
                }
            }
        }
        return 0;
    }
    if (fa->cmapFormat == 12) {
        unsigned long nGroups = rd32(f, so + 12);
        unsigned long lo = 0, hi;
        if (nGroups == 0 || nGroups > 100000ul) return 0;
        hi = nGroups;
        while (lo < hi) {
            unsigned long mid = (lo + hi) / 2;
            size_t g = (size_t)so + 16 + (size_t)mid * 12;
            unsigned long sc = rd32(f, g);
            unsigned long ec = rd32(f, g + 4);
            if (cp < sc) { hi = mid; continue; }
            if (cp > ec) { lo = mid + 1; continue; }
            return (uint32_t)(rd32(f, g + 8) + (cp - sc));
        }
        return 0;
    }
    return 0;
}

// 轮廓收集
typedef struct {
    float x, y;
    int   on;
} Pt;

typedef struct {
    Pt   pts[A3F_MAX_POINTS];
    int  n;
    int  contourStart[A3F_MAX_CONTOURS];
    int  nContours;
    int  overflow;
} Outline;

static int glyph_offset(A3FONT* fa, uint32_t gid, uint32_t* off, uint32_t* len) {
    Blob f = fa->data;
    if (gid >= fa->numGlyphs) return 0;
    if (fa->longLoca) {
        uint32_t a = (uint32_t)rd32(f, fa->off_loca + (size_t)gid * 4);
        uint32_t b = (uint32_t)rd32(f, fa->off_loca + (size_t)gid * 4 + 4);
        if (b < a) return 0;
        *off = fa->off_glyf + a;
        *len = b - a;
    } else {
        unsigned a = rd16(f, fa->off_loca + (size_t)gid * 2);
        unsigned b = rd16(f, fa->off_loca + (size_t)gid * 2 + 2);
        if (b < a) return 0;
        *off = fa->off_glyf + (uint32_t)a * 2;
        *len = (uint32_t)(b - a) * 2;
    }
    return 1;
}

static void outline_add(Outline* o, float x, float y, int on) {
    if (o->n >= A3F_MAX_POINTS) { o->overflow = 1; return; }
    o->pts[o->n].x = x;
    o->pts[o->n].y = y;
    o->pts[o->n].on = on;
    o->n++;
}

// 读一个字形到 Outline（递归处理复合字形）。变换 (a,b,c,d) 与平移 (dx,dy) 已作用于字体单位坐标。
static int load_glyph(A3FONT* fa, uint32_t gid, Outline* o, int depth,
                      float a, float b, float c, float d, float dx, float dy);

static int load_composite(A3FONT* fa, Blob g, size_t start, uint32_t gid, Outline* o, int depth,
                          float a, float b, float c, float d, float dx, float dy) {
    size_t p = start + 10;   // 跳过 numberOfContours(2) + bbox(8)
    unsigned flags;
    (void)gid;
    do {
        unsigned comp;
        int   arg1, arg2;
        float la = 1.0f, lb = 0.0f, lc = 0.0f, ld = 1.0f;
        float tx, ty, na, nb, nc, nd, ndx, ndy;
        flags = rd16(g, p);
        comp = rd16(g, p + 2);
        p += 4;
        if (flags & CF_ARG_WORDS) {
            if (flags & CF_ARGS_XY) {
                arg1 = rd16s(g, p); arg2 = rd16s(g, p + 2);
            } else {
                arg1 = (int)rd16(g, p); arg2 = (int)rd16(g, p + 2);
            }
            p += 4;
        } else {
            if (flags & CF_ARGS_XY) {
                arg1 = (int)(signed char)rd8(g, p);
                arg2 = (int)(signed char)rd8(g, p + 1);
            } else {
                arg1 = (int)rd8(g, p);
                arg2 = (int)rd8(g, p + 1);
            }
            p += 2;
        }
        if (flags & CF_HAVE_SCALE) {
            la = ld = (float)rd16s(g, p) / 16384.0f;
            p += 2;
        } else if (flags & CF_HAVE_XY_SCALE) {
            la = (float)rd16s(g, p) / 16384.0f;
            ld = (float)rd16s(g, p + 2) / 16384.0f;
            p += 4;
        } else if (flags & CF_HAVE_2X2) {
            la = (float)rd16s(g, p) / 16384.0f;
            lb = (float)rd16s(g, p + 2) / 16384.0f;
            lc = (float)rd16s(g, p + 4) / 16384.0f;
            ld = (float)rd16s(g, p + 6) / 16384.0f;
            p += 8;
        }
        // 只支持 XY 偏移（按点到点对齐的用法极少，直接当 0）
        tx = (flags & CF_ARGS_XY) ? (float)arg1 : 0.0f;
        ty = (flags & CF_ARGS_XY) ? (float)arg2 : 0.0f;

        // 组合变换：先局部，再外层
        na = a * la + c * lb;
        nb = b * la + d * lb;
        nc = a * lc + c * ld;
        nd = b * lc + d * ld;
        ndx = a * tx + c * ty + dx;
        ndy = b * tx + d * ty + dy;

        if (depth >= A3F_COMPOSITE_DEPTH) return fail("复合字形递归过深");
        if (!load_glyph(fa, comp, o, depth + 1, na, nb, nc, nd, ndx, ndy)) return 0;
    } while (flags & CF_MORE);
    return 1;
}

static int load_simple(Blob g, size_t start, int nContours, Outline* o,
                       float a, float b, float c, float d, float dx, float dy) {
    size_t p = start + 10;
    int   i;
    int   nPts;
    int   base = o->n;          // 本字形第一个点在 outline 里的下标
    int   endPts[A3F_MAX_CONTOURS];
    unsigned char flags[A3F_MAX_POINTS];
    int   xs[A3F_MAX_POINTS];
    int   ys[A3F_MAX_POINTS];
    int   x = 0, y = 0;
    unsigned insLen;

    if (nContours <= 0 || nContours > A3F_MAX_CONTOURS) return fail("轮廓数越界");
    if (o->nContours + nContours > A3F_MAX_CONTOURS) return fail("轮廓总数越界");

    for (i = 0; i < nContours; i++) {
        endPts[i] = (int)rd16(g, p + (size_t)i * 2);
        if (endPts[i] < 0 || endPts[i] + 1 > A3F_MAX_POINTS) return fail("点数越界");
        if (i > 0 && endPts[i] <= endPts[i - 1]) return fail("endPts 非递增");
    }
    p += (size_t)nContours * 2;
    insLen = rd16(g, p);
    p += 2 + insLen;

    nPts = endPts[nContours - 1] + 1;

    // 每个轮廓的起点：base + (上一个 endPt + 1)
    for (i = 0; i < nContours; i++) {
        o->contourStart[o->nContours++] = base + ((i == 0) ? 0 : endPts[i - 1] + 1);
    }

    // flags
    i = 0;
    while (i < nPts) {
        unsigned fl = rd8(g, p++);
        flags[i++] = (unsigned char)fl;
        if (fl & 8) {   // REPEAT
            unsigned rep = rd8(g, p++);
            while (rep-- > 0 && i < nPts) flags[i++] = (unsigned char)fl;
        }
    }
    // x
    for (i = 0; i < nPts; i++) {
        unsigned fl = flags[i];
        if (fl & 2) {   // X_SHORT
            unsigned v = rd8(g, p++);
            x += (fl & 16) ? (int)v : -(int)v;
        } else if (!(fl & 16)) {
            x += rd16s(g, p);
            p += 2;
        }
        xs[i] = x;
    }
    // y
    for (i = 0; i < nPts; i++) {
        unsigned fl = flags[i];
        if (fl & 4) {   // Y_SHORT
            unsigned v = rd8(g, p++);
            y += (fl & 32) ? (int)v : -(int)v;
        } else if (!(fl & 32)) {
            y += rd16s(g, p);
            p += 2;
        }
        ys[i] = y;
    }
    // 变换到外层坐标系
    for (i = 0; i < nPts; i++) {
        float fx = (float)xs[i], fy = (float)ys[i];
        outline_add(o, a * fx + c * fy + dx, b * fx + d * fy + dy, flags[i] & 1);
    }
    return 1;
}

static int load_glyph(A3FONT* fa, uint32_t gid, Outline* o, int depth,
                      float a, float b, float c, float d, float dx, float dy) {
    uint32_t go, gl;
    Blob g;
    int nContours;
    if (!glyph_offset(fa, gid, &go, &gl)) return fail("字形索引越界");
    if (gl == 0) return 1;   // 空字形（空格之类）
    if ((size_t)go + 10 > fa->data.n) return fail("字形偏移越界");
    g.b = fa->data.b + go;
    g.n = gl;
    nContours = rd16s(g, 0);
    if (nContours >= 0) {
        return load_simple(g, 0, nContours, o, a, b, c, d, dx, dy);
    }
    return load_composite(fa, g, 0, gid, o, depth, a, b, c, d, dx, dy);
}

// 二次贝塞尔展平 + 边表
typedef struct {
    float x0, y0, x1, y1;
} Edge;

typedef struct {
    Edge e[A3F_MAX_EDGES];
    int  n;
    int  overflow;
} EdgeList;

static void edge_add(EdgeList* el, float x0, float y0, float x1, float y1) {
    // 一旦丢掉水平边，一条纯水平线的路径就会变成 0 条边，描边直接失效。
    if (el->n >= A3F_MAX_EDGES) { el->overflow = 1; return; }
    el->e[el->n].x0 = x0; el->e[el->n].y0 = y0;
    el->e[el->n].x1 = x1; el->e[el->n].y1 = y1;
    el->n++;
}

// 以"离弦距离 < tol"为判据细分二次贝塞尔
static void flatten_quad(EdgeList* el, float x0, float y0, float cx, float cy, float x1, float y1) {
    float dx = x0 - 2.0f * cx + x1;
    float dy = y0 - 2.0f * cy + y1;
    float d2 = dx * dx + dy * dy;
    if (d2 < 0.04f) {
        edge_add(el, x0, y0, x1, y1);
        return;
    }
    {
        float mx0 = (x0 + cx) * 0.5f, my0 = (y0 + cy) * 0.5f;
        float mx1 = (cx + x1) * 0.5f, my1 = (cy + y1) * 0.5f;
        float mx = (mx0 + mx1) * 0.5f, my = (my0 + my1) * 0.5f;
        flatten_quad(el, x0, y0, mx0, my0, mx, my);
        flatten_quad(el, mx, my, mx1, my1, x1, y1);
    }
}

static void build_edges(Outline* o, float scale, EdgeList* el) {
    int ci;
    for (ci = 0; ci < o->nContours; ci++) {
        int s = o->contourStart[ci];
        int e = (ci + 1 < o->nContours) ? o->contourStart[ci + 1] : o->n;
        int cnt = e - s;
        int k, firstOn = -1, startIdx, n;
        float sx, sy, px, py, ctrlX = 0.0f, ctrlY = 0.0f;
        int haveCtrl = 0;
        if (cnt < 1) continue;
        for (k = 0; k < cnt; k++) {
            if (o->pts[s + k].on) { firstOn = k; break; }
        }
        if (firstOn < 0) {
            // 全 off：从首末点中点起笔
            sx = (o->pts[s].x + o->pts[s + cnt - 1].x) * 0.5f;
            sy = (o->pts[s].y + o->pts[s + cnt - 1].y) * 0.5f;
            startIdx = 0;
        } else {
            sx = o->pts[s + firstOn].x;
            sy = o->pts[s + firstOn].y;
            startIdx = (firstOn + 1) % cnt;
        }
        px = sx; py = sy;
        for (n = 0; n < cnt; n++) {
            int idx = (startIdx + n) % cnt;
            float qx = o->pts[s + idx].x;
            float qy = o->pts[s + idx].y;
            if (o->pts[s + idx].on) {
                if (haveCtrl) {
                    flatten_quad(el, px * scale, py * scale, ctrlX * scale, ctrlY * scale,
                                 qx * scale, qy * scale);
                } else {
                    edge_add(el, px * scale, py * scale, qx * scale, qy * scale);
                }
                px = qx; py = qy;
                haveCtrl = 0;
            } else {
                if (haveCtrl) {
                    // 两个连续 off：用中点作为曲线终点
                    float mx = (ctrlX + qx) * 0.5f;
                    float my = (ctrlY + qy) * 0.5f;
                    flatten_quad(el, px * scale, py * scale, ctrlX * scale, ctrlY * scale,
                                 mx * scale, my * scale);
                    px = mx; py = my;
                }
                ctrlX = qx; ctrlY = qy;
                haveCtrl = 1;
            }
        }
        // 收尾回到起点
        if (haveCtrl) {
            flatten_quad(el, px * scale, py * scale, ctrlX * scale, ctrlY * scale,
                         sx * scale, sy * scale);
        } else if (px != sx || py != sy) {
            edge_add(el, px * scale, py * scale, sx * scale, sy * scale);
        }
    }
}

// 扫描线光栅化（纵向 5 子扫描 + 横向精确覆盖率）
// 满覆盖的像素只剩 51/255（字形整体发灰、细笔画被吃掉）。
static int rasterize(EdgeList* el, int w, int h, float yTop, int x0, int rule, unsigned char* out) {
    int row;
    int* acc = (int*)f_malloc((size_t)w * sizeof(int));
    if (!acc) return fail("光栅化临时缓冲分配失败");
    for (row = 0; row < h; row++) {
        unsigned char* dst = out + (size_t)row * (size_t)w;
        float rowTop = yTop - (float)row;          // 该像素行上边界（设备 y，向上）
        int   s;
        int   col;
        for (col = 0; col < w; col++) acc[col] = 0;
        for (s = 0; s < A3F_SUB_ROWS; s++) {
            float ys = rowTop - ((float)s + 0.5f) / (float)A3F_SUB_ROWS;
            float xs[A3F_MAX_EDGES];
            int   dir[A3F_MAX_EDGES];
            int   n = 0;
            int   i, j;
            for (i = 0; i < el->n; i++) {
                float y0 = el->e[i].y0, y1 = el->e[i].y1;
                float t;
                int   d;
                if (y0 == y1) continue;
                if (ys < (y0 < y1 ? y0 : y1) || ys >= (y0 < y1 ? y1 : y0)) continue;
                t = (ys - y0) / (y1 - y0);
                d = (y1 > y0) ? 1 : -1;
                if (n < A3F_MAX_EDGES) {
                    xs[n] = el->e[i].x0 + t * (el->e[i].x1 - el->e[i].x0) - (float)x0;
                    dir[n] = d;
                    n++;
                }
            }
            // 插入排序（交点通常很少）
            for (i = 1; i < n; i++) {
                float xv = xs[i];
                int   dv = dir[i];
                j = i - 1;
                while (j >= 0 && xs[j] > xv) { xs[j + 1] = xs[j]; dir[j + 1] = dir[j]; j--; }
                xs[j + 1] = xv;
                dir[j + 1] = dv;
            }
            // 填充规则：rule==0 → nonzero 环绕；rule==1 → even-odd（奇偶）
            {
                int wind = 0;
                float spanStart = 0.0f;
                for (i = 0; i < n; i++) {
                    int prev = wind;
                    if (rule == 1) {
                        wind = (wind == 0) ? 1 : 0;   // 每穿过一条边翻转
                    } else {
                        wind += dir[i];
                    }
                    if (prev == 0 && wind != 0) {
                        spanStart = xs[i];
                    } else if (prev != 0 && wind == 0) {
                        float xa = spanStart;
                        float xb = xs[i];
                        int cl, cr, k;
                        if (xb <= xa) continue;
                        if (xa < 0.0f) xa = 0.0f;
                        if (xb > (float)w) xb = (float)w;
                        if (xb <= xa) continue;
                        cl = (int)xa;
                        cr = (int)xb;
                        if (cl >= w) continue;
                        if (cl == cr) {
                            acc[cl] += (int)((xb - xa) * 255.0f);
                        } else {
                            acc[cl] += (int)(((float)(cl + 1) - xa) * 255.0f);
                            for (k = cl + 1; k < cr && k < w; k++) acc[k] += 255;
                            if (cr < w) acc[cr] += (int)((xb - (float)cr) * 255.0f);
                        }
                    }
                }
            }
        }
        for (col = 0; col < w; col++) {
            int v = acc[col] / A3F_SUB_ROWS;
            dst[col] = (unsigned char)(v > 255 ? 255 : (v < 0 ? 0 : v));
        }
    }
    f_free(acc);
    return 1;
}

// 打开字体
static int cff_parse(A3FONT* fa, uint32_t cffOff);   // 定义在 CFF 段

A3FONT* a3f_open(const void* data, size_t len) {
    A3FONT* fa;
    Blob f;
    uint32_t off, tlen;
    if (!data || len < 12) { fail("字体数据为空或过短"); return 0; }
    fa = (A3FONT*)f_malloc(sizeof(A3FONT));
    if (!fa) { fail("A3FONT 分配失败"); return 0; }
    {
        size_t i;
        unsigned char* p = (unsigned char*)fa;
        for (i = 0; i < sizeof(A3FONT); i++) p[i] = 0;
    }
    f.b = (const unsigned char*)data;
    f.n = len;
    fa->data = f;

    if (!find_table(f, "head", &off, &tlen) || tlen < 54) { f_free(fa); fail("缺少 head 表"); return 0; }
    fa->off_head = off;
    fa->unitsPerEm = rd16(f, off + 18);
    if (fa->unitsPerEm == 0) fa->unitsPerEm = 1000;
    fa->longLoca = (rd16s(f, off + 50) != 0);

    if (!find_table(f, "maxp", &off, &tlen) || tlen < 6) { f_free(fa); fail("缺少 maxp 表"); return 0; }
    fa->off_maxp = off;
    fa->numGlyphs = rd16(f, off + 4);
    if (fa->numGlyphs == 0) { f_free(fa); fail("numGlyphs = 0"); return 0; }

    if (!find_table(f, "hhea", &off, &tlen) || tlen < 36) { f_free(fa); fail("缺少 hhea 表"); return 0; }
    fa->off_hhea = off;
    fa->ascender = rd16s(f, off + 4);
    fa->descender = rd16s(f, off + 6);
    fa->lineGap = rd16s(f, off + 8);
    fa->numHMetrics = rd16(f, off + 34);
    if (fa->numHMetrics == 0) fa->numHMetrics = 1;

    if (!find_table(f, "hmtx", &off, &tlen)) { f_free(fa); fail("缺少 hmtx 表"); return 0; }
    fa->off_hmtx = off;
    fa->len_hmtx = tlen;

    if (!find_table(f, "cmap", &off, &tlen)) { f_free(fa); fail("缺少 cmap 表"); return 0; }
    fa->off_cmap = off;
    if (!pick_cmap(f, off, &fa->cmapSub, &fa->cmapFormat)) { f_free(fa); fail("没有可用的 cmap 子表"); return 0; }

    if (find_table(f, "glyf", &off, &tlen) && find_table(f, "loca", &fa->off_loca, &fa->len_loca)) {
        fa->off_glyf = off; fa->len_glyf = tlen; fa->isGlyf = 1;
    } else if (find_table(f, "CFF ", &off, &tlen)) {
        fa->isGlyf = 0;
        if (!cff_parse(fa, off)) {
            f_free(fa);
            return 0;   // g_err 已由 cff_parse 里的 fail() 设置
        }
        // CharStrings 的字形数应与 maxp 一致；不一致时取小的，避免越界
        if (fa->cffCSN < fa->numGlyphs) fa->numGlyphs = fa->cffCSN;
    } else {
        f_free(fa);
        fail("既没有 glyf/loca 也没有 CFF 表（不是可用的 OpenType 轮廓）");
        return 0;
    }

    {
        char* s = fa->info;
        const char* pre = fa->isGlyf ? "sfnt/glyf/upem=" : "sfnt/cff/upem=";
        int i = 0, v;
        char tmp[16];
        int k = 0;
        while (pre[i]) { s[i] = pre[i]; i++; }
        v = (int)fa->unitsPerEm;
        if (v == 0) tmp[k++] = '0';
        while (v > 0 && k < 15) { tmp[k++] = (char)('0' + v % 10); v /= 10; }
        while (k > 0) s[i++] = tmp[--k];
        if (!fa->isGlyf) {
            const char* tail = "/fd=";
            int t = 0;
            while (tail[t]) s[i++] = tail[t++];
            v = fa->nFD;
            k = 0;
            if (v == 0) tmp[k++] = '0';
            while (v > 0 && k < 15) { tmp[k++] = (char)('0' + v % 10); v /= 10; }
            while (k > 0) s[i++] = tmp[--k];
        }
        s[i] = 0;
    }
    g_err = "ok";
    return fa;
}

void a3f_close(A3FONT* f) {
    if (!f) return;
    a3f_cache_flush(f);
    f_free(f);
}

const char* a3f_face_info(A3FONT* f) {
    return f ? f->info : "";
}

int a3f_units_per_em(A3FONT* f) {
    return f ? (int)f->unitsPerEm : 1000;
}

// 度量
static int scale_units(A3FONT* f, int units, int px) {
    if (!f || px <= 0) return 0;
    return (int)(((long long)units * (long long)px) / (long long)f->unitsPerEm);
}

int a3f_ascent(A3FONT* f, int px) { return f ? scale_units(f, f->ascender, px) : 0; }
int a3f_descent(A3FONT* f, int px) { return f ? -scale_units(f, f->descender, px) : 0; }
int a3f_line_height(A3FONT* f, int px) {
    if (!f) return 0;
    return scale_units(f, f->ascender - f->descender + f->lineGap, px);
}

int a3f_has_cp(A3FONT* f, unsigned cp) {
    if (!f) return 0;
    return cmap_lookup(f, cp) != 0;
}

static int hmtx_advance(A3FONT* f, uint32_t gid) {
    uint32_t i = gid < f->numHMetrics ? gid : (f->numHMetrics - 1);
    return (int)rd16(f->data, f->off_hmtx + (size_t)i * 4);
}

int a3f_advance(A3FONT* f, unsigned cp, int px) {
    uint32_t gid;
    if (!f || px <= 0) return 0;
    gid = cmap_lookup(f, cp);
    return scale_units(f, hmtx_advance(f, gid), px);
}

// CFF / Type2 charstring
// 目标是让仓库自带的 NotoSansSC-Regular.otf（CFF, ROS=Adobe-Identity-0）能画字。
// 渲染只需要：CharStrings、局部/全局 Subrs、FDSelect。
// 不解析 charset（GID→CID）——那是提取文本才要的，画图用不着。
// 不做 hinting（和 glyf 路线一致）；hint 只用于正确跳过 hintmask 的掩码字节。

typedef struct {
    uint32_t off;       // INDEX 文件偏移
    uint32_t count;     // 对象数
    uint32_t dataOff;   // 对象数据起点
    uint32_t end;       // 数据末端（不含）
    int      offSize;
} CFFIndex;

static unsigned long rdN(Blob s, size_t o, unsigned n) {
    unsigned long v = 0;
    unsigned i;
    if (n > 4) n = 4;
    for (i = 0; i < n; i++) v = (v << 8) | (unsigned long)rd8(s, o + i);
    return v;
}

static long rd32s(Blob s, size_t o) {
    unsigned long v = rd32(s, o);
    return (long)(int32_t)v;
}

static int cff_index(A3FONT* fa, uint32_t off, CFFIndex* ix) {
    Blob f = fa->data;
    unsigned count, offSize;
    ix->off = off;
    count = rd16(f, off);
    ix->count = count;
    ix->offSize = 0;
    if (count == 0) {
        ix->dataOff = off + 2;
        ix->end = off + 2;
        return 1;
    }
    offSize = rd8(f, off + 2);
    if (offSize < 1 || offSize > 4) return fail("CFF INDEX offSize 非法");
    ix->offSize = (int)offSize;
    ix->dataOff = off + 3 + (uint32_t)(count + 1) * offSize;
    if ((size_t)ix->dataOff > f.n) return fail("CFF INDEX 头部越界");
    {
        uint32_t last = (uint32_t)rdN(f, off + 3 + (size_t)count * offSize, offSize);
        if (last == 0) return fail("CFF INDEX 末偏移为 0");
        ix->end = ix->dataOff + last - 1;
        if ((size_t)ix->end > f.n) return fail("CFF INDEX 数据越界");
    }
    return 1;
}

static int cff_index_get(A3FONT* fa, const CFFIndex* ix, uint32_t i, uint32_t* off, uint32_t* len) {
    Blob f = fa->data;
    uint32_t o1, o2;
    if (i >= ix->count || ix->offSize == 0) return 0;
    o1 = (uint32_t)rdN(f, ix->off + 3 + (size_t)i * ix->offSize, (unsigned)ix->offSize);
    o2 = (uint32_t)rdN(f, ix->off + 3 + (size_t)(i + 1) * ix->offSize, (unsigned)ix->offSize);
    if (o2 < o1 || o1 == 0) return 0;
    *off = ix->dataOff + o1 - 1;
    *len = o2 - o1;
    return 1;
}

typedef struct {
    long charset, charStrings, privateSize, privateOff, fdArray, fdSelect;
    long subrs, defaultWidthX, nominalWidthX;
} CFFDict;

static void cff_dict_zero(CFFDict* d) {
    d->charset = d->charStrings = d->privateSize = d->privateOff = 0;
    d->fdArray = d->fdSelect = 0;
    d->subrs = d->defaultWidthX = d->nominalWidthX = 0;
}

// op: 单字节算子是原值；12 xx 记成 1200 + xx
static int cff_dict_parse(A3FONT* fa, uint32_t off, uint32_t len, CFFDict* d) {
    Blob f = fa->data;
    size_t p = off, end = (size_t)off + len;
    long ops[48];
    int n = 0;
    if (end > f.n) end = f.n;
    while (p < end) {
        unsigned b0 = rd8(f, p);
        if (b0 <= 21) {
            unsigned op = b0;
            p++;
            if (b0 == 12) { op = 1200u + rd8(f, p); p++; }
            switch (op) {
            case 15: if (n >= 1) d->charset = ops[n - 1]; break;
            case 17: if (n >= 1) d->charStrings = ops[n - 1]; break;
            case 18: if (n >= 2) { d->privateSize = ops[0]; d->privateOff = ops[1]; } break;
            case 19: if (n >= 1) d->subrs = ops[n - 1]; break;       // Private DICT
            case 20: if (n >= 1) d->defaultWidthX = ops[n - 1]; break;
            case 21: if (n >= 1) d->nominalWidthX = ops[n - 1]; break;
            case 1230: break;                                        // ROS：CID 标记，无需处理
            case 1236: if (n >= 1) d->fdArray = ops[n - 1]; break;
            case 1237: if (n >= 1) d->fdSelect = ops[n - 1]; break;
            default: break;
            }
            n = 0;
        } else if (b0 == 28) {
            if (n < 48) ops[n++] = (long)rd16s(f, p + 1);
            p += 3;
        } else if (b0 == 29) {
            if (n < 48) ops[n++] = rd32s(f, p + 1);
            p += 5;
        } else if (b0 == 30) {
            // real：跳过 BCD 半字节直到 0xf
            p++;
            while (p < end) {
                unsigned v = rd8(f, p++);
                if ((v & 0x0f) == 0x0f || (v >> 4) == 0x0f) break;
            }
            if (n < 48) ops[n++] = 0;
        } else if (b0 >= 32 && b0 <= 246) {
            if (n < 48) ops[n++] = (long)b0 - 139;
            p++;
        } else if (b0 >= 247 && b0 <= 250) {
            if (n < 48) ops[n++] = (long)((b0 - 247) * 256 + rd8(f, p + 1) + 108);
            p += 2;
        } else if (b0 >= 251 && b0 <= 254) {
            if (n < 48) ops[n++] = -(long)((b0 - 251) * 256 + rd8(f, p + 1) + 108);
            p += 2;
        } else {
            p++;
        }
    }
    return 1;
}

static int cff_bias(uint32_t n) {
    if (n < 1240) return 107;
    if (n < 33900) return 1131;
    return 32768;
}

// FDSelect：GID → Font DICT 序号
static int cff_fd_for_gid(A3FONT* fa, uint32_t gid) {
    Blob f = fa->data;
    uint32_t off = fa->cffFDSelect;
    if (!off) return 0;
    if (fa->cffFDSelectFmt == 0) return (int)rd8(f, off + 1 + (size_t)gid);
    if (fa->cffFDSelectFmt == 3) {
        unsigned nr = rd16(f, off + 1);
        unsigned lo = 0, hi = nr;
        while (lo < hi) {
            unsigned mid = (lo + hi) / 2;
            size_t r = (size_t)off + 3 + (size_t)mid * 3;
            unsigned first = rd16(f, r);
            unsigned nxt = rd16(f, r + 3);
            if (gid < first) { hi = mid; continue; }
            if (gid >= nxt) { lo = mid + 1; continue; }
            return (int)rd8(f, r + 2);
        }
    }
    return 0;
}

// 三次贝塞尔展平
static float f_absf(float v) { return v < 0.0f ? -v : v; }

static void flatten_cubic_d(EdgeList* el, float x0, float y0, float x1, float y1,
                            float x2, float y2, float x3, float y3, int depth) {
    float dx = x3 - x0, dy = y3 - y0;
    float d1 = f_absf((x1 - x0) * dy - (y1 - y0) * dx);
    float d2 = f_absf((x2 - x0) * dy - (y2 - y0) * dx);
    float dd = dx * dx + dy * dy;
    float m = d1 + d2;
    if (depth >= A3F_CUBIC_DEPTH || m * m <= 0.0625f * dd) {   // 容差 0.25px
        edge_add(el, x0, y0, x3, y3);
        return;
    }
    {
        float x01 = (x0 + x1) * 0.5f, y01 = (y0 + y1) * 0.5f;
        float x12 = (x1 + x2) * 0.5f, y12 = (y1 + y2) * 0.5f;
        float x23 = (x2 + x3) * 0.5f, y23 = (y2 + y3) * 0.5f;
        float xa = (x01 + x12) * 0.5f, ya = (y01 + y12) * 0.5f;
        float xb = (x12 + x23) * 0.5f, yb = (y12 + y23) * 0.5f;
        float xm = (xa + xb) * 0.5f, ym = (ya + yb) * 0.5f;
        flatten_cubic_d(el, x0, y0, x01, y01, xa, ya, xm, ym, depth + 1);
        flatten_cubic_d(el, xm, ym, xb, yb, x23, y23, x3, y3, depth + 1);
    }
}

// charstring 解释
typedef struct {
    A3FONT*   fa;
    EdgeList* el;
    float     scale;
    float     x, y;      // 当前点（字体单位）
    float     sx, sy;    // 子路径起点
    int       nStems;
    int       haveWidth;
    int       depth;
    int       fd;
    int       err;
    // 操作数栈是全局共享的：调用方压入的实参在被调 subr 里要能读到，
    // subr 压入的中间量返回后调用方还要接着用（Type2 语义）。
    float     st[A3F_STACK_MAX];
    int       sp;
} CFFCtx;

static void cff_close(CFFCtx* c) {
    if (c->x != c->sx || c->y != c->sy) {
        edge_add(c->el, c->x * c->scale, c->y * c->scale, c->sx * c->scale, c->sy * c->scale);
    }
    c->x = c->sx;
    c->y = c->sy;
}

static void cff_move(CFFCtx* c, float nx, float ny) {
    cff_close(c);
    c->x = nx;
    c->y = ny;
    c->sx = nx;
    c->sy = ny;
}

static void cff_line(CFFCtx* c, float dx, float dy) {
    float nx = c->x + dx, ny = c->y + dy;
    edge_add(c->el, c->x * c->scale, c->y * c->scale, nx * c->scale, ny * c->scale);
    c->x = nx;
    c->y = ny;
}

static void cff_curve(CFFCtx* c, float dx1, float dy1, float dx2, float dy2, float dx3, float dy3) {
    float x1 = c->x + dx1, y1 = c->y + dy1;
    float x2 = x1 + dx2, y2 = y1 + dy2;
    float x3 = x2 + dx3, y3 = y2 + dy3;
    flatten_cubic_d(c->el, c->x * c->scale, c->y * c->scale,
                    x1 * c->scale, y1 * c->scale,
                    x2 * c->scale, y2 * c->scale,
                    x3 * c->scale, y3 * c->scale, 0);
    c->x = x3;
    c->y = y3;
}

static void cff_run(CFFCtx* c, uint32_t off, uint32_t len);

static void cff_call_subr(CFFCtx* c, int global, int idx) {
    Blob f = c->fa->data;
    CFFIndex ix;
    uint32_t o, l;
    int bias, n;
    if (c->depth >= A3F_SUBR_DEPTH) { c->err = 1; return; }
    if (global) {
        if (!cff_index(c->fa, c->fa->cffGSubrs, &ix)) { c->err = 1; return; }
        n = (int)ix.count;
        bias = cff_bias(ix.count);
        idx += bias;
        if (idx < 0 || idx >= n) { c->err = 1; return; }
        if (!cff_index_get(c->fa, &ix, (uint32_t)idx, &o, &l)) { c->err = 1; return; }
        (void)f;
    } else {
        int fd = c->fd;
        if (fd < 0 || fd >= c->fa->nFD) fd = 0;
        if (c->fa->fdSubrsN[fd] == 0) { c->err = 1; return; }
        if (!cff_index(c->fa, c->fa->fdSubrs[fd], &ix)) { c->err = 1; return; }
        n = (int)ix.count;
        bias = cff_bias(ix.count);
        idx += bias;
        if (idx < 0 || idx >= n) { c->err = 1; return; }
        if (!cff_index_get(c->fa, &ix, (uint32_t)idx, &o, &l)) { c->err = 1; return; }
    }
    c->depth++;
    cff_run(c, o, l);
    c->depth--;
}

static void cff_run(CFFCtx* c, uint32_t off, uint32_t len) {
    Blob f = c->fa->data;
    float* st = c->st;          // 共享操作数栈（见 CFFCtx 注释）
    int sp = c->sp;
    size_t p = off, end = (size_t)off + len;
    if (end > f.n) end = f.n;
    while (p < end && !c->err) {
        unsigned b0 = rd8(f, p);
        // 数字
        if (b0 >= 32 || b0 == 28) {
            float v;
            if (b0 == 28) { v = (float)rd16s(f, p + 1); p += 3; }
            else if (b0 <= 246) { v = (float)((int)b0 - 139); p++; }
            else if (b0 <= 250) { v = (float)((int)(b0 - 247) * 256 + (int)rd8(f, p + 1) + 108); p += 2; }
            else if (b0 <= 254) { v = (float)-((int)(b0 - 251) * 256 + (int)rd8(f, p + 1) + 108); p += 2; }
            else { v = (float)rd32s(f, p + 1) / 65536.0f; p += 5; }
            if (sp < A3F_STACK_MAX) st[sp++] = v;
            continue;
        }
        p++;
        // 转义算子
        if (b0 == 12) {
            unsigned b1 = rd8(f, p++);
            switch (b1) {
            case 35:   // flex: 13 个参数
                if (sp >= 13) {
                    cff_curve(c, st[0], st[1], st[2], st[3], st[4], st[5]);
                    cff_curve(c, st[6], st[7], st[8], st[9], st[10], st[11]);
                }
                break;
            case 34:   // hflex: dx1 dx2 dy2 dx3 dx4 dx5 dx6
                if (sp >= 7) {
                    cff_curve(c, st[0], 0.0f, st[1], st[2], st[3], 0.0f);
                    cff_curve(c, st[4], 0.0f, st[5], -st[2], st[6], 0.0f);
                }
                break;
            case 36:   // hflex1: dx1 dy1 dx2 dy2 dx3 dx4 dx5 dy5 dx6
                if (sp >= 9) {
                    cff_curve(c, st[0], st[1], st[2], st[3], st[4], 0.0f);
                    cff_curve(c, st[5], 0.0f, st[6], st[7], st[8], -(st[1] + st[3] + st[7]));
                }
                break;
            case 37: { // flex1: dx1 dy1 dx2 dy2 dx3 dy3 dx4 dy4 dx5 dy5 d6
                if (sp >= 11) {
                    float dx = st[0] + st[2] + st[4] + st[6] + st[8];
                    float dy = st[1] + st[3] + st[5] + st[7] + st[9];
                    cff_curve(c, st[0], st[1], st[2], st[3], st[4], st[5]);
                    if (f_absf(dx) > f_absf(dy)) {
                        cff_curve(c, st[6], st[7], st[8], st[9], st[10], -dy);
                    } else {
                        cff_curve(c, st[6], st[7], st[8], st[9], -dx, st[10]);
                    }
                }
                break;
            }
            default:
                break;   // 算术算子（很少见）：忽略
            }
            sp = 0;
            continue;
        }
        // 主算子
        switch (b0) {
        case 1: case 3: case 18: case 23:   // hstem / vstem / hstemhm / vstemhm
            if (!c->haveWidth) { c->haveWidth = 1; if (sp & 1) { int k; for (k = 1; k < sp; k++) st[k - 1] = st[k]; sp--; } }
            c->nStems += sp / 2;
            sp = 0;
            break;
        case 19: case 20:                   // hintmask / cntrmask
            if (!c->haveWidth) { c->haveWidth = 1; if (sp & 1) { int k; for (k = 1; k < sp; k++) st[k - 1] = st[k]; sp--; } }
            c->nStems += sp / 2;
            sp = 0;
            p += (size_t)((c->nStems + 7) / 8);
            break;
        case 21:                            // rmoveto
            if (!c->haveWidth) { c->haveWidth = 1; if (sp == 3) { int k; for (k = 1; k < sp; k++) st[k - 1] = st[k]; sp--; } }
            if (sp >= 2) cff_move(c, c->x + st[0], c->y + st[1]);
            sp = 0;
            break;
        case 22:                            // hmoveto
            if (!c->haveWidth) { c->haveWidth = 1; if (sp == 2) { st[0] = st[1]; sp--; } }
            if (sp >= 1) cff_move(c, c->x + st[0], c->y);
            sp = 0;
            break;
        case 4:                             // vmoveto
            if (!c->haveWidth) { c->haveWidth = 1; if (sp == 2) { st[0] = st[1]; sp--; } }
            if (sp >= 1) cff_move(c, c->x, c->y + st[0]);
            sp = 0;
            break;
        case 5: {                           // rlineto
            int i = 0;
            while (i + 2 <= sp) { cff_line(c, st[i], st[i + 1]); i += 2; }
            sp = 0;
            break;
        }
        case 6: case 7: {                   // hlineto / vlineto（交替）
            int horiz = (b0 == 6);
            int i = 0;
            while (i < sp) {
                if (horiz) cff_line(c, st[i], 0.0f);
                else       cff_line(c, 0.0f, st[i]);
                horiz = !horiz;
                i++;
            }
            sp = 0;
            break;
        }
        case 8: {                           // rrcurveto
            int i = 0;
            while (i + 6 <= sp) { cff_curve(c, st[i], st[i+1], st[i+2], st[i+3], st[i+4], st[i+5]); i += 6; }
            sp = 0;
            break;
        }
        case 24: {                          // rcurveline
            int i = 0;
            while (i + 8 <= sp) { cff_curve(c, st[i], st[i+1], st[i+2], st[i+3], st[i+4], st[i+5]); i += 6; }
            if (i + 2 <= sp) { cff_line(c, st[i], st[i+1]); }
            sp = 0;
            break;
        }
        case 25: {                          // rlinecurve
            int i = 0;
            while (sp - i >= 8) { cff_line(c, st[i], st[i+1]); i += 2; }
            if (i + 6 <= sp) cff_curve(c, st[i], st[i+1], st[i+2], st[i+3], st[i+4], st[i+5]);
            sp = 0;
            break;
        }
        case 26: {                          // vvcurveto
            int i = 0;
            float dx1 = 0.0f;
            if (sp & 1) { dx1 = st[0]; i = 1; }
            while (i + 4 <= sp) {
                cff_curve(c, dx1, st[i], st[i+1], st[i+2], 0.0f, st[i+3]);
                dx1 = 0.0f;
                i += 4;
            }
            sp = 0;
            break;
        }
        case 27: {                          // hhcurveto
            int i = 0;
            float dy1 = 0.0f;
            if (sp & 1) { dy1 = st[0]; i = 1; }
            while (i + 4 <= sp) {
                cff_curve(c, st[i], dy1, st[i+1], st[i+2], st[i+3], 0.0f);
                dy1 = 0.0f;
                i += 4;
            }
            sp = 0;
            break;
        }
        case 30: case 31: {                 // vhcurveto / hvcurveto
            int horiz = (b0 == 31);
            int i = 0;
            while (i + 4 <= sp) {
                float c1x, c1y, c2x, c2y, ex, ey;
                int extra = (i + 5 == sp);
                if (horiz) {                // hv: dx1 dx2 dy2 dy3 [dxf]
                    c1x = st[i];     c1y = 0.0f;
                    c2x = st[i + 1]; c2y = st[i + 2];
                    ey = st[i + 3];
                    ex = extra ? st[i + 4] : 0.0f;
                } else {                    // vh: dy1 dx2 dy2 dx3 [dyf]
                    c1x = 0.0f;      c1y = st[i];
                    c2x = st[i + 1]; c2y = st[i + 2];
                    ex = st[i + 3];
                    ey = extra ? st[i + 4] : 0.0f;
                }
                cff_curve(c, c1x, c1y, c2x, c2y, ex, ey);
                horiz = !horiz;
                i += 4;
            }
            sp = 0;
            break;
        }
        case 10:                            // callsubr
            if (sp >= 1) {
                int idx = (int)st[--sp];
                c->sp = sp;                 // 交接给子调用共享
                cff_call_subr(c, 0, idx);
                sp = c->sp;
            }
            break;
        case 29:                            // callgsubr
            if (sp >= 1) {
                int idx = (int)st[--sp];
                c->sp = sp;
                cff_call_subr(c, 1, idx);
                sp = c->sp;
            }
            break;
        case 11:                            // return
            c->sp = sp;
            return;
        case 14:                            // endchar
            cff_close(c);
            c->sp = 0;
            return;
        default:
            sp = 0;
            break;
        }
    }
    c->sp = sp;
}

// 把一个字形解释成设备空间边表
static int cff_load_glyph(A3FONT* fa, uint32_t gid, float scale, EdgeList* el) {
    CFFIndex cs;
    uint32_t off, len;
    CFFCtx c;
    if (gid >= fa->cffCSN) return fail("CFF 字形索引越界");
    if (!cff_index(fa, fa->cffCharStrings, &cs)) return 0;
    if (!cff_index_get(fa, &cs, gid, &off, &len)) return fail("CFF charstring 取不到");
    {
        unsigned char* z = (unsigned char*)&c;
        size_t i;
        for (i = 0; i < sizeof(c); i++) z[i] = 0;
    }
    c.fa = fa;
    c.el = el;
    c.scale = scale;
    c.fd = cff_fd_for_gid(fa, gid);
    cff_run(&c, off, len);
    cff_close(&c);
    if (c.err) return fail("CFF charstring 解释失败");
    return 1;
}

// CFF 表解析（a3f_open 调用）
static int cff_parse(A3FONT* fa, uint32_t cffOff) {
    Blob f = fa->data;
    unsigned hdrSize;
    CFFIndex nameIx, topIx, strIx, gsubIx;
    CFFDict top;
    uint32_t off, len;

    if (cffOff == 0) return fail("没有 CFF 表");
    fa->cffBase = cffOff;
    hdrSize = rd8(f, cffOff + 2);
    if (hdrSize < 4) hdrSize = 4;

    if (!cff_index(fa, cffOff + hdrSize, &nameIx)) return 0;
    if (!cff_index(fa, nameIx.end, &topIx)) return 0;
    if (!cff_index(fa, topIx.end, &strIx)) return 0;
    if (!cff_index(fa, strIx.end, &gsubIx)) return 0;
    fa->cffGSubrs = strIx.end;
    fa->cffGSubrsN = gsubIx.count;

    if (topIx.count < 1) return fail("CFF Top DICT 为空");
    if (!cff_index_get(fa, &topIx, 0, &off, &len)) return fail("CFF Top DICT 取不到");
    cff_dict_zero(&top);
    if (!cff_dict_parse(fa, off, len, &top)) return 0;
    if (top.charStrings == 0) return fail("CFF 缺 CharStrings");

    {
        CFFIndex cs;
        // DICT 里的偏移相对 CFF 表起点，必须加 base
        if (!cff_index(fa, fa->cffBase + (uint32_t)top.charStrings, &cs)) return 0;
        if (cs.count == 0) return fail("CFF CharStrings 为空");
        fa->cffCharStrings = fa->cffBase + (uint32_t)top.charStrings;
        fa->cffCSN = cs.count;
    }

    // FDSelect
    fa->cffFDSelect = 0;
    fa->cffFDSelectFmt = 0;
    if (top.fdSelect) {
        uint32_t fds = fa->cffBase + (uint32_t)top.fdSelect;
        int fmt = (int)rd8(f, fds);
        if (fmt == 0 || fmt == 3) {
            fa->cffFDSelect = fds;
            fa->cffFDSelectFmt = fmt;
        }
    }

    // FDArray（CID）：每个 Font DICT 有自己的 Private/Subrs
    fa->nFD = 0;
    if (top.fdArray) {
        CFFIndex fdIx;
        uint32_t i;
        if (!cff_index(fa, fa->cffBase + (uint32_t)top.fdArray, &fdIx)) return 0;
        for (i = 0; i < fdIx.count && fa->nFD < A3F_MAX_FD; i++) {
            CFFDict fd;
            uint32_t fo, fl;
            if (!cff_index_get(fa, &fdIx, i, &fo, &fl)) return fail("CFF Font DICT 取不到");
            cff_dict_zero(&fd);
            if (!cff_dict_parse(fa, fo, fl, &fd)) return 0;
            {
                int k = fa->nFD++;
                fa->fdSubrs[k] = 0;
                fa->fdSubrsN[k] = 0;
                if (fd.privateOff > 0 && fd.privateSize > 0) {
                    uint32_t po = fa->cffBase + (uint32_t)fd.privateOff;
                    uint32_t ps = (uint32_t)fd.privateSize;
                    CFFDict pv;
                    cff_dict_zero(&pv);
                    if (!cff_dict_parse(fa, po, ps, &pv)) return 0;
                    if (pv.subrs > 0) {
                        CFFIndex sx;
                        uint32_t so = po + (uint32_t)pv.subrs;   // 相对 Private DICT 起点
                        if (cff_index(fa, so, &sx)) {
                            fa->fdSubrs[k] = so;
                            fa->fdSubrsN[k] = sx.count;
                        }
                    }
                }
            }
        }
    } else if (top.privateOff > 0) {
        // 非 CID：单一 Private
        uint32_t po = fa->cffBase + (uint32_t)top.privateOff;
        uint32_t ps = (uint32_t)top.privateSize;
        CFFDict pv;
        fa->nFD = 1;
        fa->fdSubrs[0] = 0;
        fa->fdSubrsN[0] = 0;
        cff_dict_zero(&pv);
        if (!cff_dict_parse(fa, po, ps, &pv)) return 0;
        if (pv.subrs > 0) {
            CFFIndex sx;
            uint32_t so = po + (uint32_t)pv.subrs;
            if (cff_index(fa, so, &sx)) {
                fa->fdSubrs[0] = so;
                fa->fdSubrsN[0] = sx.count;
            }
        }
    }
    if (fa->nFD == 0) {
        fa->nFD = 1;
        fa->fdSubrs[0] = 0;
        fa->fdSubrsN[0] = 0;
    }
    fa->isCff = 1;
    return 1;
}

// 失败但返回指针类型时用（fail 返回 int，直接 return 会被 -Wint-conversion 拦下）
static A3GLYPH* failg(const char* msg) { fail(msg); return 0; }


// 取整（负数向下）
static int ifloor(float v) {
    int i = (int)v;
    return (v < (float)i) ? i - 1 : i;
}

static int iceil(float v) {
    int i = (int)v;
    return (v > (float)i) ? i + 1 : i;
}

// 字形位图
static A3GLYPH* build_glyph(A3FONT* fa, unsigned cp, int px) {
    static Outline outline;
    static EdgeList edges;
    uint32_t gid;
    A3GLYPH* g;
    float scale;
    int i;
    float minx, miny, maxx, maxy;
    int x0, y0, x1, y1, w, h;

    gid = cmap_lookup(fa, cp);
    outline.n = 0;
    outline.nContours = 0;
    outline.overflow = 0;
    edges.n = 0;
    edges.overflow = 0;
    scale = (float)px / (float)fa->unitsPerEm;

    if (fa->isGlyf) {
        if (!load_glyph(fa, gid, &outline, 0, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f)) return 0;
        if (outline.overflow) return failg("轮廓点过多");
        build_edges(&outline, scale, &edges);
    } else {
        // CFF：解释器直接吐设备空间边
        if (!cff_load_glyph(fa, gid, scale, &edges)) return 0;
    }
    if (edges.overflow) return failg("边数过多");

#ifdef A3F_DEBUG
    {
        extern int printf(const char*, ...);
        printf("    [dbg] %s gid=%u contours=%d points=%d edges=%d\n",
               fa->isGlyf ? "glyf" : "cff", (unsigned)gid, outline.nContours, outline.n, edges.n);
        {
            int q;
            for (q = 0; q < edges.n && q < 40; q++) {
                printf("      e%d  (%.2f,%.2f) -> (%.2f,%.2f)\n", q,
                       edges.e[q].x0, edges.e[q].y0, edges.e[q].x1, edges.e[q].y1);
            }
        }
    }
#endif

    // 空字形（空格之类）：有 advance，无位图
    if (edges.n == 0) {
        g = (A3GLYPH*)f_malloc(sizeof(A3GLYPH));
        if (!g) { fail("字形分配失败"); return 0; }
        g->cp = cp; g->w = 0; g->h = 0; g->bx = 0; g->by = 0;
        g->advance = a3f_advance(fa, cp, px);
        g->alpha = 0;
        return g;
    }

    minx = edges.e[0].x0; maxx = minx;
    miny = edges.e[0].y0; maxy = miny;
    for (i = 0; i < edges.n; i++) {
        float xs[2], ys[2];
        int k;
        xs[0] = edges.e[i].x0; xs[1] = edges.e[i].x1;
        ys[0] = edges.e[i].y0; ys[1] = edges.e[i].y1;
        for (k = 0; k < 2; k++) {
            if (xs[k] < minx) minx = xs[k];
            if (xs[k] > maxx) maxx = xs[k];
            if (ys[k] < miny) miny = ys[k];
            if (ys[k] > maxy) maxy = ys[k];
        }
    }

    x0 = ifloor(minx);
    x1 = iceil(maxx);
    y0 = ifloor(miny);
    y1 = iceil(maxy);
    w = x1 - x0;
    h = y1 - y0;
    if (w <= 0 || h <= 0) {
        g = (A3GLYPH*)f_malloc(sizeof(A3GLYPH));
        if (!g) { fail("字形分配失败"); return 0; }
        g->cp = cp; g->w = 0; g->h = 0; g->bx = 0; g->by = 0;
        g->advance = a3f_advance(fa, cp, px);
        g->alpha = 0;
        return g;
    }
    if (w > A3F_MAX_GLYPH_PX || h > A3F_MAX_GLYPH_PX) return failg("字形位图过大");

    g = (A3GLYPH*)f_malloc(sizeof(A3GLYPH));
    if (!g) { fail("字形分配失败"); return 0; }
    g->alpha = (unsigned char*)f_malloc((size_t)w * (size_t)h);
    if (!g->alpha) { f_free(g); fail("字形位图分配失败"); return 0; }
    if (!rasterize(&edges, w, h, (float)y1, x0, 0, g->alpha)) {
        f_free(g->alpha);
        f_free(g);
        return 0;
    }
    g->cp = cp;
    g->w = w;
    g->h = h;
    g->bx = x0;
    g->by = y1;               // 基线到顶部（Y 向上）
    g->advance = a3f_advance(fa, cp, px);
    return g;
}

// 缓存（开放寻址 + LRU）
static unsigned slot_hash(unsigned cp, int px) {
    unsigned k = cp * 2654435761u ^ (unsigned)px * 40503u;
    return k & (A3F_CACHE_SLOTS - 1);
}

A3GLYPH* a3f_glyph(A3FONT* f, unsigned cp, int px) {
    unsigned base, i;
    int found = -1, empty = -1;
    A3Slot* s;
    A3GLYPH* g;
    if (!f || px <= 0) return 0;
    if (px > 96) px = 96;
    base = slot_hash(cp, px);
    for (i = 0; i < A3F_PROBE_MAX; i++) {
        unsigned idx = (base + i) & (A3F_CACHE_SLOTS - 1);
        s = &f->slots[idx];
        if (!s->used) { if (empty < 0) empty = (int)idx; break; }
        if (s->key_cp == cp && s->key_px == px) { found = (int)idx; break; }
    }
    if (found >= 0) {
        s = &f->slots[found];
        s->tick = ++f->tick;
        return &s->g;
    }
    if (empty < 0) {
        // 探测窗口满了：淘汰窗口里最久未用的那个
        unsigned idx = base;
        unsigned best = 0xFFFFFFFFu;
        for (i = 0; i < A3F_PROBE_MAX; i++) {
            unsigned k = (base + i) & (A3F_CACHE_SLOTS - 1);
            if (f->slots[k].tick < best) { best = f->slots[k].tick; idx = k; }
        }
        f->cacheBytes -= f->slots[idx].g.w * f->slots[idx].g.h;
        f->cacheCount--;
        if (f->slots[idx].g.alpha) f_free(f->slots[idx].g.alpha);
        f->slots[idx].g.alpha = 0;
        f->slots[idx].used = 0;
        empty = (int)idx;
    }
    g = build_glyph(f, cp, px);
    if (!g) return 0;
    s = &f->slots[empty];
    s->used = 1;
    s->key_cp = cp;
    s->key_px = px;
    s->tick = ++f->tick;
    // 把堆上的 A3GLYPH 拷进槽，释放外壳（alpha 缓冲区保留）
    s->g = *g;
    f_free(g);
    f->cacheBytes += s->g.w * s->g.h;
    f->cacheCount++;
    return &s->g;
}

void a3f_cache_flush(A3FONT* f) {
    int i;
    if (!f) return;
    for (i = 0; i < A3F_CACHE_SLOTS; i++) {
        if (f->slots[i].used) {
            if (f->slots[i].g.alpha) f_free(f->slots[i].g.alpha);
            f->slots[i].used = 0;
        }
    }
    f->cacheBytes = 0;
    f->cacheCount = 0;
    f->tick = 0;
}

int a3f_cache_bytes(A3FONT* f) { return f ? f->cacheBytes : 0; }
int a3f_cache_count(A3FONT* f) { return f ? f->cacheCount : 0; }
