@echo off
rem Native Inkwell Editor build for Windows (clang-cl 23+, no CMake, no third-party dependencies).
rem   build.bat                      debug: builds build\debug\editor.exe (ASan + UBSan, IW_DEBUG=1, IW_DEV=1)
rem   build.bat debug                same as build.bat
rem   build.bat release              builds ONLY lean stripped build\release\editor.exe (IW_DEBUG=0, IW_DEV=0)
rem   build.bat tests [filter...]    builds build\tests\debug\editor_tests.exe and runs it
rem   build.bat debug tests [...]    same as build.bat tests [...]
rem   build.bat release tests [...]  builds build\tests\release\editor_tests.exe and runs it
rem
rem Set INKWELL_DIR to the Inkwell library checkout (default: deps\inkwell).
rem Set IW_LLVM to the LLVM 23.1.7 bin directory to override compiler lookup.
rem Set IW_APP_VERSION to override the embedded application version string.
setlocal disabledelayedexpansion
cd /d "%~dp0"
setlocal enabledelayedexpansion

set CONFIG=debug
if /i "%~1"=="release" set CONFIG=release
set TESTS_ONLY=
set TEST_ARGS=
if /i "%~1"=="tests" set TESTS_ONLY=1
if /i "%~2"=="tests" if /i "%~1"=="release" set TESTS_ONLY=1
if /i "%~2"=="tests" if /i "%~1"=="debug" set TESTS_ONLY=1
if defined TESTS_ONLY call :test_args %*

if not defined INKWELL_DIR set "INKWELL_DIR=deps\inkwell"
for %%i in ("%INKWELL_DIR%") do set "INKWELL_ABS=%%~fi"
if exist "%INKWELL_ABS%\src\inkwell.cpp" goto :inkwell_ok
echo error: Inkwell library not found at "%INKWELL_ABS%" ^(missing src\inkwell.cpp^).
echo Set INKWELL_DIR to a valid Inkwell checkout or place it at deps\inkwell.
exit /b 1
:inkwell_ok

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if defined VCToolsInstallDir goto :vs_ok
set VSDIR=
for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if defined VSDIR goto :vs_found
echo error: Visual Studio C++ build tools not found
exit /b 1
:vs_found
call "!VSDIR!\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if defined VCToolsInstallDir goto :vs_ok
echo error: vcvars64.bat failed
exit /b 1
:vs_ok

