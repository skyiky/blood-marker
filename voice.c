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
    wchar_t name[MAXPNAMELEN]; // of the microphone, cut off as Windows does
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

// Hex's "soft" sounds (sound/LICENSE): 48 kHz, 16 bits, one channel.
static const uint8_t kStart[] = {
#embed "sound/start.wav"
}, kEnd[] = {
#embed "sound/stop.wav"
};
#define CUE_HEAD 44
#define CUE_RATE 48000
#define PART (CUE_RATE / 50) // samples, 20 ms
#define PARTS 3
#define AHEAD 6  // parts of silence before the first sound at least, for speakers that have to wake up
#define AFTER 15 // and after the last one, or its end would be lost
#define TRIAL (-1)
static volatile LONG g_cue_on;
// The recording that's on, the one that may be heard, the one that hears something now, and the one that you ended.
static volatile LONG g_live, g_sure, g_hears, g_ended;

void pen_voice_cue(uint32_t on) { g_cue_on = (LONG)on; }

// It's not just a click, so the sound may come as soon as the microphone works.
void pen_voice_sure(uint32_t id) { g_sure = (LONG)id; }

// Plays a sound when the microphone works and one when you're done. The speakers stay open in between, so that neither
// comes late. PlaySound would cut the ends off, and play them before the next one.
static DWORD WINAPI cue_thread(void *arg) {
    LONG id = (LONG)(intptr_t)arg;
    WAVEFORMATEX format = {.wFormatTag = WAVE_FORMAT_PCM, .nChannels = 1, .nSamplesPerSec = CUE_RATE, .nAvgBytesPerSec = CUE_RATE * 2, .nBlockAlign = 2, .wBitsPerSample = 16};
    WAVEHDR heads[PARTS] = {0};
    int16_t data[PARTS][PART];
    HANDLE played = CreateEventW(NULL, FALSE, FALSE, NULL);
    HWAVEOUT out;
    if (waveOutOpen(&out, WAVE_MAPPER, &format, (DWORD_PTR)played, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { CloseHandle(played); return 0; }
    for (int i = 0; i < PARTS; i++) {
        heads[i] = (WAVEHDR){.lpData = (LPSTR)data[i], .dwBufferLength = sizeof data[i]};
        waveOutPrepareHeader(out, &heads[i], sizeof *heads);
        heads[i].dwFlags |= WHDR_DONE;
    }
    const uint8_t *sound = NULL; // what plays now, and how much of it did
    size_t at = 0, all = 0;
    bool started = false, ended = false;
    int before = 0, after = 0;
    for (int next = 0;; next = (next + 1) % PARTS) {
        // Speakers that were unplugged never finish.
        for (int i = 0; i < 10 && !(heads[next].dwFlags & WHDR_DONE); i++) WaitForSingleObject(played, 200);
        if (!(heads[next].dwFlags & WHDR_DONE)) break;
        if (!sound && !started) {
            if (g_live != id) break;
            if (before >= AHEAD && g_sure == id && g_hears == id) { sound = kStart; all = sizeof kStart; started = true; }
            else if (++before > 150) break; // it's not going to work anymore
        } else if (!sound && !ended && g_ended == id && (id != TRIAL || ++after > AFTER)) { sound = kEnd; all = sizeof kEnd; ended = true; }
        else if (!sound && (ended || g_live != id) && ++after > AFTER) break;
        if (sound && !at) { at = CUE_HEAD; after = 0; }
        memset(data[next], 0, sizeof data[next]);
        for (int i = 0; sound && i < PART; i++) {
            int16_t s;
            memcpy(&s, sound + at, 2);
            data[next][i] = (int16_t)(s * 0.35);
            if ((at += 2) + 1 >= all) { sound = NULL; at = 0; }
        }
        heads[next].dwFlags &= ~(DWORD)WHDR_DONE;
        if (waveOutWrite(out, &heads[next], sizeof *heads) != MMSYSERR_NOERROR) break;
    }
    waveOutReset(out);
    for (int i = 0; i < PARTS; i++) waveOutUnprepareHeader(out, &heads[i], sizeof *heads);
    waveOutClose(out);
    CloseHandle(played);
    return 0;
}

// Plays both without recording, to hear what they're like.
void pen_voice_try_cue(void) {
    g_live = g_sure = g_hears = g_ended = TRIAL;
    start_thread(cue_thread, (void *)(intptr_t)TRIAL);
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
    if (n && !t->stop) g_hears = (LONG)t->id;
    memcpy(t->at + t->n, s, n * 2);
    t->n += n;
    if (!t->stop) { InterlockedExchange(&g_loud, (LONG)(loudness(s, n) * 1000)); wake(); }
}

static void free_take(Take *t) { CloseHandle(t->full); free(t->at); free(t); }

// The microphone with this name now, because plugging something in changes their numbers. Otherwise it's up to Windows.
static UINT device_of(const wchar_t *want) {
    for (UINT i = 0; i < waveInGetNumDevs(); i++) {
        WAVEINCAPSW caps;
        size_t len;
        // Windows cuts long names off.
        if (waveInGetDevCapsW(i, &caps, sizeof caps) == MMSYSERR_NOERROR && (len = wcslen(caps.szPname)) > 3 && !_wcsnicmp(want, caps.szPname, len)) return i;
    }
    return WAVE_MAPPER;
}

static void record(Take *t) {
    WAVEFORMATEX format = {.wFormatTag = WAVE_FORMAT_PCM, .nChannels = 1, .nSamplesPerSec = RATE, .nAvgBytesPerSec = RATE * 2, .nBlockAlign = 2, .wBitsPerSample = 16};
    WAVEHDR heads[BUFFERS] = {0};
    static_assert(BUFFERS * CHUNK * 2 < 1 << 16);
    int16_t data[BUFFERS][CHUNK];
    HWAVEIN wave;
    if (waveInOpen(&wave, device_of(t->name), &format, (DWORD_PTR)t->full, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { t->failed = true; return; }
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

// Starts recording. Returns its number, or 0.
uint32_t pen_voice_start(const uint8_t *name, size_t n) {
    static uint32_t last;
    Take *t = calloc(1, sizeof *t);
    if (!t) return 0;
    t->id = ++last;
    wchar_t whole[TEXT_CAP];
    widen(name, n, whole, TEXT_CAP);
    wcsncpy_s(t->name, MAXPNAMELEN, whole, _TRUNCATE);
    t->full = CreateEventW(NULL, FALSE, FALSE, NULL);
    AcquireSRWLockExclusive(&g_lock);
    t->next = g_takes;
    g_takes = t;
    ReleaseSRWLockExclusive(&g_lock);
    uint32_t id = t->id;
    g_live = (LONG)id;
    if (g_cue_on) start_thread(cue_thread, (void *)(intptr_t)id);
    start_thread(voice_thread, t);
    return id;
}

float pen_voice_level(void) { return (float)g_loud / 1000; }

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
    if (g_live == (LONG)id) { g_ended = (LONG)id; g_live = 0; }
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
    if (g_live == (LONG)id) g_live = 0;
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
