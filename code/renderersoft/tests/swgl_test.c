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
** swgl_test: the software GL subset against a real OpenGL, call for call.
**
**   swgl_test <out dir> [soft|gl]
**
** Draws a set of scenes made only of generated textures and geometry (no
** game data), each exercising what Quake 3's shaders use: perspective
** texturing with mipmaps, every blend mode, alpha test, multi-pass depth
** EQUAL, polygon offset, culling, the user clip plane, depth range, scissor,
** wrap modes, vertex colours, the stencil buffer (cg_shadows 2 volume
** shadows) and lines and points (r_showtris, r_shownormals). "soft" draws them with sw_gl.c; "gl" draws
** the very same calls through an OpenGL context (on a machine with no GPU,
** Mesa llvmpipe), and each scene is saved as <scene>-<renderer>.tga.
** tools/scenes/compare.py then compares the two sets.
*/
#ifdef USE_LOCAL_HEADERS
#	include "SDL.h"
#else
#	include <SDL.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>

#include "../sw_local.h"

#define W 320
#define H 240

// the qgl* pointers the software subset fills in (sdl_swimp.c in the game)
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
#undef GLE

// q_shared.c's reporting hooks (the game supplies these)
void QDECL Com_Printf( const char *fmt, ... ) {
	va_list ap;
	va_start( ap, fmt );
	vprintf( fmt, ap );
	va_end( ap );
}

void QDECL Com_Error( int level, const char *fmt, ... ) {
	va_list ap;
	va_start( ap, fmt );
	vfprintf( stderr, fmt, ap );
	va_end( ap );
	exit( 1 );
}

static void LoadRealGL( void ) {
#define GLE(ret, name, ...) qgl##name = (name##proc *)SDL_GL_GetProcAddress( "gl" #name );
	QGL_1_1_PROCS;
	QGL_1_1_FIXED_FUNCTION_PROCS;
	QGL_DESKTOP_1_1_PROCS;
	QGL_DESKTOP_1_1_FIXED_FUNCTION_PROCS;
#undef GLE
}

/*
==============================================================================
textures, all generated
==============================================================================
*/

static GLuint	texChecker, texGradient, texLight, texSmall;

// upload with a box-filtered mip chain, like renderer_opengl1 does
static GLuint MakeTexture( int w, int h, byte *rgba, qboolean mipmap, GLenum minf, GLenum magf, GLenum wrap ) {
	GLuint	t;
	int		level = 0;
	byte	*buf = malloc( w * h * 4 );

	memcpy( buf, rgba, w * h * 4 );
	qglGenTextures( 1, &t );
	qglBindTexture( GL_TEXTURE_2D, t );
	qglTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf );
	while ( mipmap && ( w > 1 || h > 1 ) ) {
		int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1, x, y, c;
		byte *n = malloc( nw * nh * 4 );
		for ( y = 0; y < nh; y++ )
			for ( x = 0; x < nw; x++ )
				for ( c = 0; c < 4; c++ ) {
					int x0 = x * 2, y0 = y * 2, x1 = MIN( x0 + 1, w - 1 ), y1 = MIN( y0 + 1, h - 1 );
					n[( y * nw + x ) * 4 + c] = ( buf[( y0 * w + x0 ) * 4 + c] + buf[( y0 * w + x1 ) * 4 + c] +
						buf[( y1 * w + x0 ) * 4 + c] + buf[( y1 * w + x1 ) * 4 + c] + 2 ) / 4;
				}
		free( buf );
		buf = n; w = nw; h = nh;
		qglTexImage2D( GL_TEXTURE_2D, ++level, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf );
	}
	free( buf );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minf );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magf );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap );
	return t;
}

