// AUI 画布为直通道；D2D 输入输出均为预乘 BGRA。失败时不触碰原图。
static int a3_fx_load(void) {
    if (!g_fx_proc && a3_backend_dll_load())
        g_fx_proc = (A3FxProc)GetProcAddress(g_a3b_dll, "a3b_effects");
    return g_fx_proc != 0;
}
long long atl_a3_fx_device(long long mode) {
    if (mode < -1 || mode > 2) return -1;
    return a3_fx_load() ? g_fx_proc((int)mode,0,0,0,0,0) : 0;
}
static uint32_t a3_fx_premul(uint32_t p) {
    unsigned a=p>>24;
    if (a==255) return p;
    return (a<<24) | (((((p>>16)&255)*a+127)/255)<<16) |
           (((((p>>8)&255)*a+127)/255)<<8) | (((p&255)*a+127)/255);
}
static uint32_t a3_fx_color(uint32_t p,uint32_t old,int coverage) {
    if (!coverage) return old;
    if (coverage==255 && (p>>24)==255) return p;
    unsigned a=p>>24, b=old>>24, f=(unsigned)coverage, g=255-f;
    unsigned alpha=a*f+b*g;
    if (!alpha) return 0;
    uint32_t result=((alpha+127)/255)<<24;
    for (unsigned shift=0; shift<24; shift+=8) {
        unsigned c=((((p>>shift)&255)*255*f+((old>>shift)&255)*b*g)+alpha/2)/alpha;
        result |= (c>255 ? 255 : c)<<shift;
    }
    return result;
}
long long atl_a3_fx_apply(long long win,long long x,long long y,long long w,long long h,
                          AtlObj* graph,long long mode) {
    int idx=a3_win_index(win);
    if (idx<0 || !graph || graph->tag!=ATL_LIST || !graph->as.list ||
        mode<0 || mode>2 || w<1 || h<1 || w>16384 || h>16384 || w*h>16777216 ||
        x<0 || y<0) return -1;
    A3Window* dst=&g.wins[idx];
    if (!dst->pixels || x>dst->canvas_w-w || y>dst->canvas_h-h) return -1;
    size_t n=graph->as.list->len;
    if (!n || n>A3_FX_MAX) return -1;
    A3FxNode nodes[A3_FX_MAX];
    for (size_t i=0;i<n;++i) {
        AtlObj* row=graph->as.list->items[i];
        if (!row || row->tag!=ATL_LIST || !row->as.list || row->as.list->len!=7) return -1;
        int32_t values[7];
        for (int j=0;j<7;++j) {
            AtlObj* v=row->as.list->items[j];
            if (!v || v->tag!=ATL_INT || v->as.i<INT32_MIN || v->as.i>INT32_MAX) return -1;
            values[j]=(int32_t)v->as.i;
        }
        a3_memcpy(&nodes[i],values,sizeof(values));
        if (nodes[i].src==-1) nodes[i].src=(int32_t)i;
    }
    if (!a3_fx_load()) return 0;
    uint32_t* buffer=(uint32_t*)a3_alloc((size_t)w*h*4);
    if (!buffer) return -2;
    int top=dst->canvas_h-(int)(y+h);
    for (int j=0;j<h;j++) {
        const uint32_t* src=dst->pixels+(size_t)(top+j)*dst->canvas_w+x;
        for (int k=0;k<w;k++) buffer[j*w+k]=a3_fx_premul(src[k]);
    }
    int rc=g_fx_proc((int)mode,(int)w,(int)h,buffer,nodes,(int)n);
    if (rc>0) {
        if (dst->visual_n) {
            a3_mark_visual(dst,(int)x,(int)y);
            a3_mark_visual(dst,(int)(x+w-1),(int)(y+h-1));
        }
        const unsigned char* mask=dst->pclip_n ? dst->pclip[dst->pclip_n-1] : 0;
        for (int j=0;j<h;j++) {
            size_t base=(size_t)(top+j)*dst->canvas_w+x;
            for (int k=0;k<w;k++) {
                if (dst->clip_n && !a3_clip_ok(dst,(int)x+k,(int)(y+h)-1-j)) continue;
                uint32_t* pixel=dst->pixels+base+k;
                *pixel=a3_fx_color(buffer[j*w+k],*pixel,mask ? mask[base+k] : 255);
            }
        }
        dst->dirty=1;
    }
    a3_free(buffer);
    return rc;
}
