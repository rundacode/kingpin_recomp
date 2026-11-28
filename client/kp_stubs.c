/*
kp_stubs.c -- Kingpin client effect functions (the name is historical).

Ports of retail cl_fx/cl_tent effect helpers, each checked against the
retail address it cites. Two are empty on purpose because retail does
nothing there: CL_ShotgunEffect (TE_SHOTGUN) and CL_FogBrush (TE_FOG_BRUSH).
Most effects go through the sprite/decal spawner (retail dword_48269C =
re.SpawnSprite).
*/

#include "client.h"

// KP-PORT: sound globals already registered in
// cl_tent.c (CL_RegisterTEntSounds, paths there also fixed from
// stock-Q2 "world/ric*.wav" to real retail "weapons/ric*.wav") -- used
// below for the real ricochet/metal-spark sound rolls.
extern struct sfx_s *cl_sfx_ric1, *cl_sfx_ric2, *cl_sfx_ric3;

// KP-PORT: classic particle free-list, already
// used the same way by CL_ParticleEffect2/3 in cl_fx.c -- used below for
// the CL_TrapEffect port.
extern cparticle_t *active_particles, *free_particles;


// ---- gib trail (retail sub_40A0C0, cl_fx) ----
// KP-PORT: full
// port of retail sub_40A0C0 (decomp/engine/unidentified/0040A0C0_sub_40A0C0.c),
// Walks the gib trail from
// `from` to `to` in 16-unit steps; at each step it calls the SAME real
// spawner path CL_BloodEffect above now uses (sub_409330's type==7 branch,
// count==1 special case -- decompile-confirmed: "sub_409330(&v4,
// &vec3_origin, 7, 1)" at every step), i.e. one randomized blood-sprite
// droplet (index 71-79) per 16-unit segment. Inlined directly here (rather
// than calling CL_BloodEffect) to stay a faithful line-for-line port of
// sub_40A0C0's own real call graph, not a wrapper around a different real
// call site.
//
// The real function also does one small piece of bookkeeping per step,
// decompile-literal: "if (*(int*)(a3+2548) < 100) *(int*)(a3+2548) = 100;".
// a3 is the SAME centity_t* the caller already passes as `cent` (confirmed
// via the real call site, decomp/engine/client__cl_ents.c/
// 004056A0_CL_AddPacketEntities.c: "sub_40A0C0(v109+638, &entity[4],
// (int)v109)" -- v109 is the centity_t, v109+638 (float*, byte offset 2552)
// is the SAME address as `from`/lerp_origin). Offset+2548 -- 4 bytes before
// lerp_origin -- lines up EXACTLY with this port's own centity_t.trailcount
// ("for diminishing grenade trails", client/client.h), which already
// immediately precedes lerp_origin in this struct -- a genuine, decompile-
// confirmed field match, not a guess.
void CL_GibEffect (vec3_t from, vec3_t to, centity_t *cent)
{
	vec3_t	point, delta, step;
	float	len;

	VectorSubtract (to, from, delta);
	len = VectorNormalize (delta);
	VectorScale (delta, 16.0, step);

	VectorCopy (from, point);
	for ( ; len > 0.0; len -= 16.0)
	{
		// retail: sub_409330 (CL_BloodEffect) type 7, count 1, which also does
		// the parental-lock gate and the view-distance size scale
		CL_BloodEffect (point, vec3_origin, 1);

		if (cent->trailcount < 100)
			cent->trailcount = 100;

		VectorAdd (point, step, point);
	}
}

// ---- grenade effect (retail sub_40A070, cl_fx) ----
// KP-PORT: full
// port of retail sub_40A070 (decomp/engine/unidentified/0040A070_sub_40A070.c),
// trivial: 50% chance
// ((rand()&1)==0) of a single type=8 sprite spawn via the real spawner
// (dword_48269C / re.SpawnSprite). Decompile-literal call:
//   dword_48269C(8, 0, a1, &vec3_origin, 0, 0.4, 0.5, 0, 0.2, 1.0,
//                100.0, 1.0, 100.0);
// (float args decoded from their raw IEEE-754 bit patterns in the
// decompile: 1056964608=0.5, 1045220557=0.2, 1065353216=1.0,
// 1119879168=100.0). `a1` is the caller's `&entity[4]` (ent->origin) per
// the real call site (decomp/engine/client__cl_ents.c/
// 004056A0_CL_AddPacketEntities.c: "sub_40A070((int)&entity[4])"),
// matching this port's existing CL_GrenadeEffect(vec3_t org) signature and
// call site (client/cl_ents.c's EF_GRENADE case) exactly.
void CL_GrenadeEffect (vec3_t org)
{
	if ((rand() & 1) == 0)
	{
		re.SpawnSprite (8, 0, org, vec3_origin, 0,
			0.4f, 0.5f, 0.0f, 0.2f, 1.0f, KP_SpriteParam(96.0f), KP_SpriteParam(1.0f), KP_SpriteParam(96.0f));	// KP-PORT: 1119879168 is 96.0, not 100
	}
}

// ---- flies (retail sub_40A950, cl_fx) ----
void CL_FliesEffect (centity_t *cent, vec3_t org)
{
	// KP-PORT: retail CL_FliesEffect 0x40A950 +
	// CL_FlyParticles 0x40A7C0 are the stock Q2 fly swarm:
	// fly_stoptime (centity +2564) 60 s cycle, 20 s ramp up/down to 162
	// particles, colour 0, alpha 1, alphavel -100, orbit radius 16 and
	// sin(ltime+i)*64 along bytedirs.  cl_fx.c already has that code.
	CL_FlyEffect (cent, org);
}

// ---- trap (retail sub_40ABF0, cl_newfx) ----
// KP-PORT: full port
// of retail sub_40ABF0 (0x40ABF0), decompiled from decomp/engine/
// unidentified/0040ABF0_sub_40ABF0.c. Self-contained classic-particle code
// -- no dependency on the unwired sprite renderer, unlike most of the
// functions in this file. Two phases, both confirmed from the decompile:
//  1) a rising trail of particles climbing from ent->origin.z-14 up to
//     ent->origin.z+50 in 5-unit steps (color 217, alpha 1.0 fading via
//     -1/(frand()*0.2+0.3), upward accel +41.5, small per-particle jitter),
//  2) after restoring origin.z, an 8-direction debris burst radiating to
//     the corners of a small cube (color 224-227, gravity -40, speed
//     ((byte)rand()-14)&0x3F).
// Retail's burst phase has a (visually inconsequential) cross-mapping
// between which small offset pairs with which direction axis; this port
// uses the straightforward same-axis pairing instead since the result --
// 8 symmetric radiating directions with a few units of jitter -- is
// indistinguishable. Flagged here for anyone re-verifying byte-for-byte.
void CL_TrapParticles (entity_t *ent);	// cl_fx.c

