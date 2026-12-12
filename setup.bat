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
rem   2. installs aethelc.exe into build\output
rem   3. adds build\output to the user PATH, so `aethelc` works from any
rem      directory and still resolves <repo>\Library from its own location
rem   4. proves it by compiling an import CORE\String source from %TEMP%
rem
rem Every aethelc command below uses the canonical Windows forward-slash
rem argument spelling (/format:, /o:, /help).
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
set "NO_PATH=0"
set "REF=main"

:parse
if "%~1"=="" goto parsed
if /I "%~1"=="--force" (set "FORCE=1" & shift & goto parse)
if /I "%~1"=="--offline" (set "OFFLINE=1" & shift & goto parse)
if /I "%~1"=="--no-path" (set "NO_PATH=1" & shift & goto parse)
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

if not exist "%ROOT%\Library\Library.aecf" goto library_missing
if "%FORCE%"=="1" goto library_missing
echo Core library already installed: %ROOT%\Library
goto library_done

:library_missing
if "%OFFLINE%"=="1" (
    echo error: --offline was given but %ROOT%\Library is missing or incomplete
    goto fail
)
set "GIT_OK=0"
where git >nul 2>&1 && set "GIT_OK=1"
if "%GIT_OK%"=="1" goto library_git
echo git is not installed; using the GitHub zip fallback...
call :download_zip
if errorlevel 1 goto fail
goto library_ready

:library_git
echo Installing AELibrary (%REF%) with git...
set "GIT_TERMINAL_PROMPT=0"
git -c http.lowSpeedLimit=1000 -c http.lowSpeedTime=30 clone --depth 1 --single-branch --branch "%REF%" "%AELIB_URL%" "%TMPROOT%\AELibrary" >nul 2>&1
if not errorlevel 1 goto library_ready
echo warning: git clone failed; trying the GitHub zip fallback...
rmdir /s /q "%TMPROOT%\AELibrary" >nul 2>&1
call :download_zip
if errorlevel 1 goto fail

:library_ready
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
if not exist "%BIN%" goto compiler_missing
if "%FORCE%"=="1" goto compiler_missing
echo Compiler already installed: %BIN%
goto compiler_done

:compiler_missing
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

rem ---------------------------------------------------------------------------
rem Smoke test.  `/help` is the canonical Windows spelling; a binary blocked by
rem antivirus/Smart App Control cannot even print it.
rem ---------------------------------------------------------------------------
"%BIN%" /help >"%TMPROOT%\help.txt" 2>&1
set "HELP_RC=%ERRORLEVEL%"
findstr /C:"Aethelium Compiler" "%TMPROOT%\help.txt" >nul 2>&1
if not errorlevel 1 goto smoke_ok

echo.
echo error: the installed compiler could not start or does not look like aethelc.
echo.
echo This is usually antivirus or Smart App Control blocking the downloaded binary.
echo Choose one of these two options:
echo   1. Install a C toolchain ^(clang or gcc, make, nasm^) and build from source.
echo   2. Temporarily disable the antivirus real-time scan AND Smart App Control,
echo      then run setup.bat again.  Re-enable them afterwards.
echo.
echo setup.bat will now exit without changing anything else.
goto fail

:smoke_ok
if "%HELP_RC%"=="0" goto smoke_rc_ok
if "%HELP_RC%"=="1" goto smoke_rc_ok
echo warning: aethelc /help returned %HELP_RC%; the compiler may still work.
:smoke_rc_ok

call :install_path
if errorlevel 1 goto fail

call :verify_portable
if errorlevel 1 goto fail

echo.
echo Aethelium is ready.
echo   compiler: %BIN%
echo   library:  %ROOT%\Library
echo   PATH:     %BIN_DIR%
echo.
echo Next:
echo   aethelc your.ae /format:exe /o:your-app.exe
echo   import CORE\String
echo   rem [External] packages are declared in config.aecf

rmdir /s /q "%TMPROOT%" >nul 2>&1
endlocal
exit /b 0

