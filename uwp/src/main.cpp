// Soulbrandt on Xbox: the UWP platform layer.
//
// Built with clang-cl; the /ZW route pulls vccorlib's CX main stub, which conflicts with wWinMain, so the activation
// factory the manifest's EntryPoint="Soulbrandt.App" needs is written out below (DllGetActivationFactory /
// DllCanUnloadNow).
//
// This module is only the platform: it activates, owns the CoreWindow, reads the pads and logs. The game is
// des_host.dll beside this exe (the port's host half, built for WindowsStore), which loads des_game.dll (the lifted
// game code, freestanding) and presents into the CoreWindow with DXGI's CreateSwapChainForCoreWindow (ps3recomp's
// rsx_uwp_window.h). Nothing here draws.
//
// Work in this file:
//   * the AppView: activation, the CoreWindow, and the event loop on the UI thread;
//   * the game thread: SoulbrandtUwpStart(ICoreWindow*, EBOOT path) into des_host.dll, which runs the port to exit;
//   * pads through Windows.Gaming.Input, since XInput and SDL3 are both unavailable in an AppContainer (cellPad.c's
//     PAD_BACKEND_WINRT calls cellPad_uwp_read, exported below);
//   * logging to LocalState and to E:\ so a console with no debugger still leaves a trail.
#include <windows.h>
#include <winstring.h>

#include <winrt/base.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <chrono>
#include <cstdio>
#include <direct.h>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Soulbrandt {

using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::Gaming::Input;
using namespace winrt::Windows::UI::Core;

// The title, on the console's external drive in the layout the port's VFS derives its root from
// (<root>/PS3_GAME/USRDIR/EBOOT.ELF -> <root>).
constexpr wchar_t const* kEbootUsrdir = L"E:\\Soulbrandt\\PS3_GAME\\USRDIR\\EBOOT.ELF";
constexpr wchar_t const* kEbootFlat = L"E:\\Soulbrandt\\PS3_GAME\\EBOOT.ELF";

// The port derives its VFS root by cutting at PS3_GAME, so either layout works; prefer the one a dump
// actually has (USRDIR/EBOOT.ELF, beside the decrypted EBOOT.BIN) and fall back to a flat copy.
static char const* EbootPath() {
    if (GetFileAttributesW(kEbootUsrdir) != INVALID_FILE_ATTRIBUTES) return "E:\\Soulbrandt\\PS3_GAME\\USRDIR\\EBOOT.ELF";
    return "E:\\Soulbrandt\\PS3_GAME\\EBOOT.ELF";
}

static void Log(wchar_t const* msg);   /* defined below, used by the survey helpers */

// des_host.dll's one export (port/des_uwp_entry.cpp).
using GameEntry = int (*)(void* core_window, char const* eboot_path, char const* log_path);

// The package's own folder, the one place Device Portal can read back from a PC.
static std::string LocalStateDir() {
    try {
        return winrt::to_string(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
    } catch (...) {
        return std::string();
    }
}

#include <winternl.h>

#include "scache_hook.h"   /* the console driver's own shader-compile store; see the file */

// Whether this process can really write in a folder. Creating the folder is not the test: one that already exists
// looks fine and then refuses every file (shader_cache_store does `fopen(tmp); if (!f) return;` with no log), so the
// test is a real file.
static bool WritableDir(wchar_t const* dir) {
    _wmkdir(dir);   /* (a failure may just mean it is already there) */
    const std::wstring probe = std::wstring(dir) + L"\\write.probe";
    FILE* f = _wfopen(probe.c_str(), L"wb");
    if (!f) return false;
    const bool ok = fputc('1', f) == '1';
    fclose(f);
    _wremove(probe.c_str());
    return ok;
}

// Deletes a folder tree: Windows has no recursive RemoveDirectory, so this walks it. Used once to remove the shader
// cache earlier packages left on the drive, now that the cache lives in LocalState.
static void RemoveTree(wchar_t const* dir) {
    const std::wstring pattern = std::wstring(dir) + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            const std::wstring p = std::wstring(dir) + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveTree(p.c_str());
            } else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

// How many files of one kind a folder holds, for the log: evidence that the shader cache survives between starts,
// without the game's own log (which cannot be read while the game runs).
static int CountFiles(wchar_t const* dir, wchar_t const* ext) {
    const std::wstring pattern = std::wstring(dir) + L"\\*" + ext;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int n = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) ++n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

// A directory as the game sees it, one line per entry. Device Portal exposes no path to E:\, and a wrong layout is
// exactly the failure this has to catch.
static void LogDirectory(wchar_t const* dir, int max) {
    std::wstring pattern(dir);
    pattern += L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        wchar_t m[512];
        swprintf_s(m, L"[uwp] list %ls: cannot open (attrs=0x%08lX)", dir,
                   static_cast<unsigned long>(GetFileAttributesW(dir)));
        Log(m);
        return;
    }
    int n = 0;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        LARGE_INTEGER size{};
        size.HighPart = static_cast<LONG>(fd.nFileSizeHigh);
        size.LowPart = fd.nFileSizeLow;
        wchar_t m[640];
        swprintf_s(m, L"[uwp] %ls\\%ls %ls %lld", dir, fd.cFileName,
                   (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? L"<dir>" : L"file", size.QuadPart);
        Log(m);
    } while (FindNextFileW(h, &fd) && ++n < max);
    FindClose(h);
}

