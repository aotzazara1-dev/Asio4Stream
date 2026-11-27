@echo off
setlocal EnableExtensions
title StreamASIO Uninstaller (x64)

net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Requesting Administrator privileges...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

set "DEST_DIR=%ProgramFiles%\StreamASIO"

echo ========================================================
echo   StreamASIO Uninstaller
echo ========================================================
echo.

if exist "%DEST_DIR%\StreamASIO_x64.dll" (
    echo [1/2] Unregistering StreamASIO...
    "%SystemRoot%\System32\regsvr32.exe" /u /s "%DEST_DIR%\StreamASIO_x64.dll"
)

echo [2/2] Removing files...
if exist "%DEST_DIR%" rmdir /s /q "%DEST_DIR%"

echo.
echo [OK] StreamASIO uninstalled.
echo.
pause
exit /b 0
