// Measures and draws text with DirectWrite, which only has headers for C++. So its functions are called by their
// position in the interface, as they are in dwrite.h.
#include "native.h"
#include <unknwn.h>
#include <math.h>

#define FN(obj, slot, ...) ((HRESULT(STDMETHODCALLTYPE *)(void *, ##__VA_ARGS__))(*(void ***)(obj))[slot])

typedef struct { void *face; float size; uint32_t count; const uint16_t *glyphs; const float *advances; const void *offsets; BOOL sideways; uint32_t level; } GlyphRun;
typedef struct { float left, top, width, trailing, height, layout_w, layout_h; uint32_t depth, lines; } TextSize;

static const GUID kFactory2 = {0x0439fc60, 0xca44, 0x4994, {0x8d, 0xee, 0x3a, 0x9a, 0xf7, 0xb7, 0x32, 0xec}};

static void *g_write;
static wchar_t g_family[64] = L"Consolas";

static void drop(void *obj) { if (obj) ((IUnknown *)obj)->lpVtbl->Release((IUnknown *)obj); }

// Chooses the first of these fonts that's installed, one per line. Returns 0 if Windows has no way to draw text.
uint32_t pen_type(const uint8_t *families, size_t n) {
    typedef HRESULT(WINAPI *Create)(int, REFIID, void **);
    Create create = (Create)(void *)GetProcAddress(LoadLibraryW(L"dwrite.dll"), "DWriteCreateFactory");
    wchar_t all[TEXT_CAP];
    void *fonts = NULL;
    if (!create || FAILED(create(0, &kFactory2, &g_write))) return 0;
    widen(families, n, all, TEXT_CAP);
    if (FAILED(FN(g_write, 3, void **, BOOL)(g_write, &fonts, FALSE))) return 1; // GetSystemFontCollection
    for (wchar_t *next, *s = all; s; s = next) {
        BOOL there = FALSE;
        UINT32 at;
        if ((next = wcschr(s, '\n'))) *next++ = 0;
        if (SUCCEEDED(FN(fonts, 5, const wchar_t *, UINT32 *, BOOL *)(fonts, s, &at, &there)) && there) { wcscpy_s(g_family, 64, s); break; } // FindFamilyName
    }
    drop(fonts);
    return 1;
}

// `style` adds 1 for bold and 2 for italic.
static void *layout_of(const uint8_t *text, size_t n, uint32_t style, float size) {
    static void *formats[4];
    static float sizes[4];
    wchar_t w[4096];
    void *layout = NULL;
    if (!g_write) return NULL;
    style &= 3;
    if (!formats[style] || sizes[style] != size) {
        drop(formats[style]);
        formats[style] = NULL;
        if (FAILED(FN(g_write, 15, const wchar_t *, void *, int, int, int, float, const wchar_t *, void **)(g_write, g_family, NULL, style & 1 ? 700 : 400, style & 2 ? 2 : 0, 5, size, L"en-us", &formats[style]))) return NULL; // CreateTextFormat
        FN(formats[style], 5, int)(formats[style], 1); // SetWordWrapping: none
        sizes[style] = size;
    }
    int len = widen(text, n < 4000 ? n : 4000, w, 4096);
    if (FAILED(FN(g_write, 18, const wchar_t *, UINT32, void *, float, float, void **)(g_write, w, (UINT32)len, formats[style], 16384, 1024, &layout))) return NULL; // CreateTextLayout
    return layout;
}

// How wide text is, in pixels, with the space at its end.
float pen_text_width(const uint8_t *text, size_t n, uint32_t style, float size) {
    TextSize s = {0};
    void *l = layout_of(text, n, style, size);
    if (l) { FN(l, 60, TextSize *)(l, &s); drop(l); } // GetMetrics
    return s.trailing;
}

// Where the letters go: one byte per pixel, which says how much of it they cover.
typedef struct { const void *const *calls; uint8_t *out; int w, h; float x, base; } Painter;

static HRESULT STDMETHODCALLTYPE paint_query(void *me, REFIID id, void **out) { (void)me; (void)id; *out = NULL; return E_NOINTERFACE; } // DirectWrite asks for newer ones
static ULONG STDMETHODCALLTYPE paint_count(void *me) { (void)me; return 1; }
static HRESULT STDMETHODCALLTYPE paint_snaps(void *me, void *c, BOOL *off) { (void)me; (void)c; *off = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE paint_turn(void *me, void *c, float m[6]) { (void)me; (void)c; memcpy(m, (float[6]){1, 0, 0, 1, 0, 0}, 24); return S_OK; }
static HRESULT STDMETHODCALLTYPE paint_scale(void *me, void *c, float *k) { (void)me; (void)c; *k = 1; return S_OK; }
static HRESULT STDMETHODCALLTYPE paint_line(void *me, void *c, float x, float y, const void *l, void *e) { (void)me; (void)c; (void)x; (void)y; (void)l; (void)e; return S_OK; }
static HRESULT STDMETHODCALLTYPE paint_object(void *me, void *c, float x, float y, void *o, BOOL s, BOOL r, void *e) { (void)me; (void)c; (void)x; (void)y; (void)o; (void)s; (void)r; (void)e; return S_OK; }

static HRESULT STDMETHODCALLTYPE paint_run(void *me, void *c, float x, float y, int measure, const GlyphRun *run, const void *about, void *e) {
    (void)c; (void)y; (void)about; (void)e;
    Painter *p = me;
    void *a = NULL;
    RECT r;
    // CreateGlyphRunAnalysis: smooth in both directions, in place to a fraction of a pixel, and in grey.
    if (FAILED(FN(g_write, 30, const GlyphRun *, const void *, int, int, int, int, float, float, void **)(g_write, run, NULL, 5, measure, 1, 1, p->x + x, p->base, &a))) return S_OK;
    if (SUCCEEDED(FN(a, 3, int, RECT *)(a, 0, &r)) && r.right > r.left && r.bottom > r.top) { // GetAlphaTextureBounds
        size_t w = (size_t)(r.right - r.left), n = w * (size_t)(r.bottom - r.top);
        uint8_t *px = malloc(n);
        if (px && SUCCEEDED(FN(a, 4, int, const RECT *, BYTE *, UINT32)(a, 0, &r, px, (UINT32)n))) // CreateAlphaTexture
            for (int v = max(0, r.top); v < min(p->h, r.bottom); v++) for (int u = max(0, r.left); u < min(p->w, r.right); u++) {
                uint8_t *o = &p->out[(size_t)v * p->w + u], got = px[(size_t)(v - r.top) * w + (u - r.left)];
                if (got > *o) *o = got;
            }
        free(px);
    }
    drop(a);
    return S_OK;
}

// Draws text into a picture that's `w` wide, starting at `x` and standing on the line `base` pixels from the top.
void pen_text(const uint8_t *text, size_t n, uint32_t style, float size, float x, float base, uint8_t *out, size_t cap, uint32_t w) {
    static const void *const calls[] = {paint_query, paint_count, paint_count, paint_snaps, paint_turn, paint_scale, paint_run, paint_line, paint_line, paint_object};
    if (!w) return;
    Painter p = {calls, out, (int)w, (int)(cap / w), x, base};
    void *l = layout_of(text, n, style, size);
    if (!l) return;
    FN(l, 58, void *, void *, float, float)(l, NULL, &p, 0, 0); // Draw
    drop(l);
}
