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
// cl_tent.c -- client side temporary entities

#include "client.h"

typedef enum
{
	ex_free, ex_explosion, ex_misc, ex_flash, ex_mflash, ex_poly, ex_poly2,
	ex_gib		// KP-PORT: retail explosion type 7, TE_GIBS chunks
} exptype_t;

typedef struct
{
	exptype_t	type;
	entity_t	ent;

	int			frames;
	float		light;
	vec3_t		lightcolor;
	float		start;
	int			baseframe;
	// KP-PORT: retail explosion_t (308 bytes) carries these past
	// baseframe; only the ex_gib physics uses them.
	vec3_t		velocity;	// retail +268
	vec3_t		avelocity;	// retail +280
	// KP-PORT: retail +292/+296/+300 -- scorch mark laid by
	// CL_AddExplosions when the explosion reaches frame `burnframe`
	// (V_AddBurn(origin, burnradius, -burnintensity, 1, 1, 1)), then -1.
	int			burnframe;
	float		burnradius;
	float		burnintensity;
	int			lasttime;	// retail +304: cl.time of the previous update
} explosion_t;

// KP-PORT: retail dword_D63600[5] / dword_D67B70
static struct model_s	*cl_mod_kpgibs[5];
static struct sfx_s		*cl_sfx_jibs;
static float			cl_gib_lastsound;	// retail flt_45D3FC
cvar_t					*snd_gibsplash;	// registered in CL_InitLocal
trace_t CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);



#define	MAX_EXPLOSIONS	48	// KP-PORT: retail 48 (memset 0x39C0 = 48 x 308)
explosion_t	cl_explosions[MAX_EXPLOSIONS];


#define	MAX_BEAMS	32
typedef struct
{
	int		entity;
	int		dest_entity;
	struct model_s	*model;
	int		endtime;
	vec3_t	offset;
	vec3_t	start, end;
} beam_t;
beam_t		cl_beams[MAX_BEAMS];
//PMM - added this for player-linked beams.  Currently only used by the plasma beam
beam_t		cl_playerbeams[MAX_BEAMS];


#define	MAX_LASERS	32
typedef struct
{
	entity_t	ent;
	int			endtime;
} laser_t;
laser_t		cl_lasers[MAX_LASERS];

//ROGUE
cl_sustain_t	cl_sustains[MAX_SUSTAINS];
//ROGUE

//PGM
extern void CL_TeleportParticles (vec3_t org);
//PGM

void CL_BlasterParticles (vec3_t org, vec3_t dir);
void CL_ExplosionParticles (vec3_t org);
void CL_BFGExplosionParticles (vec3_t org);
// RAFAEL
void CL_BlueBlasterParticles (vec3_t org, vec3_t dir);

struct sfx_s	*cl_sfx_ric1;
struct sfx_s	*cl_sfx_ric2;
struct sfx_s	*cl_sfx_ric3;
struct sfx_s	*cl_sfx_lashit;
struct sfx_s	*cl_sfx_spark5;
struct sfx_s	*cl_sfx_spark6;
struct sfx_s	*cl_sfx_spark7;
struct sfx_s	*cl_sfx_arc;		// KP-PORT: retail dword_D6764C, TE_SPLASH sparks
struct sfx_s	*cl_sfx_railg;
struct sfx_s	*cl_sfx_rockexp;
struct sfx_s	*cl_sfx_grenexp;
struct sfx_s	*cl_sfx_watrexp;
// RAFAEL
struct sfx_s	*cl_sfx_plasexp;
// KP-PORT (footstep surface-awareness): retail's
// real 9-surface footstep/land sound table, decompile-confirmed verbatim
// (decomp/engine/client__cl_tent.c/00417920_CL_RegisterTEntSounds.c) --
// index order 0-8 matches, 1:1, the surface ordinal the SERVER already
// computes and sends per step: qcommon/pmove.c's PM_CatagorizePosition sets
// pm->footsteptype from trace.surface->flags in exactly this order
// (default/SURF_CONCRETE, SURF_FABRIC, SURF_GRAVEL, SURF_METAL, SURF_METAL_L,
// SURF_SNOW, SURF_TILE, SURF_WOOD, SURF_WATER -- q_shared.h has no dedicated
// SURF_TIN/SURF_MARBLE flag, so SNOW/TILE are reused as stand-in bits for
// slots 5/6, "step tin"/"step marble", matching the decompile's literal
// string order, not the SURF_ flag's own name), kpgame/P_client.c's
// ClientThink copies pm.footsteptype onto ent->footsteptype, kpgame/
// G_CAST.C sets it directly for NPCs, and the server encodes it as
// ent->s.event = EV_FOOTSTEP0/EV_FALLSHORT0 + footsteptype. This port
// already threads a correct surface ordinal end-to-end over the network --
// the client (cl_fx.c's CL_EntityEvent) just never consumed it, see there.
#define KP_NUM_FOOTSTEP_SURFACES 9
static const char *kp_footstep_surface_names[KP_NUM_FOOTSTEP_SURFACES] =
{
	"step pavement", "step rug", "step gravel", "step metal heavy",
	"step metal light", "step tin", "step marble", "step wood", "step water"
};
struct sfx_s	*cl_sfx_footsteps[KP_NUM_FOOTSTEP_SURFACES][4]; // [surface][step1..4]
struct sfx_s	*cl_sfx_landsound[KP_NUM_FOOTSTEP_SURFACES];    // [surface] land1.wav

struct model_s	*cl_mod_explode;
struct model_s	*cl_mod_smoke;
struct model_s	*cl_mod_flash;
struct model_s	*cl_mod_parasite_segment;
struct model_s	*cl_mod_grapple_cable;
struct model_s	*cl_mod_parasite_tip;
struct model_s	*cl_mod_explo4;
struct model_s	*cl_mod_bfg_explo;
struct model_s	*cl_mod_powerscreen;
// RAFAEL
struct model_s	*cl_mod_plasmaexplo;

//ROGUE
struct sfx_s	*cl_sfx_lightning;
struct sfx_s	*cl_sfx_disrexp;
struct model_s	*cl_mod_lightning;
struct model_s	*cl_mod_heatbeam;
struct model_s	*cl_mod_monster_heatbeam;
struct model_s	*cl_mod_explo4_big;

//ROGUE
/*
=================
CL_RegisterTEntSounds
=================
*/
void CL_RegisterTEntSounds (void)
{
	int		i;
	char	name[MAX_QPATH];

	// PMM - version stuff
//	Com_Printf ("%s\n", ROGUE_VERSION_STRING);
	// PMM
	// KP-PORT: fixed wrong
	// stock-Q2 paths (was "world/ric*.wav", real retail registers "weapons/ric*.wav",
	// decomp/engine/client__cl_tent.c/00417920_CL_RegisterTEntSounds.c) -- these
	// are now actually consumed by CL_GunshotEffect's ricochet-sound roll.
	cl_sfx_ric1 = S_RegisterSound ("weapons/ric1.wav");
	cl_sfx_ric2 = S_RegisterSound ("weapons/ric2.wav");
	cl_sfx_ric3 = S_RegisterSound ("weapons/ric3.wav");
	cl_sfx_arc = S_RegisterSound ("world/arc.wav");	// KP-PORT: CL_RegisterTEntSounds 0x417920
	// KP-PORT: the Q2 lashit/spark5-7/railgf1a registrations were
	// dropped -- retail doesn't register them, the files don't exist in
	// Kingpin, and nothing plays them (they only logged "Couldn't load").

	// Kingpin: retail CL_RegisterTEntSounds (kingpin.exe @ 0x417920) does NOT
	// register rocket/grenade/underwater-explosion, tesla, or disruptor
	// sounds at all -- those are Xatrix/Q2 mission-pack weapons Kingpin
	// never shipped (no railgun/hyperblaster/tesla-mine/disruptor). It
	// instead reuses generic "world/explosion1.wav"/"world/explosion2.wav"
	// for every explosion type. The cl_sfx_rockexp/grenexp/watrexp/
	// lightning/disrexp precache calls below were stock Q2 leftovers that
	// requested files that don't exist in Kingpin's asset tree (confirmed:
	// absent from Pak0.pak and every loose sound/ subfolder) -- removed to
	// stop the "Couldn't load ..." log spam. None of these four globals are
	// referenced anywhere else in the client (verified via grep), so this
	// is precache-only and has no gameplay effect either way.
	//
	// KP-PORT (footstep surface-awareness): real
	// per-surface footstep/land registration, ported verbatim from the
	// retail decompile (decomp/engine/client__cl_tent.c/00417920_
	// CL_RegisterTEntSounds.c -- literal string table "step pavement",
	// "step rug", "step gravel", "step metal heavy", "step metal light",
	// "step tin", "step marble", "step wood", "step water", plus
	// Com_sprintf("actors/player/%s/land1.wav"/"actors/player/%s/step%i.wav").
	// This replaces the wrong flat "player/land1.wav"/"player/step%i.wav"
	// stock-Q2-shaped paths with the real per-surface ones, and switches
	// cl_sfx_footsteps from a flat 4-slot array to [surface][step] so
	// CL_EntityEvent (cl_fx.c) can index it by the surface ordinal the
	// server already computes and sends (see cl_fx.c for the full
	// citation of that already-existing, previously-unconsumed pipeline).
	S_RegisterSound ("actors/player/male/fall2.wav");
	S_RegisterSound ("actors/player/male/fall1.wav");
	cl_sfx_jibs = S_RegisterSound ("actors/player/bodyfalls/jibs.wav");

	for (i = 0; i < KP_NUM_FOOTSTEP_SURFACES; i++)
	{
		int j;
		Com_sprintf (name, sizeof(name), "actors/player/%s/land1.wav", kp_footstep_surface_names[i]);
		cl_sfx_landsound[i] = S_RegisterSound (name);
		for (j = 0; j < 4; j++)
		{
			Com_sprintf (name, sizeof(name), "actors/player/%s/step%i.wav", kp_footstep_surface_names[i], j + 1);
			cl_sfx_footsteps[i][j] = S_RegisterSound (name);
		}
	}
	// version stuff
//	sprintf (name, "weapons/sound%d.wav", ROGUE_VERSION_ID);
//	if (name[0] == 'w')
//		name[0] = 'W';
//PGM
}	

