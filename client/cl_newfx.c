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
// cl_newfx.c -- MORE entity effects parsing and management

#include "client.h"

extern cparticle_t	*active_particles, *free_particles;
extern cparticle_t	particles[MAX_PARTICLES];
extern int			cl_numparticles;
extern cvar_t		*vid_ref;

extern void MakeNormalVectors (vec3_t forward, vec3_t right, vec3_t up);
extern trace_t CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);	// KP-PORT: not declared in client.h, same extern kp_stubs.c already uses


/*
======
vectoangles2 - this is duplicated in the game DLL, but I need it here.
======
*/
void vectoangles2 (vec3_t value1, vec3_t angles)
{
	float	forward;
	float	yaw, pitch;
	
	if (value1[1] == 0 && value1[0] == 0)
	{
		yaw = 0;
		if (value1[2] > 0)
			pitch = 90;
		else
			pitch = 270;
	}
	else
	{
	// PMM - fixed to correct for pitch of 0
		if (value1[0])
			yaw = (atan2(value1[1], value1[0]) * 180 / M_PI);
		else if (value1[1] > 0)
			yaw = 90;
		else
			yaw = 270;

		if (yaw < 0)
			yaw += 360;

		forward = sqrt (value1[0]*value1[0] + value1[1]*value1[1]);
		pitch = (atan2(value1[2], forward) * 180 / M_PI);
		if (pitch < 0)
			pitch += 360;
	}

	angles[PITCH] = -pitch;
	angles[YAW] = yaw;
	angles[ROLL] = 0;
}

//=============
//=============
void CL_Flashlight (int ent, vec3_t pos)
{
	cdlight_t	*dl;

	dl = CL_AllocDlight (ent);
	VectorCopy (pos,  dl->origin);
	dl->radius = 400;
	dl->minlight = 250;
	dl->die = cl.time + 100;
	dl->color[0] = 1;
	dl->color[1] = 1;
	dl->color[2] = 1;
}

/*
======
CL_ColorFlash - flash of light
======
*/
void CL_ColorFlash (vec3_t pos, int ent, int intensity, float r, float g, float b)
{
	cdlight_t	*dl;

	if(0)	// Kingpin: GL only Ã¢â‚¬â€ software-mode negative-light path removed
	{
		intensity = -intensity;
		r = -r;
		g = -g;
		b = -b;
	}

	dl = CL_AllocDlight (ent);
	VectorCopy (pos,  dl->origin);
	dl->radius = intensity;
	dl->minlight = 250;
	dl->die = cl.time + 100;
	dl->color[0] = r;
	dl->color[1] = g;
	dl->color[2] = b;
}


/*
======
CL_DebugTrail
======
*/
void CL_DebugTrail (vec3_t start, vec3_t end)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
//	int			j;
	cparticle_t	*p;
	float		dec;
	vec3_t		right, up;
//	int			i;
//	float		d, c, s;
//	vec3_t		dir;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	MakeNormalVectors (vec, right, up);

//	VectorScale(vec, RT2_SKIP, vec);

//	dec = 1.0;
//	dec = 0.75;
	dec = 3;
	VectorScale (vec, dec, vec);
	VectorCopy (start, move);

	while (len > 0)
	{
		len -= dec;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		VectorClear (p->accel);
		VectorClear (p->vel);
		p->alpha = 1.0;
		p->alphavel = -0.1;
//		p->alphavel = 0;
		p->color = 0x74 + (rand()&7);
		VectorCopy (move, p->org);
/*
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = move[j] + crand()*2;
			p->vel[j] = crand()*3;
			p->accel[j] = 0;
		}
*/
		VectorAdd (move, vec, move);
	}

}

/*
===============
CL_SmokeTrail
===============
*/
void CL_SmokeTrail (vec3_t start, vec3_t end, int colorStart, int colorRun, int spacing)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			j;
	cparticle_t	*p;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	VectorScale (vec, spacing, vec);

	// FIXME: this is a really silly way to have a loop
	while (len > 0)
	{
		len -= spacing;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = -1.0 / (1+frand()*0.5);
		p->color = colorStart + (rand() % colorRun);
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = move[j] + crand()*3;
			p->accel[j] = 0;
		}
		p->vel[2] = 20 + crand()*5;

		VectorAdd (move, vec, move);
	}
}

void CL_ForceWall (vec3_t start, vec3_t end, int color)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			j;
	cparticle_t	*p;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	VectorScale (vec, 4, vec);

	// FIXME: this is a really silly way to have a loop
	while (len > 0)
	{
		len -= 4;

		if (!free_particles)
			return;
		
		if (frand() > 0.3)
		{
			p = free_particles;
			free_particles = p->next;
			p->next = active_particles;
			active_particles = p;
			VectorClear (p->accel);
			
			p->time = cl.time;

			p->alpha = 1.0;
			p->alphavel =  -1.0 / (3.0+frand()*0.5);
			p->color = color;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = move[j] + crand()*3;
				p->accel[j] = 0;
			}
			p->vel[0] = 0;
			p->vel[1] = 0;
			p->vel[2] = -40 - (crand()*10);
		}

		VectorAdd (move, vec, move);
	}
}

void CL_FlameEffects (centity_t *ent, vec3_t origin)
{
	// KP-PORT (metal-sparks decal array +
	// flamethrower fix): full port of retail sub_409690 (decomp/engine/
	// unidentified/00409690_sub_409690.c), decompiled while
	// investigating the "flamethrower doesn't throw any flames" bug.
	// This is the retail address this port's EF_FLAMETHROWER call site
	// (cl_ents.c, the "effect trails" chain below) already cited via a
	// TODO comment; the previous body here was a classic-particle
	// approximation with no decompile citation for its own shape.
	//
	// Real retail behavior, decompile-confirmed: 8 iterations, each
	// spawning ONE type=110 sprite (kp_sprites[110] = already-registered
	// "sprites/explode/explode1.tga", ref_gl/kp_fog.c) via dword_48269C /
	// re.SpawnSprite, at a position jittered around `origin` (+-4 units on
	// X/Y, +16 and up to +-20 units on Z -- i.e. biased upward, matching a
	// rising ember/flame puff), with life=0.6, begin_val=1.0, end_val=1.0,
	// color=0.15 (float bit patterns 1065353216/1065353216/1041865114,
	// decoded via BitConverter rather than hand-computed), and
	// a per-spawn random radius (20-29) plus 3 more derived float params
	// (p11-p13) that this port's own R_SpawnSprite/GL_DrawRenderSprites
	// simplified draw pass does not currently consume (see gl_rmain.c's
	// kp_render_sprite_t comment -- p11-p13 are stored for ABI fidelity
	// only, unused by the camera-facing-quad draw), so they are passed
	// through with a plain (int) cast here, matching this port's existing
	// CL_BloodEffect/CL_GunshotEffect convention for the same fields
	// rather than a bit-for-bit LODWORD reinterpretation that would have
	// zero visible effect either way today.
	//
	// KP-PORT: the throttle IS ported now. Retail keeps, per entity, the
	// serverframe and origin of the last burst: an entity that moved less than
	// 12 units gets at most one burst per server frame (10 Hz). The port had
	// assumed the throttle inert and spawned 8 sprites every rendered frame,
	// i.e. roughly fps/10 times retail's flame density on burning bodies.
	int		i;
	vec3_t	pos;
	int		v5;
	float	radius, p11, p12, p13;
	vec3_t	moved;

	VectorSubtract (origin, ent->kp_flame_origin, moved);
	if (VectorLength (moved) < 12.0f)
	{
		if (ent->kp_flame_frame == ent->serverframe)
			return;
		ent->kp_flame_frame = ent->serverframe;
	}
	VectorCopy (origin, ent->kp_flame_origin);

	for (i = 0; i < 8; i++)
	{
		pos[0] = origin[0] + crand() * 4.0f;
		pos[1] = origin[1] + crand() * 4.0f;
		pos[2] = origin[2] + crand() * 20.0f + 16.0f;

		v5 = (rand() % 10) + 20;						// 20-29
		radius = (float)v5;
		p13 = (float)(rand() % 25) + (float)(2 * v5);
		p12 = (float)(v5 >> 1) + radius;
		p11 = (float)(rand() % 20) + (float)(v5 + (v5 >> 2));

		re.SpawnSprite (110, 0, pos, vec3_origin, 0,
			0.6f, 1.0f, 1.0f, 0.15f, radius,
			*(int *)&p11, *(int *)&p12, *(int *)&p13);
	}
}