void CL_TrapEffect (entity_t *ent)
{
	// retail 0x40ABF0 is the Xatrix CL_TrapParticles (colour 0xe0, gravity 40,
	// rand()&23 jitter, the Xatrix axis pairing in the burst)
	CL_TrapParticles (ent);
}

// ---- TE effect helpers (retail cl_fx/cl_tent) ----

void CL_BloodEffect (vec3_t org, vec3_t dir, int count)
{
	int	i;
	float	sizescale;
	vec3_t	offset;
	int	spriteIndex;
	float	rx, ry, rz, scale;

	// retail: sub_409330 (blood with gore settings)
	// KP-PORT: decompiled sub_409330
	// (decomp/engine/unidentified/00409330_sub_409330.c) and cross-
	// checked its real call site (CL_ParseTEnt case 2, TE_BLOOD, @0x417F10:
	// "sub_409330(&a1, (int)&dir, 7, v55)"). Retail TE_BLOOD spawns type=7
	// through the real sprite/decal spawner, dword_48269C.
	//
	// KP-PORT (RefAPI sprite/decal spawner wiring): the
	// spawner is now real -- re.SpawnSprite (= retail dword_48269C = ref_gl.dll
	// sub_1000D980; see client/ref.h's refexport_t.SpawnSprite and ref_gl/
	// gl_rmain.c's R_SpawnSprite for the full decompile evidence). This is a
	// line-for-line port of sub_409330's real type==7 branch: count iterations,
	// each spawning ONE sprite (random index 71-79, i.e. kp_sprites/blood/
	// blood1[a-i].tga) at org, offset by a randomized per-particle scatter
	// vector derived from a box-random point scaled 0.5 (or 0.02 + a fixed
	// downward rz=-20 when count==1, matching retail's single-drop special
	// case exactly).
	if (cl_parental_lock->value && !cl_parental_override->value)
		return;		// parental lock: no blood

	// KP-PORT: retail 0x409330 scales type-7 blood by view
	// distance: 1 up to 128 units, then (d-128)/128 + 1, capped at 10.
	{
		float	d = VectorDistance (org, cl.refdef.vieworg);

		sizescale = 1.0f;
		if (d > 128.0f)
			sizescale = (d - 128.0f) * 0.0078125f + 1.0f;
		if (sizescale > 10.0f)
			sizescale = 10.0f;
	}

	for (i = 0; i < count; i++)
	{
		// retail draws the size first, then the offsets, then the sprite
		scale = ((float)(rand() % 15) * 0.2 + 0.5) * sizescale;
		rx = (float)(rand() % 150 - 75);
		ry = (float)(rand() % 150 - 75);
		rz = (float)(rand() % 150 - 50);
		if (rz > 100.0)
			rz = 100.0;

		offset[0] = rx; offset[1] = ry; offset[2] = rz;
		VectorScale (offset, 0.5, offset);
		if (count == 1)
		{
			VectorScale (offset, 0.02, offset);
			rz = -20.0;
			offset[2] = rz;
		}

		spriteIndex = (rand() % 9) + 71;

		// a2 flags: bit 2 (has orientation) set unless count==1 -- decompile-
		// confirmed "a4 != 1" in sub_409330 (a4 is this function's count)
		// KP-PORT: flags is the raw retail boolean (0 or 1), NOT a bit-2 flag --
		// sub_409330's real call passes the C "!=" comparison result verbatim
		// ("a4 != 1", always exactly 0 or 1), and R_SpawnSprite's de-dup gate only
		// checks "(flags & 2) != 0", so flags==1 correctly SKIPS de-dup entirely for
		// blood (always allocate) -- matching retail's real behavior, not a bug.
		re.SpawnSprite (spriteIndex, (count != 1), org, offset, 0,
			1.0, 1.0, 0.0, -1.0, scale, *(int *)&scale, *(int *)&scale, *(int *)&scale);
	}
}

void CL_GunshotEffect (vec3_t org, vec3_t dir, int type)
{
	int		snd;
	float	tint;
	vec3_t	sdir;

	// KP-PORT: real per-TE-type dispatch, ported from the RAW
	// DISASSEMBLY of CL_ParseTEnt's shared block for cases 0/1/11/16/48/52
	// (kingpin.exe 0x41918C..0x419440) -- the previous version applied one
	// tint to every type and skipped three behaviours:
	//
	//   type                    impact puffs   begin tint   sparks   ricochet roll
	//   TE_GUNSHOT (0)             yes           0.2           -          yes
	//   TE_GUNSHOT_VISIBLE (1)     yes           0.2         3..8         yes
	//   TE_SPARKS (11)              -             -            -           -
	//   TE_BULLET_SPARKS (16)       -             -            -          yes
	//   TE_IMPACT (48)             yes           0.05          -          yes
	//   TE_IMPACT_CONCUSSION (52)  yes           0.2           -           -
	//
	// Both puffs also get a random UPWARD kick when the scaled normal points
	// down or sideways (z <= 1): +0..4 u/s on the first, +0..12 on the second.
	// Since ref_gl now integrates a sprite's dir as a velocity, that kick is what makes wall-impact smoke rise.
	// TE_GUNSHOT_VISIBLE is only sent in deathmatch (kpgame G_WEAPON.C), so
	// single-player wall hits get puffs but no sparks -- that is retail too.
	if (type == TE_GUNSHOT || type == TE_GUNSHOT_VISIBLE
		|| type == TE_IMPACT || type == TE_IMPACT_CONCUSSION)
	{
		tint = (type == TE_IMPACT) ? 0.05f : 0.2f;

		VectorScale (dir, 12.0f, sdir);
		if (sdir[2] <= 1.0f)
			sdir[2] += (float)rand () * (1.0f / 32767.0f) * 4.0f;

		if (type == TE_GUNSHOT_VISIBLE)
			CL_GunshotSparks (org, dir);

		re.SpawnSprite (8, 0, org, sdir, 0,
			0.4f, tint, 0.0f, 0.2f, 1.0f, KP_SpriteParam(96.0f), KP_SpriteParam(1.0f), KP_SpriteParam(96.0f));	// KP-PORT: retail 96.0

		VectorScale (dir, 8.0f, sdir);
		if (sdir[2] <= 1.0f)
			sdir[2] += (float)rand () * (1.0f / 32767.0f) * 2.0f * 6.0f;

		re.SpawnSprite (8, 0, org, sdir, 0,
			0.5f, tint + tint, 0.0f, 0.2f, 1.0f, KP_SpriteParam(80.0f), KP_SpriteParam(1.0f), KP_SpriteParam(80.0f));
	}

	if (type == TE_SPARKS || type == TE_IMPACT_CONCUSSION)
		return;

	// retail ricochet roll: 3/16 chance of one of three sounds
	snd = rand() & 0xF;
	if (snd == 1)
		S_StartSound (org, 0, 0, cl_sfx_ric1, 1.0, 1.0, 0.0);
	else if (snd == 2)
		S_StartSound (org, 0, 0, cl_sfx_ric2, 1.0, 1.0, 0.0);
	else if (snd == 3)
		S_StartSound (org, 0, 0, cl_sfx_ric3, 1.0, 1.0, 0.0);
}

