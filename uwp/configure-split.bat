@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)

rem The split build is the shape a UWP package needs: the lifted code as a DLL the
rem host loads from its own folder (LoadPackagedLibrary once packaged), and the host
rem as the exe that owns the window. FREESTANDING keeps the DLL off the C runtime,
rem which is what lets it sit inside an AppContainer unchanged.
cmake -S "%ROOT%..\port" -B "%ROOT%..\port\build_uwp" -G Ninja ^
  -DCMAKE_C_COMPILER=clang-cl ^
  -DCMAKE_CXX_COMPILER=clang-cl ^
  -DCMAKE_BUILD_TYPE= ^
  -DCMAKE_CXX_FLAGS_DEBUG= ^
  -DCMAKE_C_FLAGS_DEBUG= ^
  -DDES_SPLIT=ON ^
  -DDES_SPLIT_FREESTANDING=ON ^
  -DPS3RECOMP_SPLIT_LIB="%ROOT%..\ps3recomp\build_split\ps3recomp_runtime.lib"
exit /b %errorlevel%
