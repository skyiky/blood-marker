// The app's windows, what Windows says to them, and small things such as the clipboard.
#include "native.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wtsapi32.h>

#define WM_ICON (WM_APP + 1)
#define EVENTS 4096

static HANDLE g_wake;
static HWND g_main;

int widen(const uint8_t *s, size_t n, wchar_t *out, int cap) {
    int k = n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, out, cap - 1) : 0;
    out[k > 0 ? k : 0] = 0;
    return k > 0 ? k : 0;
}

uint64_t narrow(const wchar_t *w, uint8_t *out, size_t cap) {
    int len = (int)wcslen(w);
    int k = len ? WideCharToMultiByte(CP_UTF8, 0, w, len, (char *)out, (int)cap, NULL, NULL) : 0;
    return k > 0 ? (uint64_t)k : 0;
}

double pen_now(void) {
    static double tick;
    LARGE_INTEGER n;
    if (tick == 0) { QueryPerformanceFrequency(&n); tick = 1.0 / (double)n.QuadPart; }
    QueryPerformanceCounter(&n);
    return (double)n.QuadPart * tick;
}

HWND main_window(void) { return g_main; }

// The window with the keyboard. Windows only says so for a desktop that's shown. On another it's one of the app's, if any.
bool g_apart;
HWND front_window(void) {
    if (!g_apart) return GetForegroundWindow();
    GUITHREADINFO info = {.cbSize = sizeof info};
    GetGUIThreadInfo(GetWindowThreadProcessId(g_main, NULL), &info);
    return info.hwndActive;
}

void start_thread(LPTHREAD_START_ROUTINE run, void *arg) {
    HANDLE t = CreateThread(NULL, 0, run, arg, 0, NULL);
    if (t) CloseHandle(t);
}

// ---------------------------------------------------------------- events

static SRWLOCK g_lock = SRWLOCK_INIT; // guards the queue
static Event g_events[EVENTS];
static uint32_t g_first, g_count;

void wake(void) { SetEvent(g_wake); }

void tell(uint32_t kind, uint32_t key, HWND hwnd, int x, int y) {
    AcquireSRWLockExclusive(&g_lock);
    // Without any space left the app loop is stuck, and then the oldest is the least useful.
    if (g_count == EVENTS) { g_first = (g_first + 1) % EVENTS; g_count--; }
    g_events[(g_first + g_count++) % EVENTS] = (Event){kind, key, (uint64_t)hwnd, x, y, pen_now()};
    ReleaseSRWLockExclusive(&g_lock);
    wake();
}

uint32_t pen_next(Event *out) {
    AcquireSRWLockExclusive(&g_lock);
    bool any = g_count > 0;
    if (any) { *out = g_events[g_first]; g_first = (g_first + 1) % EVENTS; g_count--; }
    ReleaseSRWLockExclusive(&g_lock);
    return any;
}

// Handles messages, after sleeping for up to this long until there's something to do.
void pen_wait(uint32_t ms) {
    if (ms) MsgWaitForMultipleObjectsEx(1, &g_wake, ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    else ResetEvent(g_wake);
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        if (m.message == WM_HOTKEY && !m.hwnd) { tell(EV_HOTKEY, (uint32_t)m.wParam, NULL, 0, 0); continue; }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_WTSSESSION_CHANGE) tell(EV_LOCK, (uint32_t)w, NULL, 0, 0);
    return DefWindowProcW(h, m, w, l);
}

// ---------------------------------------------------------------- windows

static void free_canvas(Canvas *c) {
    if (c->dc) { SelectObject(c->dc, c->old); DeleteObject(c->bitmap); DeleteDC(c->dc); }
}

