// Records the microphone. Each recording has a thread, and is kept until it's read or dropped.
#include "native.h"
#include <mmsystem.h>
#include <math.h>

#define RATE 16000
#define CHUNK 480 // samples, 30 ms
#define BUFFERS 6
#define MOST (10 * 60 * RATE)

typedef struct Take {
    struct Take *next;
    uint32_t id;
    UINT device;
    HANDLE full;
    volatile LONG stop, dropped, done;
    bool failed;
    int16_t *at;
    size_t n, cap;
} Take;

static SRWLOCK g_lock = SRWLOCK_INIT; // guards the list
static Take *g_takes;
static volatile LONG g_loud; // of the one that's recording, in thousandths

// How loud the voice is, from 0 to 1.
static float loudness(const int16_t *s, size_t n) {
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += (double)s[i] * s[i];
    double level = (log10(sqrt(sum / (n ? n : 1)) / 32768 + 1e-6) + 2.6) / 1.6;
    return (float)fmin(1, fmax(0, level));
}

// Hex's "soft" sound (sound/LICENSE): 48 kHz, 16 bits, one channel.
static const uint8_t kCue[] = {
#embed "sound/start.wav"
};
#define CUE_HEAD 44
#define CUE_RATE 48000
#define PART (CUE_RATE / 50) // samples, 20 ms
#define PARTS 4
#define AHEAD 6  // parts of silence before the sound at least, for speakers that have to wake up
#define AFTER 15 // and after it, or the end of the sound would be lost
static volatile LONG g_cue_on, g_cue_for, g_cue_now; // the recording it's for, and the one that hears something now

void pen_voice_cue(uint32_t on) { g_cue_on = (LONG)on; }

