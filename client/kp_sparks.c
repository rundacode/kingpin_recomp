/*
kp_sparks.c -- Kingpin's physically simulated spark / ember emitters.

KP-PORT: full port of retail kingpin.exe's third effect
subsystem, which until now did not exist in this port at all:

    CL_SparkEmitterAdd       <- sub_408490  (IDB: CL_MetalSparks_Add)
    CL_UpdateSparkEmitters   <- sub_4085A0  (IDB: CL_MetalSparks_Walk)
    CL_ClearSparkEmitters    <- the memset in CL_ClearParticles (0x408100)
    CL_MetalSparks           <- CL_ParseMetalSparks (0x408D60)

Both core functions were ported from the RAW DISASSEMBLY, not the Hex-Rays
output: the decompile of sub_4085A0 garbles two FPU-flag branches (it prints
an uninitialised "char v22 // c3" where the real code tests emitter[32]==0),
mislabels the re.SpawnSprite argument order in the type-52 branch, and
types sub_408490 as void although it returns the slot pointer in eax (NULL
when the pool is full) -- every caller depends on that return.

What the system is (this corrects earlier notes in kp_stubs.c that called
the 144-byte array a "decal" array): a pool of 256 moving points. Each one
has a velocity, falls under gravity (400 u/s^2), is traced against the
world every frame with CL_PMTrace and BOUNCES off what it hits (bounce
factor 1.9, i.e. ClipVelocity overbounce), optionally emits a warm-yellow
dynamic light, and leaves a trail behind it made of ordinary particles of
render type 50 -- which ref_gl colours with a white -> yellow -> orange ramp
as they fade (see GL_DrawParticles). An emitter of kind 52 instead leaves a
trail of type-110 flame sprites (flamethrower ground fire).

Callers in retail: TE_METAL_SPARKS (CL_ParseMetalSparks), TE_GUNSHOT_VISIBLE
(3-8 sparks per hit), TE_SPLASH types 1/7 (electrical sparks), plus the
explosion and rail trail code (not wired here).

Slot layout (float index into the 36-dword / 144-byte slot), recovered from
the raw offsets in sub_408490 / sub_4085A0:
    [0]  int   active
    [1]  int   spawn time (cl.time, ms)
    [2]        age (s)                    [3]  life (s)
    [4]        trail alpha at birth       [5]  trail alpha at death
    [6..8]     velocity                   [9..11]  unit direction
    [12..14]   position                   [15] trail-particle life (s)
    [16]       swirl radius               [17] swirl radius growth /s
    [18]       swirl phase                [19] swirl speed
    [20..22]   swirl basis A              [23..25] swirl basis B
    [26]       gravity                    [27] int  trail kind (50 = spark)
    [28]       step scale                 [29] bounce factor
    [30] int   swirl flags (1 = offset position, 2 = offset velocity)
    [31]       light radius (0 = no light)
    [32]       type-52 flame size modifier
    [33..35]   previous position
*/

#include "client.h"

extern cparticle_t	*active_particles, *free_particles;
extern trace_t CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);
extern void MakeNormalVectors (vec3_t forward, vec3_t right, vec3_t up);
extern struct sfx_s	*cl_sfx_ric1;

#define KP_MAX_SPARK_EMITTERS	256

static kp_sparkemitter_t	kp_sparks[KP_MAX_SPARK_EMITTERS];
static float				kp_sparks_lasttime;		// retail flt_45ABD0

/*
===============
CL_ClearSparkEmitters

Retail does this as part of CL_ClearParticles (memset of the whole 36864-byte
array); called from there in this port too.
===============
*/
static void CL_ClearBurns (void);

void CL_ClearSparkEmitters (void)
{
	memset (kp_sparks, 0, sizeof(kp_sparks));
	CL_ClearBurns ();
}

