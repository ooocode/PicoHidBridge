@echo off
rem ===========================================================================
rem  arduino-pico core -- AP+STA patch
rem
rem  Double-click, or let build.bat call it. No arguments.
rem
rem  Checks whether the core is patched. If not, backs up the original and
rem  patches it. If already patched, does nothing.
rem
rem  To undo: copy backup\cyw43_wrappers.cpp.orig over the core file
rem  (%LOCALAPPDATA%\Arduino15\packages\rp2040\hardware\rp2040\4.7.1\cores\rp2040\cyw43_wrappers.cpp)
rem
rem  NOTE: ASCII only, CRLF line endings. cmd.exe mis-parses UTF-8 and LF.
rem ===========================================================================
setlocal enabledelayedexpansion

set "HERE=%~dp0"
set "TARGET=%LOCALAPPDATA%\Arduino15\packages\rp2040\hardware\rp2040\4.7.1\cores\rp2040\cyw43_wrappers.cpp"
set "BACKUP=%HERE%backup\cyw43_wrappers.cpp.orig"
set "MARKER=__cyw43NetifAP"

if not exist "%TARGET%" (
    echo [ERROR] arduino-pico 4.7.1 core not found:
    echo         %TARGET%
    exit /b 1
)

findstr /c:"%MARKER%" "%TARGET%" >nul 2>&1
if not errorlevel 1 (
    echo [OK] core already patched
    exit /b 0
)

if not exist "%HERE%backup" mkdir "%HERE%backup"
if not exist "%BACKUP%" (
    copy /y "%TARGET%" "%BACKUP%" >nul
    if errorlevel 1 (
        echo [ERROR] backup failed: %BACKUP%
        exit /b 1
    )
    echo [OK] backed up original core
)

where patch >nul 2>&1
if errorlevel 1 (
    echo [ERROR] patch.exe not found.
    echo         C:\Windows\System32\patch.exe cannot read unified diff.
    echo         Install Git for Windows, it ships a working GNU patch.
    exit /b 1
)

patch --forward --batch "%TARGET%" < "%HERE%ap_sta.patch"
if errorlevel 1 (
    echo [ERROR] patch failed. Core file may have been edited.
    echo         Restore from backup\cyw43_wrappers.cpp.orig and retry.
    exit /b 1
)

findstr /c:"%MARKER%" "%TARGET%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] patch ran but marker missing. Do not trust this build.
    exit /b 1
)

echo [OK] core patched
exit /b 0