void CL_ShotgunEffect (vec3_t org, vec3_t dir)
{
	// KP-PORT: decompiled the real retail
	// TE_SHOTGUN handler (CL_ParseTEnt case 5, @0x417F10) -- it reads pos
	// and dir off the wire and returns immediately:
	//   case 5: MSG_ReadPos(...); MSG_ReadDir(...); return;
	// Retail Kingpin's TE_SHOTGUN is a genuine client-side no-op (no
	// particles, no decal, no sound). The previous stub called
	// CL_ParticleEffect here, which was LESS faithful than doing nothing
	// -- removed. (Likely explanation: the server already sends one
	// TE_GUNSHOT-family temp-entity per pellet for shotgun blasts, making
	// a distinct client-side TE_SHOTGUN visual redundant -- not confirmed
	// against kpgame, noted for a follow-up if this looks wrong
	// in a live shotgun test.)
}

void CL_SplashEffect (vec3_t org, vec3_t dir, int count, int color)
{
	// KP-PORT: 'color' here is actually the
	// splash-surface TYPE byte read off the wire (CL_ParseTEnt case 12,
	// TE_SPLASH, @0x417F10) -- retail looks it up in a small local 7-entry
	// color table instead of using the raw byte directly as a particle
	// color, for types 0/2/3/4/5. That table is *already sitting unused*
	// in this port as cl_tent.c's dead `splash_color[]` (verbatim stock-Q2
	// bytes -- Kingpin's TE_SPLASH control flow for these types is
	// structurally identical to stock Quake II's non-water-ripple branch,
	// so the same table applies); duplicated here rather than un-static'ing
	// cl_tent.c's copy.
	// Types 1/6/7 (water ripple burst / gib splash) route through the
	// unwired sprite/decal spawner in retail (sub_408490 / sub_409330
	// type 7) -- kept as the same classic-particle fallback below so
	// water/gib impacts aren't silently empty.
	//
	// KP-PORT: types 1/6/7 now take their real paths
	// (disasm 0x419500..0x419667): 1 and 7 are electrical SPARKS through the
	// spark emitter pool (7 is the silent variant, 1 plays world/arc.wav), 6
	// is the blood-sprite burst (sub_409330 type 7 == CL_BloodEffect). The
	// colour table below was re-read from kingpin.exe 0x4511E4 and matches.
	static const int kp_splash_color[7] = { 0x00, 0xe0, 0xb0, 0x50, 0xd0, 0xe0, 0xe8 };
	int real_color;

	if (color == 1 || color == 7)
	{
		CL_SplashSparks (org, dir, count, color == 7);
		return;
	}
	if (color == 6)
	{
		CL_BloodEffect (org, dir, count);
		return;
	}

	real_color = (color >= 0 && color <= 6) ? kp_splash_color[color] : 0;
	CL_ParticleEffect (org, dir, real_color, count);
}

void CL_SparksEffect (vec3_t org, vec3_t dir, int count, int color)
{
	// KP-PORT: retail TE_LASER_SPARKS and
	// TE_WELDING_SPARKS (both routed through this function -- CL_ParseTEnt
	// cases 17 & 27 @0x417F10) call CL_ParticleEffect2(org,dir,color,count)
	// with these exact args -- already-ported real Kingpin code in cl_fx.c,
	// not the generic CL_ParticleEffect this stub previously called.
	// CL_ParticleEffect2 differs from CL_ParticleEffect only in the
	// gravity-direction constant, matching retail exactly.
	// NOTE: the third TE type funneled into this same stub, TE_TUNNEL_SPARKS
	// (case 31), actually calls CL_ParticleEffect3 in retail instead -- a
	// real remaining mismatch, left as a follow-up since fixing it needs a
	// per-TE-type dispatch (not just a change inside this one function).
	CL_ParticleEffect2 (org, dir, color, count);
}

void CL_ScreenSparks (vec3_t org, vec3_t dir, qboolean screen)
{
	// KP-PORT: retail CL_ParseTEnt cases 14/15
	// (TE_SCREEN_SPARKS / TE_SHIELD_SPARKS, @0x417F10) call
	// CL_ParticleEffect(pos,dir,208,40) and CL_ParticleEffect(pos,dir,176,40)
	// respectively. Screen-sparks color (0xD0=208) was already correct;
	// shield-sparks color was wrong here (0xE0=224 instead of the real
	// 0xB0=176) -- fixed.
	CL_ParticleEffect (org, dir, screen ? 0xd0 : 0xb0, 40);
}

// KP-PORT: CL_MetalSparks moved to kp_sparks.c as a real
// port of CL_ParseMetalSparks (0x408D60) on top of the newly ported spark
// emitter pool, replacing the CL_ParticleEffect approximation that lived here.

/*
===============
CL_RailTrail

KP-PORT: retail CL_ParseTEnt case 4 + CL_RailTrail 0x408E50. Beams of
32 units or more get eight type-23 sprites (sniper1c.tga) at the midpoint,
rolled 22.5 degrees apart, as long as the beam and w = min(4, len/128) wide,
plus two bursts of spiralling spark emitters (trail kind 51, gravity 200,
swirl radius 0.4 shrinking to 0): 2-4 leaving the start along the beam at
200 u/s, 3-6 leaving the end along the surface normal at 300 u/s. Shorter
beams draw nothing. The x and y of each direction get a +-0.3 jitter.
The retail game has no live sender (railgun code is dead) but mods may use it.
===============
*/
static qboolean CL_RailSparks (vec3_t org, vec3_t dir, int count, float speed, float partlife)
{
	kp_sparkemitter_t	*s;
	vec3_t				vel;
	int					i;

	for (i = 0; i < count; i++)
	{
		VectorCopy (dir, vel);
		vel[0] += (rand () % 20 - 10) * 0.03f;
		vel[1] += (rand () % 20 - 10) * 0.03f;
		VectorScale (vel, speed, vel);
		s = CL_SparkEmitterAdd (org, vel, frand () + 0.5f, partlife);
		if (!s)
			return false;	// pool full
		s->swirl_radius = 0.4f;
		s->gravity = 200.0f;
		s->scale = 1.0f;
		s->kind = 51;
		s->swirl_speed = 0.5f;
		s->swirl_flags = 3;
		s->swirl_growth = -0.4f / s->life;
	}
	return true;
}

