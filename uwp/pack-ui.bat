@echo off
setlocal
set "ROOT=%~dp0"
set "SDK=C:\Program Files (x86)\Windows Kits\10"
set "SDKVER=10.0.26100.0"
set "UI=%ROOT%..\port\build_store_ui"
rem The decoders are fetched beside the desktop build's runtime (ps3recomp/build/ffmpeg-win64); the Store
rem build's runtime dir has none, so they come from there when the UI build has no copy of its own.
set "DECODERS=%ROOT%..\port\build_uwp"

rem The packaged host half, built with the wrapper UI linked in (DES_UI=ON).
copy /y "%UI%\des_host.dll" "%ROOT%layout\des_host.dll" || (echo [pack] missing des_host.dll & exit /b 1)
copy /y "%UI%\des_game.dll" "%ROOT%layout\des_game.dll" || (echo [pack] missing des_game.dll & exit /b 1)

rem The movie decoder the port loads beside its host (docs/110): des_copy_ffmpeg_dlls puts these
rem next to des_host.exe on the desktop, and the runtime opens them at run time. Without them every
rem movie is skipped: the opening and the endings have no picture (docs/110, issue #202).
rem libusb-1.0.dll goes with them (doc 110 section 4: FFmpeg's source builds beside the host).
if exist "%UI%\avcodec-62.dll" copy /y "%UI%\avcodec-62.dll" "%ROOT%layout\avcodec-62.dll"
if exist "%UI%\avutil-60.dll"  copy /y "%UI%\avutil-60.dll"  "%ROOT%layout\avutil-60.dll"
if exist "%UI%\libusb-1.0.dll" copy /y "%UI%\libusb-1.0.dll" "%ROOT%layout\libusb-1.0.dll"
if not exist "%ROOT%layout\avcodec-62.dll" if exist "%DECODERS%\avcodec-62.dll" copy /y "%DECODERS%\avcodec-62.dll" "%ROOT%layout\avcodec-62.dll"
if not exist "%ROOT%layout\avutil-60.dll"  if exist "%DECODERS%\avutil-60.dll"  copy /y "%DECODERS%\avutil-60.dll"  "%ROOT%layout\avutil-60.dll"
if not exist "%ROOT%layout\libusb-1.0.dll" if exist "%DECODERS%\libusb-1.0.dll" copy /y "%DECODERS%\libusb-1.0.dll" "%ROOT%layout\libusb-1.0.dll"
if exist "%ROOT%layout\avcodec-62.dll" (echo [pack] movie decoder in the package) else (echo [pack] no movie decoder found)

"%SDK%\bin\%SDKVER%\x64\makeappx.exe" pack /d "%ROOT%layout" /p "%ROOT%Soulbrandt.msix" /o
if errorlevel 1 exit /b 1
"%SDK%\bin\%SDKVER%\x64\signtool.exe" sign /fd SHA256 /f "%ROOT%SoulbrandtDev.pfx" /p soulbrandt "%ROOT%Soulbrandt.msix"
exit /b %errorlevel%
