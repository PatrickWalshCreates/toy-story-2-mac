/* SPDX-License-Identifier: GPL-3.0-or-later
 * What a finished game app needs before the kit's own start: where its files lie (inside the app), and a way to tell the
 * player when it stops. A fatal signal turns this process into the launcher, which explains it and offers the log. */
#ifdef __APPLE__
#include <execinfo.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LAUNCHER_ID "toystory2mac.launcher"
static char launcher[PATH_MAX];
static volatile sig_atomic_t leaving;

/* Quitting ends the program while the game's thread still draws and mixes, so one of the two can trip over what is
 * already gone. Nothing is lost by then: that is no crash. */
static void leave(void) { leaving = 1; }
void start_watch_exit(void) { atexit(leave); }          /* late, so that it runs first */
static void quit(int sig) { if (leaving) _exit(0); signal(sig, SIG_DFL); raise(sig); }

static void stopped(int sig) {
    if (leaving) _exit(0);
    signal(sig, SIG_DFL);
    alarm(5);                                /* give up rather than hang if the backtrace deadlocks */
    static const char note[] = "\n[crash] fatal signal, host backtrace:\n";
    write(2, note, sizeof note - 1);
    void *frames[64];
    backtrace_symbols_fd(frames, backtrace(frames, 64), 2);
    alarm(0);
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_UNBLOCK, &all, NULL);
    if (*launcher) execl(launcher, launcher, "--crashed", getenv("TOY2_GAME"), (char *)NULL);
    /* macOS runs a new download from a temporary place, which is gone once the launcher has closed */
    execl("/usr/bin/open", "open", "-b", LAUNCHER_ID, "--args", "--crashed", getenv("TOY2_GAME"), (char *)NULL);
    raise(sig);
}

static const int signals[] = {SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP};

__attribute__((constructor)) static void start(void) {
    for (unsigned i = 0; i < sizeof signals / sizeof *signals; i++) signal(signals[i], quit);
    char path[PATH_MAX], real[PATH_MAX];
    uint32_t n = sizeof path;
    if (_NSGetExecutablePath(path, &n) || !realpath(path, real)) return;
    char *in = strstr(real, "/Contents/MacOS/");
    if (!in) return;                         /* a development build: work/run.sh says where */
    strcpy(in, "/Contents/Resources/game");
    setenv("NFSPC_GAME_DIR", real, 0);
    if (getenv("NFSPC_HEADLESS")) return;
    if (!getenv("TOY2_GAME")) setenv("TOY2_GAME", "", 1);
    if (getenv("TOY2_LAUNCHER")) strlcpy(launcher, getenv("TOY2_LAUNCHER"), sizeof launcher);
    stack_t s = {.ss_size = 65536};
    s.ss_sp = malloc(s.ss_size);
    if (s.ss_sp) sigaltstack(&s, NULL);
    struct sigaction a = {.sa_handler = stopped, .sa_flags = SA_ONSTACK};
    sigemptyset(&a.sa_mask);
    for (unsigned i = 0; i < sizeof signals / sizeof *signals; i++) sigaction(signals[i], &a, NULL);
    if (getenv("TOY2_SELFTEST")) { fprintf(stderr, "[x86] fatal: crash message test\n"); abort(); }
}
#else
/* Windows 10 and 11. The program lies beside its game folder, where the kit looks by itself. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INSTALLED L"%LOCALAPPDATA%\\Programs\\Buzz Lightyear to the Rescue\\Buzz Lightyear to the Rescue.exe"
static wchar_t launcher[4096];
static volatile LONG leaving, reopens;

static void leave(void) { leaving = 1; }
void start_watch_exit(void) { atexit(leave); }

static void say(const char *text) { _write(2, text, (unsigned)strlen(text)); }
static void where(const void *at) {
    char line[MAX_PATH + 40], path[MAX_PATH] = "?";
    HMODULE m = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char *)at, &m);
    if (m) GetModuleFileNameA(m, path, sizeof path);
    const char *name = strrchr(path, '\\');
    snprintf(line, sizeof line, "%s+0x%llx\n", name ? name + 1 : path, (unsigned long long)((const char *)at - (const char *)m));
    say(line);
}
static void stopped(unsigned code, const void *at) {
    static volatile LONG once;
    if (leaving) TerminateProcess(GetCurrentProcess(), 0);
    if (InterlockedExchange(&once, 1)) Sleep(INFINITE);         /* another thread is at it */
    fflush(stderr);
    char line[80];
    snprintf(line, sizeof line, "\n[crash] fatal error %08x, host backtrace:\n", code);
    say(line);
    if (at) where(at);
    void *frames[64];
    int n = CaptureStackBackTrace(0, 64, frames, NULL);
    for (int k = 0; k < n; k++) where(frames[k]);
    const wchar_t *tries[] = {launcher, INSTALLED};
    for (int k = *launcher ? 0 : 1; reopens && k < 2; k++) {
        static wchar_t path[4096], command[4200];
        if (!ExpandEnvironmentStringsW(tries[k], path, 4096)) continue;
        swprintf(command, 4200, L"\"%ls\" --crashed", path);
        STARTUPINFOW si = {.cb = sizeof si};
        PROCESS_INFORMATION made;
        AllowSetForegroundWindow(ASFW_ANY);
        if (CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &made)) break;
    }
    TerminateProcess(GetCurrentProcess(), code);
}
static LONG WINAPI unhandled(EXCEPTION_POINTERS *e) {
    stopped(e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}
static void aborted(int sig) { (void)sig; stopped(3, NULL); }

/* In the kit's place (tools/win_kit.py): its message box would come before the launcher that explains the same. */
void launch_error_box(const char *title, const char *text) {
    if (!reopens && !getenv("NFSPC_SECONDS")) MessageBoxA(NULL, text, title, MB_OK | MB_ICONERROR);
}

__attribute__((constructor)) static void start(void) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    SetUnhandledExceptionFilter(unhandled);
    signal(SIGABRT, aborted);
    if (getenv("NFSPC_HEADLESS")) return;
    reopens = 1;
    GetEnvironmentVariableW(L"TOY2_LAUNCHER", launcher, 4096);
    if (getenv("TOY2_SELFTEST")) { fprintf(stderr, "[x86] fatal: crash message test\n"); abort(); }
}
#endif
