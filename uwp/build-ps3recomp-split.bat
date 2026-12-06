@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)

rem Same settings as the working build/ (Release, RSX HAL on), plus GAME_SPLIT so the
rem split build's des_game.dll and des_host.exe share one runtime library.
cmake -S "%ROOT%..\ps3recomp" -B "%ROOT%..\ps3recomp\build_split" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER=clang-cl ^
  -DCMAKE_CXX_COMPILER=clang-cl ^
  -DPS3RECOMP_GAME_SPLIT=ON ^
  -DPS3RECOMP_BUILD_TESTS=OFF ^
  -DPS3RECOMP_RSX_HAL=ON ^
  -DPS3RECOMP_RSX_HAL_SPV=ON ^
  -DPS3RECOMP_RSX_HAL_VULKAN=ON ^
  -DPS3RECOMP_FFMPEG_DOWNLOAD=ON ^
  -DPS3RECOMP_UPNP=ON
if errorlevel 1 exit /b 1

cmake --build "%ROOT%..\ps3recomp\build_split" --target ps3recomp_runtime --parallel 12
exit /b %errorlevel%
