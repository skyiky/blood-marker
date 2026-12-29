// Runs other programs in the background, and keeps what they print until Blood reads it.
#include "native.h"

#define HOLD_CAP (16u << 20)
#define COMMAND_CAP 32767 // the longest Windows allows

enum { JOB_GONE, JOB_RUNNING, JOB_DONE, JOB_FAILED };

typedef struct { uint8_t *at; size_t n, cap; } Text;

// One of the two things a program prints to.
typedef struct { HANDLE pipe; OVERLAPPED wait; bool open; uint8_t part[8192]; } Pipe;

typedef struct Job {
    struct Job *next;
    uint32_t id, state;
    HANDLE process, stop;
    Text out, err;
    bool dropped;  // so its thread ends the program and frees this
    bool listens;  // never ends by itself, so it ends with the pen
    wchar_t args[]; // one per line, the program first
} Job;

static SRWLOCK g_lock = SRWLOCK_INIT; // guards the list and every job in it
static Job *g_jobs;

// Adds one argument, quoted the way Windows programs split their command line. Returns the new length, or 0 if it
// didn't fit, now or earlier.
static size_t put_arg(wchar_t *out, size_t n, const wchar_t *s, size_t len) {
    size_t slashes = 0;
    if ((!n && out[0]) || n + len * 2 + 4 > COMMAND_CAP) return 0;
    if (n) out[n++] = ' ';
    out[n++] = '"';
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '"') for (size_t k = 0; k <= slashes; k++) out[n++] = '\\';
        slashes = s[i] == '\\' ? slashes + 1 : 0;
        out[n++] = s[i];
    }
    while (slashes--) out[n++] = '\\';
    out[n++] = '"';
    out[n] = 0;
    return n;
}

static void add(Text *t, const uint8_t *p, size_t n) {
    if (t->n + n > HOLD_CAP) return;
    if (t->n + n > t->cap) {
        size_t cap = (t->n + n) * 2;
        uint8_t *more = realloc(t->at, cap);
        if (!more) return;
        t->at = more;
        t->cap = cap;
    }
    memcpy(t->at + t->n, p, n);
    t->n += n;
}

// What's in here ends with the pen, even if that crashes. A server it starts doesn't.
static HANDLE tie(void) {
    static HANDLE job;
    if (job) return job;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK};
    if ((job = CreateJobObjectW(NULL, NULL))) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    return job;
}

// Opens a pipe, and returns the end for the program.
static HANDLE open_pipe(Pipe *p) {
    static volatile LONG count;
    wchar_t name[64];
    SECURITY_ATTRIBUTES share = {.nLength = sizeof share, .bInheritHandle = TRUE};
    wsprintfW(name, L"\\\\.\\pipe\\blood-marker-%u-%u", GetCurrentProcessId(), InterlockedIncrement(&count));
    p->pipe = CreateNamedPipeW(name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, NULL);
    p->wait.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    return CreateFileW(name, GENERIC_WRITE, 0, &share, OPEN_EXISTING, 0, NULL);
}

static void read_more(Pipe *p) {
    p->open = ReadFile(p->pipe, p->part, sizeof p->part, NULL, &p->wait) || GetLastError() == ERROR_IO_PENDING;
    if (!p->open) ResetEvent(p->wait.hEvent);
}

// Takes what was read, if anything, and reads on. Returns whether there was something.
static bool take(Pipe *p, Text *t) {
    DWORD n = 0;
    if (!p->open || WaitForSingleObject(p->wait.hEvent, 0) != WAIT_OBJECT_0) return false;
    if (!GetOverlappedResult(p->pipe, &p->wait, &n, FALSE)) { p->open = false; ResetEvent(p->wait.hEvent); return false; }
    AcquireSRWLockExclusive(&g_lock);
    add(t, p->part, n);
    ReleaseSRWLockExclusive(&g_lock);
    read_more(p);
    return true;
}

// Starts the program with nothing but its own pipes, so it can't keep the pen's other handles open.
static HANDLE start(const wchar_t *args, HANDLE out, HANDLE err, bool tied) {
    SECURITY_ATTRIBUTES share = {.nLength = sizeof share, .bInheritHandle = TRUE};
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &share, OPEN_EXISTING, 0, NULL), list[] = {in, out, err}, job = tied ? tie() : NULL;
    wchar_t exe[TEXT_CAP] = L"", home[TEXT_CAP], *cmd = calloc(COMMAND_CAP + 1, sizeof *cmd);
    PROCESS_INFORMATION pi = {0};
    SIZE_T size = 0;
    size_t len = 0;
    if (!GetEnvironmentVariableW(L"USERPROFILE", home, TEXT_CAP)) wcscpy_s(home, TEXT_CAP, L"C:\\");
    const wchar_t *end = wcschr(args, '\n');
    size_t first = end ? (size_t)(end - args) : wcslen(args);
    if (cmd && first < TEXT_CAP) {
        wchar_t name[TEXT_CAP];
        wmemcpy(name, args, first);
        name[first] = 0;
        // A name alone is looked for where Windows looks for programs.
        DWORD n = wcschr(name, '\\') ? 0 : SearchPathW(NULL, name, NULL, TEXT_CAP, exe, NULL);
        if (!n || n >= TEXT_CAP) wcscpy_s(exe, TEXT_CAP, name);
        len = put_arg(cmd, 0, exe, wcslen(exe));
    }
    while (len && end) {
        const wchar_t *s = end + 1;
        end = wcschr(s, '\n');
        len = put_arg(cmd, len, s, end ? (size_t)(end - s) : wcslen(s));
    }
    InitializeProcThreadAttributeList(NULL, 2, 0, &size);
    STARTUPINFOEXW si = {.StartupInfo = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = in, .hStdOutput = out, .hStdError = err}, .lpAttributeList = malloc(size)};
    if (len && si.lpAttributeList && InitializeProcThreadAttributeList(si.lpAttributeList, 2, 0, &size)) {
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, sizeof list, NULL, NULL);
        if (job) UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof job, NULL, NULL);
        if (CreateProcessW(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, NULL, home, &si.StartupInfo, &pi)) CloseHandle(pi.hThread);
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }
    free(si.lpAttributeList);
    free(cmd);
    CloseHandle(in);
    return pi.hProcess;
}