/*
=================
CL_RegisterTEntModels
=================
*/
void CL_RegisterTEntModels (void)
{
	// KP-PORT: retail CL_RegisterTEntModels (0x417A90) registers
	// only the five gib chunks. The stock Q2 explode/smoke/flash/parasite/
	// grapple/r_explode/bfg/powerscreen/lightning/beam models, the Q2 view
	// weapons and gibs, and the w_machinegun/a_bullets/i_health/a_grenades
	// pics don't exist in Kingpin -- RegisterModel already returned NULL for
	// every one of them, so the cl_mod_* globals stay NULL exactly as before;
	// the calls only produced "can't find" lines on each level load.
	// KP-PORT: retail CL_RegisterTEntModels (0x417A90) registers
	// exactly these five gib chunks, used by TE_GIBS.
	{
		int		g;
		char	gname[MAX_QPATH];

		for (g = 0; g < 5; g++)
		{
			Com_sprintf (gname, sizeof(gname), "models/props/gibs/gib%i.mdx", g + 1);
			cl_mod_kpgibs[g] = re.RegisterModel (gname);
		}
	}

}	

/*
=================
CL_ClearTEnts
=================
*/
void CL_ClearTEnts (void)
{
	memset (cl_beams, 0, sizeof(cl_beams));
	memset (cl_explosions, 0, sizeof(cl_explosions));
	memset (cl_lasers, 0, sizeof(cl_lasers));

//ROGUE
	memset (cl_playerbeams, 0, sizeof(cl_playerbeams));
	memset (cl_sustains, 0, sizeof(cl_sustains));
//ROGUE
}

/*
=================
CL_AllocExplosion
=================
*/
explosion_t *CL_AllocExplosion (void)
{
	int		i;
	int		time;
	int		index;
	
	for (i=0 ; i<MAX_EXPLOSIONS ; i++)
	{
		if (cl_explosions[i].type == ex_free)
		{
			memset (&cl_explosions[i], 0, sizeof (cl_explosions[i]));
			return &cl_explosions[i];
		}
	}
// find the oldest explosion
	time = cl.time;
	index = 0;

	for (i=0 ; i<MAX_EXPLOSIONS ; i++)
		if (cl_explosions[i].start < time)
		{
			time = cl_explosions[i].start;
			index = i;
		}
	memset (&cl_explosions[index], 0, sizeof (cl_explosions[index]));
	cl_explosions[index].burnframe = -1;	// retail CL_AllocExplosion 0x417B50
	return &cl_explosions[index];
}

/*
=================
CL_KPExplosion

KP-PORT: a model-less, lit explosion_t as retail
CL_ParseTEnt allocates for TE 3/6/7/8/9/19/20/22/27/30/45/46/47/56 (every
explosion model global retail references there is NULL, so only the light
and the optional scorch remain). CL_AddExplosions lights it with
light * (1 - elapsed/frames) and lays the scorch at `burnframe`.
=================
*/
void CL_KPExplosion (vec3_t org, int type, int frames, float light, float r, float g, float b,
					 float start, int burnframe, float burnradius, float burnintensity)
{
	explosion_t	*ex;

	ex = CL_AllocExplosion ();
	VectorCopy (org, ex->ent.origin);
	ex->type = type;
	ex->frames = frames;
	ex->light = light;
	ex->lightcolor[0] = r;
	ex->lightcolor[1] = g;
	ex->lightcolor[2] = b;
	ex->start = start;
	ex->burnframe = burnframe;
	ex->burnradius = burnradius;
	ex->burnintensity = burnintensity;
}

/*
=================
CL_SmokeAndFlash
=================
*/
void CL_SmokeAndFlash(vec3_t origin)
{
	explosion_t	*ex;

	ex = CL_AllocExplosion ();
	VectorCopy (origin, ex->ent.origin);
	ex->type = ex_misc;
	ex->frames = 4;
	ex->ent.flags = RF_TRANSLUCENT;
	ex->start = cl.frame.servertime - 100;
	ex->ent.model = cl_mod_smoke;

	ex = CL_AllocExplosion ();
	VectorCopy (origin, ex->ent.origin);
	ex->type = ex_flash;
	ex->ent.flags = RF_FULLBRIGHT;
	ex->frames = 2;
	ex->start = cl.frame.servertime - 100;
	ex->ent.model = cl_mod_flash;
}

/*
=================
CL_ParseParticles
=================
*/
void CL_ParseParticles (void)
{
	int		color, count;
	vec3_t	pos, dir;

	MSG_ReadPos (&net_message, pos);
	MSG_ReadDir (&net_message, dir);

	color = MSG_ReadByte (&net_message);

	count = MSG_ReadByte (&net_message);

	CL_ParticleEffect (pos, dir, color, count);
}

/*
=================
CL_ParseBeam
=================
*/
int CL_ParseBeam (struct model_s *model)
{
	int		ent;
	vec3_t	start, end;
	beam_t	*b;
	int		i;
	
	ent = MSG_ReadShort (&net_message);
	
	MSG_ReadPos (&net_message, start);
	MSG_ReadPos (&net_message, end);

// override any beam with the same entity
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
		if (b->entity == ent)
		{
			b->entity = ent;
			b->model = model;
			b->endtime = cl.time + 200;
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorClear (b->offset);
			return ent;
		}

// find a free beam
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time)
		{
			b->entity = ent;
			b->model = model;
			b->endtime = cl.time + 200;
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorClear (b->offset);
			return ent;
		}
	}
	Com_Printf ("beam list overflow!\n");	
	return ent;
}

/*
=================
CL_ParseBeam2
=================
*/
int CL_ParseBeam2 (struct model_s *model)
{
	int		ent;
	vec3_t	start, end, offset;
	beam_t	*b;
	int		i;
	
	ent = MSG_ReadShort (&net_message);
	
	MSG_ReadPos (&net_message, start);
	MSG_ReadPos (&net_message, end);
	MSG_ReadPos (&net_message, offset);

//	Com_Printf ("end- %f %f %f\n", end[0], end[1], end[2]);

// override any beam with the same entity

	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
		if (b->entity == ent)
		{
			b->entity = ent;
			b->model = model;
			b->endtime = cl.time + 200;
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorCopy (offset, b->offset);
			return ent;
		}

// find a free beam
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time)
		{
			b->entity = ent;
			b->model = model;
			b->endtime = cl.time + 200;	
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorCopy (offset, b->offset);
			return ent;
		}
	}
	Com_Printf ("beam list overflow!\n");	
	return ent;
}

