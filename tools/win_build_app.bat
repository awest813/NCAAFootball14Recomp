@echo off
setlocal
rem Reconfigures and rebuilds the app on Windows (auto-initializes VS x64 env
rem and runs rexglue codegen if generated\default is missing), then stages DLLs.
if not defined VSCMD_VER (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do (
    if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
  )
)
if not defined REXGLUE_SDK set REXGLUE_SDK=%~dp0..\..\rexglue-sdk
set SDKINST=%REXGLUE_SDK%\out\install\win-amd64
cd /d "%~dp0.."
if not exist generated\default\sources.cmake (
  if not exist assets\game\default.xex (
    echo Missing assets\game\default.xex. Extract your NCAA Football 14 disc ISO first.
    goto :fail
  )
  echo [%date% %time%] codegen
  "%SDKINST%\bin\rexglue.exe" codegen ncaafootball14_manifest.toml || goto :fail
)
set EXTRA_CMAKE=
where lld-link >nul 2>nul || set EXTRA_CMAKE=-DCMAKE_LINKER_TYPE=MSVC
echo [%date% %time%] reconfigure
if exist out\build\win-amd64-release rmdir /s /q out\build\win-amd64-release
cmake --preset win-amd64-release -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc %EXTRA_CMAKE% "-Drexglue_DIR=%SDKINST:\=/%/lib/cmake/rexglue" %* || goto :fail
echo [%date% %time%] build
cmake --build out\build\win-amd64-release --config Release --parallel 16 || goto :fail
copy /y "%SDKINST%\bin\rexgpu-xenos.dll" out\build\win-amd64-release\ || goto :fail
copy /y "%SDKINST%\bin\rexruntime.dll" out\build\win-amd64-release\ || goto :fail
if exist "%SDKINST%\bin\TracyClient.dll" copy /y "%SDKINST%\bin\TracyClient.dll" out\build\win-amd64-release\ >nul
echo [%date% %time%] APP-BUILD-OK
exit /b 0
:fail
echo [%date% %time%] APP-BUILD-FAILED
exit /b 1
