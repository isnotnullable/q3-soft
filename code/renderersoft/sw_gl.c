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
** sw_gl.c: the GL 1.1 subset renderer_opengl1 uses, drawn on the CPU.
**
** This is the plain C reference path: one thread, floats, written to be
** obviously right rather than fast. Later phases add tile binning, threads,
** fused shader stages and SIMD kernels, each checked against this.
**
** What it does: modelview/projection matrices, vertex/texcoord/colour
** arrays and immediate mode, clipping in clip space (the six frustum planes
** and user clip plane 0), viewport and depth range, polygon offset, back or
** front face culling, scissor, perspective-correct texture coordinates and
** colours, texture environment MODULATE/REPLACE/DECAL, nearest and bilinear
** filtering with mip selection per 2x2 quad, nearest or trilinear between
** mip levels, REPEAT and CLAMP wrap, alpha test,
** every blend factor Quake 3 uses, depth test and write, colour masks,
** an 8-bit stencil buffer with every stencil function and the GL 1.1 ops
** (cg_shadows 2 volume shadows, r_measureOverdraw), lines and points of
** width 1 and glPolygonMode GL_LINE (r_showtris, r_shownormals),
** and glReadPixels for colour, depth and stencil.
**
** Not yet: wide lines and points (glLineWidth is ignored), line stipple,
** polygon offset for lines, glPolygonMode GL_POINT (drawn filled), lines
** and points through glDrawElements (renderer_opengl1 only sends triangles),
** multitexture (renderer_opengl1 is told there is one texture unit and
** draws collapsed stages in two passes, which gives the same picture).
*/
#include "sw_local.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

swFramebuffer_t	swFb;

/*
==============================================================================

STATE

==============================================================================
*/

#define SW_MAX_TEXTURES		8192
#define SW_MAX_LEVELS		16
#define SW_STACK_DEPTH		8
#define SW_MAX_IMMEDIATE	4096
#define SW_MAX_CLIP_VERTS	16

typedef struct {
	int			width, height;
	unsigned	*texels;		// RGBA bytes in memory order (R first)
} swLevel_t;

typedef struct {
	qboolean	used;
	int			numLevels;
	swLevel_t	levels[SW_MAX_LEVELS];
	GLenum		minFilter, magFilter;
	GLenum		wrapS, wrapT;
} swTexture_t;

typedef struct {
	int			size;
	GLenum		type;
	int			stride;
	const byte	*ptr;
	qboolean	enabled;
} swArray_t;

typedef struct {
	float		pos[4];		// object space, w = 1
	float		st[2];
	float		rgba[4];	// 0..1
} swVertex_t;

typedef struct {
	float		clip[4];	// clip space
	float		eye[4];		// eye space, for the user clip plane
	float		st[2];
	float		rgba[4];
} swClipVertex_t;

static struct {
	// matrices: column major, like GL
	GLenum		matrixMode;
	float		modelview[SW_STACK_DEPTH][16];
	float		projection[SW_STACK_DEPTH][16];
	int			mvDepth, projDepth;

	// viewport and depth range
	int			vpX, vpY, vpW, vpH;
	float		depthNear, depthFar;
	int			scX, scY, scW, scH;

	// capabilities
	qboolean	depthTest, blend, alphaTest, cullFace, scissorTest, texture2D;
	qboolean	polygonOffsetFill, clipPlane0, stencilTest;

	GLenum		depthFunc;
	qboolean	depthMask;
	qboolean	colorMask[4];
	GLenum		blendSrc, blendDst;
	GLenum		alphaFunc;
	float		alphaRef;
	GLenum		cullMode;
	float		offsetFactor, offsetUnits;
	GLenum		texEnv;
	float		clipPlane[4];		// eye space
	GLenum		polygonMode;		// GL_FILL or GL_LINE, for both faces

	// stencil: func compares (ref & valueMask) with (stencil & valueMask)
	GLenum		stencilFunc;
	int			stencilRef;
	unsigned	stencilValueMask, stencilWriteMask;
	GLenum		stencilFail, stencilZFail, stencilZPass;

	float		clearColor[4];
	float		clearDepth;
	int			clearStencil;

	// textures
	swTexture_t	*textures;
	GLuint		bound;
	GLuint		nextName;

	// arrays
	swArray_t	vertexArray, texArray, colorArray;

	// immediate mode
	GLenum		beginMode;
	int			numImmediate;
	swVertex_t	*immediate;
	float		curST[2];
	float		curColor[4];

	GLenum		error;
	int			packAlignment;
} sw;

/*
==============================================================================

MATRICES

==============================================================================
*/

static float *SW_CurrentMatrix( void ) {
	if ( sw.matrixMode == GL_PROJECTION )
		return sw.projection[sw.projDepth];
	return sw.modelview[sw.mvDepth];
}

static void SW_Identity( float *m ) {
	memset( m, 0, 16 * sizeof(float) );
	m[0] = m[5] = m[10] = m[15] = 1;
}

// out = a * b (column major)
static void SW_MatMul( const float *a, const float *b, float *out ) {
	int		i, j;
	float	r[16];
	for ( i = 0; i < 4; i++ ) {
		for ( j = 0; j < 4; j++ ) {
			r[j*4+i] = a[0*4+i]*b[j*4+0] + a[1*4+i]*b[j*4+1] + a[2*4+i]*b[j*4+2] + a[3*4+i]*b[j*4+3];
		}
	}
	memcpy( out, r, sizeof(r) );
}

static void SW_Transform( const float *m, const float *v, float *out ) {
	out[0] = m[0]*v[0] + m[4]*v[1] + m[8]*v[2]  + m[12]*v[3];
	out[1] = m[1]*v[0] + m[5]*v[1] + m[9]*v[2]  + m[13]*v[3];
	out[2] = m[2]*v[0] + m[6]*v[1] + m[10]*v[2] + m[14]*v[3];
	out[3] = m[3]*v[0] + m[7]*v[1] + m[11]*v[2] + m[15]*v[3];
}

// general 4x4 inverse (column major); qfalse if singular
static qboolean SW_Invert( const float *m, float *out ) {
	float	inv[16], det;
	int		i;

	inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
	inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
	inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
	inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
	inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
	inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
	inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
	inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
	inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
	inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
	inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
	inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
	inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
	inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
	inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
	inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];

	det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
	if ( det == 0 )
		return qfalse;
	det = 1.0f / det;
	for ( i = 0; i < 16; i++ )
		out[i] = inv[i] * det;
	return qtrue;
}

static void APIENTRY sw_MatrixMode( GLenum mode ) { sw.matrixMode = mode; }
static void APIENTRY sw_LoadIdentity( void ) { if ( sw.matrixMode != GL_TEXTURE ) SW_Identity( SW_CurrentMatrix() ); }
static void APIENTRY sw_LoadMatrixf( const GLfloat *m ) { if ( sw.matrixMode != GL_TEXTURE ) memcpy( SW_CurrentMatrix(), m, 16 * sizeof(float) ); }

static void APIENTRY sw_PushMatrix( void ) {
	if ( sw.matrixMode == GL_PROJECTION && sw.projDepth < SW_STACK_DEPTH - 1 ) {
		memcpy( sw.projection[sw.projDepth + 1], sw.projection[sw.projDepth], 16 * sizeof(float) );
		sw.projDepth++;
	} else if ( sw.matrixMode == GL_MODELVIEW && sw.mvDepth < SW_STACK_DEPTH - 1 ) {
		memcpy( sw.modelview[sw.mvDepth + 1], sw.modelview[sw.mvDepth], 16 * sizeof(float) );
		sw.mvDepth++;
	}
}

static void APIENTRY sw_PopMatrix( void ) {
	if ( sw.matrixMode == GL_PROJECTION && sw.projDepth > 0 )
		sw.projDepth--;
	else if ( sw.matrixMode == GL_MODELVIEW && sw.mvDepth > 0 )
		sw.mvDepth--;
}

static void SW_MultCurrent( const float *m ) {
	float *c;
	if ( sw.matrixMode == GL_TEXTURE )
		return;
	c = SW_CurrentMatrix();
	SW_MatMul( c, m, c );
}

static void APIENTRY sw_Translatef( GLfloat x, GLfloat y, GLfloat z ) {
	float m[16];
	SW_Identity( m );
	m[12] = x; m[13] = y; m[14] = z;
	SW_MultCurrent( m );
}

static void APIENTRY sw_Ortho( GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f ) {
	float m[16];
	memset( m, 0, sizeof(m) );
	m[0] = 2 / ( r - l );
	m[5] = 2 / ( t - b );
	m[10] = -2 / ( f - n );
	m[12] = -( r + l ) / ( r - l );
	m[13] = -( t + b ) / ( t - b );
	m[14] = -( f + n ) / ( f - n );
	m[15] = 1;
	SW_MultCurrent( m );
}

static void APIENTRY sw_Frustum( GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f ) {
	float m[16];
	memset( m, 0, sizeof(m) );
	m[0] = 2 * n / ( r - l );
	m[5] = 2 * n / ( t - b );
	m[8] = ( r + l ) / ( r - l );
	m[9] = ( t + b ) / ( t - b );
	m[10] = -( f + n ) / ( f - n );
	m[11] = -1;
	m[14] = -2 * f * n / ( f - n );
	SW_MultCurrent( m );
}

static void APIENTRY sw_ClipPlane( GLenum plane, const GLdouble *eq ) {
	float	inv[16], p[4];
	int		i;
	if ( plane != GL_CLIP_PLANE0 )
		return;
	// GL keeps the plane in eye space: p * inverse(modelview at this call)
	if ( !SW_Invert( sw.modelview[sw.mvDepth], inv ) )
		return;
	for ( i = 0; i < 4; i++ )
		p[i] = eq[0] * inv[i*4+0] + eq[1] * inv[i*4+1] + eq[2] * inv[i*4+2] + eq[3] * inv[i*4+3];
	memcpy( sw.clipPlane, p, sizeof(p) );
}

/*
==============================================================================

SIMPLE STATE

==============================================================================
*/

