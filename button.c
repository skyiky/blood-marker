// Watches the pen buttons, which are side buttons of the mouse or keys. Every mouse movement on the PC waits for
// this, and with Caps Lock every key too, so it has its own thread and only passes things on.
#include "native.h"
#include <math.h>

#define MINE 0x5ED9E4u // marks the clicks this sends itself
#define MOST_KEYS 8
#define WM_REPLAY (WM_APP + 1)

static HHOOK g_hook, g_key_hook;
static DWORD g_thread;
static uint32_t g_sides, g_keys[MOST_KEYS], g_key_n; // the sides are 1 for back and 2 for forward, or 3 for both
static uint32_t g_held, g_taken; // the side or key that draws, and the sides that are down without other apps knowing
static uint32_t g_again; // what turned out to be only a click
static DWORD g_caps_at; // when Caps Lock last said it's down, or 0
static volatile LONG g_paused, g_scrolls, g_touched;
static POINT g_seen;

// Games keep their buttons. Browsers, terminals and slides can fill the screen too, but there the pen is useful.
static bool in_game(void) {
    HWND front = GetForegroundWindow();
    if (!front || (GetWindowLongPtrW(front, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return false;
    MONITORINFO info = {.cbSize = sizeof info};
    RECT r;
    GetWindowRect(front, &r);
    GetMonitorInfoW(MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST), &info);
    if (!EqualRect(&r, &info.rcMonitor)) return false;
    static const wchar_t *const kUseful[] = {L"Chrome_WidgetWin_1", L"MozillaWindowClass", L"CASCADIA_HOSTING_WINDOW_CLASS", L"screenClass", L"Progman", L"WorkerW", L"ApplicationFrameWindow"};
    wchar_t name[128] = L"";
    GetClassNameW(front, name, 128);
    for (int i = 0; i < 7; i++) if (!wcscmp(name, kUseful[i])) return false;
    return true;
}

static void pen_goes(uint32_t what, uint32_t kind, uint32_t key, POINT p) {
    g_held = kind == EV_PEN_DOWN ? what : 0;
    if (kind == EV_PEN_UP) g_again = what;
    tell(kind, key, NULL, p.x, p.y);
}

static bool side_chosen(uint32_t side) { return side && (g_sides & side) == side; }

static LRESULT CALLBACK on_mouse(int code, WPARAM w, LPARAM l) {
    const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)l;
    if (code >= 0 && m->dwExtraInfo != MINE) {
        g_seen = m->pt;
        if (!(m->flags & LLMHF_INJECTED)) g_touched++;
        uint32_t side = w == WM_XBUTTONDOWN || w == WM_XBUTTONUP ? HIWORD(m->mouseData) : 0;
        if (w == WM_MOUSEMOVE) { if (g_held) tell(EV_PEN_MOVE, 0, NULL, m->pt.x, m->pt.y); }
        else if (w == WM_XBUTTONDOWN && side_chosen(side)) {
            g_taken &= ~side;
            if (!g_paused && !in_game()) { g_taken |= side; pen_goes(side, EV_PEN_DOWN, 0, m->pt); return 1; }
        }
        else if (w == WM_XBUTTONUP && (g_taken & side)) { g_taken &= ~side; if (g_held == side) pen_goes(side, EV_PEN_UP, 0, m->pt); return 1; }
        else if (w == WM_MOUSEWHEEL && g_scrolls) tell(EV_SCROLL, 0, NULL, m->pt.x, m->pt.y);
    }
    return CallNextHookEx(g_hook, code, w, l);
}

static bool is_down(int key) { return GetAsyncKeyState(key) < 0; }

// Only for Caps Lock. Windows would switch capitals as soon as it's pressed, so it's kept until it turns out to be a click.
static LRESULT CALLBACK on_key(int code, WPARAM w, LPARAM l) {
    const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)l;
    if (code < 0 || k->vkCode != VK_CAPITAL || k->dwExtraInfo == MINE) return CallNextHookEx(g_key_hook, code, w, l);
    POINT p;
    GetCursorPos(&p);
    if (!(k->flags & LLKHF_UP)) {
        // A key that's held says so again and again, at least once a second. After a longer gap, Windows never told that it came up.
        bool again = g_caps_at && k->time - g_caps_at < 1500;
        if (!again && (g_paused || is_down(VK_SHIFT) || is_down(VK_CONTROL) || is_down(VK_MENU) || is_down(VK_LWIN) || is_down(VK_RWIN) || in_game())) { g_caps_at = 0; return CallNextHookEx(g_key_hook, code, w, l); }
        g_caps_at = k->time ? k->time : 1;
        if (!again) pen_goes(VK_CAPITAL, EV_PEN_DOWN, 0, p);
        return 1;
    }
    if (!g_caps_at) return CallNextHookEx(g_key_hook, code, w, l);
    g_caps_at = 0;
    if (g_held == VK_CAPITAL) pen_goes(VK_CAPITAL, EV_PEN_UP, 0, p);
    return 1;
}