/*
===============


/*
===============
KP_ClipVelocity

KP-PORT (flamethrower stream/beam effect): small
local helper mirroring the standard Quake II "slide along a hit plane"
clip (same shape as qcommon/pmove.c's PM_ClipVelocity, reimplemented
locally here rather than linked cross-module for a five-line utility).
Matches the tail of retail sub_403A70's own per-node movement step (a
`*v31 -= dot*normal[i]` loop with a small dead-zone snap to 0 for
|result|<0.1), not decompiled field-for-field.
===============
*/
static void KP_ClipVelocity (vec3_t in, vec3_t normal, vec3_t out)
{
	float	backoff;
	int		i;

	backoff = DotProduct (in, normal);
	for (i = 0; i < 3; i++)
	{
		out[i] = in[i] - normal[i] * backoff;
		if (out[i] > -0.1f && out[i] < 0.1f)
			out[i] = 0;
	}
}


/*
===============
CL_FlameStreamEffects

KP-PORT (flamethrower stream/beam effect): full
port of retail sub_403A70 (decomp/engine/unidentified/
00403A70_sub_403A70.c, ~600 lines), the REAL flamethrower flame-STREAM
system. This replaces the earlier CL_FlameEffects
stopgap on both RF2_FLAMETHROWER call sites in cl_ents.c --
CL_FlameEffects/sub_409690 is the correct function for EF_FLAMETHROWER
(a different, unrelated call site, left untouched) but was never the
right function for RF2_FLAMETHROWER; wiring it there produced only
stationary puffs at the player's origin ("sprites appear but never fly
forward").

ALGORITHM, as understood from the real decompile:

  1. Each frame, trace a beam up to 720 units (decompile-confirmed
     literal) from a weapon-ish origin along the aim direction via
     CL_PMTrace. This measures range/fuel, it does NOT move anything by
     itself.
  2. If the beam is very short (<=48 units) AND it struck a
     warp/translucent surface (retail's raw hit-flags mask 0x38 equals
     SURF_WARP|SURF_TRANS33|SURF_TRANS66's combined bit value exactly --
     a strong, but not symbol-labelled-in-the-decompile, inference), mark
     the stream "broken" and spawn nothing new this frame.
  3. Else, while RF2_FLAMETHROWER is set: if the stream was broken
     (trigger released and re-fired, or the above case last frame), free
     the whole existing node chain and start clean; then malloc+prepend
     ONE new flamejunc_t "junction" node (game/q_shared.h's own genuine-
     SDK struct -- already declared, never previously produced), seeded
     from the beam-trace result (width/height/lifetime all scale with how
     far the beam reached, i.e. a close/fuel-starved stream makes small,
     short-lived junctions). Once the chain has at least 3 nodes and the
     beam reached more than 96 units, also spawn a 9-sprite fan of
     type=122 ("fthrow_blue4.tga") sprites at the new junction -- the
     "impact splash" burst; decompile-confirmed to use type=122
     specifically, distinct from type=110's use for the travelling body
     (see step 5).
  4. While the trigger is not held (or the beam is blocked): leave the
     existing chain alone to decay rather than growing it -- retail's
     `broken_flag`, whose exact purpose is spelled out by q_shared.h's
     own genuine-SDK comment on the field: "set if we release the
     trigger, so next time we fire, we can free all current flames".
  5. EVERY frame (regardless of steps 3/4 above), walk the whole existing
     node chain: each node, once past its short initial settle window
     (fadein_time, decoded from the decompile's raw float bits as
     ~0.1167s), advances forward along its own stored velocity via a
     CL_PMTrace + slide-clip against world geometry -- THIS is what makes
     the visible stream actually travel forward and stop at walls, not
     the beam trace in step 1. Width/height ease in for the first 15% of
     each node's lifetime, hold, then ease out over the last 30%, and
     type=110 sprites are stitched along each pair of adjacent junctions
     to fill the visible body of the stream (the SAME sprite slot
     CL_FlameEffects/sub_409690 uses for its puffs -- confirms both
     functions draw the "flame" look from one shared sprite). Nodes past
     their lifetime are unlinked and freed.

DIFFERENCES FROM RETAIL (checked against the disassembly of 0x403A70 and the
community patch report):
  - Node creation, the local nozzle position from vieworg/view angles, the
    size curve (per-frame decay in the last 30%), the two-pass update/draw
    and the pairwise tail eviction follow retail. Other entities use their
    render entity's lerped angles, as retail does.
  - Patch behaviour is used where the patch changed retail: 500-unit aim
    trace, junctions always slide off hits (no stepping through contents
    0x80 faces), bounce 1.2, no r_sfx_pause gate, flames hit bmodels,
    crouch height, 500 ms stale-chain drop.
  - The call at 0x40456A is V_AddBurn (0x41B510): every 100 ms the local
    player's stream scorches the wall at the aim trace (radius 48, -0.2 on
    wood, -0.05 elsewhere).
  - flamejunc_head2 is never written by retail kingpin.exe (read only at
    0x40622A), so it is always 0.
  - Storage is in centity_t (flame_junc_head etc.), not entity_state_t's
    flamejunc_head, because CL_DeltaEntity overwrites cent->current from the
    network every update.
===============
*/
#define KP_FLAMEBEAM_MAXDIST	500.0f	// PATCH (0x00403C29): 720 -> 500
#define KP_FLAMEBEAM_VEL		900.0f

static int kp_flameburn_time;	// KP-PORT: retail dword_45AB94
extern int cl_pmtrace_noents, cl_pmtrace_liquids;	// KP-PORT: cl_pred.c
// junction box flt_44E434/440: retail -16..16; PATCH (installer P:0x11018A67..
// 0x11018AB4 writes flt_44E434..flt_44E448): mins (-2,-2,0), maxs (2,2,4)
static vec3_t kp_flame_node_mins = {-2, -2, 0}, kp_flame_node_maxs = {2, 2, 4};
// aim box flt_44E41C/428, not touched by the patch
static vec3_t kp_flame_aim_mins = {-2, -2, -4}, kp_flame_aim_maxs = {2, 2, 4};

// PATCH (community patch v1.21p12, P:sub_11009297 / sub_110048B9): flame traces
// hit the world AND entities/bmodels (doors, platforms), ignoring the shooter,
// with mask 0x3B (SOLID|WINDOW|LAVA|SLIME|WATER) -- no PLAYERCLIP
static trace_t KP_FlameTrace (centity_t *cent, vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
	trace_t	t;
	int		saved = cl.playernum;
	extern int	cl_clipmask;
	extern void	CL_ClipMoveToEntities (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, trace_t *tr);

	cl.playernum = (int)(cent - cl_entities) - 1;	// CL_ClipMoveToEntities skips playernum+1
	cl_clipmask = MASK_SOLID|CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER;
	t = CM_BoxTrace (start, end, mins, maxs, 0, cl_clipmask);
	CL_ClipMoveToEntities (start, mins, maxs, end, &t);
	cl_clipmask = MASK_PLAYERSOLID;
	cl.playernum = saved;
	return t;
}

