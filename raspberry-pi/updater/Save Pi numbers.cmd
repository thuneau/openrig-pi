@echo off
title Save Pi numbers
cd /d "%~dp0"
node update.cjs report
echo.
pause
