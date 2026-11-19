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

#include "qcommon.h"



#define	STEPSIZE	18

// all of the locals will be zeroed before each
// pmove, just to make damn sure we don't have
// any differences when running on client or server

typedef struct
{
	vec3_t		origin;			// full float precision
	vec3_t		velocity;		// full float precision

	vec3_t		forward, right, up;
	float		frametime;


	csurface_t	*groundsurface;
	cplane_t	groundplane;
	int			groundcontents;

	vec3_t		previous_origin;
	qboolean	ladder;
} pml_t;

pmove_t		*pm;
pml_t		pml;

// KP-PORT: retail 0x698720, the vehicle terrain tilt [PITCH, 0, ROLL] measured
// by PM_VehicleTilt. It sits outside pml_t, so it is not cleared per Pmove and
// keeps its value between calls; the client's prediction copies it into
// cl_vehicle_tilt for the vehicle camera (CL_PredictMovement).
vec3_t		pm_vehicle_tilt;


// movement parameters
float	pm_stopspeed = 100;
float	pm_maxspeed = 300;
float	pm_duckspeed = 100;
float	pm_accelerate = 10;
float	pm_airaccelerate = 0;
float	pm_wateraccelerate = 10;
float	pm_friction = 6;
float	pm_waterfriction = 1;
float	pm_waterspeed = 400;

// sv_noclipspeed (server/sv_main.c): noclip/spectator speed factor, see
// PM_FlyMove. Client prediction reads the local value, so on a remote server
// with a different setting noclip movement is mispredicted.
extern cvar_t	*sv_noclipspeed;

/*

  walking up a step should kill some velocity

*/


/*
==================
PM_ClipVelocity

Slide off of the impacting object
returns the blocked flags (1 = floor, 2 = step / wall)
==================
*/
#define	STOP_EPSILON	0.1

void PM_ClipVelocity (vec3_t in, vec3_t normal, vec3_t out, float overbounce)
{
	float	backoff;
	float	change;
	int		i;
	
	backoff = DotProduct (in, normal) * overbounce;

	for (i=0 ; i<3 ; i++)
	{
		change = normal[i]*backoff;
		out[i] = in[i] - change;
		if (out[i] > -STOP_EPSILON && out[i] < STOP_EPSILON)
			out[i] = 0;
	}
}




/*
==================
PM_StepSlideMove

Each intersection will try to step over the obstruction instead of
sliding along it.

Returns a new origin, velocity, and contact entity
Does not modify any world state?
==================
*/
#define	MIN_STEP_NORMAL	0.7		// can't step up onto very steep slopes
#define	MAX_CLIP_PLANES	5
void PM_StepSlideMove_ (void)
{
	int			bumpcount, numbumps;
	vec3_t		dir;
	float		d;
	int			numplanes;
	vec3_t		planes[MAX_CLIP_PLANES];
	vec3_t		primal_velocity;
	int			i, j;
	trace_t	trace;
	vec3_t		end;
	float		time_left;
	
	numbumps = 4;
	
	VectorCopy (pml.velocity, primal_velocity);
	numplanes = 0;
	
	time_left = pml.frametime;

	for (bumpcount=0 ; bumpcount<numbumps ; bumpcount++)
	{
		for (i=0 ; i<3 ; i++)
			end[i] = pml.origin[i] + time_left * pml.velocity[i];

		trace = pm->trace (pml.origin, pm->mins, pm->maxs, end);

		if (trace.allsolid)
		{	// entity is trapped in another solid
			pml.velocity[2] = 0;	// don't build up falling damage
			return;
		}

		if (trace.fraction > 0)
		{	// actually covered some distance
			VectorCopy (trace.endpos, pml.origin);
			numplanes = 0;
		}

		if (trace.fraction == 1)
			 break;		// moved the entire distance

		// save entity for contact
		if (pm->numtouch < MAXTOUCH && trace.ent)
		{
			pm->touchents[pm->numtouch] = trace.ent;
			pm->numtouch++;
		}
		
		time_left -= time_left * trace.fraction;

		// slide along this plane
		if (numplanes >= MAX_CLIP_PLANES)
		{	// this shouldn't really happen
			VectorCopy (vec3_origin, pml.velocity);
			break;
		}

		VectorCopy (trace.plane.normal, planes[numplanes]);
		numplanes++;

		// KP-PORT: retail PM_SlideMove 0x434EB0 -- a wall (steep plane) hit
		// sets wall_collision (read by the game's vehicle code)
		if (fabs (trace.plane.normal[2]) < 0.6)
			pm->wall_collision = 1;

#if 0
	float		rub;

		//
		// modify velocity so it parallels all of the clip planes
		//
		if (numplanes == 1)
		{	// go along this plane
			VectorCopy (pml.velocity, dir);
			VectorNormalize (dir);
			rub = 1.0 + 0.5 * DotProduct (dir, planes[0]);

			// slide along the plane
			PM_ClipVelocity (pml.velocity, planes[0], pml.velocity, 1.01);
			// rub some extra speed off on xy axis
			// not on Z, or you can scrub down walls
			pml.velocity[0] *= rub;
			pml.velocity[1] *= rub;
			pml.velocity[2] *= rub;
		}
		else if (numplanes == 2)
		{	// go along the crease
			VectorCopy (pml.velocity, dir);
			VectorNormalize (dir);
			rub = 1.0 + 0.5 * DotProduct (dir, planes[0]);

			// slide along the plane
			CrossProduct (planes[0], planes[1], dir);
			d = DotProduct (dir, pml.velocity);
			VectorScale (dir, d, pml.velocity);

			// rub some extra speed off
			VectorScale (pml.velocity, rub, pml.velocity);
		}
		else
		{
//			Con_Printf ("clip velocity, numplanes == %i\n",numplanes);
			VectorCopy (vec3_origin, pml.velocity);
			break;
		}

#else
//
// modify original_velocity so it parallels all of the clip planes
//
		for (i=0 ; i<numplanes ; i++)
		{
			PM_ClipVelocity (pml.velocity, planes[i], pml.velocity, 1.01);
			for (j=0 ; j<numplanes ; j++)
				if (j != i)
				{
					if (DotProduct (pml.velocity, planes[j]) < 0)
						break;	// not ok
				}
			if (j == numplanes)
				break;
		}
		
		if (i != numplanes)
		{	// go along this plane
		}
		else
		{	// go along the crease
			if (numplanes != 2)
			{
//				Con_Printf ("clip velocity, numplanes == %i\n",numplanes);
				VectorCopy (vec3_origin, pml.velocity);
				break;
			}
			CrossProduct (planes[0], planes[1], dir);
			d = DotProduct (dir, pml.velocity);
			VectorScale (dir, d, pml.velocity);
		}
#endif
		//
		// if velocity is against the original velocity, stop dead
		// to avoid tiny occilations in sloping corners
		//
		if (DotProduct (pml.velocity, primal_velocity) <= 0)
		{
			VectorCopy (vec3_origin, pml.velocity);
			break;
		}
	}

	if (pm->s.pm_time)
	{
		VectorCopy (primal_velocity, pml.velocity);
	}

	// KP-PORT: retail PM_SlideMove 0x434EB0 -- stick to the ground: when
	// standing on something and not moving up, trace down 400 units per
	// second of this move and put the player on the floor if it is that
	// close. Stock Q2 has no such step, so walking down slopes and stairs
	// left the ground (and mispredicted against retail servers).
	if (pm->groundentity && pml.velocity[2] <= 0)
	{
		VectorCopy (pml.origin, end);
		end[2] -= pml.frametime * 400;
		trace = pm->trace (pml.origin, pm->mins, pm->maxs, end);
		if (trace.fraction < 1.0 && !trace.startsolid)
			VectorCopy (trace.endpos, pml.origin);
	}

	// KP-PORT: retail PM_SlideMove 0x434EB0 -- bike/car: after losing more
	// than 10 units/s of speed against a wall that is not floor or ceiling,
	// bounce off it (half along the old direction, half along the wall
	// normal), with a hop off near-vertical walls. Vehicles only; reached
	// with g_vehicle_test.
	if (pm->s.pm_type == PM_BIKE || pm->s.pm_type == PM_CAR)
	{
		float	oldspeed = VectorLength (primal_velocity);

		if (oldspeed - VectorLength (pml.velocity) > 10)
		{
			for (i=0 ; i<3 ; i++)
				end[i] = pml.origin[i] + primal_velocity[i];
			trace = pm->trace (pml.origin, pm->mins, pm->maxs, end);
			if (trace.fraction < 1.0 && trace.plane.normal[2] < 0.5 && trace.plane.normal[2] > -0.8)
			{
				VectorNormalize2 (primal_velocity, dir);
				VectorAdd (dir, trace.plane.normal, dir);
				VectorNormalize (dir);
				VectorScale (dir, oldspeed, pml.velocity);
				if (trace.plane.normal[2] > -0.3)
					pml.velocity[2] += 180;
				pm->groundentity = NULL;
			}
		}
	}
}

