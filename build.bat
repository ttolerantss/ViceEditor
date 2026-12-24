@echo off
rem ViceEditor - build ViceEditor.asi (a VISE plugin) with MSVC.
rem   build.bat          build\ViceEditor.asi  (goes in VISE's plugins folder)
rem   build.bat deploy   the same, then copy it to %%VISE_PLUGINS%%
rem   build.bat addon    optional ReShade add-on from Simple Camera (not needed by ViceEditor)
rem Needs Visual Studio 2022 (or its Build Tools) with "Desktop development with C++".
setlocal EnableExtensions
cd /d "%~dp0"

set "SDK=%~dp0external\vicehook"

where cl >nul 2>&1
if not errorlevel 1 goto have_cl
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vswhere
setlocal EnableDelayedExpansion
for /f "usebackq delims=" %%I in (`""!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath"`) do if exist "%%I\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%I\VC\Auxiliary\Build\vcvars64.bat"
endlocal & set "VCVARS=%VCVARS%"
:no_vswhere
if not defined VCVARS (
  echo Visual Studio C++ compiler not found. Install Visual Studio 2022 Build Tools with the C++ workload.
  exit /b 1
)
call "%VCVARS%" >nul
:have_cl

if not exist build\obj mkdir build\obj
if /i "%~1"=="addon" goto build_addon

rc /nologo /fo build\obj\ViceEditor.res src\ViceEditor.rc
if errorlevel 1 exit /b 1

rem Simple Camera's sources (camera, input, game helpers), its VISE host shim, and ViceEditor (src\ve).
cl /nologo /MP6 /std:c++17 /O2 /EHsc /MT /LD /utf-8 /W3 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DSC_HOST_VISE ^
   /I"%SDK%\inc" /I"%~dp0external\vise\include" /Iexternal\reshade /Iexternal\imgui /Isrc /Isrc\vise /Isrc\ve ^
   /Fobuild\obj\ src\*.cpp src\vise\*.cpp src\ve\*.cpp build\obj\ViceEditor.res ^
   /link user32.lib gdi32.lib psapi.lib ole32.lib shell32.lib comdlg32.lib d3d12.lib dxgi.lib d2d1.lib dwrite.lib windowscodecs.lib winhttp.lib ^
   /MAP:build\ViceEditor.map /IMPLIB:build\obj\ViceEditor.lib /OUT:build\ViceEditor.asi
if errorlevel 1 exit /b 1
echo Built build\ViceEditor.asi

if /i "%~1"=="deploy" (
  if "%VISE_PLUGINS%"=="" (
    echo Set VISE_PLUGINS to your VISE plugins folder first.
    exit /b 1
  )
  copy /y build\ViceEditor.asi "%VISE_PLUGINS%\ViceEditor.asi" >nul || exit /b 1
  echo Deployed to %VISE_PLUGINS%\ViceEditor.asi
)
exit /b 0

:build_addon
if not exist build\addon mkdir build\addon
cl /nologo /std:c++17 /O2 /EHsc /MT /LD /utf-8 /W3 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX ^
   /Iexternal\reshade /Iexternal\imgui /Fobuild\addon\ addon\hud_addon.cpp ^
   /link /IMPLIB:build\addon\SimpleCamera_addon.lib /OUT:build\SimpleCamera.addon64
if errorlevel 1 exit /b 1
echo Built build\SimpleCamera.addon64
exit /b 0
