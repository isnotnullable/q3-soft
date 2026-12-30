@echo off
rem Quake 3 with the software renderer (renderer_soft: no GPU or 3D driver needed).
rem Put this next to ioquake3.exe. Extra arguments are passed on, e.g.
rem   q3-soft.bat +set r_mode -2 +set r_fullscreen 1
cd /d "%~dp0"
start "" ioquake3.exe +set cl_renderer soft %*