static void close_pipe(Pipe *p) {
    if (p->open) { CancelIoEx(p->pipe, &p->wait); DWORD n; GetOverlappedResult(p->pipe, &p->wait, &n, TRUE); }
    CloseHandle(p->pipe);
    CloseHandle(p->wait.hEvent);
}

static void free_job(Job *j) {
    CloseHandle(j->stop);
    free(j->out.at);
    free(j->err.at);
    free(j);
}

// Everything happens on the job's own thread, because starting a program takes Windows a few frames.
static DWORD WINAPI job_thread(void *arg) {
    Job *j = arg;
    Pipe *p = calloc(2, sizeof *p);
    DWORD code = 1;
    if (p) {
        HANDLE out = open_pipe(&p[0]), err = open_pipe(&p[1]), process = start(j->args, out, err, j->listens);
        CloseHandle(out);
        CloseHandle(err);
        if (process) {
            HANDLE all[] = {j->stop, process, p[0].wait.hEvent, p[1].wait.hEvent};
            read_more(&p[0]);
            read_more(&p[1]);
            // Waits for the program and not for its pipes to close, because a server it started may hold on to those.
            for (bool ended = false; ;) {
                if (!ended) {
                    DWORD got = WaitForMultipleObjects(4, all, FALSE, INFINITE);
                    if (got == WAIT_OBJECT_0) { TerminateProcess(process, 1); break; }
                    ended = got == WAIT_OBJECT_0 + 1;
                }
                bool any = take(&p[0], &j->out);
                if (take(&p[1], &j->err)) any = true;
                if (any) wake(); else if (ended) break;
            }
            GetExitCodeProcess(process, &code);
            CloseHandle(process);
        }
        close_pipe(&p[0]);
        close_pipe(&p[1]);
        free(p);
    }
    AcquireSRWLockExclusive(&g_lock);
    j->state = code ? JOB_FAILED : JOB_DONE;
    bool dropped = j->dropped;
    ReleaseSRWLockExclusive(&g_lock);
    if (dropped) free_job(j); else wake();
    return 0;
}

// Runs a program with these arguments, one per line and the program first. Returns its number, or 0.
uint32_t pen_job_start(const uint8_t *args, size_t n, uint32_t listens) {
    static uint32_t last;
    Job *j = n <= COMMAND_CAP ? calloc(1, sizeof *j + (n + 1) * sizeof(wchar_t)) : NULL;
    if (!j) return 0;
    j->id = ++last;
    j->state = JOB_RUNNING;
    j->listens = listens;
    j->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    widen(args, n, j->args, (int)n + 1);
    AcquireSRWLockExclusive(&g_lock);
    j->next = g_jobs;
    g_jobs = j;
    ReleaseSRWLockExclusive(&g_lock);
    start_thread(job_thread, j);
    return j->id;
}

static Job **find(uint32_t id) {
    Job **at = &g_jobs;
    while (*at && (*at)->id != id) at = &(*at)->next;
    return at;
}

// Ends a program that's still running, but nothing it started, and forgets what it printed.
void pen_job_drop(uint32_t id) {
    AcquireSRWLockExclusive(&g_lock);
    Job **at = find(id), *j = *at, *done = NULL;
    if (j) {
        *at = j->next;
        if (j->state == JOB_RUNNING) { j->dropped = true; SetEvent(j->stop); } else done = j;
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (done) free_job(done);
}

// 0 unknown, 1 running, 2 finished, 3 failed.
uint32_t pen_job_state(uint32_t id) {
    AcquireSRWLockShared(&g_lock);
    Job *j = *find(id);
    uint32_t r = j ? j->state : JOB_GONE;
    ReleaseSRWLockShared(&g_lock);
    return r;
}

// How many bytes it printed: `err` for errors. `whole` counts only complete lines.
static size_t ready(const Text *t, bool whole) {
    size_t n = t->n;
    while (whole && n && t->at[n - 1] != '\n') n--;
    return n;
}

uint64_t pen_job_ready(uint32_t id, uint32_t err, uint32_t whole) {
    AcquireSRWLockShared(&g_lock);
    Job *j = *find(id);
    uint64_t n = j ? ready(err ? &j->err : &j->out, whole) : 0;
    ReleaseSRWLockShared(&g_lock);
    return n;
}

// Takes that many bytes.
uint64_t pen_job_read(uint32_t id, uint32_t err, uint8_t *out, size_t cap) {
    AcquireSRWLockExclusive(&g_lock);
    Job *j = *find(id);
    Text *t = j ? err ? &j->err : &j->out : NULL;
    size_t n = t ? min(t->n, cap) : 0;
    if (n) {
        memcpy(out, t->at, n);
        memmove(t->at, t->at + n, t->n - n);
        t->n -= n;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return n;
}