/*
==================
PM_StepSlideMove

==================
*/
void PM_StepSlideMove (void)
{
	vec3_t		start_o, start_v;
	vec3_t		down_o, down_v;
	trace_t		trace;
	float		down_dist, up_dist;
//	vec3_t		delta;
	vec3_t		up, down;

	VectorCopy (pml.origin, start_o);
	VectorCopy (pml.velocity, start_v);

	PM_StepSlideMove_ ();

	VectorCopy (pml.origin, down_o);
	VectorCopy (pml.velocity, down_v);

	VectorCopy (start_o, up);
	up[2] += STEPSIZE;

	trace = pm->trace (up, pm->mins, pm->maxs, up);
	if (trace.allsolid)
		return;		// can't step up

	// try sliding above
	VectorCopy (up, pml.origin);
	VectorCopy (start_v, pml.velocity);

	PM_StepSlideMove_ ();

	// push down the final amount
	VectorCopy (pml.origin, down);
	down[2] -= STEPSIZE;
	trace = pm->trace (pml.origin, pm->mins, pm->maxs, down);
	if (!trace.allsolid)
	{
		VectorCopy (trace.endpos, pml.origin);
	}

#if 0
	VectorSubtract (pml.origin, up, delta);
	up_dist = DotProduct (delta, start_v);

	VectorSubtract (down_o, start_o, delta);
	down_dist = DotProduct (delta, start_v);
#else
	VectorCopy(pml.origin, up);

	// decide which one went farther
    down_dist = (down_o[0] - start_o[0])*(down_o[0] - start_o[0])
        + (down_o[1] - start_o[1])*(down_o[1] - start_o[1]);
    up_dist = (up[0] - start_o[0])*(up[0] - start_o[0])
        + (up[1] - start_o[1])*(up[1] - start_o[1]);
#endif

	if (down_dist > up_dist || trace.plane.normal[2] < MIN_STEP_NORMAL)
	{
		VectorCopy (down_o, pml.origin);
		VectorCopy (down_v, pml.velocity);
		return;
	}
	//!! Special case
	// if we were walking along a plane, then we need to copy the Z over
	pml.velocity[2] = down_v[2];
}


/*
==================
PM_Friction

Handles both ground friction and water friction
==================
*/
void PM_Friction (void)
{
	float	*vel;
	float	speed, newspeed, control;
	float	friction;
	float	drop;

	// Kingpin: cars have their own physics, no friction here
	if (pm->s.pm_type == PM_CAR)
		return;

	vel = pml.velocity;

	speed = sqrt(vel[0]*vel[0] + vel[1]*vel[1] +vel[2]*vel[2]);
	if (speed < 1)
	{
		vel[0] = 0;
		vel[1] = 0;
		return;
	}

	drop = 0;

// apply ground friction
	if ((pm->groundentity && pml.groundsurface && !(pml.groundsurface->flags & SURF_SLICK) ) || pml.ladder)
	{
		friction = pm_friction;

		// Kingpin: vehicles have much less ground friction
		if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_HOVERCAR || pm->s.pm_type == PM_BIKE)
		{
			friction *= 0.1;
			if (pm->s.pm_type == PM_BIKE && VectorLength(pml.velocity) > 1000.0)
				friction *= 0.3;
		}

		control = speed < pm_stopspeed ? pm_stopspeed : speed;
		drop += control*friction*pml.frametime;
	}

// apply water friction even if just wading
	if (pm->waterlevel >= 2 && !pml.ladder)
		drop += pm->waterlevel * pm_waterfriction * pml.frametime * speed;
	// Kingpin: jetpack air friction
	else if (pm->s.pm_type == PM_NORMAL_WITH_JETPACK)
		drop += 2 * pm_waterfriction * pml.frametime * speed;

// scale the velocity
	newspeed = speed - drop;
	if (newspeed < 0)
		newspeed = 0;
	newspeed /= speed;

	vel[0] = vel[0] * newspeed;
	vel[1] = vel[1] * newspeed;
	vel[2] = vel[2] * newspeed;
}


