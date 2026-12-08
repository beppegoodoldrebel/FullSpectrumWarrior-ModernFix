@echo off
rem Build out\build\dinput8\dinput8.dll (x86, MSVC).
rem Usage: tools\build_dinput8.bat
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\dinput8"
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /LD /Fo"%OUT%\\" /Fe"%OUT%\dinput8.dll" "%ROOT%\src\dinput8\dinput8.cpp" ^
   /link /NOLOGO /MACHINE:X86 dxguid.lib user32.lib || exit /b 1
exit /b 0
