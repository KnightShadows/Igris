@echo off
title Igris Browser
cd /d "%~dp0"
if exist "build-release\igris.exe" (
    "build-release\igris.exe" %*
) else (
    "build\igris.exe" %*
)