set LLVM_BIN=
set LLVM_SKIPPED=
set LLVM_SEEN=0
if defined IW_LLVM (set "LLVM_TRY=!IW_LLVM!" & call :llvm_candidate)
if not defined LLVM_BIN for /f "delims=" %%i in ('where clang-cl 2^>nul') do if not defined LLVM_BIN (set "LLVM_TRY=%%~dpi" & call :llvm_candidate)
if not defined LLVM_BIN for /d %%d in ("%LOCALAPPDATA%\Programs\clang+llvm-*") do (set "LLVM_TRY=%%d\bin" & call :llvm_candidate)
if not defined LLVM_BIN (
  for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath`) do (
    set "LLVM_TRY=%%i\VC\Tools\Llvm\x64\bin"
    call :llvm_candidate
  )
)
if defined LLVM_BIN goto :llvm_ok
if defined LLVM_SKIPPED echo error: clang-cl 23 or newer not found ^(skipped !LLVM_SKIPPED:~2!^).
if not defined LLVM_SKIPPED echo error: clang-cl not found.
echo Set IW_LLVM to the bin folder of LLVM 23.1.7, for example %%LOCALAPPDATA%%\Programs\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin
exit /b 1
:llvm_ok
set "CC=%LLVM_BIN%\clang-cl.exe"

if defined TESTS_ONLY (
  set "OUT=build\tests\%CONFIG%"
) else (
  set "OUT=build\%CONFIG%"
)
set "GEN=%OUT%\gen"
set "OBJ=%OUT%\obj"
if not exist "%GEN%" mkdir "%GEN%"
if not exist "%OBJ%" mkdir "%OBJ%"

rem Copy the ASan runtime DLL next to debug executables.
if "%CONFIG%"=="debug" (
  for /d %%v in ("%LLVM_BIN%\..\lib\clang\*") do (
    if exist "%%v\lib\windows\clang_rt.asan_dynamic-x86_64.dll" copy /y "%%v\lib\windows\clang_rt.asan_dynamic-x86_64.dll" "%OUT%" >nul
  )
)

rem Compile D3D11 HLSL shaders to bytecode headers incrementally via Windows SDK fxc.
set "FXC=fxc"
where fxc >nul 2>nul || set "FXC=%WindowsSdkVerBinPath%x64\fxc.exe"
set FXCFLAGS=/nologo /WX /O3 /Qstrip_reflect /Qstrip_debug
set "SHADERS=%INKWELL_ABS%\src\gpu\shaders"
set STALE=0
if not exist "%GEN%\quad_ps_plain.h" (
  set STALE=1
) else (
  for /f %%n in ('xcopy /d /l /y "%SHADERS%\*" "%GEN%\shaders\" ^| find /c /i "quad.hlsl"') do set STALE=%%n
)
if "!STALE!"=="0" goto :shaders_done
"%FXC%" %FXCFLAGS% /T vs_4_0 /E vs_main /Vn kQuadVS /Fh "%GEN%\quad_vs.h" "%SHADERS%\quad.hlsl" >nul || exit /b 1
"%FXC%" %FXCFLAGS% /T vs_4_0 /E vs_plain /Vn kQuadVSPlain /Fh "%GEN%\quad_vs_plain.h" "%SHADERS%\quad.hlsl" >nul || exit /b 1
"%FXC%" %FXCFLAGS% /T ps_4_0 /E ps_main /Vn kQuadPS /Fh "%GEN%\quad_ps.h" "%SHADERS%\quad.hlsl" >nul || exit /b 1
"%FXC%" %FXCFLAGS% /T ps_4_0 /E ps_side_border /Vn kQuadPSSideBorder /Fh "%GEN%\quad_ps_side_border.h" "%SHADERS%\quad.hlsl" >nul || exit /b 1
"%FXC%" %FXCFLAGS% /T ps_4_0 /E ps_effects /Vn kQuadPSEffects /Fh "%GEN%\quad_ps_effects.h" "%SHADERS%\quad.hlsl" >nul || exit /b 1
"%FXC%" %FXCFLAGS% /T ps_4_0 /E ps_plain /Vn kQuadPSPlain /Fh "%GEN%\quad_ps_plain.h" "%SHADERS%\quad.hlsl" >nul || exit /b 1
if not exist "%INKWELL_ABS%\tools\check_quad_temps.bat" goto :skip_quad_temps
call "%INKWELL_ABS%\tools\check_quad_temps.bat" "%GEN%\quad_ps_effects.h" 11 || exit /b 1
call "%INKWELL_ABS%\tools\check_quad_temps.bat" "%GEN%\quad_ps.h" 14 || exit /b 1
:skip_quad_temps
xcopy /d /y /q "%SHADERS%\*" "%GEN%\shaders\" >nul || exit /b 1
:shaders_done

"%CC%" --version | findstr /b "clang"

set "COMMON=/nologo /std:c++20 /W4 /WX /GR- /EHs-c- /utf-8 -fuse-ld=lld -Wno-missing-field-initializers /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS"
set "INCLUDES=/I src /I "%INKWELL_ABS%\src" /I "%GEN%""
set "VERSION_DEF="
if defined IW_APP_VERSION set "VERSION_DEF=/DIW_APP_VERSION=\"!IW_APP_VERSION!\""

if "%CONFIG%"=="debug" (
  set "FLAGS=%COMMON% /Z7 /Od /MD /DIW_DEBUG=1 /DIW_DEV=1 -fsanitize=address,undefined -fsanitize-address-use-after-return=always -fno-sanitize-recover=all"
  set "RTFLAGS=/nologo -fuse-ld=lld /MD -fsanitize=address,undefined"
  set "LFLAGS=/link /DEBUG /INCREMENTAL:NO /STACK:8388608"
  set "GUI=/SUBSYSTEM:CONSOLE"
) else (
  set "REPO_ABS=%CD%"
  set "FLAGS=%COMMON% /O2 /MT /DIW_DEBUG=0 /Gw /Gy /clang:-march=x86-64-v2 /clang:-ffile-prefix-map=!REPO_ABS!=. /clang:-ffile-prefix-map=!INKWELL_ABS!=deps/inkwell"
  if defined TESTS_ONLY (
    set "FLAGS=!FLAGS! /DIW_DEV=1"
  ) else (
    set "FLAGS=!FLAGS! /DIW_DEV=0"
  )
  set "RTFLAGS=/nologo -fuse-ld=lld /MT"
  set "LFLAGS=/link /DEBUG:NONE /INCREMENTAL:NO /STACK:8388608 /OPT:REF /OPT:ICF /ENTRY:iw_entry /alternatename:iw_crt_start=mainCRTStartup "%OBJ%\x86_64_v2.obj""
  set "GUI=/SUBSYSTEM:WINDOWS"
)

if not "%CONFIG%"=="release" goto :skip_x86_64_v2
"%CC%" /nologo /c /O2 /MT /GS- /W4 /WX /clang:-march=x86-64 "%INKWELL_ABS%\src\platform\x86_64_v2.cpp" /Fo"%OBJ%\x86_64_v2.obj" || exit /b 1
:skip_x86_64_v2

if not defined TESTS_ONLY goto :build_app
"%CC%" %FLAGS% %INCLUDES% /I "%INKWELL_ABS%\tests" /DIW_EXCLUDE_FS /FI test_hooks.h /c src\inkwell_debug.cpp /Fo"%OBJ%\inkwell_test.obj" || exit /b 1
"%CC%" %FLAGS% %INCLUDES% "/clang:--embed-dir=%INKWELL_ABS%\tools\docsite\assets\fonts" /c src\editor_fonts.cpp /Fo"%OBJ%\editor_fonts.obj" || exit /b 1
"%CC%" %FLAGS% %INCLUDES% /I "%INKWELL_ABS%\tests" /c tests\editor_tests.cpp /Fo"%OBJ%\editor_tests.obj" || exit /b 1
"%CC%" %RTFLAGS% "%OBJ%\editor_tests.obj" "%OBJ%\editor_fonts.obj" "%OBJ%\inkwell_test.obj" /Fe"%OUT%\editor_tests.exe" %LFLAGS% /SUBSYSTEM:CONSOLE user32.lib gdi32.lib dwmapi.lib || exit /b 1
"%OUT%\editor_tests.exe"!TEST_ARGS! || exit /b 1
exit /b 0
:build_app

set "RC=rc"
where rc >nul 2>nul || set "RC=%WindowsSdkVerBinPath%x64\rc.exe"
"%RC%" /nologo /fo "%OBJ%\editor.res" assets\editor.rc || exit /b 1

if "%CONFIG%"=="release" (
  set "INKWELL_TU=src\inkwell_ship.cpp"
) else (
  set "INKWELL_TU=src\inkwell_debug.cpp"
)
"%CC%" %FLAGS% %INCLUDES% /c "%INKWELL_TU%" /Fo"%OBJ%\inkwell.obj" || exit /b 1
"%CC%" %FLAGS% %INCLUDES% "/clang:--embed-dir=%INKWELL_ABS%\tools\docsite\assets\fonts" /c src\editor_fonts.cpp /Fo"%OBJ%\editor_fonts.obj" || exit /b 1
"%CC%" %FLAGS% %INCLUDES% %VERSION_DEF% /c src\editor.cpp /Fo"%OBJ%\editor.obj" || exit /b 1
"%CC%" %RTFLAGS% "%OBJ%\editor.obj" "%OBJ%\editor_fonts.obj" "%OBJ%\inkwell.obj" "%OBJ%\editor.res" /Fe"%OUT%\editor.exe" %LFLAGS% %GUI% user32.lib gdi32.lib dwmapi.lib || exit /b 1
for %%f in ("%OUT%\editor.exe") do echo %OUT%\editor.exe: %%~zf bytes
exit /b 0

:test_args
if "%~1"=="" exit /b 0
if /i "%~1"=="tests" goto :test_args_next
shift
goto :test_args
:test_args_next
shift
if "%~1"=="" exit /b 0
set TEST_ARGS=!TEST_ARGS! %1
goto :test_args_next

:llvm_candidate
set "LLVM_TRY=%LLVM_TRY%"
if not defined LLVM_TRY exit /b 0
if "!LLVM_TRY:~-1!"=="\" if not "!LLVM_TRY:~-2!"==":\" set "LLVM_TRY=!LLVM_TRY:~0,-1!"
if "!LLVM_TRY:~-1!"=="\" (set "LLVM_EXE=!LLVM_TRY!clang-cl.exe") else set "LLVM_EXE=!LLVM_TRY!\clang-cl.exe"
if not exist "!LLVM_EXE!" exit /b 0
for /l %%n in (1,1,%LLVM_SEEN%) do if /i "!LLVM_SEEN_%%n!"=="!LLVM_TRY!" exit /b 0
set /a LLVM_SEEN+=1
set "LLVM_SEEN_%LLVM_SEEN%=!LLVM_TRY!"
set LLVM_VERSION=
set LLVM_FAILED=
if not exist build mkdir build
set LLVM_DIR=
for /l %%n in (1,1,50) do if not defined LLVM_DIR (
  set "LLVM_NEXT=build\clang-probe-!RANDOM!"
  mkdir "!LLVM_NEXT!" 2>nul && set "LLVM_DIR=!LLVM_NEXT!"
)
if not defined LLVM_DIR (
  set "LLVM_SKIPPED=!LLVM_SKIPPED!, no folder under build to probe !LLVM_TRY!"
  exit /b 0
)
"!LLVM_EXE!" --version >"!LLVM_DIR!\version.txt" 2>nul <nul || set LLVM_FAILED=1
if not defined LLVM_FAILED for /f "usebackq delims=" %%l in ("!LLVM_DIR!\version.txt") do (
  set "LLVM_LINE=%%l"
  if not defined LLVM_VERSION if not "!LLVM_LINE:clang version =!"=="!LLVM_LINE!" set "LLVM_VERSION=!LLVM_LINE:*clang version =!"
)
rmdir /s /q "!LLVM_DIR!" 2>nul
set LLVM_MAJOR=
if defined LLVM_VERSION for /f "tokens=1" %%v in ("!LLVM_VERSION!") do set "LLVM_VERSION=%%v"
if defined LLVM_VERSION for /f "delims=." %%m in ("!LLVM_VERSION!") do set "LLVM_MAJOR=%%m"
if defined LLVM_MAJOR if "!LLVM_VERSION:~0,1!"=="." set LLVM_MAJOR=
set LLVM_NUM=
if defined LLVM_MAJOR set /a "LLVM_NUM=!LLVM_MAJOR!" 2>nul
if not "!LLVM_NUM!"=="!LLVM_MAJOR!" set LLVM_NUM=
if defined LLVM_FAILED (
  set "LLVM_SKIPPED=!LLVM_SKIPPED!, clang-cl --version failed in !LLVM_TRY!"
) else if not defined LLVM_NUM (
  set "LLVM_SKIPPED=!LLVM_SKIPPED!, no clang version from clang-cl in !LLVM_TRY!"
) else if !LLVM_NUM! GEQ 23 (
  set "LLVM_BIN=!LLVM_TRY!"
) else (
  set "LLVM_SKIPPED=!LLVM_SKIPPED!, clang !LLVM_VERSION! in !LLVM_TRY!"
)
exit /b 0
