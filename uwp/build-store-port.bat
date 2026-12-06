@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)

rem des_game.dll: the lifted game code, freestanding, loaded by des_host.dll.
rem des_host.dll: the host half for the packaged shell (DES_UWP), which the shell loads
rem with LoadPackagedLibrary and calls SoulbrandtUwpStart on.
rem -k 0: list every remaining incompatibility in one pass instead of the first.
rem Parallel 3: the lifted chunks (ppu_recomp_*.cpp) are single translation units large enough that
rem a dozen clang frontends at once runs the machine out of memory (LLVM ERROR: out of memory).
cmake --build "%ROOT%..\port\build_store" --target des_game des_uwp_host --parallel 3 -- -k 0
exit /b %errorlevel%