static LRESULT CALLBACK card_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Canvas *c = (Canvas *)GetWindowLongPtrW(h, GWLP_USERDATA);
    int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
    switch (m) {
        // A click doesn't take the keyboard away, unless it's in the text field.
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT t = {.cbSize = sizeof t, .dwFlags = TME_LEAVE, .hwndTrack = h};
            TrackMouseEvent(&t);
            tell(EV_MOVE, 0, h, x, y);
            return 0;
        }
        case WM_SETCURSOR: if (LOWORD(l) == HTCLIENT) return TRUE; break; // it depends on what's under it
        case WM_MOUSELEAVE: tell(EV_LEAVE, 0, h, 0, 0); return 0;
        case WM_LBUTTONDOWN: SetCapture(h); tell(EV_DOWN, (uint32_t)w, h, x, y); return 0;
        case WM_LBUTTONUP: ReleaseCapture(); tell(EV_UP, 0, h, x, y); return 0;
        case WM_MOUSEWHEEL: tell(EV_WHEEL, 0, h, 0, GET_WHEEL_DELTA_WPARAM(w)); return 0;
        case WM_KEYDOWN: tell(EV_KEY, (uint32_t)w, h, GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0); return 0;
        case WM_CHAR:
            if (IS_HIGH_SURROGATE(w)) { if (c) c->high = (wchar_t)w; return 0; }
            if (IS_LOW_SURROGATE(w)) { if (c && c->high) tell(EV_LETTER, 0x10000 + ((c->high - 0xD800u) << 10) + ((uint32_t)w - 0xDC00u), h, 0, 0); return 0; }
            if (w >= 32 && w != 127) tell(EV_LETTER, (uint32_t)w, h, 0, 0);
            return 0;
        case WM_KILLFOCUS: tell(EV_BLUR, 0, h, 0, 0); return 0;
        case WM_NCDESTROY: if (c) { SetWindowLongPtrW(h, GWLP_USERDATA, 0); free_canvas(c); free(c); } break;
    }
    return DefWindowProcW(h, m, w, l);
}

// Call first. Returns 0 if the pen is running already.
uint32_t pen_begin(const uint8_t *name, size_t n) {
    wchar_t only[TEXT_CAP] = L"Local\\";
    widen(name, n, only + 6, TEXT_CAP - 6);
    CreateMutexW(NULL, FALSE, only);
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    // It rarely has much to do, but ink shouldn't stutter while other programs keep the processor busy.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HINSTANCE me = GetModuleHandleW(NULL);
    HCURSOR arrow = LoadCursorW(NULL, IDC_ARROW);
    RegisterClassExW(&(WNDCLASSEXW){.cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = card_proc, .hInstance = me, .hCursor = arrow, .lpszClassName = L"BloodMarker"});
    RegisterClassExW(&(WNDCLASSEXW){.cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = main_proc, .hInstance = me, .lpszClassName = L"BloodMarkerMain"});
    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, L"BloodMarkerMain", L"Blood Marker", WS_POPUP, 0, 0, 0, 0, NULL, NULL, me, NULL);
    WTSRegisterSessionNotification(g_main, NOTIFY_FOR_THIS_SESSION);
    return 1;
}

// Has the runtime write about crashes at the end of this file.
void pen_crashes(const uint8_t *path, size_t n) {
    wchar_t w[TEXT_CAP];
    widen(path, n, w, TEXT_CAP);
    HANDLE f = CreateFileW(w, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) SetStdHandle(STD_ERROR_HANDLE, f);
}

// A see-through window above all others. Clicks go through it, unless it's `solid`. Windows keeps it above `below`.
uint64_t pen_window(uint32_t solid, uint64_t below) {
    DWORD ex = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | (solid ? 0 : WS_EX_TRANSPARENT);
    HWND h = CreateWindowExW(ex, L"BloodMarker", L"Blood Marker", WS_POPUP, 0, 0, 1, 1, (HWND)below, NULL, GetModuleHandleW(NULL), NULL);
    if (h) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)calloc(1, sizeof(Canvas)));
    return (uint64_t)h;
}

void pen_close(uint64_t h) { DestroyWindow((HWND)h); }