static qboolean *SW_Cap( GLenum cap ) {
	switch ( cap ) {
	case GL_DEPTH_TEST:				return &sw.depthTest;
	case GL_BLEND:					return &sw.blend;
	case GL_ALPHA_TEST:				return &sw.alphaTest;
	case GL_CULL_FACE:				return &sw.cullFace;
	case GL_SCISSOR_TEST:			return &sw.scissorTest;
	case GL_TEXTURE_2D:				return &sw.texture2D;
	case GL_POLYGON_OFFSET_FILL:	return &sw.polygonOffsetFill;
	case GL_CLIP_PLANE0:			return &sw.clipPlane0;
	case GL_STENCIL_TEST:			return &sw.stencilTest;
	default:						return NULL;
	}
}

static void APIENTRY sw_Enable( GLenum cap ) { qboolean *c = SW_Cap( cap ); if ( c ) *c = qtrue; }
static void APIENTRY sw_Disable( GLenum cap ) { qboolean *c = SW_Cap( cap ); if ( c ) *c = qfalse; }

static swArray_t *SW_ClientArray( GLenum cap ) {
	switch ( cap ) {
	case GL_VERTEX_ARRAY:			return &sw.vertexArray;
	case GL_TEXTURE_COORD_ARRAY:	return &sw.texArray;
	case GL_COLOR_ARRAY:			return &sw.colorArray;
	default:						return NULL;
	}
}

static void APIENTRY sw_EnableClientState( GLenum cap ) { swArray_t *a = SW_ClientArray( cap ); if ( a ) a->enabled = qtrue; }
static void APIENTRY sw_DisableClientState( GLenum cap ) { swArray_t *a = SW_ClientArray( cap ); if ( a ) a->enabled = qfalse; }

static void SW_SetArray( swArray_t *a, GLint size, GLenum type, GLsizei stride, const GLvoid *ptr ) {
	int elem = ( type == GL_UNSIGNED_BYTE ) ? 1 : 4;
	a->size = size;
	a->type = type;
	a->stride = stride ? stride : size * elem;
	a->ptr = ptr;
}

static void APIENTRY sw_VertexPointer( GLint size, GLenum type, GLsizei stride, const GLvoid *ptr ) { SW_SetArray( &sw.vertexArray, size, type, stride, ptr ); }
static void APIENTRY sw_TexCoordPointer( GLint size, GLenum type, GLsizei stride, const GLvoid *ptr ) { SW_SetArray( &sw.texArray, size, type, stride, ptr ); }
static void APIENTRY sw_ColorPointer( GLint size, GLenum type, GLsizei stride, const GLvoid *ptr ) { SW_SetArray( &sw.colorArray, size, type, stride, ptr ); }

static void APIENTRY sw_Viewport( GLint x, GLint y, GLsizei w, GLsizei h ) { sw.vpX = x; sw.vpY = y; sw.vpW = w; sw.vpH = h; }
static void APIENTRY sw_Scissor( GLint x, GLint y, GLsizei w, GLsizei h ) { sw.scX = x; sw.scY = y; sw.scW = w; sw.scH = h; }
static void APIENTRY sw_DepthRange( GLclampd n, GLclampd f ) { sw.depthNear = n; sw.depthFar = f; }
static void APIENTRY sw_DepthFunc( GLenum func ) { sw.depthFunc = func; }
static void APIENTRY sw_DepthMask( GLboolean flag ) { sw.depthMask = flag; }
static void APIENTRY sw_ColorMask( GLboolean r, GLboolean g, GLboolean b, GLboolean a ) {
	sw.colorMask[0] = r; sw.colorMask[1] = g; sw.colorMask[2] = b; sw.colorMask[3] = a;
}
static void APIENTRY sw_BlendFunc( GLenum s, GLenum d ) { sw.blendSrc = s; sw.blendDst = d; }
static void APIENTRY sw_AlphaFunc( GLenum func, GLclampf ref ) { sw.alphaFunc = func; sw.alphaRef = ref; }
static void APIENTRY sw_CullFace( GLenum mode ) { sw.cullMode = mode; }
static void APIENTRY sw_PolygonOffset( GLfloat factor, GLfloat units ) { sw.offsetFactor = factor; sw.offsetUnits = units; }
static void APIENTRY sw_ClearColor( GLclampf r, GLclampf g, GLclampf b, GLclampf a ) {
	sw.clearColor[0] = r; sw.clearColor[1] = g; sw.clearColor[2] = b; sw.clearColor[3] = a;
}
static void APIENTRY sw_ClearDepth( GLclampd d ) { sw.clearDepth = d; }
static void APIENTRY sw_ClearStencil( GLint s ) { sw.clearStencil = s; }
static void APIENTRY sw_StencilFunc( GLenum func, GLint ref, GLuint mask ) {
	// GL clamps the reference to the buffer's range before masking it
	sw.stencilFunc = func;
	sw.stencilRef = ref < 0 ? 0 : ref > 255 ? 255 : ref;
	sw.stencilValueMask = mask & 255;
}
static void APIENTRY sw_StencilMask( GLuint mask ) { sw.stencilWriteMask = mask & 255; }
static void APIENTRY sw_StencilOp( GLenum fail, GLenum zfail, GLenum zpass ) {
	sw.stencilFail = fail; sw.stencilZFail = zfail; sw.stencilZPass = zpass;
}
static void APIENTRY sw_ShadeModel( GLenum mode ) { }
static void APIENTRY sw_LineWidth( GLfloat w ) { }		// always 1
static void APIENTRY sw_PolygonMode( GLenum face, GLenum mode ) {
	// renderer_opengl1 only sets both faces at once (GLS_POLYMODE_LINE);
	// GL_POINT mode is not used and draws as fill
	if ( face == GL_FRONT_AND_BACK )
		sw.polygonMode = mode == GL_LINE ? GL_LINE : GL_FILL;
}
static void APIENTRY sw_DrawBuffer( GLenum mode ) { }
static void APIENTRY sw_Finish( void ) { }
static void APIENTRY sw_Flush( void ) { }
static void APIENTRY sw_LockArrays( GLint first, GLsizei count ) { }
static void APIENTRY sw_UnlockArrays( void ) { }
static GLenum APIENTRY sw_GetError( void ) { GLenum e = sw.error; sw.error = GL_NO_ERROR; return e; }

static void APIENTRY sw_TexEnvf( GLenum target, GLenum pname, GLfloat param ) {
	if ( pname == GL_TEXTURE_ENV_MODE )
		sw.texEnv = (GLenum)param;
}

static void APIENTRY sw_GetIntegerv( GLenum pname, GLint *params ) {
	switch ( pname ) {
	case GL_MAX_TEXTURE_SIZE:	*params = 4096; break;
	case GL_PACK_ALIGNMENT:		*params = sw.packAlignment; break;
	case GL_UNPACK_ALIGNMENT:	*params = 1; break;
	case GL_VIEWPORT:			params[0] = sw.vpX; params[1] = sw.vpY; params[2] = sw.vpW; params[3] = sw.vpH; break;
	case GL_MAX_TEXTURE_UNITS_ARB:	*params = 1; break;
	case GL_STENCIL_BITS:		*params = 8; break;
	case GL_DEPTH_BITS:			*params = 24; break;	// what sdl_swimp.c reports; the buffer is float
	default:					*params = 0; break;
	}
}

static void APIENTRY sw_GetBooleanv( GLenum pname, GLboolean *params ) {
	if ( pname == GL_COLOR_WRITEMASK ) {
		int i;
		for ( i = 0; i < 4; i++ )
			params[i] = sw.colorMask[i];
	} else {
		*params = GL_FALSE;
	}
}

const char *SW_RendererString( void ) {
	return "q3-soft software rasterizer (reference C path)";
}

static const GLubyte * APIENTRY sw_GetString( GLenum name ) {
	switch ( name ) {
	case GL_VENDOR:		return (const GLubyte *)"q3-soft";
	case GL_RENDERER:	return (const GLubyte *)SW_RendererString();
	case GL_VERSION:	return (const GLubyte *)"1.1 q3-soft";
	case GL_EXTENSIONS:	return (const GLubyte *)"";
	default:			return (const GLubyte *)"";
	}
}

/*
==============================================================================

TEXTURES

==============================================================================
*/

static void APIENTRY sw_GenTextures( GLsizei n, GLuint *names ) {
	int i;
	for ( i = 0; i < n; i++ ) {
		GLuint t = sw.nextName;
		while ( t < SW_MAX_TEXTURES && sw.textures[t].used )
			t++;
		if ( t >= SW_MAX_TEXTURES ) {
			for ( t = 1; t < SW_MAX_TEXTURES && sw.textures[t].used; t++ )
				;
		}
		if ( t >= SW_MAX_TEXTURES ) {
			sw.error = GL_OUT_OF_MEMORY;
			names[i] = 0;
			continue;
		}
		sw.textures[t].used = qtrue;
		sw.textures[t].minFilter = GL_NEAREST_MIPMAP_LINEAR;
		sw.textures[t].magFilter = GL_LINEAR;
		sw.textures[t].wrapS = sw.textures[t].wrapT = GL_REPEAT;
		sw.nextName = t + 1;
		names[i] = t;
	}
}

static void SW_FreeTexture( swTexture_t *t ) {
	int i;
	for ( i = 0; i < SW_MAX_LEVELS; i++ ) {
		free( t->levels[i].texels );
		t->levels[i].texels = NULL;
		t->levels[i].width = t->levels[i].height = 0;
	}
	t->numLevels = 0;
}

static void APIENTRY sw_DeleteTextures( GLsizei n, const GLuint *names ) {
	int i;
	for ( i = 0; i < n; i++ ) {
		if ( names[i] > 0 && names[i] < SW_MAX_TEXTURES ) {
			SW_FreeTexture( &sw.textures[names[i]] );
			sw.textures[names[i]].used = qfalse;
			if ( names[i] < sw.nextName )
				sw.nextName = names[i];
		}
	}
}

static void APIENTRY sw_BindTexture( GLenum target, GLuint name ) {
	if ( name >= SW_MAX_TEXTURES )
		name = 0;
	if ( name && !sw.textures[name].used ) {
		// GL creates a texture on first bind of an unused name
		sw.textures[name].used = qtrue;
		sw.textures[name].minFilter = GL_NEAREST_MIPMAP_LINEAR;
		sw.textures[name].magFilter = GL_LINEAR;
		sw.textures[name].wrapS = sw.textures[name].wrapT = GL_REPEAT;
	}
	sw.bound = name;
}

