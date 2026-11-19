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
// client.h -- primary header for client

//define	PARANOID			// speed sapping error checking

#include <math.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "ref.h"

#include "vid.h"
#include "screen.h"
#include "sound.h"
#include "input.h"
#include "keys.h"
#include "console.h"
#include "cdaudio.h"

//=============================================================================

typedef struct
{
	qboolean		valid;			// cleared if delta parsing was invalid
	int				serverframe;
	int				servertime;		// server time the message is valid for (in msec)
	int				deltaframe;
	byte			areabits[MAX_MAP_AREAS/8];		// portalarea visibility bits
	player_state_t	playerstate;
	int				num_entities;
	int				parse_entities;	// non-masked index into cl_parse_entities array
} frame_t;

typedef struct
{
	entity_state_t	baseline;		// delta from this if not from a previous frame
	entity_state_t	current;
	entity_state_t	prev;			// will always be valid, but might just be a copy of current

	int			serverframe;		// if not current, this ent isn't in the frame

	int			trailcount;			// for diminishing grenade trails
	vec3_t		lerp_origin;		// for trails (variable hz)

	int			fly_stoptime;

	// KP-PORT: CL_FlameEffects throttle state (retail centity_t +2568
	// last flame serverframe, +2572..2580 last flame origin)
	int			kp_flame_frame;
	vec3_t		kp_flame_origin;

	// KP-PORT (flamethrower stream/beam effect):
	// client-local flame-junction stream state, replacing retail
	// sub_403A70's per-entity node chain. Deliberately NOT stored in
	// entity_state_t's own flamejunc_head/flamejunc_head2 fields (genuine
	// SDK game/q_shared.h) even though cl_ents.c's pre-existing
	// RF2_FLAMETHROWER checks reference cent->current.flamejunc_head --
	// CL_DeltaEntity (cl_ents.c, `ent->current = *state;`) wholesale-
	// overwrites cent->current from a freshly network-decoded
	// entity_state_t on every entity update, which would silently
	// clobber/leak any pointer stashed there. A field on centity_t itself
	// (never touched by network decode) is the safe, pragmatic choice --
	// see cl_newfx.c's CL_FlameStreamEffects for the full writeup.
	flamejunc_t	*flame_junc_head;	// head of this entity's malloc'd junction-node chain (singly linked via flamejunc_t.next)
	qboolean	flame_broken;		// == retail's broken_flag: set once the stream stops being fed, so the next re-fire frees the old chain and starts clean
	int			flame_last_time;	// == retail's last_time: cl.time this entity's chain was last advanced

	// KP-PORT: target_flamethrower stream (CL_FlameShooterEffects, retail
	// sub_404A20: head in 0x1454DC0[number], times/broken in entity_state_t)
	flamejunc_t	*flameshoot_head;
	qboolean	flameshoot_broken;
	int			flameshoot_last, flameshoot_prev;
} centity_t;

#define MAX_CLIENTWEAPONMODELS		20		// PGM -- upped from 16 to fit the chainfist vwep

// Kingpin: model directional light definitions.
// Filled from CS_JUNIORS configstrings; entity_state.model_lighting carries
// 10-bit indexes into this table on the wire, resolved in CL_ParseDelta.
typedef struct
{
	vec3_t	light_vec;
	vec3_t	light_color;
	float	light_intensity;
	byte	light_style;
} model_dlight_t;

extern model_dlight_t cl_model_dlights[MAX_JUNIOR_STRINGS];

// Kingpin: light flares (CS_LIGHTFLARES configstrings)
// type comes from SDK q_shared.h: { char lightstyle, type; vec3_t pos; float size; }
extern lightflare_t cl_lightflares[MAX_LIGHTFLARES];
extern int cl_num_lightflares;

void CL_ParseConfigString_part0 (char *s, int i);
void CL_RegisterActorSkinsForModel (int modelindex);	// Kingpin
void CL_ResetActorSkinRegistrations (void);				// Kingpin
void CL_ParseLightflare (int num, char *s);
void CL_ParseItemDef (int num, char *s);
extern int cl_num_model_dlights;