void CL_FlameStreamEffects (centity_t *cent, vec3_t origin, vec3_t angles, int renderfx2, qboolean islocal)
{
	vec3_t		start, forward, right, up, end;
	trace_t		tr;
	float		dist, frac, jitter, v20, v82;
	flamejunc_t	*node, *next;
	int			ms;
	float		dt;

	vec3_t		tstart;

	// PATCH (community patch v1.21p12, P:sub_110090CF): more than 500 ms since
	// this entity's flames were last updated -> drop the old chain, so old
	// flames do not reappear (possibly somewhere else) when it fires again
	if (cent->flame_junc_head && (cl.time - cent->flame_last_time > 500 || cl.time < cent->flame_last_time))
	{
		for (node = cent->flame_junc_head; node; node = next)
		{
			next = node->next;
			free (node);
		}
		cent->flame_junc_head = NULL;
		cent->flame_broken = false;
	}

	if (islocal)
	{
		VectorCopy (cl.refdef.vieworg, start);
		start[2] -= 32.0f;				// retail: vieworg.z - 32 (+30.5 below)
		VectorCopy (cl.v_forward, forward);
		VectorCopy (cl.v_right, right);
		VectorCopy (cl.v_up, up);
		if ((int)Cvar_VariableValue ("hand") == 1)
			VectorNegate (right, right);	// retail: left-handed gun
	}
	else
	{
		VectorCopy (origin, start);
		AngleVectors (angles, forward, right, up);	// retail: the render entity's lerped angles (arg0+4)
	}

	// KP-PORT: retail sub_403A70's nozzle position (disassembly
	// 0x403A70..0x403CD7). The stream used to start at the eye, so it came
	// out of the middle of the screen instead of the gun's nozzle.
	VectorMA (start, 24.0f, forward, start);
	VectorMA (start, 7.0f, right, start);
	start[2] += 30.5f;
	if (islocal)
		VectorMA (start, -5.5f, up, start);
	else
	{
		// PATCH (P:sub_110091FE): flame height for other players follows
		// crouching (23 standing, 13 crouched, lerped); retail always used
		// the standing height
		float	hp = ((cent->prev.solid & 0xFFFFFC00) == 0x1C00) ? 0.0f : 10.0f;
		float	hc = ((cent->current.solid & 0xFFFFFC00) == 0x1C00) ? 0.0f : 10.0f;

		start[2] -= 32.5f;
		VectorMA (start, 15.0f + hp + cl.lerpfrac * (hc - hp), up, start);
	}
	VectorMA (start, 8.0f, up, tstart);

	// PATCH (P:sub_110092E4 @ 0x403C58): the aim trace starts on the shooter's
	// centre line and hits entities/bmodels too (retail: 24 units in front,
	// world only): the view player's whole vieworg (start and end 2 lower),
	// another entity's origin x,y at the nozzle z; then +7 right
	{
		vec3_t	bstart;

		if (islocal)
		{
			VectorCopy (cl.refdef.vieworg, bstart);
			bstart[2] -= 2.0f;
		}
		else
		{
			bstart[0] = origin[0];
			bstart[1] = origin[1];
			bstart[2] = tstart[2];
		}
		VectorMA (bstart, 7.0f, right, bstart);
		VectorMA (tstart, KP_FLAMEBEAM_MAXDIST, forward, end);
		if (islocal)
			end[2] -= 2.0f;
		tr = KP_FlameTrace (cent, bstart, kp_flame_aim_mins, kp_flame_aim_maxs, end);
	}
	frac = tr.fraction;
	// own first-person stream: full length; others / third person: pulled
	// back 2.5% from the hit
	if (islocal && !(cl.frame.playerstate.pmove.pm_flags & PMF_CHASECAM))
		frac = 1.0f;
	else
		frac -= (frac < 0.025f) ? frac : 0.025f;
	if (islocal)
	{
		VectorMA (start, -8.0f, forward, start);
		// retail 0x403C95..0x403CC6: the view player's fraction gets +0.12
		// above 0.2, capped at 1
		if (frac > 0.2f)
		{
			frac += 0.12f;
			if (frac > 1.0f)
				frac = 1.0f;
		}
	}
	// retail 0x403D07: fraction * 720 (dbl_44C468); the patch shortened only
	// the trace itself (0x403C29), not this scale
	dist = frac * 720.0f;

	ms = cl.time - cent->flame_last_time;
	if (ms < 0 || ms > 200)
		ms = 100;			// clamp a huge/negative gap -- matches retail's own >200ms clamp
	dt = ms * 0.001f;
	cent->flame_last_time = cl.time;

	// KP-PORT: retail 0x403A70 -- the stream breaks when the aim hits liquid
	// (trace contents & 0x38) within 48 units; it tested surface flags
	// (warp/trans), which also stopped it at glass
	if (dist <= 48.0f && (tr.contents & (CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER)))
	{
		cent->flame_broken = true;
	}
	else if (renderfx2 & RF2_FLAMETHROWER)
	{
		if (cent->flame_broken)
		{
			for (node = cent->flame_junc_head; node; node = next)
			{
				next = node->next;
				free (node);
			}
			cent->flame_junc_head = NULL;
			cent->flame_broken = false;
		}

		node = malloc (sizeof(flamejunc_t));
		if (node)
		{
			memset (node, 0, sizeof(*node));

			jitter = 1.3f - frand() * 0.6f;			// 0.7 .. 1.3 randomized scale, decompile-confirmed shape
			// KP-PORT: retail overwrites the trace fraction with 1.0
			// (mov [ebp+var_138], 3F800000h @ 0x403CD7) right after the range
			// check and reads that slot back here (0x403D76), so the junction
			// sizes and lifetime never depend on the distance to the wall.
			v20 = (1.0f + 1.0f) * 0.5f;
			v82 = 1.0f * 0.7f + 0.3f;

			VectorCopy (start, node->org);	// PATCH (0x00403DCC): no extra 4-unit right shift for the view player
			VectorScale (forward, KP_FLAMEBEAM_VEL, node->vel);
			VectorCopy (forward, node->unitvel);

			node->start_width  = v20 * 8.0f * (jitter + 1.0f) * 0.5f;	// PATCH (0x00403E4D): 16 -> 8, thinner start
			node->end_width    = v82 * 300.0f * jitter;
			node->start_height = node->start_width;
			node->end_height   = v82 * 223.0f * jitter;
			node->lifetime      = v20 * 0.8f;
			node->fadein_time   = 0.1166667f;		// decompile bit pattern 1039068911 (== 7/60s)
			node->start_alpha   = 1.5f;				// decompile bit pattern 1069547520
			node->end_alpha     = 0.0f;
			node->aged          = 0.0f;
			node->alpha         = 0.0f;
			node->width         = node->start_width;
			node->height        = node->start_height;
			node->hit_wall      = 0;

			node->next = cent->flame_junc_head;
			cent->flame_junc_head = node;

			if (node->next && node->next->next && dist > 96.0f)
			{
				int		flags, i;
				float	radius, colorval, rollbase;
				vec3_t	srcang, fanorg;

				// 0xC6 | (islocal ? 0x10 : 0), decompile-confirmed; PATCH (P:sub_110094C0):
				// no 0x10 in third-person chasecam
				flags = (islocal && !(cl.frame.playerstate.pmove.pm_flags & PMF_CHASECAM)) ? 0xD6 : 0xC6;
				colorval = node->fadein_time * 900.0f * 0.75f;
				radius = (v82 * 14.0f + 4.0f) * 1.25f;

				// KP-PORT: retail's real angular fan, now ported.
				// sub_403A70 spawns EIGHT type-122 sprites, each at a different ROLL,
				// by passing the emitter's own angles through the spawner's dir slot;
				// flags bit 0x40 (part of the 0xC6 this call already used) tells
				// R_SpawnSprite to treat that vector as ANGLES and build the quad's
				// basis from AngleVectors instead of from the camera, so the eight
				// quads form a fan rotating about the stream axis (needs ref_gl's
				// sprite basis support). Decompile-literal:
				//   v99   = 23 - rand()%6;   v60 = v99 + angles[ROLL];
				//   v51   = fadein_time * 900.0 * 0.4;      <- forward push off muzzle
				//   v95   = fadein_time * 900.0 * 0.75;     <- radius AND p11
				//   Block = (v82 * 14.0 + 4.0) * 1.25;      <- p12 AND p13
				//   for (roll = -90.0; roll < 90.0; roll += 22.5)
				//     dword_48269C(122, flags, org, {pitch,yaw,v60+roll}, 0,
				//                  0.0099999998, 0.25, 0.25, 0, v95,v95, Block,Block);
				// colorval (retail's v95) and radius (retail's Block) go in their own
				// slots; begin/end are the literal 0.25.
				if (islocal)
					VectorCopy (cl.predicted_angles, srcang);
				else
					VectorCopy (angles, srcang);
				rollbase = (float)(23 - (rand() % 6)) + srcang[2];

				VectorMA (start, node->fadein_time * 900.0f * 0.4f, forward, fanorg);	// retail v88, not the +4-right node origin
				fanorg[2] += 0.5f;
				VectorMA (fanorg, -(0.5f + v82 * 3.0f), up, fanorg);
				VectorMA (fanorg, -1.0f, right, fanorg);

				for (i = 0; i < 8; i++)
				{
					vec3_t	fanang;

					fanang[0] = srcang[0];
					fanang[1] = srcang[1];
					fanang[2] = rollbase + (-90.0f + 22.5f * (float)i);

					re.SpawnSprite (122, flags, fanorg, fanang, 0,
						0.0099999998f, 0.25f, 0.25f, 0.0f, colorval,
						KP_SpriteParam(colorval), KP_SpriteParam(radius), KP_SpriteParam(radius));
				}
			}
		}
	}
	else if (cent->flame_junc_head)
	{
		cent->flame_broken = true;
	}

	// step 5: retail runs two passes over the chain: first every junction is
	// moved, aged and resized (freeing spent ones pairwise from the tail), then
	// the segments are drawn (LABEL_95), so each segment uses both ends' values
	// from this frame
	for (node = cent->flame_junc_head; node; node = next)
	{
		vec3_t	step_end, clipvel;
		trace_t	steptr;
		float	stepdist;

		next = node->next;

		// KP-PORT: retail sub_403A70 (inside its node loop, local
		// player only): at most every 100ms, burn the spot the 720-unit aim
		// trace ends at (8 units off the surface). Wood chars 4x faster.
		// PATCH (P:sub_110094F5 @ 0x4044F5): only while the trigger is held,
		// not while the flames die out
		if (islocal && (renderfx2 & RF2_FLAMETHROWER)
			&& (kp_flameburn_time < cl.time - 100 || kp_flameburn_time > cl.time))
		{
			vec3_t	burnorg;

			VectorMA (tr.endpos, 8.0f, tr.plane.normal, burnorg);
			if (tr.surface && strstr (tr.surface->name, "wood"))
				V_AddBurn (burnorg, 48.0f, -0.2f, 1.0f, 1.0f, 1.0f);	// retail 0x40456A: radius 48
			else
				V_AddBurn (burnorg, 48.0f, -0.05f, 1.0f, 1.0f, 1.0f);
			kp_flameburn_time = cl.time;
		}

		// KP-PORT: retail sub_403A70 junction movement, ported from
		// the node loop. Retail node traces use a 32-unit box (flt_44E434/440
		// = -16..16), world only, stopping at liquids. With the patch the box
		// is (-2,-2,0)..(2,2,4) and the traces hit entities too (KP_FlameTrace).
		// The 32-unit box started inside any wall closer than 16 units, and
		// such a trace returns fraction 1 / endpos = end (CM_ClipBoxToBrush
		// 0x41F1C1 leaves the fraction alone when startsolid), so at
		// point-blank range every junction flew through the wall.
		{
			vec3_t	oldorg;

			VectorCopy (node->org, oldorg);
			stepdist = 0.0f;
			if (node->aged < node->fadein_time)
			{
				// first update: jump the whole settle window at once (half for
				// other players), no slide
				node->aged = node->fadein_time;
				VectorMA (node->org, islocal ? node->aged : node->aged * 0.5f, node->vel, step_end);
				// PATCH (P:sub_110093B7 @ 0x404142): the fade-in trace starts
				// on the shooter's centre line and hits entities/bmodels.
				// Others: origin x,y at the junction's old z, +7 right, to the
				// advanced junction raised by 2. View player: vieworg +7 right,
				// moved up to 70 units (1 short of the aim trace's end) towards
				// the aim end, and traced straight DOWN 8 units from there --
				// the advanced junction position is not used at all.
				{
					vec3_t	fstart;

					if (islocal)
						VectorCopy (cl.refdef.vieworg, fstart);
					else
					{
						fstart[0] = origin[0];
						fstart[1] = origin[1];
						fstart[2] = oldorg[2];
					}
					VectorMA (fstart, 7.0f, right, fstart);
					if (islocal)
					{
						vec3_t	d;
						float	len;

						VectorSubtract (tr.endpos, fstart, d);
						len = VectorNormalize (d) - 1.0f;
						if (len > 70.0f)
							len = 70.0f;
						VectorMA (fstart, len, d, fstart);
						VectorCopy (fstart, step_end);
						step_end[2] -= 8.0f;
					}
					else
						step_end[2] += 2.0f;
					steptr = KP_FlameTrace (cent, fstart, kp_flame_node_mins, kp_flame_node_maxs, step_end);
				}
				VectorCopy (steptr.endpos, node->org);
			}
			else if (node->alpha != 0.0f)
			{
				VectorMA (node->org, dt, node->vel, step_end);
				node->aged += dt;
				// PATCH (P:sub_11009297, 0x00404226): junctions collide with
				// entities/bmodels too, and always take the hit/slide path
				// (retail let them pass through SURF_NODRAW faces)
				steptr = KP_FlameTrace (cent, oldorg, kp_flame_node_mins, kp_flame_node_maxs, step_end);

				if (steptr.fraction < 1.0f)
				{
					// LABEL_59: slide along the surface. Ceilings (normal.z <
					// -0.25) push back harder. Retail stepped through contents
					// 0x80 faces instead; the patch (0x00404226) always slides.
					float	scale = 1.0f, d;
					int		k;

					if (steptr.plane.normal[2] < -0.25f)
						scale = 1.0f - (steptr.plane.normal[2] + 0.25f);
					d = DotProduct (steptr.plane.normal, node->vel) * scale * 1.2f;	// PATCH (0x0040439C): bounce slightly (1.0 -> 1.2)
					for (k = 0; k < 3; k++)
					{
						node->vel[k] -= d * steptr.plane.normal[k];
						if (node->vel[k] > -0.1f && node->vel[k] < 0.1f)
							node->vel[k] = 0.0f;
					}
					VectorMA (steptr.endpos, 4.0f, steptr.plane.normal, node->org);
					VectorCopy (node->vel, node->unitvel);
					VectorNormalize (node->unitvel);
					if (!node->hit_wall)
					{
						if (node->width >= node->end_width)
							node->end_width = node->width;
						else
							node->end_width *= 0.75f;
						if (node->height >= node->end_height)
							node->end_height = node->height;
						else
							node->end_height *= 0.75f;
						// PATCH (P:sub_110094C7 @ 0x4044CF): flames hitting liquid
						// shrink to half their end size and keep only 5% of their
						// speed (the VectorScale argument becomes 0.05)
						if (steptr.contents & (CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER))
						{
							node->end_width *= 0.5f;
							node->end_height *= 0.5f;
							VectorScale (node->vel, 0.05f, node->vel);
						}
						else
							VectorScale (node->vel, 0.5f, node->vel);
					}
					node->hit_wall = 1;
				}
				else
				{
					VectorCopy (step_end, node->org);
				}
			}
			(void)stepdist; (void)clipvel;
		}

		// KP-PORT: retail's real junction alpha + size curve
		// (sub_403A70, just after LABEL_75). The earlier three-phase guess grew
		// every junction to its full end size and then shrank it to zero; retail
		// instead:
		//   alpha  = lerp(1.5 -> 0) over the lifetime (0 once expired; a segment
		//            is only drawn while its older end still has alpha > 0)
		//   < 15%  : start size
		//   <= 70% : lerp start->end with t = (aged - 0.15L) / (0.7L)  -- note the
		//            0.7L denominator, so it only reaches ~79% of the end size
		//   > 70%  : per-frame decay size -= (end-start) * (aged-0.5L) * dt*0.7
		//            / (0.5L), width floored at 1 -- it never shrinks to zero,
		//            the alpha gate retires it instead.
		if (node->aged >= node->lifetime)
			node->alpha = 0.0f;
		else
			node->alpha = (node->end_alpha - node->start_alpha) * (node->aged / node->lifetime) + node->start_alpha;

		if (node->aged >= node->lifetime * 0.15f)
		{
			if (node->lifetime - node->lifetime * 0.3f >= node->aged)
			{
				float t = (node->aged - node->lifetime * 0.15f) / (node->lifetime - node->lifetime * 0.3f);
				node->width  = (node->end_width  - node->start_width)  * t + node->start_width;
				node->height = (node->end_height - node->start_height) * t + node->start_height;
			}
			else
			{
				float half = node->lifetime * 0.5f;
				float k = (node->aged - half) * (dt * 0.7f) / half;
				node->height -= (node->end_height - node->start_height) * k;
				node->width  -= (node->end_width  - node->start_width)  * k;
				if (node->width < 1.0f)
					node->width = 1.0f;
			}
		}
		else
		{
			node->width  = node->start_width;
			node->height = node->start_height;
		}

		// retail eviction (0x403A70 end of the node loop): a lone spent head is
		// freed and nothing is drawn; otherwise, once a junction and the next one
		// are both spent, everything after this junction is freed and it stays as
		// the tail
		if (!next)
		{
			if (node == cent->flame_junc_head && node->aged > node->lifetime)
			{
				free (node);
				cent->flame_junc_head = NULL;
				return;
			}
			break;
		}
		if (node->aged >= node->lifetime && next->aged >= next->lifetime)
		{
			flamejunc_t	*n2, *n3;

			for (n2 = next; n2; n2 = n3)
			{
				n3 = n2->next;
				free (n2);
			}
			node->next = NULL;
			break;
		}
	}

	// pass 2: draw
	for (node = cent->flame_junc_head; node; node = node->next)
	{
		// fill the visible body of the stream with type=110 sprites along
		// the segment to the next (older) junction.
		//
		// KP-PORT (flamethrower wonkiness):
		// retail sub_403A70 real fill loop (its LABEL_95..LABEL_123
		// block), ported. What the decompile settles:
		//   * flags 260 (0x100 | 0x04). 0x100 is the bit that makes the renderer
		//     drive the 4x4 flame FLIPBOOK from the computed alpha and then force
		//     the drawn alpha to 1.0. With flags 0 the flipbook was driven from
		//     the sprite's own age/life instead -- and since every one of these
		//     sprites is spawned with the 0.01 "one more frame" life, that
		//     progress was always ~0, so every flame sprite in the stream drew
		//     atlas cell 0 forever. That is the single biggest reason the stream
		//     did not look like fire. 0x04 additionally disables the random
		//     horizontal mirror.
		//   * begin_val == end_val == the JUNCTION's age fraction (aged/lifetime),
		//     not 1.0 -- combined with 0x100 above this is what advances the
		//     flipbook from ignition to burnout along the stream.
		//   * color(a9) == 0, not 0.15. Non-zero color is a fade-in/hold window;
		//     retail wants the plain begin->end lerp here.
		//   * p11/p12/p13 carried 0, which collapsed both axis sizes onto the
		//     radius fallback. Retail passes width for radius AND p11 (so axis A
		//     holds constant at the interpolated width) and height*1.4 for p12
		//     AND p13 (axis B likewise), giving the stream its taller-than-wide
		//     flame cross-section.
		// The step size is also retail's, not a flat "average width, min 8": it
		// is view-dependent, so the stream gets denser when you look along it
		//     v105 = lerp(width,next->width,agefrac) * (|dot|^3*0.7 + 0.3) * 1.2
		// then halved for a third-person emitter (or scaled by the width-based
		// ramp for the local player), and finally clamped from both ends.
		// span reproduces retail's v104 guard: a segment longer than 128 units
		// or bent more than ~78 degrees away from its neighbour is NOT filled in
		// (span collapses to 1.0 so the loop emits a single sprite).
		if (node->next && node->next->next && node->next->alpha > 0.0f)	// retail: skip while v43[15] <= 0
		{
			vec3_t	seg, pos, tov;
			float	seglen, span, travelled, step, dot3, agefrac;

			VectorSubtract (node->next->org, node->org, seg);
			seglen = VectorNormalize (seg);
			span = seglen;
			if (seglen > 128.0f
				|| DotProduct (node->unitvel, node->next->unitvel) <= 0.2f)
				span = 1.0f;

			VectorSubtract (node->org, cl.refdef.vieworg, tov);
			VectorNormalize (tov);
			VectorAdd (tov, forward, tov);
			VectorNormalize (tov);
			dot3 = DotProduct (tov, seg);
			if (dot3 < 0.0f)
				dot3 = -dot3;

			agefrac = (node->lifetime > 0.0f) ? (node->aged / node->lifetime) : 0.0f;

			step = ((node->next->width - node->width) * agefrac + node->width)
				 * (dot3 * dot3 * dot3 * 0.69999999f + 0.30000001f) * 1.2f;
			if (islocal)
			{
				if (node->width < 64.0f)
					step = (node->width * 0.015625f + 1.0f) * 0.5f * step;
			}
			else
			{
				step = step * 0.5f;
			}

			if (node->width > 0.0f && step / node->width < 0.1f)
				step = node->width * 0.1f;
			if (step > 0.0f && span / step > 20.0f)
				step = span * 0.050000001f;

			if (step > 0.0f)
			{
				for (travelled = 0.0f; travelled < span; travelled += step)
				{
					float	t2, w, h;

					VectorMA (node->org, travelled, seg, pos);
					pos[2] += node->aged * 64.0f / node->lifetime;
					if (!islocal)
						pos[2] -= 8.0f;

					t2 = travelled / span;
					w = (node->next->width  - node->width)  * t2 + node->width;
					h = ((node->next->height - node->height) * t2 + node->height) * 1.4f;

					re.SpawnSprite (110, 260, pos, vec3_origin, 0,
						0.0099999998f, agefrac, agefrac, 0.0f, w,
						KP_SpriteParam(w), KP_SpriteParam(h), KP_SpriteParam(h));
				}
			}
		}

	}
}