// Makes sure that a window's picture has space for this size. Returns 1 if it's a new one, without what was in it.
uint32_t pen_room(uint64_t hwnd, int32_t w, int32_t h) {
    Canvas *c = (Canvas *)GetWindowLongPtrW((HWND)hwnd, GWLP_USERDATA);
    if (!c || (c->w >= w && c->h >= h)) return 0;
    Canvas n = {.w = max(w, c->w), .h = max(h, c->h), .high = c->high, .alpha = c->alpha};
    BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = n.w, .biHeight = -n.h, .biPlanes = 1, .biBitCount = 32}};
    n.dc = CreateCompatibleDC(NULL);
    n.bitmap = CreateDIBSection(n.dc, &info, DIB_RGB_COLORS, (void **)&n.px, NULL, 0);
    if (!n.bitmap) { DeleteDC(n.dc); return 0; }
    n.old = SelectObject(n.dc, n.bitmap);
    free_canvas(c);
    *c = n;
    return 1;
}

// Replaces a part of a window's picture. The first pixel goes to the part's corner, and rows are `stride` apart.
void pen_draw(uint64_t hwnd, const uint32_t *px, size_t n, uint64_t stride, const Area *part) {
    Canvas *c = (Canvas *)GetWindowLongPtrW((HWND)hwnd, GWLP_USERDATA);
    if (!c || part->x < 0 || part->y < 0 || part->w <= 0 || part->h <= 0 || part->x + part->w > c->w || part->y + part->h > c->h || stride * (uint64_t)(part->h - 1) + (uint64_t)part->w > n) return;
    for (int y = 0; y < part->h; y++) memcpy(c->px + (size_t)(part->y + y) * c->w + part->x, px + y * stride, (size_t)part->w * 4);
}

// Puts it on the screen, this visible from 0 to 255. If only a part is new, Windows doesn't have to take the rest again.
void pen_place(uint64_t hwnd, const Area *at, uint32_t alpha, const Area *fresh) {
    HWND h = (HWND)hwnd;
    Canvas *c = (Canvas *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!c || !c->dc || at->w > c->w || at->h > c->h) return;
    c->alpha = (uint8_t)alpha;
    BLENDFUNCTION blend = {.SourceConstantAlpha = (BYTE)alpha, .AlphaFormat = AC_SRC_ALPHA};
    RECT part = {fresh->x, fresh->y, fresh->x + fresh->w, fresh->y + fresh->h};
    UPDATELAYEREDWINDOWINFO info = {.cbSize = sizeof info, .pptDst = &(POINT){at->x, at->y}, .psize = &(SIZE){at->w, at->h}, .hdcSrc = c->dc, .pptSrc = &(POINT){0}, .pblend = &blend, .dwFlags = ULW_ALPHA, .prcDirty = fresh->w > 0 ? &part : NULL};
    UpdateLayeredWindowIndirect(h, &info);
    if (!IsWindowVisible(h)) SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Waits until the screen shows the next picture.
void pen_frame(void) { DwmFlush(); }

// Gives a card the keyboard, or takes it away again. Returns the window that had it.
uint64_t pen_focus(uint64_t hwnd, uint32_t on) {
    HWND h = (HWND)hwnd, front = front_window();
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    SetWindowLongPtrW(h, GWL_EXSTYLE, on ? ex & ~(LONG_PTR)WS_EX_NOACTIVATE : ex | WS_EX_NOACTIVATE);
    if (on) {
        // Windows only lets the app come to the front that had the last input, and this empty one counts.
        SendInput(1, &(INPUT){.type = INPUT_MOUSE}, sizeof(INPUT));
        SetForegroundWindow(h);
        SetFocus(h);
    }
    return (uint64_t)front;
}

uint64_t pen_foremost(void) { return (uint64_t)front_window(); }

// Gives the keyboard back to the app that had it.
void pen_front(uint64_t hwnd) { SetForegroundWindow((HWND)hwnd); }

// Where a keyboard for Chinese and the like shows what's being typed.
void pen_caret(uint64_t hwnd, int32_t x, int32_t y) {
    HIMC c = ImmGetContext((HWND)hwnd);
    if (!c) return;
    ImmSetCompositionWindow(c, &(COMPOSITIONFORM){.dwStyle = CFS_POINT, .ptCurrentPos = {x, y}});
    ImmReleaseContext((HWND)hwnd, c);
}

void pen_cursor(uint32_t hand) { SetCursor(LoadCursorW(NULL, hand == 2 ? IDC_IBEAM : hand ? IDC_HAND : IDC_ARROW)); }

// ---------------------------------------------------------------- other windows, screens and keys

// The window you'd click at this point.
uint64_t pen_window_at(int32_t x, int32_t y) { return (uint64_t)GetAncestor(WindowFromPoint((POINT){x, y}), GA_ROOT); }

// Whether it's a dropdown, a menu or the like, which has its own window but closes by itself.
static bool pops_up(HWND h) {
    LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE), ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    wchar_t kind[32] = L"";
    GetClassNameW(h, kind, 32);
    if (!(style & WS_POPUP) || (style & WS_CAPTION) == WS_CAPTION || ex & WS_EX_APPWINDOW || !wcscmp(kind, L"Progman") || !wcscmp(kind, L"WorkerW") || !wcsncmp(kind, L"Shell_", 6)) return false;
    return ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) || !GetWindowTextLengthW(h);
}