// ROGUE
/*
=================
CL_ParsePlayerBeam
  - adds to the cl_playerbeam array instead of the cl_beams array
=================
*/
int CL_ParsePlayerBeam (struct model_s *model)
{
	int		ent;
	vec3_t	start, end, offset;
	beam_t	*b;
	int		i;
	
	ent = MSG_ReadShort (&net_message);
	
	MSG_ReadPos (&net_message, start);
	MSG_ReadPos (&net_message, end);
	// PMM - network optimization
	if (model == cl_mod_heatbeam)
		VectorSet(offset, 2, 7, -3);
	else if (model == cl_mod_monster_heatbeam)
	{
		model = cl_mod_heatbeam;
		VectorSet(offset, 0, 0, 0);
	}
	else
		MSG_ReadPos (&net_message, offset);

//	Com_Printf ("end- %f %f %f\n", end[0], end[1], end[2]);

// override any beam with the same entity
// PMM - For player beams, we only want one per player (entity) so..
	for (i=0, b=cl_playerbeams ; i< MAX_BEAMS ; i++, b++)
	{
		if (b->entity == ent)
		{
			b->entity = ent;
			b->model = model;
			b->endtime = cl.time + 200;
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorCopy (offset, b->offset);
			return ent;
		}
	}

// find a free beam
	for (i=0, b=cl_playerbeams ; i< MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time)
		{
			b->entity = ent;
			b->model = model;
			b->endtime = cl.time + 100;		// PMM - this needs to be 100 to prevent multiple heatbeams
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorCopy (offset, b->offset);
			return ent;
		}
	}
	Com_Printf ("beam list overflow!\n");	
	return ent;
}
//rogue

/*
=================
CL_ParseLightning
=================
*/
int CL_ParseLightning (struct model_s *model)
{
	int		srcEnt, destEnt;
	vec3_t	start, end;
	beam_t	*b;
	int		i;
	
	srcEnt = MSG_ReadShort (&net_message);
	destEnt = MSG_ReadShort (&net_message);

	MSG_ReadPos (&net_message, start);
	MSG_ReadPos (&net_message, end);

// override any beam with the same source AND destination entities
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
		if (b->entity == srcEnt && b->dest_entity == destEnt)
		{
//			Com_Printf("%d: OVERRIDE  %d -> %d\n", cl.time, srcEnt, destEnt);
			b->entity = srcEnt;
			b->dest_entity = destEnt;
			b->model = model;
			b->endtime = cl.time + 200;
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorClear (b->offset);
			return srcEnt;
		}

// find a free beam
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time)
		{
//			Com_Printf("%d: NORMAL  %d -> %d\n", cl.time, srcEnt, destEnt);
			b->entity = srcEnt;
			b->dest_entity = destEnt;
			b->model = model;
			b->endtime = cl.time + 200;
			VectorCopy (start, b->start);
			VectorCopy (end, b->end);
			VectorClear (b->offset);
			return srcEnt;
		}
	}
	Com_Printf ("beam list overflow!\n");	
	return srcEnt;
}

/*
=================
CL_ParseLaser
=================
*/
void CL_ParseLaser (int colors)
{
	vec3_t	start;
	vec3_t	end;
	laser_t	*l;
	int		i;

	MSG_ReadPos (&net_message, start);
	MSG_ReadPos (&net_message, end);

	for (i=0, l=cl_lasers ; i< MAX_LASERS ; i++, l++)
	{
		if (l->endtime < cl.time)
		{
			l->ent.flags = RF_TRANSLUCENT | RF_BEAM;
			VectorCopy (start, l->ent.origin);
			VectorCopy (end, l->ent.oldorigin);
			l->ent.alpha = 0.30;
			l->ent.skinnum = (colors >> ((rand() % 4)*8)) & 0xff;
			l->ent.model = NULL;
			l->ent.frame = 4;
			l->endtime = cl.time + 100;
			return;
		}
	}
}

//=============
//ROGUE
void CL_ParseSteam (void)
{
	vec3_t	pos, dir;
	int		id, i;
	int		r;
	int		cnt;
	int		color;
	int		magnitude;
	cl_sustain_t	*s, *free_sustain;

	id = MSG_ReadShort (&net_message);		// an id of -1 is an instant effect
	if (id != -1) // sustains
	{
//			Com_Printf ("Sustain effect id %d\n", id);
		free_sustain = NULL;
		for (i=0, s=cl_sustains; i<MAX_SUSTAINS; i++, s++)
		{
			if (s->id == 0)
			{
				free_sustain = s;
				break;
			}
		}
		if (free_sustain)
		{
			s->id = id;
			s->count = MSG_ReadByte (&net_message);
			MSG_ReadPos (&net_message, s->org);
			MSG_ReadDir (&net_message, s->dir);
			r = MSG_ReadByte (&net_message);
			s->color = r & 0xff;
			s->magnitude = MSG_ReadShort (&net_message);
			s->endtime = cl.time + MSG_ReadLong (&net_message);
			s->think = CL_ParticleSteamEffect2;
			s->thinkinterval = 100;
			s->nextthink = cl.time;
		}
		else
		{
//				Com_Printf ("No free sustains!\n");
			// FIXME - read the stuff anyway
			cnt = MSG_ReadByte (&net_message);
			MSG_ReadPos (&net_message, pos);
			MSG_ReadDir (&net_message, dir);
			r = MSG_ReadByte (&net_message);
			magnitude = MSG_ReadShort (&net_message);
			magnitude = MSG_ReadLong (&net_message); // really interval
		}
	}
	else // instant
	{
		cnt = MSG_ReadByte (&net_message);
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		r = MSG_ReadByte (&net_message);
		magnitude = MSG_ReadShort (&net_message);
		color = r & 0xff;
		CL_ParticleSteamEffect (pos, dir, color, cnt, magnitude);
//		S_StartSound (pos,  0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
	}
}

void CL_ParseWidow (void)
{
	vec3_t	pos;
	int		id, i;
	cl_sustain_t	*s, *free_sustain;

	id = MSG_ReadShort (&net_message);

	free_sustain = NULL;
	for (i=0, s=cl_sustains; i<MAX_SUSTAINS; i++, s++)
	{
		if (s->id == 0)
		{
			free_sustain = s;
			break;
		}
	}
	if (free_sustain)
	{
		s->id = id;
		MSG_ReadPos (&net_message, s->org);
		s->endtime = cl.time + 2100;
		s->think = CL_Widowbeamout;
		s->thinkinterval = 1;
		s->nextthink = cl.time;
	}
	else // no free sustains
	{
		// FIXME - read the stuff anyway
		MSG_ReadPos (&net_message, pos);
	}
}

void CL_ParseNuke (void)
{
	vec3_t	pos;
	int		i;
	cl_sustain_t	*s, *free_sustain;

	free_sustain = NULL;
	for (i=0, s=cl_sustains; i<MAX_SUSTAINS; i++, s++)
	{
		if (s->id == 0)
		{
			free_sustain = s;
			break;
		}
	}
	if (free_sustain)
	{
		s->id = 21000;
		MSG_ReadPos (&net_message, s->org);
		s->endtime = cl.time + 1000;
		s->think = CL_Nukeblast;
		s->thinkinterval = 1;
		s->nextthink = cl.time;
	}
	else // no free sustains
	{
		// FIXME - read the stuff anyway
		MSG_ReadPos (&net_message, pos);
	}
}

//ROGUE
//=============


