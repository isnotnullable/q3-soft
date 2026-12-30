/*
===========================================================================
Copyright (C) 1999-2005 Id Software, Inc.
Copyright (C) 2026 quake2-modern and q3-soft contributors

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
** cl_bench.c: benchmark results files (tools/benchmark)
**
** Ported from quake2-modern's client/cl_bench.c.
**
** With bench_out set, a timedemo records every frame's time and, when the
** demo ends, adds a run to the JSON file bench_out names (made if missing):
** the machine (CPU model and features, logical cores, RAM, OS version), and
** per run the renderer, its GPU and driver strings, the resolution, the
** build, the settings that matter for speed, the fps and every frame's time.
** No user name, computer name, path, serial number or address is written,
** so the files can go straight into the repository (benchmarks/).
**
** cl_timedemoMsec sets how much game time each timedemo frame advances
** (stock Quake 3: 50 ms, 20 pictures a game second). The benchmark kit uses
** 10 ms: 100 pictures a game second, the same 100 moments in every renderer,
** so frame N of one run is the same picture as frame N of another and the
** runs compare frame by frame.
**
** bench_quit 1 quits afterwards, or when the demo can't be played.
*/
#include "client.h"
#include <time.h>

#if defined(_WIN32)
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0601
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0601	// GetActiveProcessorCount
#endif
#include <windows.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#endif

#if defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)
#define BENCH_X86 1
#if defined(_MSC_VER)
#include <intrin.h>
static void bench_cpuid( unsigned leaf, unsigned sub, unsigned r[4] )
{
	int	v[4];
	__cpuidex( v, leaf, sub );
	r[0] = v[0]; r[1] = v[1]; r[2] = v[2]; r[3] = v[3];
}
#else
#include <cpuid.h>
static void bench_cpuid( unsigned leaf, unsigned sub, unsigned r[4] )
{
	__cpuid_count( leaf, sub, r[0], r[1], r[2], r[3] );
}
#endif
#endif

static cvar_t	*bench_out;
static cvar_t	*bench_demo;
static cvar_t	*bench_quit;
static cvar_t	*bench_shots;		// timedemo frames to screenshot: "100 500 1200"
static int		shot_pending;		// frame number to screenshot this frame, or 0
static qboolean	bench_armed;		// a benchmark demo has been asked for: bench_quit may quit
static int		ready_waits;		// frames waitready has seen the client disconnected
static cvar_t	*r_bench_present_ms;	// set by the renderer: time spent showing the last frame
static cvar_t	*r_bench_jobs_ms;		// set by renderer_soft: time its threads worked in the last frame

static float	*frame_ms;
static float	*stage_ms;			// per frame: render, present, render-thread jobs
static int		num_frames, max_frames;
static unsigned long long	last_us;
static double	acc_us;				// this frame so far: SCR_UpdateScreen

/* a microsecond clock: Sys_Milliseconds is too coarse at hundreds of fps */
unsigned long long CL_Bench_Microseconds( void )
{
#if defined(_WIN32)
	static LARGE_INTEGER	freq;
	LARGE_INTEGER			now;
	if ( !freq.QuadPart )
		QueryPerformanceFrequency( &freq );
	QueryPerformanceCounter( &now );
	return (unsigned long long)( now.QuadPart / freq.QuadPart ) * 1000000ULL +
		(unsigned long long)( now.QuadPart % freq.QuadPart ) * 1000000ULL / freq.QuadPart;
#else
	struct timespec	ts;
	clock_gettime( CLOCK_MONOTONIC, &ts );
	return (unsigned long long)ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;
#endif
}

qboolean CL_Bench_Active( void )
{
	return bench_out && bench_out->string[0] && cl_timedemo && cl_timedemo->integer;
}

/* the client's time in SCR_UpdateScreen: the frame's drawing and showing */
void CL_Bench_Stage( unsigned long long us )
{
	if ( CL_Bench_Active() )
		acc_us += us;
}

/*
** waitready: the map is in and the game is drawing frames. If the client
** stays disconnected (the map didn't load), give up after about 300 frames
** rather than holding the script, and everything typed, forever.
*/
static qboolean CL_Bench_Ready( void )
{
	if ( clc.state == CA_ACTIVE && cl.snap.valid && cls.cgameStarted )
	{
		ready_waits = 0;
		return qtrue;
	}
	if ( clc.state == CA_DISCONNECTED && ++ready_waits > 300 )
	{
		Com_Printf( S_COLOR_YELLOW "waitready: no map loaded, going on\n" );
		ready_waits = 0;
		return qtrue;
	}
	return qfalse;
}

