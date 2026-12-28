@echo off
setlocal
rem Reconfigures and rebuilds the app on Windows (auto-initializes VS x64 env
rem and runs rexglue codegen if generated\default is missing), then stages DLLs.
if not defined VSCMD_VER (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do (
    if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
  )
)
if not defined VSCMD_VER (
  echo [ERROR] Visual Studio C++ x64 Build Tools not found.
  echo Install Visual Studio 2022 Build Tools with "Desktop development with C++".
  goto :fail
)
for %%T in (cmake ninja clang clang++) do (
  where %%T >nul 2>nul || (
    echo [ERROR] Required tool '%%T' not found on PATH. Run tools\win_setup.bat -CheckOnly for install commands.
    goto :fail
  )
)
if not defined REXGLUE_SDK set REXGLUE_SDK=%~dp0..\..\rexglue-sdk
set SDKINST=%REXGLUE_SDK%\out\install\win-amd64
if not exist "%SDKINST%\bin\rexglue.exe" (
  echo [ERROR] ReXGlue SDK is not built yet at "%SDKINST%".
  echo Run tools\win_build_sdk.bat first (or tools\win_setup.bat).
  goto :fail
)
if not defined JOBS set JOBS=%NUMBER_OF_PROCESSORS%
if not defined JOBS set JOBS=8
cd /d "%~dp0.."
if not exist generated\default\sources.cmake (
  if not exist assets\game\default.xex (
    echo [ERROR] Missing assets\game\default.xex.
    echo Run tools\win_setup.bat -Iso "path\to\NCAA Football 14 (USA).iso" to extract it.
    goto :fail
  )
  echo [%date% %time%] codegen
  "%SDKINST%\bin\rexglue.exe" codegen ncaafootball14_manifest.toml || goto :fail
)
set EXTRA_CMAKE=
where lld-link >nul 2>nul || set EXTRA_CMAKE=-DCMAKE_LINKER_TYPE=MSVC
echo [%date% %time%] reconfigure app
if exist out\build\win-amd64-release rmdir /s /q out\build\win-amd64-release
cmake --preset win-amd64-release -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc %EXTRA_CMAKE% "-Drexglue_DIR=%SDKINST:\=/%/lib/cmake/rexglue" %* || goto :fail
echo [%date% %time%] build app (-j%JOBS%)
cmake --build out\build\win-amd64-release --config Release --parallel %JOBS% || goto :fail
copy /y "%SDKINST%\bin\rexgpu-xenos.dll" out\build\win-amd64-release\ || goto :fail
copy /y "%SDKINST%\bin\rexruntime.dll" out\build\win-amd64-release\ || goto :fail
if exist "%SDKINST%\bin\TracyClient.dll" copy /y "%SDKINST%\bin\TracyClient.dll" out\build\win-amd64-release\ >nul
echo [%date% %time%] APP-BUILD-OK
exit /b 0
:fail
echo [%date% %time%] APP-BUILD-FAILED
exit /b 1