/*
===============
CL_SparkEmitterAdd  (retail sub_408490)

org + vel are copied, the direction is normalised, and the emitter starts
one unit along that direction from org. Hard-capped pool with no eviction:
when all 256 slots are busy the spark is simply dropped and NULL returned.
===============
*/
kp_sparkemitter_t *CL_SparkEmitterAdd (vec3_t org, vec3_t vel, float life, float partlife)
{
	int					i;
	kp_sparkemitter_t	*s;

	for (i = 0, s = kp_sparks; i < KP_MAX_SPARK_EMITTERS; i++, s++)
		if (!s->active)
			break;
	if (i == KP_MAX_SPARK_EMITTERS)
		return NULL;

	VectorCopy (vel, s->vel);
	VectorNormalize2 (s->vel, s->dir);
	VectorAdd (s->dir, org, s->pos);
	VectorCopy (s->pos, s->oldpos);

	s->life = life;
	s->partlife = partlife;
	s->age = 0;
	s->spawntime = cl.time;
	s->active = 1;
	s->alpha_start = 1.0f;
	s->alpha_end = 0;

	MakeNormalVectors (s->dir, s->swirl_a, s->swirl_b);	// retail sub_40A1B0

	s->swirl_radius = 0;
	s->swirl_growth = 0;
	s->swirl_phase = 0;
	s->swirl_speed = 1.0f;
	s->swirl_flags = 1;
	s->gravity = 400.0f;
	s->kind = 50;
	s->scale = 1.0f;
	s->bounce = 1.9f;
	s->light = 0;
	s->flamemod = 0;

	return s;
}

