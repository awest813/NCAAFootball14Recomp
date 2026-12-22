@echo off
rem Reconfigures and rebuilds the app, then copies the SDK's runtime and GPU
rem plugin next to the exe, since the plugin loads from that directory.
rem The SDK checkout: REXGLUE_SDK, else the one beside this checkout.
if not defined REXGLUE_SDK set REXGLUE_SDK=%~dp0..\..\rexglue-sdk
set SDKINST=%REXGLUE_SDK%\out\install\win-amd64
cd /d "%~dp0.."
echo [%date% %time%] reconfigure
if exist out\build\win-amd64-release rmdir /s /q out\build\win-amd64-release
cmake --preset win-amd64-release "-Drexglue_DIR=%SDKINST:\=/%/lib/cmake/rexglue" %* || goto :fail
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