typedef struct
{
	char	name[MAX_QPATH];
	char	cinfo[MAX_QPATH];
	struct image_s	*skin;
	struct image_s	*icon;
	char	iconname[MAX_QPATH];
	struct model_s	*model;
	struct model_s	*weaponmodel[MAX_CLIENTWEAPONMODELS];
} clientinfo_t;

extern char cl_weaponmodels[MAX_CLIENTWEAPONMODELS][MAX_QPATH];
extern int num_cl_weaponmodels;

#define	CMD_BACKUP		64	// allow a lot of command backups for very fast systems

//
// the client_state_t structure is wiped completely at every
// server map change
//
typedef struct
{
	int			timeoutcount;

	int			timedemo_frames;
	int			timedemo_start;

	qboolean	refresh_prepped;	// false if on new level or new ref dll
	qboolean	sound_prepped;		// ambient sounds can start
	qboolean	force_refdef;		// vid has changed, so we can't use a paused refdef

	int			parse_entities;		// index (not anded off) into cl_parse_entities[]

	usercmd_t	cmd;
	usercmd_t	cmds[CMD_BACKUP];	// each mesage will send several old cmds
	int			cmd_time[CMD_BACKUP];	// time sent, for calculating pings
	short		predicted_origins[CMD_BACKUP][3];	// for debug comparing against server

	float		predicted_step;				// for stair up smoothing
	unsigned	predicted_step_time;

	vec3_t		predicted_origin;	// generated by CL_PredictMovement
	vec3_t		predicted_angles;
	vec3_t		prediction_error;

	frame_t		frame;				// received from server
	int			surpressCount;		// number of messages rate supressed
	frame_t		frames[UPDATE_BACKUP];

	// the client maintains its own idea of view angles, which are
	// sent to the server each frame.  It is cleared to 0 upon entering each level.
	// the server sends a delta each frame which is added to the locally
	// tracked view angles to account for standing on rotating objects,
	// and teleport direction changes
	vec3_t		viewangles;

	int			time;			// this is the time value that the client
								// is rendering at.  always <= cls.realtime
	float		lerpfrac;		// between oldframe and frame

	refdef_t	refdef;

	vec3_t		v_forward, v_right, v_up;	// set when refdef.angles is set

	//
	// transient data from server
	//
	char		layout[1024];		// general 2D overlay
	int			inventory[MAX_ITEMS];

	//
	// non-gameserver infornamtion
	// FIXME: move this cinematic stuff into the cin_t structure
	FILE		*cinematic_file;
	int			cinematictime;		// cls.realtime for first cinematic frame
	int			cinematicframe;
	char		cinematicpalette[768];
	qboolean	cinematicpalette_active;

	//
	// server state information
	//
	qboolean	attractloop;		// running the attract loop, any key will menu
	int			servercount;	// server identification for prespawns
	char		gamedir[MAX_QPATH];
	int			playernum;

	char		configstrings[MAX_CONFIGSTRINGS][MAX_QPATH];

	//
	// locally derived information from server state
	//
	struct model_s	*model_draw[MAX_MODELS];
	struct cmodel_s	*model_clip[MAX_MODELS];

	struct sfx_s	*sound_precache[MAX_SOUNDS];
	struct image_s	*image_precache[MAX_IMAGES];

	clientinfo_t	clientinfo[MAX_CLIENTS];
	clientinfo_t	baseclientinfo;
} client_state_t;

extern	client_state_t	cl;

/*
==================================================================

the client_static_t structure is persistant through an arbitrary number
of server connections

==================================================================
*/

typedef enum {
	ca_uninitialized,
	ca_disconnected, 	// not talking to a server
	ca_connecting,		// sending request packets to the server
	ca_connected,		// netchan_t established, waiting for svc_serverdata
	ca_active			// game views should be displayed
} connstate_t;

typedef enum {
	dl_none,
	dl_model,
	dl_sound,
	dl_skin,
	dl_single
} dltype_t;		// download type

