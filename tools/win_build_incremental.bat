@echo off
setlocal
rem Incremental SDK build and install, then the app, then stages runtime & GPU DLLs.
if not defined VSCMD_VER (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do (
    if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
  )
)
if not defined VSCMD_VER (
  echo [ERROR] Visual Studio C++ x64 Build Tools not found.
  goto :fail
)
if not defined REXGLUE_SDK set REXGLUE_SDK=%~dp0..\..\rexglue-sdk
set SDKINST=%REXGLUE_SDK%\out\install\win-amd64
if not exist "%REXGLUE_SDK%\out\build\win-amd64\build.ninja" (
  echo [ERROR] SDK has not been configured yet. Run tools\win_build_sdk.bat first.
  goto :fail
)
if not exist "%~dp0..\out\build\win-amd64-release\build.ninja" (
  echo [ERROR] App has not been configured yet. Run tools\win_build_app.bat first.
  goto :fail
)
if not defined JOBS set JOBS=%NUMBER_OF_PROCESSORS%
if not defined JOBS set JOBS=8
cd /d "%REXGLUE_SDK%"
echo [%date% %time%] sdk build and install (-j%JOBS%)
cmake --build out\build\win-amd64 --config Release --target install --parallel %JOBS% || goto :fail
cd /d "%~dp0.."
echo [%date% %time%] app build (-j%JOBS%)
cmake --build out\build\win-amd64-release --config Release --parallel %JOBS% || goto :fail
copy /y "%SDKINST%\bin\rexgpu-xenos.dll" out\build\win-amd64-release\ || goto :fail
copy /y "%SDKINST%\bin\rexruntime.dll" out\build\win-amd64-release\ || goto :fail
if exist "%SDKINST%\bin\TracyClient.dll" copy /y "%SDKINST%\bin\TracyClient.dll" out\build\win-amd64-release\ >nul
echo [%date% %time%] BUILD-OK
exit /b 0
:fail
echo [%date% %time%] BUILD-FAILED
exit /b 1
