// Takes pictures of the screen, and saves or copies parts of them.
#define COBJMACROS
#include "native.h"
#include <initguid.h>
#include <dwmapi.h>
#include <math.h>
#include <wincodec.h>

#define HIDDEN 0x11u // WDA_EXCLUDEFROMCAPTURE
#define MOST_HIDDEN 64

// One part to save, with ink on it unless there's none.
typedef struct Task {
    struct Task *next;
    uint32_t id, most; // its number for the app loop, and the longest side
    Area part, ink;
    wchar_t path[TEXT_CAP]; // empty for the clipboard
    uint32_t px[];
} Task;

typedef struct Shot {
    struct Shot *next;
    uint64_t id;
    Area at;
    uint32_t *px;
    HWND hide[MOST_HIDDEN + 1], show;
    uint32_t hide_n;
    HANDLE more;
    Task *tasks;
    Area keep; // the only part that's still needed, if it's set
    bool dropped;
} Shot;

static SRWLOCK g_lock = SRWLOCK_INIT; // guards the list, and the tasks in it
static Shot *g_shots;
static Area g_only; // nothing outside of this is ever read, if it's set
static Draw_screen *g_draw;

// ---------------------------------------------------------------- pictures

typedef struct { uint32_t *px; int w, h; } Picture;

// A part of the screen with ink on it.
static Picture cut_out(const Shot *s, const Task *t) {
    Picture p = {malloc((size_t)t->part.w * t->part.h * 4), t->part.w, t->part.h};
    if (!p.px) return p;
    for (int y = 0; y < p.h; y++) memcpy(p.px + (size_t)y * p.w, s->px + (size_t)(t->part.y - s->at.y + y) * s->at.w + (t->part.x - s->at.x), (size_t)p.w * 4);
    int x0 = max(0, t->ink.x - t->part.x), x1 = min(p.w, t->ink.x + t->ink.w - t->part.x), y0 = max(0, t->ink.y - t->part.y), y1 = min(p.h, t->ink.y + t->ink.h - t->part.y);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        uint32_t c = t->px[(size_t)(y + t->part.y - t->ink.y) * t->ink.w + (x + t->part.x - t->ink.x)], keep = 255 - (c >> 24), *o = &p.px[(size_t)y * p.w + x], sum = 0;
        if (keep == 255) continue;
        for (int k = 0; k < 24; k += 8) sum |= min(255u, (c >> k & 255) + ((*o >> k & 255) * keep + 127) / 255) << k;
        *o = sum;
    }
    return p;
}

// Makes it smaller if a side is longer than `most`, by averaging what each new pixel covers.
static Picture shrink(Picture p, uint32_t most) {
    int side = max(p.w, p.h);
    if (!p.px || side <= (int)most) return p;
    double k = (double)side / most;
    Picture o = {NULL, max(1, (int)(p.w / k)), max(1, (int)(p.h / k))};
    o.px = malloc((size_t)o.w * o.h * 4);
    if (!o.px) return p;
    double sx = (double)p.w / o.w, sy = (double)p.h / o.h;
    for (int y = 0; y < o.h; y++) for (int x = 0; x < o.w; x++) {
        double x0 = x * sx, x1 = x0 + sx, y0 = y * sy, y1 = y0 + sy, sum[3] = {0}, all = 0;
        for (int v = (int)y0; v < y1 && v < p.h; v++) for (int u = (int)x0; u < x1 && u < p.w; u++) {
            double part = (fmin(x1, u + 1) - fmax(x0, u)) * (fmin(y1, v + 1) - fmax(y0, v));
            uint32_t c = p.px[(size_t)v * p.w + u];
            for (int i = 0; i < 3; i++) sum[i] += (c >> i * 8 & 255) * part;
            all += part;
        }
        o.px[(size_t)y * o.w + x] = (uint32_t)(sum[0] / all + 0.5) | (uint32_t)(sum[1] / all + 0.5) << 8 | (uint32_t)(sum[2] / all + 0.5) << 16;
    }
    free(p.px);
    return o;
}

