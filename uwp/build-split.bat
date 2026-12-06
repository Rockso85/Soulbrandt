@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)

rem des_game.dll: the lifted game code, freestanding (no C runtime), loaded by the host.
rem des_host.exe: the host, the wrapper UI and the runtime.
cmake --build "%ROOT%..\port\build_uwp" --target des_game des_host --parallel 12
exit /b %errorlevel%
