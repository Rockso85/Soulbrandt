@echo off
setlocal
set "ROOT=%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo error: vcvars64.bat failed
  exit /b 1
)
cd /d "%ROOT%..\port\build_store" || (echo error: no build_store & exit /b 1)
rem -k 0: keep going after a failure, so one pass lists every WindowsStore
rem incompatibility in the port instead of the first one.
cmake --build . --target des_host --parallel 12 -- -k 0
exit /b %errorlevel%
