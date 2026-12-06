@echo off
setlocal
set "ROOT=%~dp0"
set "SDK=C:\Program Files (x86)\Windows Kits\10"
set "SDKVER=10.0.26100.0"

call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)

if not exist "%ROOT%layout" mkdir "%ROOT%layout"
if not exist "%ROOT%layout\Assets" mkdir "%ROOT%layout\Assets"
if not exist "%ROOT%obj" mkdir "%ROOT%obj"

rem clang-cl, not cl /ZW: /ZW pulls vccorlib's CX main stub, which conflicts with wWinMain. The activation factory the
rem manifest's EntryPoint needs is written out in main.cpp instead (DllGetActivationFactory / DllCanUnloadNow).
clang-cl /nologo /std:c++20 /EHsc /MT /O2 /W3 ^
  /D_WIN32_WINNT=0x0A00 /DWINAPI_FAMILY=WINAPI_FAMILY_APP /DUNICODE /D_UNICODE ^
  /D_CRT_SECURE_NO_WARNINGS ^
  "/I%SDK%\Include\%SDKVER%\cppwinrt" ^
  "%ROOT%src\main.cpp" ^
  /link /SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup /MACHINE:x64 ^
  /out:"%ROOT%layout\Soulbrandt.exe" /Fo:"%ROOT%obj\\" ^
  WindowsApp.lib d3d12.lib dxgi.lib runtimeobject.lib
if errorlevel 1 (
  echo [build] FAILED
  exit /b 1
)

rem Only the exe, the manifest and the tile art belong in the package: drop any intermediates an earlier build left.
del /q "%ROOT%layout\*.obj" "%ROOT%layout\*.lib" "%ROOT%layout\*.exp" "%ROOT%layout\*.winmd" 2>nul

copy /y "%ROOT%AppxManifest.xml" "%ROOT%layout\AppxManifest.xml" >nul
rem The game, beside the exe: des_host.dll is the port's host half (the shell loads it with
rem LoadPackagedLibrary and calls SoulbrandtUwpStart), des_game.dll is the lifted game code it loads in
rem turn. Both come from build_store_ui, the DES_UI=ON build; the pair in build_store is older and lacks
rem the pipeline prebuild and the shader-cache probe, which leaves the title compiling pipelines on demand
rem at a few frames a second.
copy /y "%ROOT%..\port\build_store_ui\des_host.dll" "%ROOT%layout\des_host.dll" || (echo [build] missing des_host.dll & exit /b 1)
copy /y "%ROOT%..\port\build_store_ui\des_game.dll" "%ROOT%layout\des_game.dll" || (echo [build] missing des_game.dll & exit /b 1)
rem The runtime compiles the RSX shaders at run time with D3DCompile, which lives in d3dcompiler_47.dll.
rem UWP does not ship it in the system, so the package carries the SDK's Microsoft-signed copy.
copy /y "%SDK%\Redist\D3D\x64\d3dcompiler_47.dll" "%ROOT%layout\d3dcompiler_47.dll" || (echo [build] missing d3dcompiler_47.dll & exit /b 1)
if exist "%ROOT%assets" xcopy /y /e /q "%ROOT%assets" "%ROOT%layout\Assets\" >nul

"%SDK%\bin\%SDKVER%\x64\makeappx.exe" pack /d "%ROOT%layout" /p "%ROOT%Soulbrandt.msix" /o
if errorlevel 1 exit /b 1

rem Signed with the dev certificate the console trusts (make-cert.ps1): an unsigned package is refused
rem by the deployment API with 0x800B0100 (no signature).
"%SDK%\bin\%SDKVER%\x64\signtool.exe" sign /fd SHA256 /f "%ROOT%SoulbrandtDev.pfx" /p soulbrandt "%ROOT%Soulbrandt.msix"
exit /b %errorlevel%