typedef struct { HWND not; DWORD process; RECT at; HWND found; } Search;

static BOOL CALLBACK is_host(HWND h, LPARAM arg) {
    Search *s = (Search *)arg;
    DWORD process = 0, cloaked = 0;
    RECT r, both;
    GetWindowThreadProcessId(h, &process);
    if (h == s->not || process != s->process || !IsWindowVisible(h) || IsIconic(h) || pops_up(h) || !GetWindowTextLengthW(h)) return TRUE;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    if (cloaked || !GetWindowRect(h, &r) || !IntersectRect(&both, &r, &s->at)) return TRUE;
    s->found = h;
    return FALSE;
}

// The window that a dropdown belongs to, or 0 if that's unknown. Any other window belongs to itself.
uint64_t pen_host(uint64_t hwnd) {
    HWND h = (HWND)hwnd, up = h;
    if (!h || !pops_up(h)) return hwnd;
    while (up && pops_up(up)) up = GetWindow(up, GW_OWNER);
    RECT r;
    if (up && IsWindowVisible(up) && GetWindowRect(up, &r) && !IsRectEmpty(&r)) return (uint64_t)up;
    // Not every app tells Windows, so it's the foremost window of the same program that touches it.
    Search s = {.not = h};
    GetWindowThreadProcessId(h, &s.process);
    GetWindowRect(h, &s.at);
    InflateRect(&s.at, 8, 8);
    EnumWindows(is_host, (LPARAM)&s);
    return (uint64_t)s.found;
}

static Area area_of(RECT r) { return (Area){r.left, r.top, r.right - r.left, r.bottom - r.top}; }

// Where a window is, without the invisible border Windows adds. Returns 0 if it's gone, 1, or 2 if it's minimized.
uint32_t pen_bounds(uint64_t hwnd, Area *out) {
    RECT r = {0};
    if (!IsWindow((HWND)hwnd)) return 0;
    if (FAILED(DwmGetWindowAttribute((HWND)hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) GetWindowRect((HWND)hwnd, &r);
    *out = area_of(r);
    return IsIconic((HWND)hwnd) ? 2 : 1;
}

// All screens together.
void pen_desktop(Area *out) { *out = (Area){GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN)}; }

// Windows titles the desktop "Program Manager", or nothing at all.
uint64_t pen_title(uint64_t hwnd, uint8_t *out, size_t cap) {
    wchar_t w[TEXT_CAP], kind[32] = L"";
    GetClassNameW((HWND)hwnd, kind, 32);
    if (!wcscmp(kind, L"Progman") || !wcscmp(kind, L"WorkerW")) return narrow(L"Desktop", out, cap);
    GetWindowTextW((HWND)hwnd, w, 300);
    return narrow(w, out, cap);
}

// The name of the program a window belongs to, such as "chrome".
uint64_t pen_program(uint64_t hwnd, uint8_t *out, size_t cap) {
    wchar_t path[TEXT_CAP] = L"";
    DWORD id = 0, n = TEXT_CAP;
    GetWindowThreadProcessId((HWND)hwnd, &id);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (p) { if (!QueryFullProcessImageNameW(p, 0, path, &n)) path[0] = 0; CloseHandle(p); }
    wchar_t *name = wcsrchr(path, L'\\'), *dot;
    name = name ? name + 1 : path;
    if ((dot = wcsrchr(name, L'.'))) *dot = 0;
    return narrow(name, out, cap);
}

// The screen at this point, and its part without the taskbar. Returns its DPI.
uint32_t pen_screen(int32_t x, int32_t y, Area *all, Area *work) {
    MONITORINFO info = {.cbSize = sizeof info};
    HMONITOR m = MonitorFromPoint((POINT){x, y}, MONITOR_DEFAULTTONEAREST);
    UINT dx = 96, dy;
    GetMonitorInfoW(m, &info);
    *all = area_of(info.rcMonitor);
    *work = area_of(info.rcWork);
    return SUCCEEDED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy)) ? dx : 96;
}

