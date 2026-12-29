// Watches the pen button, which is a side button of the mouse or a key. Every mouse movement on the PC waits for
// this, so it has its own thread and only passes things on.
#include "native.h"
#include <math.h>

#define MINE 0x5ED9E4u // marks the clicks this sends itself
#define PEN_KEY 1
#define WM_REPLAY (WM_APP + 1)

static HHOOK g_hook;
static DWORD g_thread;
static uint32_t g_button, g_key; // the button is 1 for back and 2 for forward, or 0 if it's a key
static volatile LONG g_paused, g_scrolls, g_touched;
static bool g_down;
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

static LRESULT CALLBACK on_mouse(int code, WPARAM w, LPARAM l) {
    const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)l;
    if (code >= 0 && m->dwExtraInfo != MINE) {
        g_seen = m->pt;
        if (!(m->flags & LLMHF_INJECTED)) g_touched++;
        if (w == WM_MOUSEMOVE) { if (g_down) tell(EV_PEN_MOVE, 0, NULL, m->pt.x, m->pt.y); }
        else if (w == WM_XBUTTONDOWN && HIWORD(m->mouseData) == g_button) {
            if (g_paused || in_game()) g_down = false;
            else { g_down = true; tell(EV_PEN_DOWN, 0, NULL, m->pt.x, m->pt.y); return 1; }
        }
        else if (w == WM_XBUTTONUP && HIWORD(m->mouseData) == g_button && g_down) { g_down = false; tell(EV_PEN_UP, 0, NULL, m->pt.x, m->pt.y); return 1; }
        else if (w == WM_MOUSEWHEEL && g_scrolls) tell(EV_SCROLL, 0, NULL, m->pt.x, m->pt.y);
    }
    return CallNextHookEx(g_hook, code, w, l);
}

typedef struct { HANDLE done; bool ok; } Ready;

static DWORD WINAPI watch_thread(void *arg) {
    Ready *r = arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    g_thread = GetCurrentThreadId();
    g_hook = SetWindowsHookExW(WH_MOUSE_LL, on_mouse, NULL, 0);
    UINT_PTR check = SetTimer(NULL, 0, 5000, NULL), release = 0;
    r->ok = g_hook && (!g_key || RegisterHotKey(NULL, PEN_KEY, MOD_NOREPEAT, g_key));
    SetEvent(r->done);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        POINT p;
        GetCursorPos(&p);
        if (m.message == WM_HOTKEY && !g_down && !g_paused) {
            g_down = true;
            tell(EV_PEN_DOWN, 1, NULL, p.x, p.y);
            release = SetTimer(NULL, 0, 10, NULL);
        } else if (m.message == WM_TIMER && release && m.wParam == release && GetAsyncKeyState((int)g_key) >= 0) {
            KillTimer(NULL, release);
            release = 0;
            g_down = false;
            tell(EV_PEN_UP, 1, NULL, p.x, p.y);
        } else if (m.message == WM_TIMER && m.wParam == check && abs(p.x - g_seen.x) + abs(p.y - g_seen.y) >= 40) {
            // Windows quietly removes a hook that was once too slow, so put it back if the pointer moves unseen.
            UnhookWindowsHookEx(g_hook);
            g_hook = SetWindowsHookExW(WH_MOUSE_LL, on_mouse, NULL, 0);
            g_seen = p;
            if (!release) g_down = false;
            tell(EV_PEN_LOST, 0, NULL, 0, 0);
        } else if (m.message == WM_REPLAY) {
            INPUT i[2] = {{.type = INPUT_MOUSE, .mi = {.mouseData = g_button, .dwFlags = MOUSEEVENTF_XDOWN, .dwExtraInfo = MINE}},
                          {.type = INPUT_MOUSE, .mi = {.mouseData = g_button, .dwFlags = MOUSEEVENTF_XUP, .dwExtraInfo = MINE}}};
            SendInput(2, i, sizeof *i);
        }
    }
    UnhookWindowsHookEx(g_hook);
    return 0;
}

// Starts watching a button or a key. Returns 0 if that didn't work, such as when another app uses the key.
uint32_t pen_watch(uint32_t button, uint32_t key) {
    Ready r = {CreateEventW(NULL, TRUE, FALSE, NULL), false};
    g_button = button;
    g_key = key;
    HANDLE t = CreateThread(NULL, 0, watch_thread, &r, 0, NULL);
    if (t) { WaitForSingleObject(r.done, INFINITE); CloseHandle(t); }
    CloseHandle(r.done);
    return r.ok;
}

void pen_unwatch(void) { if (g_thread) PostThreadMessageW(g_thread, WM_QUIT, 0, 0); }

// It was only a click, so the app underneath gets it after all.
void pen_replay(void) { PostThreadMessageW(g_thread, WM_REPLAY, 0, 0); }

void pen_pause(uint32_t on) { g_paused = (LONG)on; }

// Whether the app loop wants to know about scrolling.
void pen_scrolls(uint32_t on) { g_scrolls = (LONG)on; }

// How often a real mouse did something, as opposed to a program.
uint32_t pen_touched(void) { return (uint32_t)g_touched; }
