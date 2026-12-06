@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)

rem WindowsStore puts the toolchain in store mode (WINAPI_FAMILY=APP, store CRT).
rem DES_UI=OFF drops the wrapper UI, whose 1000 SDL references are all desktop window handling.
cmake -S "%ROOT%..\port" -B "%ROOT%..\port\build_store" -G Ninja ^
  -DCMAKE_SYSTEM_NAME=WindowsStore ^
  -DCMAKE_SYSTEM_VERSION=10.0.19041.0 ^
  -DCMAKE_C_COMPILER=clang-cl ^
  -DCMAKE_CXX_COMPILER=clang-cl ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded ^
  -DDES_UI=OFF ^
  -DDES_SPLIT=ON ^
  -DDES_SPLIT_FREESTANDING=ON ^
  -DDES_UWP=ON ^
  -DDES_RSX_HAL=OFF ^
  -DPS3RECOMP_BUILD_DIR="%ROOT%..\ps3recomp\build_store" ^
  -DPS3RECOMP_SPLIT_LIB="%ROOT%..\ps3recomp\build_store\ps3recomp_runtime.lib"
exit /b %errorlevel%
