@echo off
rem Build out\build\d3d9\d3d9.dll (x86, MSVC).
rem Usage: tools\build_d3d9.bat
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\d3d9"
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /LD /Fo"%OUT%\\" /Fe"%OUT%\d3d9.dll" "%ROOT%\src\d3d9\d3d9.cpp" ^
   /link /NOLOGO /MACHINE:X86 user32.lib || exit /b 1
exit /b 0