static void SW_TexParam( GLenum pname, GLenum value ) {
	swTexture_t *t = &sw.textures[sw.bound];
	switch ( pname ) {
	case GL_TEXTURE_MIN_FILTER:	t->minFilter = value; break;
	case GL_TEXTURE_MAG_FILTER:	t->magFilter = value; break;
	case GL_TEXTURE_WRAP_S:		t->wrapS = value; break;
	case GL_TEXTURE_WRAP_T:		t->wrapT = value; break;
	default: break;
	}
}

static void APIENTRY sw_TexParameterf( GLenum target, GLenum pname, GLfloat param ) { SW_TexParam( pname, (GLenum)param ); }
static void APIENTRY sw_TexParameteri( GLenum target, GLenum pname, GLint param ) { SW_TexParam( pname, (GLenum)param ); }

// copy pixels in format/type into RGBA texels
static void SW_ConvertTexels( unsigned *dst, int dstStride, const byte *src, int w, int h, GLenum format ) {
	int x, y, comps;
	switch ( format ) {
	case GL_RGBA: comps = 4; break;
	case GL_RGB: comps = 3; break;
	case GL_LUMINANCE: comps = 1; break;
	case GL_LUMINANCE_ALPHA: comps = 2; break;
	case GL_ALPHA: comps = 1; break;
	default: comps = 4; break;
	}
	for ( y = 0; y < h; y++ ) {
		byte		*out = (byte *)( dst + y * dstStride );
		const byte	*in = src + y * w * comps;
		for ( x = 0; x < w; x++, out += 4, in += comps ) {
			switch ( format ) {
			case GL_RGB:				out[0] = in[0]; out[1] = in[1]; out[2] = in[2]; out[3] = 255; break;
			case GL_LUMINANCE:			out[0] = out[1] = out[2] = in[0]; out[3] = 255; break;
			case GL_LUMINANCE_ALPHA:	out[0] = out[1] = out[2] = in[0]; out[3] = in[1]; break;
			case GL_ALPHA:				out[0] = out[1] = out[2] = 255; out[3] = in[0]; break;
			default:					out[0] = in[0]; out[1] = in[1]; out[2] = in[2]; out[3] = in[3]; break;
			}
		}
	}
}

static void APIENTRY sw_TexImage2D( GLenum target, GLint level, GLint internalFormat, GLsizei width, GLsizei height,
		GLint border, GLenum format, GLenum type, const GLvoid *pixels ) {
	swTexture_t	*t = &sw.textures[sw.bound];
	swLevel_t	*l;

	if ( !sw.bound || level < 0 || level >= SW_MAX_LEVELS || width <= 0 || height <= 0 || type != GL_UNSIGNED_BYTE ) {
		sw.error = GL_INVALID_VALUE;
		return;
	}
	l = &t->levels[level];
	if ( l->width != width || l->height != height ) {
		free( l->texels );
		l->texels = malloc( (size_t)width * height * 4 );
		if ( !l->texels ) {
			l->width = l->height = 0;
			sw.error = GL_OUT_OF_MEMORY;
			return;
		}
		l->width = width;
		l->height = height;
	}
	if ( pixels )
		SW_ConvertTexels( l->texels, width, pixels, width, height, format );
	else
		memset( l->texels, 0, (size_t)width * height * 4 );
	if ( level == 0 ) {
		// a new base level drops mips that no longer fit
		int i;
		for ( i = 1; i < SW_MAX_LEVELS; i++ ) {
			if ( t->levels[i].texels && ( t->levels[i].width > ( width >> i ? width >> i : 1 ) ||
					t->levels[i].height > ( height >> i ? height >> i : 1 ) ) ) {
				free( t->levels[i].texels );
				t->levels[i].texels = NULL;
				t->levels[i].width = t->levels[i].height = 0;
			}
		}
	}
	// levels in use: from 0 up to the first missing one
	for ( t->numLevels = 0; t->numLevels < SW_MAX_LEVELS && t->levels[t->numLevels].texels; t->numLevels++ )
		;
}

static void APIENTRY sw_TexSubImage2D( GLenum target, GLint level, GLint xoff, GLint yoff, GLsizei width, GLsizei height,
		GLenum format, GLenum type, const GLvoid *pixels ) {
	swLevel_t *l;
	if ( !sw.bound || level < 0 || level >= SW_MAX_LEVELS || !pixels )
		return;
	l = &sw.textures[sw.bound].levels[level];
	if ( !l->texels || xoff < 0 || yoff < 0 || xoff + width > l->width || yoff + height > l->height ) {
		sw.error = GL_INVALID_VALUE;
		return;
	}
	SW_ConvertTexels( l->texels + yoff * l->width + xoff, l->width, pixels, width, height, format );
}

static void APIENTRY sw_CopyTexSubImage2D( GLenum target, GLint level, GLint xoff, GLint yoff, GLint x, GLint y,
		GLsizei width, GLsizei height ) {
	swLevel_t	*l;
	int			i, j;
	if ( !sw.bound || level < 0 || level >= SW_MAX_LEVELS )
		return;
	l = &sw.textures[sw.bound].levels[level];
	if ( !l->texels )
		return;
	for ( j = 0; j < height; j++ ) {
		int sy = y + j, row = swFb.height - 1 - sy;		// GL rows count from the bottom
		if ( sy < 0 || sy >= swFb.height || yoff + j < 0 || yoff + j >= l->height )
			continue;
		for ( i = 0; i < width; i++ ) {
			int			sx = x + i;
			unsigned	c;
			byte		*out;
			if ( sx < 0 || sx >= swFb.width || xoff + i < 0 || xoff + i >= l->width )
				continue;
			c = swFb.color[row * swFb.width + sx];
			out = (byte *)&l->texels[( yoff + j ) * l->width + xoff + i];
			out[0] = c >> 16; out[1] = c >> 8; out[2] = c; out[3] = c >> 24;
		}
	}
}

/*
==============================================================================

FRAMEBUFFER

==============================================================================
*/

qboolean SW_InitFramebuffer( int width, int height ) {
	SW_ShutdownFramebuffer();
	swFb.color = malloc( (size_t)width * height * sizeof(unsigned) );
	swFb.depth = malloc( (size_t)width * height * sizeof(float) );
	swFb.stencil = malloc( (size_t)width * height );
	if ( !swFb.color || !swFb.depth || !swFb.stencil ) {
		SW_ShutdownFramebuffer();
		return qfalse;
	}
	swFb.width = width;
	swFb.height = height;
	memset( swFb.color, 0, (size_t)width * height * sizeof(unsigned) );
	memset( swFb.stencil, 0, (size_t)width * height );
	return qtrue;
}

void SW_ShutdownFramebuffer( void ) {
	free( swFb.color );
	free( swFb.depth );
	free( swFb.stencil );
	swFb.color = NULL;
	swFb.depth = NULL;
	swFb.stencil = NULL;
	swFb.width = swFb.height = 0;
}

static int SW_ClampByte( float f ) {
	int i = (int)( f * 255.0f + 0.5f );
	return i < 0 ? 0 : i > 255 ? 255 : i;
}

// the scissor rectangle (if on) within the framebuffer, as top-down rows
static void SW_ScissorRows( int *x0, int *y0, int *x1, int *y1 ) {
	*x0 = 0; *y0 = 0; *x1 = swFb.width; *y1 = swFb.height;
	if ( sw.scissorTest ) {
		int sx0 = sw.scX, sx1 = sw.scX + sw.scW;
		int sy0 = swFb.height - ( sw.scY + sw.scH ), sy1 = swFb.height - sw.scY;
		if ( sx0 > *x0 ) *x0 = sx0;
		if ( sx1 < *x1 ) *x1 = sx1;
		if ( sy0 > *y0 ) *y0 = sy0;
		if ( sy1 < *y1 ) *y1 = sy1;
	}
}

static void APIENTRY sw_Clear( GLbitfield mask ) {
	int			x0, y0, x1, y1, x, y;
	unsigned	c, keep = 0;

	if ( !swFb.color )
		return;
	SW_ScissorRows( &x0, &y0, &x1, &y1 );
	c = ( (unsigned)SW_ClampByte( sw.clearColor[3] ) << 24 ) | ( SW_ClampByte( sw.clearColor[0] ) << 16 ) |
		( SW_ClampByte( sw.clearColor[1] ) << 8 ) | SW_ClampByte( sw.clearColor[2] );
	if ( !sw.colorMask[0] ) keep |= 0x00ff0000;
	if ( !sw.colorMask[1] ) keep |= 0x0000ff00;
	if ( !sw.colorMask[2] ) keep |= 0x000000ff;
	if ( !sw.colorMask[3] ) keep |= 0xff000000;
	for ( y = y0; y < y1; y++ ) {
		unsigned	*cp = swFb.color + y * swFb.width;
		float		*dp = swFb.depth + y * swFb.width;
		byte		*sp = swFb.stencil + y * swFb.width;
		if ( mask & GL_COLOR_BUFFER_BIT ) {
			for ( x = x0; x < x1; x++ )
				cp[x] = ( cp[x] & keep ) | ( c & ~keep );
		}
		if ( mask & GL_DEPTH_BUFFER_BIT ) {
			for ( x = x0; x < x1; x++ )
				dp[x] = sw.clearDepth;
		}
		if ( mask & GL_STENCIL_BUFFER_BIT ) {
			// the stencil write mask applies to clears too
			for ( x = x0; x < x1; x++ )
				sp[x] = ( sp[x] & ~sw.stencilWriteMask ) | ( sw.clearStencil & sw.stencilWriteMask );
		}
	}
}