/*
===============
CL_UpdateSparkEmitters  (retail sub_4085A0)

Called once per frame from the top of CL_AddParticles, exactly as retail
does. Moves, bounces, lights and trails every live emitter.
===============
*/
void CL_UpdateSparkEmitters (void)
{
	int					i;
	kp_sparkemitter_t	*s;
	float				now, dt;
	vec3_t				view;

	now = cl.time * 0.001f;
	if (now < kp_sparks_lasttime)
	{
		kp_sparks_lasttime = now;		// time went backwards (new level / demo)
		return;
	}
	if (now == kp_sparks_lasttime)
		return;							// paused / same frame: nothing moves

	dt = now - kp_sparks_lasttime;
	if (dt > 0.05f)
		dt = 0.05f;
	kp_sparks_lasttime = now;

	VectorCopy (cl.refdef.vieworg, view);

	for (i = 0, s = kp_sparks; i < KP_MAX_SPARK_EMITTERS; i++, s++)
	{
		trace_t	tr;
		float	oldspeed, seglen, viewdist, step, travelled, sizefac, d;
		vec3_t	pt;

		if (!s->active)
			continue;

		// ---- glow: only for non-swirling emitters with a real lifetime
		if (s->light > 0 && s->swirl_radius == 0 && s->life > 0.2f)
		{
			float rem = (s->life - s->age) / s->life;
			if (rem * s->alpha_start * 32.0f > 8.0f)
				V_AddLight (s->pos, rem * s->light * s->alpha_start, 1.0f, 0.954f, 0.66f);
		}

		// ---- gravity, then move
		if (s->gravity != 0)
			s->vel[2] -= dt * s->gravity;

		oldspeed = VectorNormalize2 (s->vel, s->dir);
		VectorMA (s->pos, dt, s->vel, s->pos);

		tr = CL_PMTrace (s->oldpos, vec3_origin, vec3_origin, s->pos);

		if (s->bounce == 0 || tr.fraction >= 1.0f)
		{
			if (tr.allsolid || tr.startsolid || tr.fraction < 1.0f)
			{
				s->active = 0;			// ran into something it can't bounce off
				continue;
			}
		}
		else
		{
			// ---- bounce: ClipVelocity with overbounce `bounce`
			float	backoff;
			int		k;
			float	newspeed;

			backoff = DotProduct (tr.plane.normal, s->vel) * s->bounce;
			for (k = 0; k < 3; k++)
			{
				s->vel[k] -= backoff * tr.plane.normal[k];
				if (s->vel[k] > -0.1f && s->vel[k] < 0.1f)
					s->vel[k] = 0;
			}

			newspeed = VectorNormalize2 (s->vel, s->dir);
			if (newspeed < 1.0f)
			{
				s->active = 0;			// died on impact
				continue;
			}
			if (newspeed > oldspeed)
				VectorScale (s->dir, oldspeed, s->vel);		// never gain energy

			VectorAdd (tr.plane.normal, tr.endpos, s->pos);	// one unit off the surface
		}

		// ---- trail
		if (s->swirl_growth != 0)
			s->swirl_radius += dt * s->swirl_growth;

		seglen = VectorDistance (s->pos, s->oldpos);
		viewdist = VectorDistance (view, s->pos);

		if (viewdist <= 128.0f)
			step = 0.3f;
		else if (viewdist <= 1024.0f)
			step = (viewdist - 128.0f) * 0.00052083336f * 4.5f + 0.3f;
		else
			step = 4.5f;
		step *= s->scale;

		d = seglen / (600.0f * dt);		// retail: seglen / (600 / (1/dt))
		if (d > step)
			step = d;
		d = seglen * 0.05f;
		if (d > step)
			step = d;

		VectorCopy (s->oldpos, pt);

		viewdist = VectorDistance (s->pos, view);
		if (viewdist < 512.0f)
			sizefac = 1.0f;
		else
		{
			sizefac = (viewdist - 512.0f) * 0.0009765625f + 1.0f;
			if (sizefac > 10.0f)
				sizefac = 10.0f;
		}

		if (step > seglen)
			step = seglen;
		if (step == 0)
			step = 1.0f;

		travelled = step;
		if (step <= seglen)
		{
			while (1)
			{
				float	t, rem;

				VectorMA (pt, step, s->dir, pt);

				if (!free_particles)
				{
					travelled = seglen;
					break;
				}

				t = travelled / seglen * dt + s->age;	// emitter age at this point
				rem = (s->life - t) / s->life;			// 1 at birth .. 0 at death

				if (s->kind == 52)
				{
					// ---- flame-trail emitter: type-110 sprites, not particles
					float	sz, radius, p11, p12, p13, life;

					sz = s->scale * 0.5f * sizefac;
					if (sz < 0.5f)
						sz = 0.5f;
					else if (sz > 2.0f)
						sz = 2.0f;

					if (viewdist >= 128.0f)
					{
						if (s->flamemod == 0)
						{
							radius = sz + sz;
							p11 = (rem * 20.0f + 2.0f) * sz;
							p12 = sz * 2.4f;
							p13 = (rem * 24.0f + 2.4f) * sz;
						}
						else
						{
							radius = sz;
							p11 = (rem * s->flamemod * 2.0f + 1.0f) * sz;
							p12 = sz * 1.2f;
							p13 = (rem * s->flamemod * 2.4f + 1.2f) * sz;
						}
						life = (frand () + 1.0f) * 0.5f * (rem * s->partlife);
						re.SpawnSprite (110, 0x400, pt, vec3_origin, 0,
							life, 1.0f, 1.0f, 0.0f, radius,
							KP_SpriteParam(p11), KP_SpriteParam(p12), KP_SpriteParam(p13));
					}
				}
				else
				{
					// ---- ordinary trail particle, render type = kind (50)
					cparticle_t	*p;

					p = free_particles;
					free_particles = p->next;
					p->next = active_particles;
					active_particles = p;

					p->type = s->kind;
					p->delay = 0;
					p->color = 0;
					// born "in the past" at the moment the emitter passed this
					// point, so the whole trail fades in the right order
					p->time = (float)(s->spawntime - (int)(t * -1000.0f));
					p->alpha = rem * (s->alpha_start - s->alpha_end) + s->alpha_end;
					p->alphavel = -1.0f / s->partlife;
					VectorCopy (pt, p->org);
					VectorClear (p->vel);
					VectorClear (p->accel);

					if (s->swirl_radius != 0)
					{
						float	c, sn;

						s->swirl_phase += s->swirl_speed * s->scale * 0.3f;
						c = (float)cos (s->swirl_phase);
						sn = (float)sin (s->swirl_phase);
						if (s->swirl_flags & 1)
						{
							VectorMA (p->org, c * s->swirl_radius, s->swirl_a, p->org);
							VectorMA (p->org, sn * s->swirl_radius, s->swirl_b, p->org);
						}
						if (s->swirl_flags & 2)
						{
							VectorMA (p->vel, c * s->swirl_radius * (1.0f / s->partlife), s->swirl_a, p->vel);
							VectorMA (p->vel, sn * s->swirl_radius * (1.0f / s->partlife), s->swirl_b, p->vel);
						}
					}
				}

				travelled += step;
				if (travelled > seglen)
					break;
			}
		}

		// retail parks the emitter on the last point it emitted from
		VectorMA (s->oldpos, travelled - step, s->dir, s->pos);
		VectorCopy (s->pos, s->oldpos);

		s->age += dt;
		if (s->age > s->life)
			s->active = 0;
	}
}