/*
==============
PM_Accelerate

Handles user intended acceleration
==============
*/
void PM_Accelerate (vec3_t wishdir, float wishspeed, float accel)
{
	int			i, type = pm->s.pm_type;
	float		addspeed, accelspeed, currentspeed, speed;
	vec3_t		dir;
	// KP-PORT: retail 0x4357F0 vehicle handling. pm_type 2-5 only occur with
	// g_vehicle_test; the steering state is static in retail too.
	static float	blend;		// retail 0x480D58
	static vec3_t	steer;		// retail 0x480D5C
	static vec3_t	veldir;		// retail 0x480D68

	if (type == PM_CAR)
		return;

	if (type == PM_HOVERCAR_GROUND || type == PM_HOVERCAR
		|| (type == PM_BIKE && pm->cmd.forwardmove >= 0))
	{
		// twice the speed, acceleration growing with speed; pushing
		// against the motion brakes along the facing
		wishspeed += wishspeed;
		accel *= VectorLength (pml.velocity) / (pm_maxspeed + pm_maxspeed) * 0.08f + 0.02f;
		if (type == PM_BIKE)
			accel *= 0.75f;
		if (VectorNormalize2 (pml.velocity, dir) > 0 && DotProduct (dir, wishdir) < 0)
		{
			wishspeed = 0;
			VectorCopy (pml.forward, wishdir);
		}
	}

	// grounded vehicles accelerate only on the ground
	if ((type != PM_HOVERCAR_GROUND && type != PM_BIKE) || pm->groundentity)
	{
		currentspeed = DotProduct (pml.velocity, wishdir);
		addspeed = wishspeed - currentspeed;
		if (addspeed > 0)
		{
			accelspeed = accel*pml.frametime*wishspeed;
			if (accelspeed > addspeed)
				accelspeed = addspeed;
			wishspeed = accelspeed;		// retail reuses the variable below

			for (i=0 ; i<3 ; i++)
				pml.velocity[i] += accelspeed*wishdir[i];
		}
	}

	// vehicles: turn the velocity toward the wish direction (or the facing)
	if (((type == PM_HOVERCAR_GROUND || type == PM_HOVERCAR) && pm->cmd.forwardmove > 0)
		|| (type == PM_BIKE && VectorLength (pml.velocity) > 0))
	{
		speed = VectorNormalize2 (pml.velocity, veldir);
		blend = pml.frametime + pml.frametime;
		if (type == PM_BIKE && pm->groundentity)
			blend = 1.0f;
		if (!wishdir[0] && !wishdir[1])
		{
			if (DotProduct (pml.forward, veldir) <= 0)
				VectorScale (pml.forward, -blend, steer);
			else
				VectorScale (pml.forward, blend, steer);
		}
		else if (DotProduct (pml.forward, veldir) <= 0)
		{
			if (pm->cmd.forwardmove <= 0)
				return;
			// retail; the velocity is replaced below anyway, and steer
			// keeps its value from the last call
			VectorMA (pml.velocity, wishspeed + wishspeed, wishdir, pml.velocity);
		}
		else if (pm->cmd.forwardmove >= 0)
			VectorScale (wishdir, blend, steer);
		else
			VectorScale (pml.forward, blend, steer);
		VectorMA (steer, 1 - blend, veldir, steer);
		VectorNormalize (steer);
		VectorScale (steer, speed, pml.velocity);
	}
}

void PM_AirAccelerate (vec3_t wishdir, float wishspeed, float accel)
{
	int			i;
	float		addspeed, accelspeed, currentspeed, wishspd = wishspeed;
		
	if (wishspd > 30)
		wishspd = 30;
	currentspeed = DotProduct (pml.velocity, wishdir);
	addspeed = wishspd - currentspeed;
	if (addspeed <= 0)
		return;
	accelspeed = accel * wishspeed * pml.frametime;
	if (accelspeed > addspeed)
		accelspeed = addspeed;
	// Kingpin (retail 0x435B50): vehicles steer less in the air
	if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_HOVERCAR || pm->s.pm_type == PM_BIKE)
		accelspeed *= 0.6f;
	
	for (i=0 ; i<3 ; i++)
		pml.velocity[i] += accelspeed*wishdir[i];	
}

/*
=============
PM_AddCurrents
=============
*/
void PM_AddCurrents (vec3_t	wishvel)
{
	vec3_t	v;
	float	s;

	//
	// account for ladders
	//

	if (pml.ladder && fabs(pml.velocity[2]) <= 200)
	{
		if ((pm->viewangles[PITCH] <= -15) && (pm->cmd.forwardmove > 0))
			wishvel[2] = 200;
		else if ((pm->viewangles[PITCH] >= 15) && (pm->cmd.forwardmove > 0))
			wishvel[2] = -200;
		else if (pm->cmd.upmove > 0)
			wishvel[2] = 200;
		else if (pm->cmd.upmove < 0)
			wishvel[2] = -200;
		else
			wishvel[2] = 0;

		// limit horizontal speed when on a ladder
		if (wishvel[0] < -25)
			wishvel[0] = -25;
		else if (wishvel[0] > 25)
			wishvel[0] = 25;

		if (wishvel[1] < -25)
			wishvel[1] = -25;
		else if (wishvel[1] > 25)
			wishvel[1] = 25;
	}


	//
	// add water currents
	//

	if (pm->watertype & MASK_CURRENT)
	{
		VectorClear (v);

		if (pm->watertype & CONTENTS_CURRENT_0)
			v[0] += 1;
		if (pm->watertype & CONTENTS_CURRENT_90)
			v[1] += 1;
		if (pm->watertype & CONTENTS_CURRENT_180)
			v[0] -= 1;
		if (pm->watertype & CONTENTS_CURRENT_270)
			v[1] -= 1;
		if (pm->watertype & CONTENTS_CURRENT_UP)
			v[2] += 1;
		if (pm->watertype & CONTENTS_CURRENT_DOWN)
			v[2] -= 1;

		s = pm_waterspeed;
		if ((pm->waterlevel == 1) && (pm->groundentity))
			s /= 2;

		VectorMA (wishvel, s, v, wishvel);
	}

	//
	// add conveyor belt velocities
	//

	if (pm->groundentity)
	{
		VectorClear (v);

		if (pml.groundcontents & CONTENTS_CURRENT_0)
			v[0] += 1;
		if (pml.groundcontents & CONTENTS_CURRENT_90)
			v[1] += 1;
		if (pml.groundcontents & CONTENTS_CURRENT_180)
			v[0] -= 1;
		if (pml.groundcontents & CONTENTS_CURRENT_270)
			v[1] -= 1;
		if (pml.groundcontents & CONTENTS_CURRENT_UP)
			v[2] += 1;
		if (pml.groundcontents & CONTENTS_CURRENT_DOWN)
			v[2] -= 1;

		VectorMA (wishvel, 100 /* pm->groundentity->speed */, v, wishvel);
	}
}


/*
===================
PM_WaterMove

===================
*/
void PM_WaterMove (void)
{
	int		i;
	vec3_t	wishvel;
	float	wishspeed;
	vec3_t	wishdir;

//
// user intentions
//
	for (i=0 ; i<3 ; i++)
		wishvel[i] = pml.forward[i]*pm->cmd.forwardmove + pml.right[i]*pm->cmd.sidemove;

	if (!pm->cmd.forwardmove && !pm->cmd.sidemove && !pm->cmd.upmove)
		wishvel[2] -= 60;		// drift towards bottom
	else
		wishvel[2] += pm->cmd.upmove;

	PM_AddCurrents (wishvel);

	VectorCopy (wishvel, wishdir);
	wishspeed = VectorNormalize(wishdir);

	if (wishspeed > pm_maxspeed)
	{
		VectorScale (wishvel, pm_maxspeed/wishspeed, wishvel);
		wishspeed = pm_maxspeed;
	}
	wishspeed *= 0.5;

	PM_Accelerate (wishdir, wishspeed, pm_wateraccelerate);

	PM_StepSlideMove ();
}


