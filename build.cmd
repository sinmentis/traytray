@echo off
setlocal
rem Builds components into build\bin. Each component owns src\<name>\build.cmd.
rem   build.cmd           product, tests and dev tools
rem   build.cmd release   product and tests only (what the release package uses)
rem   build.cmd test      unit tests only (fast path for PR CI and local iteration)
set ROOT=%~dp0
if /i "%~1"=="test" (
  call "%ROOT%src\controller\build.cmd" test
  exit /b %errorlevel%
)
set CONTROLLER_ARGS=
set SHELLHOOK_ARGS=
if /i "%~1"=="release" (
  set CONTROLLER_ARGS=release
  set SHELLHOOK_ARGS=dll
) else if not "%~1"=="" (
  echo usage: build.cmd [release^|test]
  exit /b 2
)
where cl >nul 2>nul
if not errorlevel 1 goto :havecl
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:havecl
echo === controller ===
call "%ROOT%src\controller\build.cmd" %CONTROLLER_ARGS% || exit /b 1
echo === shellhook ===
call "%ROOT%src\shellhook\build.cmd" %SHELLHOOK_ARGS% || exit /b 1
echo === settings ===
call "%ROOT%src\settings\build.cmd" || exit /b 1