/*
===============
CL_MetalSparks  (retail CL_ParseMetalSparks, 0x408D60 + CL_ParseTEnt case 10)

rand()%6+1 hits; each fires one long-lived glowing spark (life up to 0.64s,
32-unit light) plus -- only if that one got a slot -- two short embers.
Velocity is 100-250 u/s along the surface normal, rolled per axis.
===============
*/
void CL_MetalSparks (vec3_t org, vec3_t dir)
{
	int					n, k;
	vec3_t				vel, start;
	kp_sparkemitter_t	*s;

	n = rand () % 6 + 1;
	while (n-- > 0)
	{
		for (k = 0; k < 3; k++)
			vel[k] = (frand () * 300.0f + 200.0f) * dir[k] * 0.5f;
		VectorAdd (org, dir, start);

		s = CL_SparkEmitterAdd (start, vel, frand () * 0.64f, 0.1f);
		if (s)
		{
			s->light = 32.0f;
			CL_SparkEmitterAdd (start, vel, 0.2f, 0.05f);
			CL_SparkEmitterAdd (start, vel, 0.2f, 0.05f);
		}
	}

	// case 10 tail: 50% chance of ric1
	if ((rand () & 8) == 0)
		S_StartSound (org, 0, 0, cl_sfx_ric1, 1.0f, 1.0f, 0.0f);
}

/*
===============
CL_GunshotSparks  (retail CL_ParseTEnt case 1, TE_GUNSHOT_VISIBLE only)

3-8 sparks from the impact point, no light, 0.2-0.4s each.
===============
*/
void CL_GunshotSparks (vec3_t org, vec3_t dir)
{
	int		n, k;
	vec3_t	vel;

	n = rand () % 6 + 3;
	while (n-- > 0)
	{
		for (k = 0; k < 3; k++)
			vel[k] = (frand () * 300.0f + 200.0f) * dir[k] * 0.5f;
		CL_SparkEmitterAdd (org, vel, (frand () + 1.0f) * 0.2f, 0.05f);
	}
}

/*
===============
CL_SplashSparks  (retail CL_ParseTEnt case 12, splash types 1 and 7)

Per count: one glowing spark scattered +-128 u/s horizontally (the vertical
component is taken straight from dir[2], decompile- and disasm-confirmed),
plus one short ember. Type 1 also plays world/arc.wav at attenuation 3.
===============
*/
void CL_SplashSparks (vec3_t org, vec3_t dir, int count, qboolean silent)
{
	extern struct sfx_s *cl_sfx_arc;
	vec3_t				vel;
	kp_sparkemitter_t	*s;

	while (count-- > 0)
	{
		vel[0] = (float)((rand () & 255) - 128);
		vel[1] = (float)((rand () & 255) - 128);
		vel[2] = dir[2];
		s = CL_SparkEmitterAdd (org, vel, frand () * 0.64f, 0.1f);
		if (s)
			s->light = 32.0f;

		vel[0] = (float)((rand () & 255) - 128);
		vel[1] = (float)((rand () & 255) - 128);
		CL_SparkEmitterAdd (org, vel, 0.2f, 0.05f);
	}

	if (!silent)
		S_StartSound (org, 0, 0, cl_sfx_arc, 1.0f, 3.0f, 0.0f);
}