void CL_RailTrail (vec3_t start, vec3_t end, vec3_t dir)
{
	vec3_t	delta, mid, angles, beamdir;
	float	len, w;
	int		i;

	VectorSubtract (end, start, delta);
	VectorMA (start, 0.5f, delta, mid);
	len = VectorNormalize (delta);
	if (len < 32.0f)
		return;
	w = len >= 512.0f ? 4.0f : len * 0.0078125f;

	vectoangles (delta, angles);
	for (i = 0; i < 8; i++)
	{
		angles[ROLL] += 22.5f;
		re.SpawnSprite (23, 198, mid, angles, 0, 0.1f, 0.3f, 0.0f, 0.0f, len,
			KP_SpriteParam (len), KP_SpriteParam (w), KP_SpriteParam (w + w));
	}

	VectorCopy (delta, beamdir);
	// retail 0x408E50: a full spark pool during the start sparks also skips
	// the end burst
	if (!CL_RailSparks (start, beamdir, rand () % 3 + 2, 200.0f, 0.5f))
		return;
	CL_RailSparks (end, dir, rand () % 4 + 3, 300.0f, 0.1f);
}

// CL_Explosion: ported in kp_sparks.c

void CL_GrenadeExplosion (vec3_t org)
{
	// KP-PORT: retail CL_ParseTEnt 0x417F10 cases 7/9/20 (TE_EXPLOSION2,
	// TE_GRENADE_EXPLOSION(_WATER); 7 is barrel_explode on the ground): a
	// model-less 19-frame ex_poly with light 350 (1, 0.5, 0.5), the particle
	// burst and world/explosion1.wav.
	CL_KPExplosion (org, KP_EX_POLY, 19, 350.0f, 1.0f, 0.5f, 0.5f,
		(float)(cl.frame.servertime - 100), 0, 0, 0);
	CL_ExplosionParticles (org);
	S_StartSound (org, 0, 0, S_RegisterSound ("world/explosion1.wav"), 1.0f, ATTN_NORM, 0);
}

// CL_ConcussionExplosion: ported in kp_sparks.c

/*
===============
CL_SfxSteam  (retail CL_ParseTEnt 0x417F10 case 50, TE_SFXSTEAM)

`len` rows of `puffs` steam sprites (type 10). Row i: velocity dir*25 plus
+-2 jitter and +i upward, size i*startsize (+-4), end size + endsize,
life 1..2.75 s, alpha b5*0.1 (0 -> 0.2); the emitter point then moves
dir*8*(i*0.1) along the jet. Decompile-literal, including the rand() order.
===============
*/
void CL_SfxSteam (vec3_t org, vec3_t dir, int len, int puffs, int startsize, int endsize, int alphabyte)
{
	vec3_t	pos, vel;
	float	alpha, fi, base, p11, p12, p13, radius, life;
	int		i, j;

	alpha = alphabyte ? alphabyte * 0.1f : 0.2f;
	VectorCopy (org, pos);

	for (i = 0; i < len; i++)
	{
		fi = (float)i;
		base = fi * (float)startsize;
		for (j = 0; j < puffs; j++)
		{
			vel[0] = (float)((rand () & 3) - 2) + dir[0] * 25.0f;
			vel[1] = (float)((rand () & 3) - 2) + dir[1] * 25.0f;
			vel[2] = (float)((rand () & 3) - 2) + dir[2] * 25.0f + fi;
			p13 = (float)((rand () & 8) - 4) + (float)endsize + base;
			p12 = (float)((rand () & 8) - 4) + (float)endsize + base;
			p11 = (float)((rand () & 8) - 4) + base;
			radius = (float)((rand () & 8) - 4) + base;
			life = (float)(rand () & 7) * 0.25f + 1.0f;
			re.SpawnSprite (10, 0, pos, vel, 0, life, alpha, alpha, 0.2f, radius,
				KP_SpriteParam(p11), KP_SpriteParam(p12), KP_SpriteParam(p13));
		}
		VectorMA (pos, 8.0f * fi * 0.1f, dir, pos);
	}
}

/*
===============
CL_SfxSmoke2  (retail CL_ParseTEnt 0x417F10 case 51, TE_SFXSMOKE2)

One smoke sprite (type 8). The second position is a velocity; when it is
zero the velocity is random (+-size/8 horizontally, 0..2*zrange up).
Alpha b4*0.1 (0 -> 0.4), life b2 seconds, growth 1.8.
===============
*/
void CL_SfxSmoke2 (vec3_t org, vec3_t velocity, int size, int life, int zrange, int alphabyte)
{
	vec3_t	vel;
	float	alpha, p11, p12, p13;
	int		shrunk;

	alpha = alphabyte ? alphabyte * 0.1f : 0.4f;
	if (!velocity[0] && !velocity[1] && !velocity[2])
	{
		vel[0] = crand () * (float)(size >> 3);
		vel[1] = crand () * (float)(size >> 3);
		vel[2] = (float)rand () * (1.0f / 32767.0f) * 2.0f * (float)zrange;
	}
	else
		VectorCopy (velocity, vel);

	shrunk = size - size / 5;
	p13 = crand () * 16.0f + (float)(6 * shrunk);
	p12 = (float)shrunk;
	p11 = crand () * 16.0f + (float)(4 * size);
	re.SpawnSprite (8, 0, org, vel, 0, (float)life, alpha, 0.0f, 1.8f, (float)size,
		KP_SpriteParam(p11), KP_SpriteParam(p12), KP_SpriteParam(p13));
}

