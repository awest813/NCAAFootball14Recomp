@echo off
rem Incremental SDK build and install, then the app, then the runtime and GPU
rem plugin next to the exe, since the plugin loads from that directory.
rem The SDK checkout: REXGLUE_SDK, else the one beside this checkout.
if not defined REXGLUE_SDK set REXGLUE_SDK=%~dp0..\..\rexglue-sdk
set SDKINST=%REXGLUE_SDK%\out\install\win-amd64
cd /d "%REXGLUE_SDK%"
echo [%date% %time%] sdk build and install
cmake --build out\build\win-amd64 --config Release --target install --parallel 16 || goto :fail
cd /d "%~dp0.."
echo [%date% %time%] app build
cmake --build out\build\win-amd64-release --config Release --parallel 16 || goto :fail
copy /y "%SDKINST%\bin\rexgpu-xenos.dll" out\build\win-amd64-release\ || goto :fail
copy /y "%SDKINST%\bin\rexruntime.dll" out\build\win-amd64-release\ || goto :fail
if exist "%SDKINST%\bin\TracyClient.dll" copy /y "%SDKINST%\bin\TracyClient.dll" out\build\win-amd64-release\ >nul
echo [%date% %time%] BUILD-OK
exit /b 0
:fail
echo [%date% %time%] BUILD-FAILED
exit /b 1
