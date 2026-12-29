@echo off
rem ============================================================
rem  build.bat - build C/C++ with Visual Studio from any folder
rem  Finds the newest VS via vswhere, loads the Developer Command
rem  Prompt environment (VsDevCmd.bat) and compiles with cl.exe in
rem  the directory you ran it from. Builds x64 AND x86 by default.
rem
rem  Usage:  build [files...] [-d] [-x64] [-x86] [-o name] [-r]
rem    (no files)  compile every *.cpp in the current folder
rem    -d          debug build (/Od /Zi) instead of release (/O2)
rem    -x64        build only the 64-bit exe   (name.exe)
rem    -x86        build only the 32-bit exe   (name_x86.exe)
rem                (no arch flag = build both)
rem    -o name     output name (default: first file / folder name)
rem    -r          run the exe after a successful build (x64 if built)
rem    -h          help
rem ============================================================
setlocal EnableDelayedExpansion

set "SRC_DIR=%CD%"
set "DO64="
set "DO86="
set "DEBUG="
set "RUN="
set "OUT="
set "FILES="

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="-h"   goto help
if /i "%~1"=="/?"   goto help
if /i "%~1"=="-d"   set "DEBUG=1" & shift & goto parse
if /i "%~1"=="-r"   set "RUN=1" & shift & goto parse
if /i "%~1"=="-x64" set "DO64=1" & shift & goto parse
if /i "%~1"=="-x86" set "DO86=1" & shift & goto parse
if /i "%~1"=="-o"   set "OUT=%~2" & shift & shift & goto parse
if not defined OUT_FROM_FILE set "OUT_FROM_FILE=%~n1"
set FILES=!FILES! "%~1"
shift
goto parse

:parsed
if not defined DO64 if not defined DO86 (
    set "DO64=1"
    set "DO86=1"
)
if not defined FILES (
    dir /b "%SRC_DIR%\*.cpp" >nul 2>&1
    if errorlevel 1 (
        echo build: no source files given and no *.cpp in %SRC_DIR%
        exit /b 2
    )
    set "FILES=*.cpp"
    for %%I in (.) do set "OUT_FROM_FILE=%%~nxI"
)
if not defined OUT set "OUT=!OUT_FROM_FILE!"

if defined DEBUG (
    set "OPTS=/Od /Zi /MTd /DDEBUG /D_DEBUG"
) else (
    set "OPTS=/O2 /MT /DNDEBUG"
)

rem ---- locate Visual Studio (any version, newest first)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
set "VSROOT="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT goto novs

echo [build] %VSROOT%

rem ---- one isolated environment per architecture
set "FAILED=0"
if defined DO64 call :buildarch x64 "%OUT%.exe" || set "FAILED=1"
if defined DO86 call :buildarch x86 "%OUT%_x86.exe" || set "FAILED=1"

echo.
if "%FAILED%"=="1" (
    echo [build] ONE OR MORE BUILDS FAILED
    exit /b 1
)
set "RUNEXE=%OUT%_x86.exe"
if defined DO64 set "RUNEXE=%OUT%.exe"
if defined DO64 echo [build] OK: %SRC_DIR%\%OUT%.exe
if defined DO86 echo [build] OK: %SRC_DIR%\%OUT%_x86.exe
if defined RUN "%SRC_DIR%\%RUNEXE%"
exit /b %ERRORLEVEL%

rem ------------------------------------------------------------
rem  :buildarch <x64|x86> <output exe>
rem  setlocal keeps the VsDevCmd environment of one architecture
rem  from leaking into the next one.
rem ------------------------------------------------------------
:buildarch
setlocal EnableDelayedExpansion
set "ARCH=%~1"
set "EXE=%~2"
echo.
echo [build] ===== %ARCH% =====

set "VSCMD_START_DIR=%SRC_DIR%"
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=%ARCH% -host_arch=x64 -no_logo >nul
if errorlevel 1 (
    echo [build] VsDevCmd.bat failed for %ARCH%
    exit /b 1
)
cd /d "%SRC_DIR%"

set "OBJ=build\%ARCH%"
if not exist "%OBJ%" mkdir "%OBJ%"

set "RES="
if exist "%SRC_DIR%\gbm.rc" (
    echo [build] rc gbm.rc -^> %OBJ%\gbm.res
    rc /nologo /fo"%OBJ%\gbm.res" "%SRC_DIR%\gbm.rc"
    if errorlevel 1 (
        echo [build] RESOURCE COMPILE FAILED ^(%ARCH%^)
        exit /b 1
    )
    set "RES=%OBJ%\gbm.res"
)

echo [build] cl %ARCH% %OPTS% -^> %EXE%
cl /nologo /EHsc /W4 %OPTS% /Fo"%OBJ%\\" /Fd"%OBJ%\\" /Fe"%EXE%" !FILES! !RES!
if errorlevel 1 (
    echo [build] BUILD FAILED ^(%ARCH%^)
    exit /b 1
)
exit /b 0

:novs
echo build: Visual Studio with the C++ workload was not found.
echo        Install "Desktop development with C++" from the VS Installer.
exit /b 1

:help
for /f "tokens=1* delims=:" %%A in ('findstr /b "rem  " "%~f0"') do echo %%B
exit /b 0
