/*
===========================================================================
Copyright (C) 1999-2005 Id Software, Inc.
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
** sdl_swimp.c: renderer_soft's window. Takes the place of sdl_glimp.c.
**
** Opens an SDL window with no OpenGL context, points the qgl* function
** pointers at the software GL subset (sw_gl.c), and shows each finished
** frame by copying the 32-bit colour buffer into the window's own surface
** (SDL_GetWindowSurface / SDL_UpdateWindowSurface): no GPU, no 3D driver.
*/
#ifdef USE_LOCAL_HEADERS
#	include "SDL.h"
#else
#	include <SDL.h>
#endif

#include "../renderercommon/tr_common.h"
#include "../sys/sys_local.h"
#include "../renderersoft/sw_local.h"
#include "sdl_icon.h"

#define R_MODE_FALLBACK 3	// 640 * 480, as in sdl_glimp.c

SDL_Window *SDL_window = NULL;

/*
** Display gamma, done in software. GL1 sets a hardware gamma ramp for r_gamma
** and, in fullscreen, for overbright lighting (R_SetColorMappings), and
** applies the same table to its screenshots. renderer_soft reports gamma
** support the same way and applies the ramp while copying each frame to the
** window, so fullscreen and windowed pictures match GL1's in both modes.
*/
static byte		gammaTable[3][256];
static qboolean	gammaIdentity = qtrue;

cvar_t *r_allowResize;
cvar_t *r_centerWindow;

int qglMajorVersion = 1, qglMinorVersion = 1;
int qglesMajorVersion, qglesMinorVersion;

void (APIENTRYP qglActiveTextureARB) (GLenum texture);
void (APIENTRYP qglClientActiveTextureARB) (GLenum texture);
void (APIENTRYP qglMultiTexCoord2fARB) (GLenum target, GLfloat s, GLfloat t);

void (APIENTRYP qglLockArraysEXT) (GLint first, GLsizei count);
void (APIENTRYP qglUnlockArraysEXT) (void);

#define GLE(ret, name, ...) name##proc * qgl##name = NULL;
QGL_1_1_PROCS;
QGL_1_1_FIXED_FUNCTION_PROCS;
QGL_DESKTOP_1_1_PROCS;
QGL_DESKTOP_1_1_FIXED_FUNCTION_PROCS;
QGL_ES_1_1_PROCS;
QGL_ES_1_1_FIXED_FUNCTION_PROCS;
QGL_1_3_PROCS;
QGL_1_5_PROCS;
QGL_2_0_PROCS;
QGL_3_0_PROCS;
QGL_ARB_occlusion_query_PROCS;
QGL_ARB_framebuffer_object_PROCS;
QGL_ARB_vertex_array_object_PROCS;
QGL_EXT_direct_state_access_PROCS;
#undef GLE

/*
===============
GLimp_Shutdown
===============
*/
void GLimp_Shutdown( void )
{
	ri.IN_Shutdown();

	SW_ShutdownFramebuffer();
	if ( SDL_window )
	{
		SDL_DestroyWindow( SDL_window );
		SDL_window = NULL;
	}
	SDL_QuitSubSystem( SDL_INIT_VIDEO );
}

void GLimp_Minimize( void )
{
	SDL_MinimizeWindow( SDL_window );
}

void GLimp_LogComment( char *comment )
{
}

void GLimp_SetGamma( unsigned char red[256], unsigned char green[256], unsigned char blue[256] )
{
	int i;
	gammaIdentity = qtrue;
	for ( i = 0; i < 256; i++ )
	{
		gammaTable[0][i] = red[i];
		gammaTable[1][i] = green[i];
		gammaTable[2][i] = blue[i];
		if ( red[i] != i || green[i] != i || blue[i] != i )
			gammaIdentity = qfalse;
	}
}

