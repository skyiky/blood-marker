// Shared by the C helpers. They only wrap what Windows wants to be called from C: callbacks, threads and COM.
// Everything else is in Blood. Text crosses as UTF-8 slices (pointer, length), and window handles as uint64_t.
#pragma once
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define TEXT_CAP 1024

// What happened, as in win.blood.
enum { EV_NONE, EV_PEN_DOWN, EV_PEN_MOVE, EV_PEN_UP, EV_PEN_LOST, EV_SCROLL, EV_MOVE, EV_LEAVE, EV_DOWN, EV_UP, EV_WHEEL, EV_KEY, EV_LETTER, EV_BLUR, EV_HOTKEY, EV_LOCK, EV_MENU, EV_SAVED, EV_HEARD };

typedef struct { uint32_t kind, key; uint64_t hwnd; int32_t x, y; double time; } Event;

typedef struct { int32_t x, y, w, h; } Area;

// From any thread: something for the app loop, which wakes it if it sleeps.
void tell(uint32_t kind, uint32_t key, HWND hwnd, int x, int y);
void wake(void);
double pen_now(void);
HWND main_window(void);
void start_thread(LPTHREAD_START_ROUTINE run, void *arg);

int widen(const uint8_t *s, size_t n, wchar_t *out, int cap);
uint64_t narrow(const wchar_t *w, uint8_t *out, size_t cap);