/*
** waitready: holds a script until the map is loaded and the player is in it,
** so the waits after it count drawn frames, not loading. For scripted test
** scenes (tools/scenes).
*/
static void CL_WaitReady_f( void )
{
	ready_waits = 0;
	Cbuf_WaitUntil( CL_Bench_Ready );
}

void CL_Bench_Init( void )
{
	Cmd_AddCommand( "waitready", CL_WaitReady_f );
	bench_out = Cvar_Get( "bench_out", "", 0 );
	Cvar_SetDescription( bench_out, "Benchmark results file a timedemo adds its run to (tools/benchmark)" );
	bench_demo = Cvar_Get( "bench_demo", "", 0 );
	Cvar_SetDescription( bench_demo, "Demo name written into the benchmark results" );
	bench_quit = Cvar_Get( "bench_quit", "0", 0 );
	bench_shots = Cvar_Get( "bench_shots", "", 0 );
	Cvar_SetDescription( bench_shots, "Timedemo frame numbers to screenshot (golden-image tests)" );
	Cvar_SetDescription( bench_quit, "Quit when the benchmark timedemo ends or fails" );
	r_bench_present_ms = Cvar_Get( "r_bench_present_ms", "0", 0 );
	r_bench_jobs_ms = Cvar_Get( "r_bench_jobs_ms", "0", 0 );
}

/* is frame n in bench_shots? */
static qboolean shot_wanted( int n )
{
	const char	*s = bench_shots ? bench_shots->string : "";
	char		*end;
	long		v;

	while ( *s )
	{
		v = strtol( s, &end, 10 );
		if ( end == s )
		{
			s++;
			continue;
		}
		if ( v == n )
			return qtrue;
		s = end;
	}
	return qfalse;
}

/*
** from SCR_UpdateScreen, after the frame is drawn and before re.EndFrame:
** a screenshot asked for this frame is taken of this very picture, as
** screenshots/<bench_demo>-<renderer>-<frame>.tga in the home folder
*/
void CL_Bench_BeforeEndFrame( void )
{
	if ( !shot_pending )
		return;
	Cmd_ExecuteString( va( "screenshot %s-%s-%06d",
		bench_demo->string[0] ? bench_demo->string : "demo",
		Cvar_VariableString( "cl_renderer" ), shot_pending ) );
	shot_pending = 0;
}

/* each timedemo frame, from CL_SetCGameTime: the time since the last one */
void CL_Bench_Frame( void )
{
	unsigned long long	now;
	float	render, present;

	if ( cl_timedemo && cl_timedemo->integer && bench_shots->string[0] && shot_wanted( clc.timeDemoFrames ) )
		shot_pending = clc.timeDemoFrames;
	if ( !CL_Bench_Active() )
		return;
	now = CL_Bench_Microseconds();
	if ( clc.timeDemoFrames <= 1 || !last_us )
	{
		num_frames = 0;		// a new timedemo
		last_us = now;
		acc_us = 0;
		return;
	}
	if ( num_frames == max_frames )
	{
		int		m = max_frames ? max_frames * 2 : 8192;
		float	*n = realloc( frame_ms, m * sizeof(float) );
		float	*n3;
		if ( !n )
			return;
		frame_ms = n;
		n3 = realloc( stage_ms, m * 3 * sizeof(float) );
		if ( !n3 )
			return;
		stage_ms = n3;
		max_frames = m;
	}
	present = r_bench_present_ms->value;
	render = acc_us / 1000.0f - present;
	if ( render < 0 )
		render = 0;
	stage_ms[num_frames*3 + 0] = render;
	stage_ms[num_frames*3 + 1] = present;
	stage_ms[num_frames*3 + 2] = r_bench_jobs_ms->value;
	acc_us = 0;
	frame_ms[num_frames++] = ( now - last_us ) / 1000.0f;
	last_us = now;
}