/*
===================
PM_AirMove

===================
*/
/*
=============
PM_VehicleTilt

KP-PORT: retail PM_AirMove 0x43641C..0x436783. Measures the ground slope
under a grounded hovercar or bike with pairs of 128-unit downward box traces
10 units either side (right/left for the hovercar's roll, front/back for
the pitch) and stores the angles in pm_vehicle_tilt. Only reached with
g_vehicle_test set (the vehicle pm_types are never used otherwise).
=============
*/
static void PM_VehicleTilt (void)
{
	static vec3_t	tmins = {-4, -4, 0};	// retail 0x4577EC
	static vec3_t	tmaxs = { 4,  4, 4};	// retail 0x4577F8
	vec3_t			start, end, end1, dir, ang;
	trace_t			tr;

	if (pm->s.pm_type == PM_BIKE)
		pm_vehicle_tilt[ROLL] = 0;
	else
	{
		VectorMA (pml.origin, 10, pml.right, start);
		start[2] = pml.origin[2];
		VectorCopy (start, end);
		end[2] = pml.origin[2] - 128;
		tr = pm->trace (start, tmins, tmaxs, end);
		VectorCopy (tr.endpos, end1);

		VectorMA (pml.origin, -10, pml.right, start);
		start[2] = pml.origin[2];
		VectorCopy (start, end);
		end[2] = pml.origin[2] - 128;
		tr = pm->trace (start, tmins, tmaxs, end);

		VectorSubtract (tr.endpos, end1, dir);	// left - right
		VectorNormalize (dir);
		vectoangles (dir, ang);
		pm_vehicle_tilt[ROLL] = ang[PITCH];
		if (ang[PITCH] > 180)
			pm_vehicle_tilt[ROLL] = ang[PITCH] - 360;
		if (pm_vehicle_tilt[ROLL] < -180)
			pm_vehicle_tilt[ROLL] += 360;
	}

	VectorMA (pml.origin, 10, pml.forward, start);
	start[2] = pml.origin[2];
	VectorCopy (start, end);
	end[2] = pml.origin[2] - 128;
	tr = pm->trace (start, tmins, tmaxs, end);
	VectorCopy (tr.endpos, end1);

	VectorMA (pml.origin, -10, pml.forward, start);
	start[2] = pml.origin[2];
	VectorCopy (start, end);
	end[2] = pml.origin[2] - 128;
	tr = pm->trace (start, tmins, tmaxs, end);

	VectorSubtract (tr.endpos, end1, dir);		// back - front
	VectorNormalize (dir);
	vectoangles (dir, ang);
	pm_vehicle_tilt[PITCH] = -ang[PITCH];
	if (pm_vehicle_tilt[PITCH] > 180)
		pm_vehicle_tilt[PITCH] -= 360;
	if (pm_vehicle_tilt[PITCH] < -180)
		pm_vehicle_tilt[PITCH] += 360;
	pm_vehicle_tilt[YAW] = 0;
}

void PM_AirMove (void)
{
	int			i;
	vec3_t		wishvel;
	float		fmove, smove;
	vec3_t		wishdir;
	float		wishspeed;
	float		maxspeed;

	fmove = pm->cmd.forwardmove;
	smove = pm->cmd.sidemove;

	// Kingpin: bikes barely reverse and can't strafe
	if (pm->s.pm_type == PM_BIKE)
	{
		if (fmove < 0)
			fmove *= 0.1f;
		smove = 0;
	}

	for (i=0 ; i<2 ; i++)
		wishvel[i] = pml.forward[i]*fmove + pml.right[i]*smove;

	if (pm->s.pm_type == PM_HOVERCAR)
	{
		// Kingpin: hovercars fly where you look (retail 0x435FF8 levels
		// the right vector first)
		pml.right[2] = 0;
		VectorNormalize (pml.forward);
		VectorNormalize (pml.right);
		for (i=0 ; i<3 ; i++)
			wishvel[i] = pml.forward[i]*fmove + pml.right[i]*smove;
		wishvel[2] += pm->cmd.upmove;
	}
	else
	{
		wishvel[2] = 0;
	}

	PM_AddCurrents (wishvel);

	VectorCopy (wishvel, wishdir);
	wishspeed = VectorNormalize(wishdir);

	maxspeed = (pm->s.pm_flags & PMF_DUCKED) ? pm_duckspeed : pm_maxspeed;

	// Kingpin: vehicles move twice as fast
	if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_HOVERCAR || pm->s.pm_type == PM_BIKE)
		maxspeed *= 2;

	if (wishspeed > maxspeed)
	{
		VectorScale (wishvel, maxspeed/wishspeed, wishvel);
		wishspeed = maxspeed;
	}

	if (pm->s.pm_type == PM_HOVERCAR)
	{
		// Kingpin: hovercars accelerate mid-air, with their own rate
		// (retail dword_4577E8 = 3, not pm_accelerate)
		PM_Accelerate (wishdir, wishspeed, 3);
		if (!pml.velocity[0] && !pml.velocity[1] && !pml.velocity[2])
			return;
		PM_StepSlideMove ();
		return;
	}

	if (pm->s.pm_type == PM_NORMAL_WITH_JETPACK && !pm->groundentity)
	{
		// Kingpin: dampened jetpack air control
		PM_Accelerate (wishdir, wishspeed, pm_accelerate * (1.0f/6.0f));
		if (!pml.velocity[0] && !pml.velocity[1] && !pml.velocity[2])
			return;
		PM_StepSlideMove ();
		return;
	}

	if ( pml.ladder )
	{
		PM_Accelerate (wishdir, wishspeed, pm_accelerate);
		if (!wishvel[2])
		{
			if (pml.velocity[2] > 0)
			{
				pml.velocity[2] -= pm->s.gravity * pml.frametime;
				if (pml.velocity[2] < 0)
					pml.velocity[2]  = 0;
			}
			else
			{
				pml.velocity[2] += pm->s.gravity * pml.frametime;
				if (pml.velocity[2] > 0)
					pml.velocity[2] = 0;
			}
		}
		PM_StepSlideMove ();
	}
	else if ( pm->groundentity
		|| pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_BIKE )
	{
		// KP-PORT: retail PM_AirMove 0x436329..0x43640C. Walking on ground --
		// and grounded vehicles even while airborne -- as in Q2: vertical
		// speed zeroed before accelerating (on the ground only), and a player
		// standing still skips the move; vehicles always move and then
		// measure the slope under them.
		if (pm->groundentity)
			pml.velocity[2] = 0;
		PM_Accelerate (wishdir, wishspeed, pm_accelerate);
		pml.velocity[2] -= pm->s.gravity * pml.frametime;
		if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_BIKE
			|| pml.velocity[0] || pml.velocity[1])
			PM_StepSlideMove ();
		if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_BIKE)
			PM_VehicleTilt ();
	}
	else
	{
		// not on ground, so little effect on velocity
		PM_AirAccelerate (wishdir, wishspeed, pm_accelerate);
		// add gravity
		pml.velocity[2] -= pm->s.gravity * pml.frametime;
		PM_StepSlideMove ();
	}
}



