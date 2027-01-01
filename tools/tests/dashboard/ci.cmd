@echo off
setlocal
rem Run from the repository root on a GitHub-hosted Windows runner.
set "Locator=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%Locator%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSRoot=%%i"
if not defined VSRoot exit /b 1
call "%VSRoot%\Common7\Tools\VsDevCmd.bat" -host_arch=amd64 -arch=amd64
if errorlevel 1 exit /b 1
set "src=%CD%"
set "view=%CD%\SystemInformer\dashboard"
mkdir "%RUNNER_TEMP%\dashboard-ui"
if errorlevel 1 exit /b 1
cd /d "%RUNNER_TEMP%\dashboard-ui"
cl.exe /nologo /std:c++20 /EHsc /Zc:preprocessor /permissive- /utf-8 /W3 /WX /O2 /MT /MP /DUNICODE /D_UNICODE ^
  "%src%\tools\tests\dashboard\window.cpp" ^
  "%view%\dashboard.cpp" "%view%\graphs.cpp" "%view%\view.cpp" ^
  "%view%\sensors.cpp" "%view%\attribution.cpp" ^
  /Fe:dashboard-ui.exe /link user32.lib gdi32.lib comctl32.lib ole32.lib shell32.lib
if errorlevel 1 exit /b 1
dashboard-ui.exe
exit /b %errorlevel%
