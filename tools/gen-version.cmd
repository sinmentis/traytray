@echo off
rem Reads VERSION and writes build\gen\tt_version.h. Called by the component build scripts.
rem Exports TT_VERSION (e.g. 0.1.0) and TT_BUILD_META to the caller; MSBuild picks both up from the environment.
rem TT_BUILD_META defaults to the short commit on CI and to "local" elsewhere.
set "TT_ROOT=%~dp0.."
set "TT_VERSION="
set /p TT_VERSION=<"%TT_ROOT%\VERSION"
if not defined TT_VERSION (echo VERSION file is empty or missing & exit /b 1)
for /f "tokens=1-3 delims=.-+" %%a in ("%TT_VERSION%") do (
  set "TT_V_MAJOR=%%a"
  set "TT_V_MINOR=%%b"
  set "TT_V_PATCH=%%c"
)
if defined TT_BUILD_META goto :write
set "TT_BUILD_META=local"
if /i not "%GITHUB_ACTIONS%"=="true" goto :write
for /f %%s in ('git -C "%TT_ROOT%" rev-parse --short^=7 HEAD') do set "TT_BUILD_META=%%s"
:write
if not exist "%TT_ROOT%\build\gen" mkdir "%TT_ROOT%\build\gen"
> "%TT_ROOT%\build\gen\tt_version.h" (
  echo #pragma once
  echo #define TT_VERSION_MAJOR %TT_V_MAJOR%
  echo #define TT_VERSION_MINOR %TT_V_MINOR%
  echo #define TT_VERSION_PATCH %TT_V_PATCH%
  echo #define TT_VERSION "%TT_VERSION%"
  echo #define TT_VERSION_FULL "%TT_VERSION%+%TT_BUILD_META%"
)
exit /b 0
