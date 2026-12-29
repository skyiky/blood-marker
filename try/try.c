// A page to mark, and a mouse and keyboard to do it with. Only the try-out uses this.
#include "../native.h"
#include <psapi.h>

static HWND g_page;
static HFONT g_large, g_text;
static double g_k;
static uint32_t g_small;
static volatile LONG g_side, g_typed;

static const wchar_t *const kRows[6][5] = {
    {L"Service", L"Region", L"p95", L"Owner", L"Status"},    {L"billing", L"East US", L"212 ms", L"Priya", L"Healthy"}, {L"catalog", L"West US", L"148 ms", L"Sam", L"Healthy"},
    {L"orders", L"West US", L"1,840 ms", L"Dana", L"Healthy"}, {L"search", L"East US", L"96 ms", L"Lee", L"Healthy"},     {L"sessions", L"West US", L"121 ms", L"Sam", L"Healthy"},
};

static int px(double points) { return (int)(points * g_k + 0.5); }

static HFONT font(double size, int weight) { return CreateFontW(-px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); }

// The page as it's drawn, also for the picture in the README.
static void paint(HDC dc, RECT all) {
    FillRect(dc, &all, GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_large);
    TextOutW(dc, px(24), px(18), L"Services", 8);
    SelectObject(dc, g_text);
    for (int y = 0; y < 6; y++) for (int x = 0; x < 5; x++) {
        RECT r = {px(24 + 128 * x), px(103 + 40 * y), px(152 + 128 * x), px(143 + 40 * y)};
        DrawTextW(dc, kRows[y][x], -1, &r, DT_SINGLELINE | DT_VCENTER);
    }
}

// ---------------------------------------------------------------- a desktop that nobody sees

#define APART L"BloodMarkerTry"

typedef struct { HWND list[64]; int n; } Shown;

static BOOL CALLBACK add_shown(HWND h, LPARAM arg) {
    Shown *s = (Shown *)arg;
    DWORD process = 0;
    GetWindowThreadProcessId(h, &process);
    if (process == GetCurrentProcessId() && IsWindowVisible(h) && s->n < 64) s->list[s->n++] = h;
    return TRUE;
}

// Lays a part of a window's picture over what's below it. Without a canvas it covers that.
static void lay(const Area *at, uint32_t *px, RECT r, const uint32_t *from, int stride, const Canvas *c) {
    for (int y = max(r.top, at->y); y < min(r.bottom, at->y + at->h); y++) for (int x = max(r.left, at->x); x < min(r.right, at->x + at->w); x++) {
        uint32_t top = from[(size_t)(y - r.top) * stride + (x - r.left)], *to = &px[(size_t)(y - at->y) * at->w + (x - at->x)], sum = 0;
        if (!c) { *to = top; continue; }
        uint32_t keep = 255 - ((top >> 24) * c->alpha + 127) / 255;
        for (int k = 0; k < 24; k += 8) sum |= min(255u, ((top >> k & 255) * c->alpha + 127) / 255 + ((*to >> k & 255) * keep + 127) / 255) << k;
        *to = sum;
    }
}

// The try-out's windows as they'd be on a screen, from the lowest to the highest.
static void draw_apart(const Area *at, uint32_t *px, const HWND *without, uint32_t n) {
    Shown s = {0};
    EnumWindows(add_shown, (LPARAM)&s);
    while (s.n--) {
        HWND h = s.list[s.n];
        DWORD unseen = 0;
        RECT r;
        wchar_t kind[32] = L"";
        bool skip = GetWindowDisplayAffinity(h, &unseen) && unseen;
        for (uint32_t i = 0; i < n; i++) skip = skip || without[i] == h;
        if (skip || !GetWindowRect(h, &r) || IsRectEmpty(&r)) continue;
        GetClassNameW(h, kind, 32);
        if (!wcscmp(kind, L"BloodMarker")) {
            const Canvas *c = (const Canvas *)GetWindowLongPtrW(h, GWLP_USERDATA);
            if (c && c->px && r.right - r.left <= c->w && r.bottom - r.top <= c->h) lay(at, px, r, c->px, c->w, c);
            continue;
        }
        BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = r.right - r.left, .biHeight = r.top - r.bottom, .biPlanes = 1, .biBitCount = 32}};
        void *from = NULL;
        HDC dc = CreateCompatibleDC(NULL);
        HBITMAP b = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &from, NULL, 0);
        if (b) {
            HGDIOBJ old = SelectObject(dc, b);
            PrintWindow(h, dc, 0);
            GdiFlush();
            lay(at, px, r, from, r.right - r.left, NULL);
            SelectObject(dc, old);
            DeleteObject(b);
        }
        DeleteDC(dc);
    }
}

