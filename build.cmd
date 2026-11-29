@echo off
setlocal
rem Builds all components into build\bin. Each component owns src\<name>\build.cmd.
rem   build.cmd           product, tests and dev tools
rem   build.cmd release   product and tests only (what CI and the release package use)
set ROOT=%~dp0
set CONTROLLER_ARGS=
set SHELLHOOK_ARGS=
if /i "%~1"=="release" (
  set CONTROLLER_ARGS=release
  set SHELLHOOK_ARGS=dll
) else if not "%~1"=="" (
  echo usage: build.cmd [release]
  exit /b 2
)
echo === controller ===
call "%ROOT%src\controller\build.cmd" %CONTROLLER_ARGS% || exit /b 1
echo === shellhook ===
call "%ROOT%src\shellhook\build.cmd" %SHELLHOOK_ARGS% || exit /b 1
echo === settings ===
call "%ROOT%src\settings\build.cmd" || exit /b 1