// KP-PORT (weather droplet wiring): weather (rain/snow)
// droplet subsystem. Real retail ground truth for every piece below:
//   - wire format + area-sampling/trace loop: CL_ParseTEnt cases 37 (TE_SNOW) / 38
//     (TE_RAIN), kingpin.exe @ 0x417F10 (decomp/engine/client__cl_tent.c/
//     00417F10_CL_ParseTEnt.c) -- ground truth for CL_SnowArea/CL_RainArea below.
//   - per-emitter spawn/init: CL_SnowParticle (0x409200) / CL_RainParticle (0x409290),
//     decomp/engine/unidentified/ -- ground truth for the emitter struct fields and
//     the KP_SpawnDropletEmitter/CL_SnowParticle/CL_RainParticle helpers below.
//   - per-frame physics walk + V_AddDroplet call: CL_AddDroplets (0x40B200,
//     decomp/engine/unidentified/0040B200_CL_AddDroplets.c) -- ground truth for
//     CL_AddDropletEmitters below.
//   - r_numdroplets/r_droplets population + the 6000 cap: V_AddDroplet (0x41B450,
//     "if (r_numdroplets < 6000)") and sub_41B390 (0x41B390, the per-frame refdef-
//     counter-reset function V_RenderView calls before rebuilding the frame).
//   - refdef.num_droplets/droplets copy: V_RenderView (0x41BE10,
//     decomp/engine/client__cl_view.c/0041BE10_V_RenderView.c).
//
// Port difference: retail clears r_numdroplets in V_ClearScene (sub_41B390, with
// the other refdef counts) and CL_AddDroplets fills it; here CL_AddDropletEmitters
// resets and fills it in one go, called from V_RenderView. Same result per frame.

extern trace_t CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);

int			r_numdroplets;
kp_droplet_t	r_droplets[MAX_DROPLETS];

// KP-PORT: emitter ("weather column") pool. Retail's free_droplets/active_droplets
// linked list (0x1454D88/0x1454D80, 72-byte entries) is set up by
// CL_ClearParticles 0x408100 with dword_44E6CC entries, which holds 6000 in the
// .data section. Each emitter adds one droplet per frame to r_droplets[], also
// capped at 6000 (MAX_DROPLETS).
#define MAX_DROPLET_EMITTERS	6000

typedef struct kp_droplet_emitter_s
{
	struct kp_droplet_emitter_s	*next;
	float	spawntime;		// retail +4 -- cl.time at last reset
	vec3_t	pos0;			// retail +8/+12/+16 -- position at last reset (quadratic motion base)
	vec3_t	vel;			// retail +20/+24/+28 -- linear velocity
	vec3_t	accel;			// retail +32/+36/+40 -- quadratic accel term
	float	color;			// retail +44 -- stored/read as float, truncated to int for the droplet
	float	alpha;			// retail +52
	int		type;			// retail +60 -- droplet type handed to V_AddDroplet (0 = dot, else a
						// kp_sprites[] index) and reset-formula selector in CL_AddDroplets.
						// Retail's producers (CL_SnowParticle/CL_RainParticle) leave/set it
						// to 0; only cl_rainfx (port option, see CL_RainArea) sets it.
	float	topz;			// retail +64 -- upper Z bound the emitter resets back toward
	float	bottomz;		// retail +68 -- lower Z bound; recycles once position.z falls below this
	qboolean	drip;		// KP-PORT, cl_rainfx only: TE_RAIN firetype 1, restarts at topz
} kp_droplet_emitter_t;

/*
KP-PORT, cl_rainfx (default 0 = retail): Kingpin's unfinished rain sprites.

What retail has:
- kpgame's elements_raincloud sends its "firetype" key ("type of drops, 0 = rain
  1 = drip", SP_elements_raincloud) as the 5th short of TE_RAIN; retail's
  CL_ParseTEnt (0x417F10 case 38) reads it and throws it away.
- the emitter's +0x3C field is passed to V_AddDroplet as the droplet type, and
  CL_AddDroplets (0x40B200) already has the reset branch for a nonzero type
  (0x40B32F: restart at topz - rand() % height + 1, a random height);
- ref_gl registers sprites/rain.tga as sprite type 21 and splash1..4.tga as
  types 124..127 (R_RegisterSprites 0x10015DC0), and GL_DrawBillboards
  (0x1000FB70) draws exactly those types (21 at 1 unit, 124..127 at 6 units).
- the pak ships rain.tga (a 32x32 vertical streak) and four 32x32 splash frames.
- the shipped maps use it: pv_1/pv_boss rain, and 1-2 drop "clouds" under leaks
  in sewer, steel2, sr2, bar_sy and sy2 (sy2's with firetype 1).
Nothing ever put a nonzero type in the emitter, so retail only draws grey dots.

What cl_rainfx 1 adds (port design, not retail): rain and drips are emitted as
type 21 (the retail nonzero-type reset applies); drips fall from rest at the
column top and restart there; a drop landing on its floor leaves a splash that
plays the four splash frames (124..127). ref_gl draws types 21 and 124..127 as
upright camera-facing sprites (GL_DrawDropletSprites). Snow is unchanged.
*/
#define KP_SPLASH_FRAME_MS	60		// per splash frame (4 frames)
#define MAX_DROPLET_SPLASHES	1024

typedef struct
{
	vec3_t	origin;
	int		start;			// cl.time of the landing, 0 = unused
} kp_droplet_splash_t;

static kp_droplet_splash_t	kp_droplet_splashes[MAX_DROPLET_SPLASHES];
static int					kp_droplet_splash_next;
static int					kp_rainclock = 1;		// ms, the cl_rainfx drops' own clock
static int					kp_droplet_lastwalk;	// cl.time of the last CL_AddDropletEmitters

static kp_droplet_emitter_t	kp_droplet_emitters[MAX_DROPLET_EMITTERS];
static kp_droplet_emitter_t	*free_droplet_emitters;
static kp_droplet_emitter_t	*active_droplet_emitters;

void CL_ClearDropletEmitters (void)
{
	int i;

	free_droplet_emitters = &kp_droplet_emitters[0];
	active_droplet_emitters = NULL;

	for (i = 0; i < MAX_DROPLET_EMITTERS - 1; i++)
		kp_droplet_emitters[i].next = &kp_droplet_emitters[i+1];
	kp_droplet_emitters[MAX_DROPLET_EMITTERS-1].next = NULL;

	r_numdroplets = 0;

	memset (kp_droplet_splashes, 0, sizeof(kp_droplet_splashes));	// KP-PORT: cl_rainfx
	kp_droplet_splash_next = 0;
	kp_rainclock = 1;
	kp_droplet_lastwalk = 0;
}

