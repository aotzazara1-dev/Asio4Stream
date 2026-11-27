@echo off
setlocal EnableExtensions
title StreamASIO Installer (x64)

net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Requesting Administrator privileges...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

set "SRC_DLL=%~dp0build\Release\StreamASIO_x64.dll"
if not exist "%SRC_DLL%" set "SRC_DLL=%~dp0dist\StreamASIO_x64.dll"
set "DEST_DIR=%ProgramFiles%\StreamASIO"

echo ========================================================
echo   StreamASIO - Zero-Latency Hardware ASIO + Stream Tap
echo ========================================================
echo.

if not exist "%SRC_DLL%" (
    echo [ERROR] Built DLL not found at "%SRC_DLL%"
    pause
    exit /b 1
)

echo [1/2] Installing StreamASIO_x64.dll to "%DEST_DIR%"...
if not exist "%DEST_DIR%" mkdir "%DEST_DIR%"
copy /y "%SRC_DLL%" "%DEST_DIR%\StreamASIO_x64.dll" >nul
if %errorlevel% neq 0 (
    echo [ERROR] Could not copy DLL. Close any DAW using StreamASIO first.
    pause
    exit /b 1
)

echo [2/2] Registering 64-bit ASIO driver...
"%SystemRoot%\System32\regsvr32.exe" /s "%DEST_DIR%\StreamASIO_x64.dll"
if %errorlevel% neq 0 (
    echo [ERROR] regsvr32 failed with code %errorlevel%.
    pause
    exit /b 1
)

echo.
echo [OK] StreamASIO installed successfully!
echo      Open your DAW -^> Audio Settings -^> Select "StreamASIO"
echo      Click "Control Panel" to verify your Hardware ASIO and Stream Output Endpoint.
echo.
pause
exit /b 0