// Logs go to the package's LocalState, readable from the PC at
// %LOCALAPPDATA%\Packages\<PFN>\LocalState\soulbrandt-uwp.log, and to the drive root, which survives a reinstall.
static void Log(wchar_t const* msg) {
    OutputDebugStringW(msg);
    OutputDebugStringW(L"\n");
    try {
        auto folder = winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path();
        std::ofstream f(winrt::to_string(std::wstring(folder.c_str()) + L"\\soulbrandt-uwp.log"), std::ios::app);
        f << winrt::to_string(msg) << std::endl;
    } catch (...) {
    }
    FILE* usb = nullptr;
    if (_wfopen_s(&usb, L"E:\\soulbrandt-stage.log", L"a") == 0 && usb) {
        fwprintf(usb, L"%ls\n", msg);
        fflush(usb);
        fclose(usb);
    }
}

// Manifest paths are written with '/' by the staging tool; the console needs '\'.
static std::wstring Widen(std::string const& s) {
    std::wstring w;
    w.reserve(s.size());
    for (char c : s) w += (c == '/') ? L'\\' : static_cast<wchar_t>(static_cast<unsigned char>(c));
    return w;
}

// The asset tool stages the dump and writes manifest.json beside it: every file, its size, its digest. Checking the
// drive against it is the only way to know on the console that the copy the game reads is the copy that was written;
// a folder listing only proves the folders exist.
static void VerifyAssets() {
    std::ifstream manifest("E:\\Soulbrandt\\manifest.json", std::ios::binary);
    if (!manifest) {
        Log(L"[assets] E:\\Soulbrandt\\manifest.json missing: the drive was never staged by the asset tool");
        return;
    }
    unsigned long long want_files = 0, want_bytes = 0, got_bytes = 0;
    int files = 0, missing = 0, wrong_size = 0, unreadable = 0, logged = 0;
    std::string path, line;
    while (std::getline(manifest, line)) {
        if (line.find("\"file_count\":") != std::string::npos) {
            try { want_files = std::stoull(line.substr(line.find(':') + 1)); } catch (...) {}
            continue;
        }
        if (line.find("\"total_bytes\":") != std::string::npos) {
            try { want_bytes = std::stoull(line.substr(line.find(':') + 1)); } catch (...) {}
            continue;
        }
        const size_t p = line.find("\"path\": \"");
        if (p != std::string::npos) {
            const size_t q = line.find('"', p + 9);
            if (q != std::string::npos) path = line.substr(p + 9, q - (p + 9));
            continue;
        }
        const size_t s = line.find("\"size\": ");
        if (s == std::string::npos || path.empty()) continue;
        unsigned long long want = 0;
        try { want = std::stoull(line.substr(s + 8)); } catch (...) { continue; }

        // One entry complete (path then size): check what actually landed on the drive.
        ++files;
        const std::wstring file = L"E:\\Soulbrandt\\" + Widen(path);
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        unsigned long long have = 0;
        const bool present = GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &fad) != 0;
        if (present) have = (static_cast<unsigned long long>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        bool bad = false;
        if (!present) {
            ++missing;
            bad = true;
        } else if (have != want) {
            ++wrong_size;
            bad = true;
        } else {
            // Readable, not just present: a copy on a USB drive can stat fine and still fail on read.
            std::ifstream probe(file, std::ios::binary);
            char head[4096];
            probe.read(head, sizeof head);   // short files end the read early; gcount still reports the bytes
            if (probe.gcount() == 0) {
                ++unreadable;
                bad = true;
            }
        }
        got_bytes += have;
        if (bad && logged < 20) {
            ++logged;
            wchar_t m[640];
            swprintf_s(m, L"[assets] BAD %ls want=%llu have=%llu present=%d", file.c_str(), want, have,
                       present ? 1 : 0);
            Log(m);
        }
    }
    wchar_t summary[400];
    swprintf_s(summary, L"[assets] %d/%llu files, %llu/%llu bytes, missing=%d wrong-size=%d unreadable=%d", files,
               want_files, got_bytes, want_bytes, missing, wrong_size, unreadable);
    Log(summary);
    Log(missing || wrong_size || unreadable
            ? L"[assets] the staged copy is NOT what the tool wrote"
            : L"[assets] the staged copy matches the manifest exactly");
}

// A hard fault bypasses every catch: record the module and offset so a console crash is still diagnosable.
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info) {
    auto record = info ? info->ExceptionRecord : nullptr;
    const DWORD code = record ? record->ExceptionCode : 0u;
    void* address = record ? record->ExceptionAddress : nullptr;
    HMODULE module = nullptr;
    wchar_t name[MAX_PATH] = L"<unknown>";
    unsigned long long offset = 0;
    if (address && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                          GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      reinterpret_cast<LPCWSTR>(address), &module) &&
        module) {
        if (!GetModuleFileNameW(module, name, MAX_PATH)) wcscpy_s(name, L"<unnamed>");
        offset = static_cast<unsigned long long>(static_cast<char const*>(address) - reinterpret_cast<char const*>(module));
    }
    wchar_t buffer[512] = {};
    swprintf_s(buffer, L"CRASH: exception 0x%08lX at %p (%s+0x%llX)", code, address, name, offset);
    Log(buffer);
    return EXCEPTION_EXECUTE_HANDLER;
}