/* JSON string: printable ASCII only, quotes and backslashes escaped */
static void json_str( FILE *f, const char *s )
{
	fputc( '"', f );
	for ( ; s && *s; s++ )
	{
		unsigned char c = *s;
		if ( c == '"' || c == '\\' )
			fprintf( f, "\\%c", c );
		else if ( c >= 32 && c < 127 )
			fputc( c, f );
	}
	fputc( '"', f );
}

static void cpu_model( char *out, int size )
{
#ifdef BENCH_X86
	unsigned	r[4], brand[13];
	char		*s;
	int			i;

	bench_cpuid( 0x80000000, 0, r );
	if ( r[0] >= 0x80000004 )
	{
		for ( i = 0; i < 3; i++ )
			bench_cpuid( 0x80000002 + i, 0, brand + i * 4 );
		brand[12] = 0;
		for ( s = (char *)brand; *s == ' '; s++ )
			;
		Q_strncpyz( out, s, size );
		for ( i = strlen( out ) - 1; i >= 0 && out[i] == ' '; i-- )
			out[i] = 0;
		return;
	}
#elif defined(__APPLE__)
	size_t len = size;
	if ( sysctlbyname( "machdep.cpu.brand_string", out, &len, NULL, 0 ) == 0 )
		return;
#endif
	Q_strncpyz( out, "unknown", size );
}

/* instruction sets the software renderer can use (Bulldozer: AVX, no AVX2) */
static void cpu_features( char *out, int size )
{
	out[0] = 0;
#ifdef BENCH_X86
	{
		unsigned	r0[4], r1[4], r7[4] = { 0 };
		bench_cpuid( 0, 0, r0 );
		bench_cpuid( 1, 0, r1 );
		if ( r0[0] >= 7 )
			bench_cpuid( 7, 0, r7 );
		if ( r1[3] & (1u<<26) ) Q_strcat( out, size, "sse2 " );
		if ( r1[2] & (1u<<0) )  Q_strcat( out, size, "sse3 " );
		if ( r1[2] & (1u<<9) )  Q_strcat( out, size, "ssse3 " );
		if ( r1[2] & (1u<<19) ) Q_strcat( out, size, "sse4.1 " );
		if ( r1[2] & (1u<<20) ) Q_strcat( out, size, "sse4.2 " );
		if ( r1[2] & (1u<<28) ) Q_strcat( out, size, "avx " );
		if ( r1[2] & (1u<<12) ) Q_strcat( out, size, "fma " );
		if ( r7[1] & (1u<<5) )  Q_strcat( out, size, "avx2 " );
		if ( r7[1] & (1u<<16) ) Q_strcat( out, size, "avx512f " );
	}
#elif defined(__aarch64__) || defined(_M_ARM64)
	Q_strcat( out, size, "neon " );
#endif
	if ( out[0] )
		out[strlen( out ) - 1] = 0;
}