rem ---------------------------------------------------------------------------
rem Add %BIN_DIR% to the persistent *user* PATH.  [Environment]::SetEnvironmentVariable
rem is used instead of setx because setx truncates PATH at 1024 characters and
rem rewrites REG_EXPAND_SZ values.  The current process PATH is updated too, so
rem the probe below runs through PATH exactly like a new terminal would.
rem ---------------------------------------------------------------------------
:install_path
if "%NO_PATH%"=="1" (
    echo Skipping PATH setup ^(--no-path^).
    exit /b 0
)
set "PS_DIR=%BIN_DIR:'=''%"
set "PS_ADD=$d='%PS_DIR%'.TrimEnd('\'); $p=[Environment]::GetEnvironmentVariable('Path','User'); if ([string]::IsNullOrEmpty($p)) { $p='' }; $parts=@($p.Split(';') | Where-Object { $_ -ne '' }); $found=$false; foreach ($x in $parts) { if ($x.TrimEnd('\') -ieq $d) { $found=$true } }; if (-not $found) { $parts += $d; [Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User'); Write-Output 'AETHELIUM_PATH_ADDED' } else { Write-Output 'AETHELIUM_PATH_PRESENT' }; $env:Path = $d + ';' + $env:Path"
powershell -NoProfile -ExecutionPolicy Bypass -Command "%PS_ADD%"
if errorlevel 1 (
    echo error: could not update the persistent user PATH.
    exit /b 1
)
set "PATH=%BIN_DIR%;%PATH%"
echo aethelc is on PATH: %BIN_DIR%
exit /b 0

rem ---------------------------------------------------------------------------
rem Prove the two properties a help check cannot: `aethelc` resolves through
rem PATH, and the compiler finds <root>\Library from an unrelated working
rem directory.  The probe is deleted afterwards.
rem ---------------------------------------------------------------------------
:verify_portable
set "PROBE=%TMPROOT%\portable-probe"
if not exist "%PROBE%" mkdir "%PROBE%" >nul 2>&1
> "%PROBE%\probe.ae" echo import CORE\String
>>"%PROBE%\probe.ae" echo @entry
>>"%PROBE%\probe.ae" echo func start^(^) : UInt64 {
>>"%PROBE%\probe.ae" echo     var b: [4]UInt8
>>"%PROBE%\probe.ae" echo     b[0] = 65 as UInt8
>>"%PROBE%\probe.ae" echo     b[1] = 66 as UInt8
>>"%PROBE%\probe.ae" echo     b[2] = 67 as UInt8
>>"%PROBE%\probe.ae" echo     b[3] = 0 as UInt8
>>"%PROBE%\probe.ae" echo     return Str/Len(^&b[0])
>>"%PROBE%\probe.ae" echo }
pushd "%PROBE%"
aethelc probe.ae /format:aetb /o:probe.aetb >"%TMPROOT%\probe.log" 2>&1
set "PROBE_RC=%ERRORLEVEL%"
popd
if not "%PROBE_RC%"=="0" goto probe_failed
if not exist "%PROBE%\probe.aetb" goto probe_no_artifact
echo Portable probe passed: aethelc resolves CORE from an unrelated directory.
exit /b 0

:probe_failed
echo error: the installed compiler could not build a CORE-importing source
echo        from an unrelated directory. Log:
type "%TMPROOT%\probe.log"
exit /b 1

:probe_no_artifact
echo error: the portable probe produced no artifact.
exit /b 1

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
echo   --no-path     Do not add the compiler directory to the user PATH
echo   --ref ^<ref^>   AELibrary git ref to clone ^(default: main^)
echo   -h, --help    Show this help
echo.
echo The compiler and core library are installed into this repository only.
echo After the install build\output is added to the user PATH, so `aethelc`
echo works from any directory and still resolves this repository's Library.
exit /b 0

:usage_error
call :usage
exit /b 2

:fail
rmdir /s /q "%TMPROOT%" >nul 2>&1
endlocal
exit /b 1