// Takes a key for the app loop, or gives it back. Returns whether that worked.
uint32_t pen_hotkey(uint32_t key, uint32_t on) {
    if (!on) return UnregisterHotKey(NULL, (int)key) != 0;
    return RegisterHotKey(NULL, (int)key, MOD_NOREPEAT, key) != 0;
}

uint32_t pen_animations(void) { BOOL on = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0); return on != 0; }


void pen_copy(const uint8_t *text, size_t n) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * sizeof(wchar_t));
    if (!g) return;
    widen(text, n, GlobalLock(g), (int)n + 1);
    GlobalUnlock(g);
    if (OpenClipboard(g_main)) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, g)) g = NULL;
        CloseClipboard();
    }
    if (g) GlobalFree(g);
}

uint64_t pen_paste(uint8_t *out, size_t cap) {
    uint64_t n = 0;
    if (!OpenClipboard(g_main)) return 0;
    HANDLE g = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *w = g ? GlobalLock(g) : NULL;
    if (w) { n = narrow(w, out, cap); GlobalUnlock(g); }
    CloseClipboard();
    return n;
}

// Where the pen itself is.
uint64_t pen_self(uint8_t *out, size_t cap) {
    wchar_t path[TEXT_CAP];
    DWORD n = GetModuleFileNameW(NULL, path, TEXT_CAP);
    return n && n < TEXT_CAP ? narrow(path, out, cap) : 0;
}

// Where a program is that Windows knows by name, if it does.
uint64_t pen_find(const uint8_t *name, size_t n, uint8_t *out, size_t cap) {
    wchar_t want[TEXT_CAP], path[TEXT_CAP];
    widen(name, n, want, TEXT_CAP);
    DWORD got = SearchPathW(NULL, want, NULL, TEXT_CAP, path, NULL);
    return got && got < TEXT_CAP ? narrow(path, out, cap) : 0;
}

// Opens a page in the browser.
void pen_open(const uint8_t *address, size_t n) {
    wchar_t at[TEXT_CAP];
    widen(address, n, at, TEXT_CAP);
    ShellExecuteW(NULL, L"open", at, NULL, NULL, SW_SHOWNORMAL);
}

// mode 0 asks, 1 turns on, 2 turns off, 3 corrects it if the pen was moved. Returns whether the pen starts with Windows.
uint32_t pen_login(uint32_t mode) {
    static const wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", kName[] = L"BloodMarker";
    if (mode == 3) {
        wchar_t old[TEXT_CAP] = L"";
        DWORD size = sizeof old - sizeof(wchar_t);
        if (RegGetValueW(HKEY_CURRENT_USER, kRun, kName, RRF_RT_REG_SZ, NULL, old, &size) == ERROR_SUCCESS) {
            wchar_t *path = old[0] == '"' ? old + 1 : old, *end = wcschr(path, '"');
            if (end) *end = 0;
            if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) mode = 1;
        }
    }
    if (mode == 1) {
        wchar_t cmd[TEXT_CAP + 2] = L"\"";
        DWORD n = GetModuleFileNameW(NULL, cmd + 1, TEXT_CAP);
        wcscpy_s(cmd + 1 + n, 2, L"\"");
        RegSetKeyValueW(HKEY_CURRENT_USER, kRun, kName, REG_SZ, cmd, (n + 3) * sizeof(wchar_t));
    } else if (mode == 2) RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, kName);
    return RegGetValueW(HKEY_CURRENT_USER, kRun, kName, RRF_RT_REG_SZ, NULL, NULL, NULL) == ERROR_SUCCESS;
}

