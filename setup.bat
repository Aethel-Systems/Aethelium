@echo off
rem Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
rem
rem This program is free software: you can redistribute it and/or modify
rem it under the terms of the GNU General Public License as published by
rem the Free Software Foundation, either version 3 of the License, or
rem (at your option) any later version.
rem
rem This program is distributed in the hope that it will be useful,
rem but WITHOUT ANY WARRANTY; without even the implied warranty of
rem MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
rem GNU General Public License for more details.
rem
rem You should have received a copy of the GNU General Public License
rem along with this program. If not, see <https://www.gnu.org/licenses/>.
rem ===========================================================================
rem Aethelium portable setup (Windows)
rem
rem Turns this source checkout into a usable toolchain:
rem   1. installs the AELibrary core checkout at <repo>\Library
rem   2. downloads the latest aethelc.exe release into build\output
rem
rem English-only.  It does not build the compiler by default.
rem ===========================================================================
setlocal EnableExtensions EnableDelayedExpansion

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
if not defined AETHELIUM_AELIB_URL set "AETHELIUM_AELIB_URL=https://github.com/Aethel-Systems/AELibrary.git"
if not defined AETHELIUM_RELEASE_BASE set "AETHELIUM_RELEASE_BASE=https://github.com/Aethel-Systems/Aethelium/releases/latest/download"
set "AELIB_URL=%AETHELIUM_AELIB_URL%"
set "AELIB_ZIP=https://codeload.github.com/Aethel-Systems/AELibrary/zip"
set "RELEASE_BASE=%AETHELIUM_RELEASE_BASE%"
set "BIN_DIR=%ROOT%\build\output"
set "BIN=%BIN_DIR%\aethelc.exe"
set "TMPROOT=%TEMP%\aethelium-setup-%RANDOM%%RANDOM%"

set "FORCE=0"
set "OFFLINE=0"
set "REF=main"

:parse
if "%~1"=="" goto parsed
if /I "%~1"=="--force" (set "FORCE=1" & shift & goto parse)
if /I "%~1"=="--offline" (set "OFFLINE=1" & shift & goto parse)
if /I "%~1"=="--ref" goto parse_ref
if /I "%~1"=="-h" goto usage
if /I "%~1"=="--help" goto usage
echo error: unknown option "%~1"
goto usage_error
:parse_ref
shift
if "%~1"=="" (echo error: --ref needs a value & exit /b 2)
set "REF=%~1"
shift
goto parse

:parsed
set "AELIB_ZIP=%AELIB_ZIP%/%REF%"

if not exist "%TMPROOT%" mkdir "%TMPROOT%" >nul 2>&1

if exist "%ROOT%\Library\Library.aecf" if "%FORCE%"=="0" (
    echo Core library already installed: %ROOT%\Library
    goto library_done
)
if "%OFFLINE%"=="1" (
    echo error: --offline was given but %ROOT%\Library is missing or incomplete
    goto fail
)

set "GIT_OK=0"
where git >nul 2>&1 && set "GIT_OK=1"
if "%GIT_OK%"=="1" (
    echo Installing AELibrary (%REF%) with git...
    set "GIT_TERMINAL_PROMPT=0"
    git -c http.lowSpeedLimit=1000 -c http.lowSpeedTime=30 clone --depth 1 --single-branch --branch "%REF%" "%AELIB_URL%" "%TMPROOT%\AELibrary" >nul 2>&1
    if errorlevel 1 (
        echo warning: git clone failed; trying the GitHub zip fallback...
        rmdir /s /q "%TMPROOT%\AELibrary" >nul 2>&1
        call :download_zip
        if errorlevel 1 goto fail
    )
) else (
    echo git is not installed; using the GitHub zip fallback...
    call :download_zip
    if errorlevel 1 goto fail
)