/*
===============
GLimp_SetMode

The window, its size and the framebuffer. No GL context is made.
===============
*/
static qboolean GLimp_SetMode( int mode, qboolean fullscreen, qboolean noborder )
{
	Uint32			flags = SDL_WINDOW_HIDDEN;
	SDL_DisplayMode	desktopMode;
	int				display = 0;
	int				x = SDL_WINDOWPOS_UNDEFINED, y = SDL_WINDOWPOS_UNDEFINED;
	SDL_Surface		*icon = NULL;

	ri.Printf( PRINT_ALL, "Initializing software display\n" );

	if ( r_allowResize->integer )
		flags |= SDL_WINDOW_RESIZABLE;

	if ( SDL_window != NULL )
	{
		display = SDL_GetWindowDisplayIndex( SDL_window );
		if ( display < 0 )
			display = 0;
	}

	if ( SDL_GetDesktopDisplayMode( display, &desktopMode ) == 0 )
	{
		displayAspect = (float)desktopMode.w / (float)desktopMode.h;
		ri.Printf( PRINT_ALL, "Display aspect: %.3f\n", displayAspect );
	}
	else
	{
		Com_Memset( &desktopMode, 0, sizeof( desktopMode ) );
		ri.Printf( PRINT_ALL, "Cannot determine display aspect, assuming 1.333\n" );
	}

	ri.Printf( PRINT_ALL, "...setting mode %d:", mode );
	if ( mode == -2 )
	{
		if ( desktopMode.h > 0 )
		{
			glConfig.vidWidth = desktopMode.w;
			glConfig.vidHeight = desktopMode.h;
		}
		else
		{
			glConfig.vidWidth = 640;
			glConfig.vidHeight = 480;
		}
		glConfig.windowAspect = (float)glConfig.vidWidth / (float)glConfig.vidHeight;
	}
	else if ( !R_GetModeInfo( &glConfig.vidWidth, &glConfig.vidHeight, &glConfig.windowAspect, mode ) )
	{
		ri.Printf( PRINT_ALL, " invalid mode\n" );
		return qfalse;
	}
	ri.Printf( PRINT_ALL, " %d %d\n", glConfig.vidWidth, glConfig.vidHeight );

	if ( r_centerWindow->integer && !fullscreen && desktopMode.w > 0 )
	{
		x = ( desktopMode.w / 2 ) - ( glConfig.vidWidth / 2 );
		y = ( desktopMode.h / 2 ) - ( glConfig.vidHeight / 2 );
	}

	if ( SDL_window != NULL )
	{
		SDL_GetWindowPosition( SDL_window, &x, &y );
		SDL_DestroyWindow( SDL_window );
		SDL_window = NULL;
	}

	if ( fullscreen )
	{
		flags |= SDL_WINDOW_FULLSCREEN;
		glConfig.isFullscreen = qtrue;
	}
	else
	{
		if ( noborder )
			flags |= SDL_WINDOW_BORDERLESS;
		glConfig.isFullscreen = qfalse;
	}

	SDL_window = SDL_CreateWindow( CLIENT_WINDOW_TITLE, x, y, glConfig.vidWidth, glConfig.vidHeight, flags );
	if ( !SDL_window )
	{
		ri.Printf( PRINT_ALL, "SDL_CreateWindow failed: %s\n", SDL_GetError() );
		return qfalse;
	}

	if ( fullscreen )
	{
		SDL_DisplayMode fsMode;
		fsMode.format = SDL_PIXELFORMAT_RGB888;
		fsMode.w = glConfig.vidWidth;
		fsMode.h = glConfig.vidHeight;
		fsMode.refresh_rate = glConfig.displayFrequency = ri.Cvar_VariableIntegerValue( "r_displayRefresh" );
		fsMode.driverdata = NULL;
		if ( SDL_SetWindowDisplayMode( SDL_window, &fsMode ) < 0 )
			ri.Printf( PRINT_DEVELOPER, "SDL_SetWindowDisplayMode failed: %s\n", SDL_GetError() );
	}

#ifdef USE_ICON
	icon = SDL_CreateRGBSurfaceFrom(
			(void *)CLIENT_WINDOW_ICON.pixel_data,
			CLIENT_WINDOW_ICON.width,
			CLIENT_WINDOW_ICON.height,
			CLIENT_WINDOW_ICON.bytes_per_pixel * 8,
			CLIENT_WINDOW_ICON.bytes_per_pixel * CLIENT_WINDOW_ICON.width,
#ifdef Q3_LITTLE_ENDIAN
			0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000
#else
			0xFF000000, 0x00FF0000, 0x0000FF00, 0x000000FF
#endif
			);
	if ( icon )
	{
		SDL_SetWindowIcon( SDL_window, icon );
		SDL_FreeSurface( icon );
	}
#endif

	SDL_ShowWindow( SDL_window );

	// the window may have been given another size (fullscreen, tiling window
	// managers): draw at the size it really has
	{
		int w, h;
		SDL_GetWindowSize( SDL_window, &w, &h );
		if ( w > 0 && h > 0 && ( w != glConfig.vidWidth || h != glConfig.vidHeight ) )
		{
			ri.Printf( PRINT_ALL, "...window is %dx%d\n", w, h );
			glConfig.vidWidth = w;
			glConfig.vidHeight = h;
		}
	}

	if ( !SW_InitFramebuffer( glConfig.vidWidth, glConfig.vidHeight ) )
	{
		ri.Printf( PRINT_ALL, "Couldn't allocate a %dx%d framebuffer\n", glConfig.vidWidth, glConfig.vidHeight );
		return qfalse;
	}

	glConfig.colorBits = 32;
	glConfig.depthBits = 24;
	// sw_gl.c has an 8-bit stencil buffer, so cg_shadows 2 volume shadows and
	// r_measureOverdraw work (both need stencilBits >= 4); r_stencilbits 0
	// turns it off as it does for GL1
	glConfig.stencilBits = r_stencilbits->integer > 0 ? 8 : 0;
	glConfig.stereoEnabled = qfalse;
	return qtrue;
}

