@echo off
setlocal
rem Builds all components into build\bin. Each component owns src\<name>\build.cmd.
set ROOT=%~dp0
for %%C in (controller shellhook settings) do (
  if exist "%ROOT%src\%%C\build.cmd" (
    echo === %%C ===
    call "%ROOT%src\%%C\build.cmd" || exit /b 1
  )
)
