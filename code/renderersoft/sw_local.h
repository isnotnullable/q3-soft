/*
===========================================================================
Copyright (C) 2026 q3-soft contributors

This file is part of q3-soft, a fork of ioquake3.

q3-soft is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.

q3-soft is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
A PARTICULAR PURPOSE.  See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
q3-soft; if not, write to the Free Software Foundation, Inc., 51 Franklin St,
Fifth Floor, Boston, MA  02110-1301  USA
===========================================================================
*/
/*
** sw_local.h: renderer_soft's software GL 1.x subset.
**
** renderer_soft is renderer_opengl1's front and back end over a small
** software implementation of the GL 1.1 calls that renderer uses: the qgl*
** function pointers point here instead of into an OpenGL driver
** (sdl_swimp.c sets them). Nothing in this library talks to a GPU.
**
** The colour buffer is 32-bit 0xAARRGGBB, stored top row first; the depth
** buffer is 32-bit float; the stencil buffer is 8 bits. GL's window
** coordinates (origin bottom left) are turned into rows at the viewport,
** scissor and read-back.
*/
#ifndef SW_LOCAL_H
#define SW_LOCAL_H

#include "../qcommon/q_shared.h"
#include "../renderercommon/qgl.h"

// the qgl* pointers renderer_opengl1 calls (defined in sdl_swimp.c)
#define GLE(ret, name, ...) extern name##proc * qgl##name;
QGL_1_1_PROCS;
QGL_1_1_FIXED_FUNCTION_PROCS;
QGL_DESKTOP_1_1_PROCS;
QGL_DESKTOP_1_1_FIXED_FUNCTION_PROCS;
#undef GLE

typedef struct {
	int			width, height;		// window size in pixels
	unsigned	*color;				// width*height, 0xAARRGGBB, top row first
	float		*depth;				// width*height, 0 near .. 1 far
	byte		*stencil;			// width*height, 8-bit stencil values
} swFramebuffer_t;

extern swFramebuffer_t	swFb;

// sw_gl.c
qboolean	SW_InitFramebuffer( int width, int height );
void		SW_ShutdownFramebuffer( void );
void		SW_SetGLProcs( void );		// point every qgl* this renderer uses at sw_gl.c
void		SW_ClearGLProcs( void );
void		SW_ResetState( void );
const char	*SW_RendererString( void );

#endif