static qboolean GLimp_StartDriverAndSetMode( int mode, qboolean fullscreen, qboolean noborder )
{
	if ( !SDL_WasInit( SDL_INIT_VIDEO ) )
	{
		const char *driverName;

		if ( SDL_Init( SDL_INIT_VIDEO ) != 0 )
		{
			ri.Printf( PRINT_ALL, "SDL_Init( SDL_INIT_VIDEO ) FAILED (%s)\n", SDL_GetError() );
			return qfalse;
		}
		driverName = SDL_GetCurrentVideoDriver();
		ri.Printf( PRINT_ALL, "SDL using driver \"%s\"\n", driverName );
		ri.Cvar_Set( "r_sdlDriver", driverName );
	}

	if ( fullscreen && ri.Cvar_VariableIntegerValue( "in_nograb" ) )
	{
		ri.Printf( PRINT_ALL, "Fullscreen not allowed with in_nograb 1\n" );
		ri.Cvar_Set( "r_fullscreen", "0" );
		r_fullscreen->modified = qfalse;
		fullscreen = qfalse;
	}

	return GLimp_SetMode( mode, fullscreen, noborder );
}

/*
===============
GLimp_Init

Called from renderer_opengl1's InitOpenGL, as for a GL driver.
===============
*/
void GLimp_Init( qboolean fixedFunction )
{
	r_allowResize = ri.Cvar_Get( "r_allowResize", "0", CVAR_ARCHIVE | CVAR_LATCH );
	r_centerWindow = ri.Cvar_Get( "r_centerWindow", "0", CVAR_ARCHIVE | CVAR_LATCH );
	ri.Cvar_Get( "r_sdlDriver", "", CVAR_ROM );

	if ( ri.Cvar_VariableIntegerValue( "com_abnormalExit" ) )
	{
		ri.Cvar_Set( "r_mode", va( "%d", R_MODE_FALLBACK ) );
		ri.Cvar_Set( "r_fullscreen", "0" );
		ri.Cvar_Set( "r_centerWindow", "0" );
		ri.Cvar_Set( "com_abnormalExit", "0" );
	}

	ri.Sys_GLimpInit();

	if ( !GLimp_StartDriverAndSetMode( r_mode->integer, r_fullscreen->integer, r_noborder->integer ) &&
		!GLimp_StartDriverAndSetMode( R_MODE_FALLBACK, qfalse, qfalse ) )
	{
		ri.Error( ERR_FATAL, "GLimp_Init() - could not open a window for the software renderer" );
	}

	SW_ResetState();
	SW_SetGLProcs();

	glConfig.driverType = GLDRV_ICD;
	glConfig.hardwareType = GLHW_GENERIC;
	// gamma ramp applied in software at present (GLimp_SetGamma), like a
	// hardware ramp, so r_gamma and fullscreen overbright work as in GL1
	glConfig.deviceSupportsGamma = !r_ignorehwgamma->integer;
	gammaIdentity = qtrue;
	glConfig.textureCompression = TC_NONE;
	glConfig.textureEnvAddAvailable = qfalse;
	glConfig.numTextureUnits = 1;
	// sw_gl.c clamps to the edge texel for every non-repeat wrap; GL1 also
	// skips its half-texel sky inset when this is set, as on any GL 1.2 driver
	haveClampToEdge = qtrue;

	Q_strncpyz( glConfig.vendor_string, (char *)qglGetString( GL_VENDOR ), sizeof( glConfig.vendor_string ) );
	Q_strncpyz( glConfig.renderer_string, (char *)qglGetString( GL_RENDERER ), sizeof( glConfig.renderer_string ) );
	Q_strncpyz( glConfig.version_string, (char *)qglGetString( GL_VERSION ), sizeof( glConfig.version_string ) );
	Q_strncpyz( glConfig.extensions_string, (char *)qglGetString( GL_EXTENSIONS ), sizeof( glConfig.extensions_string ) );

	ri.Cvar_Get( "r_availableModes", "", CVAR_ROM );

	ri.IN_Init( SDL_window );
}