static void MakeTextures( void ) {
	static byte	img[256 * 256 * 4];
	int			x, y;

	// coloured checker with a fine pattern inside, so wrong mips show
	for ( y = 0; y < 256; y++ )
		for ( x = 0; x < 256; x++ ) {
			byte *p = img + ( y * 256 + x ) * 4;
			int big = ( ( x >> 5 ) ^ ( y >> 5 ) ) & 1, fine = ( ( x >> 1 ) ^ ( y >> 1 ) ) & 1;
			p[0] = big ? 220 : 40 + fine * 60;
			p[1] = big ? 180 - fine * 80 : 90;
			p[2] = big ? 60 : 200;
			p[3] = 255;
		}
	texChecker = MakeTexture( 256, 256, img, qtrue, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR, GL_REPEAT );

	// alpha gradient left to right, colour top to bottom
	for ( y = 0; y < 64; y++ )
		for ( x = 0; x < 64; x++ ) {
			byte *p = img + ( y * 64 + x ) * 4;
			p[0] = 255; p[1] = y * 4; p[2] = 255 - y * 4; p[3] = x * 4 + 2;
		}
	texGradient = MakeTexture( 64, 64, img, qfalse, GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE );

	// a lightmap-like soft blob
	for ( y = 0; y < 32; y++ )
		for ( x = 0; x < 32; x++ ) {
			byte	*p = img + ( y * 32 + x ) * 4;
			float	d = sqrtf( ( x - 15.5f ) * ( x - 15.5f ) + ( y - 15.5f ) * ( y - 15.5f ) ) / 16.0f;
			int		v = (int)( 255 * ( 1.0f - MIN( d, 1.0f ) ) );
			p[0] = v; p[1] = v * 3 / 4 + 40; p[2] = 80; p[3] = 255;
		}
	texLight = MakeTexture( 32, 32, img, qfalse, GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE );

	// 4x4 for magnification and wrap tests
	for ( y = 0; y < 4; y++ )
		for ( x = 0; x < 4; x++ ) {
			byte *p = img + ( y * 4 + x ) * 4;
			p[0] = x * 80; p[1] = y * 80; p[2] = ( x ^ y ) * 60; p[3] = 255;
		}
	texSmall = MakeTexture( 4, 4, img, qfalse, GL_NEAREST, GL_NEAREST, GL_REPEAT );
}

/*
==============================================================================
helpers
==============================================================================
*/

static void Perspective( float fovY ) {
	float t = 4.0f * tanf( fovY * 0.5f * (float)M_PI / 180.0f ), r = t * W / H;
	qglMatrixMode( GL_PROJECTION );
	qglLoadIdentity();
	qglFrustum( -r, r, -t, t, 4, 4096 );
	qglMatrixMode( GL_MODELVIEW );
	qglLoadIdentity();
}

static void Ortho( void ) {
	qglMatrixMode( GL_PROJECTION );
	qglLoadIdentity();
	qglOrtho( 0, W, H, 0, 0, 1 );
	qglMatrixMode( GL_MODELVIEW );
	qglLoadIdentity();
}

static void Reset( void ) {
	qglViewport( 0, 0, W, H );
	qglScissor( 0, 0, W, H );
	qglDisable( GL_SCISSOR_TEST );
	qglDepthRange( 0, 1 );
	qglClearColor( 0.1f, 0.1f, 0.15f, 1 );
	qglClearDepth( 1 );
	qglClearStencil( 0 );
	qglDepthMask( GL_TRUE );
	qglColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	qglStencilMask( 255 );
	qglClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
	qglDisable( GL_STENCIL_TEST );
	qglStencilFunc( GL_ALWAYS, 0, 255 );
	qglStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	qglPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	qglDisable( GL_BLEND );
	qglDisable( GL_ALPHA_TEST );
	qglDisable( GL_CULL_FACE );
	qglDisable( GL_POLYGON_OFFSET_FILL );
	qglDisable( GL_CLIP_PLANE0 );
	qglEnable( GL_DEPTH_TEST );
	qglDepthFunc( GL_LEQUAL );
	qglEnable( GL_TEXTURE_2D );
	qglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE );
	qglColor4f( 1, 1, 1, 1 );
	qglShadeModel( GL_SMOOTH );
}

// a quad from four corners with texcoords, immediate mode
static void Quad( const float *p0, const float *p1, const float *p2, const float *p3, float s0, float t0, float s1, float t1 ) {
	qglBegin( GL_QUADS );
	qglTexCoord2f( s0, t0 ); qglVertex3fv( p0 );
	qglTexCoord2f( s1, t0 ); qglVertex3fv( p1 );
	qglTexCoord2f( s1, t1 ); qglVertex3fv( p2 );
	qglTexCoord2f( s0, t1 ); qglVertex3fv( p3 );
	qglEnd();
}

static void Rect2D( float x, float y, float w, float h, float s0, float t0, float s1, float t1 ) {
	float a[3] = { x, y, 0 }, b[3] = { x + w, y, 0 }, c[3] = { x + w, y + h, 0 }, d[3] = { x, y + h, 0 };
	Quad( a, b, c, d, s0, t0, s1, t1 );
}