/*
=================
CL_ParseTEnt
=================
*/
static byte splash_color[] = {0x00, 0xe0, 0xb0, 0x50, 0xd0, 0xe0, 0xe8};
/*
=====================
CL_ParseTEnt

Kingpin version. Wire format per case decoded from retail kingpin.exe
CL_ParseTEnt @ 0x417F10.

- Kingpin's TE table (SDK Q_SHARED.H) has 59 entries; several Q2 legacy
  cases (TE_PARASITE_ATTACK, TE_MEDIC_CABLE_ATTACK, TE_BFG_LASER,
  TE_GRAPPLE_CABLE, TE_BLOOD_DRIP, TE_BLOOD_SPLAT) read NOTHING from the
  wire in Kingpin ??? the gamex86 never sends them; keep them empty!
- Effects go through the ported Kingpin helpers (cl_fx.c, cl_newfx.c,
  kp_stubs.c, kp_sparks.c), the sprite/decal spawner (re.SpawnSprite =
  retail dword_48269C) and the refdef droplet/burn arrays.
=====================
*/
void CL_ParseTEnt (void)
{
	int		type;
	vec3_t	pos, pos2, dir, color;
	int		cnt;
	int		r;
	int		ent;
	int		magnitude;
	explosion_t	*ex;

	type = MSG_ReadByte (&net_message);

	switch (type)
	{
	case TE_BLOOD:			// bullets hitting flesh
	{
		vec3_t	up = {0, 0, 1};

		MSG_ReadPos (&net_message, pos);
		cnt = MSG_ReadByte (&net_message);		// Kingpin: blood amount
		CL_BloodEffect (pos, up, cnt);
		break;
	}

	case TE_GUNSHOT:			// bullet hitting wall
	case TE_GUNSHOT_VISIBLE:	// visible variant (blood + wall)
	case TE_SPARKS:
	case TE_BULLET_SPARKS:
	case TE_IMPACT:				// Kingpin
	case TE_IMPACT_CONCUSSION:	// Kingpin
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_GunshotEffect (pos, dir, type);	// KP-PORT: per-TE-type dispatch
		break;

	case TE_SHOTGUN:			// bullet hitting wall (shotgun spread)
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_ShotgunEffect (pos, dir);	// retail case 5 reads pos/dir and does nothing
		break;

	case TE_SPLASH:			// bullet hitting water
		cnt = MSG_ReadByte (&net_message);
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		r = MSG_ReadByte (&net_message);
		CL_SplashEffect (pos, dir, cnt, r);	// retail case 12, colour table 0x4511E4
		break;

	case TE_LASER_SPARKS:
		cnt = MSG_ReadByte (&net_message);
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		r = MSG_ReadByte (&net_message);
		CL_SparksEffect (pos, dir, cnt, r);
		break;

	// KP-PORT: retail CL_ParseTEnt 0x417F10 case 27 -- the
	// sparks plus a 2-frame ex_flash light of 100..174 (1, 1, 0.3), started
	// at servertime - 0.1 (retail subtracts 0.1, not 100: a ~100 ms flash)
	case TE_WELDING_SPARKS:
		cnt = MSG_ReadByte (&net_message);
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		r = MSG_ReadByte (&net_message);
		CL_ParticleEffect2 (pos, dir, r, cnt);
		CL_KPExplosion (pos, KP_EX_FLASH, 2, (float)(rand() % 75 + 100), 1.0f, 1.0f, 0.3f,
			(float)cl.frame.servertime - 0.1f, 0, 0, 0);
		break;

	// retail case 31: CL_ParticleEffect3
	case TE_TUNNEL_SPARKS:
		cnt = MSG_ReadByte (&net_message);
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		r = MSG_ReadByte (&net_message);
		CL_ParticleEffect3 (pos, dir, r, cnt);
		break;

	case TE_SCREEN_SPARKS:
	case TE_SHIELD_SPARKS:
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_ScreenSparks (pos, dir, type == TE_SCREEN_SPARKS);
		break;

	case TE_METAL_SPARKS:
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_MetalSparks (pos, dir);
		break;

	// KP-PORT: retail case 3 -- CL_BlasterParticles plus a
	// 4-frame ex_misc light of 150 (1, 1, 0)
	case TE_BLASTER:			// blaster hitting wall
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_BlasterParticles (pos, dir);
		CL_KPExplosion (pos, KP_EX_MISC, 4, 150.0f, 1.0f, 1.0f, 0.0f,
			(float)(cl.frame.servertime - 100), 0, 0, 0);
		break;

	case TE_GREENBLOOD:			// retail case 28: CL_ParticleEffect2(223, 30)
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_ParticleEffect2 (pos, dir, 223, 30);
		break;

	case TE_BLUEHYPERBLASTER:	// retail case 29: CL_BlasterParticles
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_BlasterParticles (pos, dir);
		break;

	case TE_RAILTRAIL:			// railgun effect
		MSG_ReadPos (&net_message, pos);
		MSG_ReadPos (&net_message, pos2);
		MSG_ReadDir (&net_message, dir);	// Kingpin: also sends a dir
		CL_RailTrail (pos, pos2, dir);
		break;

	case TE_EXPLOSION1:			// air explosions
	case TE_EXPLOSION1B:		// Kingpin variants with dir + count + scale
	case TE_EXPLOSION1C:
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		cnt = MSG_ReadByte (&net_message);		// debris count
		r = MSG_ReadByte (&net_message);		// scale (percent)
		CL_Explosion (pos, dir, cnt, r, type);
		break;

	case TE_EXPLOSION2:
	case TE_GRENADE_EXPLOSION:
	case TE_GRENADE_EXPLOSION_WATER:
		MSG_ReadPos (&net_message, pos);
		CL_GrenadeExplosion (pos);
		break;

	// KP-PORT: retail cases 8/19 -- a 4-frame ex_poly light
	// of 100 (1, 1, 0.6) (its scorch frame 50 is never reached), no
	// particles; 19 also plays explosion1.wav
	case TE_ROCKET_EXPLOSION:
	case TE_ROCKET_EXPLOSION_WATER:
		MSG_ReadPos (&net_message, pos);
		CL_KPExplosion (pos, KP_EX_POLY, 4, 100.0f, 1.0f, 1.0f, 0.6f,
			(float)(cl.frame.servertime - 100), 50, 96.0f, 0.5f);
		if (type == TE_ROCKET_EXPLOSION_WATER)
			S_StartSound (pos, 0, 0, S_RegisterSound ("world/explosion1.wav"), 1, ATTN_NORM, 0);
		break;

	// retail case 22: a 4-frame ex_poly light of 350 (0, 1, 0), nothing else
	case TE_BFG_EXPLOSION:
		MSG_ReadPos (&net_message, pos);
		CL_KPExplosion (pos, KP_EX_POLY, 4, 350.0f, 0.0f, 1.0f, 0.0f,
			(float)(cl.frame.servertime - 100), 0, 0, 0);
		break;

	// retail case 24: teleport particles + misc/bigtele.wav at ATTN_NONE
	case TE_BOSSTPORT:
		MSG_ReadPos (&net_message, pos);
		CL_BigTeleportParticles (pos);
		S_StartSound (pos, 0, 0, S_RegisterSound ("misc/bigtele.wav"), 1, ATTN_NONE, 0);
		break;

	case TE_BFG_BIGEXPLOSION:	// retail case 23
		MSG_ReadPos (&net_message, pos);
		CL_BFGExplosionParticles (pos);
		break;

	// retail case 30: a 15-frame ex_poly light of 350 (1, 0.5, 0.5) + particles
	case TE_PLASMA_EXPLOSION:
		MSG_ReadPos (&net_message, pos);
		CL_KPExplosion (pos, KP_EX_POLY, 15, 350.0f, 1.0f, 0.5f, 0.5f,
			(float)(cl.frame.servertime - 100), 0, 0, 0);
		CL_ExplosionParticles (pos);
		break;

	case TE_BUBBLETRAIL:		// underwater bubbles
		MSG_ReadPos (&net_message, pos);
		MSG_ReadPos (&net_message, pos2);
		CL_BubbleTrail (pos, pos2);
		break;

	case TE_CONCUSSION_EXPLOSION:		// Kingpin
	case TE_CONCUSSION_EXPLOSION_WATER:
	case TE_CONCUSSION_EXPLOSION_BIG:
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		cnt = MSG_ReadByte (&net_message);
		CL_ConcussionExplosion (pos, dir, cnt, type);
		break;

	case TE_GIBS:				// Kingpin: gib shower
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		// KP-PORT: retail CL_ParseTEnt case 55 (0x417F10). The four
		// bytes are count, dir scale, random offset and random velocity (as the
		// kpgame senders comment them). Each gib is a type-7 explosion_t carrying
		// one of the five gib chunk models, thrown up and out, spinning, and
		// bouncing under CL_AddExplosions (below). The port used to spray palette
		// particles instead -- colour 0xE8 is green in Kingpin's palette, hence
		// the "rats explode in green particles".
		{
			int		k, gcount, groff;
			float	gdirscale, grvel;

			gcount = MSG_ReadByte (&net_message);
			gdirscale = (float)MSG_ReadByte (&net_message);
			groff = MSG_ReadByte (&net_message);
			grvel = (float)MSG_ReadByte (&net_message);

			if (cl_parental_lock->value && !cl_parental_override->value)
				break;

			S_StartSound (pos, 0, 0, cl_sfx_jibs, 1, 1, 0);

			for (k = 0; k < gcount; k++)
			{
				explosion_t	*gx = CL_AllocExplosion ();

				VectorCopy (pos, gx->ent.origin);
				if (groff)
				{
					gx->ent.origin[0] += (float)(rand () % (2 * groff) - groff);
					gx->ent.origin[1] += (float)(rand () % (2 * groff) - groff);
					gx->ent.origin[2] += (float)(rand () % (2 * groff) - groff)
						+ frand () * (float)(groff == 16) * 16.0f;
				}
				gx->velocity[0] = crand () * grvel;
				gx->velocity[1] = crand () * grvel;
				gx->velocity[2] = frand () * grvel * 3.0f + 120.0f;
				VectorMA (gx->velocity, gdirscale, dir, gx->velocity);
				if (VectorLength (gx->velocity) > 500.0f)
				{
					VectorNormalize (gx->velocity);
					VectorScale (gx->velocity, 500.0f, gx->velocity);
				}
				VectorCopy (gx->ent.origin, gx->ent.oldorigin);
				gx->avelocity[0] = frand () * 600.0f;
				gx->avelocity[1] = frand () * 600.0f;
				gx->avelocity[2] = frand () * 600.0f;
				gx->type = ex_gib;
				gx->baseframe = -1;
				gx->ent.renderfx = RF2_NOSHADOW;	// retail 0x2000
				gx->ent.flags = RF_MINLIGHT;		// retail 1
				gx->start = cl.time;
				gx->ent.model = cl_mod_kpgibs[rand () % 5];
				gx->frames = rand () % 50 + 150;	// 15-20 s
				gx->lasttime = cl.time;
			}
		}
		break;

	// KP-PORT: TE_BARMACHINGUN (57) has no case in retail 0x417F10 and
	// falls to the "bad type" error below, like 35/36/39

	case TE_SFXFIRE:			// Kingpin: ambient fire effects
	case TE_SFXFIRET:
		// KP-PORT (burning-NPC fire sprites): retail's
		// real CL_ParseTEnt (kingpin.exe 0x417F10, decomp/engine/client__cl_tent.c/
		// 00417F10_CL_ParseTEnt.c) has no separate CL_SfxFire function at all --
		// it inlines the sprite-spawn call directly in the switch (case 32 for
		// TE_SFXFIRE, case 58 for TE_SFXFIRET, decompile-identical except for the
		// sprite type index: 9 vs 128). Calls the real spawner (retail
		// dword_48269C == this port's already-wired re.SpawnSprite,
		// client/ref.h's refexport_t.SpawnSprite) with a size wire-byte (`cnt`,
		// -> radius) and a life wire-byte (`r`, begin-value = r*0.1 if nonzero
		// else a 0.5 default); life is a hardcoded 0.7s, color a hardcoded 0.3,
		// flags SFX_FLAG_UPRIGHT (32). Ported both real case bodies here
		// (previously merged into a single CL_SfxFire(..., trailing) stub call);
		// distinguished now by `type == TE_SFXFIRET` selecting sprite type 128.
		{
			float	sizeF, beginVal, sizeMix, p11, p12, p13;
			vec3_t	sdir;

			MSG_ReadPos (&net_message, pos);
			cnt = MSG_ReadByte (&net_message);		// size wire byte
			r = MSG_ReadByte (&net_message);		// life wire byte

			sizeF = (float)cnt;
			beginVal = (r != 0) ? ((float)r * 0.1f) : 0.5f;
			sdir[0] = 0.0f;
			sdir[1] = 0.0f;
			sdir[2] = 10.0f + (frand() * 2.0f - 1.0f) * 4.0f;

			sizeMix = (float)(cnt + (cnt >> 2));
			p11 = sizeMix + (frand() * 20.0f - 5.0f);
			p12 = (float)(cnt >> 1) + sizeF;
			p13 = sizeMix + (frand() * 30.0f - 7.5f);

			re.SpawnSprite ((type == TE_SFXFIRET) ? 128 : 9, 32, pos, sdir, 0,
				0.7f, beginVal, 0.0f, 0.3f, sizeF,
				*(int *)&p11, *(int *)&p12, *(int *)&p13);
		}
		break;

	case TE_SFXSMOKE:			// Kingpin: ambient smoke
		// KP-PORT: retail case 33, same finding as
		// TE_SFXFIRE above -- inlined re.SpawnSprite call, sprite type 8, life a
		// hardcoded 4.5s, begin-value from the life wire-byte (`r`, x0.1 if
		// nonzero else a 0.4 default), color a hardcoded 1.8, size/dir jitter
		// scaled off the size wire-byte (`cnt`).
		{
			float	sizeF, beginVal, jitterScale, sizeMix8, p11, p12, p13;
			vec3_t	sdir;

			MSG_ReadPos (&net_message, pos);
			cnt = MSG_ReadByte (&net_message);		// size wire byte
			r = MSG_ReadByte (&net_message);		// life wire byte

			sizeF = (float)cnt;
			beginVal = (r != 0) ? ((float)r * 0.1f) : 0.4f;

			jitterScale = (float)(cnt >> 3);
			sdir[0] = (frand() * 2.0f - 1.0f) * jitterScale;
			sdir[1] = (frand() * 2.0f - 1.0f) * jitterScale;
			sizeMix8 = (float)(cnt - cnt / 5);
			sdir[2] = (frand() * 2.0f + 1.0f) * (float)(cnt >> 2);

			p11 = (frand() * 2.0f - 1.0f) * 16.0f + (float)(4 * cnt);
			p12 = sizeMix8;
			p13 = (frand() * 2.0f - 1.0f) * 16.0f + (6.0f * sizeMix8);

			re.SpawnSprite (8, 0, pos, sdir, 0,
				4.5f, beginVal, 0.0f, 1.8f, sizeF,
				*(int *)&p11, *(int *)&p12, *(int *)&p13);
		}
		break;

	case TE_SFXFIREGO:
		// KP-PORT: retail case 34 -- the fire-ignition
		// burst kpgame/G_main.c's onfiretime think loop spawns at each MDX body
		// part of a burning NPC every server frame it burns (SP-only, non-client
		// entities, per G_main.c's own "Deathmatch flames done on client-side"
		// gate; server sends only the life wire-byte here, 0.6s or 1.2s per
		// G_main.c's `gi.WriteByte (1.2*10.0)` / `gi.WriteByte (0.6*10.0)`).
		// Sprite type randomly alternates 110/111 (already a known-working type,
		// reused from the flamethrower trail-puff effect), life = wire-byte*0.1, begin-value a hardcoded 1.0,
		// color = life*0.25, size params derived from a rand()%10+20 base.
		{
			float	life, colorVal, sizeF, p11, p12, p13;
			int		sizeBase;

			MSG_ReadPos (&net_message, pos);
			cnt = MSG_ReadByte (&net_message);		// life wire byte

			life = (float)cnt * 0.1f;
			colorVal = life * 0.25f;

			sizeBase = (rand() % 10) + 20;
			sizeF = (float)sizeBase;
			p11 = (float)(rand() % 20) + (float)(sizeBase + (sizeBase >> 2));
			p12 = (float)(sizeBase >> 1) + sizeF;
			p13 = (float)(rand() % 25) + (float)(2 * sizeBase);

			re.SpawnSprite (110 + (rand() % 2), 0, pos, vec3_origin, 0,
				life, 1.0f, 0.0f, colorVal, sizeF,
				*(int *)&p11, *(int *)&p12, *(int *)&p13);
		}
		break;

	case TE_SFXSTEAM:			// Kingpin: steam vent
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
	{
		int	puffs, ssize, esize, alpha;

		cnt = MSG_ReadByte (&net_message);	// length
		puffs = MSG_ReadByte (&net_message);	// puffs
		ssize = MSG_ReadByte (&net_message);	// start size
		esize = MSG_ReadByte (&net_message);	// end size
		// KP-PORT: retail CL_ParseTEnt 0x417F10 case 50 reads
		// a FIFTH byte (alpha*10, 0 = default 0.2) and both retail gamex86
		// steam_think 0x2005DB95 and kpgame g_joe_misc.c send it. Reading
		// only four left one byte in the stream every 0.5 s on any map with a
		// steam emitter, which was then parsed as the next svc command.
		alpha = MSG_ReadByte (&net_message);		// alpha
		CL_SfxSteam (pos, dir, cnt, puffs, ssize, esize, alpha);
		break;
	}

	case TE_SFXSMOKE2:
	{
		int	size, life, zr, alpha;

		MSG_ReadPos (&net_message, pos);
		MSG_ReadPos (&net_message, pos2);	// velocity (0 = random)
		size = MSG_ReadByte (&net_message);
		life = MSG_ReadByte (&net_message);
		zr = MSG_ReadByte (&net_message);
		alpha = MSG_ReadByte (&net_message);
		CL_SfxSmoke2 (pos, pos2, size, life, zr, alpha);
		break;
	}

	case TE_SNOW:				// Kingpin weather
		MSG_ReadPos (&net_message, pos);
		// KP-PORT (weather droplet wiring): retail's decompiled
		// CL_ParseTEnt (0x417F10 case 37) reads count/width_x/width_y/zstep here -- this
		// port was already reading (and discarding) the right number of shorts, now capturing
		// them for real instead of throwing them away.
		{
			int te_count  = MSG_ReadShort (&net_message);
			int te_width  = MSG_ReadShort (&net_message);
			int te_height = MSG_ReadShort (&net_message);
			int te_zstep  = MSG_ReadShort (&net_message);
			CL_SnowArea (pos, te_count, te_width, te_height, te_zstep);
		}
		break;

	case TE_RAIN:
		MSG_ReadPos (&net_message, pos);
		// KP-PORT: retail (0x417F10 case 38) reads
		// count/width_x/width_y/zstep, then reads and discards a 5th short (matched below).
		{
			int te_count  = MSG_ReadShort (&net_message);
			int te_width  = MSG_ReadShort (&net_message);
			int te_height = MSG_ReadShort (&net_message);
			int te_zstep  = MSG_ReadShort (&net_message);
			// 5th short: kpgame's elements_raincloud "firetype" (0 = rain, 1 = drip).
			// Retail reads and discards it; the port passes it on for cl_rainfx.
			int te_firetype = MSG_ReadShort (&net_message);
			CL_RainArea (pos, te_count, te_width, te_height, te_zstep, te_firetype);
		}
		break;

	case TE_SURFACE_SPRITE_ENTITY:	// Kingpin: surface sprites == WALL/FLOOR DECALS
		// KP-PORT (decals on walls don't seem to
		// spawn): this is the decal temp-entity. kpgame already sends it for every
		// bullet impact (G_WEAPON.C's SurfaceSpriteEffect(SFX_SPRITE_SURF_BULLET1, ...)
		// -> gi.WriteByte(TE_SURFACE_SPRITE_ENTITY)), and the two angles it writes are
		// vectoangles(surface normal) -- the whole point of the message, since they are
		// what makes the decal lie flat on the surface it was shot into. This port read
		// them and threw them away, then called an empty stub, so no decal ever
		// appeared. Retail (CL_ParseTEnt 0x417F10 case 43) turns them straight back into
		// a forward vector and hands it to the sprite spawner; see CL_SurfaceSpriteEntity.
		cnt = MSG_ReadByte (&net_message);	// surf_sfx (SFX_SPRITE_SURF_*)
		r   = MSG_ReadByte (&net_message);	// width
		ent = MSG_ReadByte (&net_message);	// height
		MSG_ReadPos (&net_message, pos);
		dir[0] = MSG_ReadAngle (&net_message);	// pitch (retail 0x417F10 case 43)
		dir[1] = MSG_ReadAngle (&net_message);	// yaw
		dir[2] = 0;								// retail: "don't need ROLL"
		CL_SurfaceSpriteEntity (cnt, r, ent, pos, dir);
		break;

	case TE_ART_BURN:			// Kingpin: artist burn marks
		// KP-PORT: retail case 53 -- short radius, rgb bytes/255,
		// intensity (byte-127)/127 (negative darkens, positive paints light)
		{
			float	ab_rad, ab_r, ab_g, ab_b, ab_int;

			MSG_ReadPos (&net_message, pos);
			ab_rad = (float)MSG_ReadShort (&net_message);
			ab_r = MSG_ReadByte (&net_message) * (1.0f / 255.0f);
			ab_g = MSG_ReadByte (&net_message) * (1.0f / 255.0f);
			ab_b = MSG_ReadByte (&net_message) * (1.0f / 255.0f);
			ab_int = ((float)MSG_ReadByte (&net_message) - 127.0f) * (1.0f / 127.0f);
			CL_ArtBurn (pos, ab_rad, ab_int, ab_r, ab_g, ab_b);
		}
		break;

	case TE_FOG_BRUSH:			// Kingpin: volumetric fog brush
		MSG_ReadPos (&net_message, pos);
		MSG_ReadPos (&net_message, pos2);
		CL_FogBrush (pos, pos2);	// kpgame fog_brush (G_FOG.C), ref_gl R_FogBrush
		break;

	case TE_BURN_TO_A_CRISP:	// Kingpin: char a corpse
		MSG_ReadPos (&net_message, pos);
		CL_BurnToACrisp (pos);	// KP-PORT: black lightmap scorch, radius 96
		break;

	case TE_BLOOD_POOL:			// Kingpin: permanent blood pool decal
		MSG_ReadPos (&net_message, pos);
		MSG_ReadDir (&net_message, dir);
		CL_BloodPool (pos, dir);	// retail: sub_409330 type 5 (kp_sparks.c)
		break;

	// KP-PORT: retail CL_ParseTEnt keeps the Q2 beam and
	// laser types and reads their payloads (0x417F10 cases 18/21/25/26):
	//   18/21 -> CL_ParseBeam  (0x417C00): short ent, pos start, pos end
	//   26    -> CL_ParseBeam2 (0x417CF0): short ent, pos start, pos end, pos offset
	//   25    -> CL_ParseLaser (0x417E40, colors 0xd0d1d2d3): pos start, pos end
	// The port read nothing here (on the belief that nothing sends them), so
	// any sender desynced the message stream. Retail gamex86 does send 25 from
	// its AI/NAV debug line drawer (behind debug cvars), target_temp_entity
	// can emit any type, and mods use these. As in retail the beam models are
	// never registered, so beams draw nothing; the laser draws.
	case TE_PARASITE_ATTACK:
	case TE_MEDIC_CABLE_ATTACK:
		CL_ParseBeam (cl_mod_parasite_segment);
		break;

	case TE_GRAPPLE_CABLE:
		CL_ParseBeam2 (cl_mod_grapple_cable);
		break;

	case TE_BFG_LASER:
		CL_ParseLaser (0xd0d1d2d3);
		break;

	case TE_BLOOD_DRIP:
	case TE_BLOOD_SPLAT:
		break;

	default:
		Com_Error (ERR_DROP, "CL_ParseTEnt: bad type");	// KP-PORT: retail text
		break;
	}
}