/*
===============
GLimp_EndFrame

Show the finished frame: copy the colour buffer into the window surface.
===============
*/
void GLimp_EndFrame( void )
{
	Uint64		start = SDL_GetPerformanceCounter();
	SDL_Surface	*surf = SDL_GetWindowSurface( SDL_window );

	if ( surf && swFb.color )
	{
		int w = MIN( surf->w, swFb.width ), h = MIN( surf->h, swFb.height );

		if ( SDL_MUSTLOCK( surf ) )
			SDL_LockSurface( surf );
		qboolean direct = surf->format->format == SDL_PIXELFORMAT_RGB888 || surf->format->format == SDL_PIXELFORMAT_ARGB8888;
		int y, x;
		for ( y = 0; y < h; y++ )
		{
			const unsigned	*src = swFb.color + y * swFb.width;
			unsigned		row[8192];
			unsigned		*dst = direct ? (unsigned *)( (byte *)surf->pixels + y * surf->pitch ) : row;

			if ( !direct && w > (int)ARRAY_LEN( row ) )
				break;
			if ( gammaIdentity )
			{
				memcpy( dst, src, w * 4 );
			}
			else
			{
				for ( x = 0; x < w; x++ )
				{
					unsigned c = src[x];
					dst[x] = ( c & 0xff000000 ) | ( gammaTable[0][( c >> 16 ) & 255] << 16 ) |
						( gammaTable[1][( c >> 8 ) & 255] << 8 ) | gammaTable[2][c & 255];
				}
			}
			if ( !direct )
				SDL_ConvertPixels( w, 1, SDL_PIXELFORMAT_ARGB8888, row, w * 4,
					surf->format->format, (byte *)surf->pixels + y * surf->pitch, surf->pitch );
		}
		if ( SDL_MUSTLOCK( surf ) )
			SDL_UnlockSurface( surf );
		SDL_UpdateWindowSurface( SDL_window );
	}

	// time showing the frame, for the benchmark results (present_ms, cl_bench.c)
	ri.Cvar_Set( "r_bench_present_ms", va( "%.3f",
		( SDL_GetPerformanceCounter() - start ) * 1000.0 / SDL_GetPerformanceFrequency() ) );

	if ( r_fullscreen->modified )
	{
		qboolean fullscreen = !!( SDL_GetWindowFlags( SDL_window ) & SDL_WINDOW_FULLSCREEN );

		if ( r_fullscreen->integer && ri.Cvar_VariableIntegerValue( "in_nograb" ) )
		{
			ri.Printf( PRINT_ALL, "Fullscreen not allowed with in_nograb 1\n" );
			ri.Cvar_Set( "r_fullscreen", "0" );
		}
		else if ( !!r_fullscreen->integer != fullscreen )
		{
			// the framebuffer is sized for the window: rebuild everything
			ri.Cmd_ExecuteText( EXEC_APPEND, "vid_restart\n" );
		}
		r_fullscreen->modified = qfalse;
	}
}