/*
=============
PM_CatagorizePosition
=============
*/
void PM_CatagorizePosition (void)
{
	vec3_t		point;
	int			cont;
	trace_t		trace;
	int			sample1;
	int			sample2;

// if the player hull point one unit down is solid, the player
// is on ground

// see if standing on something solid
	point[0] = pml.origin[0];
	point[1] = pml.origin[1];
	point[2] = pml.origin[2] - 0.25;

	// Kingpin: vehicles stay grounded while moving uphill faster
	if (pml.velocity[2] > ((pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_BIKE) ? 360 : 180))
	{
		pm->s.pm_flags &= ~PMF_ON_GROUND;
		pm->groundentity = NULL;
	}
	else
	{
		trace = pm->trace (pml.origin, pm->mins, pm->maxs, point);
		pml.groundplane = trace.plane;
		pml.groundsurface = trace.surface;
		pml.groundcontents = trace.contents;

		// Kingpin: footstep surface type for sound selection
		if (trace.surface)
		{
			if (trace.surface->flags & SURF_CONCRETE)
				pm->footsteptype = 0;	// KP-PORT: retail 0x4367A0 tests concrete first
			else if (trace.surface->flags & SURF_FABRIC)
				pm->footsteptype = 1;
			else if (trace.surface->flags & SURF_GRAVEL)
				pm->footsteptype = 2;
			else if (trace.surface->flags & SURF_METAL)
				pm->footsteptype = 3;
			else if (trace.surface->flags & SURF_METAL_L)
				pm->footsteptype = 4;
			else if (trace.surface->flags & SURF_SNOW)
				pm->footsteptype = 5;
			else if (trace.surface->flags & SURF_TILE)
				pm->footsteptype = 6;
			else if (trace.surface->flags & SURF_WOOD)
				pm->footsteptype = 7;
			else if (trace.surface->flags & SURF_WATER)
				pm->footsteptype = 8;
			else
				pm->footsteptype = 0;	// SURF_CONCRETE / default
		}
		else
		{
			pm->footsteptype = 0;
		}

		// KP-PORT: retail PM_CatagorizePosition 0x4367A0 (= Q2 3.21): on the
		// ground when the trace hit something that is floor-like, or when it
		// starts in solid. The previous test refused both startsolid and
		// allsolid, so a player wedged into a brush counted as airborne.
		if (trace.ent && (trace.plane.normal[2] >= 0.7 || trace.startsolid))
		{
			pm->groundentity = trace.ent;

			// hitting solid ground will end a waterjump
			if (pm->s.pm_flags & PMF_TIME_WATERJUMP)
			{
				pm->s.pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND | PMF_TIME_TELEPORT);
				pm->s.pm_time = 0;
			}

			if (! (pm->s.pm_flags & PMF_ON_GROUND) )
			{	// just hit the ground
				pm->s.pm_flags |= PMF_ON_GROUND;

				if (pml.velocity[2] < -200)
				{
					pm->s.pm_flags |= PMF_TIME_LAND;
					if (pml.velocity[2] < -400)
						pm->s.pm_time = 25;		// hard landing
					else
						pm->s.pm_time = 18;		// soft landing
				}
			}
		}
		else
		{
			pm->groundentity = NULL;
			pm->s.pm_flags &= ~PMF_ON_GROUND;
		}

		if (pm->numtouch < MAXTOUCH && trace.ent)
		{
			pm->touchents[pm->numtouch] = trace.ent;
			pm->numtouch++;
		}
	}

// get waterlevel, accounting for ducking
	pm->waterlevel = 0;
	pm->watertype = 0;

	sample2 = (int)(pm->viewheight - pm->mins[2]);
	sample1 = sample2 / 2;

	point[2] = pml.origin[2] + pm->mins[2] + 1;
	cont = pm->pointcontents (point);

	if (cont & (CONTENTS_WATER | CONTENTS_SLIME | CONTENTS_LAVA))
	{
		pm->watertype = cont;
		pm->waterlevel = 1;

		point[2] = pml.origin[2] + pm->mins[2] + sample1;
		cont = pm->pointcontents (point);
		if (cont & (CONTENTS_WATER | CONTENTS_SLIME | CONTENTS_LAVA))
		{
			pm->waterlevel = 2;

			point[2] = pml.origin[2] + pm->mins[2] + sample2;
			cont = pm->pointcontents (point);
			if (cont & (CONTENTS_WATER | CONTENTS_SLIME | CONTENTS_LAVA))
				pm->waterlevel = 3;
		}
	}

	// Kingpin: wading counts as a water footstep
	if (pm->waterlevel == 1)
		pm->footsteptype = 8;
}


