@echo off

rem Usage: BuildRelease.bat [BUILD_PRESET] [CONFIGURE_PRESET]
rem Configure runs automatically when build\<CONFIGURE_PRESET>\CMakeCache.txt
rem is missing. CONFIGURE_PRESET defaults to BUILD_PRESET. One-click wrappers:
rem BuildDev.bat, BuildDevFast.bat, BuildPR.bat, BuildDebug.bat.

set "preset=ALL"
if NOT "%~1" == "" (
    set "preset=%~1"
)
set "configpreset=%preset%"
if NOT "%~2" == "" (
    set "configpreset=%~2"
)

echo Running build preset %preset% (configure preset %configpreset%)
if "%preset%" == "ALL" echo TIP: use 'BuildDevFast.bat' for fast warm iteration (Ninja, no LTO, no packaging)

rem Ninja presets need cl.exe on PATH; VS-generator presets still need
rem cmake.exe on PATH (VS ships its own under Common7). Bootstrap the VS x64
rem environment via vswhere whenever either is missing in a plain shell.
set "NEED_VSENV="
if NOT "%configpreset%" == "Dev-Fast" goto :checkcmake
where cl >nul 2>&1
if ERRORLEVEL 1 set "NEED_VSENV=1"
:checkcmake
where cmake >nul 2>&1
if ERRORLEVEL 1 set "NEED_VSENV=1"
if NOT defined NEED_VSENV goto :skipvsenv
echo Locating Visual Studio for the toolchain...
rem Read vswhere output via a temp file: a for /f backquote command mangles
rem this quoted path (cmd /c quote-stripping; unquoted "(x86)" breaks parsing).
set "VSINSTALL="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo ERROR: vswhere.exe not found; run from a VS x64 developer prompt instead
    exit /b 1
)
"%VSWHERE%" -latest -products * -property installationPath > "%TEMP%\cs_vsinstall.txt"
set /p VSINSTALL=<"%TEMP%\cs_vsinstall.txt"
del "%TEMP%\cs_vsinstall.txt" >nul 2>&1
if not defined VSINSTALL (
    echo ERROR: No Visual Studio installation found; run from a VS x64 developer prompt instead
    exit /b 1
)
rem 2>&1: vcvars64 prints harmless stderr noise; failure is caught below.
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: failed to initialize VS x64 toolchain environment
    exit /b 1
)
rem vcvars64 does not add VS's bundled CMake to PATH; VS-generator presets
rem invoke cmake directly, so make it available before configure/build.
set "PATH=%VSINSTALL%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
:skipvsenv

rem Parallelize across projects too (MSBuild /m); Ninja is parallel by default.
if not defined CMAKE_BUILD_PARALLEL_LEVEL set "CMAKE_BUILD_PARALLEL_LEVEL=%NUMBER_OF_PROCESSORS%"

rem Dev wrappers set SKIP_CONFIGURE=1 to avoid re-running cmake on warm builds.
rem Shipping and CI builds always reconfigure so file globs (shader lists,
rem feature paths) are never stale -- without this, new or deleted files are
rem missed and the AIO zip is incomplete.
if NOT "%SKIP_CONFIGURE%" == "1" goto :configure
if exist "build\%configpreset%\CMakeCache.txt" (
    echo Build folder warm, skipping configure
    goto :build
)
:configure
cmake -S . --preset=%configpreset%
if errorlevel 1 exit /b 1

:build
cmake --build --preset=%preset%
if errorlevel 1 exit /b 1