// an untextured 2D rectangle at a depth (Ortho maps eye z 0..-1 to depth 0..1)
static void FlatRect( float x, float y, float w, float h, float depth ) {
	float a[3] = { x, y, -depth }, b[3] = { x + w, y, -depth }, c[3] = { x + w, y + h, -depth }, d[3] = { x, y + h, -depth };
	Quad( a, b, c, d, 0, 0, 1, 1 );
}

// a closed box, every face counter-clockwise seen from outside
static void Box( const float *mins, const float *maxs ) {
	static const int faces[6][4] = {
		{ 0, 1, 3, 2 }, { 4, 6, 7, 5 },		// -x, +x
		{ 0, 4, 5, 1 }, { 2, 3, 7, 6 },		// -y, +y
		{ 0, 2, 6, 4 }, { 1, 5, 7, 3 },		// -z, +z
	};
	float	v[8][3];
	int		i;
	for ( i = 0; i < 8; i++ ) {
		v[i][0] = ( i & 4 ) ? maxs[0] : mins[0];
		v[i][1] = ( i & 2 ) ? maxs[1] : mins[1];
		v[i][2] = ( i & 1 ) ? maxs[2] : mins[2];
	}
	for ( i = 0; i < 6; i++ )
		Quad( v[faces[i][0]], v[faces[i][1]], v[faces[i][2]], v[faces[i][3]], 0, 0, 1, 1 );
}

// a long floor receding from the eye, through vertex arrays and glDrawElements
static void Floor( float z, float size, float rep ) {
	static float	xyz[4][4], st[4][2];
	static byte		rgba[4][4];
	static GLuint	idx[6] = { 0, 1, 2, 0, 2, 3 };
	int				i;
	float			c[4][2] = { { -size, 0 }, { size, 0 }, { size, -size * 4 }, { -size, -size * 4 } };
	for ( i = 0; i < 4; i++ ) {
		xyz[i][0] = c[i][0]; xyz[i][1] = z; xyz[i][2] = c[i][1] - 8; xyz[i][3] = 1;
		st[i][0] = ( c[i][0] / size ) * rep; st[i][1] = ( c[i][1] / size ) * rep;
		rgba[i][0] = rgba[i][1] = rgba[i][2] = rgba[i][3] = 255;
	}
	qglEnableClientState( GL_VERTEX_ARRAY );
	qglEnableClientState( GL_TEXTURE_COORD_ARRAY );
	qglEnableClientState( GL_COLOR_ARRAY );
	qglVertexPointer( 3, GL_FLOAT, 16, xyz );
	qglTexCoordPointer( 2, GL_FLOAT, 0, st );
	qglColorPointer( 4, GL_UNSIGNED_BYTE, 0, rgba );
	qglDrawElements( GL_TRIANGLES, 6, GL_UNSIGNED_INT, idx );
	qglDisableClientState( GL_COLOR_ARRAY );
	qglDisableClientState( GL_TEXTURE_COORD_ARRAY );
	qglDisableClientState( GL_VERTEX_ARRAY );
}

/*
==============================================================================
scenes
==============================================================================
*/

static void Scene_Floor( void ) {		// perspective, mipmaps, repeat
	Reset();
	Perspective( 75 );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	Floor( -24, 512, 8 );
}

static void Scene_Trilinear( void ) {	// GL_LINEAR_MIPMAP_LINEAR (r_textureMode)
	Reset();
	Perspective( 75 );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
	Floor( -24, 512, 8 );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST );
}

static void Scene_Blend( void ) {		// the blend modes Quake 3's shaders use
	static const GLenum modes[][2] = {
		{ GL_ONE, GL_ZERO }, { GL_DST_COLOR, GL_ZERO }, { GL_ONE, GL_ONE },
		{ GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA }, { GL_ZERO, GL_ONE_MINUS_SRC_COLOR },
		{ GL_DST_COLOR, GL_SRC_COLOR }, { GL_ONE_MINUS_DST_COLOR, GL_ONE }, { GL_SRC_ALPHA, GL_ONE },
		{ GL_ONE, GL_ONE_MINUS_SRC_ALPHA }, { GL_ZERO, GL_SRC_COLOR }, { GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA },
		{ GL_SRC_ALPHA_SATURATE, GL_ONE },
	};
	int i;
	Reset();
	Ortho();
	qglDisable( GL_DEPTH_TEST );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	Rect2D( 0, 0, W, H, 0, 0, 2, 1.5f );
	qglEnable( GL_BLEND );
	qglBindTexture( GL_TEXTURE_2D, texGradient );
	for ( i = 0; i < 12; i++ ) {
		qglBlendFunc( modes[i][0], modes[i][1] );
		qglColor4f( 1, 0.8f, 0.6f, 0.9f );
		Rect2D( 8 + ( i % 4 ) * 78, 8 + ( i / 4 ) * 78, 70, 70, 0, 0, 1, 1 );
	}
}

