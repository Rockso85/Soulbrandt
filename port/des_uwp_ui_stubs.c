/* des_uwp_ui_stubs.c: __imp_ stubs for the wrapper UI's desktop-only imports.
 *
 * des_uwp_desktop_stubs.c closes the host half's user32 and gdi32 entry points. Linking
 * the wrapper UI adds imports from DLLs the console does not provide: advapi32, imm32,
 * setupapi, shell32, user32, winhttp, d3d11, dbghelp and wevtapi. They are reached only
 * from desktop paths (crash reports, the first Python download, the IME, driver-reset
 * queries), so a stub returning 0 is enough.
 */

/* Both forms: a dllimport call goes through __imp_<name>, and a call to a function whose
 * declaration is not dllimport binds <name> directly (dbghelp and shell32 are declared
 * that way). Either one resolves to the same stub. */
#define DES_UWP_STUB(name)                                       \
    static long long des_uwp_stub_##name(void) { return 0; }     \
    void* __imp_##name = (void*)&des_uwp_stub_##name;            \
    long long name(void) { return 0; }

/* ADVAPI32.dll */
DES_UWP_STUB(RegCloseKey);
DES_UWP_STUB(RegEnumValueW);
DES_UWP_STUB(RegGetValueA);
DES_UWP_STUB(RegOpenKeyExW);

/* IMM32.dll */
DES_UWP_STUB(ImmGetContext);
DES_UWP_STUB(ImmReleaseContext);
DES_UWP_STUB(ImmSetCandidateWindow);
DES_UWP_STUB(ImmSetCompositionWindow);

/* SETUPAPI.dll */
DES_UWP_STUB(SetupDiEnumDeviceInfo);
DES_UWP_STUB(SetupDiGetDevicePropertyW);
DES_UWP_STUB(SetupDiGetDeviceRegistryPropertyW);

/* SHELL32.dll */
DES_UWP_STUB(CommandLineToArgvW);
DES_UWP_STUB(SHCreateItemFromParsingName);
DES_UWP_STUB(SHGetKnownFolderPath);
DES_UWP_STUB(ShellExecuteW);

/* USER32.dll */
DES_UWP_STUB(ClientToScreen);
DES_UWP_STUB(ClipCursor);
DES_UWP_STUB(CloseClipboard);
DES_UWP_STUB(EmptyClipboard);
DES_UWP_STUB(EnumDisplayMonitors);
DES_UWP_STUB(EqualRect);
DES_UWP_STUB(GetClipCursor);
DES_UWP_STUB(GetClipboardData);
DES_UWP_STUB(GetCursorPos);
DES_UWP_STUB(GetKeyNameTextA);
DES_UWP_STUB(GetKeyState);
DES_UWP_STUB(GetKeyboardLayoutNameA);
DES_UWP_STUB(GetRawInputData);
DES_UWP_STUB(IsIconic);
DES_UWP_STUB(LoadIconW);
DES_UWP_STUB(MapVirtualKeyA);
DES_UWP_STUB(MessageBoxW);
DES_UWP_STUB(OpenClipboard);
DES_UWP_STUB(PeekMessageW);
DES_UWP_STUB(PostThreadMessageW);
DES_UWP_STUB(PtInRect);
DES_UWP_STUB(RegisterRawInputDevices);
DES_UWP_STUB(ReleaseCapture);
DES_UWP_STUB(ScreenToClient);
DES_UWP_STUB(SetCapture);
DES_UWP_STUB(SetClassLongPtrA);
DES_UWP_STUB(SetClipboardData);
DES_UWP_STUB(SetCursor);
DES_UWP_STUB(TrackMouseEvent);
DES_UWP_STUB(WindowFromPoint);

/* WINHTTP.dll */
DES_UWP_STUB(WinHttpCloseHandle);
DES_UWP_STUB(WinHttpConnect);
DES_UWP_STUB(WinHttpCrackUrl);
DES_UWP_STUB(WinHttpOpen);
DES_UWP_STUB(WinHttpOpenRequest);
DES_UWP_STUB(WinHttpQueryHeaders);
DES_UWP_STUB(WinHttpReadData);
DES_UWP_STUB(WinHttpReceiveResponse);
DES_UWP_STUB(WinHttpSendRequest);
DES_UWP_STUB(WinHttpSetOption);
DES_UWP_STUB(WinHttpSetTimeouts);

/* d3d11.dll */
DES_UWP_STUB(D3D11On12CreateDevice);

/* dbghelp.dll */
DES_UWP_STUB(MiniDumpWriteDump);
DES_UWP_STUB(StackWalk64);
DES_UWP_STUB(SymFromAddr);
DES_UWP_STUB(SymFunctionTableAccess64);
DES_UWP_STUB(SymGetLineFromAddr64);
DES_UWP_STUB(SymGetModuleBase64);
DES_UWP_STUB(SymInitializeW);
DES_UWP_STUB(SymRefreshModuleList);
DES_UWP_STUB(SymSetOptions);

/* wevtapi.dll */
DES_UWP_STUB(EvtClose);
DES_UWP_STUB(EvtCreateRenderContext);
DES_UWP_STUB(EvtNext);
DES_UWP_STUB(EvtQuery);
DES_UWP_STUB(EvtRender);

/* Added after generation: reached by RmlUi's Win32 platform helper once imm32 is no
 * longer linked. */
DES_UWP_STUB(ImmGetCompositionStringW);
DES_UWP_STUB(ImmNotifyIME);

/* Added after generation: version.dll is not on the list above because only
 * ui/src/shader_cache.cpp imports it, and its own import library is left out for the
 * package. */
DES_UWP_STUB(GetFileVersionInfoSizeW);
DES_UWP_STUB(GetFileVersionInfoW);
DES_UWP_STUB(VerQueryValueW);