// Plays the sound once the microphone works. PlaySound would cut its end off, and play that before the next one.
static DWORD WINAPI cue_thread(void *arg) {
    LONG id = (LONG)(intptr_t)arg;
    WAVEFORMATEX format = {.wFormatTag = WAVE_FORMAT_PCM, .nChannels = 1, .nSamplesPerSec = CUE_RATE, .nAvgBytesPerSec = CUE_RATE * 2, .nBlockAlign = 2, .wBitsPerSample = 16};
    WAVEHDR heads[PARTS] = {0};
    int16_t data[PARTS][PART];
    HANDLE free_one = CreateEventW(NULL, FALSE, FALSE, NULL);
    HWAVEOUT out;
    if (waveOutOpen(&out, WAVE_MAPPER, &format, (DWORD_PTR)free_one, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { CloseHandle(free_one); return 0; }
    for (int i = 0; i < PARTS; i++) {
        heads[i] = (WAVEHDR){.lpData = (LPSTR)data[i], .dwBufferLength = sizeof data[i]};
        waveOutPrepareHeader(out, &heads[i], sizeof *heads);
        heads[i].dwFlags |= WHDR_DONE;
    }
    size_t at = 0, all = (sizeof kCue - CUE_HEAD) / 2;
    int before = 0, after = 0;
    // A microphone that takes more than three seconds isn't going to work.
    for (int next = 0; after < AFTER && before < 150; next = (next + 1) % PARTS) {
        while (!(heads[next].dwFlags & WHDR_DONE)) WaitForSingleObject(free_one, 200);
        memset(data[next], 0, sizeof data[next]);
        if (!at && g_cue_for != id) break; // it was only a click
        if (at < all && (at || (before >= AHEAD && g_cue_now == id))) {
            for (int i = 0; i < PART && at < all; i++, at++) { int16_t s; memcpy(&s, kCue + CUE_HEAD + at * 2, 2); data[next][i] = (int16_t)(s * 0.35); }
        } else if (at) after++; else before++;
        heads[next].dwFlags &= ~(DWORD)WHDR_DONE;
        waveOutWrite(out, &heads[next], sizeof *heads);
    }
    waveOutReset(out);
    for (int i = 0; i < PARTS; i++) waveOutUnprepareHeader(out, &heads[i], sizeof *heads);
    waveOutClose(out);
    CloseHandle(free_one);
    return 0;
}
static void hear(Take *t, const int16_t *s, size_t n) {
    if (t->n + n > t->cap) {
        size_t cap = (t->n + n) * 2;
        int16_t *more = realloc(t->at, cap * 2);
        if (!more) return;
        t->at = more;
        t->cap = cap;
    }
    // The microphone works, so now you can talk.
    if (n && !t->stop) g_cue_now = (LONG)t->id;
    memcpy(t->at + t->n, s, n * 2);
    t->n += n;
    if (!t->stop) { InterlockedExchange(&g_loud, (LONG)(loudness(s, n) * 1000)); wake(); }
}

static void free_take(Take *t) { CloseHandle(t->full); free(t->at); free(t); }

static void record(Take *t) {
    WAVEFORMATEX format = {.wFormatTag = WAVE_FORMAT_PCM, .nChannels = 1, .nSamplesPerSec = RATE, .nAvgBytesPerSec = RATE * 2, .nBlockAlign = 2, .wBitsPerSample = 16};
    WAVEHDR heads[BUFFERS] = {0};
    static_assert(BUFFERS * CHUNK * 2 < 1 << 16);
    int16_t data[BUFFERS][CHUNK];
    HWAVEIN wave;
    if (waveInOpen(&wave, t->device, &format, (DWORD_PTR)t->full, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { t->failed = true; return; }
    for (int i = 0; i < BUFFERS; i++) {
        heads[i] = (WAVEHDR){.lpData = (LPSTR)data[i], .dwBufferLength = sizeof data[i]};
        waveInPrepareHeader(wave, &heads[i], sizeof *heads);
        waveInAddBuffer(wave, &heads[i], sizeof *heads);
    }
    waveInStart(wave);
    int next = 0;
    for (bool last = false;; ) {
        if (!last && (t->stop || t->n >= MOST)) { waveInReset(wave); last = true; }
        for (int i = 0; i < BUFFERS && heads[next].dwFlags & WHDR_DONE; i++) {
            hear(t, data[next], heads[next].dwBytesRecorded / 2);
            heads[next].dwFlags &= ~(DWORD)WHDR_DONE;
            if (!last) waveInAddBuffer(wave, &heads[next], sizeof *heads);
            next = (next + 1) % BUFFERS;
        }
        if (last) break;
        WaitForSingleObject(t->full, 200);
    }
    for (int i = 0; i < BUFFERS; i++) waveInUnprepareHeader(wave, &heads[i], sizeof *heads);
    waveInClose(wave);
}

static DWORD WINAPI voice_thread(void *arg) {
    Take *t = arg;
    record(t);
    // It may have stopped by itself, but it's only finished once it's asked to.
    while (!t->stop) WaitForSingleObject(t->full, INFINITE);
    AcquireSRWLockExclusive(&g_lock);
    t->done = 1;
    bool dropped = t->dropped;
    uint32_t id = t->id;
    ReleaseSRWLockExclusive(&g_lock);
    if (dropped) free_take(t); else tell(EV_HEARD, id, NULL, 0, 0);
    return 0;
}

// The microphone with this name now, because plugging something in changes their numbers. Otherwise it's up to Windows.
static UINT device_of(const uint8_t *name, size_t n) {
    wchar_t want[TEXT_CAP];
    widen(name, n, want, TEXT_CAP);
    for (UINT i = 0; i < waveInGetNumDevs(); i++) {
        WAVEINCAPSW caps;
        size_t len;
        // Windows cuts long names off.
        if (waveInGetDevCapsW(i, &caps, sizeof caps) == MMSYSERR_NOERROR && (len = wcslen(caps.szPname)) > 3 && !_wcsnicmp(want, caps.szPname, len)) return i;
    }
    return WAVE_MAPPER;
}

// Starts recording. Returns its number, or 0.
uint32_t pen_voice_start(const uint8_t *name, size_t n) {
    static uint32_t last;
    Take *t = calloc(1, sizeof *t);
    if (!t) return 0;
    t->id = ++last;
    t->device = device_of(name, n);
    t->full = CreateEventW(NULL, FALSE, FALSE, NULL);
    AcquireSRWLockExclusive(&g_lock);
    t->next = g_takes;
    g_takes = t;
    ReleaseSRWLockExclusive(&g_lock);
    uint32_t id = t->id;
    g_cue_for = (LONG)id;
    if (g_cue_on) start_thread(cue_thread, (void *)(intptr_t)id);
    start_thread(voice_thread, t);
    return id;
}

float pen_voice_level(void) { return (float)g_loud / 1000; }

// Plays the sound without recording, to hear what it's like.
void pen_voice_try_cue(void) {
    g_cue_for = g_cue_now = -1;
    start_thread(cue_thread, (void *)(intptr_t)-1);
}

static Take **find(uint32_t id) {
    Take **at = &g_takes;
    while (*at && (*at)->id != id) at = &(*at)->next;
    return at;
}

// Stops recording. EV_HEARD says when the last bit is there.
void pen_voice_stop(uint32_t id) {
    AcquireSRWLockExclusive(&g_lock);
    Take *t = *find(id);
    if (t) { t->stop = 1; SetEvent(t->full); }
    ReleaseSRWLockExclusive(&g_lock);
    if (g_cue_for == (LONG)id) g_cue_for = 0;
    InterlockedExchange(&g_loud, 0);
}

// How many bytes it heard, or -1 if the microphone didn't open.
int64_t pen_voice_size(uint32_t id) {
    AcquireSRWLockExclusive(&g_lock);
    Take *t = *find(id);
    int64_t n = !t || t->failed ? -1 : (int64_t)t->n * 2;
    ReleaseSRWLockExclusive(&g_lock);
    return n;
}

// Forgets a recording, after copying what was heard to `out`.
void pen_voice_take(uint32_t id, uint8_t *out, size_t cap) {
    AcquireSRWLockExclusive(&g_lock);
    Take **at = find(id), *t = *at;
    bool done = false;
    if (g_cue_for == (LONG)id) g_cue_for = 0;
    if (t) {
        *at = t->next;
        if (t->done && t->n * 2 <= cap) memcpy(out, t->at, t->n * 2);
        done = t->done;
        t->dropped = 1;
        t->stop = 1;
        SetEvent(t->full);
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (done) free_take(t);
    InterlockedExchange(&g_loud, 0);
}