typedef enum {key_game, key_console, key_message, key_menu} keydest_t;

typedef struct
{
	connstate_t	state;
	keydest_t	key_dest;

	int			framecount;
	int			realtime;			// always increasing, no clamping, etc
	float		frametime;			// seconds since last frame

// screen rendering information
	float		disable_screen;		// showing loading plaque between levels
									// or changing rendering dlls
									// if time gets > 30 seconds ahead, break it
	int			disable_servercount;	// when we receive a frame and cl.servercount
									// > cls.disable_servercount, clear disable_screen

// connection information
	char		servername[MAX_OSPATH];	// name of server from original connect
	float		connect_time;		// for connection retransmits

	int			quakePort;			// a 16 bit value that allows quake servers
									// to work around address translating routers
	netchan_t	netchan;
	int			serverProtocol;		// in case we are doing some kind of version hack

	int			challenge;			// from the server to use for connecting

	FILE		*download;			// file transfer from server
	char		downloadtempname[MAX_OSPATH];
	char		downloadname[MAX_OSPATH];
	int			downloadnumber;
	dltype_t	downloadtype;
	int			downloadpercent;

// demo recording info must be here, so it isn't cleared on level change
	qboolean	demorecording;
	qboolean	demowaiting;	// don't record until a non-delta message is received
	FILE		*demofile;
} client_static_t;

extern client_static_t	cls;

//=============================================================================

//
// cvars
//
extern	cvar_t	*cl_stereo_separation;
extern	cvar_t	*cl_stereo;

extern	cvar_t	*cl_gun;
extern	cvar_t	*cl_add_blend;
extern	cvar_t	*cl_add_lights;
extern	cvar_t	*cl_add_particles;
extern	cvar_t	*cl_add_entities;
extern	cvar_t	*cl_predict;
extern	cvar_t	*cl_footsteps;
extern	cvar_t	*cl_noskins;
extern	cvar_t	*snd_gibsplash;		// cl_tent.c
extern	cvar_t	*cl_autoskins;

extern	cvar_t	*cl_upspeed;
extern	cvar_t	*cl_forwardspeed;
extern	cvar_t	*cl_sidespeed;

extern	cvar_t	*cl_yawspeed;
extern	cvar_t	*cl_pitchspeed;

extern	cvar_t	*cl_run;

extern	cvar_t	*cl_anglespeedkey;

extern	cvar_t	*cl_shownet;

// Kingpin: parental lock
extern	cvar_t	*cl_parental_lock;
extern	cvar_t	*cl_parental_override;
// Kingpin clientinfo record (260 bytes, retail CL_LoadClientinfo)
typedef struct
{
	char	name[64];					// @0
	struct image_s *icon;			// @64
	char	iconname[64];				// @68
	struct model_s	*part_models[3];	// @132 head, legs, body
	struct model_s	*extras[8];			// @144 extras.txt variants
	struct image_s	*part_skins[3];		// @164 head, legs, body skins
	struct model_s	*gun_models[16];	// @196 weapon/gun models
} kp_clientinfo_t;

extern kp_clientinfo_t kp_clientinfos[MAX_CLIENTS];
extern kp_clientinfo_t kp_base_clientinfo;

void KP_LoadClientinfo (kp_clientinfo_t *ci, char *s);

// Kingpin HUD (kp_hud.c / kp_hud_helpers.c)
extern	cvar_t	*scr_hud;
void	Kingpin_SCR_ExecuteLayoutString (char *s, qboolean hudmode);
void	SCR_DrawStringOverload (int x, int y, char *text, float *clr);
void	SCR_DrawCrosshairName (void);
trace_t	CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);
void	DrawHUDString (char *string, int x, int y, int centerwidth, int _or);
extern	cvar_t	*cl_showmiss;
extern	cvar_t	*cl_showclamp;

extern	cvar_t	*lookspring;
extern	cvar_t	*lookstrafe;
extern	cvar_t	*sensitivity;