static void os_version( char *out, int size )
{
#if defined(_WIN32)
	typedef LONG (WINAPI *rtlgetversion_t)( OSVERSIONINFOW * );
	OSVERSIONINFOW	v;
	rtlgetversion_t	fn = (rtlgetversion_t)(void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "RtlGetVersion" );

	memset( &v, 0, sizeof(v) );
	v.dwOSVersionInfoSize = sizeof(v);
	if ( fn && fn( &v ) == 0 )
		Com_sprintf( out, size, "Windows %lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber );
	else
		Q_strncpyz( out, "Windows", size );
#else
	struct utsname	u;
	if ( uname( &u ) == 0 )
		Com_sprintf( out, size, "%s %s %s", u.sysname, u.release, u.machine );	// no host name
	else
		Q_strncpyz( out, "unknown", size );
#endif
}

/* the logical CPUs this process can run on */
static int bench_usable_cores( void )
{
#if defined(_WIN32)
	DWORD n = GetActiveProcessorCount( ALL_PROCESSOR_GROUPS );
	return n > 0 ? (int)n : 1;
#else
	long n = sysconf( _SC_NPROCESSORS_ONLN );
	return n > 0 ? (int)n : 1;
#endif
}

/* every logical CPU in the machine (Windows: from GetSystemCpuSetInformation,
** which sees past processor groups; each entry starts with its DWORD size
** and DWORD type, 0 = CpuSetInformation) */
static int bench_logical_cores( void )
{
#if defined(_WIN32)
	typedef BOOL (WINAPI *gscsi_t)( void *, ULONG, PULONG, HANDLE, ULONG );
	gscsi_t	gscsi = (gscsi_t)(void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "GetSystemCpuSetInformation" );
	ULONG	len = 0;
	byte	*buf, *p;
	int		n = 0;

	if ( gscsi )
	{
		gscsi( NULL, 0, &len, GetCurrentProcess(), 0 );
		if ( len && ( buf = malloc( len ) ) != NULL )
		{
			if ( gscsi( buf, len, &len, GetCurrentProcess(), 0 ) )
				for ( p = buf; p + 8 <= buf + len && *(DWORD *)p; p += *(DWORD *)p )
					if ( ((DWORD *)p)[1] == 0 )
						n++;
			free( buf );
		}
		if ( n > 0 )
			return n;
	}
#endif
	return bench_usable_cores();
}

static int bench_ram_mb( void )
{
#if defined(_WIN32)
	MEMORYSTATUSEX	m;
	m.dwLength = sizeof(m);
	if ( GlobalMemoryStatusEx( &m ) )
		return (int)( m.ullTotalPhys / ( 1024 * 1024 ) );
#elif defined(__APPLE__)
	unsigned long long	mem = 0;
	size_t				len = sizeof(mem);
	if ( sysctlbyname( "hw.memsize", &mem, &len, NULL, 0 ) == 0 )
		return (int)( mem / ( 1024 * 1024 ) );
#elif defined(_SC_PHYS_PAGES)
	long pages = sysconf( _SC_PHYS_PAGES ), page = sysconf( _SC_PAGESIZE );
	if ( pages > 0 && page > 0 )
		return (int)( (unsigned long long)pages * page / ( 1024 * 1024 ) );
#endif
	return 0;
}

static int cmp_float( const void *a, const void *b )
{
	float x = *(const float *)a, y = *(const float *)b;
	return x < y ? -1 : x > y;
}

static void write_array( FILE *f, const char *name, const float *v, int stride, int n )
{
	int i;
	fprintf( f, ",\n      \"%s\": [", name );
	for ( i = 0; i < n; i++ )
		fprintf( f, "%s%.2f", i ? ( i % 20 ? "," : ",\n        " ) : "\n        ", v[i * stride] );
	fprintf( f, "\n      ]" );
}

/* the run as one JSON object */
static void write_run( FILE *f, int frames, float seconds )
{
	float		*sorted;
	float		median = 0, p99 = 0;
	time_t		t = time( NULL );
	char		date[32];

	strftime( date, sizeof(date), "%Y-%m-%dT%H:%M:%SZ", gmtime( &t ) );

	sorted = malloc( ( num_frames ? num_frames : 1 ) * sizeof(float) );
	if ( sorted && num_frames )
	{
		memcpy( sorted, frame_ms, num_frames * sizeof(float) );
		qsort( sorted, num_frames, sizeof(float), cmp_float );
		median = sorted[num_frames / 2];
		p99 = sorted[( num_frames * 99 ) / 100];
	}
	free( sorted );

	fprintf( f, "    {\n      \"date\": " );
	json_str( f, date );
	fprintf( f, ",\n      \"build\": " );
	json_str( f, Cvar_VariableString( "version" ) );
	fprintf( f, ",\n      \"demo\": " );
	json_str( f, bench_demo->string );
	fprintf( f, ",\n      \"renderer\": " );
	json_str( f, Cvar_VariableString( "cl_renderer" ) );
	fprintf( f, ",\n      \"gpu\": " );
	json_str( f, cls.glconfig.renderer_string );
	fprintf( f, ",\n      \"driver\": " );
	json_str( f, cls.glconfig.version_string );
	fprintf( f, ",\n      \"width\": %d,\n      \"height\": %d", cls.glconfig.vidWidth, cls.glconfig.vidHeight );
	fprintf( f, ",\n      \"settings\": {\"timedemo_msec\": %d, \"r_textureMode\": ", cl_timedemoMsec->integer );
	json_str( f, Cvar_VariableString( "r_textureMode" ) );
	fprintf( f, ", \"r_picmip\": %g, \"r_vertexLight\": %g, \"r_dynamiclight\": %g, \"r_flares\": %g, \"r_swapInterval\": %g, \"com_maxfps\": %g, \"sw_threads\": %g}",
		Cvar_VariableValue( "r_picmip" ), Cvar_VariableValue( "r_vertexLight" ),
		Cvar_VariableValue( "r_dynamiclight" ), Cvar_VariableValue( "r_flares" ),
		Cvar_VariableValue( "r_swapInterval" ), Cvar_VariableValue( "com_maxfps" ),
		Cvar_VariableValue( "sw_threads" ) );
	fprintf( f, ",\n      \"frames\": %d,\n      \"seconds\": %.3f,\n      \"fps\": %.1f", frames, seconds,
		seconds > 0 ? frames / seconds : 0 );
	fprintf( f, ",\n      \"median_ms\": %.2f,\n      \"p99_ms\": %.2f", median, p99 );
	write_array( f, "frame_ms", frame_ms, 1, num_frames );
	// where each frame went: drawing it (render_ms), showing it (present_ms)
	// and, for the software renderer, the time its threads worked (jobs_ms)
	write_array( f, "render_ms", stage_ms + 0, 3, num_frames );
	write_array( f, "present_ms", stage_ms + 1, 3, num_frames );
	write_array( f, "jobs_ms", stage_ms + 2, 3, num_frames );
	fprintf( f, "\n    }" );
}

/* CL_PlayDemo_f, after its own disconnect: a benchmark demo is starting */
void CL_Bench_Arm( void )
{
	bench_armed = bench_out && bench_out->string[0] && bench_quit && bench_quit->integer;
}

/* the client is disconnecting: when a benchmark demo has ended or failed
** (no such demo, a drop), quit, so a hidden run never sits there forever */
void CL_Bench_Disconnect( void )
{
	if ( !bench_armed )
		return;
	bench_armed = qfalse;
	Cbuf_AddText( "quit\n" );
}

/* when a timedemo ends, from CL_DemoCompleted */
void CL_Bench_Done( int frames, int msec )
{
	char	*old = NULL;
	long	len;
	FILE	*f;
	char	path[MAX_OSPATH];

	if ( !CL_Bench_Active() || frames <= 0 )
		return;

	Q_strncpyz( path, bench_out->string, sizeof(path) );

	// an existing file: keep it, and add this run before its closing "]}"
	f = fopen( path, "rb" );
	if ( f )
	{
		fseek( f, 0, SEEK_END );
		len = ftell( f );
		fseek( f, 0, SEEK_SET );
		old = len > 0 ? malloc( len + 1 ) : NULL;
		if ( old && fread( old, 1, len, f ) == (size_t)len )
			old[len] = 0;
		else
		{
			free( old );
			old = NULL;
		}
		fclose( f );
	}

	f = fopen( path, "wb" );
	if ( !f )
	{
		Com_Printf( "bench: couldn't write %s\n", path );
		free( old );
		return;
	}

	if ( old && strrchr( old, ']' ) )
	{
		char *end = strrchr( old, ']' );
		*end = 0;
		while ( end > old && ( end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ' ) )
			*--end = 0;
		fprintf( f, "%s,\n", old );
	}
	else
	{
		char	cpu[64], feat[128], os[128];

		cpu_model( cpu, sizeof(cpu) );
		cpu_features( feat, sizeof(feat) );
		os_version( os, sizeof(os) );
		fprintf( f, "{\n  \"format\": 1,\n  \"game\": \"q3\",\n  \"system\": {\n    \"cpu\": " );
		json_str( f, cpu );
		fprintf( f, ",\n    \"cpu_features\": " );
		json_str( f, feat );
		fprintf( f, ",\n    \"logical_cores\": %d,\n    \"usable_cores\": %d,\n    \"ram_mb\": %d,\n    \"os\": ",
			bench_logical_cores(), bench_usable_cores(), bench_ram_mb() );
		json_str( f, os );
		fprintf( f, "\n  },\n  \"runs\": [\n" );
	}
	write_run( f, frames, msec / 1000.0f );
	fprintf( f, "\n  ]\n}\n" );
	fclose( f );
	free( old );

	Com_Printf( "bench: %d frames, %.1f fps -> %s\n", frames, msec > 0 ? frames * 1000.0f / msec : 0, path );
	num_frames = 0;
	last_us = 0;
}