/*
=============
PM_CheckJump
=============
*/
void PM_CheckJump (void)
{
	// Kingpin: this whole function must operate on pml.velocity[2] (the
	// float working copy), not pm->s.velocity[2] (the compressed short
	// network field) -- PM_SnapPosition() unconditionally rebuilds
	// pm->s.velocity FROM pml.velocity at the end of every Pmove() call,
	// so a direct write to pm->s.velocity[2] here is silently discarded
	// before it can ever affect real movement. An earlier port pass had
	// every branch below (jetpack thrust, hovercar hop, ground jump,
	// water-exit jump) writing to the wrong one -- confirmed against the
	// real retail decompile (decomp/engine/qcommon__pmove.c/00436BB0_
	// PM_CheckJump.c), which uses dword_6986B4 (== pml.velocity[2])
	// throughout, never the raw pm+14 short field. This is the real
	// root cause of the "+moveup does nothing / can't jump" report.

	// Kingpin: jetpack vertical thrust
	if (pm->s.pm_type == PM_NORMAL_WITH_JETPACK)
	{
		if (pm->cmd.upmove)
		{
			// retail 0x436BB0: the full float is added (no short truncation)
			if (pm->cmd.upmove > 0)
			{
				pml.velocity[2] += 3 * pm->cmd.upmove * pml.frametime;
				if (pml.velocity[2] > 500)
					pml.velocity[2] = 500;
			}
			else
			{
				// retail 0x436C2E: below +300 the descent is set to 300
				// (flt_44C5A4 is +300.0, so this holds the jetpack at a
				// steady 300 down whenever crouch is held)
				if (pml.velocity[2] < 300)
					pml.velocity[2] = -300;
			}
			pm->groundentity = NULL;
		}
		return;
	}

	if (pm->s.pm_flags & PMF_TIME_LAND)
		return;		// haven't landed yet

	// Kingpin: bikes can't jump
	if (pm->s.pm_type == PM_BIKE)
		return;

	if (pm->cmd.upmove < 10)
	{	// not holding jump
		pm->s.pm_flags &= ~PMF_JUMP_HELD;
		return;
	}

	// must wait for jump to be released
	if (pm->s.pm_flags & PMF_JUMP_HELD)
		return;

	if (pm->s.pm_type == PM_DEAD)
		return;

	if (pm->waterlevel < 2)
	{
		if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_HOVERCAR)
		{
			// Kingpin: hovercar hop, only if ground within 48 units below
			vec3_t	point, end;
			trace_t	trace;

			VectorCopy (pml.origin, point);
			VectorCopy (point, end);
			end[2] -= 48;
			trace = pm->trace (point, pm->mins, pm->maxs, end);
			if (trace.fraction < 1.0)
			{
				pml.velocity[2] += pml.frametime * 500;	// retail: full float
				if (pml.velocity[2] > 300)
					pml.velocity[2] = 300;
				else if (pml.velocity[2] > 0)
					pm->groundentity = NULL;
			}
			return;
		}

		if (!pm->groundentity)
			return;		// in air, so no effect

		pm->s.pm_flags |= PMF_JUMP_HELD;

		pm->groundentity = NULL;
		pml.velocity[2] += 270;
		if (pml.velocity[2] < 270)
			pml.velocity[2] = 270;
	}
	else
	{	// swimming, not jumping out of water
		pm->groundentity = NULL;

		if (pml.velocity[2] <= -300)
			return;

		// KP-PORT: retail 0x436CC0 compares the whole contents value, so
		// water that carries other bits (translucent, current, ...) gives
		// the lava speed of 50, not 100
		if (pm->watertype == CONTENTS_WATER)
			pml.velocity[2] = 100;
		else if (pm->watertype == CONTENTS_SLIME)
			pml.velocity[2] = 80;
		else
			pml.velocity[2] = 50;
	}
}


/*
=============
PM_CheckSpecialMovement
=============
*/
void PM_CheckSpecialMovement (void)
{
	vec3_t	spot;
	int		cont;
	vec3_t	flatforward;
	trace_t	trace;

	if (pm->s.pm_time)
		return;

	pml.ladder = false;

	// check for ladder
	flatforward[0] = pml.forward[0];
	flatforward[1] = pml.forward[1];
	flatforward[2] = 0;
	VectorNormalize (flatforward);

	VectorMA (pml.origin, 1, flatforward, spot);
	trace = pm->trace (pml.origin, pm->mins, pm->maxs, spot);
	if ((trace.fraction < 1) && (trace.contents & CONTENTS_LADDER))
		pml.ladder = true;

	// check for water jump
	if (pm->waterlevel != 2)
		return;

	VectorMA (pml.origin, 30, flatforward, spot);
	spot[2] += 4;
	cont = pm->pointcontents (spot);
	if (!(cont & CONTENTS_SOLID))
		return;

	spot[2] += 16;
	cont = pm->pointcontents (spot);
	if (cont)
		return;
	// jump out of water
	VectorScale (flatforward, 50, pml.velocity);
	pml.velocity[2] = 350;

	pm->s.pm_flags |= PMF_TIME_WATERJUMP;
	pm->s.pm_time = 255;
}


/*
===============
PM_FlyMove
===============
*/
void PM_FlyMove (qboolean doclip)
{
	float	speed, drop, friction, control, newspeed;
	float	currentspeed, addspeed, accelspeed;
	int			i;
	vec3_t		wishvel;
	float		fmove, smove;
	vec3_t		wishdir;
	float		wishspeed;
	vec3_t		end;
	trace_t	trace;
	float		maxspeed;

	pm->viewheight = 40;	// KP-PORT: retail PM_FlyMove 0x436FA0 (Q2's was 22)

	// friction

	speed = VectorLength (pml.velocity);
	if (speed < 1)
	{
		VectorCopy (vec3_origin, pml.velocity);
	}
	else
	{
		drop = 0;

		friction = pm_friction*1.5;	// extra friction
		control = speed < pm_stopspeed ? pm_stopspeed : speed;
		drop += control*friction*pml.frametime;

		// scale the velocity
		newspeed = speed - drop;
		if (newspeed < 0)
			newspeed = 0;
		newspeed /= speed;

		VectorScale (pml.velocity, newspeed, pml.velocity);
	}

	// accelerate
	fmove = pm->cmd.forwardmove;
	smove = pm->cmd.sidemove;
	maxspeed = pm_maxspeed;

	// KP-PORT: retail PM_FlyMove 0x436FA0 -- for PM_SPECTATOR (noclip) the
	// forward move and the speed cap are tripled; sidemove and upmove are
	// not. sv_noclipspeed sets the factor (3 = retail).
	if (pm->s.pm_type == PM_SPECTATOR)
	{
		float	scale = (sv_noclipspeed && sv_noclipspeed->value > 0) ? sv_noclipspeed->value : 3;

		fmove *= scale;
		maxspeed *= scale;
	}
	
	VectorNormalize (pml.forward);
	VectorNormalize (pml.right);

	for (i=0 ; i<3 ; i++)
		wishvel[i] = pml.forward[i]*fmove + pml.right[i]*smove;
	wishvel[2] += pm->cmd.upmove;

	VectorCopy (wishvel, wishdir);
	wishspeed = VectorNormalize(wishdir);

	//
	// clamp to server defined max speed
	//
	if (wishspeed > maxspeed)
	{
		VectorScale (wishvel, maxspeed/wishspeed, wishvel);
		wishspeed = maxspeed;
	}


	currentspeed = DotProduct(pml.velocity, wishdir);
	addspeed = wishspeed - currentspeed;
	if (addspeed <= 0)
		return;
	accelspeed = pm_accelerate*pml.frametime*wishspeed;
	if (accelspeed > addspeed)
		accelspeed = addspeed;
	
	for (i=0 ; i<3 ; i++)
		pml.velocity[i] += accelspeed*wishdir[i];	

	if (doclip) {
		for (i=0 ; i<3 ; i++)
			end[i] = pml.origin[i] + pml.frametime * pml.velocity[i];

		trace = pm->trace (pml.origin, pm->mins, pm->maxs, end);

		VectorCopy (trace.endpos, pml.origin);
	} else {
		// move
		VectorMA (pml.origin, pml.frametime, pml.velocity, pml.origin);
	}
}