// cellPad.h's CELL_PAD_CTRL_* bits, in the PS3's order.
enum : unsigned short {
    CTRL_SELECT = 0x0001, CTRL_L3 = 0x0002, CTRL_R3 = 0x0004, CTRL_START = 0x0008,
    CTRL_UP = 0x0010, CTRL_RIGHT = 0x0020, CTRL_DOWN = 0x0040, CTRL_LEFT = 0x0080,
    CTRL_L2 = 0x0100, CTRL_R2 = 0x0200, CTRL_L1 = 0x0400, CTRL_R1 = 0x0800,
    CTRL_TRIANGLE = 0x1000, CTRL_CIRCLE = 0x2000, CTRL_CROSS = 0x4000, CTRL_SQUARE = 0x8000,
};

// One pad, the shape cellPad.c's PAD_BACKEND_WINRT reads (CellPadUwpPad there, field for field).
struct UwpPad {
    unsigned short buttons;
    unsigned char lx, ly, rx, ry, l2, r2;
};

inline unsigned char axis_to_u8(double v) {
    if (v < -1.0) v = -1.0;
    if (v > 1.0) v = 1.0;
    const double scaled = (v + 1.0) * 127.5;
    return static_cast<unsigned char>(scaled < 0 ? 0 : scaled > 255 ? 255 : scaled + 0.5);
}

struct AppView : winrt::implements<AppView, IFrameworkViewSource, IFrameworkView> {
    CoreWindow window{nullptr};
    bool closed = false;
    std::mutex pad_lock;
    std::vector<UwpPad> pad_state;
    /* The pad the platform handed us. Gamepad::Gamepads() is re-asked on every poll and on this console it
     * alternates between an empty list and one pad, so cellPad lost half its reads and the title never saw its
     * press. Holding the object from GamepadAdded keeps one pad steady; the enumeration is the fallback for
     * before that event. */
    std::mutex pad_held_lock;
    winrt::Windows::Gaming::Input::Gamepad pad_held{nullptr};
    winrt::event_token pad_added_token{};
    winrt::event_token pad_removed_token{};
    std::thread game;
    HMODULE host_module = nullptr;

    IFrameworkView CreateView() { return *this; }

    void Initialize(CoreApplicationView const& view) {
        view.Activated([](CoreApplicationView const&, winrt::Windows::ApplicationModel::Activation::IActivatedEventArgs const&) {
            CoreWindow::GetForCurrentThread().Activate();
        });
        try {
            auto app = winrt::Windows::UI::ViewManagement::ApplicationView::GetForCurrentView();
            app.PreferredLaunchViewSize(winrt::Windows::Foundation::Size{1920.0f, 1080.0f});
            app.PreferredLaunchWindowingMode(
                winrt::Windows::UI::ViewManagement::ApplicationViewWindowingMode::PreferredLaunchViewSize);
        } catch (...) {
            Log(L"[uwp] preferred launch size unavailable");
        }
    }

    void SetWindow(CoreWindow const& w) {
        window = w;
        window.Closed([this](CoreWindow const&, CoreWindowEventArgs const&) { closed = true; });

        // On Xbox an app that ignores the back request is closed by the shell: a stray B press would end the session.
        // Claim it and let the game's own mapping handle the button.
        try {
            SystemNavigationManager::GetForCurrentView().BackRequested(
                [](auto&&, BackRequestedEventArgs const& args) { args.Handled(true); });
        } catch (...) {
        }

        // (the game is started from Run, after the window is activated: see Run)
    }