extern	cvar_t	*m_pitch;
extern	cvar_t	*m_yaw;
extern	cvar_t	*m_forward;
extern	cvar_t	*m_side;

extern	cvar_t	*freelook;

extern	cvar_t	*cl_lightlevel;	// FIXME HACK

// KP-PORT: re.SpawnSprite's p11/p12/p13 are declared int
// for ABI fidelity with retail's own signature, but every real retail call site
// pushes a FLOAT BIT PATTERN through them -- they are the per-axis END sizes the
// renderer lerps towards (see ref_gl/gl_rmain.c's GL_DrawRenderSprites). Use
// this to pass a float value without converting it.
static __inline int KP_SpriteParam (float f) { return *(int *)&f; }

extern	cvar_t	*cl_paused;
extern	qboolean	m_backdrop_up;	// menu.c (retail dword_69C3A4)
extern	qboolean	cl_paused_at_load;	// KP-PORT: see cl_loadpaused
extern	cvar_t	*cl_timedemo;

extern	cvar_t	*cl_vwep;
extern	cvar_t	*r_brightteam;
extern	cvar_t	*cl_gunalpha;
extern	cvar_t	*cl_dirlighting;
extern	cvar_t	*r_testshell;
extern	cvar_t	*cl_rainfx;
extern	int		kp_self_dirlit;

typedef struct
{
	int		key;				// so entities can reuse same entry
	vec3_t	color;
	vec3_t	origin;
	float	radius;
	float	die;				// stop lighting after this time
	float	decay;				// drop this each second
	float	minlight;			// don't add when contributing less
} cdlight_t;

extern	centity_t	cl_entities[MAX_EDICTS];
extern	cdlight_t	cl_dlights[MAX_DLIGHTS];

// the cl_parse_entities must be large enough to hold UPDATE_BACKUP frames of
// entities, so that when a delta compressed message arives from the server
// it can be un-deltad from the original 
#define	MAX_PARSE_ENTITIES	2048	// PATCH (community patch v1.21p12): was 1024 ("too old" threshold follows)
extern	entity_state_t	cl_parse_entities[MAX_PARSE_ENTITIES];

//=============================================================================

extern	netadr_t	net_from;
extern	sizebuf_t	net_message;

void DrawString (int x, int y, char *s);
void DrawAltString (int x, int y, char *s);	// toggle high bit
qboolean	CL_CheckOrDownloadFile (char *filename);

void CL_AddNetgraph (void);

//ROGUE
typedef struct cl_sustain
{
	int			id;
	int			type;
	int			endtime;
	int			nextthink;
	int			thinkinterval;
	vec3_t		org;
	vec3_t		dir;
	int			color;
	int			count;
	int			magnitude;
	void		(*think)(struct cl_sustain *self);
} cl_sustain_t;

#define MAX_SUSTAINS		32
void CL_ParticleSteamEffect2(cl_sustain_t *self);

void CL_TeleporterParticles (entity_state_t *ent);
void CL_ParticleEffect (vec3_t org, vec3_t dir, int color, int count);
void CL_ParticleEffect2 (vec3_t org, vec3_t dir, int color, int count);

// RAFAEL
void CL_ParticleEffect3 (vec3_t org, vec3_t dir, int color, int count);
void CL_BlasterParticles (vec3_t org, vec3_t dir);
void CL_BFGExplosionParticles (vec3_t org);
void CL_ExplosionParticles (vec3_t org);
void CL_KPExplosion (vec3_t org, int type, int frames, float light, float r, float g, float b,
					 float start, int burnframe, float burnradius, float burnintensity);	// KP-PORT: cl_tent.c
#define	KP_EX_MISC	2	// explosion_t types used by CL_KPExplosion (cl_tent.c exptype_t)
#define	KP_EX_FLASH	3
#define	KP_EX_POLY	5


//=================================================