// Writes a picture to a stream, as a JPEG or a PNG.
static bool encode(IWICImagingFactory *f, IStream *to, Picture p, bool jpeg) {
    IWICBitmapEncoder *e = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    IPropertyBag2 *bag = NULL;
    WICPixelFormatGUID kind = GUID_WICPixelFormat24bppBGR;
    IWICBitmap *from = NULL;
    IWICBitmapSource *plain = NULL;
    bool ok = SUCCEEDED(IWICImagingFactory_CreateEncoder(f, jpeg ? &GUID_ContainerFormatJpeg : &GUID_ContainerFormatPng, NULL, &e)) &&
              SUCCEEDED(IWICBitmapEncoder_Initialize(e, to, WICBitmapEncoderNoCache)) && SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(e, &frame, &bag));
    if (ok && jpeg) {
        PROPBAG2 name = {.pstrName = (LPOLESTR)L"ImageQuality"};
        VARIANT v = {.vt = VT_R4, .fltVal = 0.88f};
        IPropertyBag2_Write(bag, 1, &name, &v);
    }
    ok = ok && SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, bag)) && SUCCEEDED(IWICBitmapFrameEncode_SetSize(frame, (UINT)p.w, (UINT)p.h)) &&
         SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(frame, &kind)) &&
         SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(f, (UINT)p.w, (UINT)p.h, &GUID_WICPixelFormat32bppBGR, (UINT)p.w * 4, (UINT)(p.w * p.h * 4), (BYTE *)p.px, &from)) &&
         SUCCEEDED(WICConvertBitmapSource(&kind, (IWICBitmapSource *)from, &plain)) && SUCCEEDED(IWICBitmapFrameEncode_WriteSource(frame, plain, NULL)) &&
         SUCCEEDED(IWICBitmapFrameEncode_Commit(frame)) && SUCCEEDED(IWICBitmapEncoder_Commit(e));
    if (plain) IWICBitmapSource_Release(plain);
    if (from) IWICBitmap_Release(from);
    if (bag) IPropertyBag2_Release(bag);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (e) IWICBitmapEncoder_Release(e);
    return ok;
}

static bool to_file(IWICImagingFactory *f, Picture p, const wchar_t *path) {
    IWICStream *s = NULL;
    bool ok = SUCCEEDED(IWICImagingFactory_CreateStream(f, &s)) && SUCCEEDED(IWICStream_InitializeFromFilename(s, path, GENERIC_WRITE)) && encode(f, (IStream *)s, p, true);
    if (s) IWICStream_Release(s);
    return ok;
}

// A plain bitmap for all apps, and a PNG for those that know better.
static bool to_clipboard(IWICImagingFactory *f, Picture p) {
    size_t row = ((size_t)p.w * 3 + 3) & ~(size_t)3;
    HGLOBAL plain = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + row * p.h), png = NULL;
    if (!plain) return false;
    uint8_t *to = GlobalLock(plain);
    *(BITMAPINFOHEADER *)to = (BITMAPINFOHEADER){.biSize = sizeof(BITMAPINFOHEADER), .biWidth = p.w, .biHeight = p.h, .biPlanes = 1, .biBitCount = 24, .biSizeImage = (DWORD)(row * p.h)};
    to += sizeof(BITMAPINFOHEADER);
    for (int y = 0; y < p.h; y++) for (int x = 0; x < p.w; x++) memcpy(to + (size_t)(p.h - 1 - y) * row + (size_t)x * 3, &p.px[(size_t)y * p.w + x], 3);
    GlobalUnlock(plain);
    IStream *s = NULL;
    if (SUCCEEDED(CreateStreamOnHGlobal(NULL, FALSE, &s))) {
        if (encode(f, s, p, false)) GetHGlobalFromStream(s, &png);
        IStream_Release(s);
    }
    for (int i = 0; i < 6; i++) {
        if (OpenClipboard(main_window())) {
            EmptyClipboard();
            bool ok = SetClipboardData(CF_DIB, plain) != NULL;
            if (!ok) GlobalFree(plain);
            if (png && !SetClipboardData(RegisterClipboardFormatW(L"PNG"), png)) GlobalFree(png);
            CloseClipboard();
            return ok;
        }
        Sleep(60); // another app is using it
    }
    GlobalFree(plain);
    if (png) GlobalFree(png);
    return false;
}

// ---------------------------------------------------------------- the screen

// What it's a picture of. Returns false if that's nothing.
static bool aim(Shot *s) {
    s->at = (Area){GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    if (g_only.w > 0) {
        int r = min(s->at.x + s->at.w, g_only.x + g_only.w), b = min(s->at.y + s->at.h, g_only.y + g_only.h);
        s->at = (Area){max(s->at.x, g_only.x), max(s->at.y, g_only.y), 0, 0};
        s->at.w = r - s->at.x;
        s->at.h = b - s->at.y;
    }
    return s->at.w > 0 && s->at.h > 0;
}

static bool take(Shot *s) {
    if (g_draw) return s->px != NULL;
    if (!aim(s)) return false;
    for (uint32_t i = 0; i < s->hide_n; i++) SetWindowDisplayAffinity(s->hide[i], HIDDEN);
    if (s->hide_n) { DwmFlush(); DwmFlush(); }
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = s->at.w, .biHeight = -s->at.h, .biPlanes = 1, .biBitCount = 32}};
    void *px = NULL;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &px, NULL, 0);
    if (bitmap) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        BitBlt(dc, 0, 0, s->at.w, s->at.h, screen, s->at.x, s->at.y, SRCCOPY);
        GdiFlush();
        size_t n = (size_t)s->at.w * s->at.h * 4;
        if ((s->px = malloc(n))) memcpy(s->px, px, n);
        SelectObject(dc, old);
        DeleteObject(bitmap);
    }
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    for (uint32_t i = 0; i < s->hide_n; i++) SetWindowDisplayAffinity(s->hide[i], 0);
    return s->px != NULL;
}

static bool inside(Area a, Area b) { return a.w > 0 && a.h > 0 && a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w && a.y + a.h <= b.y + b.h; }

