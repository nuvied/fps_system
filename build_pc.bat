@echo off
setlocal

cd /d "%~dp0"

echo ============================================
echo   Black Commando: Iron Ops - PC Release Build
echo ============================================

if not exist "build\CMakeCache.txt" (
    echo [1/2] Configuring CMake ^(Visual Studio 18 2026 x64^)...
    cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DFPS_BUILD_EDITOR=ON
    if errorlevel 1 (
        echo [ERROR] CMake configure failed!
        pause
        exit /b 1
    )
)

echo [2/2] Building GameRuntime and MinimalEditor ^(Release^)...
cmake --build build --config Release --target GameRuntime MinimalEditor --parallel
if errorlevel 1 (
    echo [ERROR] PC build failed!
    pause
    exit /b 1
)

echo.
echo ============================================
echo   PC Build Succeeded!
echo   - build\GameRuntime\Release\GameRuntime.exe
echo   - build\MinimalEditor\Release\MinimalEditor.exe
echo ============================================

if /i "%~1"=="run" (
    start "" "build\GameRuntime\Release\GameRuntime.exe"
) else if /i "%~1"=="editor" (
    start "" "build\MinimalEditor\Release\MinimalEditor.exe"
) else (
    pause
)
endlocal