    // des_host.dll does the work: it loads des_game.dll, boots the title and presents into this CoreWindow.
    void start_game() {
        /* The port's switches for the SPU task that parks in WAIT_SIGNAL and is never woken by the flag its PPU side
         * sets. */
        SetEnvironmentVariableW(L"SPURS_EF_WAKE_PARKED", L"1");
        SetEnvironmentVariableW(L"SPURS_EF_OBJ_DELIVER", L"1");
        /* Logs which device the title's button icons follow: keyboard icons on the television mean cellPad never saw
         * a pad. */
        SetEnvironmentVariableW(L"PAD_GLYPH_LOG", L"1");
        /* The console's settings, written the way the Settings menu writes them (settings_catalog.cpp).
         *   DES_GLYPHS xbox   prompts::resolve reads this for the menus and the game's prompts; "Automatic" asks
         *                     cellPad what was used last and, with no device to report, falls back to PlayStation.
         *   RSX_SCALE  150    720p is 100%, so 150 is 1920x1080.
         *   DES_FPS    60     the television's rate (the vblank log reads 59.9 Hz).
         *   RSX_AO     0      ambient occlusion off (1 on, 2 full strength).
         *   RSX_FX     1      effects quality High (0 is the game's own, blocky above 100% scale).
         *   RSX_AA     1      FXAA (2 SMAA, 3 TAA, 0 off).
         *   DES_DOF    0      the game's distance blur off (1 on, 2 sharp hair).
         *   DES_MOTION_BLUR 0 the camera's blur off (1 camera, 2 camera and objects). */
        SetEnvironmentVariableW(L"DES_GLYPHS", L"xbox");
        SetEnvironmentVariableW(L"RSX_SCALE", L"150");
        SetEnvironmentVariableW(L"DES_FPS", L"60");
        SetEnvironmentVariableW(L"RSX_AO", L"0");
        SetEnvironmentVariableW(L"RSX_FX", L"1");
        SetEnvironmentVariableW(L"RSX_AA", L"1");
        SetEnvironmentVariableW(L"DES_DOF", L"0");
        SetEnvironmentVariableW(L"DES_MOTION_BLUR", L"0");
        /* Locking the Display and Picture tabs. settings::pinned() is filled from the environment by
         * load_and_apply_env, and settings_rows.cpp's locked() refuses every pinned row, so pinning each key of
         * those two tabs is the lock. Each value is that row's default except the ones chosen above.
         * Two rows stay live because they cannot be pinned: fps_counter and fps_counter_at are own_setting rows
         * (settings.ini only), and DES_ASPECT's default is the empty string, which env_set() reads as unset. */
        static const wchar_t* const kLocked[][2] = {
            /* Display > Window */
            {L"DES_FULLSCREEN", L"1"}, {L"DES_MAXIMIZED", L"1"},
            /* Display > HDR */
            {L"RSX_HDR", L"0"}, {L"RSX_HDR_WHITE", L"0"}, {L"RSX_HDR_PEAK", L"0"}, {L"RSX_HDR_GAMMA", L"0"},
            /* Display > Frame rate (DES_FPS and DES_GLYPHS are above; the counters are own_setting rows) */
            {L"DES_CUTFPS", L"0"}, {L"DES_VSYNC", L"1"},
            /* Picture > Sharpness (RSX_SCALE and RSX_AA are above) */
            {L"RSX_OUTFILTER", L"0"}, {L"RSX_UI_RES", L"0"},
            /* Picture > Textures */
            {L"RSX_TEXFILTER", L"0"}, {L"RSX_ANISO", L"0"}, {L"RSX_TEX_MIPS", L"1"},
            /* Picture > Shadows */
            {L"RSX_SHADOW_SCALE", L"0"}, {L"RSX_SHADOW_SOFT", L"0"},
            /* Picture > Effects (DES_DOF, DES_MOTION_BLUR, RSX_FX and RSX_AO are above) */
            {L"DES_BLOOM", L"100"}, {L"RSX_AO_QUALITY", L"2"}, {L"RSX_CS", L"0"},
        };
        for (const auto& kv : kLocked) SetEnvironmentVariableW(kv[0], kv[1]);
        /* How long each frame's flip wait takes: a wait that always runs to its 64 ms cap is the flip never
         * reporting DONE, which paces the whole game at ~10 fps with a frame time of no load. */
        SetEnvironmentVariableW(L"FLIP_DBG", L"1");
        /* The ticker's real rate: the guest's frame loop is paced by it. */
        SetEnvironmentVariableW(L"VBLANK_DBG", L"1");
        /* How long each present blocks against the frame interval: the swap chain pacing the game. */
        SetEnvironmentVariableW(L"PRESENT_DBG", L"1");
        /* The port's frame rate counter (Settings > Display > Frame rate counter) from the first frame,
         * where a packaged run cannot open Settings: 1 the rate, 2 the rate and the frame times. */
        SetEnvironmentVariableW(L"DES_FPS_COUNTER", L"2");
        /* cellSaveData's root is a RELATIVE path by default ("./gamedata/dev_hdd0/home/00000001/savedata"), so
         * inside the package it resolves into the read-only install folder and New Game's first save dies with
         * "cannot make the save folder ... Permission denied (Windows error 5)". PS3_SAVEDATA_ROOT is the
         * runtime's own override. */
        {
            /* On the DRIVE, not in LocalState: an update or a reinstall clears LocalState, and the player's saves
             * have to survive that. The folder is made here (the app container's headers have no CreateDirectoryW);
             * LocalState stays as the fallback for a drive that is missing or not writable. */
            const wchar_t* on_drive = L"E:\\Soulbrandt\\savedata";
            _wmkdir(on_drive);
            if (GetFileAttributesW(on_drive) != INVALID_FILE_ATTRIBUTES) {
                SetEnvironmentVariableW(L"PS3_SAVEDATA_ROOT", on_drive);
                Log(L"[uwp] saves: E:\\Soulbrandt\\savedata");
            } else {
                const std::string ls = LocalStateDir();
                wchar_t wls[MAX_PATH] = {0};
                if (!ls.empty()) MultiByteToWideChar(CP_ACP, 0, ls.c_str(), -1, wls, MAX_PATH);
                if (wls[0]) {
                    const std::wstring saves = std::wstring(wls) + L"\\savedata";
                    _wmkdir(saves.c_str());
                    SetEnvironmentVariableW(L"PS3_SAVEDATA_ROOT", saves.c_str());
                    Log(L"[uwp] saves: LocalState (the drive refused)");
                }
            }
        }
        /* Leaves evidence of what was presented: the flip counter, and the first eight frames that carry draws dumped
         * as BMPs in LocalState. */
        SetEnvironmentVariableW(L"GCM_FLIPCOUNT", L"1");
        /* The shader cache's default is "<exe folder>\shader_cache", which inside the package is the READ-ONLY
         * install folder: shader_cache_dir()'s CreateDirectory fails and shader_cache_store() does
         * `fopen(tmp); if (!f) return;` with nothing logged, so every program is recompiled on every start. The
         * prework's precompile_<target>.stamp lives in the same folder, so a finished compile is not remembered
         * either. */
        {
            /* The cache earlier packages kept on the drive is deleted once, on its own thread: thousands of files
             * off a USB stick take tens of seconds, and the title must not wait behind that. */
            if (GetFileAttributesW(L"E:\\Soulbrandt\\shader_cache") != INVALID_FILE_ATTRIBUTES) {
                std::thread([] {
                    RemoveTree(L"E:\\Soulbrandt\\shader_cache");
                    const bool gone = GetFileAttributesW(L"E:\\Soulbrandt\\shader_cache") == INVALID_FILE_ATTRIBUTES;
                    Log(gone ? L"[uwp] removed the old shader cache from E:\\Soulbrandt\\shader_cache"
                             : L"[uwp] could not remove E:\\Soulbrandt\\shader_cache");
                }).detach();
            }
            /* LocalState only: always writable, which is what the cache needs above all. Persisting across updates
             * buys nothing, since the prework's stamp holds the host exe's size and time (des_prework.cpp's
             * list_archives: stamp_file(stamp, "exe", self_exe())), so a new package invalidates the whole cache
             * anyway. */
            const std::string ls = LocalStateDir();
            wchar_t wls[MAX_PATH] = {0};
            if (!ls.empty()) MultiByteToWideChar(CP_ACP, 0, ls.c_str(), -1, wls, MAX_PATH);
            const std::wstring sc = std::wstring(wls) + L"\\shader_cache";
            if (wls[0] && WritableDir(sc.c_str())) {
                /* Nothing is seeded or pre-warmed: an empty cache compiles the way it does for any player's first
                 * start, and that start's writes fill it. */
                SetEnvironmentVariableW(L"PS3_SHADER_CACHE", sc.c_str());
                Log((L"[uwp] shader cache: " + sc + L" (" + std::to_wstring(CountFiles(sc.c_str(), L".dxbc")) +
                     L" .dxbc there at start)").c_str());
            } else {
                Log(L"[uwp] shader cache: LocalState refused a write; every start will compile them all");
            }
        }
        /* The driver's own shader-compile store (scache.dll), one layer below the D3D12 pipeline APIs that remove
         * the device here: 1 logs a census, 2 also resizes the store the driver asks for, 3 also keeps it on E:,
         * 0 is off. Installed in wWinMain, before the first D3D12 device. */
        /* Settings on the drive. settings::path() (port/ui/src/settings.cpp) is DES_SETTINGS when set, else
         * report::data_dir()/settings.ini, which inside the package cannot be written back. E:\Soulbrandt is
         * writable and survives updates, which LocalState does not. */
        SetEnvironmentVariableW(L"DES_SETTINGS", L"E:\\Soulbrandt\\settings.ini");
        /* One CSV row per presented frame (rsxc_diag.inc's frame_log): frame time, render time, present time,
         * flip wait and store time, so a hitch is attributed by a column instead of guessed at. A diagnostic. */
        {
            const std::string ls_fl = LocalStateDir();
            wchar_t wls_fl[MAX_PATH] = {0};
            if (!ls_fl.empty()) MultiByteToWideChar(CP_ACP, 0, ls_fl.c_str(), -1, wls_fl, MAX_PATH);
            if (wls_fl[0]) {
                const std::wstring csv = std::wstring(wls_fl) + L"\\frame.csv";
                SetEnvironmentVariableW(L"FRAME_LOG", csv.c_str());
                Log((L"[uwp] frame log: " + csv).c_str());
            }
        }
        /* Quit game posts WM_CLOSE to a window the UWP host does not have, so it does nothing here; this ends the
         * process from the UI's own quit instead (des_ui.cpp). */
        SetEnvironmentVariableW(L"DES_QUIT_EXITS", L"1");
        /* Lets the startup pipeline build run without a pipeline library, which the console's driver refuses (it
         * removes the device when one is made). Without this the build is skipped and every D3D12 pipeline is
         * created at the first draw that needs it, mid-play. The pipelines are made up front and kept in memory;
         * nothing is saved. PS3_PSO_PREBUILD=0 still turns the build off, PS3_PSO_PREBUILD_NOLIB=0 reverts. */
        if (GetEnvironmentVariableW(L"PS3_PSO_PREBUILD_NOLIB", nullptr, 0) == 0)
            SetEnvironmentVariableW(L"PS3_PSO_PREBUILD_NOLIB", L"1");
        /* The boot blocks until the pipelines of the title's own screens and any record no world has asked for
         * are built; a world's records are built at that world's load, before its play (rsxcore/rsxc_psolib.inc
         * PS3_PSO_AREA, port/des_areas.cpp rsx_pso_area), so no pipeline is first built at the draw that needs
         * it. PS3_PSO_PREBUILD_BLOCK=0 keeps the bake off the first frame; PS3_PSO_AREA=0 builds every record at
         * boot. */
        if (GetEnvironmentVariableW(L"PS3_PSO_PREBUILD_BLOCK", nullptr, 0) == 0)
            SetEnvironmentVariableW(L"PS3_PSO_PREBUILD_BLOCK", L"1");
        /* The shader precompile (port/des_prework.cpp) fills the shader cache from the game's archives; on the
         * console the cache is already full, so a pass builds nothing, and its stamp hashes this build's own DLL,
         * so every install ran it again for nothing. The boot skips it; the pipelines still come from the cache's
         * blobs (gpu/manifest.bin, pso_blobs). DES_PRECOMPILE=force runs it (a wiped LocalState, a mod's shaders). */
        if (GetEnvironmentVariableW(L"DES_PRECOMPILE", nullptr, 0) == 0)
            SetEnvironmentVariableW(L"DES_PRECOMPILE", L"0");
        /* The pipeline library: the driver's feature query says LIBRARY is supported (0x63), but
         * ID3D12Device1::CreatePipelineLibrary answers E_FAIL with the device in DXGI_ERROR_DRIVER_INTERNAL_ERROR
         * (0x887A0020), so the refusal in gpu_d3d12_pipe.c is right and there is no pipeline persistence on this
         * driver. The shader blobs (33 MB, on the drive) are all that can be kept; PS3_PSO_LIB_TRY stays unset. */
        /* Every op of the first frames: target, texture, fragment program, vertices, viewport. A quad painted black
         * and a menu drawn into a scene buffer that never composites look identical otherwise. */
        SetEnvironmentVariableW(L"RTT_DUMP", L"14");
        { const std::string _ls = LocalStateDir();
          wchar_t _wls[MAX_PATH] = {0};
          if (!_ls.empty())
              MultiByteToWideChar(CP_ACP, 0, _ls.c_str(), -1, _wls, MAX_PATH);
          SetEnvironmentVariableW(L"CELLMARK_DUMP", L"8");
          SetEnvironmentVariableW(L"CELLMARK_DUMP_SKIP", L"0");
          SetEnvironmentVariableW(L"CELLMARK_DUMP_MINDRAWS", L"1");
          if (_wls[0]) SetEnvironmentVariableW(L"CELLMARK_DUMP_DIR", _wls);
          /* The wrapper UI's own read-back: its back buffer after it draws, at two presented frames. A black TV with
           * a drawn frame here means the frame is not reaching the swap chain; a blank file means the UI is drawing
           * nothing. */
          if (_wls[0]) {
              const std::wstring shots = std::wstring(_wls) + L"\\ui-frame.png,200;" + _wls + L"\\ui-frame2.png,400";
              SetEnvironmentVariableW(L"DES_UI_SHOT", shots.c_str());
          } }
        /* Which build a log came from, in the log itself: a diagnostic that ran against the previous build wastes a
         * console round trip. */
        Log(L"[uwp-host] build 1.0.8.83 ui on core");
        host_module = LoadPackagedLibrary(L"des_host.dll", 0);
        if (!host_module) {
            wchar_t msg[160];
            swprintf_s(msg, L"[uwp] LoadPackagedLibrary(des_host.dll) failed %lu", GetLastError());
            Log(msg);
            return;
        }
        auto entry = reinterpret_cast<GameEntry>(GetProcAddress(host_module, "SoulbrandtUwpStart"));
        if (!entry) {
            Log(L"[uwp] des_host.dll exports no SoulbrandtUwpStart");
            return;
        }
        void* core = reinterpret_cast<void*>(winrt::get_abi(window));
        char const* eboot = EbootPath();
        const std::string local_state = LocalStateDir();
        const std::string game_log = local_state.empty() ? std::string() : local_state + "\\soulbrandt-game.log";
        wchar_t msg[400];
        swprintf_s(msg, L"[uwp] starting the game: des_host.dll @ %p, core window %p, eboot %hs, log %hs",
                   host_module, core, eboot, game_log.c_str());
        Log(msg);
        SetUnhandledExceptionFilter(CrashFilter);
        game = std::thread([entry, core, eboot, game_log]() {
            const int rc = entry(core, eboot, game_log.c_str());
            wchar_t done[128];
            swprintf_s(done, L"[uwp] the game returned %d", rc);
            Log(done);
        });
    }

