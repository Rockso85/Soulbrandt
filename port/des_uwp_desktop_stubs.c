/* des_uwp_desktop_stubs.c: the desktop entry points the packaged build imports but the
 * console does not export.
 *
 * Only compiled into the store build (WINAPI_FAMILY_APP, PS3RECOMP_UWP). The console has
 * no CreateWindowEx, no message queue and no GDI: the shell owns the CoreWindow and the
 * renderer presents into it (ps3recomp's rsx_uwp_window.h), so every path below is dead
 * there. They exist because the code that calls them is shared with the desktop build,
 * which is where they run.
 *
 * Each `__imp_<name>` is the import pointer a `__declspec(dllimport)` call goes through
 * (`call qword ptr [__imp_Name]`), so defining it beside a stub closes the link without
 * touching a call site. A stub returns 0 or does nothing, which is harmless where a path
 * did run: MessageBoxA on an error still leaves the log entry written before it.
 */

#define DES_UWP_STUB(name)                                    \
    static long long des_uwp_stub_##name(void) { return 0; }  \
    void* __imp_##name = (void*)&des_uwp_stub_##name

#include <stdio.h>

/* user32 and gdi32 */
DES_UWP_STUB(AdjustWindowRect);
DES_UWP_STUB(AdjustWindowRectEx);
DES_UWP_STUB(BeginPaint);
DES_UWP_STUB(CreateBitmap);
DES_UWP_STUB(CreateDIBSection);
DES_UWP_STUB(CreateFontIndirectW);
DES_UWP_STUB(CreateIconIndirect);
DES_UWP_STUB(CreateSolidBrush);
DES_UWP_STUB(CreateWindowExA);
DES_UWP_STUB(CreateWindowExW);
DES_UWP_STUB(DefWindowProcA);
DES_UWP_STUB(DefWindowProcW);
DES_UWP_STUB(DeleteObject);
DES_UWP_STUB(DestroyWindow);
DES_UWP_STUB(DispatchMessageA);
DES_UWP_STUB(DispatchMessageW);
DES_UWP_STUB(DisplayConfigGetDeviceInfo);
DES_UWP_STUB(EndPaint);
DES_UWP_STUB(EnumDisplaySettingsW);
DES_UWP_STUB(EnumWindows);
DES_UWP_STUB(FillRect);
DES_UWP_STUB(GetAsyncKeyState);
DES_UWP_STUB(GetClientRect);
DES_UWP_STUB(GetStockObject);
DES_UWP_STUB(IsWindow);
DES_UWP_STUB(RegisterClassA);
DES_UWP_STUB(UnregisterClassA);
DES_UWP_STUB(GetDC);
DES_UWP_STUB(GetDisplayConfigBufferSizes);
DES_UWP_STUB(GetDlgItem);
DES_UWP_STUB(GetForegroundWindow);
DES_UWP_STUB(GetMessageA);
DES_UWP_STUB(GetMonitorInfoW);
DES_UWP_STUB(GetSystemMetrics);
DES_UWP_STUB(SystemParametersInfoW);
DES_UWP_STUB(GetMessageW);
DES_UWP_STUB(GetMonitorInfoA);
DES_UWP_STUB(GetWindow);
DES_UWP_STUB(GetWindowLongA);
DES_UWP_STUB(GetWindowRect);
DES_UWP_STUB(GetWindowTextA);
DES_UWP_STUB(GetWindowTextW);
DES_UWP_STUB(GetWindowThreadProcessId);
DES_UWP_STUB(InvalidateRect);
DES_UWP_STUB(IsDialogMessageW);
DES_UWP_STUB(IsWindowVisible);
DES_UWP_STUB(IsZoomed);
DES_UWP_STUB(LoadCursorW);
DES_UWP_STUB(LoadIconA);
DES_UWP_STUB(LoadImageA);
DES_UWP_STUB(MessageBoxA);
DES_UWP_STUB(MonitorFromPoint);
DES_UWP_STUB(MonitorFromWindow);
DES_UWP_STUB(PeekMessageA);
DES_UWP_STUB(PostMessageA);
DES_UWP_STUB(PostMessageW);
DES_UWP_STUB(PostQuitMessage);
DES_UWP_STUB(QueryDisplayConfig);
DES_UWP_STUB(RegisterClassExA);
DES_UWP_STUB(RegisterClassExW);
DES_UWP_STUB(ReleaseDC);
DES_UWP_STUB(SendMessageW);
DES_UWP_STUB(SetBkMode);
DES_UWP_STUB(SetFocus);
DES_UWP_STUB(SetForegroundWindow);
DES_UWP_STUB(SetTextColor);
DES_UWP_STUB(SetWindowLongA);
DES_UWP_STUB(SetWindowPos);
DES_UWP_STUB(SetWindowTextA);
DES_UWP_STUB(ShowWindow);
DES_UWP_STUB(TextOutA);
DES_UWP_STUB(TranslateMessage);

/* Other desktop DLLs the shared runtime reaches for. An AppContainer refuses to load them
 * at all (avrt, setupapi, winmm), so the import symbol is what has to go. Pads come from
 * the shell (Windows.Gaming.Input), so the Sony HID enumeration through setupapi is dead
 * here; avrt only raises the audio thread's priority; winmm raises the timer resolution. */
DES_UWP_STUB(AvRevertMmThreadCharacteristics);
DES_UWP_STUB(AvSetMmThreadCharacteristicsW);
DES_UWP_STUB(AvSetMmThreadPriority);
DES_UWP_STUB(SetupDiDestroyDeviceInfoList);
DES_UWP_STUB(SetupDiEnumDeviceInterfaces);
DES_UWP_STUB(SetupDiGetClassDevsW);
DES_UWP_STUB(SetupDiGetDeviceInterfaceDetailW);
DES_UWP_STUB(timeBeginPeriod);
DES_UWP_STUB(timeEndPeriod);
/* wtsapi32 stays as it is: WindowsApp.lib carries it, so the session lock notification
 * keeps its real implementation. */

/* Two entry points the port expects from its wrapper UI, which the packaged build leaves
 * out (DES_UI=OFF: the wrapper UI is SDL, and there is no SDL on the console). The flip
 * hook is a test knob (DES_HANG_AT_FRAME); des_icon_render writes an icon file. */
/* Read by des_uwp_entry.cpp's heartbeat: a count that keeps rising while the guest is
 * presenting, which tells a black screen apart from a stopped title. */
volatile unsigned long long des_uwp_flips;

/* The wrapper UI (DES_UI=ON) defines this too (ui/src/report.cpp); weak, so a build that
 * links the UI takes the UI's. */
__attribute__((weak)) void des_report_flip_hook(void)
{
    /* Logged every 60 flips: a black screen then says which it is, a title presenting
     * frames nothing shows or one that never reached its first flip. */
    const unsigned long long n = ++des_uwp_flips;
    if ((n % 60ull) == 0ull) {
        printf("[flip] %llu\n", n);
    }
}
int des_icon_render(const char* game, const char* out)
{
    (void)game;
    (void)out;
    return 1;   /* nothing written */
}
