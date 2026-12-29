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

// What a window shows, in its GWLP_USERDATA. Windows puts it on the screen together with its transparency.
typedef struct { HDC dc; HBITMAP bitmap; HGDIOBJ old; uint32_t *px; int w, h; wchar_t high; uint8_t alpha; } Canvas;

// Draws what's on the screen in this area, without these windows.
typedef void Draw_screen(const Area *at, uint32_t *px, const HWND *without, uint32_t n);

// From any thread: something for the app loop, which wakes it if it sleeps.
void tell(uint32_t kind, uint32_t key, HWND hwnd, int x, int y);
void wake(void);
double pen_now(void);
HWND main_window(void);
HWND front_window(void);
extern bool g_apart; // it's on a desktop that isn't shown, in the try-out
void start_thread(LPTHREAD_START_ROUTINE run, void *arg);

// Has something else draw the screen for pictures, because Windows only draws a desktop that's shown.
void shots_from(Draw_screen *draw);

int widen(const uint8_t *s, size_t n, wchar_t *out, int cap);
uint64_t narrow(const wchar_t *w, uint8_t *out, size_t cap);
