@echo off
rem Builds build\bin\traytray_shell.dll (+ dev tool build\bin\shelldev.exe). MSVC x64 only, no CMake.
rem   build.cmd          everything
rem   build.cmd dll      only the hook DLL
setlocal
set ROOT=%~dp0..\..
call "%ROOT%\tools\gen-version.cmd" || exit /b 1
where cl >nul 2>nul
if not errorlevel 1 goto :havecl
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:havecl
set OUT=%ROOT%\build\bin
set OBJ=%ROOT%\build\obj\shellhook
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OBJ%\detours" mkdir "%OBJ%\detours"
set S=%ROOT%\src\shellhook
set D=%ROOT%\third_party\detours\src

rem Detours (MIT), compiled from the vendored sources.
cl /nologo /MP /c /O1 /MT /W3 /Zi /FS /Gy /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /DDETOUR_DEBUG=0 /Fo"%OBJ%\detours\\" /Fd"%OBJ%\detours\\" ^
  "%D%\detours.cpp" "%D%\disasm.cpp" "%D%\modules.cpp" || goto :fail

set CFLAGS=/nologo /MP /c /std:c++20 /O2 /MT /EHsc /W3 /Zi /FS /Gy /bigobj /permissive- /Zc:preprocessor /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /I"%D%" /Fo"%OBJ%\\" /Fd"%OBJ%\\"
rc /nologo /I"%ROOT%\src\common" /I"%ROOT%\build\gen" /fo"%OBJ%\traytray_shell.res" "%S%\traytray_shell.rc" || goto :fail
cl %CFLAGS% "%S%\shell.cpp" "%S%\hooks.cpp" "%S%\multi_tray_mod.cpp" "%S%\pins_mod.cpp" "%S%\shellhost_qs.cpp" "%S%\ime.cpp" "%ROOT%\src\common\tt_common.cpp" || goto :fail
link /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /PDB:"%OBJ%\traytray_shell.pdb" /OUT:"%OUT%\traytray_shell.dll" ^
  "%OBJ%\shell.obj" "%OBJ%\hooks.obj" "%OBJ%\multi_tray_mod.obj" "%OBJ%\pins_mod.obj" "%OBJ%\shellhost_qs.obj" "%OBJ%\ime.obj" "%OBJ%\tt_common.obj" ^
  "%OBJ%\detours\detours.obj" "%OBJ%\detours\disasm.obj" "%OBJ%\detours\modules.obj" "%OBJ%\traytray_shell.res" ^
  user32.lib gdi32.lib comctl32.lib shell32.lib ole32.lib oleaut32.lib runtimeobject.lib propsys.lib version.lib advapi32.lib shcore.lib || goto :fail
if /i "%~1"=="dll" goto :ok

cl /nologo /std:c++20 /O1 /MT /EHsc /W3 /utf-8 /Zi /FS /DUNICODE /D_UNICODE /DNOMINMAX /Fo"%OBJ%\\" /Fd"%OBJ%\\" ^
  "%ROOT%\tools\shelldev\shelldev.cpp" "%OBJ%\tt_common.obj" /Fe"%OUT%\shelldev.exe" /link /DEBUG /PDB:"%OBJ%\shelldev.pdb" || goto :fail
:ok
echo BUILD OK
exit /b 0
:fail
echo BUILD FAILED
exit /b 1