/*
=================
CL_AddBeams
=================
*/
void CL_AddBeams (void)
{
	int			i,j;
	beam_t		*b;
	vec3_t		dist, org;
	float		d;
	entity_t	ent;
	float		yaw, pitch;
	float		forward;
	float		len, steps;
	float		model_length;
	
// update beams
	for (i=0, b=cl_beams ; i< MAX_BEAMS ; i++, b++)
	{
		if (!b->model || b->endtime < cl.time)
			continue;

		// if coming from the player, update the start position
		if (b->entity == cl.playernum+1)	// entity 0 is the world
		{
			VectorCopy (cl.refdef.vieworg, b->start);
			b->start[2] -= 22;	// adjust for view height
		}
		VectorAdd (b->start, b->offset, org);

	// calculate pitch and yaw
		VectorSubtract (b->end, org, dist);

		if (dist[1] == 0 && dist[0] == 0)
		{
			yaw = 0;
			if (dist[2] > 0)
				pitch = 90;
			else
				pitch = 270;
		}
		else
		{
	// PMM - fixed to correct for pitch of 0
			if (dist[0])
				yaw = (atan2(dist[1], dist[0]) * 180 / M_PI);
			else if (dist[1] > 0)
				yaw = 90;
			else
				yaw = 270;
			if (yaw < 0)
				yaw += 360;
	
			forward = sqrt (dist[0]*dist[0] + dist[1]*dist[1]);
			pitch = (atan2(dist[2], forward) * -180.0 / M_PI);
			if (pitch < 0)
				pitch += 360.0;
		}

	// add new entities for the beams
		d = VectorNormalize(dist);

		memset (&ent, 0, sizeof(ent));
		if (b->model == cl_mod_lightning)
		{
			model_length = 35.0;
			d-= 20.0;  // correction so it doesn't end in middle of tesla
		}
		else
		{
			model_length = 30.0;
		}
		steps = ceil(d/model_length);
		len = (d-model_length)/(steps-1);

		// PMM - special case for lightning model .. if the real length is shorter than the model,
		// flip it around & draw it from the end to the start.  This prevents the model from going
		// through the tesla mine (instead it goes through the target)
		if ((b->model == cl_mod_lightning) && (d <= model_length))
		{
//			Com_Printf ("special case\n");
			VectorCopy (b->end, ent.origin);
			// offset to push beam outside of tesla model (negative because dist is from end to start
			// for this beam)
//			for (j=0 ; j<3 ; j++)
//				ent.origin[j] -= dist[j]*10.0;
			ent.model = b->model;
			ent.flags = RF_FULLBRIGHT;
			ent.angles[0] = pitch;
			ent.angles[1] = yaw;
			ent.angles[2] = rand()%360;
			V_AddEntity (&ent);			
			return;
		}
		while (d > 0)
		{
			VectorCopy (org, ent.origin);
			ent.model = b->model;
			if (b->model == cl_mod_lightning)
			{
				ent.flags = RF_FULLBRIGHT;
				ent.angles[0] = -pitch;
				ent.angles[1] = yaw + 180.0;
				ent.angles[2] = rand()%360;
			}
			else
			{
				ent.angles[0] = pitch;
				ent.angles[1] = yaw;
				ent.angles[2] = rand()%360;
			}
			
//			Com_Printf("B: %d -> %d\n", b->entity, b->dest_entity);
			V_AddEntity (&ent);

			for (j=0 ; j<3 ; j++)
				org[j] += dist[j]*len;
			d -= model_length;
		}
	}
}