/*
===============
CL_TypedParticles  (retail sub_409330, its a3 = 5 / 6 branch)

Kingpin's classic particles carry a render TYPE (retail cparticle_t +60,
refdef particle_t +20). Types 1..49 are not drawn as dots at all: ref_gl's
second particle pass (GL_DrawSpriteParticles, retail sub_1000F630) draws
them as a textured quad using sprite slot `type` -- 5 = sprites/bld_pl.tga
(blood pool), 6 = bld_spt.tga, 7 = bld_dr.tga.

Type 5 is the BLOOD POOL DECAL (TE_BLOOD_POOL, CL_ParseTEnt case 42 calls
sub_409330(pos, dir, 5, 1)). After spawning, retail rewrites the last
particle into a "parked" pool: exact origin, no motion, and a birth time one
million ms in the future. That makes CL_AddParticles see a hugely negative
age, so its alpha stays far above 1 for ~16 minutes -- the pool effectively
persists for the rest of the fight -- while the time handed to the renderer
(p->time - 1000000) is the real spawn time, which ref_gl uses to grow the
pool from 0 to 24 units over its first four seconds. The pool is drawn flat
on the floor (AngleVectors of pitch 90) at 50% grey.
===============
*/
void CL_TypedParticles (vec3_t org, vec3_t dir, int type, int count)
{
	int			i, k;
	float		jit;
	cparticle_t	*p = NULL;

	if (cl_parental_lock->value && !cl_parental_override->value)
		return;
	if (count <= 0)
		return;

	for (i = 0; i < count; i++)
	{
		if (!free_particles)
			return;			// retail: out of particles -> bail, no parking step
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->time = (float)cl.time;
		p->type = type;
		p->delay = 0;
		p->color = (float)(128 + (rand () & 7));

		jit = (float)(rand () & 9);
		for (k = 0; k < 3; k++)
		{
			p->org[k] = (float)((rand () & 7) - 4) + jit * dir[k] + org[k];
			p->vel[k] = crand () * 20.0f;
		}
		p->accel[0] = p->accel[1] = 0;
		p->accel[2] = -40.0f;
		p->alpha = 1.0f;
		p->vel[2] *= 0.5f;
		p->alphavel = -1.0f / (frand () * 0.3f + 0.5f);
	}

	if (type == 5)
	{
		VectorCopy (org, p->org);
		VectorClear (p->vel);
		VectorClear (p->accel);
		p->time = (float)(cl.time + 1000000);
	}
}

void CL_BloodPool (vec3_t org, vec3_t dir)
{
	CL_TypedParticles (org, dir, 5, 1);		// retail CL_ParseTEnt case 42
}


/*
===============
CL_KPRocketTrail  (retail sub_40A220, CL_AddPacketEntities EF_ROCKET branch)

KP-PORT: Kingpin's rocket has no particle smoke and no
dynamic light; the "fire trail" is a chain of type-110 flame sprites laid from
the rocket's NEW position back toward the previous frame's position. Each
sprite is smaller/shorter lived the further back it sits (f shrinks by
step/750 per sprite), and a one-frame type-20 flare is drawn on the rocket
itself when the viewer has a clear line of sight. Skipped entirely within 64
units of the view (so the player's own rocket doesn't blind them at launch).
Retail quirk kept: the spawn position advances a FIXED 8 units per sprite
while `len` is consumed by the (8..32) sprite size.
===============
*/
void CL_KPRocketTrail (vec3_t oldorg, vec3_t neworg)
{
	vec3_t	pos, vec, vel;
	float	len, step, f, a, inv, rad;
	trace_t	tr;

	if (VectorDistance (neworg, cl.refdef.vieworg) < 64.0f)
		return;

	VectorCopy (neworg, pos);
	VectorSubtract (oldorg, neworg, vec);
	len = VectorNormalize (vec);
	step = 8.0f;
	f = 1.0f;
	VectorScale (vec, 8.0f, vec);

	while (len > 0)
	{
		f -= step * 0.0013333333f;
		if (f < 0)
			break;

		a = (frand() * 0.3f - 0.15f + 1.0f) * f;
		inv = 1.0f - a;
		step = inv * 24.0f + 8.0f;

		vel[0] = frand() * 10.0f - 5.0f;
		vel[1] = frand() * 10.0f - 5.0f;
		vel[2] = frand() * 10.0f - 5.0f;

		rad = (a + 0.5f) * 32.0f;

		re.SpawnSprite (110, 0x500, pos, vel, 0,
			a, inv, 1.0f, 0, step,
			KP_SpriteParam(rad), KP_SpriteParam(step), KP_SpriteParam(rad));

		len -= step;
		VectorAdd (pos, vec, pos);
	}

	tr = CL_PMTrace (cl.refdef.vieworg, vec3_origin, vec3_origin, neworg);
	if (!tr.allsolid && !tr.startsolid && tr.fraction == 1.0f)
		re.SpawnSprite (20, 140, neworg, vec3_origin, 0,
			0.01f, 1.0f, 1.0f, 0, 50.0f,
			KP_SpriteParam(50.0f), KP_SpriteParam(50.0f), KP_SpriteParam(50.0f));
}

