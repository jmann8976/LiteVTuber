@echo off
if "%~1"=="" (
    echo Usage: release.bat ^<version^> [owner/repo] [-Publish]
    echo Example: release.bat 1.2.0
    exit /b 1
)
set "VER=%~1"
if "%~2"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0release.ps1" -Version "%VER%"
) else if /I "%~2"=="-Publish" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0release.ps1" -Version "%VER%" -Publish
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0release.ps1" -Version "%VER%" -Repo "%~2" %~3
)
