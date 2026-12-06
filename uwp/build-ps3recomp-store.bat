@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)

set "CLANG=C:\Program Files\LLVM\bin\clang-cl.exe"

rem WindowsStore runtime for the console build.
rem
rem The runtime is built with clang-cl, the toolchain the desktop split build already uses, so the
rem lifted code's GNU extensions and __atomic_* builtins keep working unchanged.
rem
rem SDL3 is left out entirely: on Windows it is only ever the pads (PS3RECOMP_PAD_SDL3), and the
rem console reads pads through the WinRT GameInput backend instead (PAD_BACKEND_WINRT). Video on the
rem console comes from the shell's CoreWindow through the D3D12 backend, not from an SDL window.
rem That is also what keeps the store build off C++/CX (/ZW), which clang-cl cannot compile.
cmake -S "%ROOT%..\ps3recomp" -B "%ROOT%..\ps3recomp\build_store" -G Ninja ^
  -DCMAKE_SYSTEM_NAME=WindowsStore ^
  -DCMAKE_SYSTEM_VERSION=10.0.19041.0 ^
  -DCMAKE_C_COMPILER="%CLANG%" ^
  -DCMAKE_CXX_COMPILER="%CLANG%" ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded ^
  -DPS3RECOMP_GAME_SPLIT=ON ^
  -DPS3RECOMP_BUILD_TESTS=OFF ^
  -DPS3RECOMP_PAD_SDL3=OFF ^
  -DPS3RECOMP_RSX_HAL=OFF ^
  -DPS3RECOMP_RSX_HAL_SPV=OFF ^
  -DPS3RECOMP_RSX_HAL_VULKAN=OFF ^
  -DPS3RECOMP_FFMPEG_DOWNLOAD=OFF ^
  -DPS3RECOMP_FFMPEG_RUNTIME=OFF ^
  -DPS3RECOMP_UPNP=OFF
if errorlevel 1 exit /b 1

cmake --build "%ROOT%..\ps3recomp\build_store" --target ps3recomp_runtime --parallel 12
exit /b %errorlevel%
