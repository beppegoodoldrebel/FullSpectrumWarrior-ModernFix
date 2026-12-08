@echo off
rem Build out\build\launcher\FSWConfig.exe with the C# compiler of .NET Framework 4.x (no SDK needed).
rem Usage: tools\build_launcher.bat
setlocal
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\launcher"
set "CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist "%CSC%" (echo csc.exe not found & exit /b 1)
if not exist "%OUT%" mkdir "%OUT%"
"%CSC%" /nologo /target:winexe /platform:anycpu /optimize+ /out:"%OUT%\FSWConfig.exe" ^
  /win32icon:"%ROOT%\src\launcher\res\FSW.ico" ^
  /resource:"%ROOT%\dist\fsw_fix.ini",fsw_fix.ini ^
  /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll ^
  "%ROOT%\src\launcher\FSWConfig.cs" || exit /b 1
exit /b 0