// ========
// PGM
typedef struct particle_s
{
	struct particle_s	*next;

	float		time;

	vec3_t		org;
	vec3_t		vel;
	vec3_t		accel;
	float		color;
	float		colorvel;
	float		alpha;
	float		alphavel;
	// KP-PORT: retail's cparticle_t is 68 bytes, not Q2's 60 --
	// two trailing fields, confirmed by CL_AddParticles (0x40B080) / CL_ClearParticles
	// (0x408100) / sub_409330 / sub_4085A0 raw offsets:
	//   +60 int  type   -- render type handed to ref_gl (0 = plain dot, 1..49 =
	//                      textured sprite quad via kp_sprites[type], 50..52 =
	//                      dot with a hard-coded colour ramp). Reset to 0 whenever
	//                      a particle is freed, so every spawner that never sets
	//                      it keeps producing plain dots.
	//   +64 float delay -- types >= 50 only: seconds to hold the particle
	//                      invisible before its clock starts.
	int			type;
	float		delay;
} cparticle_t;

// KP-PORT: retail's 144-byte spark/ember emitter slot
// (256-slot pool at kingpin.exe 0x145EE80). See client/kp_sparks.c for the
// full layout, provenance and behaviour.
typedef struct kp_sparkemitter_s
{
	int		active;			// [0]
	int		spawntime;		// [1] cl.time (ms)
	float	age;			// [2]
	float	life;			// [3]
	float	alpha_start;	// [4]
	float	alpha_end;		// [5]
	vec3_t	vel;			// [6..8]
	vec3_t	dir;			// [9..11]
	vec3_t	pos;			// [12..14]
	float	partlife;		// [15]
	float	swirl_radius;	// [16]
	float	swirl_growth;	// [17]
	float	swirl_phase;	// [18]
	float	swirl_speed;	// [19]
	vec3_t	swirl_a;		// [20..22]
	vec3_t	swirl_b;		// [23..25]
	float	gravity;		// [26]
	int		kind;			// [27] 50 = spark trail, 52 = flame-sprite trail
	float	scale;			// [28]
	float	bounce;			// [29]
	int		swirl_flags;	// [30]
	float	light;			// [31]
	float	flamemod;		// [32]
	vec3_t	oldpos;			// [33..35]
} kp_sparkemitter_t;

void CL_ClearSparkEmitters (void);
void CL_UpdateSparkEmitters (void);
kp_sparkemitter_t *CL_SparkEmitterAdd (vec3_t org, vec3_t vel, float life, float partlife);
void CL_GunshotSparks (vec3_t org, vec3_t dir);
void CL_SplashSparks (vec3_t org, vec3_t dir, int count, qboolean silent);
void CL_TypedParticles (vec3_t org, vec3_t dir, int type, int count);


#define	PARTICLE_GRAVITY	40
#define BLASTER_PARTICLE_COLOR		0xe0
// PMM
#define INSTANT_PARTICLE	-10000.0
// PGM
// ========

void CL_ClearEffects (void);
void CL_ClearTEnts (void);
void CL_BlasterTrail (vec3_t start, vec3_t end);
void CL_QuadTrail (vec3_t start, vec3_t end);
void CL_RailTrail (vec3_t start, vec3_t end, vec3_t dir);	// Kingpin: takes dir
void CL_RailTrail_Q2 (vec3_t start, vec3_t end);			// original Q2 implementation