static void APIENTRY sw_ReadPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *pixels ) {
	int		comps = ( format == GL_RGB ) ? 3 : ( format == GL_DEPTH_COMPONENT || format == GL_STENCIL_INDEX ) ? 1 : 4;
	int		size = ( format == GL_DEPTH_COMPONENT && type == GL_FLOAT ) ? 4 : 1;
	int		rowBytes = width * comps * size;
	int		align = sw.packAlignment > 0 ? sw.packAlignment : 1;
	int		stride = ( rowBytes + align - 1 ) / align * align;
	int		i, j;

	if ( !swFb.color )
		return;
	for ( j = 0; j < height; j++ ) {
		int		sy = y + j;		// GL row, from the bottom
		byte	*out = (byte *)pixels + j * stride;
		int		row = swFb.height - 1 - sy;
		for ( i = 0; i < width; i++ ) {
			int sx = x + i;
			if ( sx < 0 || sx >= swFb.width || row < 0 || row >= swFb.height ) {
				memset( out, 0, comps * size );
			} else if ( format == GL_DEPTH_COMPONENT ) {
				float d = swFb.depth[row * swFb.width + sx];
				if ( type == GL_FLOAT )
					memcpy( out, &d, 4 );
				else
					*out = SW_ClampByte( d );
			} else if ( format == GL_STENCIL_INDEX ) {
				// r_measureOverdraw reads the stencil counts back as bytes
				*out = swFb.stencil[row * swFb.width + sx];
			} else {
				unsigned c = swFb.color[row * swFb.width + sx];
				out[0] = c >> 16; out[1] = c >> 8; out[2] = c;
				if ( comps == 4 )
					out[3] = c >> 24;
			}
			out += comps * size;
		}
	}
}

/*
==============================================================================

RASTERIZER

==============================================================================
*/

// the texture a triangle samples, ready for the pixel loop
typedef struct {
	const swTexture_t	*tex;
	qboolean			magLinear, minLinear, mipmap, mipLinear;
} swSampler_t;

static int SW_Wrap( int i, int size, GLenum mode ) {
	if ( mode == GL_REPEAT )
		return ( ( i % size ) + size ) % size;
	return i < 0 ? 0 : i >= size ? size - 1 : i;
}

static void SW_Fetch( const swLevel_t *l, const swTexture_t *t, int x, int y, float *out ) {
	const byte *p;
	x = SW_Wrap( x, l->width, t->wrapS );
	y = SW_Wrap( y, l->height, t->wrapT );
	p = (const byte *)&l->texels[y * l->width + x];
	out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = p[3];
}

// one level, nearest or bilinear
static void SW_SampleLevel( const swTexture_t *tex, int level, qboolean linear, float s, float t, float *out ) {
	const swLevel_t	*l = &tex->levels[level];
	float			u = s * l->width, v = t * l->height;

	if ( !linear ) {
		SW_Fetch( l, tex, (int)floorf( u ), (int)floorf( v ), out );
	} else {
		float	c00[4], c10[4], c01[4], c11[4], fx, fy;
		int		x0, y0, i;
		u -= 0.5f;
		v -= 0.5f;
		x0 = (int)floorf( u );
		y0 = (int)floorf( v );
		fx = u - x0;
		fy = v - y0;
		SW_Fetch( l, tex, x0, y0, c00 );
		SW_Fetch( l, tex, x0 + 1, y0, c10 );
		SW_Fetch( l, tex, x0, y0 + 1, c01 );
		SW_Fetch( l, tex, x0 + 1, y0 + 1, c11 );
		for ( i = 0; i < 4; i++ ) {
			float a = c00[i] + ( c10[i] - c00[i] ) * fx;
			float b = c01[i] + ( c11[i] - c01[i] ) * fx;
			out[i] = a + ( b - a ) * fy;
		}
	}
}

/*
** Sample at (s, t) with lod = log2(texels per pixel at level 0), as GL 1.1
** does: magnification (lod <= 0) uses the mag filter on level 0;
** minification uses the min filter, on the nearest level (*_MIPMAP_NEAREST)
** or blending the two levels around lod (*_MIPMAP_LINEAR, trilinear).
** Result in 0..255 per channel.
*/
static void SW_Sample( const swSampler_t *smp, float s, float t, float lod, float *out ) {
	const swTexture_t	*tex = smp->tex;
	int					last = tex->numLevels - 1;

	if ( lod <= 0 || !smp->mipmap ) {
		SW_SampleLevel( tex, 0, lod > 0 ? smp->minLinear : smp->magLinear, s, t, out );
		return;
	}
	if ( !smp->mipLinear ) {
		int level = (int)( lod + 0.5f );
		SW_SampleLevel( tex, level > last ? last : level, smp->minLinear, s, t, out );
		return;
	}
	{
		int		d1 = (int)lod, i;
		float	f = lod - d1, b[4];
		if ( d1 >= last ) {
			SW_SampleLevel( tex, last, smp->minLinear, s, t, out );
			return;
		}
		SW_SampleLevel( tex, d1, smp->minLinear, s, t, out );
		SW_SampleLevel( tex, d1 + 1, smp->minLinear, s, t, b );
		for ( i = 0; i < 4; i++ )
			out[i] += ( b[i] - out[i] ) * f;
	}
}

static qboolean SW_DepthPass( float z, float d ) {
	switch ( sw.depthFunc ) {
	case GL_NEVER:		return qfalse;
	case GL_LESS:		return z < d;
	case GL_EQUAL:		return z == d;
	case GL_LEQUAL:		return z <= d;
	case GL_GREATER:	return z > d;
	case GL_NOTEQUAL:	return z != d;
	case GL_GEQUAL:		return z >= d;
	default:			return qtrue;
	}
}

static qboolean SW_AlphaPass( float a ) {
	float ref = sw.alphaRef * 255.0f;
	switch ( sw.alphaFunc ) {
	case GL_NEVER:		return qfalse;
	case GL_LESS:		return a < ref;
	case GL_EQUAL:		return a == ref;
	case GL_LEQUAL:		return a <= ref;
	case GL_GREATER:	return a > ref;
	case GL_NOTEQUAL:	return a != ref;
	case GL_GEQUAL:		return a >= ref;
	default:			return qtrue;
	}
}

// blend factor for one channel; src/dst in 0..255
static float SW_Factor( GLenum f, const float *src, const float *dst, int c ) {
	switch ( f ) {
	case GL_ZERO:					return 0;
	case GL_ONE:					return 1;
	case GL_SRC_COLOR:				return src[c] / 255.0f;
	case GL_ONE_MINUS_SRC_COLOR:	return 1 - src[c] / 255.0f;
	case GL_DST_COLOR:				return dst[c] / 255.0f;
	case GL_ONE_MINUS_DST_COLOR:	return 1 - dst[c] / 255.0f;
	case GL_SRC_ALPHA:				return src[3] / 255.0f;
	case GL_ONE_MINUS_SRC_ALPHA:	return 1 - src[3] / 255.0f;
	case GL_DST_ALPHA:				return dst[3] / 255.0f;
	case GL_ONE_MINUS_DST_ALPHA:	return 1 - dst[3] / 255.0f;
	case GL_SRC_ALPHA_SATURATE:
		if ( c == 3 )
			return 1;
		return MIN( src[3], 255 - dst[3] ) / 255.0f;
	default:						return 1;
	}
}

static qboolean SW_StencilPass( int stencil ) {
	int ref = sw.stencilRef & sw.stencilValueMask, val = stencil & sw.stencilValueMask;
	switch ( sw.stencilFunc ) {
	case GL_NEVER:		return qfalse;
	case GL_LESS:		return ref < val;
	case GL_EQUAL:		return ref == val;
	case GL_LEQUAL:		return ref <= val;
	case GL_GREATER:	return ref > val;
	case GL_NOTEQUAL:	return ref != val;
	case GL_GEQUAL:		return ref >= val;
	default:			return qtrue;
	}
}

// apply a stencil op to one pixel, through the stencil write mask
static void SW_StencilUpdate( int ofs, GLenum op ) {
	int old = swFb.stencil[ofs], val;
	switch ( op ) {
	case GL_ZERO:		val = 0; break;
	case GL_REPLACE:	val = sw.stencilRef; break;
	case GL_INCR:		val = old < 255 ? old + 1 : 255; break;	// GL 1.1 INCR/DECR saturate
	case GL_DECR:		val = old > 0 ? old - 1 : 0; break;
	case GL_INVERT:		val = ~old & 255; break;
	default:			return;		// GL_KEEP
	}
	swFb.stencil[ofs] = ( old & ~sw.stencilWriteMask ) | ( val & sw.stencilWriteMask );
}

// colour bits glColorMask protects, as a mask over 0xAARRGGBB
static unsigned SW_ColorKeep( void ) {
	unsigned keep = 0;
	if ( !sw.colorMask[0] ) keep |= 0x00ff0000;
	if ( !sw.colorMask[1] ) keep |= 0x0000ff00;
	if ( !sw.colorMask[2] ) keep |= 0x000000ff;
	if ( !sw.colorMask[3] ) keep |= 0xff000000;
	return keep;
}

/*
** Everything after the fragment's colour is known, in GL's order: alpha
** test, stencil test, depth test, blending, then the masked writes. src is
** 0..255 per channel, ofs the pixel's index in the framebuffer, keep the
** colour bits masked off (SW_ColorKeep). The stencil buffer changes even
** when the fragment is then discarded or colour writes are off: shadow
** volumes rely on both. With the stencil test disabled the stencil buffer
** is left alone, and with the depth test disabled the depth test passes.
*/
static void SW_Fragment( int ofs, float z, const float *src, unsigned keep ) {
	float		dst[4], out[4];
	unsigned	c, n;
	int			i;

	if ( sw.alphaTest && !SW_AlphaPass( src[3] ) )
		return;
	if ( sw.stencilTest && !SW_StencilPass( swFb.stencil[ofs] ) ) {
		SW_StencilUpdate( ofs, sw.stencilFail );
		return;
	}
	if ( sw.depthTest && !SW_DepthPass( z, swFb.depth[ofs] ) ) {
		if ( sw.stencilTest )
			SW_StencilUpdate( ofs, sw.stencilZFail );
		return;
	}
	if ( sw.stencilTest )
		SW_StencilUpdate( ofs, sw.stencilZPass );

	c = swFb.color[ofs];
	if ( sw.blend ) {
		dst[0] = ( c >> 16 ) & 255; dst[1] = ( c >> 8 ) & 255; dst[2] = c & 255; dst[3] = c >> 24;
		for ( i = 0; i < 4; i++ ) {
			out[i] = src[i] * SW_Factor( sw.blendSrc, src, dst, i ) + dst[i] * SW_Factor( sw.blendDst, src, dst, i );
			out[i] = out[i] < 0 ? 0 : out[i] > 255 ? 255 : out[i];
		}
	} else {
		for ( i = 0; i < 4; i++ ) out[i] = src[i];
	}
	n = ( (unsigned)( out[3] + 0.5f ) << 24 ) | ( (unsigned)( out[0] + 0.5f ) << 16 ) |
		( (unsigned)( out[1] + 0.5f ) << 8 ) | (unsigned)( out[2] + 0.5f );
	swFb.color[ofs] = ( c & keep ) | ( n & ~keep );
	if ( sw.depthTest && sw.depthMask )
		swFb.depth[ofs] = z;
}

