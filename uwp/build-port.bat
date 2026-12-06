@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)
cmake -S "%ROOT%..\port" -B "%ROOT%..\port\build" -G Ninja ^
  -DCMAKE_C_COMPILER=clang-cl ^
  -DCMAKE_CXX_COMPILER=clang-cl ^
  -DCMAKE_BUILD_TYPE= ^
  -DCMAKE_CXX_FLAGS_DEBUG= ^
  -DCMAKE_C_FLAGS_DEBUG=
if errorlevel 1 exit /b 1
cmake --build "%ROOT%..\port\build" --target des_boot --parallel 12
exit /b %errorlevel%
