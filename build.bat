@echo off
setlocal
cd /d "%~dp0"
set "PATH=C:\msys64\ucrt64\bin;%PATH%"

windres app.rc -O coff -o app.res || exit /b 1

g++ -std=c++17 -O2 -municode -mwindows -static main.cpp app.res -o GPUToggle.exe -lsetupapi -lcfgmgr32 -lole32 -lshell32 -luser32 -ladvapi32 || exit /b 1

echo.
echo Successfully built GPUToggle.exe
pause