/*
//				Com_Printf ("Endpoint:  %f %f %f\n", b->end[0], b->end[1], b->end[2]);
//				Com_Printf ("Pred View Angles:  %f %f %f\n", cl.predicted_angles[0], cl.predicted_angles[1], cl.predicted_angles[2]);
//				Com_Printf ("Act View Angles: %f %f %f\n", cl.refdef.viewangles[0], cl.refdef.viewangles[1], cl.refdef.viewangles[2]);
//				VectorCopy (cl.predicted_origin, b->start);
//				b->start[2] += 22;	// adjust for view height
//				if (fabs(cl.refdef.vieworg[2] - b->start[2]) >= 10) {
//					b->start[2] = cl.refdef.vieworg[2];
//				}

//				Com_Printf ("Time:  %d %d %f\n", cl.time, cls.realtime, cls.frametime);
*/

extern cvar_t *hand;

/*
=================
ROGUE - draw player locked beams
CL_AddPlayerBeams
=================
*/
void CL_AddPlayerBeams (void)
{
	int			i,j;
	beam_t		*b;
	vec3_t		dist, org;
	float		d;
	entity_t	ent;
	float		yaw, pitch;
	float		forward;
	float		len, steps;
	int			framenum = 0;	// KP-PORT: only set/used for the heatbeam model
	float		model_length;
	
	float		hand_multiplier;
	frame_t		*oldframe;
	player_state_t	*ps, *ops;

//PMM
	if (hand)
	{
		if (hand->value == 2)
			hand_multiplier = 0;
		else if (hand->value == 1)
			hand_multiplier = -1;
		else
			hand_multiplier = 1;
	}
	else 
	{
		hand_multiplier = 1;
	}
//PMM

// update beams
	for (i=0, b=cl_playerbeams ; i< MAX_BEAMS ; i++, b++)
	{
		vec3_t		f,r,u;
		if (!b->model || b->endtime < cl.time)
			continue;

		if(cl_mod_heatbeam && (b->model == cl_mod_heatbeam))
		{

			// if coming from the player, update the start position
			if (b->entity == cl.playernum+1)	// entity 0 is the world
			{	
				// set up gun position
				// code straight out of CL_AddViewWeapon
				ps = &cl.frame.playerstate;
				j = (cl.frame.serverframe - 1) & UPDATE_MASK;
				oldframe = &cl.frames[j];
				if (oldframe->serverframe != cl.frame.serverframe-1 || !oldframe->valid)
					oldframe = &cl.frame;		// previous frame was dropped or involid
				ops = &oldframe->playerstate;
				for (j=0 ; j<3 ; j++)
				{
					b->start[j] = cl.refdef.vieworg[j] + ops->gunoffset[j]
						+ cl.lerpfrac * (ps->gunoffset[j] - ops->gunoffset[j]);
				}
				VectorMA (b->start, (hand_multiplier * b->offset[0]), cl.v_right, org);
				VectorMA (     org, b->offset[1], cl.v_forward, org);
				VectorMA (     org, b->offset[2], cl.v_up, org);
				if ((hand) && (hand->value == 2)) {
					VectorMA (org, -1, cl.v_up, org);
				}
				// FIXME - take these out when final
				VectorCopy (cl.v_right, r);
				VectorCopy (cl.v_forward, f);
				VectorCopy (cl.v_up, u);

			}
			else
				VectorCopy (b->start, org);
		}
		else
		{
			// if coming from the player, update the start position
			if (b->entity == cl.playernum+1)	// entity 0 is the world
			{
				VectorCopy (cl.refdef.vieworg, b->start);
				b->start[2] -= 22;	// adjust for view height
			}
			VectorAdd (b->start, b->offset, org);
		}

	// calculate pitch and yaw
		VectorSubtract (b->end, org, dist);

//PMM
		if(cl_mod_heatbeam && (b->model == cl_mod_heatbeam) && (b->entity == cl.playernum+1))
		{
			vec_t len;

			len = VectorLength (dist);
			VectorScale (f, len, dist);
			VectorMA (dist, (hand_multiplier * b->offset[0]), r, dist);
			VectorMA (dist, b->offset[1], f, dist);
			VectorMA (dist, b->offset[2], u, dist);
			if ((hand) && (hand->value == 2)) {
				VectorMA (org, -1, cl.v_up, org);
			}
		}
//PMM

		if (dist[1] == 0 && dist[0] == 0)
		{
			yaw = 0;
			if (dist[2] > 0)
				pitch = 90;
			else
				pitch = 270;
		}
		else
		{
	// PMM - fixed to correct for pitch of 0
			if (dist[0])
				yaw = (atan2(dist[1], dist[0]) * 180 / M_PI);
			else if (dist[1] > 0)
				yaw = 90;
			else
				yaw = 270;
			if (yaw < 0)
				yaw += 360;
	
			forward = sqrt (dist[0]*dist[0] + dist[1]*dist[1]);
			pitch = (atan2(dist[2], forward) * -180.0 / M_PI);
			if (pitch < 0)
				pitch += 360.0;
		}
		
		if (cl_mod_heatbeam && (b->model == cl_mod_heatbeam))
		{
			if (b->entity != cl.playernum+1)
			{
				framenum = 2;
//				Com_Printf ("Third person\n");
				ent.angles[0] = -pitch;
				ent.angles[1] = yaw + 180.0;
				ent.angles[2] = 0;
//				Com_Printf ("%f %f - %f %f %f\n", -pitch, yaw+180.0, b->offset[0], b->offset[1], b->offset[2]);
				AngleVectors(ent.angles, f, r, u);
					
				// if it's a non-origin offset, it's a player, so use the hardcoded player offset
				if (!VectorCompare (b->offset, vec3_origin))
				{
					VectorMA (org, -(b->offset[0])+1, r, org);
					VectorMA (org, -(b->offset[1]), f, org);
					VectorMA (org, -(b->offset[2])-10, u, org);
				}
				else
				{
					// if it's a monster, do the particle effect
					CL_MonsterPlasma_Shell(b->start);
				}
			}
			else
			{
				framenum = 1;
			}
		}

		// if it's the heatbeam, draw the particle effect
		if ((cl_mod_heatbeam && (b->model == cl_mod_heatbeam) && (b->entity == cl.playernum+1)))
		{
			CL_Heatbeam (org, dist);
		}

	// add new entities for the beams
		d = VectorNormalize(dist);

		memset (&ent, 0, sizeof(ent));
		if (b->model == cl_mod_heatbeam)
		{
			model_length = 32.0;
		}
		else if (b->model == cl_mod_lightning)
		{
			model_length = 35.0;
			d-= 20.0;  // correction so it doesn't end in middle of tesla
		}
		else
		{
			model_length = 30.0;
		}
		steps = ceil(d/model_length);
		len = (d-model_length)/(steps-1);

		// PMM - special case for lightning model .. if the real length is shorter than the model,
		// flip it around & draw it from the end to the start.  This prevents the model from going
		// through the tesla mine (instead it goes through the target)
		if ((b->model == cl_mod_lightning) && (d <= model_length))
		{
//			Com_Printf ("special case\n");
			VectorCopy (b->end, ent.origin);
			// offset to push beam outside of tesla model (negative because dist is from end to start
			// for this beam)
//			for (j=0 ; j<3 ; j++)
//				ent.origin[j] -= dist[j]*10.0;
			ent.model = b->model;
			ent.flags = RF_FULLBRIGHT;
			ent.angles[0] = pitch;
			ent.angles[1] = yaw;
			ent.angles[2] = rand()%360;
			V_AddEntity (&ent);			
			return;
		}
		while (d > 0)
		{
			VectorCopy (org, ent.origin);
			ent.model = b->model;
			if(cl_mod_heatbeam && (b->model == cl_mod_heatbeam))
			{
//				ent.flags = RF_FULLBRIGHT|RF_TRANSLUCENT;
//				ent.alpha = 0.3;
				ent.flags = RF_FULLBRIGHT;
				ent.angles[0] = -pitch;
				ent.angles[1] = yaw + 180.0;
				ent.angles[2] = (cl.time) % 360;
//				ent.angles[2] = rand()%360;
				ent.frame = framenum;
			}
			else if (b->model == cl_mod_lightning)
			{
				ent.flags = RF_FULLBRIGHT;
				ent.angles[0] = -pitch;
				ent.angles[1] = yaw + 180.0;
				ent.angles[2] = rand()%360;
			}
			else
			{
				ent.angles[0] = pitch;
				ent.angles[1] = yaw;
				ent.angles[2] = rand()%360;
			}
			
//			Com_Printf("B: %d -> %d\n", b->entity, b->dest_entity);
			V_AddEntity (&ent);

			for (j=0 ; j<3 ; j++)
				org[j] += dist[j]*len;
			d -= model_length;
		}
	}
}

