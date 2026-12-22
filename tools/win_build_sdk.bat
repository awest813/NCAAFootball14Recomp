@echo off
rem Reconfigures and rebuilds the SDK from scratch: the CMake cache names the
rem directory it was created in and will not regenerate anywhere else.
rem The SDK checkout: REXGLUE_SDK, else the one beside this checkout.
if not defined REXGLUE_SDK set REXGLUE_SDK=%~dp0..\..\rexglue-sdk
cd /d "%REXGLUE_SDK%"
echo [%date% %time%] reconfigure
if exist out\build\win-amd64 rmdir /s /q out\build\win-amd64
cmake --preset win-amd64 -DREXGLUE_USE_VULKAN=ON %* || goto :fail
echo [%date% %time%] build and install
cmake --build out\build\win-amd64 --config Release --target install --parallel 16 || goto :fail
echo [%date% %time%] SDK-BUILD-OK
exit /b 0
:fail
echo [%date% %time%] SDK-BUILD-FAILED
exit /b 1