/*
===============
CL_ExplosionDebris  (retail sub_4090C0)

Burning debris: `count` spark emitters of kind 52 (they leave a trail of
type-110 flame sprites instead of spark particles), thrown along `dir` with
+-1.0 jitter per axis, under `gravity`, bouncing with overbounce 1.15.
===============
*/
void CL_ExplosionDebris (vec3_t org, vec3_t dir, int count, float speed,
						 float life, float partlife, float gravity, float flamemod)
{
	int		i, k;
	float	rnd;
	vec3_t	v;
	kp_sparkemitter_t	*e;

	for (i = 0; i < count; i++)
	{
		rnd = (frand() + 1.0f) * 0.5f;
		VectorCopy (dir, v);
		for (k = 0; k < 3; k++)
			v[k] += (float)(rand() % 20 - 10) * 0.1f;
		if (dir[2] == 1.0f)
			v[2] = (float)(rand() % 20) * 0.05f + dir[2] - 0.5f;
		VectorScale (v, speed, v);
		rand ();

		e = CL_SparkEmitterAdd (org, v, rnd * life, rnd * partlife);
		if (!e)
			break;
		e->swirl_radius = 0;
		e->gravity = gravity;
		e->kind = 52;
		e->scale = 2.0f;
		e->flamemod = flamemod;
		e->bounce = 1.15f;
	}
}