static void hook(void) {
    if (g_hook) UnhookWindowsHookEx(g_hook);
    if (g_key_hook) UnhookWindowsHookEx(g_key_hook);
    g_hook = SetWindowsHookExW(WH_MOUSE_LL, on_mouse, NULL, 0);
    g_key_hook = NULL;
    for (uint32_t i = 0; i < g_key_n; i++) if (g_keys[i] == VK_CAPITAL) g_key_hook = SetWindowsHookExW(WH_KEYBOARD_LL, on_key, NULL, 0);
}

// Presses a side button or Caps Lock for the app underneath.
static void click(uint32_t what) {
    INPUT i[2] = {0};
    for (int n = 0; n < 2; n++) {
        if (what == VK_CAPITAL) i[n] = (INPUT){.type = INPUT_KEYBOARD, .ki = {.wVk = VK_CAPITAL, .wScan = 0x3A, .dwFlags = n ? KEYEVENTF_KEYUP : 0, .dwExtraInfo = MINE}};
        else i[n] = (INPUT){.type = INPUT_MOUSE, .mi = {.mouseData = what, .dwFlags = n ? MOUSEEVENTF_XUP : MOUSEEVENTF_XDOWN, .dwExtraInfo = MINE}};
    }
    SendInput(2, i, sizeof *i);
}

typedef struct { HANDLE done; uint32_t wrong; } Ready;

static DWORD WINAPI watch_thread(void *arg) {
    Ready *r = arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    g_thread = GetCurrentThreadId();
    hook();
    UINT_PTR check = SetTimer(NULL, 0, 5000, NULL), release = 0;
    uint32_t key = 0; // the one that `release` waits for
    r->wrong = g_hook ? 0 : 1;
    for (uint32_t i = 0; i < g_key_n; i++) if (!(g_keys[i] == VK_CAPITAL ? g_key_hook != NULL : RegisterHotKey(NULL, (int)g_keys[i], MOD_NOREPEAT, g_keys[i])) && !r->wrong) r->wrong = g_keys[i];
    SetEvent(r->done);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        POINT p;
        GetCursorPos(&p);
        if (m.message == WM_HOTKEY && !g_paused) {
            key = (uint32_t)m.wParam;
            pen_goes(key, EV_PEN_DOWN, 1, p);
            if (release) KillTimer(NULL, release);
            release = SetTimer(NULL, 0, 10, NULL);
        } else if (m.message == WM_TIMER && release && m.wParam == release && !is_down((int)key)) {
            KillTimer(NULL, release);
            release = 0;
            // Another button may have taken over.
            if (g_held == key) pen_goes(key, EV_PEN_UP, 1, p);
        } else if (m.message == WM_TIMER && m.wParam == check && abs(p.x - g_seen.x) + abs(p.y - g_seen.y) >= 40) {
            // Windows quietly removes a hook that was once too slow, so put it back if the pointer moves unseen.
            hook();
            g_seen = p;
            g_taken = 0;
            if (!release) g_held = 0;
            tell(EV_PEN_LOST, 0, NULL, 0, 0);
        } else if (m.message == WM_REPLAY) click((uint32_t)m.wParam);
    }
    UnhookWindowsHookEx(g_hook);
    if (g_key_hook) UnhookWindowsHookEx(g_key_hook);
    return 0;
}

// Starts watching these side buttons and keys. Returns 0, or the first key that doesn't work, such as when another app
// uses it, or 1 if nothing works.
uint32_t pen_watch(uint32_t sides, const uint32_t *keys, size_t n) {
    Ready r = {CreateEventW(NULL, TRUE, FALSE, NULL), 1};
    g_sides = sides;
    g_key_n = n < MOST_KEYS ? (uint32_t)n : MOST_KEYS;
    memcpy(g_keys, keys, g_key_n * sizeof *keys);
    HANDLE t = CreateThread(NULL, 0, watch_thread, &r, 0, NULL);
    if (t) { WaitForSingleObject(r.done, INFINITE); CloseHandle(t); }
    CloseHandle(r.done);
    return r.wrong;
}

void pen_unwatch(void) { if (g_thread) PostThreadMessageW(g_thread, WM_QUIT, 0, 0); }

// It was only a click, so the app underneath gets it after all.
void pen_replay(void) { PostThreadMessageW(g_thread, WM_REPLAY, g_again, 0); }

void pen_pause(uint32_t on) { g_paused = (LONG)on; }

// Whether the app loop wants to know about scrolling.
void pen_scrolls(uint32_t on) { g_scrolls = (LONG)on; }

// How often a real mouse did something, as opposed to a program.
uint32_t pen_touched(void) { return (uint32_t)g_touched; }