/*
===============
CL_FlameShooterEffects

KP-PORT: retail sub_404A20, the flame stream of a target_flamethrower
(renderfx2 RF2_FLAMESHOOTER, see CL_AddPacketEntities). It is the same
junction-chain idea as CL_FlameStreamEffects, with its own constants, and
the community patch does not touch it. Ported from the Ghidra decompile and
the disassembly; retail kept the chain head in a global array indexed by
entity number (0x1454DC0) and the timing/broken fields in entity_state_t,
the port keeps them in centity_t.

  - aim: the entity's angles with the pitch raised by 10 (retail writes it
    back into the render entity), a 30-unit 4x4x8 trace from the origin
    that stops at liquids; liquid in front marks the chain broken
  - each call while firing adds one junction: velocity 900 along the aim,
    lifetime 0.3 s, no fade-in, alpha 1.5 -> 0, width 32*(j+1)/2 ->
    150*j, height 32*(j+1)/2 -> 111.5*j, j = 1.3 - 0.6*rand
  - junctions move and slide off walls like the player's stream (32-unit
    box, world only, stops at liquids; SURF 0x80 contents are stepped
    through in 4-unit steps)
  - the chain is drawn with type 110 sprites, flags 0x104, between each
    pair of junctions whose second one still has an older neighbour
  - while r_sfx_pause (retail) or the game is paused (port) nothing moves,
    the chain is only drawn
===============
*/
void CL_FlameShooterEffects (entity_t *ent, entity_state_t *s1, vec3_t origin)
{
	static vec3_t	aim_mins = {-2, -2, -4}, aim_maxs = {2, 2, 4};		// retail flt_44E44C/458
	static vec3_t	node_mins = {-16, -16, -16}, node_maxs = {16, 16, 16};	// retail flt_44E464/470
	static cvar_t	*sfxpause;
	centity_t		*cent;
	vec3_t			forward, right, up, end;
	trace_t			tr;
	flamejunc_t		*node, *next, *n2;
	float			dt;

	if (s1->number < 0 || s1->number >= MAX_EDICTS)
		return;
	cent = &cl_entities[s1->number];
	if (!sfxpause)
		sfxpause = Cvar_Get ("r_sfx_pause", "0", 0);

	{
		vec3_t	ang;

		VectorCopy (ent->angles, ang);
		ang[0] += 10;
		AngleVectors (ang, forward, right, up);
	}

	if (!sfxpause->value && !cl_paused->value)
	{
		ent->angles[0] += 10;
		VectorMA (origin, 30, forward, end);
		cl_pmtrace_liquids = 1;
		tr = CL_PMTrace (origin, aim_mins, aim_maxs, end);
		cl_pmtrace_liquids = 0;

		if (cent->flameshoot_last != cl.time)
		{
			cent->flameshoot_prev = cent->flameshoot_last;
			cent->flameshoot_last = cl.time;
			if (cl.time - cent->flameshoot_prev > 200)
				cent->flameshoot_prev = cl.time - 100;
		}

		if (tr.fraction * 30 <= 48 && (tr.contents & (CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER)))
			cent->flameshoot_broken = true;
		else if (!(s1->renderfx2 & RF2_FLAMESHOOTER) || (s1->renderfx2 & RF2_PASSLIGHT))
		{
			if (cent->flameshoot_head)
				cent->flameshoot_broken = true;
		}
		else
		{
			float	j;

			if (cent->flameshoot_broken)
			{
				for (node = cent->flameshoot_head; node; node = next)
				{
					next = node->next;
					free (node);
				}
				cent->flameshoot_head = NULL;
				cent->flameshoot_broken = false;
			}

			node = malloc (sizeof(flamejunc_t));
			if (node)
			{
				memset (node, 0, sizeof(*node));
				VectorCopy (origin, node->org);
				VectorScale (forward, 900, node->vel);
				VectorCopy (forward, node->unitvel);
				j = 1.3f - (float)rand () * (1.0f/32767.0f) * 0.6f;
				node->start_width = 32 * (j + 1) * 0.5f;
				node->end_width = 150 * j;
				node->start_height = 32 * (j + 1) * 0.5f;
				node->end_height = 111.5f * j;
				node->lifetime = 0.3f;
				node->fadein_time = 0;
				node->start_alpha = 1.5f;
				node->end_alpha = 0;
				node->width = node->start_width;
				node->height = node->start_height;
				node->next = cent->flameshoot_head;
				cent->flameshoot_head = node;
			}
		}

		dt = (cent->flameshoot_last - cent->flameshoot_prev) * 0.001f;

		for (node = cent->flameshoot_head; node; node = next)
		{
			vec3_t	oldorg;
			trace_t	st;

			next = node->next;
			VectorCopy (node->org, oldorg);

			if (node->aged >= node->fadein_time)
			{
				if (node->alpha != 0)
				{
					VectorMA (node->org, dt, node->vel, node->org);
					node->aged += dt;
					cl_pmtrace_noents = 1;
					cl_pmtrace_liquids = 1;
					st = CL_PMTrace (oldorg, node_mins, node_maxs, node->org);
					cl_pmtrace_liquids = 0;
					cl_pmtrace_noents = 0;

					if (st.fraction < 1)
					{
						qboolean	slide = true;

						if (st.contents & 0x80)
						{
							// step through see-through (0x80) contents, 4 units at a time
							float	dist, stepped = 4;
							vec3_t	p;

							if (st.startsolid)
								dist = VectorLength (node->vel) * dt;
							else
								dist = VectorLength (node->vel) * (1 - st.fraction) * dt;
							VectorMA (st.endpos, 4, node->unitvel, p);
							st.startsolid = true;
							if (dist <= 4)
								slide = false;
							else
							{
								while (st.startsolid && (st.contents & 0x80))
								{
									cl_pmtrace_noents = 1;
									st = CL_PMTrace (p, node_mins, node_maxs, node->org);
									cl_pmtrace_noents = 0;
									stepped += 4;
									VectorMA (p, 4, node->unitvel, p);
									if (stepped >= dist)
										break;
								}
								if (stepped >= dist || st.fraction == 1)
									slide = false;
							}
						}

						if (slide)
						{
							float	scale = 1, d, v;
							int		k;

							if (st.plane.normal[2] < -0.25f)
								scale = 1 - (st.plane.normal[2] + 0.25f);
							d = DotProduct (st.plane.normal, node->vel) * scale;
							for (k = 0; k < 3; k++)
							{
								v = node->vel[k] - d * st.plane.normal[k];
								node->vel[k] = (v > -0.1f && v < 0.1f) ? 0 : v;
							}
							VectorMA (st.endpos, 4, st.plane.normal, node->org);
							VectorNormalize2 (node->vel, node->unitvel);
							if (!node->hit_wall)
							{
								if (node->width >= node->end_width)
									node->end_width = node->width;
								else
									node->end_width *= 0.75f;
								if (node->height >= node->end_height)
									node->end_height = node->height;
								else
									node->end_height *= 0.75f;
								VectorScale (node->vel, 0.5f, node->vel);
							}
							node->hit_wall = 1;
						}
					}
				}
			}
			else
			{
				// not reached: the shooter's junctions have no fade-in
				node->aged = node->fadein_time;
				VectorMA (node->org, node->aged, node->vel, node->org);
				cl_pmtrace_noents = 1;
				cl_pmtrace_liquids = 1;
				st = CL_PMTrace (oldorg, node_mins, node_maxs, node->org);
				cl_pmtrace_liquids = 0;
				cl_pmtrace_noents = 0;
				VectorCopy (st.endpos, node->org);
				node->alpha = 0;
			}

			if (node->aged >= node->lifetime)
				node->alpha = 0;
			else
				node->alpha = (node->aged / node->lifetime) * (node->end_alpha - node->start_alpha) + node->start_alpha;

			if (node->aged >= node->lifetime * 0.15f)
			{
				if (node->aged <= node->lifetime - node->lifetime * 0.3f)
				{
					float t = (node->aged - node->lifetime * 0.15f) / (node->lifetime - node->lifetime * 0.3f);
					node->width  = (node->end_width  - node->start_width)  * t + node->start_width;
					node->height = (node->end_height - node->start_height) * t + node->start_height;
				}
				else
				{
					float half = node->lifetime * 0.5f;
					float k = (node->aged - half) * dt * 0.7f / half;
					node->height -= (node->end_height - node->start_height) * k;
					node->width  -= (node->end_width  - node->start_width)  * k;
					if (node->width < 1)
						node->width = 1;
				}
			}
			else
			{
				node->width  = node->start_width;
				node->height = node->start_height;
			}

			if (!next)
			{
				// the whole chain is one expired junction: drop it, draw nothing
				if (node == cent->flameshoot_head && node->aged > node->lifetime)
				{
					free (node);
					cent->flameshoot_head = NULL;
					return;
				}
				break;
			}
			if (node->aged >= node->lifetime && next->aged >= next->lifetime)
			{
				// this and the next junction are spent: free the tail
				for (n2 = next; n2; n2 = next)
				{
					next = n2->next;
					free (n2);
				}
				node->next = NULL;
				break;
			}
		}
	}

	// draw (retail LAB_0040524C)
	node = cent->flameshoot_head;
	if (!node)
		return;
	for (next = node->next; next; node = next, next = next->next)
	{
		vec3_t	seg, tov, pos;
		float	len, span, dot3, step, t, frac;

		if (!(next->alpha > 0) || !next->next)
			continue;

		VectorSubtract (next->org, node->org, seg);
		len = VectorNormalize (seg);
		span = len;
		if (len > 128 || DotProduct (node->unitvel, next->unitvel) <= 0.2f)
			span = 1;

		VectorSubtract (node->org, cl.refdef.vieworg, tov);
		VectorNormalize (tov);
		VectorAdd (tov, forward, tov);
		VectorNormalize (tov);
		dot3 = DotProduct (tov, seg);
		if (dot3 < 0)
			dot3 = -dot3;

		step = (dot3 * dot3 * dot3 * 0.7f + 0.3f)
			* ((node->aged / node->lifetime) * (next->width - node->width) + node->width)
			* 1.2f * 0.5f;
		if (step / node->width < 0.1f)
			step = node->width * 0.1f;
		if (span / step > 20)
			step = span * 0.05f;

		for (t = 0; t < span; t += step)
		{
			float	w, h, a;

			VectorMA (node->org, t, seg, pos);
			pos[2] += node->aged * 64 / node->lifetime;
			frac = t / span;
			w = (next->width - node->width) * frac + node->width;
			h = ((next->height - node->height) * frac + node->height) * 1.4f;
			a = node->aged / node->lifetime;
			re.SpawnSprite (110, 0x104, pos, vec3_origin, 0,
				0.0099999998f, a, a, 0, w,
				KP_SpriteParam(w), KP_SpriteParam(h), KP_SpriteParam(h));
		}
	}
}