/*
===============
CL_ConcussionExplosion  (retail CL_ParseTEnt cases 45/46/56)

Rocket / big explosion: burning debris scaled by distance and cl_fireworks,
an orange light fading out over ~0.5s, a far-away flash sprite, the fireball
(sprites 111 + 110 moving out along the surface normal) and a lingering
smoke sprite (116) 48 units out, plus the explosion sound.
===============
*/
void CL_ConcussionExplosion (vec3_t org, vec3_t dir, int count, int type)
{
	vec3_t		pos, vel;
	float		dist, df, gravity, speed, k, r, up;
	int			n;
	trace_t		tr;
	cvar_t		*fw;

	if (count > 30)
		count = 30;
	VectorCopy (org, pos);

	dist = VectorDistance (pos, cl.refdef.vieworg);
	if (dist >= 1024.0f)
		df = 1.0f;
	else
		df = dist * (1.0f / 1024.0f) * 0.8f + 0.2f;
	if (type == TE_CONCUSSION_EXPLOSION_BIG)
		df += df;

	up = (dir[2] > 0) ? dir[2] : 0;
	gravity = ((dir[2] + 1.0f) * 0.35f + 0.3f) * (df * 800.0f);
	speed = (up + 1.0f) * 0.5f * (df * 400.0f);

	fw = Cvar_Get ("cl_fireworks", "1", CVAR_ARCHIVE);
	n = (int)((float)(int)fw->value * (float)(count / 3) * df);
	CL_ExplosionDebris (pos, dir, n, speed, 1.5f, 1.0f, gravity, 0);

	// KP-PORT: retail explosion_t type 5, 6 frames, light
	// 300 (1, 0.8, 0.5), started 100 ms in the past, scorch (r 64, -0.4)
	// laid at frame 4 by CL_AddExplosions.
	CL_KPExplosion (pos, KP_EX_POLY, 6, 300.0f, 1.0f, 0.8f, 0.5f,
		(float)(cl.frame.servertime - 100), 4, 64.0f, 0.4f);

	VectorMA (pos, 16.0f, dir, pos);

	if (VectorDistance (cl.refdef.vieworg, pos) > 128.0f)
	{
		tr = CL_PMTrace (cl.refdef.vieworg, vec3_origin, vec3_origin, pos);
		if (tr.fraction == 1.0f && !tr.startsolid)
			re.SpawnSprite (20, 1036, pos, vec3_origin, 0,
				0.3f, 1.0f, 0, 0.05f, 200.0f,
				KP_SpriteParam(500.0f), KP_SpriteParam(200.0f), KP_SpriteParam(500.0f));	// KP-PORT: retail 200/500/200/500
	}

	k = (float)(count / 30) + 1.0f;
	VectorScale (dir, (fabs (dir[2]) + 1.5f) * k * 19.2f, vel);
	r = frand () * 0.5f + 1.5f;

	re.SpawnSprite (111, 0, pos, vel, 0,
		frand () * 0.25f + 0.7f, 1.0f, 1.0f, 0, r * 20.0f,
		KP_SpriteParam(r * 60.0f * k), KP_SpriteParam(r * 24.0f), KP_SpriteParam(r * 72.0f * k));

	re.SpawnSprite (110, 1024, pos, vel, 0,
		frand () * 0.25f + 1.0f, 1.0f, 1.0f, 0, r * 40.0f,
		KP_SpriteParam(r * 60.0f * k), KP_SpriteParam(r * 48.0f), KP_SpriteParam(r * 72.0f * k));

	VectorMA (pos, 48.0f, dir, pos);

	re.SpawnSprite (116, 1024, pos, vec3_origin, 0,
		frand () * 0.25f + 2.0f, 1.0f, 1.0f, -2.9f, r * 40.0f,
		KP_SpriteParam(r * 60.0f * k), KP_SpriteParam(r * 48.0f), KP_SpriteParam(r * 72.0f * k));

	S_StartSound (pos, 0, 0, S_RegisterSound ((type == TE_CONCUSSION_EXPLOSION_BIG)
		? "world/explosion2.wav" : "world/explosion1.wav"), 1.0f, ATTN_NORM, 0);
}


/*
=============================================================================

LIGHTMAP BURNS

Retail keeps a 32-slot queue (sub_417B20 allocates, CL_AddTEnts flushes it
into V_AddBurn every frame). This port adds a delay so an explosion's scorch
can land 300ms after the blast, as retail's explosion_t does at its frame 4.

=============================================================================
*/

typedef struct
{
	qboolean	active;
	int			time;			// cl.time at which to apply
	vec3_t		origin;
	float		radius, intensity;
	vec3_t		color;
} kp_burnreq_t;

#define KP_MAX_BURNREQ	32
static kp_burnreq_t	kp_burnq[KP_MAX_BURNREQ];

static void CL_ClearBurns (void)
{
	memset (kp_burnq, 0, sizeof(kp_burnq));
}

void CL_QueueBurn (vec3_t org, float radius, float intensity, float r, float g, float b, int delay)
{
	int				i;
	kp_burnreq_t	*q;

	for (i = 0, q = kp_burnq; i < KP_MAX_BURNREQ; i++, q++)
		if (!q->active)
			break;
	if (i == KP_MAX_BURNREQ)
		return;

	q->active = true;
	q->time = cl.time + delay;
	VectorCopy (org, q->origin);
	q->radius = radius;
	q->intensity = intensity;
	q->color[0] = r;
	q->color[1] = g;
	q->color[2] = b;
}