/*
=================
CL_AddExplosions
=================
*/
void CL_AddExplosions (void)
{
	entity_t	*ent;
	int			i;
	explosion_t	*ex;
	float		frac;
	int			f;

	memset (&ent, 0, sizeof(ent));

	for (i=0, ex=cl_explosions ; i< MAX_EXPLOSIONS ; i++, ex++)
	{
		if (ex->type == ex_free)
			continue;
		frac = (cl.time - ex->start)/100.0;
		f = floor(frac);

		ent = &ex->ent;

		switch (ex->type)
		{
		case ex_mflash:
			if (f >= ex->frames-1)
				ex->type = ex_free;
			break;
		case ex_misc:
			if (f >= ex->frames-1)
			{
				ex->type = ex_free;
				break;
			}
			ent->alpha = 1.0 - frac/(ex->frames-1);
			break;
		case ex_flash:
			if (f >= 1)
			{
				ex->type = ex_free;
				break;
			}
			ent->alpha = 1.0;
			break;
		case ex_poly:
			if (f >= ex->frames-1)
			{
				ex->type = ex_free;
				break;
			}

			ent->alpha = (16.0 - (float)f)/16.0;

			if (f < 10)
			{
				ent->skinnum = (f>>1);
				if (ent->skinnum < 0)
					ent->skinnum = 0;
			}
			else
			{
				ent->flags |= RF_TRANSLUCENT;
				if (f < 13)
					ent->skinnum = 5;
				else
					ent->skinnum = 6;
			}
			break;
		case ex_poly2:
			if (f >= ex->frames-1)
			{
				ex->type = ex_free;
				break;
			}

			ent->alpha = (5.0 - (float)f)/5.0;
			ent->skinnum = 0;
			ent->flags |= RF_TRANSLUCENT;
			break;

		// KP-PORT: retail CL_AddExplosions (0x41AD60) type 7 -- a
		// flying gib. Moves by its velocity under 400 u/s^2 gravity, traced as a
		// +-4 box; on a hit it reflects with overbounce 1.4, plays jibs.wav (volume
		// from impact speed, at most every 0.5 s), leaves 10 blood sprites and
		// comes to rest on floors (normal z > 0.7) once slow. While moving it
		// drips one blood sprite per frame and spins by avelocity.
		case ex_gib:
			if (f >= ex->frames-1)
			{
				ex->type = ex_free;
				break;
			}
			{
				static vec3_t	gmins = {-4, -4, -4}, gmaxs = {4, 4, 4};
				float	dt = (cl.time - ex->lasttime) * 0.001f;
				trace_t	tr;
				qboolean	drip = false;

				if (!ex->velocity[0] && !ex->velocity[1] && !ex->velocity[2])
					break;

				VectorMA (ent->origin, dt, ex->velocity, ent->origin);
				ex->velocity[2] -= dt * 400.0f;
				tr = CL_PMTrace (ent->oldorigin, gmins, gmaxs, ent->origin);

				if (tr.fraction < 1.0f)
				{
					float	backoff = DotProduct (tr.plane.normal, ex->velocity) * 1.4f;
					float	now = cls.realtime * 0.001f;
					int		k;

					// KP-PORT: retail compares
					// cls.frametime (0x0041AEDE reads 0x127A190 = cls+0x10),
					// not the time: with the timer starting at 0 a gib only
					// sounds after a frame over 0.5 s or on a frame faster
					// than the one of the last sound -- in practice about
					// once. snd_gibsplash 0 (default) keeps that; 1 plays
					// it on each bounce, at most every 0.5 s
					if (!snd_gibsplash || !snd_gibsplash->value)
						now = cls.frametime;

					if (now - 0.5f > cl_gib_lastsound || cl_gib_lastsound > now)
					{
						float	vol = VectorLength (ex->velocity) * 0.0125f;

						if (vol > 1.0f)
							vol = 1.0f;
						if (vol > 0.2f)
						{
							S_StartSound (tr.endpos, 0, 0, cl_sfx_jibs, vol, 1, 0.85f);	// retail: 0.85 s start delay
							cl_gib_lastsound = now;
						}
					}
					for (k = 0; k < 3; k++)
					{
						ex->velocity[k] -= backoff * tr.plane.normal[k];
						if (ex->velocity[k] > -0.1f && ex->velocity[k] < 0.1f)
							ex->velocity[k] = 0;
					}
					VectorAdd (tr.plane.normal, tr.endpos, ent->origin);
					if (tr.plane.normal[2] > 0.7f && fabs (ex->velocity[2]) < 120.0f)
					{
						VectorClear (ex->velocity);
						VectorClear (ex->avelocity);
						VectorClear (ent->angles);
					}
					CL_BloodEffect (ent->oldorigin, vec3_origin, 10);
					drip = true;
				}
				else if (!tr.allsolid && !tr.startsolid)
					drip = true;
				else
					ex->type = ex_free;

				if (drip)
				{
					CL_BloodEffect (ent->oldorigin, vec3_origin, 1);
					VectorMA (ent->angles, dt, ex->avelocity, ent->angles);
				}
			}
			break;
		}

		if (ex->type == ex_free)
			continue;
		// KP-PORT: retail CL_AddExplosions 0x41AD60 light:
		// light * (1 - elapsed*0.01/frames) while positive, plus the scorch at
		// burnframe (both only for lit explosions).
		if (ex->light)
		{
			float	lf = 1.0f - (cl.time - ex->start) * 0.01f / (float)ex->frames;

			if (lf > 0)
				V_AddLight (ent->origin, lf * ex->light,
					ex->lightcolor[0], ex->lightcolor[1], ex->lightcolor[2]);
			if (ex->burnframe > 0 && ex->burnframe == f)
			{
				V_AddBurn (ent->origin, ex->burnradius, -ex->burnintensity, 1, 1, 1);
				ex->burnframe = -1;
			}
		}

		// retail only submits (and updates) explosions that have a model
		if (!ent->model)
			continue;

		VectorCopy (ent->origin, ent->oldorigin);

		if (f < 0)
			f = 0;
		ent->frame = ex->baseframe + f + 1;
		ent->oldframe = ex->baseframe + f;
		// KP-PORT: retail runs gibs through the same frame
		// arithmetic (frame = f), but the gib chunks have a single frame; keep
		// them on frame 0 instead of spamming "no such frame".
		if (ex->type == ex_gib)
			ent->frame = ent->oldframe = 0;
		ent->backlerp = 1.0 - cl.lerpfrac;
		ex->lasttime = cl.time;

		V_AddEntity (ent);
	}
}


