@echo off
setlocal
rem Bypass PowerShell execution policy and run tools\win_setup.ps1 with all args.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0win_setup.ps1" %*
exit /b %ERRORLEVEL%