static void Scene_AlphaTest( void ) {	// GT0, LT128, GE128
	static const struct { GLenum f; float r; } tests[3] = { { GL_GREATER, 0 }, { GL_LESS, 0.5f }, { GL_GEQUAL, 0.5f } };
	int i;
	Reset();
	Ortho();
	qglBindTexture( GL_TEXTURE_2D, texGradient );
	qglEnable( GL_ALPHA_TEST );
	for ( i = 0; i < 3; i++ ) {
		qglAlphaFunc( tests[i].f, tests[i].r );
		Rect2D( 10 + i * 102, 40, 96, 160, 0, 0, 1, 1 );
	}
}

static void Scene_MultiPass( void ) {	// texture, then lightmap with depth EQUAL and DST_COLOR ZERO
	float a[3] = { -60, -40, -100 }, b[3] = { 60, -40, -160 }, c[3] = { 60, 40, -160 }, d[3] = { -60, 40, -100 };
	Reset();
	Perspective( 75 );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	Quad( a, b, c, d, 0, 0, 3, 2 );
	qglDepthFunc( GL_EQUAL );
	qglDepthMask( GL_FALSE );
	qglEnable( GL_BLEND );
	qglBlendFunc( GL_DST_COLOR, GL_ZERO );
	qglBindTexture( GL_TEXTURE_2D, texLight );
	Quad( a, b, c, d, 0, 0, 1, 1 );
	qglBlendFunc( GL_ONE, GL_ONE );		// an additive glow pass on top
	qglColor4f( 0.2f, 0.1f, 0.0f, 1 );
	qglBindTexture( GL_TEXTURE_2D, texGradient );
	Quad( a, b, c, d, 0, 0, 1, 1 );
}

static void Scene_PolygonOffset( void ) {	// a decal on a slanted wall
	float a[3] = { -80, -50, -90 }, b[3] = { 80, -50, -200 }, c[3] = { 80, 50, -200 }, d[3] = { -80, 50, -90 };
	float e[3] = { -20, -15, -131.25f }, f[3] = { 20, -15, -158.75f }, g[3] = { 20, 15, -158.75f }, h[3] = { -20, 15, -131.25f };
	Reset();
	Perspective( 75 );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	Quad( a, b, c, d, 0, 0, 2, 1 );
	qglEnable( GL_POLYGON_OFFSET_FILL );
	qglPolygonOffset( -1, -2 );		// renderer_opengl1's r_offsetFactor, r_offsetUnits
	qglEnable( GL_BLEND );
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	qglBindTexture( GL_TEXTURE_2D, texGradient );
	Quad( e, f, g, h, 0, 0, 1, 1 );
}

