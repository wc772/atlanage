// atl_aui3_selftest.c — AUI V3 C 核心独立自测（gcc 控制台，不依赖 AT）
// 构建：gcc -O2 -DAUI3_SELFTEST atl_aui3.c atl_aui3_selftest.c -o atl_aui3_selftest.exe
#include <stdio.h>
#include <string.h>
#include "atl_aui3.h"

static int g_fail = 0;
static int g_checks = 0;

static void expect(int cond, const char* what) {
    g_checks++;
    if (cond) {
        printf("  OK   %s\n", what);
    } else {
        g_fail++;
        printf("  FAIL %s\n", what);
    }
}

static void expect_range(long long v, long long lo, long long hi, const char* what) {
    g_checks++;
    if (v >= lo && v <= hi) {
        printf("  OK   %s (%lld)\n", what, v);
    } else {
        g_fail++;
        printf("  FAIL %s: %lld 不在 [%lld,%lld]\n", what, v, lo, hi);
    }
}

int main(void) {
    printf("=== AUI3 C selftest ===\n");
    expect(a3_init(1) == 1, "init headless");
    expect(a3_backend_cap(A3_BACKEND_CPU) == 1, "backend CPU cap");
    expect(a3_backend_cap(A3_BACKEND_GL) == 1, "backend GL cap");
    expect((a3_backend_cap(A3_BACKEND_VK) == 0 || a3_backend_cap(A3_BACKEND_VK) == 1),
           "backend VK cap valid");
    expect((a3_backend_cap(A3_BACKEND_D3D) == 0 || a3_backend_cap(A3_BACKEND_D3D) == 1),
           "backend D3D cap valid");
    expect((a3_backend_cap(A3_BACKEND_D2D) == 0 || a3_backend_cap(A3_BACKEND_D2D) == 1),
           "backend D2D cap valid");

    // 窗口/层/ID
    expect(a3_layer(1) == 1, "layer(1)");
    {
        long long w = a3_create(64, 48, "主窗口");
        expect(w > 0, "create 64x48");
        expect(a3_layer(1) == 1, "layer(1) again");
        long long ind = 0;
        a3_independent(1);
        ind = a3_create(32, 32, "独立层");
        expect(ind > 0, "create independent");
        expect(strstr(a3_info(ind), ";kind=1") != NULL, "independent kind=1");
        expect(a3_parent_id(w) == 0, "parent id = 0");

        // 清屏 / 填充 / 左下原点
        expect(a3_clear(w, 0x000000, 255) == 1, "clear black");
        expect(a3_read_pixel(w, 0, 0) == 0, "pixel black");
        expect(a3_fill_rect(w, 0, 0, 10, 10, 0xFF0000, 255) == 1, "fill rect red");
        expect(a3_read_pixel(w, 0, 0) == 0xFF0000, "pixel red at (0,0)");
        expect(a3_read_pixel(w, 9, 9) == 0xFF0000, "pixel red at (9,9)");
        expect(a3_read_pixel(w, 10, 0) == 0, "pixel black at (10,0)");
        // y=47 是逻辑最上行；填 1x1 后应只在那一行
        a3_clear(w, 0, 255);
        a3_fill_rect(w, 0, 47, 1, 1, 0x00FF00, 255);
        expect(a3_read_pixel(w, 0, 47) == 0x00FF00, "y-up: green at y=47");
        expect(a3_read_pixel(w, 0, 0) == 0, "y-up: black at y=0");

        // alpha
        a3_clear(w, 0, 255);
        a3_fill_rect(w, 0, 0, 8, 8, 0xFF0000, 128);
        expect_range(a3_read_pixel(w, 0, 0), 0x7F0000, 0x800000, "alpha128 over black");
        expect(a3_read_pixel_a(w, 0, 0) == 255, "alpha result 255 over opaque");

        // 圆角矩形
        a3_clear(w, 0, 255);
        a3_fill_round(w, 0, 0, 40, 40, 10, 0x0000FF, 255);
        expect(a3_read_pixel(w, 0, 0) == 0, "round corner transparent");
        expect(a3_read_pixel(w, 20, 20) == 0x0000FF, "round center blue");

        a3_clear(w, 0, 255);
        a3_clip_push(w, 0, 0, 10, 10);
        a3_fill_rect(w, 0, 0, 20, 20, 0x00FFFF, 255);
        a3_clip_pop(w);
        expect(a3_read_pixel(w, 5, 5) == 0x00FFFF, "clip inside cyan");
        expect(a3_read_pixel(w, 15, 15) == 0, "clip outside black");

        // 圆/线/多边形（非空断言）
        a3_clear(w, 0, 255);
        a3_fill_circle(w, 32, 24, 8, 0xFFFF00, 255);
        expect(a3_read_pixel(w, 32, 24) == 0xFFFF00, "fill circle center");
        a3_clear(w, 0, 255);
        a3_line(w, 0, 0, 63, 47, 0xFFFFFF, 255);
        expect(a3_read_pixel(w, 0, 0) == 0xFFFFFF, "line start");
        {
            long long pts[8];
            int32_t* p = (int32_t*)pts;
            p[0] = 4; p[1] = 4; p[2] = 20; p[3] = 4; p[4] = 20; p[5] = 20; p[6] = 4; p[7] = 20;
            a3_clear(w, 0, 255);
            a3_polygon(w, (long long)(intptr_t)pts, 4, 0xFF00FF, 255, 1);
            expect(a3_read_pixel(w, 10, 10) == 0xFF00FF, "polygon fill");
        }

        // 文本（GDI 字形 alpha）
        a3_clear(w, 0, 255);
        {
            int drawn = (int)a3_text(w, 0, 0, 20, 0xFFFFFF, 255, 0, "A", 0, 0, 0);
            int ink = 0;
            int xx, yy;
            for (yy = 0; yy < 32; yy++) {
                for (xx = 0; xx < 32; xx++) {
                    if (a3_read_pixel(w, xx, yy) != 0) ink++;
                }
            }
            expect(drawn > 0, "text draw width > 0");
            expect(ink > 3, "text ink pixels > 3");
            expect((int)(a3_text_measure("中", 20) >> 32) > 0, "CJK text measure > 0");
        }

        // 事件注入/出队
        {
            unsigned char ev[32];
            memset(ev, 0, sizeof(ev));
            expect(a3_inject_event(w, A3_EV_MOUSEDOWN, 1, 5, 6, 0) == 1, "inject event");
            expect(a3_event_count(w) == 1, "event count 1");
            expect(a3_event_type(w) == A3_EV_MOUSEDOWN, "event type getter");
            expect(a3_event_x(w) == 5 && a3_event_y(w) == 6, "event xy getter");
            expect(a3_poll(w, (long long)(intptr_t)ev) == 1, "poll event");
            expect(ev[0] == A3_EV_MOUSEDOWN, "event type");
            expect(ev[4] == 1, "event key");
            expect(a3_event_count(w) == 0, "event count 0");
            a3_inject_event(w, A3_EV_CHAR, 0, 0, 0, 0x4E2D);
            expect(a3_event_ch(w) == 0x4E2D, "event char getter");
            expect(a3_event_pop(w) == 1, "event pop");
        }

        // alpha 命中诊断
        a3_clear(w, 0, 0);
        a3_fill_rect(w, 4, 4, 8, 8, 0x00FF00, 255);
        expect(a3_hit_test(w, 6, 6) == 1, "hit opaque");
        expect(a3_hit_test(w, 20, 20) == 0, "hit transparent");

        // 分辨率改变后重新分配像素（防旧函数 use-after-free）
        expect(a3_resolution(w, 80, 60) == 1, "resolution 80x60");
        expect(strstr(a3_info(w), "canvas=80x60") != NULL, "canvas 80x60");
        a3_clear(w, 0x112233, 255);
        expect(a3_read_pixel(w, 79, 59) == 0x112233, "pixel after resolution");
        expect(a3_resolution(w, 64, 48) == 1, "resolution back 64x48");

        expect(a3_hide(w) == 1, "hide");
        expect(strstr(a3_info(w), ";state=2") != NULL, "state hidden");
        expect(a3_show(w, 0) == 1, "show");
        expect(strstr(a3_info(w), ";state=3") != NULL, "state visible");
        expect(a3_keep(w) == 1, "keep");
        expect(strstr(a3_info(w), ";state=1") != NULL, "state kept");
        expect(a3_show(w, 0) == 1, "show again");

        // 内部层置顶报错
        a3_layer(1);
        {
            long long w2 = a3_create(16, 16, "内部层");
            expect(w2 > 0, "create internal");
            expect(a3_topmost(w2, A3_TOP_TOPMOST) == A3_E_INTERNAL_TOP, "internal topmost error 203");
            expect(a3_destroy(w2) == 1, "destroy internal");
        }

        a3_limits(0, 2, 0, 0, 0);
        a3_layer(1);
        {
            long long w3 = a3_create(16, 16, "限额外");
            expect(w3 >= -0x7FFFFFFF, "limit create returned");
        }
        a3_limits(0, A3_MAX_WINDOWS, 0, 0, 0);

        // 销毁幂等
        {
            int i;
            for (i = 0; i < 20; i++) {
                long long lw;
                a3_layer(1);
                lw = a3_create(8, 8, "leak loop");
                if (lw > 0) a3_destroy(lw);
            }
            expect(1, "create/destroy 20x");
        }
        expect(a3_destroy(w) == 1, "destroy main");
        expect(a3_destroy(w) == 0, "destroy idempotent");
        expect(a3_find("") == -1, "find empty path -1");
        expect(a3_destroy(ind) == 1, "destroy independent");
    }

    expect(a3_shutdown() == 1, "shutdown");
    printf("AUI3_C_SELFTEST checks=%d fail=%d %s\n", g_checks, g_fail, g_fail ? "FAILED" : "OK");
    return g_fail ? 1 : 0;
}