/*
==============
PM_CheckDuck

Sets mins, maxs, and pm->viewheight

// Kingpin: this function is Q2-derived ENGINE code (qcommon/pmove.c has
// no counterpart in Kingpin-SDK-v1.21-master/gamesrc -- it is not
// genuine recovered Kingpin SDK source) and an earlier port pass left
// its hull/viewheight constants at stock Quake II values (standing
// maxs[2]=32/viewheight=22, ducked maxs[2]=4/viewheight=-2). Decompiled
// the real retail function directly (kingpin.exe @ 0x437260,
// decomp/engine/KINGPIN-NEW/00437260_sub_437260.c, IEEE-754 float
// literals decoded) and restored its actual constants below: real
// standing hull is -16,-16,-24 to 16,16,48 (48, not 32) with viewheight
// 36 (not 22); real ducked hull top is 24 (not 4) with viewheight 18
// (not -2); GIB is unchanged (0/16/8, matches retail); and hovercar/bike
// riders get a widened +-32 XY hull with a shallow mins[2]=-2, which the
// port was missing entirely. This is the real root cause of the "view
// height much lower than Kingpin's" report -- ground truth, not a guess.
==============
*/
void PM_CheckDuck (void)
{
	trace_t	trace;

	pm->mins[0] = -16;
	pm->mins[1] = -16;

	pm->maxs[0] = 16;
	pm->maxs[1] = 16;

	if (pm->s.pm_type == PM_GIB)
	{
		pm->mins[2] = 0;
		pm->maxs[2] = 16;
		pm->viewheight = 8;
		return;
	}

	pm->mins[2] = -24;

	// Kingpin: hovercar/bike riders use a shallow mins[2]; the matching
	// widened +-32 XY hull is applied further down, after the
	// stand/duck maxs[2]/viewheight block (matches retail's order).
	if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_HOVERCAR || pm->s.pm_type == PM_BIKE)
	{
		pm->mins[2] = -2;
	}
	else if (pm->s.pm_type == PM_DEAD)
	{
		pm->s.pm_flags |= PMF_DUCKED;
	}
	else if (pm->cmd.upmove < 0 && (pm->s.pm_flags & PMF_ON_GROUND) )
	{	// duck
		pm->s.pm_flags |= PMF_DUCKED;
	}
	else
	{	// stand up if possible
		if (pm->s.pm_flags & PMF_DUCKED)
		{
			// try to stand up
			pm->maxs[2] = 48;	// Kingpin: real standing hull top (was 32)
			trace = pm->trace (pml.origin, pm->mins, pm->maxs, pml.origin);
			if (!trace.allsolid)
				pm->s.pm_flags &= ~PMF_DUCKED;
		}
	}

	if (pm->s.pm_flags & PMF_DUCKED)
	{
		// Kingpin: real ducked hull/viewheight (was maxs[2]=4, viewheight=-2)
		pm->maxs[2] = 24;
		pm->viewheight = 18;
	}
	else
	{
		// Kingpin: real standing hull/viewheight (was maxs[2]=32, viewheight=22)
		pm->maxs[2] = 48;
		pm->viewheight = 36;
	}

	// Kingpin: hovercar/bike riders get a widened +-32 XY hull (port was
	// missing this entirely -- confirmed from the same decompile)
	if (pm->s.pm_type == PM_HOVERCAR_GROUND || pm->s.pm_type == PM_HOVERCAR || pm->s.pm_type == PM_BIKE)
	{
		pm->mins[0] = pm->mins[1] = -32;
		pm->maxs[0] = pm->maxs[1] = 32;
	}
}


/*
==============
PM_DeadMove
==============
*/
void PM_DeadMove (void)
{
	float	forward;

	if (!pm->groundentity)
		return;

	// extra friction

	forward = VectorLength (pml.velocity);
	forward -= 20;
	if (forward <= 0)
	{
		VectorClear (pml.velocity);
	}
	else
	{
		VectorNormalize (pml.velocity);
		VectorScale (pml.velocity, forward, pml.velocity);
	}
}


qboolean	PM_GoodPosition (void)
{
	trace_t	trace;
	vec3_t	origin, end;
	int		i;

	if (pm->s.pm_type == PM_SPECTATOR)
		return true;

	for (i=0 ; i<3 ; i++)
		origin[i] = end[i] = pm->s.origin[i]*0.125;
	trace = pm->trace (origin, pm->mins, pm->maxs, end);

	return !trace.allsolid;
}

/*
================
PM_SnapPosition

On exit, the origin will have a value that is pre-quantized to the 0.125
precision of the network channel and in a valid position.
================
*/
void PM_SnapPosition (void)
{
	int		sign[3];
	int		i, j, bits;
	short	base[3];
	// try all single bits first
	static int jitterbits[8] = {0,4,1,2,3,5,6,7};

	// snap velocity to eigths
	for (i=0 ; i<3 ; i++)
		pm->s.velocity[i] = (int)(pml.velocity[i]*8);

	// PATCH (community patch v1.21p12, P:sub_1100480D): fix for "the player
	// drifts towards the origin while moving" -- retail truncated the origin
	// to 1/8 units (always towards 0). With a local server the position is
	// rounded to the nearest 1/8 instead. The patch does this only when the
	// server rounds too (local game, or a new kpded2), because the client's
	// prediction must match the server: Com_ServerState() is our equivalent.
	{
		extern qboolean	pm_roundsnap;	// cl_main.c: "\177p snp" from a kpded2 server
		qboolean	roundsnap = Com_ServerState () != 0 || pm_roundsnap;

		for (i=0 ; i<3 ; i++)
		{
			if (roundsnap)
				pm->s.origin[i] = (int)(pml.origin[i]*8 + (pml.origin[i] > 0 ? 0.5f : -0.5f));
			else
				pm->s.origin[i] = (int)(pml.origin[i]*8);
			if (pm->s.origin[i]*0.125 == pml.origin[i])
				sign[i] = 0;
			else if (pml.origin[i] < pm->s.origin[i]*0.125)
				sign[i] = -1;
			else
				sign[i] = 1;
		}
	}
	VectorCopy (pm->s.origin, base);

	// try all combinations
	for (j=0 ; j<8 ; j++)
	{
		bits = jitterbits[j];
		VectorCopy (base, pm->s.origin);
		for (i=0 ; i<3 ; i++)
			if (bits & (1<<i) )
				pm->s.origin[i] += sign[i];

		if (PM_GoodPosition ())
			return;
	}

	// go back to the last position
	VectorCopy (pml.previous_origin, pm->s.origin);
//	Com_DPrintf ("using previous_origin\n");
}