/*
===============
CL_ClearFlameJunctions

KP-PORT (flamethrower stream/beam effect):
frees every entity's flame-junction chain (see CL_FlameStreamEffects
above). Not decompiled from retail (this port's own centity_t-local
storage has no retail counterpart to decompile in the first place -- see
CL_FlameStreamEffects's header for why storage moved off
entity_state_t) -- this exists purely so cl_main.c's CL_ClearState
doesn't leak every in-flight chain across a level change, when it
memsets cl_entities[] to zero out from under these pointers. Called from
CL_ClearEffects (cl_fx.c), matching the pattern of
CL_ClearDropletEmitters.
===============
*/
void CL_ClearFlameJunctions (void)
{
	int			i;
	flamejunc_t	*node, *next;

	for (i = 0; i < MAX_EDICTS; i++)
	{
		for (node = cl_entities[i].flame_junc_head; node; node = next)
		{
			next = node->next;
			free (node);
		}
		cl_entities[i].flame_junc_head = NULL;
		cl_entities[i].flame_broken = false;
		cl_entities[i].flame_last_time = 0;
		for (node = cl_entities[i].flameshoot_head; node; node = next)
		{
			next = node->next;
			free (node);
		}
		cl_entities[i].flameshoot_head = NULL;
		cl_entities[i].flameshoot_broken = false;
		cl_entities[i].flameshoot_last = cl_entities[i].flameshoot_prev = 0;
	}
}