// combine a texel with the fragment colour (both 0..255) by the texture environment
static void SW_TexEnv( const float *tex, float *src ) {
	int i;
	switch ( sw.texEnv ) {
	case GL_REPLACE:
		for ( i = 0; i < 4; i++ ) src[i] = tex[i];
		break;
	case GL_DECAL:
		for ( i = 0; i < 3; i++ ) src[i] = src[i] + ( tex[i] - src[i] ) * tex[3] / 255.0f;
		break;
	case GL_ADD:
		for ( i = 0; i < 3; i++ ) src[i] = src[i] + tex[i];
		src[3] = src[3] * tex[3] / 255.0f;
		break;
	default:	// GL_MODULATE
		for ( i = 0; i < 4; i++ ) src[i] = src[i] * tex[i] / 255.0f;
		break;
	}
	for ( i = 0; i < 4; i++ )
		src[i] = src[i] < 0 ? 0 : src[i] > 255 ? 255 : src[i];
}

/*
** The rectangle drawing may touch, as top-down rows: the scissor box (if
** on) within the framebuffer, and the viewport. Clipping already keeps
** primitives in the viewport; this only guards against rounding at its
** edges.
*/
static void SW_DrawBounds( int *x0, int *y0, int *x1, int *y1 ) {
	int vx0 = sw.vpX, vx1 = sw.vpX + sw.vpW;
	int vy0 = swFb.height - ( sw.vpY + sw.vpH ), vy1 = swFb.height - sw.vpY;
	SW_ScissorRows( x0, y0, x1, y1 );
	if ( vx0 > *x0 ) *x0 = vx0;
	if ( vx1 < *x1 ) *x1 = vx1;
	if ( vy0 > *y0 ) *y0 = vy0;
	if ( vy1 < *y1 ) *y1 = vy1;
}

static float SW_EdgeFn( const float *a, const float *b, float px, float py ) {
	return ( b[0] - a[0] ) * ( py - a[1] ) - ( b[1] - a[1] ) * ( px - a[0] );
}

// top-left fill rule: pixels exactly on a top or left edge are drawn
static qboolean SW_TopLeft( const float *a, const float *b ) {
	float dx = b[0] - a[0], dy = b[1] - a[1];
	return ( dy < 0 ) || ( dy == 0 && dx > 0 );
}

typedef struct {
	float	x, y, z;		// window position (y down), depth 0..1
	float	q;				// 1 / w
	float	sq, tq;			// s/w, t/w
	float	rq, gq, bq, aq;	// colour/w, 0..1
} swScreenVert_t;

static void SW_RasterTriangle( const swScreenVert_t *v0, const swScreenVert_t *v1, const swScreenVert_t *v2,
		const swSampler_t *smp, float depthOffset ) {
	float		p0[2] = { v0->x, v0->y }, p1[2] = { v1->x, v1->y }, p2[2] = { v2->x, v2->y };
	float		area = SW_EdgeFn( p0, p1, p2[0], p2[1] );
	float		inv, minx, maxx, miny, maxy;
	int			x0, y0, x1, y1, x, y, sx0, sy0, sx1, sy1;
	qboolean	tl0, tl1, tl2;
	// screen-space gradients of each attribute: f(x,y) = f0 + fx*(x-x0) + fy*(y-y0)
	float		attr[3][9], dfdx[9], dfdy[9];
	int			k;
	unsigned	keep;

	if ( area == 0 )
		return;
	if ( area < 0 ) {
		// make the winding positive for the edge tests
		const swScreenVert_t *t = v1; v1 = v2; v2 = t;
		p1[0] = v1->x; p1[1] = v1->y;
		p2[0] = v2->x; p2[1] = v2->y;
		area = -area;
	}
	inv = 1.0f / area;

	minx = MIN( p0[0], MIN( p1[0], p2[0] ) );
	maxx = MAX( p0[0], MAX( p1[0], p2[0] ) );
	miny = MIN( p0[1], MIN( p1[1], p2[1] ) );
	maxy = MAX( p0[1], MAX( p1[1], p2[1] ) );
	SW_DrawBounds( &sx0, &sy0, &sx1, &sy1 );
	x0 = (int)floorf( minx ); x1 = (int)ceilf( maxx );
	y0 = (int)floorf( miny ); y1 = (int)ceilf( maxy );
	if ( x0 < sx0 ) x0 = sx0;
	if ( y0 < sy0 ) y0 = sy0;
	if ( x1 > sx1 ) x1 = sx1;
	if ( y1 > sy1 ) y1 = sy1;
	if ( x0 >= x1 || y0 >= y1 )
		return;

	tl0 = SW_TopLeft( p1, p2 );
	tl1 = SW_TopLeft( p2, p0 );
	tl2 = SW_TopLeft( p0, p1 );

	// attributes: z, q, sq, tq, rq, gq, bq, aq
	{
		const swScreenVert_t *vs[3] = { v0, v1, v2 };
		for ( k = 0; k < 3; k++ ) {
			attr[k][0] = vs[k]->z; attr[k][1] = vs[k]->q;
			attr[k][2] = vs[k]->sq; attr[k][3] = vs[k]->tq;
			attr[k][4] = vs[k]->rq; attr[k][5] = vs[k]->gq;
			attr[k][6] = vs[k]->bq; attr[k][7] = vs[k]->aq;
		}
	}
	for ( k = 0; k < 8; k++ ) {
		float d1 = attr[1][k] - attr[0][k], d2 = attr[2][k] - attr[0][k];
		dfdx[k] = ( d1 * ( p2[1] - p0[1] ) - d2 * ( p1[1] - p0[1] ) ) * inv;
		dfdy[k] = ( d2 * ( p1[0] - p0[0] ) - d1 * ( p2[0] - p0[0] ) ) * inv;
	}
	// the edge function above has the opposite sign convention for y; check
	// the gradient against vertex 1 so either orientation is right
	{
		float ex = p1[0] - p0[0], ey = p1[1] - p0[1];
		float pred = dfdx[1] * ex + dfdy[1] * ey;
		float want = attr[1][1] - attr[0][1];
		if ( fabsf( pred - want ) > fabsf( pred + want ) + 1e-12f ) {
			for ( k = 0; k < 8; k++ ) {
				dfdx[k] = -dfdx[k];
				dfdy[k] = -dfdy[k];
			}
		}
	}

	keep = SW_ColorKeep();

	for ( y = y0; y < y1; y++ ) {
		float		py = y + 0.5f;
		float		*drow = swFb.depth + y * swFb.width;
		for ( x = x0; x < x1; x++ ) {
			float		px = x + 0.5f;
			float		w0 = SW_EdgeFn( p1, p2, px, py );
			float		w1 = SW_EdgeFn( p2, p0, px, py );
			float		w2 = SW_EdgeFn( p0, p1, px, py );
			float		dx, dy, z, q, w, src[4];
			int			i;

			if ( w0 < 0 || w1 < 0 || w2 < 0 )
				continue;
			if ( ( w0 == 0 && !tl0 ) || ( w1 == 0 && !tl1 ) || ( w2 == 0 && !tl2 ) )
				continue;

			dx = px - p0[0];
			dy = py - p0[1];
			z = attr[0][0] + dfdx[0] * dx + dfdy[0] * dy + depthOffset;
			if ( z < 0 ) z = 0;
			if ( z > 1 ) z = 1;
			// a fragment that fails the depth test is only dropped, unless
			// the stencil test is on and it has to run the depth-fail op
			// after the alpha test, so skip the texturing now if we can
			if ( sw.depthTest && !sw.stencilTest && !SW_DepthPass( z, drow[x] ) )
				continue;

			q = attr[0][1] + dfdx[1] * dx + dfdy[1] * dy;
			w = q != 0 ? 1.0f / q : 0;
			for ( i = 0; i < 4; i++ )
				src[i] = ( attr[0][4+i] + dfdx[4+i] * dx + dfdy[4+i] * dy ) * w * 255.0f;

			if ( smp ) {
				float sq = attr[0][2] + dfdx[2] * dx + dfdy[2] * dy;
				float tq = attr[0][3] + dfdx[3] * dx + dfdy[3] * dy;
				float s = sq * w, t = tq * w;
				float tex[4], lod = 0;
				const swLevel_t *base = &smp->tex->levels[0];
				// mip level per 2x2 pixel quad, from the differences of the
				// texture coordinates across the quad, like a GPU (coarse
				// derivatives): the whole quad samples the same level
				{
					float qx = ( x & ~1 ) + 0.5f - p0[0], qy = ( y & ~1 ) + 0.5f - p0[1];
					float s00, t00, s10, t10, s01, t01, qq, dsdx, dtdx, dsdy, dtdy, rho;
#define SW_ST_AT( ox, oy, so, to ) \
					qq = attr[0][1] + dfdx[1] * ( qx + ox ) + dfdy[1] * ( qy + oy ); \
					qq = qq != 0 ? 1.0f / qq : 0; \
					so = ( attr[0][2] + dfdx[2] * ( qx + ox ) + dfdy[2] * ( qy + oy ) ) * qq; \
					to = ( attr[0][3] + dfdx[3] * ( qx + ox ) + dfdy[3] * ( qy + oy ) ) * qq;
					SW_ST_AT( 0, 0, s00, t00 );
					SW_ST_AT( 1, 0, s10, t10 );
					SW_ST_AT( 0, 1, s01, t01 );
#undef SW_ST_AT
					dsdx = ( s10 - s00 ) * base->width;
					dtdx = ( t10 - t00 ) * base->height;
					dsdy = ( s01 - s00 ) * base->width;
					dtdy = ( t01 - t00 ) * base->height;
					rho = MAX( dsdx * dsdx + dtdx * dtdx, dsdy * dsdy + dtdy * dtdy );
					if ( rho > 1.0f )
						lod = 0.5f * log2f( rho );
					else if ( rho < 1.0f )
						lod = -1;	// magnified
				}
				SW_Sample( smp, s, t, lod, tex );
				SW_TexEnv( tex, src );
			} else {
				for ( i = 0; i < 4; i++ )
					src[i] = src[i] < 0 ? 0 : src[i] > 255 ? 255 : src[i];
			}

			SW_Fragment( y * swFb.width + x, z, src, keep );
		}
	}
}