static void Scene_CullClipRange( void ) {	// culling, user clip plane, depth range, scissor
	float	a[3] = { -70, -30, -120 }, b[3] = { -10, -30, -120 }, c[3] = { -10, 30, -120 }, d[3] = { -70, 30, -120 };
	float	e[3] = { 10, -30, -120 }, f[3] = { 70, -30, -120 }, g[3] = { 70, 30, -120 }, h[3] = { 10, 30, -120 };
	double	plane[4] = { 1, 1, 0, 20 };
	Reset();
	Perspective( 75 );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	qglEnable( GL_CULL_FACE );
	qglCullFace( GL_FRONT );			// renderer_opengl1 culls GL_FRONT for its mirrored frame
	Quad( a, b, c, d, 0, 0, 1, 1 );		// counter-clockwise: front, culled
	Quad( h, g, f, e, 0, 0, 1, 1 );		// clockwise: back, drawn
	qglCullFace( GL_BACK );
	Quad( a, b, c, d, 0, 0, 1, 1 );		// now drawn
	qglDisable( GL_CULL_FACE );
	// user clip plane cuts a diagonal
	qglClipPlane( GL_CLIP_PLANE0, plane );
	qglEnable( GL_CLIP_PLANE0 );
	qglBindTexture( GL_TEXTURE_2D, texLight );
	{
		float p[3] = { -100, -70, -150 }, q[3] = { 100, -70, -150 }, r[3] = { 100, -40, -150 }, s[3] = { -100, -40, -150 };
		Quad( p, q, r, s, 0, 0, 4, 1 );
	}
	qglDisable( GL_CLIP_PLANE0 );
	// depth range hack (weapon): in front of everything though farther away
	qglDepthRange( 0, 0.3 );
	qglBindTexture( GL_TEXTURE_2D, texSmall );
	{
		float p[3] = { -20, 10, -400 }, q[3] = { 20, 10, -400 }, r[3] = { 20, 50, -400 }, s[3] = { -20, 50, -400 };
		Quad( p, q, r, s, 0, 0, 1, 1 );
	}
	qglDepthRange( 0, 1 );
	// scissor
	Ortho();
	qglEnable( GL_SCISSOR_TEST );
	qglScissor( 20, 20, 120, 40 );
	qglDisable( GL_DEPTH_TEST );
	qglBindTexture( GL_TEXTURE_2D, texGradient );
	Rect2D( 0, 150, W, 90, 0, 0, 1, 1 );
	qglDisable( GL_SCISSOR_TEST );
}

static void Scene_WrapFilter( void ) {	// nearest/linear magnification, repeat/clamp, vertex colours
	Reset();
	Ortho();
	qglDisable( GL_DEPTH_TEST );
	qglBindTexture( GL_TEXTURE_2D, texSmall );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
	Rect2D( 8, 8, 96, 96, -0.5f, -0.5f, 1.5f, 1.5f );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	Rect2D( 112, 8, 96, 96, -0.5f, -0.5f, 1.5f, 1.5f );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	Rect2D( 216, 8, 96, 96, -0.5f, -0.5f, 1.5f, 1.5f );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
	// gouraud colours, untextured
	qglDisable( GL_TEXTURE_2D );
	qglBegin( GL_TRIANGLES );
	qglColor4f( 1, 0, 0, 1 ); qglVertex2f( 20, 230 );
	qglColor4f( 0, 1, 0, 1 ); qglVertex2f( 160, 120 );
	qglColor4f( 0, 0, 1, 1 ); qglVertex2f( 300, 230 );
	qglEnd();
}

static void Scene_Stencil( void ) {		// cg_shadows 2: volumes counted in the stencil buffer, then darkened
	static const float	boxes[3][2][3] = {
		{ { -40, -60, -90 }, { 5, 0, -50 } },		// straddles the floor
		{ { -15, -50, -75 }, { 30, -10, -35 } },	// overlaps the first: still darkened once
		{ { 40, -10, -120 }, { 70, 20, -90 } },		// floats above the floor: no shadow
	};
	int i;
	Reset();
	Perspective( 75 );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	Floor( -24, 512, 8 );

	// RB_ShadowTessEnd: no colour or depth writes, front faces add, back faces take away
	qglDisable( GL_TEXTURE_2D );
	qglColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
	qglDepthMask( GL_FALSE );
	qglEnable( GL_STENCIL_TEST );
	qglStencilFunc( GL_ALWAYS, 1, 255 );
	qglEnable( GL_CULL_FACE );
	for ( i = 0; i < 3; i++ ) {
		qglCullFace( GL_BACK );
		qglStencilOp( GL_KEEP, GL_KEEP, GL_INCR );
		Box( boxes[i][0], boxes[i][1] );
		qglCullFace( GL_FRONT );
		qglStencilOp( GL_KEEP, GL_KEEP, GL_DECR );
		Box( boxes[i][0], boxes[i][1] );
	}
	qglDisable( GL_CULL_FACE );
	qglColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	qglDepthMask( GL_TRUE );

	// RB_ShadowFinish: darken where the count isn't zero
	qglStencilFunc( GL_NOTEQUAL, 0, 255 );
	qglStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	qglEnable( GL_BLEND );
	qglBlendFunc( GL_DST_COLOR, GL_ZERO );
	qglColor3f( 0.6f, 0.6f, 0.6f );
	{
		float a[3] = { -100, 100, -10 }, b[3] = { 100, 100, -10 }, c[3] = { 100, -100, -10 }, d[3] = { -100, -100, -10 };
		Quad( a, b, c, d, 0, 0, 1, 1 );
	}
	qglDisable( GL_STENCIL_TEST );
}

