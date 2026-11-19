/*
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
#ifndef __REF_H
#define __REF_H

#include "../qcommon/qcommon.h"

#define	MAX_DLIGHTS		32
#define	MAX_ENTITIES	256		// PATCH: increased entity limit (retail 128)
#define	MAX_PARTICLES	4096
#define	MAX_LIGHTSTYLES	256

#define POWERSUIT_SCALE		4.0F

#define SHELL_RED_COLOR		0xF2
#define SHELL_GREEN_COLOR	0xD0
#define SHELL_BLUE_COLOR	0xF3

#define SHELL_RG_COLOR		0xDC
//#define SHELL_RB_COLOR		0x86
#define SHELL_RB_COLOR		0x68
#define SHELL_BG_COLOR		0x78

//ROGUE
#define SHELL_DOUBLE_COLOR	0xDF // 223
#define	SHELL_HALF_DAM_COLOR	0x90
#define SHELL_CYAN_COLOR	0x72
//ROGUE

#define SHELL_WHITE_COLOR	0xD7

typedef struct entity_s
{
	struct model_s		*model;			// opaque type outside refresh
	float				angles[3];

	/*
	** most recent data
	*/
	float				origin[3];		// also used as RF_BEAM's "from"
	int					frame;			// also used as RF_BEAM's diameter

	/*
	** previous data for lerping
	*/
	float				oldorigin[3];	// also used as RF_BEAM's "to"
	int					oldframe;

	/*
	** misc
	*/
	float	backlerp;				// 0.0 = current, 1.0 = old
	int		skinnum;				// also used as RF_BEAM's palette index

	int		lightstyle;				// for flashing entities
	float	alpha;					// ignore if RF_TRANSLUCENT isn't set

	struct image_s	*skin;			// NULL for inline skin
	int		flags;

	// Kingpin extensions (layout decoded from retail kingpin.exe CL_AddPacketEntities @ 0x4056A0)
	int		renderfx;				// @72: entity_state.renderfx2
	byte	invisible_objects;		// @76: MDX sub-part visibility bit flags
	byte	object_skins[8];		// @77: MDX per-object skin indexes
	byte	is_part;				// @85: true if this entity is an MDX sub-part
	byte	_pad_part[2];			// @86
	model_lighting_t model_lighting;	// @88: directional lighting (0x8C bytes)
	float	scale;					// @228: entity scale (0.0 - 2.0)
	int		kp_solid;				// KP-PORT (debug only): entity_state solid (packed bbox) for r_showbbox 2

} entity_t;

#define ENTITY_FLAGS  68

typedef struct
{
	vec3_t	origin;
	vec3_t	color;
	float	intensity;
} dlight_t;

typedef struct
{
	vec3_t	origin;
	int		color;
	float	alpha;
	// KP-PORT: retail refdef particles are 28 bytes (7 dwords,
	// V_AddParticle 0x41B3F0 `7 * r_numparticles` stride), not Q2's 20. The two
	// extra fields are consumed by ref_gl's two particle passes (sub_1000F100 and
	// sub_1000F630): see GL_DrawParticles / GL_DrawSpriteParticles.
	int		type;		// 0 = dot, 1..49 = sprite quad, 50..52 = coloured-ramp dot
	int		time;		// (int)(cparticle time - 1000000): spawn time for type 5 growth
} particle_t;

typedef struct
{
	float		rgb[3];			// 0.0 - 2.0
	float		white;			// highest of rgb
} lightstyle_t;

// ---------------------------------------------------------------------------
// KP-PORT: the Kingpin additions to refdef_t. Retail's refdef_t is 0x80 bytes
// (ref_gl R_RenderFrame copies 32 dwords into r_newrefdef at 0x1006C9E0) and
// V_RenderView (kingpin.exe 0x41BE10) fills the four arrays after `dlights`:
//   +0x60 particles  (r_particles  0xD3BDC0, V_AddParticle 0x41B3F0, max 4096)
//   +0x68 droplets   (r_droplets   0xD12D60, V_AddDroplet  0x41B450, max 6000)
//   +0x70 flares     (0xD60840, 44-byte entries, max 64: origin, rgb 1,1,1,
//                     size 64 -- added by V_RenderView for a light flare the
//                     view is sitting on, dist < 0.1 and inPVS). ref_gl never
//                     reads this array, so the port leaves it out.
//   +0x78 burns      (r_burns      0xD61340, V_AddBurn     0x41B510, max 32)
// Older notes called the droplet array "unk1" and the burn array "unk3", after
// the decompile's global_refdef field names; kpcheat's engine.h has an "unk4"
// that isn't there (the struct ends at 0x80).
// ---------------------------------------------------------------------------