// texture level from texel steps per pixel at level 0, as for triangles
static float SW_Lod( const swSampler_t *smp, float ds, float dt ) {
	float rho = ds * smp->tex->levels[0].width * ds * smp->tex->levels[0].width +
		dt * smp->tex->levels[0].height * dt * smp->tex->levels[0].height;
	if ( rho > 1.0f )
		return 0.5f * log2f( rho );
	return rho < 1.0f ? -1 : 0;
}

/*
** A line of width 1 in window space, by the diamond-exit rule as GPUs
** approximate it: an x-major line draws one pixel in each column whose
** centre lies in [start, end) along the line, in the row the line passes
** through at that centre (a y-major line likewise, by rows), so the pixel
** a strip's segments share is drawn once. Depth is interpolated linearly
** in window space, colour and texture coordinates perspective-correctly;
** the texture level comes from the step along the line.
*/
static void SW_RasterLine( const swScreenVert_t *a, const swScreenVert_t *b, const swSampler_t *smp ) {
	float		dx = b->x - a->x, dy = b->y - a->y;
	qboolean	xMajor = fabsf( dx ) >= fabsf( dy );
	float		start = xMajor ? a->x : a->y, len = ( xMajor ? b->x : b->y ) - start;
	float		va[8] = { a->z, a->q, a->sq, a->tq, a->rq, a->gq, a->bq, a->aq };
	float		vb[8] = { b->z, b->q, b->sq, b->tq, b->rq, b->gq, b->bq, b->aq };
	int			i, i0, i1, step, bx0, by0, bx1, by1, k;
	unsigned	keep;

	if ( len == 0 )
		return;
	SW_DrawBounds( &bx0, &by0, &bx1, &by1 );
	keep = SW_ColorKeep();
	if ( len > 0 ) {
		// centres i + 0.5 with start <= centre < end
		i0 = (int)ceilf( start - 0.5f );
		i1 = (int)ceilf( start + len - 0.5f );
		step = 1;
	} else {
		// centres with end < centre <= start
		i0 = (int)floorf( start - 0.5f );
		i1 = (int)floorf( start + len - 0.5f );
		step = -1;
	}

	for ( i = i0; i != i1; i += step ) {
		float	t = ( i + 0.5f - start ) / len, f[8], z, w, src[4];
		int		minor, x, y;

		minor = (int)floorf( xMajor ? a->y + t * dy : a->x + t * dx );
		x = xMajor ? i : minor;
		y = xMajor ? minor : i;
		if ( x < bx0 || x >= bx1 || y < by0 || y >= by1 )
			continue;
		for ( k = 0; k < 8; k++ )
			f[k] = va[k] + ( vb[k] - va[k] ) * t;
		z = f[0] < 0 ? 0 : f[0] > 1 ? 1 : f[0];
		if ( sw.depthTest && !sw.stencilTest && !SW_DepthPass( z, swFb.depth[y * swFb.width + x] ) )
			continue;
		w = f[1] != 0 ? 1.0f / f[1] : 0;
		for ( k = 0; k < 4; k++ )
			src[k] = f[4+k] * w * 255.0f;
		if ( smp ) {
			// texture coordinates one pixel further along, for the level
			float	t2 = t + 1.0f / fabsf( len ), q2, tex[4];
			float	s1 = f[2] * w, u1 = f[3] * w, s2, u2;
			q2 = va[1] + ( vb[1] - va[1] ) * t2;
			q2 = q2 != 0 ? 1.0f / q2 : 0;
			s2 = ( va[2] + ( vb[2] - va[2] ) * t2 ) * q2;
			u2 = ( va[3] + ( vb[3] - va[3] ) * t2 ) * q2;
			SW_Sample( smp, s1, u1, SW_Lod( smp, s2 - s1, u2 - u1 ), tex );
			SW_TexEnv( tex, src );
		} else {
			for ( k = 0; k < 4; k++ )
				src[k] = src[k] < 0 ? 0 : src[k] > 255 ? 255 : src[k];
		}
		SW_Fragment( y * swFb.width + x, z, src, keep );
	}
}

/*
==============================================================================

PRIMITIVE ASSEMBLY AND CLIPPING

==============================================================================
*/

static void SW_LerpClip( const swClipVertex_t *a, const swClipVertex_t *b, float t, swClipVertex_t *out ) {
	int i;
	for ( i = 0; i < 4; i++ ) {
		out->clip[i] = a->clip[i] + ( b->clip[i] - a->clip[i] ) * t;
		out->eye[i] = a->eye[i] + ( b->eye[i] - a->eye[i] ) * t;
		out->rgba[i] = a->rgba[i] + ( b->rgba[i] - a->rgba[i] ) * t;
	}
	out->st[0] = a->st[0] + ( b->st[0] - a->st[0] ) * t;
	out->st[1] = a->st[1] + ( b->st[1] - a->st[1] ) * t;
}

// distance to clip plane p (0..5 frustum, 6 user plane); inside when >= 0
static float SW_PlaneDist( const swClipVertex_t *v, int p ) {
	const float *c = v->clip;
	switch ( p ) {
	case 0: return c[3] + c[0];
	case 1: return c[3] - c[0];
	case 2: return c[3] + c[1];
	case 3: return c[3] - c[1];
	case 4: return c[3] + c[2];
	case 5: return c[3] - c[2];
	default:
		return sw.clipPlane[0] * v->eye[0] + sw.clipPlane[1] * v->eye[1] +
			sw.clipPlane[2] * v->eye[2] + sw.clipPlane[3] * v->eye[3];
	}
}

static int SW_ClipPolygon( swClipVertex_t *in, int n, swClipVertex_t *tmp ) {
	int		p, i, numPlanes = sw.clipPlane0 ? 7 : 6;
	swClipVertex_t *src = in, *dst = tmp;

	for ( p = 0; p < numPlanes; p++ ) {
		int m = 0;
		for ( i = 0; i < n; i++ ) {
			const swClipVertex_t *a = &src[i], *b = &src[( i + 1 ) % n];
			float da = SW_PlaneDist( a, p ), db = SW_PlaneDist( b, p );
			if ( da >= 0 )
				dst[m++] = *a;
			if ( ( da >= 0 ) != ( db >= 0 ) && m < SW_MAX_CLIP_VERTS )
				SW_LerpClip( a, b, da / ( da - db ), &dst[m++] );
			if ( m >= SW_MAX_CLIP_VERTS )
				break;
		}
		n = m;
		if ( n < 3 )
			return 0;
		{ swClipVertex_t *t = src; src = dst; dst = t; }
	}
	if ( src != in )
		memcpy( in, src, n * sizeof(swClipVertex_t) );
	return n;
}

static void SW_ToScreen( const swClipVertex_t *c, swScreenVert_t *s ) {
	float w = c->clip[3], q = w != 0 ? 1.0f / w : 0;
	float nx = c->clip[0] * q, ny = c->clip[1] * q, nz = c->clip[2] * q;
	s->x = sw.vpX + ( nx * 0.5f + 0.5f ) * sw.vpW;
	s->y = swFb.height - ( sw.vpY + ( ny * 0.5f + 0.5f ) * sw.vpH );
	s->z = sw.depthNear + ( sw.depthFar - sw.depthNear ) * ( nz * 0.5f + 0.5f );
	s->q = q;
	s->sq = c->st[0] * q;
	s->tq = c->st[1] * q;
	s->rq = c->rgba[0] * q;
	s->gq = c->rgba[1] * q;
	s->bq = c->rgba[2] * q;
	s->aq = c->rgba[3] * q;
}

static void SW_SetupSampler( swSampler_t *smp, qboolean *have ) {
	const swTexture_t *t = sw.bound ? &sw.textures[sw.bound] : NULL;
	*have = sw.texture2D && t && t->numLevels > 0;
	if ( !*have )
		return;
	smp->tex = t;
	smp->magLinear = t->magFilter != GL_NEAREST;
	smp->minLinear = t->minFilter == GL_LINEAR || t->minFilter == GL_LINEAR_MIPMAP_NEAREST || t->minFilter == GL_LINEAR_MIPMAP_LINEAR;
	smp->mipmap = t->minFilter != GL_NEAREST && t->minFilter != GL_LINEAR && t->numLevels > 1;
	smp->mipLinear = t->minFilter == GL_NEAREST_MIPMAP_LINEAR || t->minFilter == GL_LINEAR_MIPMAP_LINEAR;
}

// projection * modelview
static void SW_MVP( float *mvp ) {
	SW_MatMul( sw.projection[sw.projDepth], sw.modelview[sw.mvDepth], mvp );
}

// a vertex into clip and eye space
static void SW_ClipVertex( const float *mvp, const swVertex_t *v, swClipVertex_t *out ) {
	SW_Transform( mvp, v->pos, out->clip );
	SW_Transform( sw.modelview[sw.mvDepth], v->pos, out->eye );
	out->st[0] = v->st[0];
	out->st[1] = v->st[1];
	memcpy( out->rgba, v->rgba, sizeof(out->rgba) );
}