// Runs this program again on a desktop of its own, so that it doesn't get in anyone's way. Returns 0 if this is already
// that one, or else one more than its exit code.
uint32_t try_apart(void) {
    wchar_t name[64] = L"", line[4 * TEXT_CAP];
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, name, sizeof name, NULL);
    if (!wcscmp(name, APART)) { g_apart = true; shots_from(draw_apart); return 0; }
    HDESK desk = CreateDesktopW(APART, NULL, NULL, 0, GENERIC_ALL, NULL);
    // It ends with this one.
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK};
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    STARTUPINFOW start = {.cb = sizeof start, .lpDesktop = (wchar_t *)APART, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = GetStdHandle(STD_INPUT_HANDLE), .hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE), .hStdError = GetStdHandle(STD_ERROR_HANDLE)};
    PROCESS_INFORMATION p;
    DWORD code = 1;
    lstrcpynW(line, GetCommandLineW(), 4 * TEXT_CAP);
    if (!desk || !CreateProcessW(NULL, line, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &start, &p)) return 2;
    AssignProcessToJobObject(job, p.hProcess);
    ResumeThread(p.hThread);
    WaitForSingleObject(p.hProcess, INFINITE);
    GetExitCodeProcess(p.hProcess, &code);
    CloseDesktop(desk);
    return code + 1;
}

uint64_t try_front(void) { return (uint64_t)front_window(); }

// ---------------------------------------------------------------- the page

// A dropdown, which closes as they do: once another window gets the keyboard.
static volatile HWND g_drop;
static HWND g_front;
static LRESULT CALLBACK drop_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && front_window() != g_front) DestroyWindow(h);
    if (m == WM_DESTROY) g_drop = NULL;
    if (m == WM_PAINT) {
        PAINTSTRUCT p;
        RECT r;
        GetClientRect(h, &r);
        HDC dc = BeginPaint(h, &p);
        FillRect(dc, &r, GetSysColorBrush(COLOR_MENU));
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_text);
        static const wchar_t *const kItems[] = {L"Last hour", L"Last day", L"Last week"};
        for (int i = 0; i < 3; i++) TextOutW(dc, px(16), px(12 + 34 * i), kItems[i], (int)wcslen(kItems[i]));
        EndPaint(h, &p);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void open_drop(bool owned) {
    HINSTANCE me = GetModuleHandleW(NULL);
    POINT at = {px(230), px(200)};
    ClientToScreen(g_page, &at);
    RegisterClassExW(&(WNDCLASSEXW){.cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = drop_proc, .hInstance = me, .lpszClassName = L"BloodMarkerDrop"});
    g_front = front_window();
    g_drop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"BloodMarkerDrop", L"", WS_POPUP | WS_BORDER, at.x, at.y, px(170), px(120), owned ? g_page : NULL, NULL, me, NULL);
    ShowWindow(g_drop, SW_SHOWNOACTIVATE);
    SetTimer(g_drop, 1, 30, NULL);
}

static LRESULT CALLBACK page_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_APP) open_drop(w != 0);
    if (m == WM_XBUTTONDOWN && GET_XBUTTON_WPARAM(w) == XBUTTON2) InterlockedAdd(&g_side, 1);
    if (m == WM_XBUTTONUP && GET_XBUTTON_WPARAM(w) == XBUTTON2) { InterlockedAdd(&g_side, 10); return TRUE; }
    if (m == WM_LBUTTONDOWN) SetForegroundWindow(h);
    if (m == WM_KEYDOWN) InterlockedIncrement(&g_typed);
    if (m == WM_CLOSE) DestroyWindow(h);
    if (m == WM_DESTROY) PostQuitMessage(0);
    if (m == WM_MOUSEACTIVATE && LOWORD(l) == HTCLIENT) return MA_ACTIVATE;
    if (m == WM_PAINT) {
        PAINTSTRUCT p;
        RECT r;
        GetClientRect(h, &r);
        paint(BeginPaint(h, &p), r);
        EndPaint(h, &p);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI page_thread(void *ready) {
    HINSTANCE me = GetModuleHandleW(NULL);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = px(g_small ? 660 : 1080), h = px(g_small ? 380 : 560);
    // The small one is out of the way.
    int x = g_small ? work.right - w - px(20) : (work.left + work.right - w) / 2, y = g_small ? work.bottom - h - px(20) : (work.top + work.bottom - h) / 2;
    RegisterClassExW(&(WNDCLASSEXW){.cbSize = sizeof(WNDCLASSEXW), .lpfnWndProc = page_proc, .hInstance = me, .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = L"BloodMarkerPage"});
    g_page = CreateWindowExW(WS_EX_TOPMOST, L"BloodMarkerPage", L"Services", WS_POPUP, x, y, w, h, NULL, NULL, me, NULL);
    ShowWindow(g_page, SW_SHOWNOACTIVATE);
    UpdateWindow(g_page);
    SetEvent(ready);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) DispatchMessageW(&m);
    return 0;
}

