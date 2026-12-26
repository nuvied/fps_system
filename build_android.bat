@echo off
setlocal

cd /d "%~dp0android"

echo =====================================================
echo   Black Commando: Iron Ops - Android Release APK Build
echo   Package: com.black.commando.iron.ops
echo =====================================================

set "GRADLE_CMD="
if exist "gradlew.bat" (
    set "GRADLE_CMD=gradlew.bat"
) else (
    where gradle >nul 2>&1
    if not errorlevel 1 (
        set "GRADLE_CMD=gradle"
    ) else (
        if exist "%USERPROFILE%\.gradle\wrapper\dists\gradle-8.7-bin" (
            for /r "%USERPROFILE%\.gradle\wrapper\dists\gradle-8.7-bin" %%F in (gradle.bat) do (
                if not defined GRADLE_CMD if exist "%%F" set "GRADLE_CMD=%%F"
            )
        )
        if not defined GRADLE_CMD if exist "%USERPROFILE%\.gradle\wrapper\dists" (
            for /r "%USERPROFILE%\.gradle\wrapper\dists" %%F in (gradle.bat) do (
                if not defined GRADLE_CMD if exist "%%F" set "GRADLE_CMD=%%F"
            )
        )
    )
)

if not defined GRADLE_CMD (
    echo [ERROR] Could not find gradlew.bat, gradle on PATH, or Gradle 8.7 in %USERPROFILE%\.gradle\wrapper\dists.
    pause
    exit /b 1
)

echo.
set "BUILD_VERSION="
set /p "BUILD_VERSION=Enter Build Version (e.g. 0.1.0) [default: 0.1.0]: "
if "%BUILD_VERSION%"=="" set "BUILD_VERSION=0.1.0"

:ask_code
set "BUILD_CODE="
set /p "BUILD_CODE=Enter Build Code (positive integer, e.g. 1) [default: 1]: "
if "%BUILD_CODE%"=="" set "BUILD_CODE=1"
echo %BUILD_CODE%| findstr /r "^[1-9][0-9]*$" >nul
if errorlevel 1 (
    echo [ERROR] Build Code must be a positive integer ^(e.g. 1, 2, 10^).
    goto ask_code
)

echo.
echo Using Gradle: "%GRADLE_CMD%"
echo Building Version: %BUILD_VERSION% (Code: %BUILD_CODE%)
call "%GRADLE_CMD%" assembleRelease "-PVERSION_NAME=%BUILD_VERSION%" "-PVERSION_CODE=%BUILD_CODE%"
if errorlevel 1 (
    echo [ERROR] Android APK build failed!
    pause
    exit /b 1
)

set "APK_PATH=%~dp0android\app\build\outputs\apk\release\app-release.apk"
echo.
echo =====================================================
echo   Android Release APK Built Successfully!
echo   Version: %BUILD_VERSION% (Code: %BUILD_CODE%)
echo   %APK_PATH%
echo =====================================================

set "FIREBASE_APP_ID=1:513967908061:android:7b85d304d1e2336378a734"

if /i "%~1"=="install" (
    echo Installing APK via adb...
    adb install -r "%APK_PATH%"
)

echo.
set "DO_UPLOAD="
set /p "DO_UPLOAD=Upload APK to Firebase App Distribution? (y/N): "
if /i not "%DO_UPLOAD%"=="y" goto done

where firebase >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Firebase CLI not found. Install it with: npm install -g firebase-tools
    echo         Then sign in with: firebase login
    goto done
)

set "FIREBASE_GROUPS="
set /p "FIREBASE_GROUPS=Enter Tester Group(s) (comma-separated) [default: home_testers]: "
if "%FIREBASE_GROUPS%"=="" set "FIREBASE_GROUPS=home_testers"

set "RELEASE_NOTES="
set /p "RELEASE_NOTES=Enter Release Notes [default: v%BUILD_VERSION% (Code %BUILD_CODE%)]: "
if "%RELEASE_NOTES%"=="" set "RELEASE_NOTES=v%BUILD_VERSION% (Code %BUILD_CODE%)"

echo.
echo Uploading to Firebase App Distribution...
if "%FIREBASE_GROUPS%"=="" (
    call firebase appdistribution:distribute "%APK_PATH%" --app "%FIREBASE_APP_ID%" --release-notes "%RELEASE_NOTES%"
) else (
    call firebase appdistribution:distribute "%APK_PATH%" --app "%FIREBASE_APP_ID%" --groups "%FIREBASE_GROUPS%" --release-notes "%RELEASE_NOTES%"
)

if errorlevel 1 (
    echo [ERROR] Firebase App Distribution upload failed!
) else (
    echo =====================================================
    echo   Uploaded to Firebase App Distribution Successfully!
    echo =====================================================
)

:done
if /i not "%~1"=="install" pause
endlocal
