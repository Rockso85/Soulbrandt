/* des_uwp_entry.cpp: the entry the UWP shell calls into the port.
 *
 * A packaged app cannot run des_host.exe: activation belongs to the AppView, the window
 * is the shell's CoreWindow, and there is no console. The host half is built as
 * des_host.dll instead, which the shell loads with LoadPackagedLibrary and calls through
 * SoulbrandtUwpStart below.
 *
 * boot_main.cpp's main() is the whole port: it loads des_game.dll beside this module,
 * boots the guest and runs the frame loop until the game exits. It is compiled with main
 * renamed to des_uwp_boot_main (port/CMakeLists.txt) and called here with the title's ELF.
 */

#include "../ps3recomp/libs/video/rsx_uwp_window.h"

#include <windows.h>
#include <stdio.h>
#include <io.h>
#include <share.h>
#include <stdlib.h>
#include <string.h>

/* boot_main.cpp's main(), renamed by the build. */
int des_uwp_boot_main(int argc, char** argv);

/* A packaged app has no stdout, so the port's diagnostics go to files the shell names.
 * The raw trace below writes with Win32 directly: a launch that dies inside startup
 * leaves an empty CRT log behind and nothing else. */
static HANDLE g_raw_log = INVALID_HANDLE_VALUE;
/* The log's descriptor, kept so the heartbeat can put the CRT's streams back on it: the
 * title closes descriptors as it runs, and once it takes fd 1 the port goes silent. */
static int    g_log_fd = -1;
static char   g_log_path[MAX_PATH * 2];   /* kept for a reopen */
static char   g_err_path[MAX_PATH * 2];   /* stderr's own file when the shared one failed */

/* Its own file ("<log>.entry"): sharing the CRT's log leaves the two interleaved, and a
 * launch that dies before the CRT writes cannot be told from one that wrote into a file
 * the next launch had already truncated. */