static void prepare(double k) {
    g_k = k;
    g_large = font(34, FW_SEMIBOLD);
    g_text = font(14, FW_NORMAL);
}

uint64_t try_page(uint32_t small) {
    HANDLE ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_small = small;
    prepare(GetDpiForSystem() / 96.0);
    CloseHandle(CreateThread(NULL, 0, page_thread, ready, 0, NULL));
    WaitForSingleObject(ready, INFINITE);
    return (uint64_t)g_page;
}

// Some apps say which window a dropdown belongs to, and some don't.
void try_drop(uint32_t owned) { SendMessageW(g_page, WM_APP, owned, 0); }
uint64_t try_dropped(void) { return (uint64_t)g_drop; }

void try_close(void) { PostMessageW(g_page, WM_CLOSE, 0, 0); }

void try_title(const uint8_t *text, size_t n) {
    wchar_t w[TEXT_CAP];
    widen(text, n, w, TEXT_CAP);
    SetWindowTextW(g_page, w);
}

void try_top(uint32_t on) { SetWindowPos(g_page, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }

// How often the forward button went down on the page, plus ten for each time it came up.
uint32_t try_side(void) { return (uint32_t)InterlockedExchange(&g_side, 0); }
uint32_t try_typed(void) { return (uint32_t)InterlockedExchange(&g_typed, 0); }

// Draws the page into a picture.
void try_paint(uint32_t *out, size_t n, int32_t w, int32_t h, double scale) {
    BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = w, .biHeight = -h, .biPlanes = 1, .biBitCount = 32}};
    void *at = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP b = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &at, NULL, 0);
    if (b && (size_t)w * h <= n) {
        SelectObject(dc, b);
        prepare(scale);
        paint(dc, (RECT){0, 0, w, h});
        GdiFlush();
        for (size_t i = 0; i < (size_t)w * h; i++) out[i] = ((uint32_t *)at)[i] | 0xff000000u;
    }
    DeleteDC(dc);
    DeleteObject(b);
}

// ---------------------------------------------------------------- a mouse and a keyboard

static void mouse(DWORD flags, DWORD data, LONG x, LONG y) { SendInput(1, &(INPUT){.type = INPUT_MOUSE, .mi = {.dx = x, .dy = y, .mouseData = data, .dwFlags = flags}}, sizeof(INPUT)); }

void try_move(int32_t x, int32_t y) {
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, 0, (LONG)(((int64_t)x * 65536 + w - 1) / w), (LONG)(((int64_t)y * 65536 + h - 1) / h));
}
void try_click(uint32_t down) { mouse(down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP, 0, 0, 0); }
void try_forward(uint32_t down) { mouse(down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP, XBUTTON2, 0, 0); }
void try_key(uint32_t key, uint32_t down) { SendInput(1, &(INPUT){.type = INPUT_KEYBOARD, .ki = {.wVk = (WORD)key, .dwFlags = down ? 0 : KEYEVENTF_KEYUP}}, sizeof(INPUT)); }

// Whether capitals are on. Only a new thread is sure to know, because others hear about keys through their windows.
static DWORD WINAPI capitals_thread(void *out) { *(uint32_t *)out = GetKeyState(VK_CAPITAL) & 1; return 0; }
uint32_t try_capitals(void) {
    uint32_t on = 0;
    HANDLE t = CreateThread(NULL, 0, capitals_thread, &on, 0, NULL);
    if (t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
    return on;
}

void try_letter(uint32_t c) {
    for (DWORD up = 0; up <= KEYEVENTF_KEYUP; up += KEYEVENTF_KEYUP) SendInput(1, &(INPUT){.type = INPUT_KEYBOARD, .ki = {.wScan = (WORD)c, .dwFlags = KEYEVENTF_UNICODE | up}}, sizeof(INPUT));
}

void try_pointer(Area *out) {
    POINT p;
    GetCursorPos(&p);
    *out = (Area){p.x, p.y, 0, 0};
}


uint64_t try_memory(void) {
    PROCESS_MEMORY_COUNTERS_EX m = {.cb = sizeof m};
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&m, sizeof m);
    return m.PrivateUsage;
}

uint32_t try_handles(void) {
    DWORD n = 0;
    GetProcessHandleCount(GetCurrentProcess(), &n);
    return n;
}
