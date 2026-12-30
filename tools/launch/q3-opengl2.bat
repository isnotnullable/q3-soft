@echo off
rem Quake 3 with the OpenGL 2 renderer (ioquake3's modern GL renderer), for comparison.
rem Put this next to ioquake3.exe. Extra arguments are passed on.
cd /d "%~dp0"
start "" ioquake3.exe +set cl_renderer opengl2 %*