/*
===============
CL_GenericParticleEffect
===============
*/
void CL_GenericParticleEffect (vec3_t org, vec3_t dir, int color, int count, int numcolors, int dirspread, float alphavel)
{
	int			i, j;
	cparticle_t	*p;
	float		d;

	for (i=0 ; i<count ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		if (numcolors > 1)
			p->color = color + (rand() & numcolors);
		else
			p->color = color;

		d = rand() & dirspread;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand()&7)-4) + d*dir[j];
			p->vel[j] = crand()*20;
		}

		p->accel[0] = p->accel[1] = 0;
		p->accel[2] = -PARTICLE_GRAVITY;
//		VectorCopy (accel, p->accel);
		p->alpha = 1.0;

		p->alphavel = -1.0 / (0.5 + frand()*alphavel);
//		p->alphavel = alphavel;
	}
}

/*
===============
CL_BubbleTrail2 (lets you control the # of bubbles by setting the distance between the spawns)

===============
*/
void CL_BubbleTrail2 (vec3_t start, vec3_t end, int dist)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			i, j;
	cparticle_t	*p;
	float		dec;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	dec = dist;
	VectorScale (vec, dec, vec);

	for (i=0 ; i<len ; i+=dec)
	{
		if (!free_particles)
			return;

		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		VectorClear (p->accel);
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = -1.0 / (1+frand()*0.1);
		p->color = 4 + (rand()&7);
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = move[j] + crand()*2;
			p->vel[j] = crand()*10;
		}
		p->org[2] -= 4;
//		p->vel[2] += 6;
		p->vel[2] += 20;

		VectorAdd (move, vec, move);
	}
}

//#define CORKSCREW		1
//#define DOUBLE_SCREW	1
#define	RINGS		1
//#define	SPRAY		1

#ifdef CORKSCREW
void CL_Heatbeam (vec3_t start, vec3_t end)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			j,k;
	cparticle_t	*p;
	vec3_t		right, up;
	int			i;
	float		d, c, s;
	vec3_t		dir;
	float		ltime;
	float		step = 5.0;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

//	MakeNormalVectors (vec, right, up);
	VectorCopy (cl.v_right, right);
	VectorCopy (cl.v_up, up);
	VectorMA (move, -1, right, move);
	VectorMA (move, -1, up, move);

	VectorScale (vec, step, vec);
	ltime = (float) cl.time/1000.0;

