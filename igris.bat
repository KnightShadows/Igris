@echo off
title Igris Manager
cd /d "%~dp0"
if exist "build-release\igris.exe" (
    "build-release\igris.exe" %*
) else (
    "build\igris.exe" %*
)