// KP-PORT: shared allocator -- decompile-confirmed identical shape between
// CL_SnowParticle (0x409200) and CL_RainParticle (0x409290); only the physical
// constants passed in differ (see the two thin wrappers just below).
static kp_droplet_emitter_t *KP_SpawnDropletEmitter (vec3_t origin, int topz, int bottomz,
	vec3_t vel, vec3_t accel, float alpha)
{
	kp_droplet_emitter_t *e = free_droplet_emitters;

	if (!e)
		return NULL;
	free_droplet_emitters = e->next;
	e->next = active_droplet_emitters;
	active_droplet_emitters = e;

	e->spawntime = cl.time;
	e->color = (float)((rand() & 7) + 10);		// retail: both producers use this exact formula
	VectorCopy (origin, e->pos0);
	VectorCopy (vel, e->vel);
	VectorCopy (accel, e->accel);
	e->alpha = alpha;
	e->type = 0;
	e->topz = (float)topz;
	e->bottomz = (float)bottomz;
	e->drip = false;
	return e;
}

// retail CL_SnowParticle (0x409200): vel.z=-50, accel=0, alpha=0.4
static void CL_SnowParticle (vec3_t origin, int topz, int bottomz)
{
	vec3_t vel = { 0, 0, -50.0f };
	vec3_t accel = { 0, 0, 0 };
	KP_SpawnDropletEmitter (origin, topz, bottomz, vel, accel, 0.4f);
}

// retail CL_RainParticle (0x409290): vel.z=-225, accel.z=-20, alpha=0.25.
// KP-PORT: firetype is TE_RAIN's 5th short, used only with cl_rainfx (see above)
static void CL_RainParticle (vec3_t origin, int topz, int bottomz, int firetype)
{
	vec3_t vel = { 0, 0, -225.0f };
	vec3_t accel = { 0, 0, -20.0f };
	kp_droplet_emitter_t *e;

	e = KP_SpawnDropletEmitter (origin, topz, bottomz, vel, accel, 0.25f);
	if (!e || !cl_rainfx->value)
		return;
	e->type = 21;						// sprites/rain.tga
	e->spawntime = (float)kp_rainclock;	// typed drops run on the rain clock
	if (firetype == 1)
	{
		int		falltime;

		e->drip = true;					// a drop forming at the top, falling from rest
		e->vel[2] = 0.0f;
		e->accel[2] = -400.0f;			// pos = pos0 + t*vel + t*t*accel: 800 units/s^2
		e->alpha = 0.4f;
		// start at the top at a random point of its fall, so the drops of a
		// cloud keep evenly spread phases (released from rest at random
		// heights, most of them landed near the end of one fall time and then
		// restarted together, in pulses)
		e->pos0[2] = (float)topz;
		falltime = (topz > bottomz) ? (int)(sqrt ((topz - bottomz) / 400.0f) * 1000.0f) : 0;
		if (falltime > 0)
			e->spawntime -= (float)(rand () % falltime);
	}
}

// KP-PORT: ported from CL_ParseTEnt case 37 (TE_SNOW),
// kingpin.exe @ 0x417F10 -- see decomp/engine/client__cl_tent.c/00417F10_CL_ParseTEnt.c.
// For `count` iterations: jitter a point within a width_x*width_y box centered on
// `org` (Z offset by a constant `zstep`, NOT cumulative -- confirmed by close re-
// reading of the decompile, retail resets x/y/z from `org` fresh every iteration),
// trace straight down 8192 units, and if the trace hits something before running out
// (i.e. this column has a floor), spawn one snow emitter there with a randomized
// starting height between the floor and the sample point.
void CL_SnowArea (vec3_t org, int count, int width_x, int width_y, int zstep)
{
	int		i;
	int		halfx, halfy;
	float	zoff;

	if (count <= 0 || width_x <= 0 || width_y <= 0)
		return;

	halfx = width_x >> 1;
	halfy = width_y >> 1;
	zoff = (float)((zstep >> 1) + 1);

	for (i = 0; i < count; i++)
	{
		vec3_t		spawn, end, adj_origin;
		trace_t		tr;
		float		range;

		spawn[0] = org[0] + (float)(rand() % width_x - halfx);
		spawn[1] = org[1] + (float)(rand() % width_y - halfy);
		spawn[2] = org[2] + zoff;

		VectorCopy (spawn, end);
		end[2] -= 8192.0f;

		tr = CL_PMTrace (spawn, vec3_origin, vec3_origin, end);
		if (tr.fraction >= 1.0f)
			continue;		// no floor under this sample point -- retail skips it too

		VectorCopy (spawn, adj_origin);
		// KP-PORT: truncate BEFORE the zero check, as retail
		// does (abs32((int)(z - endz)), 0 -> 1). A drop of 0 < range < 1 used to
		// reach `rand() % 0` -- an integer divide by zero.
		range = (float)(int)fabs (spawn[2] - tr.endpos[2]);
		if (range < 1.0f)
			range = 1.0f;
		adj_origin[2] = spawn[2] - (float)(rand() % (int)range);

		CL_SnowParticle (adj_origin, (int)spawn[2], (int)tr.endpos[2]);
	}
}

// KP-PORT: ported from CL_ParseTEnt case 38 (TE_RAIN),
// kingpin.exe @ 0x417F10 -- identical structure to CL_SnowArea above; only the final
// Z-randomization edge case differs (retail's decompile explicitly falls back to
// `spawn.z - 1.0` instead of `- 0` when the sample point sits exactly on the floor).
void CL_RainArea (vec3_t org, int count, int width_x, int width_y, int zstep, int firetype)
{
	int		i;
	int		halfx, halfy;
	float	zoff;

	if (count <= 0 || width_x <= 0 || width_y <= 0)
		return;

	halfx = width_x >> 1;
	halfy = width_y >> 1;
	zoff = (float)((zstep >> 1) + 1);

	for (i = 0; i < count; i++)
	{
		vec3_t		spawn, end, adj_origin;
		trace_t		tr;
		int			range;

		spawn[0] = org[0] + (float)(rand() % width_x - halfx);
		spawn[1] = org[1] + (float)(rand() % width_y - halfy);
		spawn[2] = org[2] + zoff;

		VectorCopy (spawn, end);
		end[2] -= 8192.0f;

		tr = CL_PMTrace (spawn, vec3_origin, vec3_origin, end);
		if (tr.fraction >= 1.0f)
			continue;

		VectorCopy (spawn, adj_origin);
		range = (int)fabs (spawn[2] - tr.endpos[2]);
		if (range != 0)
			adj_origin[2] = spawn[2] - (float)(rand() % range + 1);
		else
			adj_origin[2] = spawn[2] - 1.0f;

		CL_RainParticle (adj_origin, (int)spawn[2], (int)tr.endpos[2], firetype);
	}
}