static void Scene_StencilOps( void ) {	// REPLACE, INVERT, INCR/DECR saturation, write and value masks, depth-fail op
	static const struct { GLenum f; int ref, mask; float r, g, b; } shows[] = {
		{ GL_EQUAL, 0x03, 0xff, 1, 0, 0 },		{ GL_EQUAL, 0x05, 0xff, 0, 1, 0 },
		{ GL_EQUAL, 0x85, 0xff, 0, 0, 1 },		{ GL_EQUAL, 0x0a, 0x0f, 1, 1, 0 },
		{ GL_LESS, 0x7f, 0xff, 0, 1, 1 },		{ GL_GEQUAL, 0x11, 0xff, 1, 0, 1 },
		{ GL_EQUAL, 0xff, 0xff, 1, 1, 1 },		{ GL_EQUAL, 0x00, 0xff, 0.5f, 0.2f, 0 },
		{ GL_EQUAL, 0x40, 0xff, 0, 0.5f, 0.2f },	{ GL_GREATER, 0x80, 0xf0, 0.3f, 0, 0.6f },
		{ GL_LEQUAL, 0x7a, 0xfe, 0.6f, 0.6f, 0.2f },	{ GL_NOTEQUAL, 0x80, 0xff, 0.1f, 0.3f, 0.1f },
		{ GL_NEVER, 0, 0xff, 1, 1, 1 },
	};
	unsigned i;
	Reset();
	Ortho();
	qglDisable( GL_DEPTH_TEST );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	Rect2D( 0, 0, W, H, 0, 0, 2, 1.5f );
	qglDisable( GL_TEXTURE_2D );

	// clear to 0x80, a scissored corner to 0x11
	qglClearStencil( 0x80 );
	qglClear( GL_STENCIL_BUFFER_BIT );
	qglEnable( GL_SCISSOR_TEST );
	qglScissor( 0, 0, 40, 40 );
	qglClearStencil( 0x11 );
	qglClear( GL_STENCIL_BUFFER_BIT );
	qglDisable( GL_SCISSOR_TEST );

	// with colour writes off, as shadow volumes draw
	qglColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
	qglEnable( GL_STENCIL_TEST );
	qglStencilFunc( GL_ALWAYS, 0x03, 0xff );
	qglStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );
	FlatRect( 20, 20, 180, 120, 0 );				// 0x03
	qglStencilMask( 0x0f );
	qglStencilFunc( GL_ALWAYS, 0xf5, 0xff );
	FlatRect( 120, 80, 100, 90, 0 );				// low bits only: 0x05 over A, 0x85 outside
	qglStencilMask( 0xff );
	qglStencilOp( GL_KEEP, GL_KEEP, GL_INVERT );
	FlatRect( 60, 150, 180, 60, 0 );				// 0x7f, 0xfa, 0x7a
	// saturation: 254 + 3 is 255, 1 - 3 is 0
	qglStencilFunc( GL_ALWAYS, 254, 0xff );
	qglStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );
	FlatRect( 250, 10, 60, 50, 0 );
	qglStencilFunc( GL_ALWAYS, 1, 0xff );
	FlatRect( 250, 70, 60, 50, 0 );
	qglStencilOp( GL_KEEP, GL_KEEP, GL_INCR );
	for ( i = 0; i < 3; i++ )
		FlatRect( 250, 10, 60, 50, 0 );
	qglStencilOp( GL_KEEP, GL_KEEP, GL_DECR );
	for ( i = 0; i < 3; i++ )
		FlatRect( 250, 70, 60, 50, 0 );
	// the fail op: a test that never passes zeroes where it is drawn
	qglStencilFunc( GL_NEVER, 0, 0xff );
	qglStencilOp( GL_ZERO, GL_KEEP, GL_KEEP );
	FlatRect( 280, 130, 30, 100, 0 );

	// the depth-fail op: an occluder in the depth buffer, then a rect behind it
	qglStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	qglEnable( GL_DEPTH_TEST );
	qglDepthFunc( GL_LESS );
	FlatRect( 10, 180, 60, 50, 0.3f );			// stencil KEEP; depth 0.3 written
	qglDepthMask( GL_FALSE );
	qglStencilFunc( GL_ALWAYS, 0x40, 0xff );
	qglStencilOp( GL_KEEP, GL_REPLACE, GL_INVERT );
	FlatRect( 40, 200, 70, 35, 0.6f );			// 0x40 behind, inverted beside
	qglDepthMask( GL_TRUE );
	qglDisable( GL_DEPTH_TEST );
	qglColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	// show each value with a translucent full-screen pass
	qglStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	qglEnable( GL_BLEND );
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	for ( i = 0; i < sizeof(shows) / sizeof(shows[0]); i++ ) {
		qglStencilFunc( shows[i].f, shows[i].ref, shows[i].mask );
		qglColor4f( shows[i].r, shows[i].g, shows[i].b, 0.5f );
		FlatRect( 0, 0, W, H, 0 );
	}
	qglDisable( GL_STENCIL_TEST );
}

