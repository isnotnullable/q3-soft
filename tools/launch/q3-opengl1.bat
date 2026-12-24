@echo off
rem Quake 3 with the OpenGL 1 renderer, the reference picture renderer_soft matches.
rem Put this next to ioquake3.exe. Extra arguments are passed on.
cd /d "%~dp0"
start "" ioquake3.exe +set cl_renderer opengl1 %*