/*
=================
CL_TestRain_f

KP-PORT test aid, not in retail: "testrain [count] [size] [firetype] [height]"
runs the TE_RAIN client code (CL_RainArea) for a size x size cloud `height`
units above the view, as an elements_raincloud would (defaults 300 drops, 256
units, firetype 0 = rain (1 = drip), 96 units). The drops stay until the next
map.
=================
*/
void CL_TestRain_f (void)
{
	vec3_t	org;
	int		count = 300, size = 256, firetype = 0, height = 96;

	if (Cmd_Argc () > 1)
		count = atoi (Cmd_Argv (1));
	if (Cmd_Argc () > 2)
		size = atoi (Cmd_Argv (2));
	if (Cmd_Argc () > 3)
		firetype = atoi (Cmd_Argv (3));
	if (Cmd_Argc () > 4)
		height = atoi (Cmd_Argv (4));
	VectorCopy (cl.refdef.vieworg, org);
	org[2] += height;
	CL_RainArea (org, count, size, size, 0, firetype);
	Com_Printf ("testrain: %i drops, %i units, firetype %i, cl_rainfx %g\n",
		count, size, firetype, cl_rainfx->value);
}

// KP-PORT: ported from CL_AddDroplets, kingpin.exe @
// 0x40B200 (decomp/engine/unidentified/0040B200_CL_AddDroplets.c -- this is retail's
// own name per IDA's automated Q2-symbol matcher). Walks every active emitter once
// per frame, advances its quadratic-motion position (pos0 + t*vel + t^2*accel),
// appends one droplet to r_droplets[]/r_numdroplets (this port's equivalent of
// retail's V_AddDroplet call, including its 6000-element cap, see MAX_DROPLETS in
// client.h), and recycles the emitter (retail: reset pos0.z, matching either the
// "idle too long" (>2s) or "fell below bottomz" case, both ported below) so that
// weather areas are persistent, continuously-dripping columns rather than one-shot
// bursts. Called once per frame from client/cl_view.c's V_RenderView.
void CL_AddDropletEmitters (void)
{
	kp_droplet_emitter_t	*e;
	int						gap;

	r_numdroplets = 0;

	// KP-PORT, cl_rainfx: V_RenderView does not run while the game is paused
	// (or under the menu) but cl.time keeps going, so the first frame after a
	// pause sees every drop seconds further on: every drip landed in that
	// frame and restarted at the top together (and retail's 2 s reset hits
	// every drop at once). Drops spawned meanwhile (testrain typed in the
	// console, which pauses) get a time from before the jump. So the port's
	// typed drops and their splashes run on their own clock, kp_rainclock,
	// which only advances by the cl.time steps between walks below 250 ms
	// and stands still otherwise; type 0 (retail rain and snow) keeps cl.time
	// as retail.
	gap = kp_droplet_lastwalk ? cl.time - kp_droplet_lastwalk : 0;
	kp_droplet_lastwalk = cl.time;
	if (gap > 0 && gap < 250)
		kp_rainclock += gap;

	for (e = active_droplet_emitters; e; e = e->next)
	{
		float	dt, dt2;
		vec3_t	pos;
		kp_droplet_t	*d;
		float	landed = 0;			// KP-PORT: seconds since a drip reached bottomz
		int		now = e->type ? kp_rainclock : cl.time;

		dt = (now - e->spawntime) * 0.001f;

		// KP-PORT: "idle too long" reset -- retail resets pos0.z (and dt) if this
		// emitter has not recycled via the fell-below-bottom path in over 2 seconds
		// (e.g. a column taller than its fall speed can cross in 2s).
		if (dt > 2.0f && !e->drip)		// KP-PORT: a cl_rainfx drip always lands
		{
			float range = (float)(int)fabs (e->bottomz - e->topz);	// KP-PORT: see CL_SnowArea
			if (range < 1.0f)
				range = 1.0f;
			e->spawntime = now;
			dt = 0.0f;
			e->pos0[2] = e->topz - (float)(rand() % (int)range);
		}

		dt2 = dt * dt;
		pos[0] = e->pos0[0] + dt * e->vel[0] + dt2 * e->accel[0];
		pos[1] = e->pos0[1] + dt * e->vel[1] + dt2 * e->accel[1];
		pos[2] = e->pos0[2] + dt * e->vel[2] + dt2 * e->accel[2];

		if (pos[2] < e->bottomz)
		{
			// KP-PORT: "fell below bottom" reset (retail 0x40B301)
			e->spawntime = now;
			if (e->drip)
			{
				// KP-PORT, cl_rainfx drip: back to the top, keeping its phase
				// (the time since it landed carries over, modulo the fall
				// time), so a long frame cannot line the drips up
				float	g = -e->accel[2];
				float	fall = (g > 0 && e->topz > e->bottomz) ? (float)sqrt ((e->topz - e->bottomz) / g) : 0;
				float	land = (g > 0 && e->pos0[2] > e->bottomz) ? (float)sqrt ((e->pos0[2] - e->bottomz) / g) : 0;

				landed = dt - land;
				if (landed < 0)
					landed = 0;
				e->pos0[2] = e->topz;
				if (fall > 0.001f)
					e->spawntime = now - (float)fmod (landed, fall) * 1000.0f;
				dt = (now - e->spawntime) * 0.001f;
				dt2 = dt * dt;
				pos[2] = e->pos0[2] + dt * e->vel[2] + dt2 * e->accel[2];
			}
			else if (e->type)
			{
				// retail 0x40B32F: a typed droplet restarts at a random height,
				// topz - rand() % |bottomz - topz| + 1 (0 -> 1)
				int range = abs ((int)(e->bottomz - e->topz));
				if (!range)
					range = 1;
				e->pos0[2] = e->topz - (float)(rand() % range) + 1.0f;
			}
			else
			{
				// type 0 (retail rain and snow): wrap the overshoot back onto the
				// top of the column so the fall looks continuous
				e->pos0[2] = e->topz - (float)abs ((int)(e->bottomz - pos[2]));	// retail truncates (0x40B314)
			}

			// KP-PORT, cl_rainfx: the drop landed, leave a splash on its floor
			if (e->type && cl_rainfx->value && landed < 0.1f)
			{
				kp_droplet_splash_t *s = &kp_droplet_splashes[kp_droplet_splash_next];

				kp_droplet_splash_next = (kp_droplet_splash_next + 1) % MAX_DROPLET_SPLASHES;
				s->origin[0] = pos[0];
				s->origin[1] = pos[1];
				s->origin[2] = e->bottomz;
				s->start = kp_rainclock;
			}
		}

		if (r_numdroplets >= MAX_DROPLETS)
			continue;		// retail: V_AddDroplet's own "if (r_numdroplets < 6000)" guard

		d = &r_droplets[r_numdroplets++];
		VectorCopy (pos, d->origin);
		d->color = (int)e->color;
		d->alpha = e->alpha;
		d->type = e->type;				// retail: emitter +0x3C
		d->time = (int)(e->spawntime - 1000000.0f);	// retail 0x40B361; ref_gl doesn't read it
	}

	// KP-PORT, cl_rainfx: splashes, four frames each (sprite types 124..127)
	if (cl_rainfx->value)
	{
		int		i, frame;

		for (i = 0; i < MAX_DROPLET_SPLASHES; i++)
		{
			kp_droplet_splash_t	*s = &kp_droplet_splashes[i];
			kp_droplet_t		*d;

			if (!s->start)
				continue;
			frame = (kp_rainclock - s->start) / KP_SPLASH_FRAME_MS;
			if (frame < 0 || frame > 3)
			{
				s->start = 0;
				continue;
			}
			if (r_numdroplets >= MAX_DROPLETS)
				break;
			d = &r_droplets[r_numdroplets++];
			VectorCopy (s->origin, d->origin);
			d->color = 0;
			d->alpha = 0.6f - frame * 0.1f;
			d->type = 124 + frame;
			d->time = 0;
		}
	}
}