// Kingpin TE effect entry points (approximations live in kp_stubs.c until
// the cl_fx/cl_newfx fidelity passes)
void CL_BloodEffect (vec3_t org, vec3_t dir, int count);
void CL_GunshotEffect (vec3_t org, vec3_t dir, int type);
void CL_ShotgunEffect (vec3_t org, vec3_t dir);
void CL_SplashEffect (vec3_t org, vec3_t dir, int count, int color);
void CL_SparksEffect (vec3_t org, vec3_t dir, int count, int color);
void CL_ScreenSparks (vec3_t org, vec3_t dir, qboolean screen);
void CL_MetalSparks (vec3_t org, vec3_t dir);
void CL_Explosion (vec3_t org, vec3_t dir, int count, int scale, int type);
void CL_GrenadeExplosion (vec3_t org);
void CL_ConcussionExplosion (vec3_t org, vec3_t dir, int count, int type);
void CL_KPRocketTrail (vec3_t oldorg, vec3_t neworg);
void CL_ExplosionDebris (vec3_t org, vec3_t dir, int count, float speed, float life, float partlife, float gravity, float flamemod);
void CL_SfxSteam (vec3_t org, vec3_t dir, int len, int puffs, int startsize, int endsize, int alphabyte);
void CL_SfxSmoke2 (vec3_t org, vec3_t velocity, int size, int life, int zrange, int alphabyte);
// KP-PORT (weather droplet wiring): real retail wire format
// decompiled from CL_ParseTEnt's TE_SNOW/TE_RAIN cases (kingpin.exe @
// 0x417F10, decomp/engine/client__cl_tent.c/00417F10_CL_ParseTEnt.c, cases 37/38) --
// each message carries org + count + width_x + width_y + zstep, not just org. This
// port's cl_tent.c was already reading (and discarding) the right NUMBER of shorts;
// they are passed on as real parameters.
void CL_SnowArea (vec3_t org, int count, int width_x, int width_y, int zstep);
void CL_RainArea (vec3_t org, int count, int width_x, int width_y, int zstep, int firetype);
void CL_ClearDropletEmitters (void);
void CL_TestRain_f (void);			// KP-PORT test aid, see kp_stubs.c	// KP-PORT: level-load reset, see kp_stubs.c
void CL_AddDropletEmitters (void);		// KP-PORT: per-frame physics walker, see kp_stubs.c

// KP-PORT: retail's decompiled V_AddDroplet
// (kingpin.exe @ 0x41B450) caps r_numdroplets at literal 6000 -- see
// unidentified/0041B450_V_AddDroplet.c ("if (r_numdroplets < 6000)").
#define MAX_DROPLETS	6000

extern int				r_numdroplets;
extern kp_droplet_t		r_droplets[MAX_DROPLETS];
void CL_SurfaceSpriteEntity (int type, int width, int height, vec3_t org, vec3_t angles);
void CL_ArtBurn (vec3_t org, float radius, float intensity, float r, float g, float b);
void CL_FogBrush (vec3_t org, vec3_t org2);
void CL_BurnToACrisp (vec3_t org);
void CL_BloodPool (vec3_t org, vec3_t dir);
void CL_BubbleTrail (vec3_t start, vec3_t end);
void CL_FlagTrail (vec3_t start, vec3_t end, float color);

// RAFAEL
void CL_IonripperTrail (vec3_t start, vec3_t end);

// ========
// PGM
void CL_BlasterParticles2 (vec3_t org, vec3_t dir, unsigned int color);
void CL_BlasterTrail2 (vec3_t start, vec3_t end);
void CL_DebugTrail (vec3_t start, vec3_t end);
void CL_SmokeTrail (vec3_t start, vec3_t end, int colorStart, int colorRun, int spacing);
void CL_Flashlight (int ent, vec3_t pos);
void CL_ForceWall (vec3_t start, vec3_t end, int color);
void CL_FlameEffects (centity_t *ent, vec3_t origin);
void CL_FlameStreamEffects (centity_t *cent, vec3_t origin, vec3_t angles, int renderfx2, qboolean islocal);	// KP-PORT: retail sub_403A70 port, see cl_newfx.c
void CL_FlameShooterEffects (entity_t *ent, entity_state_t *s1, vec3_t origin);	// KP-PORT: retail sub_404A20, see cl_newfx.c
void CL_ClearFlameJunctions (void);	// KP-PORT: level-load/full-clear chain free, see cl_newfx.c
void CL_GenericParticleEffect (vec3_t org, vec3_t dir, int color, int count, int numcolors, int dirspread, float alphavel);
void CL_BubbleTrail2 (vec3_t start, vec3_t end, int dist);
void CL_Heatbeam (vec3_t start, vec3_t end);
void CL_ParticleSteamEffect (vec3_t org, vec3_t dir, int color, int count, int magnitude);
void CL_TrackerTrail (vec3_t start, vec3_t end, int particleColor);
void CL_Tracker_Explode(vec3_t origin);
void CL_TagTrail (vec3_t start, vec3_t end, float color);
void CL_ColorFlash (vec3_t pos, int ent, int intensity, float r, float g, float b);
void CL_Tracker_Shell(vec3_t origin);
void CL_MonsterPlasma_Shell(vec3_t origin);
void CL_ColorExplosionParticles (vec3_t org, int color, int run);
void CL_ParticleSmokeEffect (vec3_t org, vec3_t dir, int color, int count, int magnitude);
void CL_Widowbeamout (cl_sustain_t *self);
void CL_Nukeblast (cl_sustain_t *self);
void CL_WidowSplash (vec3_t org);
// PGM
// ========