if not exist "%TMPROOT%\AELibrary\Library.aecf" (
    echo error: the downloaded AELibrary has no Library.aecf
    goto fail
)
if exist "%ROOT%\Library" rmdir /s /q "%ROOT%\Library" >nul 2>&1
move /y "%TMPROOT%\AELibrary" "%ROOT%\Library" >nul
if errorlevel 1 (
    echo error: could not move the core library into %ROOT%\Library
    goto fail
)
echo Core library installed: %ROOT%\Library
:library_done

if not exist "%BIN_DIR%" mkdir "%BIN_DIR%" >nul 2>&1
if exist "%BIN%" if "%FORCE%"=="0" (
    echo Compiler already installed: %BIN%
    goto compiler_done
)
if "%OFFLINE%"=="1" (
    echo error: --offline was given but %BIN% is missing
    goto fail
)

echo Downloading the latest aethelc.exe release...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "try { Invoke-WebRequest -UseBasicParsing -Uri '%RELEASE_BASE%/aethelc.exe' -OutFile '%TMPROOT%\aethelc.exe' } catch { exit 1 }"
if errorlevel 1 (
    echo error: could not download %RELEASE_BASE%/aethelc.exe
    echo        Check the network, or the release asset name.
    goto fail
)
if exist "%BIN%" attrib -R "%BIN%" >nul 2>&1
move /y "%TMPROOT%\aethelc.exe" "%BIN%" >nul
if errorlevel 1 (
    echo error: could not move aethelc.exe into %BIN_DIR%
    goto fail
)
echo Compiler installed: %BIN%
:compiler_done

rem Smoke test.  A blocked/blocked-by-AV binary usually cannot even print help.
"%BIN%" --help >"%TMPROOT%\help.txt" 2>&1
set "HELP_RC=%ERRORLEVEL%"
findstr /C:"Aethelium Compiler" "%TMPROOT%\help.txt" >nul 2>&1
if errorlevel 1 (
    echo.
    echo error: the installed compiler could not start or does not look like aethelc.
    echo.
    echo This is usually antivirus or Smart App Control blocking the downloaded binary.
    echo Choose one of these two options:
    echo   1. Install a C toolchain (clang or gcc, make, nasm) and build from source.
    echo   2. Temporarily disable the antivirus real-time scan AND Smart App Control,
    echo      then run setup.bat again.  Re-enable them afterwards.
    echo.
    echo setup.bat will now exit without changing anything else.
    goto fail
)
if not "%HELP_RC%"=="0" if not "%HELP_RC%"=="1" (
    echo warning: aethelc --help returned %HELP_RC%; the compiler may still work.
)

echo.
echo Aethelium is ready.
echo   compiler: %BIN%
echo   library:  %ROOT%\Library
echo.
echo Next:
echo   "%BIN%" your.ae --format exe -o your-app.exe
echo   import CORE\String
echo   rem [External] packages are declared in config.aecf

rmdir /s /q "%TMPROOT%" >nul 2>&1
endlocal
exit /b 0

:download_zip
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "try { Invoke-WebRequest -UseBasicParsing -Uri '%AELIB_ZIP%' -OutFile '%TMPROOT%\aelibrary.zip'; Expand-Archive -Force -Path '%TMPROOT%\aelibrary.zip' -DestinationPath '%TMPROOT%\unzip'; $d = Get-ChildItem -Directory '%TMPROOT%\unzip' | Select-Object -First 1; if (-not $d) { exit 1 }; Move-Item -Force $d.FullName '%TMPROOT%\AELibrary' } catch { exit 1 }"
if errorlevel 1 (
    echo error: could not download or extract the AELibrary zip
    exit /b 1
)
exit /b 0

:usage
echo Aethelium portable setup
echo.
echo Usage: setup.bat [options]
echo.
echo Options:
echo   --force       Reinstall Library and aethelc.exe even if present
echo   --offline     Do not touch the network; require existing Library and binary
echo   --ref ^<ref^>   AELibrary git ref to clone (default: main)
echo   -h, --help    Show this help
echo.
echo The compiler and core library are installed into this repository only.
exit /b 0

:usage_error
call :usage
exit /b 2

:fail
rmdir /s /q "%TMPROOT%" >nul 2>&1
endlocal
exit /b 1
