@echo off
rem Builds the Black Ops PC port from your own game files in the game_files folder. Double-click to start.
rem A newer PowerShell's module folders, inherited from its window, break Windows PowerShell.
set "PSModulePath="
title Black Ops PC port setup
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\win\setup.ps1" %*
set RESULT=%ERRORLEVEL%
if not defined BO1_NO_PAUSE pause
exit /b %RESULT%
