@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo Could not initialize MSVC x64 environment.
    exit /b 1
)

echo Building LiteVTuber.exe (Native x64 C++ / OpenGL / WASAPI / WebSocket)...
rc.exe /nologo /fo app.res src\app.rc
if errorlevel 1 (
    echo Resource compile FAILED!
    exit /b 1
)
cl.exe /nologo /O2 /EHsc /std:c++17 /W3 /DUNICODE /D_UNICODE ^
    src\main.cpp app.res ^
    /Fe:LiteVTuber.exe ^
    /link /SUBSYSTEM:WINDOWS /MANIFEST:NO ^
    user32.lib gdi32.lib opengl32.lib gdiplus.lib dwmapi.lib ^
    ole32.lib ws2_32.lib bcrypt.lib psapi.lib winmm.lib shell32.lib winhttp.lib

if errorlevel 1 (
    echo Build FAILED!
    exit /b 1
)
del /q main.obj app.res 2>nul
echo Build SUCCESS: LiteVTuber.exe