//	for (i=0 ; i<len ; i++)
	for (i=0 ; i<len ; i+=step)
	{
		d = i * 0.1 - fmod(ltime,16.0)*M_PI;
		c = cos(d)/1.75;
		s = sin(d)/1.75;
#ifdef DOUBLE_SCREW		
		for (k=-1; k<2; k+=2)
		{
#else
		k=1;
#endif
			if (!free_particles)
				return;

			p = free_particles;
			free_particles = p->next;
			p->next = active_particles;
			active_particles = p;
			
			p->time = cl.time;
			VectorClear (p->accel);

			p->alpha = 0.5;
	//		p->alphavel = -1.0 / (1+frand()*0.2);
			// only last one frame!
			p->alphavel = INSTANT_PARTICLE;
	//		p->color = 0x74 + (rand()&7);
//			p->color = 223 - (rand()&7);
			p->color = 223;
//			p->color = 240;

			// trim it so it looks like it's starting at the origin
			if (i < 10)
			{
				VectorScale (right, c*(i/10.0)*k, dir);
				VectorMA (dir, s*(i/10.0)*k, up, dir);
			}
			else
			{
				VectorScale (right, c*k, dir);
				VectorMA (dir, s*k, up, dir);
			}
			
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = move[j] + dir[j]*3;
	//			p->vel[j] = dir[j]*6;
				p->vel[j] = 0;
			}
#ifdef DOUBLE_SCREW
		}
#endif
		VectorAdd (move, vec, move);
	}
}
#endif
#ifdef RINGS
//void CL_Heatbeam (vec3_t start, vec3_t end)
void CL_Heatbeam (vec3_t start, vec3_t forward)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			j;
	cparticle_t	*p;
	vec3_t		right, up;
	int			i;
	float		c, s;
	vec3_t		dir;
	float		ltime;
	float		step = 32.0, rstep;
	float		start_pt;
	float		rot;
	float		variance;
	vec3_t		end;

	VectorMA (start, 4096, forward, end);

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	// FIXME - pmm - these might end up using old values?
//	MakeNormalVectors (vec, right, up);
	VectorCopy (cl.v_right, right);
	VectorCopy (cl.v_up, up);
	if (1)	// Kingpin: GL only (was vidref_val == VIDREF_GL)
	{ // GL mode
		VectorMA (move, -0.5, right, move);
		VectorMA (move, -0.5, up, move);
	}
	// otherwise assume SOFT

	ltime = (float) cl.time/1000.0;
	start_pt = fmod(ltime*96.0,step);
	VectorMA (move, start_pt, vec, move);

	VectorScale (vec, step, vec);

//	Com_Printf ("%f\n", ltime);
	rstep = M_PI/10.0;
	for (i=start_pt ; i<len ; i+=step)
	{
		if (i>step*5) // don't bother after the 5th ring
			break;

		for (rot = 0; rot < M_PI*2; rot += rstep)
		{

			if (!free_particles)
				return;

			p = free_particles;
			free_particles = p->next;
			p->next = active_particles;
			active_particles = p;
			
			p->time = cl.time;
			VectorClear (p->accel);
//			rot+= fmod(ltime, 12.0)*M_PI;
//			c = cos(rot)/2.0;
//			s = sin(rot)/2.0;
//			variance = 0.4 + ((float)rand()/(float)RAND_MAX) *0.2;
			variance = 0.5;
			c = cos(rot)*variance;
			s = sin(rot)*variance;
			
			// trim it so it looks like it's starting at the origin
			if (i < 10)
			{
				VectorScale (right, c*(i/10.0), dir);
				VectorMA (dir, s*(i/10.0), up, dir);
			}
			else
			{
				VectorScale (right, c, dir);
				VectorMA (dir, s, up, dir);
			}
		
			p->alpha = 0.5;
	//		p->alphavel = -1.0 / (1+frand()*0.2);
			p->alphavel = -1000.0;
	//		p->color = 0x74 + (rand()&7);
			p->color = 223 - (rand()&7);
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = move[j] + dir[j]*3;
	//			p->vel[j] = dir[j]*6;
				p->vel[j] = 0;
			}
		}
		VectorAdd (move, vec, move);
	}
}
#endif
#ifdef SPRAY
void CL_Heatbeam (vec3_t start, vec3_t end)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			j;
	cparticle_t	*p;
	vec3_t		forward, right, up;
	int			i;
	float		d, c, s;
	vec3_t		dir;
	float		ltime;
	float		step = 32.0, rstep;
	float		start_pt;
	float		rot;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

//	MakeNormalVectors (vec, right, up);
	VectorCopy (cl.v_forward, forward);
	VectorCopy (cl.v_right, right);
	VectorCopy (cl.v_up, up);
	VectorMA (move, -0.5, right, move);
	VectorMA (move, -0.5, up, move);

	for (i=0; i<8; i++)
	{
		if (!free_particles)
			return;

		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		
		p->time = cl.time;
		VectorClear (p->accel);
		
		d = crand()*M_PI;
		c = cos(d)*30;
		s = sin(d)*30;

		p->alpha = 1.0;
		p->alphavel = -5.0 / (1+frand());
		p->color = 223 - (rand()&7);

		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = move[j];
		}
		VectorScale (vec, 450, p->vel);
		VectorMA (p->vel, c, right, p->vel);
		VectorMA (p->vel, s, up, p->vel);
	}
/*

	ltime = (float) cl.time/1000.0;
	start_pt = fmod(ltime*16.0,step);
	VectorMA (move, start_pt, vec, move);

	VectorScale (vec, step, vec);

//	Com_Printf ("%f\n", ltime);
	rstep = M_PI/12.0;
	for (i=start_pt ; i<len ; i+=step)
	{
		if (i>step*5) // don't bother after the 5th ring
			break;

		for (rot = 0; rot < M_PI*2; rot += rstep)
		{
			if (!free_particles)
				return;

			p = free_particles;
			free_particles = p->next;
			p->next = active_particles;
			active_particles = p;
			
			p->time = cl.time;
			VectorClear (p->accel);
//			rot+= fmod(ltime, 12.0)*M_PI;
//			c = cos(rot)/2.0;
//			s = sin(rot)/2.0;
			c = cos(rot)/1.5;
			s = sin(rot)/1.5;
			
			// trim it so it looks like it's starting at the origin
			if (i < 10)
			{
				VectorScale (right, c*(i/10.0), dir);
				VectorMA (dir, s*(i/10.0), up, dir);
			}
			else
			{
				VectorScale (right, c, dir);
				VectorMA (dir, s, up, dir);
			}
		
			p->alpha = 0.5;
	//		p->alphavel = -1.0 / (1+frand()*0.2);
			p->alphavel = -1000.0;
	//		p->color = 0x74 + (rand()&7);
			p->color = 223 - (rand()&7);
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = move[j] + dir[j]*3;
	//			p->vel[j] = dir[j]*6;
				p->vel[j] = 0;
			}
		}
		VectorAdd (move, vec, move);
	}
*/
}
#endif

/*
===============
CL_ParticleSteamEffect

Puffs with velocity along direction, with some randomness thrown in
===============
*/
void CL_ParticleSteamEffect (vec3_t org, vec3_t dir, int color, int count, int magnitude)
{
	int			i, j;
	cparticle_t	*p;
	float		d;
	vec3_t		r, u;

//	vectoangles2 (dir, angle_dir);
//	AngleVectors (angle_dir, f, r, u);

	MakeNormalVectors (dir, r, u);

	for (i=0 ; i<count ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		p->color = color + (rand()&7);

		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + magnitude*0.1*crand();
//			p->vel[j] = dir[j]*magnitude;
		}
		VectorScale (dir, magnitude, p->vel);
		d = crand()*magnitude/3;
		VectorMA (p->vel, d, r, p->vel);
		d = crand()*magnitude/3;
		VectorMA (p->vel, d, u, p->vel);

		p->accel[0] = p->accel[1] = 0;
		p->accel[2] = -PARTICLE_GRAVITY/2;
		p->alpha = 1.0;

		p->alphavel = -1.0 / (0.5 + frand()*0.3);
	}
}

void CL_ParticleSteamEffect2 (cl_sustain_t *self)
//vec3_t org, vec3_t dir, int color, int count, int magnitude)
{
	int			i, j;
	cparticle_t	*p;
	float		d;
	vec3_t		r, u;
	vec3_t		dir;

//	vectoangles2 (dir, angle_dir);
//	AngleVectors (angle_dir, f, r, u);

	VectorCopy (self->dir, dir);
	MakeNormalVectors (dir, r, u);

	for (i=0 ; i<self->count ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		p->color = self->color + (rand()&7);

		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = self->org[j] + self->magnitude*0.1*crand();
//			p->vel[j] = dir[j]*magnitude;
		}
		VectorScale (dir, self->magnitude, p->vel);
		d = crand()*self->magnitude/3;
		VectorMA (p->vel, d, r, p->vel);
		d = crand()*self->magnitude/3;
		VectorMA (p->vel, d, u, p->vel);

		p->accel[0] = p->accel[1] = 0;
		p->accel[2] = -PARTICLE_GRAVITY/2;
		p->alpha = 1.0;

		p->alphavel = -1.0 / (0.5 + frand()*0.3);
	}
	self->nextthink += self->thinkinterval;
}

