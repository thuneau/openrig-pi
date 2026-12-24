@echo off
title Set up WiFi
cd /d "%~dp0"
node update.cjs wifi
echo.
pause