void CL_AddBurns (void)
{
	int				i;
	kp_burnreq_t	*q;

	for (i = 0, q = kp_burnq; i < KP_MAX_BURNREQ; i++, q++)
	{
		if (!q->active)
			continue;
		if (q->time > cl.time + 1000)		// clock went backwards (level change)
			q->active = false;
		else if (q->time <= cl.time)
		{
			V_AddBurn (q->origin, q->radius, q->intensity, q->color[0], q->color[1], q->color[2]);
			q->active = false;
		}
	}
}

// retail CL_ParseTEnt case 53 (TE_ART_BURN, the game's LightPaint tool)
void CL_ArtBurn (vec3_t org, float radius, float intensity, float r, float g, float b)
{
	CL_QueueBurn (org, radius, intensity, r, g, b, 0);
}

// retail CL_ParseTEnt case 44 (TE_BURN_TO_A_CRISP, a burnt-out corpse)
void CL_BurnToACrisp (vec3_t org)
{
	CL_QueueBurn (org, 96.0f, -1.0f, 1.0f, 1.0f, 1.0f, 0);
}

/*
===============
CL_Explosion  (retail CL_ParseTEnt cases 6/47/49: TE_EXPLOSION1/1B/1C)

1 and 1C throw burning debris (count = cnt * cl_fireworks, scaled by the
wire scale byte); 1 and 1B draw the fireball (sprites 111 + 110 40 units out
along the normal), the fading orange light and the 300ms-delayed scorch.
===============
*/
void CL_Explosion (vec3_t org, vec3_t dir, int count, int scale, int type)
{
	vec3_t		pos, vel;
	float		sc, df, gravity, speed, up, k, r;
	cvar_t		*fw;

	if (count > 30)
		count = 30;
	if (scale != 0 && scale <= 100)
		sc = (float)scale * 0.1f;
	else
		sc = 1.0f;

	VectorMA (org, 5.0f, dir, pos);

	if (type == TE_EXPLOSION1 || type == TE_EXPLOSION1C)
	{
		up = (dir[2] > 0) ? dir[2] : 0;
		df = sc * 0.2f;
		gravity = ((dir[2] + 1.0f) * 0.35f + 0.3f) * df * 800.0f;
		speed = (up + 1.0f) * 0.5f * df * 400.0f;
		fw = Cvar_Get ("cl_fireworks", "1", CVAR_ARCHIVE);
		CL_ExplosionDebris (pos, dir, count * (int)fw->value, speed, 1.5f, 1.0f, gravity, 0);
		if (type == TE_EXPLOSION1C)
			return;
	}

	// KP-PORT: retail explosion_t type 5, 6 frames, light
	// 300 (1, 0.8, 0.5), scorch r 64 / -0.4 at frame 4
	CL_KPExplosion (pos, KP_EX_POLY, 6, 300.0f, 1.0f, 0.8f, 0.5f,
		(float)(cl.frame.servertime - 100), 4, 64.0f, 0.4f);

	VectorMA (pos, 40.0f, dir, pos);
	k = (float)(count / 30) + 1.0f;
	VectorScale (dir, (1.5f - dir[2]) * k * 12.8f, vel);
	r = frand () + 1.5f;

	re.SpawnSprite (111, 0, pos, vel, 0,
		frand () * 0.25f + 0.7f, 1.0f, 1.0f, 0, r * 40.0f,
		KP_SpriteParam(r * 60.0f * k), KP_SpriteParam(r * 48.0f), KP_SpriteParam(r * 72.0f * k));
	re.SpawnSprite (110, 0, pos, vel, 0,
		frand () * 0.25f + 1.0f, 1.0f, 1.0f, 0, r * 40.0f,
		KP_SpriteParam(r * 60.0f * k), KP_SpriteParam(r * 48.0f), KP_SpriteParam(r * 72.0f * k));

	S_StartSound (pos, 0, 0, S_RegisterSound ("world/explosion1.wav"), 1.0f, ATTN_NORM, 0);
}