int CL_ParseEntityBits (unsigned *bits);
void CL_ParseDelta (entity_state_t *from, entity_state_t *to, int number, int bits);
void CL_ParseFrame (void);

void CL_ParseTEnt (void);
void CL_ParseConfigString (void);
void CL_ParseMuzzleFlash (void);
void CL_ParseMuzzleFlash2 (void);
void SmokeAndFlash(vec3_t origin);

void CL_SetLightstyle (int i);

void CL_RunParticles (void);
void CL_RunDLights (void);
void CL_RunLightStyles (void);

void CL_AddEntities (void);
void CL_AddDLights (void);
void CL_AddTEnts (void);
void CL_AddLightStyles (void);

//=================================================

void CL_PrepRefresh (void);
void CL_RegisterSounds (void);

void CL_Quit_f (void);

void IN_Accumulate (void);

void CL_ParseLayout (void);


//
// cl_main
//
extern	refexport_t	re;		// interface to refresh .dll

void CL_Init (void);
void CL_WriteConfiguration (void);
// PATCH (community patch v1.21p12): kpded2 protocol state (see cl_main.c)
extern int		cl_framemsec;		// server frame interval, 100 = 10 Hz
extern int		cl_serverfps;		// the server's frame rate ("\177p fps")
extern qboolean cl_noconfigwrite;	// PATCH (community patch v1.21p12)

void CL_FixUpGender(void);
void CL_Disconnect (void);
void CL_Disconnect_f (void);
void CL_GetChallengePacket (void);
void CL_PingServers_f (void);
void CL_Snd_Restart_f (void);
void CL_RequestNextDownload (void);

//
// cl_input
//
#ifndef KBUTTON_T_DEFINED
#define KBUTTON_T_DEFINED
typedef struct
{
	int			down[2];		// key nums holding it down
	unsigned	downtime;		// msec timestamp
	unsigned	msec;			// msec down this frame
	int			state;
} kbutton_t;
#endif


extern	kbutton_t	in_mlook, in_klook;
extern 	kbutton_t 	in_strafe;
extern 	kbutton_t 	in_speed;

void CL_InitInput (void);
void CL_SendCmd (void);
void CL_SendMove (usercmd_t *cmd);

void CL_ClearState (void);

void CL_ReadPackets (void);

int  CL_ReadFromServer (void);
void CL_WriteToServer (usercmd_t *cmd);
void CL_BaseMove (usercmd_t *cmd);

void IN_CenterView (void);

float CL_KeyState (kbutton_t *key);
char *Key_KeynumToString (int keynum);

//
// cl_demo.c
//
void CL_WriteDemoMessage (void);
void CL_Stop_f (void);
void CL_Record_f (void);

//
// cl_parse.c
//
extern	char *svc_strings[256];

void CL_ParseServerMessage (void);
void CL_LoadClientinfo (clientinfo_t *ci, char *s);
void SHOWNET(char *s);
void CL_ParseClientinfo (int player);
void CL_Download_f (void);

//
// cl_view.c
//
extern	int			gun_frame;
extern	struct model_s	*gun_model;

