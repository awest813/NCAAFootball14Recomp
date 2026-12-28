@echo off
setlocal
rem Reconfigures and rebuilds the ReXGlue SDK from scratch on Windows
rem (auto-initializes Visual Studio x64 environment and MSVC target/linker).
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
if not exist "%REXGLUE_SDK%\CMakeLists.txt" (
  echo [ERROR] ReXGlue SDK not found at "%REXGLUE_SDK%".
  echo Clone it side-by-side: git clone -b ncaa14 https://github.com/awest813/rexglue-sdk.git "%REXGLUE_SDK%"
  goto :fail
)
if not defined JOBS set JOBS=%NUMBER_OF_PROCESSORS%
if not defined JOBS set JOBS=8
cd /d "%REXGLUE_SDK%"
set EXTRA_CMAKE=
where lld-link >nul 2>nul || set EXTRA_CMAKE=-DCMAKE_LINKER_TYPE=MSVC
echo [%date% %time%] reconfigure SDK (%REXGLUE_SDK%)
if exist out\build\win-amd64 rmdir /s /q out\build\win-amd64
cmake --preset win-amd64 -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc %EXTRA_CMAKE% -DREXGLUE_USE_VULKAN=ON -DREXGLUE_ENABLE_TRACY=OFF %* || goto :fail
echo [%date% %time%] build and install SDK (-j%JOBS%)
cmake --build out\build\win-amd64 --config Release --target install --parallel %JOBS% || goto :fail
echo [%date% %time%] SDK-BUILD-OK
exit /b 0
:fail
echo [%date% %time%] SDK-BUILD-FAILED
exit /b 1