    void Load(winrt::hstring const&) {}
    void Uninitialize() {}

    void Run() {
        // The window is activated here, before the game starts, so its swap chain is made for an active window.
        // An Activate that only arrives as an event may never come, and a CoreWindow swap chain made before the
        // window is active draws into a surface nothing composites: read-back proves the rendering correct while
        // the television stays black. Surreal's UWP shell takes the same order (UnrealGoldUWP, uwp/src/App.cpp).
        window.Activate();
        try {
            pad_added_token = winrt::Windows::Gaming::Input::Gamepad::GamepadAdded(
                [this](winrt::Windows::Foundation::IInspectable const&, winrt::Windows::Gaming::Input::Gamepad const& g) {
                    std::lock_guard<std::mutex> lk(pad_held_lock);
                    pad_held = g;
                    Log(L"[uwp] pad added");
                });
            pad_removed_token = winrt::Windows::Gaming::Input::Gamepad::GamepadRemoved(
                [this](winrt::Windows::Foundation::IInspectable const&, winrt::Windows::Gaming::Input::Gamepad const& g) {
                    std::lock_guard<std::mutex> lk(pad_held_lock);
                    if (pad_held && winrt::get_abi(pad_held) == winrt::get_abi(g)) pad_held = nullptr;
                    Log(L"[uwp] pad removed");
                });
        } catch (...) {
            Log(L"[uwp] pad events unavailable");
        }
        /* Nothing on the console sends the title's "press start": hand the port a short route that presses START
         * once and then leaves the pad to the player. Same mechanism the PC runs use (DES_ROUTE), written into
         * LocalState. */
        if (GetEnvironmentVariableW(L"DES_ROUTE", nullptr, 0) == 0) {
            const std::string ls = LocalStateDir();
            if (!ls.empty()) {
                const std::wstring wls = Widen(ls);
                const std::wstring path = wls + L"\\start.route";
                /* The AppContainer's Win32 subset has neither CreateFileA nor CreateFileW; the CRT's file API is
                 * the one that is there, and it takes the same wide path. */
                FILE* fp = _wfopen(path.c_str(), L"wb");
                if (fp) {
                    const char body[] = "wait 20\npress 0.4 start\nwait 3\n";
                    fwrite(body, 1, sizeof body - 1, fp);
                    fclose(fp);
                    SetEnvironmentVariableW(L"DES_ROUTE", path.c_str());
                    SetEnvironmentVariableW(L"DES_ROUTE_OUT", wls.c_str());
                    Log(L"[uwp] start route written");
                }
            }
        }
        start_game();
        try {
            auto view = winrt::Windows::UI::ViewManagement::ApplicationView::GetForCurrentView();
            Log(view.TryEnterFullScreenMode() ? L"[uwp] full screen" : L"[uwp] full screen refused");
        } catch (...) {
        }

        // Which letter the drive lands on, and that the title's ELF is really there: the one thing a console-side
        // log can still tell when nothing boots.
        {
            const DWORD mask = GetLogicalDrives();
            wchar_t probe[256];
            swprintf_s(probe, L"[uwp] drives mask=0x%08lX", static_cast<unsigned long>(mask));
            Log(probe);
            swprintf_s(probe, L"[uwp] probe E:\\Soulbrandt attrs=0x%08lX",
                       static_cast<unsigned long>(GetFileAttributesW(L"E:\\Soulbrandt")));
            Log(probe);
            for (wchar_t const* elf : {kEbootUsrdir, kEbootFlat}) {
                swprintf_s(probe, L"[uwp] probe %ls attrs=0x%08lX", elf,
                           static_cast<unsigned long>(GetFileAttributesW(elf)));
                Log(probe);
            }
            LogDirectory(L"E:\\Soulbrandt", 40);
            LogDirectory(L"E:\\Soulbrandt\\PS3_GAME", 40);
            LogDirectory(L"E:\\Soulbrandt\\PS3_GAME\\USRDIR", 40);
            // 12k files on a USB stick: off the event loop, and it only logs, so it cannot hold up the boot.
            std::thread(VerifyAssets).detach();
        }

        auto dispatcher = window.Dispatcher();
        Log(L"[uwp] entering the event loop");
        while (!closed) {
            dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            /* Once a frame: each poll is a cross-apartment Windows.Gaming.Input call, and a thousand a second
             * costs the game its CPU for nothing. */
            {
                static auto last = std::chrono::steady_clock::now() - std::chrono::milliseconds(20);
                const auto now = std::chrono::steady_clock::now();
                if (now - last >= std::chrono::milliseconds(16)) {
                    last = now;
                    poll_pads();
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Log(L"[uwp] window closed");
        if (game.joinable()) game.detach();   // the process is going away; the game's loop ends with it
    }

    // Pads, kept fresh for cellPad.c's poll, which reads them from the game thread through cellPad_uwp_read.
    void poll_pads() {
        std::vector<UwpPad> fresh;
        Gamepad pad{nullptr};
        {
            std::lock_guard<std::mutex> lk(pad_held_lock);
            pad = pad_held;
        }
        if (!pad) {   /* not handed to us yet: ask once, and keep that answer for the next polls */
            auto pads = Gamepad::Gamepads();
            if (pads.Size()) {
                pad = pads.GetAt(0);
                std::lock_guard<std::mutex> lk(pad_held_lock);
                pad_held = pad;
            }
        }
        if (pad) {
            auto r = pad.GetCurrentReading();
            UwpPad p{};
            if ((r.Buttons & GamepadButtons::A) == GamepadButtons::A) p.buttons |= CTRL_CROSS;
            if ((r.Buttons & GamepadButtons::B) == GamepadButtons::B) p.buttons |= CTRL_CIRCLE;
            if ((r.Buttons & GamepadButtons::X) == GamepadButtons::X) p.buttons |= CTRL_SQUARE;
            if ((r.Buttons & GamepadButtons::Y) == GamepadButtons::Y) p.buttons |= CTRL_TRIANGLE;
            if ((r.Buttons & GamepadButtons::LeftShoulder) == GamepadButtons::LeftShoulder) p.buttons |= CTRL_L1;
            if ((r.Buttons & GamepadButtons::RightShoulder) == GamepadButtons::RightShoulder) p.buttons |= CTRL_R1;
            if ((r.Buttons & GamepadButtons::View) == GamepadButtons::View) p.buttons |= CTRL_SELECT;
            if ((r.Buttons & GamepadButtons::Menu) == GamepadButtons::Menu) p.buttons |= CTRL_START;
            if ((r.Buttons & GamepadButtons::LeftThumbstick) == GamepadButtons::LeftThumbstick) p.buttons |= CTRL_L3;
            if ((r.Buttons & GamepadButtons::RightThumbstick) == GamepadButtons::RightThumbstick) p.buttons |= CTRL_R3;
            if ((r.Buttons & GamepadButtons::DPadUp) == GamepadButtons::DPadUp) p.buttons |= CTRL_UP;
            if ((r.Buttons & GamepadButtons::DPadDown) == GamepadButtons::DPadDown) p.buttons |= CTRL_DOWN;
            if ((r.Buttons & GamepadButtons::DPadLeft) == GamepadButtons::DPadLeft) p.buttons |= CTRL_LEFT;
            if ((r.Buttons & GamepadButtons::DPadRight) == GamepadButtons::DPadRight) p.buttons |= CTRL_RIGHT;
            p.l2 = axis_to_u8(r.LeftTrigger * 2.0 - 1.0);
            p.r2 = axis_to_u8(r.RightTrigger * 2.0 - 1.0);
            if (r.LeftTrigger > 0.35) p.buttons |= CTRL_L2;
            if (r.RightTrigger > 0.35) p.buttons |= CTRL_R2;
            p.lx = axis_to_u8(r.LeftThumbstickX);    // PS3 Y is inverted against the pad's (up = 0)
            p.ly = axis_to_u8(-r.LeftThumbstickY);
            p.rx = axis_to_u8(r.RightThumbstickX);
            p.ry = axis_to_u8(-r.RightThumbstickY);
            fresh.push_back(p);
        }
        std::lock_guard<std::mutex> lock(pad_lock);
        pad_state = std::move(fresh);
        /* Logged once per change, not per poll: a pad the shell cannot see is why the title's prompts stay on the
         * keyboard's. */
        static int said = -1;
        const int n = static_cast<int>(pad_state.size());
        if (n != said) {
            said = n;
            wchar_t msg[64];
            if (n) swprintf_s(msg, L"[uwp] pads: %d readable", n);
            else   swprintf_s(msg, L"[uwp] pads: none visible");
            Log(msg);
        }
    }

    int read_pads(UwpPad* out, int max) {
        std::lock_guard<std::mutex> lock(pad_lock);
        int n = 0;
        for (size_t i = 0; i < pad_state.size() && n < max; i++) out[n++] = pad_state[i];
        return n;
    }
};

// The running view, for cellPad.c's poll (which can run before SetWindow: then there are simply no pads).
AppView* g_view = nullptr;

}  // namespace Soulbrandt

// The activation factory the manifest's EntryPoint="Soulbrandt.App" needs. Without these the package installs and the
// shell fails to start it.
struct AppFactory : winrt::implements<AppFactory, winrt::Windows::Foundation::IActivationFactory> {
    winrt::Windows::Foundation::IInspectable ActivateInstance() const {
        return winrt::make<Soulbrandt::AppView>();
    }
};

extern "C" __declspec(dllexport) HRESULT __stdcall DllCanUnloadNow() { return S_FALSE; }

extern "C" __declspec(dllexport) HRESULT __stdcall DllGetActivationFactory(void* classId, void** factory) {
    (void)classId;   // one activatable class in this module: Soulbrandt.App
    if (!factory) return E_POINTER;
    *factory = winrt::detach_abi(winrt::make<AppFactory>());
    return S_OK;
}

// cellPad.c's PAD_BACKEND_WINRT hook (that file is C, and may be inside des_host.dll: it looks this up by name in the
// process's exe, which is this module).
extern "C" __declspec(dllexport) int cellPad_uwp_read(void* out, int max) {
    if (!Soulbrandt::g_view || !out || max <= 0) return 0;
    return Soulbrandt::g_view->read_pads(static_cast<Soulbrandt::UwpPad*>(out), max);
}

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    Soulbrandt::Log(L"[uwp] wWinMain entered");
    SetUnhandledExceptionFilter(Soulbrandt::CrashFilter);
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        /* Before any device: the console driver resolves its nine ShaderCache_* exports from scache.dll once,
         * inside its first device creation, and never asks again. Mode 3 enlarges the store the driver asks for
         * and keeps it on E: instead of the 3.0 GB volume every package shares; scache_hook.h carries the
         * descriptor and the reason. 0 turns it off, and E:\Soulbrandt\scache.ini overrides it. */
        SetEnvironmentVariableW(L"DES_SCACHE", L"4");
        Soulbrandt::scache::Install();   /* also samples the store and the driver's resolve (scache_hook.h) */
        auto view = winrt::make_self<Soulbrandt::AppView>();
        Soulbrandt::g_view = view.get();
        winrt::Windows::ApplicationModel::Core::CoreApplication::Run(*view);
        Soulbrandt::g_view = nullptr;
        Soulbrandt::Log(L"[uwp] CoreApplication::Run returned");
    } catch (winrt::hresult_error const& e) {
        Soulbrandt::Log((L"[uwp] hresult 0x" + std::to_wstring(static_cast<uint32_t>(e.code())) + L": " +
                         std::wstring(e.message())).c_str());
    } catch (...) {
        Soulbrandt::Log(L"[uwp] unknown exception");
    }
    return 0;
}