/*
=================
CL_AddLasers
=================
*/
void CL_AddLasers (void)
{
	laser_t		*l;
	int			i;

	for (i=0, l=cl_lasers ; i< MAX_LASERS ; i++, l++)
	{
		if (l->endtime >= cl.time)
			V_AddEntity (&l->ent);
	}
}

/* PMM - CL_Sustains */
void CL_ProcessSustain ()
{
	cl_sustain_t	*s;
	int				i;

	for (i=0, s=cl_sustains; i< MAX_SUSTAINS; i++, s++)
	{
		if (s->id)
			if ((s->endtime >= cl.time) && (cl.time >= s->nextthink))
			{
//				Com_Printf ("think %d %d %d\n", cl.time, s->nextthink, s->thinkinterval);
				s->think (s);
			}
			else if (s->endtime < cl.time)
				s->id = 0;
	}
}

/*
=================
CL_AddTEnts
=================
*/
void CL_AddTEnts (void)
{
	CL_AddBeams ();
	// PMM - draw plasma beams
	CL_AddPlayerBeams ();
	CL_AddExplosions ();
	CL_AddLasers ();
	CL_AddBurns ();			// KP-PORT: retail CL_AddTEnts burn-queue flush
	// PMM - set up sustain
	CL_ProcessSustain();
}