void V_Init (void);
void V_RenderView( float stereo_separation );
float CalcFov (float fov_x, float width, float height);	// KP-PORT: was implicitly int in kp_hud_helpers.c (float return lost)
void V_AddEntity (entity_t *ent);
void V_AddParticle (vec3_t org, int color, float alpha);
void V_AddParticleEx (vec3_t org, int color, float alpha, int type, int time);
void V_AddLight (vec3_t org, float intensity, float r, float g, float b);
#define MAX_BURNS	32			// KP-PORT: retail r_numexplosions cap
void V_AddBurn (vec3_t org, float radius, float intensity, float r, float g, float b);
void CL_QueueBurn (vec3_t org, float radius, float intensity, float r, float g, float b, int delay);
void CL_AddBurns (void);
void V_AddLightStyle (int style, float r, float g, float b);

//
// cl_tent.c
//
void CL_RegisterTEntSounds (void);
void CL_RegisterTEntModels (void);
void CL_SmokeAndFlash(vec3_t origin);


//
// cl_pred.c
//
void CL_InitPrediction (void);
void CL_PredictMove (void);
void CL_CheckPredictionError (void);

//
// cl_fx.c
//
cdlight_t *CL_AllocDlight (int key);
void CL_ExplosionParticles (vec3_t org);
void CL_LogoutEffect (vec3_t org, int type);
void CL_ParseMuzzleFlash3 (void);
void CL_BigTeleportParticles (vec3_t org);
void CL_RocketTrail (vec3_t start, vec3_t end, centity_t *old);
void CL_DiminishingTrail (vec3_t start, vec3_t end, centity_t *old, int flags);
void CL_FlyEffect (centity_t *ent, vec3_t origin);
void CL_BfgParticles (entity_t *ent);
void CL_AddParticles (void);
void CL_EntityEvent (entity_state_t *ent);
// RAFAEL
void CL_TrapParticles (entity_t *ent);

//
// menus
//
void M_Init (void);
void M_Keydown (int key);
void M_Draw (void);
void M_Menu_Main_f (void);
// KP-PORT (menu submenus + splash screen): shared
// submenu backdrop helper (see client/menu.c) -- draws the same darkened
// main-menu background M_Main_Draw uses, reused by every M_Banner() caller
// AND win32/vid_menu.c's VID_MenuDraw (which draws its own banner inline,
// not through M_Banner), so it needs an external declaration here.
void M_Banner_Background (void);
// KP-PORT (menu dimming/position + splash fade
// fix): real retail submenu positioning (kingpin.exe sub_43A870 @
// 0x43A870, recon/dump_43a7b0.txt) -- NOT stock Q2's Menu_Center. Sets
// BOTH menu->x and menu->y using two per-menu constants retail's real
// menuframework_s carries beyond stock Q2's (offsets +0x11C/+0x120,
// confirmed via disasm + independent re_DrawFill/dword_482684 struct-
// offset cross-check). This port keeps menuframework_s unmodified and
// passes the two constants in as arguments instead. See client/menu.c
// for the implementation and per-menu constant table. Declared here
// (not static) since win32/vid_menu.c's VID_MenuInit needs it too.
struct _tag_menuframework;	// KP-PORT: C4115, declare the tag at file scope
void KP_Menu_PositionSubmenu( struct _tag_menuframework *menu, int x_offset, int y_offset );	// KP-PORT: forward-declared struct tag since qmenu.h (which defines menuframework_s) isn't included here
void M_ForceMenuOff (void);
void M_AddToServerList (netadr_t adr, char *info);
void M_PingReset (void);			// PATCH (community patch v1.21p12)
void M_PingAddress (netadr_t adr, char *msg);

//
// cl_inv.c
//
void CL_ParseInventory (void);
void CL_KeyInventory (int key);
void CL_DrawInventory (void);

//
// cl_pred.c
//
void CL_PredictMovement (void);

#if id386
void x86_TimerStart( void );
void x86_TimerStop( void );
void x86_TimerInit( unsigned long smallest, unsigned longest );
unsigned long *x86_TimerGetHistogram( void );
#endif
