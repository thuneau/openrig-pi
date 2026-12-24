@echo off
title Keep this version
cd /d "%~dp0"
node update.cjs keep
echo.
pause