static void Scene_Lines( void ) {	// lines, strips, loops and points over textured, depth-tested geometry
	float	a[3] = { -60, -40, -130 }, b[3] = { 60, -40, -130 }, c[3] = { 60, 40, -130 }, d[3] = { -60, 40, -130 };
	int		i;
	Reset();
	Perspective( 75 );
	qglBindTexture( GL_TEXTURE_2D, texChecker );
	Floor( -24, 512, 8 );
	qglBindTexture( GL_TEXTURE_2D, texLight );
	Quad( a, b, c, d, 0, 0, 1, 1 );				// a wall for lines to pass behind
	qglDisable( GL_TEXTURE_2D );

	// a line list: through the wall, behind it, along the floor, out of the screen,
	// and one through the near plane
	qglBegin( GL_LINES );
	qglColor3f( 1, 0, 0 ); qglVertex3f( -90, -10, -100 );
	qglColor3f( 1, 1, 0 ); qglVertex3f( 90, 10, -170 );
	qglColor3f( 0, 1, 0 ); qglVertex3f( -40, 30, -200 );
	qglColor3f( 0, 1, 1 ); qglVertex3f( 50, -20, -180 );
	qglColor3f( 1, 0.5f, 0 ); qglVertex3f( -200, -23, -60 );
	qglColor3f( 0.5f, 0, 1 ); qglVertex3f( 300, -23, -400 );
	qglColor3f( 1, 1, 1 ); qglVertex3f( -20, -20, 20 );		// behind the eye
	qglColor3f( 0, 0, 1 ); qglVertex3f( 30, 15, -120 );
	qglColor3f( 1, 0, 1 ); qglVertex3f( 70, 50, -100 );
	qglColor3f( 0, 1, 0 ); qglVertex3f( 70, -60, -100 );	// steep
	qglEnd();

	// a strip zigzagging in and out of the wall
	qglBegin( GL_LINE_STRIP );
	for ( i = 0; i < 9; i++ ) {
		qglColor3f( i / 8.0f, 1 - i / 8.0f, 0.5f );
		qglVertex3f( -80 + i * 20, ( i & 1 ) ? 20 : -5, ( i & 1 ) ? -150 : -115 );
	}
	qglEnd();

	// a loop, blended
	qglEnable( GL_BLEND );
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	qglColor4f( 1, 1, 1, 0.6f );
	qglBegin( GL_LINE_LOOP );
	for ( i = 0; i < 7; i++ )
		qglVertex3f( 40 * cosf( i * 0.8976f ), 10 + 25 * sinf( i * 0.8976f ), -125 + 10 * cosf( i * 1.7f ) );
	qglEnd();
	qglDisable( GL_BLEND );

	// r_showtris: polygon mode line, depth range 0 0
	qglPolygonMode( GL_FRONT_AND_BACK, GL_LINE );
	qglDepthRange( 0, 0 );
	qglColor3f( 1, 1, 1 );
	{
		float e[3] = { -100, 30, -160 }, f[3] = { -70, 30, -160 }, g[3] = { -70, 60, -160 }, h[3] = { -100, 60, -160 };
		Quad( e, f, g, h, 0, 0, 1, 1 );
	}
	qglBegin( GL_TRIANGLES );
	qglVertex3f( 70, 30, -160 ); qglVertex3f( 100, 30, -160 ); qglVertex3f( 85, 60, -160 );
	qglEnd();
	qglDepthRange( 0, 1 );
	qglPolygonMode( GL_FRONT_AND_BACK, GL_FILL );

	// 2D: off the screen's edges, and points
	Ortho();
	qglDisable( GL_DEPTH_TEST );
	qglBegin( GL_LINES );
	qglColor3f( 1, 0.3f, 0.3f ); qglVertex2f( -30.3f, 200.4f ); qglColor3f( 0.3f, 0.3f, 1 ); qglVertex2f( 350.6f, 222.2f );
	qglColor3f( 0.3f, 1, 0.3f ); qglVertex2f( 300.7f, -20.1f ); qglVertex2f( 310.2f, 260.8f );
	qglEnd();
	qglBegin( GL_POINTS );
	for ( i = 0; i < 40; i++ ) {
		qglColor3f( ( i % 3 ) / 2.0f, ( i % 5 ) / 4.0f, 1 );
		qglVertex2f( 10.3f + i * 7.7f, 232.6f - ( i % 4 ) * 3.1f );
	}
	qglEnd();
}

