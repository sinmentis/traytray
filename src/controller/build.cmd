@echo off
rem Builds build\bin\traytray.exe and build\bin\traytray-tests.exe (x64, MSVC, static CRT) and runs the tests.
rem   src\controller\build.cmd [release] [notest]
rem   release  skip the dev-only test DLL and tools
setlocal
set ROOT=%~dp0..\..
set RELEASE=
set NOTEST=
for %%A in (%*) do (
  if /i "%%A"=="release" set RELEASE=1
  if /i "%%A"=="notest" set NOTEST=1
)
call "%ROOT%\tools\gen-version.cmd" || exit /b 1
where cl >nul 2>nul
if not errorlevel 1 goto :havecl
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:havecl
set OUT=%ROOT%\build\bin
set OBJ=%ROOT%\build\obj\controller
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OBJ%" mkdir "%OBJ%"
set S=%ROOT%\src\controller
set CFLAGS=/nologo /std:c++20 /O1 /MT /EHsc /W4 /permissive- /utf-8 /Zi /FS /DUNICODE /D_UNICODE /DNOMINMAX /I"%ROOT%\build\gen" /Fo"%OBJ%\\" /Fd"%OBJ%\\"
set CORE="%S%\json.cpp" "%S%\config.cpp" "%S%\layout.cpp" "%S%\icons.cpp" "%S%\ipc.cpp" "%S%\util.cpp" "%ROOT%\src\common\tt_common.cpp"
set LIBS=user32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib gdi32.lib version.lib shcore.lib dbghelp.lib urlmon.lib delayimp.lib
rem Tools used only by short-lived child modes are delay-loaded so the resident process never maps them.
set DELAY=/DELAYLOAD:dbghelp.dll /DELAYLOAD:urlmon.dll /DELAYLOAD:oleaut32.dll /DELAYLOAD:version.dll

rc /nologo /I"%ROOT%\src\common" /I"%ROOT%\build\gen" /fo"%OBJ%\traytray.res" "%S%\traytray.rc" || exit /b 1
cl %CFLAGS% %CORE% "%S%\main.cpp" "%S%\controller.cpp" "%S%\monitors.cpp" "%S%\shellmem.cpp" "%S%\inject.cpp" ^
  "%S%\recovery.cpp" "%S%\symbols.cpp" "%S%\overlay.cpp" "%S%\systemicons.cpp" "%OBJ%\traytray.res" ^
  /Fe"%OUT%\traytray.exe" /link /SUBSYSTEM:WINDOWS /DEBUG /OPT:REF /OPT:ICF %DELAY% %LIBS% || exit /b 1

if defined RELEASE goto :tests
cl %CFLAGS% /LD "%S%\tests\testdll.cpp" "%ROOT%\src\common\tt_common.cpp" /Fe"%OUT%\traytray-testdll.dll" /link user32.lib advapi32.lib gdi32.lib || exit /b 1
cl %CFLAGS% "%ROOT%\tools\baseline\baseline.cpp" "%ROOT%\src\common\tt_common.cpp" /Fe"%OUT%\traytray-baseline.exe" /link user32.lib advapi32.lib || exit /b 1
cl %CFLAGS% "%ROOT%\tools\testicon\testicon.cpp" /Fe"%OUT%\traytray-testicon.exe" /link user32.lib shell32.lib ole32.lib || exit /b 1
:tests
cl %CFLAGS% %CORE% "%S%\tests\tests.cpp" /Fe"%OUT%\traytray-tests.exe" /link /SUBSYSTEM:CONSOLE /INCREMENTAL:NO %LIBS% || exit /b 1
if defined NOTEST goto :done
"%OUT%\traytray-tests.exe" || exit /b 1
:done
echo Built %OUT%\traytray.exe

