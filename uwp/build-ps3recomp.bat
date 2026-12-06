@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)
cmake --build "%ROOT%..\ps3recomp\build" ^
  --target ps3recomp_runtime rsx_shader_precompile ^
  --parallel 12
exit /b %errorlevel%
