@echo off
setlocal
echo ============================================================
echo   LiteVTuber - Android USB Face Tracker Setup
echo ============================================================
echo.
echo 1. On your Android phone, enable "USB Debugging":
echo    Settings ^> About Phone ^> tap Build Number 7x
echo    Settings ^> Developer Options ^> USB Debugging (ON)
echo 2. Plug your phone into your PC with a USB data cable.
echo 3. Make sure lite_vtuber.exe is running on your PC.
echo.

set "ADB_BIN=%~dp0adb.exe"
if not exist "%ADB_BIN%" (
    where adb >nul 2>nul
    if errorlevel 1 (
        echo [!] adb.exe not found next to this script or on PATH.
        pause
        exit /b 1
    )
    set "ADB_BIN=adb"
)

echo Forwarding phone localhost:8765 -^> PC localhost:8765 over USB...
"%ADB_BIN%" reverse tcp:8765 tcp:8765
if errorlevel 1 (
    echo.
    echo [!] No authorized Android phone detected.
    echo     Unlock your phone and tap "Allow USB debugging", then re-run this file.
    pause
    exit /b 1
)

echo.
echo [OK] USB tunnel is active!
echo      Open Chrome on your Android phone and go to:
echo      http://localhost:8765
echo.
pause
