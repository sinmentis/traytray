@echo off
setlocal
rem Builds TrayTray.Settings.exe (Native AOT, self-contained Windows App SDK) into build\bin\settings.
rem Optional: build\mock\MockController.exe (dev-only pipe mock) with "build.cmd mock".
set HERE=%~dp0
set OUT=%HERE%..\..\build\bin\settings
where dotnet >nul 2>&1 || (echo dotnet SDK 10 not found & exit /b 1)
call "%HERE%..\..\tools\gen-version.cmd" || exit /b 1

dotnet publish "%HERE%TrayTray.Settings\TrayTray.Settings.csproj" -c Release -r win-x64 -p:Platform=x64 -o "%OUT%" -nologo -v:q || exit /b 1
rem The app cannot load any XAML without its resource index (crash seen in Phase 1 when it was missing).
if not exist "%OUT%\TrayTray.Settings.pri" (echo TrayTray.Settings.pri was not produced & exit /b 1)

if /i "%~1"=="mock" (
  dotnet build "%HERE%MockController\MockController.csproj" -c Release -o "%HERE%..\..\build\mock" -nologo -v:q || exit /b 1
)
exit /b 0