/*
kp_droplet_t -- one rain/snow drop, 28 bytes as retail (V_AddDroplet stores
origin, color, alpha, type, time). Producers: CL_SnowParticle 0x409200 and
CL_RainParticle 0x409290 spawn emitters (pool of 6000, CL_ClearParticles
0x408100), CL_AddDroplets 0x40B200 moves them and calls V_AddDroplet each frame.
ref_gl draws the array twice from R_DrawParticlesAndFlares 0x1000FEB0:
  0x1000F980 (GL_DrawDropletDots)    type 0: a particle triangle, colour 0.5 grey
                                      with `alpha`, size 1.5 * (1 + dist*0.004)
  0x1000FB70 (GL_DrawDropletSprites) type != 0: a GL_QUADS sprite from
                                      kp_sprites[type], white with `alpha`; type
                                      21 is 1.0 units and 124..127 6.0, both
                                      oriented by currententity's angles with
                                      culling off; any other type 8.0, facing the
                                      camera
Retail never sets a nonzero type: rain writes 0, snow leaves the pool's 0
(CL_ClearParticles clears +0x3C), so only the dot pass draws anything. The
port's cl_rainfx option uses types 21 and 124..127 (client/kp_stubs.c).
*/
typedef struct
{
	vec3_t	origin;
	int		color;			// palette index, (rand() & 7) + 10; ref_gl does not read it
	float	alpha;			// draw alpha: snow 0.4, rain 0.25
	int		type;			// 0 = dot, else kp_sprites[] index for the sprite pass
	int		time;			// (int)(emitter spawn time - 1000000); ref_gl does not read it
} kp_droplet_t;


// KP-PORT: one lightmap burn request, 36 bytes like retail's entry
typedef struct kp_burn_s
{
	int			time;			// retail +0, unused by the renderer
	vec3_t		origin;
	float		radius;
	float		intensity;		// < 0 darkens (scorch), > 0 adds colour
	vec3_t		color;
} kp_burn_t;

typedef struct
{
	int			x, y, width, height;// in virtual screen coordinates
	float		fov_x, fov_y;
	float		vieworg[3];
	float		viewangles[3];
	float		blend[4];			// rgba 0-1 full screen blend
	float		time;				// time is uesed to auto animate
	int			rdflags;			// RDF_UNDERWATER, etc

	byte		*areabits;			// if not NULL, only areas with set bits will be drawn

	lightstyle_t	*lightstyles;	// [MAX_LIGHTSTYLES]

	int			num_entities;
	entity_t	*entities;

	int			num_dlights;
	dlight_t	*dlights;

	int			num_particles;
	particle_t	*particles;

	int			num_droplets;		// KP-PORT: rain/snow, see kp_droplet_t
	kp_droplet_t *droplets;

	// (retail +0x70: the flare array, unused by ref_gl -- see above)

	// KP-PORT: retail refdef +0x78 = lightmap BURN
	// list (renderer 0x10006760 -> 0x10006640 -> 0x10006310). Each entry
	// permanently scorches (intensity < 0) or paints (intensity > 0) the lightmap
	// samples of nearby world surfaces. Filled by client V_AddBurn (retail
	// sub_41B510, max 32 per frame).
	int			num_burns;
	struct kp_burn_s *burns;
} refdef_t;



#define	API_VERSION		3