/*
===============
CL_TrackerTrail
===============
*/
void CL_TrackerTrail (vec3_t start, vec3_t end, int particleColor)
{
	vec3_t		move;
	vec3_t		vec;
	vec3_t		forward,right,up,angle_dir;
	float		len;
	int			j;
	cparticle_t	*p;
	int			dec;
	float		dist;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	VectorCopy(vec, forward);
	vectoangles2 (forward, angle_dir);
	AngleVectors (angle_dir, forward, right, up);

	dec = 3;
	VectorScale (vec, 3, vec);

	// FIXME: this is a really silly way to have a loop
	while (len > 0)
	{
		len -= dec;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = -2.0;
		p->color = particleColor;
		dist = DotProduct(move, forward);
		VectorMA(move, 8 * cos(dist), up, p->org);
		for (j=0 ; j<3 ; j++)
		{
//			p->org[j] = move[j] + crand();
			p->vel[j] = 0;
			p->accel[j] = 0;
		}
		p->vel[2] = 5;

		VectorAdd (move, vec, move);
	}
}

void CL_Tracker_Shell(vec3_t origin)
{
	vec3_t			dir;
	int				i;
	cparticle_t		*p;

	for(i=0;i<300;i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = INSTANT_PARTICLE;
		p->color = 0;

		dir[0] = crand();
		dir[1] = crand();
		dir[2] = crand();
		VectorNormalize(dir);
	
		VectorMA(origin, 40, dir, p->org);
	}
}

void CL_MonsterPlasma_Shell(vec3_t origin)
{
	vec3_t			dir;
	int				i;
	cparticle_t		*p;

	for(i=0;i<40;i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = INSTANT_PARTICLE;
		p->color = 0xe0;

		dir[0] = crand();
		dir[1] = crand();
		dir[2] = crand();
		VectorNormalize(dir);
	
		VectorMA(origin, 10, dir, p->org);
//		VectorMA(origin, 10*(((rand () & 0x7fff) / ((float)0x7fff))), dir, p->org);
	}
}

void CL_Widowbeamout (cl_sustain_t *self)
{
	vec3_t			dir;
	int				i;
	cparticle_t		*p;
	static int colortable[4] = {2*8,13*8,21*8,18*8};
	float			ratio;

	ratio = 1.0 - (((float)self->endtime - (float)cl.time)/2100.0);

	for(i=0;i<300;i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = INSTANT_PARTICLE;
		p->color = colortable[rand()&3];

		dir[0] = crand();
		dir[1] = crand();
		dir[2] = crand();
		VectorNormalize(dir);
	
		VectorMA(self->org, (45.0 * ratio), dir, p->org);
//		VectorMA(origin, 10*(((rand () & 0x7fff) / ((float)0x7fff))), dir, p->org);
	}
}

void CL_Nukeblast (cl_sustain_t *self)
{
	vec3_t			dir;
	int				i;
	cparticle_t		*p;
	static int colortable[4] = {110, 112, 114, 116};
	float			ratio;

	ratio = 1.0 - (((float)self->endtime - (float)cl.time)/1000.0);

	for(i=0;i<700;i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = INSTANT_PARTICLE;
		p->color = colortable[rand()&3];

		dir[0] = crand();
		dir[1] = crand();
		dir[2] = crand();
		VectorNormalize(dir);
	
		VectorMA(self->org, (200.0 * ratio), dir, p->org);
//		VectorMA(origin, 10*(((rand () & 0x7fff) / ((float)0x7fff))), dir, p->org);
	}
}

void CL_WidowSplash (vec3_t org)
{
	static int colortable[4] = {2*8,13*8,21*8,18*8};
	int			i;
	cparticle_t	*p;
	vec3_t		dir;

	for (i=0 ; i<256 ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		p->color = colortable[rand()&3];

		dir[0] = crand();
		dir[1] = crand();
		dir[2] = crand();
		VectorNormalize(dir);
		VectorMA(org, 45.0, dir, p->org);
		VectorMA(vec3_origin, 40.0, dir, p->vel);

		p->accel[0] = p->accel[1] = 0;
		p->alpha = 1.0;

		p->alphavel = -0.8 / (0.5 + frand()*0.3);
	}

}

void CL_Tracker_Explode(vec3_t	origin)
{
	vec3_t			dir, backdir;
	int				i;
	cparticle_t		*p;

	for(i=0;i<300;i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = -1.0;
		p->color = 0;

		dir[0] = crand();
		dir[1] = crand();
		dir[2] = crand();
		VectorNormalize(dir);
		VectorScale(dir, -1, backdir);
	
		VectorMA(origin, 64, dir, p->org);
		VectorScale(backdir, 64, p->vel);
	}
	
}

/*
===============
CL_TagTrail

===============
*/
void CL_TagTrail (vec3_t start, vec3_t end, float color)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			j;
	cparticle_t	*p;
	int			dec;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	dec = 5;
	VectorScale (vec, 5, vec);

	while (len >= 0)
	{
		len -= dec;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = -1.0 / (0.8+frand()*0.2);
		p->color = color;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = move[j] + crand()*16;
			p->vel[j] = crand()*5;
			p->accel[j] = 0;
		}

		VectorAdd (move, vec, move);
	}
}

/*
===============
CL_ColorExplosionParticles
===============
*/
void CL_ColorExplosionParticles (vec3_t org, int color, int run)
{
	int			i, j;
	cparticle_t	*p;

	for (i=0 ; i<128 ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		p->color = color + (rand() % run);

		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand()%32)-16);
			p->vel[j] = (rand()%256)-128;
		}

		p->accel[0] = p->accel[1] = 0;
		p->accel[2] = -PARTICLE_GRAVITY;
		p->alpha = 1.0;

		p->alphavel = -0.4 / (0.6 + frand()*0.2);
	}
}

/*
===============
CL_ParticleSmokeEffect - like the steam effect, but unaffected by gravity
===============
*/
void CL_ParticleSmokeEffect (vec3_t org, vec3_t dir, int color, int count, int magnitude)
{
	int			i, j;
	cparticle_t	*p;
	float		d;
	vec3_t		r, u;

	MakeNormalVectors (dir, r, u);

	for (i=0 ; i<count ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		p->color = color + (rand()&7);

		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + magnitude*0.1*crand();
//			p->vel[j] = dir[j]*magnitude;
		}
		VectorScale (dir, magnitude, p->vel);
		d = crand()*magnitude/3;
		VectorMA (p->vel, d, r, p->vel);
		d = crand()*magnitude/3;
		VectorMA (p->vel, d, u, p->vel);

		p->accel[0] = p->accel[1] = p->accel[2] = 0;
		p->alpha = 1.0;

		p->alphavel = -1.0 / (0.5 + frand()*0.3);
	}
}

/*
===============
CL_BlasterParticles2

Wall impact puffs (Green)
===============
*/
void CL_BlasterParticles2 (vec3_t org, vec3_t dir, unsigned int color)
{
	int			i, j;
	cparticle_t	*p;
	float		d;
	int			count;

	count = 40;
	for (i=0 ; i<count ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = cl.time;
		p->color = color + (rand()&7);

		d = rand()&15;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand()&7)-4) + d*dir[j];
			p->vel[j] = dir[j] * 30 + crand()*40;
		}

		p->accel[0] = p->accel[1] = 0;
		p->accel[2] = -PARTICLE_GRAVITY;
		p->alpha = 1.0;

		p->alphavel = -1.0 / (0.5 + frand()*0.3);
	}
}

/*
===============
CL_BlasterTrail2

Green!
===============
*/
void CL_BlasterTrail2 (vec3_t start, vec3_t end)
{
	vec3_t		move;
	vec3_t		vec;
	float		len;
	int			j;
	cparticle_t	*p;
	int			dec;

	VectorCopy (start, move);
	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);

	dec = 5;
	VectorScale (vec, 5, vec);

	// FIXME: this is a really silly way to have a loop
	while (len > 0)
	{
		len -= dec;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		VectorClear (p->accel);
		
		p->time = cl.time;

		p->alpha = 1.0;
		p->alphavel = -1.0 / (0.3+frand()*0.2);
		p->color = 0xd0;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = move[j] + crand();
			p->vel[j] = crand()*5;
			p->accel[j] = 0;
		}

		VectorAdd (move, vec, move);
	}
}
