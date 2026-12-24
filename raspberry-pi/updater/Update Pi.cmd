@echo off
title Update Pi
cd /d "%~dp0"
node update.cjs update
echo.
pause