// Forgets all but a part of it, because a whole screen takes a lot of memory.
static void crop(Shot *s, Area to) {
    if (!s->px || !inside(to, s->at)) return;
    uint32_t *px = malloc((size_t)to.w * to.h * 4);
    if (!px) return;
    for (int y = 0; y < to.h; y++) memcpy(px + (size_t)y * to.w, s->px + (size_t)(to.y - s->at.y + y) * s->at.w + (to.x - s->at.x), (size_t)to.w * 4);
    free(s->px);
    s->px = px;
    s->at = to;
}

static DWORD WINAPI shot_thread(void *arg) {
    Shot *s = arg;
    IWICImagingFactory *f = NULL;
    bool ok = take(s);
    // The ink was kept out of the picture until now.
    if (s->show) SetWindowDisplayAffinity(s->show, 0);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f);
    for (;;) {
        AcquireSRWLockExclusive(&g_lock);
        Task *t = s->tasks;
        if (t) s->tasks = t->next;
        bool end = !t && s->dropped;
        Area keep = t ? (Area){0} : s->keep;
        if (!t) s->keep = (Area){0};
        if (end) for (Shot **p = &g_shots; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
        ReleaseSRWLockExclusive(&g_lock);
        if (end) break;
        if (keep.w > 0) crop(s, keep);
        if (!t) { WaitForSingleObject(s->more, INFINITE); continue; }
        Picture p = {0};
        if (ok && f && inside(t->part, s->at)) p = shrink(cut_out(s, t), t->most);
        bool saved = p.px && (t->path[0] ? to_file(f, p, t->path) : to_clipboard(f, p));
        free(p.px);
        tell(EV_SAVED, t->id, NULL, saved, 0);
        free(t);
    }
    if (f) IWICImagingFactory_Release(f);
    CoUninitialize();
    CloseHandle(s->more);
    free(s->px);
    free(s);
    return 0;
}

// Takes a picture of all screens without these windows. `show` is one that hides itself from pictures until then.
void pen_shot(uint64_t id, const uint64_t *hide, size_t hide_n, uint64_t show) {
    Shot *s = calloc(1, sizeof *s);
    if (!s) return;
    s->id = id;
    s->show = (HWND)show;
    for (size_t i = 0; i < hide_n && s->hide_n < MOST_HIDDEN; i++) s->hide[s->hide_n++] = (HWND)hide[i];
    s->more = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (g_draw && aim(s) && (s->px = calloc((size_t)s->at.w * s->at.h, 4))) {
        s->hide[s->hide_n] = s->show;
        g_draw(&s->at, s->px, s->hide, s->hide_n + 1);
    }
    AcquireSRWLockExclusive(&g_lock);
    s->next = g_shots;
    g_shots = s;
    ReleaseSRWLockExclusive(&g_lock);
    start_thread(shot_thread, s);
}

static Shot *find(uint64_t id) {
    Shot *s = g_shots;
    while (s && (s->id != id || s->dropped)) s = s->next;
    return s;
}

// Saves a part of one as a JPEG, or copies it if there's no path. `ink` is laid over it, at `ink_at` on the screen.
// Once that's done there's an EV_SAVED with this task's number.
void pen_shot_save(uint64_t id, uint32_t task, const Area *part, const uint32_t *ink, size_t ink_n, const Area *ink_at, uint32_t most, const uint8_t *path, size_t path_n) {
    Task *t = calloc(1, sizeof *t + ink_n * 4), **at;
    if (!t) { tell(EV_SAVED, task, NULL, 0, 0); return; }
    t->id = task;
    t->most = most;
    t->part = *part;
    if (ink_n && (size_t)ink_at->w * ink_at->h <= ink_n) { t->ink = *ink_at; memcpy(t->px, ink, ink_n * 4); }
    widen(path, path_n, t->path, TEXT_CAP);
    AcquireSRWLockExclusive(&g_lock);
    Shot *s = find(id);
    if (s) {
        for (at = &s->tasks; *at; at = &(*at)->next) {}
        *at = t;
        SetEvent(s->more);
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (!s) { free(t); tell(EV_SAVED, task, NULL, 0, 0); }
}

// Keeps only this part of a picture, once what's asked of it is done.
void pen_shot_keep(uint64_t id, const Area *part) {
    AcquireSRWLockExclusive(&g_lock);
    Shot *s = find(id);
    if (s) { s->keep = *part; SetEvent(s->more); }
    ReleaseSRWLockExclusive(&g_lock);
}

// Forgets a picture, once what's asked of it is done.
void pen_shot_drop(uint64_t id) {
    AcquireSRWLockExclusive(&g_lock);
    Shot *s = find(id);
    if (s) { s->dropped = true; SetEvent(s->more); }
    ReleaseSRWLockExclusive(&g_lock);
}

void pen_shot_only(const Area *a) { g_only = *a; }
void shots_from(Draw_screen *draw) { g_draw = draw; }

// Keeps a window out of pictures until `pen_shot` shows it again.
void pen_unseen(uint64_t hwnd) { SetWindowDisplayAffinity((HWND)hwnd, HIDDEN); }
