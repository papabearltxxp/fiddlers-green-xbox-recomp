@echo off
title Land of the Dead - sharper textures
mode con: cols=110 lines=40 >nul 2>nul
set PYTHONHOME=
set PYTHONPATH=
"%~dp0builder\python\python.exe" -s -B "%~dp0builder\build.py" --only-sharp
echo.
pause