// a line segment: clipped to the same planes as triangles, then rasterized
static void SW_DrawLine( const swVertex_t *a, const swVertex_t *b ) {
	swClipVertex_t	c[2], e[2];
	swScreenVert_t	scr[2];
	float			t0 = 0, t1 = 1;
	int				p, numPlanes = sw.clipPlane0 ? 7 : 6;
	float			mvp[16];
	swSampler_t		smp;
	qboolean		haveTex;

	if ( !swFb.color )
		return;
	SW_MVP( mvp );
	SW_ClipVertex( mvp, a, &c[0] );
	SW_ClipVertex( mvp, b, &c[1] );
	// keep the part of the segment, by its parameter, inside every plane
	for ( p = 0; p < numPlanes; p++ ) {
		float da = SW_PlaneDist( &c[0], p ), db = SW_PlaneDist( &c[1], p );
		if ( da < 0 && db < 0 )
			return;
		if ( da < 0 )
			t0 = MAX( t0, da / ( da - db ) );
		else if ( db < 0 )
			t1 = MIN( t1, da / ( da - db ) );
	}
	if ( t0 >= t1 )
		return;
	SW_LerpClip( &c[0], &c[1], t0, &e[0] );
	SW_LerpClip( &c[0], &c[1], t1, &e[1] );
	SW_ToScreen( &e[0], &scr[0] );
	SW_ToScreen( &e[1], &scr[1] );
	SW_SetupSampler( &smp, &haveTex );
	SW_RasterLine( &scr[0], &scr[1], haveTex ? &smp : NULL );
}

// a point of size 1: dropped if outside any clip plane, else the pixel it is in
static void SW_DrawPoint( const swVertex_t *v ) {
	swClipVertex_t	c;
	swScreenVert_t	scr;
	int				p, numPlanes = sw.clipPlane0 ? 7 : 6, x, y, i, bx0, by0, bx1, by1;
	float			z, src[4], mvp[16];
	swSampler_t		smp;
	qboolean		haveTex;

	if ( !swFb.color )
		return;
	SW_MVP( mvp );
	SW_ClipVertex( mvp, v, &c );
	for ( p = 0; p < numPlanes; p++ ) {
		if ( SW_PlaneDist( &c, p ) < 0 )
			return;
	}
	SW_ToScreen( &c, &scr );
	x = (int)floorf( scr.x );
	y = (int)floorf( scr.y );
	SW_DrawBounds( &bx0, &by0, &bx1, &by1 );
	if ( x < bx0 || x >= bx1 || y < by0 || y >= by1 )
		return;
	z = scr.z < 0 ? 0 : scr.z > 1 ? 1 : scr.z;
	for ( i = 0; i < 4; i++ )
		src[i] = c.rgba[i] < 0 ? 0 : c.rgba[i] > 1 ? 255 : c.rgba[i] * 255.0f;
	SW_SetupSampler( &smp, &haveTex );
	if ( haveTex ) {
		float tex[4];
		SW_Sample( &smp, c.st[0], c.st[1], -1, tex );	// one texel, no level to pick
		SW_TexEnv( tex, src );
	}
	SW_Fragment( y * swFb.width + x, z, src, SW_ColorKeep() );
}

/*
** A triangle. In glPolygonMode GL_LINE (r_showtris) it is culled as a
** filled one would be and then its edges are drawn as lines: edges has a
** bit for each edge (1 a-b, 2 b-c, 4 c-a) so quads and polygons split into
** triangles leave out their inner diagonals, as GL's edge flags do.
*/
#define SW_EDGES_ALL	7

static void SW_DrawTriangle( const swVertex_t *a, const swVertex_t *b, const swVertex_t *c, int edges ) {
	const swVertex_t	*vs[3] = { a, b, c };
	swClipVertex_t		poly[SW_MAX_CLIP_VERTS], tmp[SW_MAX_CLIP_VERTS];
	swScreenVert_t		scr[SW_MAX_CLIP_VERTS];
	float				mvp[16];
	int					i, n;
	swSampler_t			smp;
	qboolean			haveTex;
	float				depthOffset = 0;

	if ( !swFb.color )
		return;

	SW_MVP( mvp );
	for ( i = 0; i < 3; i++ )
		SW_ClipVertex( mvp, vs[i], &poly[i] );

	n = SW_ClipPolygon( poly, 3, tmp );
	if ( n < 3 )
		return;
	for ( i = 0; i < n; i++ )
		SW_ToScreen( &poly[i], &scr[i] );

	// culling, from the winding in window space (y down flips it):
	// GL front faces are counter-clockwise with y up
	if ( sw.cullFace ) {
		float	area = 0;
		qboolean front;
		for ( i = 0; i < n; i++ ) {
			const swScreenVert_t *p = &scr[i], *q = &scr[( i + 1 ) % n];
			area += p->x * q->y - q->x * p->y;
		}
		front = area < 0;	// counter-clockwise with y up = clockwise with y down
		if ( sw.cullMode == GL_FRONT_AND_BACK )
			return;
		if ( sw.cullMode == GL_FRONT ? front : !front )
			return;
	}

	if ( sw.polygonMode == GL_LINE ) {
		// the original edges, each clipped as a line, so edges made by
		// clipping are not drawn (polygon offset only applies to fill)
		for ( i = 0; i < 3; i++ ) {
			if ( edges & ( 1 << i ) )
				SW_DrawLine( vs[i], vs[( i + 1 ) % 3] );
		}
		return;
	}

	if ( sw.polygonOffsetFill ) {
		// factor * max depth slope + units * smallest resolvable step
		float	ax = scr[1].x - scr[0].x, ay = scr[1].y - scr[0].y, az = scr[1].z - scr[0].z;
		float	bx = scr[2].x - scr[0].x, by = scr[2].y - scr[0].y, bz = scr[2].z - scr[0].z;
		float	det = ax * by - ay * bx, slope = 0;
		if ( det != 0 ) {
			float dzdx = ( az * by - bz * ay ) / det, dzdy = ( bz * ax - az * bx ) / det;
			slope = MAX( fabsf( dzdx ), fabsf( dzdy ) );
		}
		depthOffset = sw.offsetFactor * slope + sw.offsetUnits * ( 1.0f / 16777216.0f );
	}

	SW_SetupSampler( &smp, &haveTex );
	for ( i = 1; i + 1 < n; i++ )
		SW_RasterTriangle( &scr[0], &scr[i], &scr[i + 1], haveTex ? &smp : NULL, depthOffset );
}

// one vertex from the enabled arrays
static void SW_FetchArrayVertex( int index, swVertex_t *v ) {
	const float *f;
	int i;

	f = (const float *)( sw.vertexArray.ptr + index * sw.vertexArray.stride );
	v->pos[0] = f[0]; v->pos[1] = f[1];
	v->pos[2] = sw.vertexArray.size > 2 ? f[2] : 0;
	v->pos[3] = sw.vertexArray.size > 3 ? f[3] : 1;

	if ( sw.texArray.enabled && sw.texArray.ptr ) {
		f = (const float *)( sw.texArray.ptr + index * sw.texArray.stride );
		v->st[0] = f[0]; v->st[1] = f[1];
	} else {
		v->st[0] = sw.curST[0]; v->st[1] = sw.curST[1];
	}

	if ( sw.colorArray.enabled && sw.colorArray.ptr ) {
		if ( sw.colorArray.type == GL_UNSIGNED_BYTE ) {
			const byte *b = sw.colorArray.ptr + index * sw.colorArray.stride;
			for ( i = 0; i < 4; i++ )
				v->rgba[i] = i < sw.colorArray.size ? b[i] / 255.0f : 1;
		} else {
			f = (const float *)( sw.colorArray.ptr + index * sw.colorArray.stride );
			for ( i = 0; i < 4; i++ )
				v->rgba[i] = i < sw.colorArray.size ? f[i] : 1;
		}
	} else {
		memcpy( v->rgba, sw.curColor, sizeof(v->rgba) );
	}
}

static void APIENTRY sw_DrawElements( GLenum mode, GLsizei count, GLenum type, const GLvoid *indices ) {
	int			i;
	swVertex_t	v[3];

	if ( !sw.vertexArray.enabled || !sw.vertexArray.ptr || mode != GL_TRIANGLES )
		return;
	for ( i = 0; i + 2 < count; i += 3 ) {
		int k;
		for ( k = 0; k < 3; k++ ) {
			int index = type == GL_UNSIGNED_INT ? ((const GLuint *)indices)[i + k] :
				type == GL_UNSIGNED_SHORT ? ((const GLushort *)indices)[i + k] : ((const GLubyte *)indices)[i + k];
			SW_FetchArrayVertex( index, &v[k] );
		}
		SW_DrawTriangle( &v[0], &v[1], &v[2], SW_EDGES_ALL );
	}
}

/*
==============================================================================

IMMEDIATE MODE

==============================================================================
*/

static void SW_EmitImmediate( void ) {
	swVertex_t	*v = sw.immediate;
	int			n = sw.numImmediate, i;

	switch ( sw.beginMode ) {
	case GL_POINTS:
		for ( i = 0; i < n; i++ )
			SW_DrawPoint( &v[i] );
		break;
	case GL_LINES:
		for ( i = 0; i + 1 < n; i += 2 )
			SW_DrawLine( &v[i], &v[i + 1] );
		break;
	case GL_LINE_STRIP:
	case GL_LINE_LOOP:
		for ( i = 0; i + 1 < n; i++ )
			SW_DrawLine( &v[i], &v[i + 1] );
		if ( sw.beginMode == GL_LINE_LOOP && n > 2 )
			SW_DrawLine( &v[n - 1], &v[0] );
		break;
	case GL_TRIANGLES:
		for ( i = 0; i + 2 < n; i += 3 )
			SW_DrawTriangle( &v[i], &v[i + 1], &v[i + 2], SW_EDGES_ALL );
		break;
	case GL_TRIANGLE_STRIP:
		// every edge of a strip or fan is a real edge, even in line mode
		for ( i = 0; i + 2 < n; i++ ) {
			if ( i & 1 )
				SW_DrawTriangle( &v[i + 1], &v[i], &v[i + 2], SW_EDGES_ALL );
			else
				SW_DrawTriangle( &v[i], &v[i + 1], &v[i + 2], SW_EDGES_ALL );
		}
		break;
	case GL_TRIANGLE_FAN:
		for ( i = 1; i + 1 < n; i++ )
			SW_DrawTriangle( &v[0], &v[i], &v[i + 1], SW_EDGES_ALL );
		break;
	case GL_POLYGON:
		// only the outline: the first and last triangles add the edges to v[0]
		for ( i = 1; i + 1 < n; i++ )
			SW_DrawTriangle( &v[0], &v[i], &v[i + 1], 2 | ( i == 1 ? 1 : 0 ) | ( i + 2 == n ? 4 : 0 ) );
		break;
	case GL_QUADS:
		for ( i = 0; i + 3 < n; i += 4 ) {
			SW_DrawTriangle( &v[i], &v[i + 1], &v[i + 2], 1 | 2 );
			SW_DrawTriangle( &v[i], &v[i + 2], &v[i + 3], 2 | 4 );
		}
		break;
	default:
		break;
	}
}