/*
=================
CL_SurfaceSpriteEntity

KP-PORT: retail CL_ParseTEnt's case 43 body (kingpin.exe
0x417F10), ported in full. This is Kingpin's DECAL spawner -- bullet holes, blood
splats, blood pools and water ripples all arrive as this one temp entity.

Retail, decompile-literal (float args decoded from their raw bit patterns; the
spawner is dword_48269C == re.SpawnSprite):

    v53  = MSG_ReadByte();                     // surf_sfx
    v196 = (float)MSG_ReadByte();              // width
    v195 = (float)MSG_ReadByte();              // height
    MSG_ReadPos(&a1);
    v209 = ReadAngle(); v210 = ReadAngle(); v211 = 0.0;
    AngleVectors(&v209, &dir, 0, 0);           // forward only
    if      (v53 == 1) dword_48269C(1, 2, &a1,&dir,0, 1000000.0, 1.0,0, 9.0, w,w,h,h);
    else if (v53 == 5) { if (blood allowed) dword_48269C(5, 2, ..., cl_bloodtime*40, 1.0,0, 9.0, w,w,h,h); }
    else if (v53 == 2) { r = crand();
                         dword_48269C(2, 6, &a1,&dir,0, 0.6, 1.0,0, 0.2,
                                      0, w + r*w*0.5, 0, h + r*h*0.5); }
    else if (v53 != 0) dword_48269C(v53, 2, &a1,&dir,0, 10.0, 1.0,0, 9.0, w,w,h,h);
    else               { if (blood allowed) dword_48269C(0, 2, ..., cl_bloodtime*40, 1.0,0, 9.0, w,w,h,h); }

Notes on the constants, all decompile-confirmed:
  * flags == 2 is the "oriented" bit -- ref_gl's spawner turns the forward vector
    into a basis pair and the draw pass builds the quad in that plane instead of
    facing the camera. Without it (and without ref_gl's matching basis support,
    added with it) a decal is a camera-facing billboard, not a mark on
    a wall. The ripple (type 2) additionally sets bit 4 == "no random mirror".
  * life 1000000.0 for the bullet hole is retail's "permanent" -- combined with
    color(a9) == 9.0, which the draw pass reads as a 9-second hold window, the
    decal sits at full alpha for 9s and then fades over the remaining ~11.5 days,
    i.e. it stays for the whole map.
  * radius(a10) doubles as the sprite's starting size on axis A: a decal passes
    width for BOTH radius and p11 so it never changes size, while the ripple
    passes 0 for radius/p12 so it expands from nothing to its full size.
=================
*/
void CL_SurfaceSpriteEntity (int type, int width, int height, vec3_t org, vec3_t angles)
{
	vec3_t	fwd;
	float	w, h, life, rnd;

	AngleVectors (angles, fwd, NULL, NULL);

	w = (float)width;
	h = (float)height;

	switch (type)
	{
	case SFX_SPRITE_SURF_BULLET1:		// 1 -- bullet hole, permanent
		re.SpawnSprite (1, 2, org, fwd, 0,
			1000000.0f, 1.0f, 0.0f, 9.0f, w,
			KP_SpriteParam(w), KP_SpriteParam(h), KP_SpriteParam(h));
		break;

	case SFX_SPRITE_SURF_RIPPLE:		// 2 -- water ripple, expands then dies
		rnd = crand ();
		re.SpawnSprite (2, 6, org, fwd, 0,
			0.6f, 1.0f, 0.0f, 0.2f, 0.0f,
			KP_SpriteParam(rnd * w * 0.5f + w), KP_SpriteParam(0.0f),
			KP_SpriteParam(rnd * h * 0.5f + h));
		break;

	case SFX_SPRITE_SURF_BLOOD1:		// 0 -- blood splat
	case SFX_SPRITE_SURF_BLOOD_POOL:	// 5 -- blood pool
		if (cl_parental_lock->value && !cl_parental_override->value)
			return;						// retail gates both blood decals on this pair
		life = Cvar_VariableValue ("cl_bloodtime") * 40.0f;
		re.SpawnSprite (type, 2, org, fwd, 0,
			life, 1.0f, 0.0f, 9.0f, w,
			KP_SpriteParam(w), KP_SpriteParam(h), KP_SpriteParam(h));
		break;

	default:							// any other surf_sfx: 10-second decal
		re.SpawnSprite (type, 2, org, fwd, 0,
			10.0f, 1.0f, 0.0f, 9.0f, w,
			KP_SpriteParam(w), KP_SpriteParam(h), KP_SpriteParam(h));
		break;
	}
}

// CL_ArtBurn / CL_BurnToACrisp: ported in kp_sparks.c

void CL_FogBrush (vec3_t org, vec3_t org2)
{
	// retail CL_ParseTEnt case 54 hands both positions to refexport slot 32
	// (0x4826A0), which retail ref_gl never fills and kpgame never used
	// (G_FOG.C was #if 0). The port finished both ends: kpgame fog_brush
	// sends it, ref_gl R_FogBrush fades the fog.
	if (re.FogBrush)
		re.FogBrush (org, org2);
}


// KP-PORT: CL_BloodPool moved to kp_sparks.c (real
// sub_409330 type-5 port: a parked, floor-aligned blood-pool sprite particle).