// ---------------------------------------------------------------- the tray icon

static NOTIFYICONDATAW g_icon;
static UINT g_taskbar;
static volatile LONG g_ticks; // of the menu's items, the first one in the lowest bit

static LRESULT CALLBACK tray_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == g_taskbar && m) Shell_NotifyIconW(NIM_ADD, &g_icon); // Explorer started again
    if (m == WM_ICON && l == NIN_BALLOONUSERCLICK) tell(EV_MENU, 9, NULL, 0, 0);
    if (m == WM_ICON && (l == WM_RBUTTONUP || l == WM_LBUTTONUP)) {
        POINT p;
        GetCursorPos(&p);
        HMENU menu = CreatePopupMenu();
        static const wchar_t *const kItems[] = {L"Check my words before sending", L"Sounds when listening starts and ends", L"Start with Windows", L"Pause", L"Quit"};
        // What's missing comes first.
        if (g_ticks & 0x100) AppendMenuW(menu, 0, 6, L"Get OpenCode, which the pen needs...");
        if (g_ticks & 0x200) AppendMenuW(menu, 0, 7, L"Get Hex, to talk instead of typing...");
        if (g_ticks & 0x300) AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        for (int i = 0; i < 5; i++) {
            if (i == 3) { AppendMenuW(menu, MF_SEPARATOR, 0, NULL); AppendMenuW(menu, 0, 8, L"How to use it"); }
            AppendMenuW(menu, g_ticks >> i & 1 ? MF_CHECKED : 0, (UINT_PTR)i + 1, kItems[i]);
        }
        SetForegroundWindow(h); // or the menu wouldn't close by clicking elsewhere
        int pick = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN, p.x, p.y, 0, h, NULL);
        DestroyMenu(menu);
        if (pick) tell(EV_MENU, (uint32_t)pick, NULL, 0, 0);
    }
    return DefWindowProcW(h, m, w, l);
}

// It has its own thread, because Windows waits for as long as the menu is open.
static DWORD WINAPI tray_thread(void *arg) {
    (void)arg;
    HINSTANCE me = GetModuleHandleW(NULL);
    RegisterClassExW(&(WNDCLASSEXW){.cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = tray_proc, .hInstance = me, .lpszClassName = L"BloodMarkerTray"});
    g_taskbar = RegisterWindowMessageW(L"TaskbarCreated");
    g_icon.hWnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"BloodMarkerTray", L"Blood Marker", WS_POPUP, 0, 0, 0, 0, NULL, NULL, me, NULL);
    Shell_NotifyIconW(NIM_ADD, &g_icon);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

// `note` is a message to show, which warns if it's `bad`. A click on it is item 9 of the menu.
void pen_tray(const uint32_t *px, size_t n, uint32_t size, const uint8_t *name, size_t name_n, const uint8_t *note, size_t note_n, uint32_t bad) {
    if (n < (size_t)size * size) return;
    HBITMAP color = CreateBitmap((int)size, (int)size, 1, 32, px), mask = CreateBitmap((int)size, (int)size, 1, 1, NULL);
    g_icon = (NOTIFYICONDATAW){.cbSize = sizeof g_icon, .uID = 1, .uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP, .uCallbackMessage = WM_ICON};
    g_icon.hIcon = CreateIconIndirect(&(ICONINFO){.fIcon = TRUE, .hbmColor = color, .hbmMask = mask});
    DeleteObject(color);
    DeleteObject(mask);
    widen(name, name_n, g_icon.szTip, 128);
    if (note_n) { g_icon.uFlags |= NIF_INFO; g_icon.dwInfoFlags = bad ? NIIF_WARNING : NIIF_INFO; wcscpy_s(g_icon.szInfoTitle, 64, L"Blood Marker"); widen(note, note_n, g_icon.szInfo, 256); }
    start_thread(tray_thread, NULL);
}

void pen_tray_ticks(uint32_t ticks) { g_ticks = (LONG)ticks; }

void pen_tray_end(void) { if (g_icon.hWnd) Shell_NotifyIconW(NIM_DELETE, &g_icon); }
