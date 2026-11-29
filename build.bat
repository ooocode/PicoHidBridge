@echo off
setlocal enabledelayedexpansion

rem ===========================================================================
rem  Pico HID Bridge - build and upload
rem
rem  Usage:
rem    build.bat            compile + upload (auto-detect COM port)
rem    build.bat compile    compile only
rem    build.bat COM7       upload to a specific port
rem    build.bat -h         help
rem
rem  Environment:
rem    PICO_BOARD=2w        build for Pico 2 W (default: Pico W)
rem ===========================================================================

cd /d "%~dp0"

set "SKETCH_DIR=%~dp0"
set "SKETCH_DIR=%SKETCH_DIR:~0,-1%"
set "CLI=%~dp0tools\arduino-cli.exe"
set "OUT=%~dp0build_picow"

if not exist "%CLI%" (
    echo [ERROR] tools\arduino-cli.exe not found
    echo         Download from https://github.com/arduino/arduino-cli/releases
    exit /b 1
)

if /i "%PICO_BOARD%"=="2w" (
    set "FQBN=rp2040:rp2040:rpipico2w:usbstack=picosdk,ipbtstack=ipv4only,flash=4194304_0"
    set "BOARD_NAME=Pico 2 W"
) else (
    set "FQBN=rp2040:rp2040:rpipicow:usbstack=picosdk,ipbtstack=ipv4only,flash=2097152_0"
    set "BOARD_NAME=Pico W"
)

set "DO_UPLOAD=1"
set "PORT="

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="compile" set "DO_UPLOAD=0"
if /i "%~1"=="-c"      set "DO_UPLOAD=0"
if /i "%~1"=="-h"      goto help
if /i "%~1"=="--help"  goto help
echo %~1 | findstr /i "^COM[0-9]" >nul
if not errorlevel 1 set "PORT=%~1"
shift
goto parse
:parsed

rem ---------------------------------------------------------------------------
rem  Make sure the core is patched. AP+STA needs it; without the patch the
rem  firmware still builds but only STA works and the hotspot never appears.
rem  The script is idempotent, so running it every build is cheap.
rem ---------------------------------------------------------------------------
echo.
echo === Prepare core ===
call "%SKETCH_DIR%\tools\core_patch\apply_core_patch.bat"
if errorlevel 1 (
    echo.
    echo [FAILED] core patch step failed - see messages above
    exit /b 1
)

echo.
echo === Compile %BOARD_NAME% ===
echo FQBN: %FQBN%
echo.

"%CLI%" compile --fqbn "%FQBN%" --output-dir "%OUT%" "%SKETCH_DIR%"
if errorlevel 1 (
    echo.
    echo [FAILED] compile error
    exit /b 1
)

if "%DO_UPLOAD%"=="0" (
    echo.
    echo [OK] firmware: %OUT%\PicoHidBridge.ino.uf2
    exit /b 0
)

rem Auto-detect the port. Dump board list to a temp file, then let PowerShell
rem read it -- avoids all the cmd/PowerShell quoting headaches.
if "%PORT%"=="" (
    set "PORTJSON=%TEMP%\picohid_ports.json"
    "%CLI%" board list --format json > "!PORTJSON!" 2>nul
    for /f "usebackq delims=" %%P in (`powershell -NoProfile -Command ^
        "$j = Get-Content '!PORTJSON!' -Raw | ConvertFrom-Json; $p = $j.detected_ports | Where-Object { $_.port.address -match '^COM' }; $rpi = $p | Where-Object { $_.port.properties.vid -eq '2E8A' }; if ($rpi) { $rpi[0].port.address } elseif ($p) { $p[0].port.address }"`) do (
        if "!PORT!"=="" set "PORT=%%P"
    )
    del "!PORTJSON!" >nul 2>&1
)

if "%PORT%"=="" (
    echo.
    echo [FAILED] no serial port found
    echo         1. check Pico is plugged in
    echo         2. or specify manually: build.bat COM7
    exit /b 1
)

echo.
echo === Upload to %PORT% ===
"%CLI%" upload -p %PORT% --fqbn "%FQBN%" --input-dir "%OUT%" "%SKETCH_DIR%"
if errorlevel 1 (
    echo.
    echo [FAILED] upload error
    echo         try: hold BOOT button while plugging in USB, then rerun
    exit /b 1
)

echo.
echo [OK] uploaded to %PORT%
exit /b 0

:help
echo.
echo Pico HID Bridge build script
echo.
echo   build.bat            compile + upload (auto-detect port)
echo   build.bat compile    compile only
echo   build.bat COM7       upload to specific port
echo   build.bat -h         this help
echo.
echo Environment:
echo   PICO_BOARD=2w        build for Pico 2 W (default Pico W)
echo.
echo Output: build_picow\PicoHidBridge.ino.uf2
exit /b 0
