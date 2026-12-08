@echo off
rem Build out\build\dsound\dsound.dll (x86, MSVC).
rem Usage: tools\build_dsound.bat
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\dsound"
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /LD /Fo"%OUT%\\" /Fe"%OUT%\dsound.dll" "%ROOT%\src\dsound\dsound.cpp" ^
   /link /NOLOGO /MACHINE:X86 /DEF:"%ROOT%\src\dsound\dsound.def" user32.lib ole32.lib || exit /b 1
exit /b 0
