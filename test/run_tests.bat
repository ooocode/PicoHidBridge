@echo off
rem ===========================================================================
rem  HidProtocol unit tests -- one-shot build + run (ASCII only on purpose:
rem  cmd.exe parses .bat in the OEM codepage and would mangle UTF-8 comments)
rem
rem  usage:
rem    test\run_tests.bat          build + run tests
rem    test\run_tests.bat mut      also run mutation checks (~1 min)
rem
rem  Requires Visual Studio 2022+ C++ toolchain (cl.exe).
rem  HidProtocol is pure logic with no RP2040 dependency, so it compiles on
rem  the host -- far faster than arduino-cli and easy to wire into CI.
rem ===========================================================================
setlocal

cd /d "%~dp0"

set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo [ERROR] vcvars64.bat not found.
    echo         Install Visual Studio 2022 with the C++ desktop workload.
    exit /b 1
)

echo === build ===
if not exist obj mkdir obj
call "%VCVARS%" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] failed to initialize MSVC environment
    exit /b 1
)

cl /nologo /utf-8 /std:c++17 /EHsc /W4 /I. /Ishim /D_CRT_SECURE_NO_WARNINGS ^
   /Fe:run_tests.exe /Fo:obj\ ^
   _main.cpp test_parse_basic.cpp test_parse_keyboard.cpp ^
   test_parse_mouse.cpp test_parse_text.cpp test_parse_contract.cpp ^
   test_lookup.cpp ..\HidProtocol.cpp
if errorlevel 1 (
    echo.
    echo [FAILED] compile error
    exit /b 1
)

echo.
echo === run ===
.\run_tests.exe
if errorlevel 1 (
    echo.
    echo [FAILED] tests failed
    exit /b 1
)

if /i "%~1"=="mut" (
    echo.
    echo === mutation check ===
    python -I mutation_check.py
    if errorlevel 1 exit /b 1
)

echo.
echo [OK] all green
exit /b 0