#if 1
// KP-PORT: retail PM_InitialSnapPosition (0x4376C0) is this original Q2
// loop: +1, 0, -1 on z, then y, then x. Q2 3.21's offset table {0, -1, 1}
// below (which prefers the unmoved position) is not used.
/*
================
PM_InitialSnapPosition

================
*/
void PM_InitialSnapPosition (void)
{
	int		x, y, z;
	short	base[3];

	VectorCopy (pm->s.origin, base);

	for (z=1 ; z>=-1 ; z--)
	{
		pm->s.origin[2] = base[2] + z;
		for (y=1 ; y>=-1 ; y--)
		{
			pm->s.origin[1] = base[1] + y;
			for (x=1 ; x>=-1 ; x--)
			{
				pm->s.origin[0] = base[0] + x;
				if (PM_GoodPosition ())
				{
					pml.origin[0] = pm->s.origin[0]*0.125;
					pml.origin[1] = pm->s.origin[1]*0.125;
					pml.origin[2] = pm->s.origin[2]*0.125;
					VectorCopy (pm->s.origin, pml.previous_origin);
					return;
				}
			}
		}
	}

	Com_DPrintf ("Bad InitialSnapPosition\n");
}
#else
/*
================
PM_InitialSnapPosition

================
*/
void PM_InitialSnapPosition(void)
{
	int        x, y, z;
	short      base[3];
	static int offset[3] = { 0, -1, 1 };

	VectorCopy (pm->s.origin, base);

	for ( z = 0; z < 3; z++ ) {
		pm->s.origin[2] = base[2] + offset[ z ];
		for ( y = 0; y < 3; y++ ) {
			pm->s.origin[1] = base[1] + offset[ y ];
			for ( x = 0; x < 3; x++ ) {
				pm->s.origin[0] = base[0] + offset[ x ];
				if (PM_GoodPosition ()) {
					pml.origin[0] = pm->s.origin[0]*0.125;
					pml.origin[1] = pm->s.origin[1]*0.125;
					pml.origin[2] = pm->s.origin[2]*0.125;
					VectorCopy (pm->s.origin, pml.previous_origin);
					return;
				}
			}
		}
	}

	Com_DPrintf ("Bad InitialSnapPosition\n");
}

#endif

/*
================
PM_ClampAngles

================
*/
void PM_ClampAngles (void)
{
	short	temp;
	int		i;

	if (pm->s.pm_flags & PMF_TIME_TELEPORT)
	{
		pm->viewangles[YAW] = SHORT2ANGLE(pm->cmd.angles[YAW] + pm->s.delta_angles[YAW]);
		pm->viewangles[PITCH] = 0;
		pm->viewangles[ROLL] = 0;
	}
	else
	{
		// circularly clamp the angles with deltas
		for (i=0 ; i<3 ; i++)
		{
			temp = pm->cmd.angles[i] + pm->s.delta_angles[i];
			pm->viewangles[i] = SHORT2ANGLE(temp);
		}

		// don't let the player look up or down more than 90 degrees
		if (pm->viewangles[PITCH] > 89 && pm->viewangles[PITCH] < 180)
			pm->viewangles[PITCH] = 89;
		else if (pm->viewangles[PITCH] < 271 && pm->viewangles[PITCH] >= 180)
			pm->viewangles[PITCH] = 271;
	}
	AngleVectors (pm->viewangles, pml.forward, pml.right, pml.up);
}

/*
================
Pmove_ViewAngles

KP-PORT (cl_predict_fix): the view angles Pmove would give for pmove->cmd,
without moving -- for a local prediction that has no command left to run.
================
*/
void Pmove_ViewAngles (pmove_t *pmove)
{
	pm = pmove;
	PM_ClampAngles ();
}

/*
================
Pmove

Can be called by either the server or the client
================
*/
void Pmove (pmove_t *pmove)
{
	vec3_t	basis_angles;
	float	pitch;

	pm = pmove;

// clear results
	pm->numtouch = 0;
	pm->viewangles[0] = 0;
	pm->viewangles[1] = 0;
	pm->viewangles[2] = 0;
	pm->viewheight = 0;
	pm->groundentity = 0;
	pm->watertype = 0;
	pm->waterlevel = 0;
	pm->footsteptype = 0;		// Kingpin
	pm->wall_collision = 0;		// Kingpin

// clear all pmove local vars
	memset (&pml, 0, sizeof(pml));

// convert origin and velocity to float
	pml.origin[0] = pm->s.origin[0]*0.125;
	pml.origin[1] = pm->s.origin[1]*0.125;
	pml.origin[2] = pm->s.origin[2]*0.125;

	pml.velocity[0] = pm->s.velocity[0]*0.125;
	pml.velocity[1] = pm->s.velocity[1]*0.125;
	pml.velocity[2] = pm->s.velocity[2]*0.125;

// save old org in case we get stuck
	VectorCopy (pm->s.origin, pml.previous_origin);

	pml.frametime = pm->cmd.msec * 0.001;

	// Kingpin: grounded hovercars feel less gravity
	if (pm->s.pm_type == PM_HOVERCAR_GROUND)
		pm->s.gravity = (short)(pm->s.gravity * 0.4);

	PM_ClampAngles ();

	if (pm->s.pm_type == PM_SPECTATOR)
	{
		PM_FlyMove (false);
		PM_SnapPosition ();
		return;
	}

	if (pm->s.pm_type >= PM_DEAD)
	{	// no control at all
		pm->cmd.forwardmove = 0;
		pm->cmd.sidemove = 0;
		pm->cmd.upmove = 0;
	}

	if (pm->s.pm_type == PM_FREEZE)
		return;		// no movement at all

// set mins, maxs, and viewheight
	PM_CheckDuck ();

	if (pm->snapinitial)
		PM_InitialSnapPosition ();

// set groundentity, watertype, and waterlevel
	PM_CatagorizePosition ();

	if (pm->s.pm_type == PM_DEAD)
		PM_DeadMove ();

	PM_CheckSpecialMovement ();

// drop timing counter
	if (pm->s.pm_time)
	{
		int		msec;

		msec = pm->cmd.msec >> 3;
		if (!msec)
			msec = 1;
		if ( msec >= pm->s.pm_time)
		{
			pm->s.pm_flags &= ~(PMF_TIME_WATERJUMP|PMF_TIME_LAND|PMF_TIME_TELEPORT);
			pm->s.pm_time = 0;
		}
		else
			pm->s.pm_time -= msec;
	}

	if (pm->s.pm_flags & PMF_TIME_TELEPORT)
	{
		// teleport pause stays exactly in place
	}
	else if (pm->s.pm_flags & PMF_TIME_WATERJUMP)
	{
		// waterjump has no control, but falls
		pml.velocity[2] -= pm->s.gravity * pml.frametime;
		if (pml.velocity[2] < 0)
		{	// cancel as soon as we are falling down again
			pm->s.pm_flags &= ~(PMF_TIME_WATERJUMP|PMF_TIME_LAND|PMF_TIME_TELEPORT);
			pm->s.pm_time = 0;
		}

		PM_StepSlideMove ();
	}
	else
	{
		PM_CheckJump ();

		PM_Friction ();

		if (pm->waterlevel >= 2)
		{
			PM_WaterMove ();
		}
		else
		{
			// Kingpin: dampened pitch basis for flight (jetpack/hovercar)
			VectorCopy (pm->viewangles, basis_angles);
			pitch = basis_angles[0];
			if (pitch > 180)
				pitch -= 360;
			basis_angles[0] = pitch * (1.0f/3.0f);
			AngleVectors (basis_angles, pml.forward, pml.right, pml.up);

			PM_AirMove ();
		}
	}

// set groundentity, watertype, and waterlevel for final spot
	PM_CatagorizePosition ();

	PM_SnapPosition ();
}