static void raw_open(const char* path)
{
    if (!path || !*path) return;
    char own[MAX_PATH * 2];
    _snprintf_s(own, sizeof own, _TRUNCATE, "%s.entry", path);
    wchar_t wide[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_ACP, 0, own, -1, wide, MAX_PATH * 2)) return;
    g_raw_log = CreateFileW(wide, FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

static void raw_line(const char* text)
{
    if (g_raw_log == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(g_raw_log, text, (DWORD)strlen(text), &written, NULL);
    FlushFileBuffers(g_raw_log);
}

/* For boot_main, which cannot see this file: a trace that outlives a crash and does not
 * depend on the CRT's streams. */
extern "C" void des_uwp_raw(const char* text) { raw_line(text); }

/* A stream on the same file, for boot_main's diagnostics: the CRT's streams stop taking
 * writes a few seconds into the title, and its thread dump has to land somewhere. */
extern "C" FILE* des_uwp_raw_stream(void)
{
    static FILE* f;
    if (!f && g_log_path[0]) {
        char own[MAX_PATH * 2];
        _snprintf_s(own, sizeof own, _TRUNCATE, "%s.entry", g_log_path);
        f = _fsopen(own, "a", _SH_DENYNO);
    }
    return f;
}

/* des_ui.cpp sets PS3_VFS_ROOT on a desktop start; a packaged start only has the ELF
 * path. The root is the part before PS3_GAME, which is what the boot derives it from too,
 * and the wrapper UI's start screens read the game folder from it. */
extern "C" void ps3_setenv(const char* name, const char* value);
static void set_vfs_root(const char* elf_path)
{
    if (!elf_path || !*elf_path) return;
    const char* tag = strstr(elf_path, "PS3_GAME");
    if (!tag || tag == elf_path) return;
    size_t n = static_cast<size_t>(tag - elf_path);
    if (elf_path[n - 1] == '\\' || elf_path[n - 1] == '/') --n;
    if (n == 0 || n >= MAX_PATH * 2) return;
    char root[MAX_PATH * 2];
    memcpy(root, elf_path, n);
    root[n] = '\0';
    ps3_setenv("PS3_VFS_ROOT", root);
    printf("[uwp-host] PS3_VFS_ROOT=%s\n", root);
    fflush(stdout);
}

/* des_uwp_desktop_stubs.c: every flip the guest asks for. */
extern "C" volatile unsigned long long des_uwp_flips;
/* boot_main: the guest's threads and where they are. */
extern "C" void des_uwp_guest_status(void);

/* Called by the shell (SoulbrandtUwp/uwp/src/main.cpp) on a thread of its own, after it
 * has activated and while it pumps the CoreWindow's events. core_window is the ICoreWindow
 * as IUnknown*; elf_path is the title's EBOOT.ELF on the console's drive; log_path is the
 * shell's LocalState. Runs until the game ends, and returns 0 when it got that far. */
extern "C" __declspec(dllexport) int SoulbrandtUwpStart(void* core_window, const char* elf_path,
                                                         const char* log_path)
{
    raw_open(log_path);
    raw_line("[uwp-host] entry reached\n");
    /* First chance for everything: the exception code and the return address are the
     * whole diagnosis for a death on the console, and nothing else records them. */
    AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS* ep) -> LONG {
        static LONG s_n = 0;
        if (InterlockedIncrement(&s_n) > 8) return EXCEPTION_CONTINUE_SEARCH;
        char b[256];
        _snprintf_s(b, sizeof b, _TRUNCATE,
                    "[uwp-host] exception code=0x%08lX rva=0x%llX tid=%lu\n",
                    (unsigned long)ep->ExceptionRecord->ExceptionCode,
                    (unsigned long long)((char*)ep->ExceptionRecord->ExceptionAddress -
                                         (char*)GetModuleHandleW(NULL)),
                    (unsigned long)GetCurrentThreadId());
        raw_line(b);
        return EXCEPTION_CONTINUE_SEARCH;
    });
    rsx_uwp_set_core_window(core_window);

    /* A bad descriptor or a bogus argument must not end the process: the default handler
     * calls _invoke_watson, and a packaged app that does dies with no output at all. */
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*,
                                      unsigned int, uintptr_t) {});

    /* The port writes everything it has to say to stdout: the VFS root, the loader's
     * progress, the renderer's decisions. Send both streams to the log the shell names,
     * which is in LocalState on the console. */
    /* Shared (_SH_DENYNO) and single-handle: an instance left running by the last launch
     * holds the file, and the CRT's exclusive open then fails -- the game carried on with
     * no log at all. */
    const char* target = (log_path && *log_path) ? log_path : "E:\\soulbrandt-game.log";
    _snprintf_s(g_log_path, sizeof g_log_path, _TRUNCATE, "%s", target);
    /* freopen, not a descriptor swap: in a package stdout and stderr start with no
     * descriptor at all (_fileno gives -1), so dup2 onto fd 1 leaves them unconnected and
     * every printf silently goes nowhere. */
    FILE* log = NULL;
    if (freopen_s(&log, target, "w", stdout) == 0) g_log_fd = _fileno(stdout);
    /* A second freopen onto the same path fails on the console and leaves stderr CLOSED,
     * which discards every diagnostic written there. Give stderr its own file, then a
     * shared descriptor, and only then give up. */
    {
        FILE* elog = NULL;
        _snprintf_s(g_err_path, sizeof g_err_path, _TRUNCATE, "%s.err", target);
        if (freopen_s(&elog, g_err_path, "w", stderr) != 0 || _fileno(stderr) < 0) {
            if (g_log_fd >= 0) _dup2(g_log_fd, 2);   /* one file, one handle */
            _snprintf_s(g_err_path, sizeof g_err_path, _TRUNCATE, "%s", target);
        }
    }
    /* Unbuffered: a file stream is block-buffered by default, so a log read while the game
     * runs shows only what filled a 4 KB block, and a title that was loading looked like
     * one that had stopped. */
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    raw_line("[uwp-host] CRT streams redirected\n");
    printf("[uwp-host] logging to %s\n", target);
    printf("[uwp-host] SoulbrandtUwpStart: core window %p, eboot %s\n", core_window,
           elf_path ? elf_path : "(none)");
    fprintf(stderr, "[uwp-host] stderr is live\n");
    fflush(stdout);

    static char s_exe[] = "des_host";
    char* argv[2];
    argv[0] = s_exe;
    argv[1] = const_cast<char*>(elf_path);
    /* A live heartbeat in the raw trace: the CRT log says nothing while the title is
     * drawing, and "frames are still going up" against "nothing presented" separates a
     * compositor problem from a stopped guest in one line. */
    CreateThread(NULL, 0, [](LPVOID) -> DWORD {
        unsigned long long seen = 0, last_growth = GetTickCount64();
        int said = 0, tick = 0;
        for (;;) {
            Sleep(5000);
            ++tick;
            if (g_log_fd < 0 || _fileno(stdout) < 0 || _fileno(stderr) < 0) {
                /* The stream itself was closed: nothing can be written through it again,
                 * so build a new one on the same shared file. */
                FILE* again = NULL;
                if (g_log_path[0] && freopen_s(&again, g_log_path, "a", stdout) == 0)
                    g_log_fd = _fileno(stdout);
                if (g_err_path[0]) freopen_s(&again, g_err_path, "a", stderr);
                /* freopen resets buffering: without this, every line written after a reopen
                 * sits in a block buffer and is lost when the app is closed. */
                setvbuf(stdout, nullptr, _IONBF, 0);
                setvbuf(stderr, nullptr, _IONBF, 0);
            }
            if (g_log_fd >= 0) {
                if (_fileno(stdout) >= 0) _dup2(g_log_fd, _fileno(stdout));
                if (_fileno(stderr) >= 0) _dup2(g_log_fd, _fileno(stderr));
                _dup2(g_log_fd, 1);
                _dup2(g_log_fd, 2);
            }
            const unsigned long long flips = des_uwp_flips;
            char b[128];
            _snprintf_s(b, sizeof b, _TRUNCATE, "[hb] flips=%llu idle=%llus fd=%d/%d/%d\n",
                        flips, (GetTickCount64() - last_growth) / 1000ull,
                        _fileno(stdout), _fileno(stderr), g_log_fd);
            raw_line(b);
            /* Early and often: a run closed while the screen is still black used to capture
             * nothing, because the single snapshot waited 25 s. */
            if (tick == 1 || tick == 3 || tick == 6 || tick == 12) {
                said = 1;
                des_uwp_guest_status();
            }
            if (flips != seen) { seen = flips; last_growth = GetTickCount64(); continue; }
            /* The guest's own flips, not the present thread's: a title waiting on something
             * never asks for another one, and its state is the only clue. */
            if (!said && GetTickCount64() - last_growth > 12000) {
                said = 1;
                des_uwp_guest_status();
            }
        }
        return 0;
    }, NULL, 0, NULL);
    set_vfs_root(elf_path);
    raw_line("[uwp-host] entering boot_main\n");
    return des_uwp_boot_main(elf_path && *elf_path ? 2 : 1, argv);
}