static const struct { const char *name; void (*fn)( void ); } scenes[] = {
	{ "floor", Scene_Floor },
	{ "trilinear", Scene_Trilinear },
	{ "blend", Scene_Blend },
	{ "alphatest", Scene_AlphaTest },
	{ "multipass", Scene_MultiPass },
	{ "polyoffset", Scene_PolygonOffset },
	{ "cullcliprange", Scene_CullClipRange },
	{ "wrapfilter", Scene_WrapFilter },
	{ "stencil", Scene_Stencil },
	{ "stencilops", Scene_StencilOps },
	{ "lines", Scene_Lines },
};

static void SaveTGA( const char *path ) {
	static byte	rgb[W * H * 3];
	byte		hdr[18];
	FILE		*f;
	int			i;

	qglReadPixels( 0, 0, W, H, GL_RGB, GL_UNSIGNED_BYTE, rgb );	// bottom row first, as TGA wants
	for ( i = 0; i < W * H; i++ ) {
		byte t = rgb[i * 3]; rgb[i * 3] = rgb[i * 3 + 2]; rgb[i * 3 + 2] = t;
	}
	memset( hdr, 0, sizeof(hdr) );
	hdr[2] = 2;
	hdr[12] = W & 255; hdr[13] = W >> 8;
	hdr[14] = H & 255; hdr[15] = H >> 8;
	hdr[16] = 24;
	f = fopen( path, "wb" );
	if ( !f ) {
		fprintf( stderr, "can't write %s\n", path );
		exit( 1 );
	}
	fwrite( hdr, 1, 18, f );
	fwrite( rgb, 1, sizeof(rgb), f );
	fclose( f );
}

int main( int argc, char **argv ) {
	const char		*out = argc > 1 ? argv[1] : ".";
	const char		*mode = argc > 2 ? argv[2] : "soft";
	SDL_Window		*win = NULL;
	SDL_GLContext	ctx = NULL;
	unsigned		i;
	char			path[1024];

	if ( !strcmp( mode, "gl" ) ) {
		if ( SDL_Init( SDL_INIT_VIDEO ) != 0 ) {
			fprintf( stderr, "SDL_Init: %s\n", SDL_GetError() );
			return 1;
		}
		SDL_GL_SetAttribute( SDL_GL_DEPTH_SIZE, 24 );
		SDL_GL_SetAttribute( SDL_GL_STENCIL_SIZE, 8 );
		SDL_GL_SetAttribute( SDL_GL_DOUBLEBUFFER, 1 );
		win = SDL_CreateWindow( "swgl_test", 0, 0, W, H, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN );
		ctx = win ? SDL_GL_CreateContext( win ) : NULL;
		if ( !ctx ) {
			fprintf( stderr, "no GL context: %s\n", SDL_GetError() );
			return 1;
		}
		LoadRealGL();
		printf( "GL_RENDERER: %s\n", qglGetString( GL_RENDERER ) );
	} else {
		SW_InitFramebuffer( W, H );
		SW_ResetState();
		SW_SetGLProcs();
		printf( "GL_RENDERER: %s\n", qglGetString( GL_RENDERER ) );
	}

	MakeTextures();
	for ( i = 0; i < sizeof(scenes) / sizeof(scenes[0]); i++ ) {
		scenes[i].fn();
		qglFinish();
		snprintf( path, sizeof(path), "%s/%s-%s.tga", out, scenes[i].name, mode );
		SaveTGA( path );
		printf( "%s\n", path );
	}

	if ( ctx )
		SDL_GL_DeleteContext( ctx );
	if ( win )
		SDL_DestroyWindow( win );
	SDL_Quit();
	return 0;
}
