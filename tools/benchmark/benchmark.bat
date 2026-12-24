@echo off
rem Runs benchmark.ps1 (see there). Put both next to ioquake3.exe.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0benchmark.ps1" %*
pause