//
// these are the functions exported by the refresh module
//
typedef struct
{
	// if api_version is different, the dll cannot be used
	int		api_version;

	// called when the library is loaded
	qboolean	(*Init) ( void *hinstance, void *wndproc );

	// called before the library is unloaded
	void	(*Shutdown) (void);

	// All data that will be used in a level should be
	// registered before rendering any frames to prevent disk hits,
	// but they can still be registered at a later time
	// if necessary.
	//
	// EndRegistration will free any remaining data that wasn't registered.
	// Any model_s or skin_s pointers from before the BeginRegistration
	// are no longer valid after EndRegistration.
	//
	// Skins and images need to be differentiated, because skins
	// are flood filled to eliminate mip map edge errors, and pics have
	// an implicit "pics/" prepended to the name. (a pic name that starts with a
	// slash will not use the "pics/" prefix or the ".pcx" postfix)
	void	(*BeginRegistration) (char *map);
	struct model_s *(*RegisterModel) (char *name);
	struct image_s *(*RegisterSkin) (char *name);
	struct image_s *(*RegisterPic) (char *name);
	void	(*SetSky) (char *name, float rotate, vec3_t axis);

	// Kingpin: fog (density + rgb from CS_DENSITY/CS_FOGVAL configstrings)
	// and the surface-sprite texture table (retail ref_gl @ 0x10015DC0)
	void	(*RegisterSprites)(float density, vec3_t fogcolor, float density2, vec3_t fogcolor2);
	void	(*RegisterPainSkins)(struct model_s *model, char *part);

	void	(*EndRegistration) (void);

	void	(*RenderFrame) (refdef_t *fd);

	void	(*DrawGetPicSize) (int *w, int *h, char *name);	// will return 0 0 if not found
	void	(*DrawPic) (int x, int y, char *name);
	void	(*DrawStretchPic) (int x, int y, int w, int h, char *name);
	void	(*DrawChar) (int x, int y, int c);

	// Kingpin additions (retail refexport)
	void	(*DrawPicTransparent) (int x, int y, char *name, float alpha);
	void	(*DrawStretchPicAlpha) (int x, int y, int w, int h, char *name, float alpha);
	void	(*DrawChar_Special) (int x, int y, int c);
	void	(*DrawChar_NoteFont) (int x, int y, int c);
	void	(*DrawCharOverload) (int x, int y, int c, float *clr, float scale, float alpha);
	void	(*DrawFillAlpha) (int x, int y, int w, int h, float r, float g, float b, float alpha);

	void	(*DrawTileClear) (int x, int y, int w, int h, char *name);
	void	(*DrawFill) (int x, int y, int w, int h, int c);
	void	(*DrawFadeScreen) (void);

	// Draw images for cinematic rendering (which can have a different palette). Note that calls
	void	(*DrawStretchRaw) (int x, int y, int w, int h, int cols, int rows, byte *data);

	/*
	** video mode and refresh state management entry points
	*/
	void	(*CinematicSetPalette)( const unsigned char *palette);	// NULL = game palette
	void	(*BeginFrame)( float camera_separation );
	void	(*EndFrame) (void);

	void	(*AppActivate)( qboolean activate );

	// KP-PORT (RefAPI sprite/decal spawner wiring):
	// retail's persistent sprite/decal-billboard spawner. In kingpin.exe this is the
	// client-side global function pointer "dword_48269C" (called throughout
	// CL_ParseTEnt/V_RenderView/several "unidentified" effect functions -- see
	// decomp/engine/*/*.c grep hits for "dword_48269C"); it is
	// populated at renderer-load time from a field of the struct ref_gl.dll's real
	// GetRefAPI (ref_gl.dll @ 0x100124A0) returns, and that the real implementation
	// behind it is ref_gl.dll's sub_1000D980 (decomp/ref_gl/1000D980_sub_1000D980.c).
	//
	// Field position: DECOMPILE-CONFIRMED. GetRefAPI builds a 33-dword (0x84-byte)
	// local struct and qmemcpy's it out wholesale; 32 of those 33 dwords (indices
	// 0-31) are explicitly assigned in the decompile, and indices 0-30 map cleanly
	// 1:1 onto this port's existing fields above (api_version..AppActivate, in the
	// same relative order, with Kingpin's own known insertions -- RegisterSprites/
	// RegisterPainSkins after SetSky, several extra DrawChar_*/Draw*Alpha variants --
	// already accounted for by this struct). Index 31
	// (the LAST explicitly-assigned dword) is "sub_1000D980" -- i.e. this field
	// belongs immediately after AppActivate and nowhere else. Index 32 (the last
	// dword of the 0x84-byte copy, client-side 0x4826A0) is never assigned by
	// ref_gl.dll; its only engine reader is TE_FOG_BRUSH (CL_FogBrush). The port
	// fills that slot with FogBrush, below.
	//
	// Signature/semantics: decompile-confirmed for a1-a4 and a6-a13 from sub_1000D980's
	// own body (see ref_gl/gl_rmain.c's R_SpawnSprite for the full per-field writeup);
	// a5 is read as a parameter but never referenced anywhere in the decompiled body of
	// sub_1000D980 itself -- kept here for positional/ABI fidelity, value ignored by
	// this port's implementation, exactly as retail's own compiled code ignores it.
	// a9 is typed "int" by IDA's own signature for sub_1000D980 (never used
	// arithmetically inside that one function), but real call sites (e.g. retail's
	// blood-effect spawn, sub_409330 type==7) push raw IEEE-754 float bit patterns for
	// it, and the render/expire function that later reads this same field
	// (sub_1000DC30, Block[14]) treats it with "float" math (fabs()) -- so it is
	// almost certainly a float parameter IDA mistyped from this one function's
	// perspective alone. Kept as "float" here on that stronger cross-function
	// evidence, flagged inline as inferred, not IDA's own literal signature.
	void	(*SpawnSprite) (int type, int flags, vec3_t org, vec3_t dir, int unused_a5,
					float life, float begin_val, float end_val, float color, float radius,
					int p11, int p12, int p13);

	// KP-PORT: retail refexport dword 32 (client 0x4826A0), called by
	// CL_ParseTEnt for TE_FOG_BRUSH with its two positions but never filled
	// by retail ref_gl. The port implements it (ref_gl kp_fog.c R_FogBrush):
	// pos = fog colour * 255, pos2 = { density * 100000, inside, 0 };
	// inside 0 fades back to the map's fog.
	void	(*FogBrush) (vec3_t pos, vec3_t pos2);

	// PATCH (community patch v1.21p12, P:sub_1100FB0B / P:sub_1100FBA2): the 2D
	// projection for a virtual screen of w x h (HUD enlarging); the client
	// calls it again with the real size to restore
	void	(*SetOrtho2D) (int w, int h);
	// PATCH (P:sub_110074C4): a stretched pic modulated by a colour and alpha
	// (crosshaircolor / crosshairalpha)
	void	(*DrawStretchPicColor) (int x, int y, int w, int h, char *name, float *rgba);
	// PATCH (community patch v1.21p12, P:sub_1100AB8F writes the ref's vid
	// size): the window was resized in place, no restart
	void	(*SetVidSize) (int width, int height);
	// PATCH (community patch v1.21p12, P:sub_1100AAFE): drop every model
	// and image after a game directory change (instead of vid_restart)
	void	(*FlushAll) (void);
	// KP-PORT: retail refexport dword 12 (right after RenderFrame), a Kingpin
	// addition to Q2's table: QGL_Clear 0x10010BD0 = glClear(DEPTH_BUFFER_BIT).
	// Nothing in kingpin.exe calls it; kept for preservation.
	void	(*ClearDepth) (void);
} refexport_t;

