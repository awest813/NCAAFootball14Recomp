@echo off
setlocal
rem Reconfigures and rebuilds the SDK from scratch on Windows (auto-initializes VS x64 env).
if not defined VSCMD_VER (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do (
    if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
  )
)
if not defined REXGLUE_SDK set REXGLUE_SDK=%~dp0..\..\rexglue-sdk
cd /d "%REXGLUE_SDK%"
set EXTRA_CMAKE=
where lld-link >nul 2>nul || set EXTRA_CMAKE=-DCMAKE_LINKER_TYPE=MSVC
echo [%date% %time%] reconfigure
if exist out\build\win-amd64 rmdir /s /q out\build\win-amd64
cmake --preset win-amd64 -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc %EXTRA_CMAKE% -DREXGLUE_USE_VULKAN=ON -DREXGLUE_ENABLE_TRACY=OFF %* || goto :fail
echo [%date% %time%] build and install
cmake --build out\build\win-amd64 --config Release --target install --parallel 16 || goto :fail
echo [%date% %time%] SDK-BUILD-OK
exit /b 0
:fail
echo [%date% %time%] SDK-BUILD-FAILED
exit /b 1