static void APIENTRY sw_Begin( GLenum mode ) {
	sw.beginMode = mode;
	sw.numImmediate = 0;
}

static void APIENTRY sw_End( void ) {
	SW_EmitImmediate();
	sw.numImmediate = 0;
}

static void SW_ImmediateVertex( float x, float y, float z ) {
	swVertex_t *v;
	if ( sw.numImmediate >= SW_MAX_IMMEDIATE )
		return;
	v = &sw.immediate[sw.numImmediate++];
	v->pos[0] = x; v->pos[1] = y; v->pos[2] = z; v->pos[3] = 1;
	v->st[0] = sw.curST[0]; v->st[1] = sw.curST[1];
	memcpy( v->rgba, sw.curColor, sizeof(v->rgba) );
}

static void APIENTRY sw_Vertex2f( GLfloat x, GLfloat y ) { SW_ImmediateVertex( x, y, 0 ); }
static void APIENTRY sw_Vertex3f( GLfloat x, GLfloat y, GLfloat z ) { SW_ImmediateVertex( x, y, z ); }
static void APIENTRY sw_Vertex3fv( const GLfloat *v ) { SW_ImmediateVertex( v[0], v[1], v[2] ); }
static void APIENTRY sw_TexCoord2f( GLfloat s, GLfloat t ) { sw.curST[0] = s; sw.curST[1] = t; }
static void APIENTRY sw_TexCoord2fv( const GLfloat *v ) { sw.curST[0] = v[0]; sw.curST[1] = v[1]; }
static void APIENTRY sw_Color4f( GLfloat r, GLfloat g, GLfloat b, GLfloat a ) {
	sw.curColor[0] = r; sw.curColor[1] = g; sw.curColor[2] = b; sw.curColor[3] = a;
}
static void APIENTRY sw_Color3f( GLfloat r, GLfloat g, GLfloat b ) { sw_Color4f( r, g, b, 1 ); }
static void APIENTRY sw_Color4ubv( const GLubyte *v ) { sw_Color4f( v[0] / 255.0f, v[1] / 255.0f, v[2] / 255.0f, v[3] / 255.0f ); }

static void APIENTRY sw_ArrayElement( GLint i ) {
	swVertex_t *v;
	if ( sw.numImmediate >= SW_MAX_IMMEDIATE || !sw.vertexArray.ptr )
		return;
	v = &sw.immediate[sw.numImmediate++];
	SW_FetchArrayVertex( i, v );
}

static void APIENTRY sw_DrawArrays( GLenum mode, GLint first, GLsizei count ) {
	int i;
	sw_Begin( mode );
	for ( i = 0; i < count; i++ )
		sw_ArrayElement( first + i );
	sw_End();
}

/*
==============================================================================

SET-UP

==============================================================================
*/

void SW_ResetState( void ) {
	int i;

	if ( !sw.textures )
		sw.textures = calloc( SW_MAX_TEXTURES, sizeof(swTexture_t) );
	if ( !sw.immediate )
		sw.immediate = calloc( SW_MAX_IMMEDIATE, sizeof(swVertex_t) );
	for ( i = 0; i < SW_MAX_TEXTURES && sw.textures; i++ ) {
		SW_FreeTexture( &sw.textures[i] );
		sw.textures[i].used = qfalse;
	}
	sw.nextName = 1;
	sw.bound = 0;

	sw.matrixMode = GL_MODELVIEW;
	sw.mvDepth = sw.projDepth = 0;
	SW_Identity( sw.modelview[0] );
	SW_Identity( sw.projection[0] );
	sw.vpX = sw.vpY = 0; sw.vpW = swFb.width; sw.vpH = swFb.height;
	sw.scX = sw.scY = 0; sw.scW = swFb.width; sw.scH = swFb.height;
	sw.depthNear = 0; sw.depthFar = 1;
	sw.depthTest = sw.blend = sw.alphaTest = sw.cullFace = sw.scissorTest = qfalse;
	sw.texture2D = sw.polygonOffsetFill = sw.clipPlane0 = sw.stencilTest = qfalse;
	sw.depthFunc = GL_LESS;
	sw.depthMask = qtrue;
	sw.colorMask[0] = sw.colorMask[1] = sw.colorMask[2] = sw.colorMask[3] = qtrue;
	sw.blendSrc = GL_ONE; sw.blendDst = GL_ZERO;
	sw.alphaFunc = GL_ALWAYS; sw.alphaRef = 0;
	sw.cullMode = GL_BACK;
	sw.offsetFactor = sw.offsetUnits = 0;
	sw.texEnv = GL_MODULATE;
	sw.clearColor[0] = sw.clearColor[1] = sw.clearColor[2] = sw.clearColor[3] = 0;
	sw.clearDepth = 1;
	sw.clearStencil = 0;
	sw.stencilFunc = GL_ALWAYS;
	sw.stencilRef = 0;
	sw.stencilValueMask = sw.stencilWriteMask = 255;
	sw.stencilFail = sw.stencilZFail = sw.stencilZPass = GL_KEEP;
	sw.polygonMode = GL_FILL;
	memset( &sw.vertexArray, 0, sizeof(sw.vertexArray) );
	memset( &sw.texArray, 0, sizeof(sw.texArray) );
	memset( &sw.colorArray, 0, sizeof(sw.colorArray) );
	sw.curColor[0] = sw.curColor[1] = sw.curColor[2] = sw.curColor[3] = 1;
	sw.curST[0] = sw.curST[1] = 0;
	sw.error = GL_NO_ERROR;
	sw.packAlignment = 4;
}

void SW_SetGLProcs( void ) {
	// OpenGL 1.1
	qglBindTexture = sw_BindTexture;
	qglBlendFunc = sw_BlendFunc;
	qglClearColor = sw_ClearColor;
	qglClear = sw_Clear;
	qglClearStencil = sw_ClearStencil;
	qglColorMask = sw_ColorMask;
	qglCopyTexSubImage2D = sw_CopyTexSubImage2D;
	qglCullFace = sw_CullFace;
	qglDeleteTextures = sw_DeleteTextures;
	qglDepthFunc = sw_DepthFunc;
	qglDepthMask = sw_DepthMask;
	qglDisable = sw_Disable;
	qglDrawArrays = sw_DrawArrays;
	qglDrawElements = sw_DrawElements;
	qglEnable = sw_Enable;
	qglFinish = sw_Finish;
	qglFlush = sw_Flush;
	qglGenTextures = sw_GenTextures;
	qglGetBooleanv = sw_GetBooleanv;
	qglGetError = sw_GetError;
	qglGetIntegerv = sw_GetIntegerv;
	qglGetString = sw_GetString;
	qglLineWidth = sw_LineWidth;
	qglPolygonOffset = sw_PolygonOffset;
	qglReadPixels = sw_ReadPixels;
	qglScissor = sw_Scissor;
	qglStencilFunc = sw_StencilFunc;
	qglStencilMask = sw_StencilMask;
	qglStencilOp = sw_StencilOp;
	qglTexImage2D = sw_TexImage2D;
	qglTexParameterf = sw_TexParameterf;
	qglTexParameteri = sw_TexParameteri;
	qglTexSubImage2D = sw_TexSubImage2D;
	qglViewport = sw_Viewport;
	// fixed function
	qglAlphaFunc = sw_AlphaFunc;
	qglColor4f = sw_Color4f;
	qglColorPointer = sw_ColorPointer;
	qglDisableClientState = sw_DisableClientState;
	qglEnableClientState = sw_EnableClientState;
	qglLoadIdentity = sw_LoadIdentity;
	qglLoadMatrixf = sw_LoadMatrixf;
	qglMatrixMode = sw_MatrixMode;
	qglPopMatrix = sw_PopMatrix;
	qglPushMatrix = sw_PushMatrix;
	qglShadeModel = sw_ShadeModel;
	qglTexCoordPointer = sw_TexCoordPointer;
	qglTexEnvf = sw_TexEnvf;
	qglTranslatef = sw_Translatef;
	qglVertexPointer = sw_VertexPointer;
	// desktop 1.1
	qglClearDepth = sw_ClearDepth;
	qglDepthRange = sw_DepthRange;
	qglDrawBuffer = sw_DrawBuffer;
	qglPolygonMode = sw_PolygonMode;
	qglArrayElement = sw_ArrayElement;
	qglBegin = sw_Begin;
	qglClipPlane = sw_ClipPlane;
	qglColor3f = sw_Color3f;
	qglColor4ubv = sw_Color4ubv;
	qglEnd = sw_End;
	qglFrustum = sw_Frustum;
	qglOrtho = sw_Ortho;
	qglTexCoord2f = sw_TexCoord2f;
	qglTexCoord2fv = sw_TexCoord2fv;
	qglVertex2f = sw_Vertex2f;
	qglVertex3f = sw_Vertex3f;
	qglVertex3fv = sw_Vertex3fv;
	// compiled vertex arrays: accepted and ignored, so renderer_opengl1 sends
	// whole triangle lists through glDrawElements (r_primitives 2)
	qglLockArraysEXT = sw_LockArrays;
	qglUnlockArraysEXT = sw_UnlockArrays;
	// one texture unit: no multitexture entry points
	qglActiveTextureARB = NULL;
	qglClientActiveTextureARB = NULL;
	qglMultiTexCoord2fARB = NULL;
}