//
// these are the functions imported by the refresh module
//
typedef struct
{
	void	(*Sys_Error) (int err_level, char *str, ...);

	void	(*Cmd_AddCommand) (char *name, void(*cmd)(void));
	void	(*Cmd_RemoveCommand) (char *name);
	int		(*Cmd_Argc) (void);
	char	*(*Cmd_Argv) (int i);
	void	(*Cmd_ExecuteText) (int exec_when, char *text);

	void	(*Con_Printf) (int print_level, char *str, ...);

	// files will be memory mapped read only
	// the returned buffer may be part of a larger pak file,
	// or a discrete file from anywhere in the quake search path
	// a -1 return means the file does not exist
	// NULL can be passed for buf to just determine existance
	int		(*FS_LoadFile) (char *name, void **buf);
	void	(*FS_FreeFile) (void *buf);

	// gamedir will be the current directory that generated
	// files should be stored to, ie: "f:\quake\id1"
	char	*(*FS_Gamedir) (void);

	cvar_t	*(*Cvar_Get) (char *name, char *value, int flags);
	cvar_t	*(*Cvar_Set)( char *name, char *value );
	void	 (*Cvar_SetValue)( char *name, float value );

	qboolean	(*Vid_GetModeInfo)( int *width, int *height, int mode );
	void		(*Vid_MenuInit)( void );
	void		(*Vid_NewWindow)( int width, int height );
	int			(*Com_ServerState)( void );	// retail's 17th slot (VID_LoadRefresh 0x44A540)
} refimport_t;


// this is the only function actually exported at the linker level
typedef	refexport_t	(*GetRefAPI_t) (refimport_t);

#endif // __REF_H
