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

#include "client.h"

extern cvar_t	*cl_predict_fix;	// KP-PORT, below

/*
===================
CL_MoverPush

KP-PORT (cl_predict_fix): true when a prediction error (1/8 units) is the
move a brush entity touching the player made this server frame -- a lift,
train or escalator step carrying the player, a door shoving them. The
server moves those at its frames and prediction cannot know the next move
in advance. Allows half a unit for the snapping of the pushed origin.
===================
*/
static qboolean CL_MoverPush (int *delta)
{
	entity_state_t	*s;
	centity_t		*cent;
	cmodel_t		*cmodel;
	vec3_t			org;
	int				i, j, d;

	for (j = 0; j < 3; j++)
		org[j] = cl.frame.playerstate.pmove.origin[j]*0.125f;

	for (i = 0; i < cl.frame.num_entities; i++)
	{
		s = &cl_parse_entities[(cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES-1)];
		if (s->solid != 31)
			continue;
		cmodel = cl.model_clip[s->modelindex];
		if (!cmodel)
			continue;
		cent = &cl_entities[s->number];
		if (cent->serverframe != cl.frame.serverframe
			|| VectorCompare (cent->current.origin, cent->prev.origin))
			continue;

		// touching: the player's box (with room to spare) meets the brush's
		if (org[0] + 24 < s->origin[0] + cmodel->mins[0] || org[0] - 24 > s->origin[0] + cmodel->maxs[0]
			|| org[1] + 24 < s->origin[1] + cmodel->mins[1] || org[1] - 24 > s->origin[1] + cmodel->maxs[1]
			|| org[2] + 56 < s->origin[2] + cmodel->mins[2] || org[2] - 32 > s->origin[2] + cmodel->maxs[2])
			continue;

		for (j = 0; j < 3; j++)
		{
			d = delta[j] - (int)floor ((cent->current.origin[j] - cent->prev.origin[j]) * 8 + 0.5);
			if (d < -4 || d > 4)
				break;
		}
		if (j == 3)
			return true;
	}
	return false;
}


/*
===================
CL_CheckPredictionError
===================
*/
void CL_CheckPredictionError (void)
{
	int		frame;
	int		delta[3];
	int		i;
	int		len;

	// KP-PORT: also skipped during demo playback and while paused, as in
	// the user's own hook of this function for the community patch (retail
	// 0x4124E0 has no such skip; the vanilla build follows retail)
	if (!cl_predict->value || (cl.frame.playerstate.pmove.pm_flags & PMF_NO_PREDICTION)
		|| Com_ServerState () == 4 /* ss_demo */ || cl_paused->value)
		return;

	// KP-PORT (cl_predict_fix): frozen (cut scene, intermission, pawn
	// shop) -- the game moves the view, there is nothing to correct
	if (cl_predict_fix && cl_predict_fix->value && cl.frame.playerstate.pmove.pm_type == PM_FREEZE)
	{
		VectorClear (cl.prediction_error);
		return;
	}

	// calculate the last usercmd_t we sent that the server has processed
	frame = cls.netchan.incoming_acknowledged;
	frame &= (CMD_BACKUP-1);

	// compare what the server returned with what we had predicted it to be
	VectorSubtract (cl.frame.playerstate.pmove.origin, cl.predicted_origins[frame], delta);

	// save the prediction error for interpolation
	len = abs(delta[0]) + abs(delta[1]) + abs(delta[2]);
	if (len > 640)	// 80 world units
	{	// a teleport or something
		VectorClear (cl.prediction_error);
	}
	else
	{
		if (cl_showmiss->value && (delta[0] || delta[1] || delta[2]) )
		{
			// KP-PORT (cl_predict_fix): standing on a mover (lift, train,
			// escalator step), the server carries the player along at each
			// server frame; prediction cannot know the mover's next move, so
			// that push always arrives as an error and is smoothed out below
			// like any other. It is not a mistake of the prediction: report
			// it apart (cl_showmiss 2) instead of as a miss.
			if (cl_predict_fix && cl_predict_fix->value && CL_MoverPush (delta))
			{
				if (cl_showmiss->value >= 2)
					Com_Printf ("mover push on %i: %i %i %i\n", cl.frame.serverframe,
					delta[0], delta[1], delta[2]);
			}
			else
			Com_Printf ("prediction miss on %i: %i %i %i\n", cl.frame.serverframe,
			delta[0], delta[1], delta[2]);	// PATCH: per-axis (retail printed the sum)
		}

		VectorCopy (cl.frame.playerstate.pmove.origin, cl.predicted_origins[frame]);

		// save for error itnerpolation
		for (i=0 ; i<3 ; i++)
			cl.prediction_error[i] = delta[i]*0.125;
	}

	// PATCH (community patch v1.21p12, P:sub_1101550C): no error smoothing
	// right after a frame with prediction disabled (the patch hooked the
	// function's ret for this and fell through into the next function; here
	// it is simply the last statement)
	if (cl.frames[(cl.frame.serverframe - 1) & UPDATE_MASK].playerstate.pmove.pm_flags & PMF_NO_PREDICTION)
		VectorClear (cl.prediction_error);
}


/*
====================
CL_ClipMoveToEntities

====================
*/
// PATCH (community patch v1.21p12, 0x00412761): the entity-clip mask is a
// variable, so the targeted-name trace can ignore windows and player clips
int		cl_clipmask = MASK_PLAYERSOLID;

qboolean SV_EntityPredictBox (int num, vec3_t clorigin, vec3_t mins, vec3_t maxs);	// server/sv_world.c
qboolean SV_LocalPredictState (int playernum, pmove_state_t *s, int *seq);			// server/sv_world.c
qboolean SV_PullableNear (vec3_t org, float rad);									// server/sv_world.c
void Pmove_ViewAngles (pmove_t *pmove);												// qcommon/pmove.c
cvar_t	*cl_predict_fix;	// KP-PORT, registered in CL_InitLocal

// KP-PORT (cl_predict_fix): playing on a server in this process
static qboolean CL_PredictLocal (void)
{
	return cl_predict_fix && cl_predict_fix->value
		&& cls.netchan.remote_address.type == NA_LOOPBACK
		&& Com_ServerState () == 2;	// ss_game
}

void CL_ClipMoveToEntities ( vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, trace_t *tr )
{
	int			i, x, zd, zu;
	trace_t		trace;
	int			headnode;
	float		*angles;
	entity_state_t	*ent;
	int			num;
	cmodel_t		*cmodel;
	vec3_t		bmins, bmaxs;

	for (i=0 ; i<cl.frame.num_entities ; i++)
	{
		num = (cl.frame.parse_entities + i)&(MAX_PARSE_ENTITIES-1);
		ent = &cl_parse_entities[num];

		if (!ent->solid)
			continue;

		if (ent->number == cl.playernum+1)
			continue;

		if (ent->solid == 31)
		{	// special value for bmodel
			cmodel = cl.model_clip[ent->modelindex];
			if (!cmodel)
				continue;
			headnode = cmodel->headnode;
			angles = ent->angles;
		}
		else
		{	// encoded bbox
			// KP-PORT (cl_predict_fix, off by default): the packed box is
			// square in x/y, centred and rounded to 8 units, so props such
			// as the 64x32 ammo crate are predicted bigger than they are --
			// walking past or onto them the client steps up where the server
			// does not, and gets pulled back. Playing on a server in this
			// process (single player, listen server), use the real box.
			if (!(CL_PredictLocal ()
				&& SV_EntityPredictBox (ent->number, ent->origin, bmins, bmaxs)))
			{
			x = 8*(ent->solid & 31);
			zd = 8*((ent->solid>>5) & 31);
			zu = 8*((ent->solid>>10) & 63) - 32;

			bmins[0] = bmins[1] = -x;
			bmaxs[0] = bmaxs[1] = x;
			bmins[2] = -zd;
			bmaxs[2] = zu;
			}

			headnode = CM_HeadnodeForBox (bmins, bmaxs);
			angles = vec3_origin;	// boxes don't rotate
		}

		if (tr->allsolid)
			return;

		trace = CM_TransformedBoxTrace (start, end,
			mins, maxs, headnode,  cl_clipmask,
			ent->origin, angles);

		if (trace.allsolid || trace.startsolid ||
		trace.fraction < tr->fraction)
		{
			trace.ent = (struct edict_s *)ent;
		 	if (tr->startsolid)
			{
				*tr = trace;
				tr->startsolid = true;
			}
			else
				*tr = trace;
		}
		else if (trace.startsolid)
			tr->startsolid = true;
	}
}


/*
================
CL_PMTrace
================
*/
// KP-PORT: retail CL_PMTrace (0x4127E0) has two global switches the
// flamethrower code flips around its traces: dword_45ABA8 ORs the liquid
// contents (0x38: lava|slime|water) into the mask, and dword_459FA8 == 0 skips
// CL_ClipMoveToEntities. Defaults keep stock behaviour.
int		cl_pmtrace_noents;		// retail !dword_459FA8
int		cl_pmtrace_liquids;		// retail dword_45ABA8

trace_t		CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
	trace_t	t;

	// check against world
	t = CM_BoxTrace (start, end, mins, maxs, 0, MASK_PLAYERSOLID | (cl_pmtrace_liquids ? (CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER) : 0));
	if (t.fraction < 1.0)
		t.ent = (struct edict_s *)1;

	// check all other solid models
	if (!cl_pmtrace_noents)
		CL_ClipMoveToEntities (start, mins, maxs, end, &t);

	return t;
}

int		CL_PMpointcontents (vec3_t point)
{
	int			i;
	entity_state_t	*ent;
	int			num;
	cmodel_t		*cmodel;
	int			contents;

	contents = CM_PointContents (point, 0);

	for (i=0 ; i<cl.frame.num_entities ; i++)
	{
		num = (cl.frame.parse_entities + i)&(MAX_PARSE_ENTITIES-1);
		ent = &cl_parse_entities[num];

		if (ent->solid != 31) // special value for bmodel
			continue;

		cmodel = cl.model_clip[ent->modelindex];
		if (!cmodel)
			continue;

		contents |= CM_TransformedPointContents (point, cmodel->headnode, ent->origin, ent->angles);
	}

	return contents;
}


/*
=================
CL_PredictMovement

Sets cl.predicted_origin and cl.predicted_angles
=================
*/
extern vec3_t	pm_vehicle_tilt;	// qcommon/pmove.c
vec3_t			cl_vehicle_tilt;	// retail 0x1395D8C, read by the vehicle camera (cl_ents.c)

void CL_PredictMovement (void)
{
	int			ack, current;
	int			frame;
	int			oldframe;
	usercmd_t	*cmd;
	pmove_t		pm;
	int			i;
	int			step;
	int			oldz;
	qboolean	local = false;

	if (cls.state != ca_active)
		return;

	if (cl_paused->value)
		return;

	if (!cl_predict->value || (cl.frame.playerstate.pmove.pm_flags & PMF_NO_PREDICTION))
	{	// just set angles
		for (i=0 ; i<3 ; i++)
		{
			cl.predicted_angles[i] = cl.viewangles[i] + SHORT2ANGLE(cl.frame.playerstate.pmove.delta_angles[i]);
		}
		return;
	}

	ack = cls.netchan.incoming_acknowledged;
	current = cls.netchan.outgoing_sequence;

	// if we are too far out of date, just freeze
	if (current - ack >= CMD_BACKUP)
	{
		if (cl_showmiss->value)
			Com_Printf ("exceeded CMD_BACKUP\n");
		return;	
	}

	// copy current state to pmove
	memset (&pm, 0, sizeof(pm));
	pm.trace = CL_PMTrace;
	pm.pointcontents = CL_PMpointcontents;

	// Kingpin: pre-3.20 base — no CS_AIRACCEL configstring, air
	// acceleration stays at the classic value
	pm_airaccelerate = 0.0f;

	pm.s = cl.frame.playerstate.pmove;

	// KP-PORT (cl_predict_fix): in a local game start from the server's
	// current state (SV_LocalPredictState) and only run the commands it
	// has not run yet -- normally just the one sent this frame. Retail
	// starts from the last frame (up to 100 ms of commands), and anything
	// the game did in between that pmove cannot know about -- a pushed or
	// dragged prop moving, the dragging slow-down -- came out as an error.
	// Not while frozen: the game moves the view itself (cut scenes).
	if (CL_PredictLocal () && cl.frame.playerstate.pmove.pm_type != PM_FREEZE)
	{
		pmove_state_t	base;
		int				seq;

		if (SV_LocalPredictState (cl.playernum, &base, &seq) && seq >= ack && seq < current)
		{
			pm.s = base;
			ack = seq;
			VectorCopy (pm.s.origin, cl.predicted_origins[seq & (CMD_BACKUP-1)]);
			local = true;
		}
	}

//	SCR_DebugGraph (current - ack - 1, 0);

	frame = 0;

	if (local && ack + 1 >= current)
	{	// nothing left to run: just the view angles of the last command
		pm.cmd = cl.cmds[(current-1) & (CMD_BACKUP-1)];
		Pmove_ViewAngles (&pm);
	}

	// run frames
	while (++ack < current)
	{
		frame = ack & (CMD_BACKUP-1);
		cmd = &cl.cmds[frame];

		pm.cmd = *cmd;
		Pmove (&pm);

		// KP-PORT (cl_predict_fix): the game slows a player holding
		// +activate next to a draggable prop to 1/8 after the move
		// (P_client.c ClientThink; it tests the previous command's buttons)
		if (local && (cl.cmds[(ack-1) & (CMD_BACKUP-1)].buttons & BUTTON_ACTIVATE))
		{
			vec3_t	org;

			for (i = 0; i < 3; i++)
				org[i] = pm.s.origin[i]*0.125f;
			if (SV_PullableNear (org, 48))
			{
				pm.s.velocity[0] = (short)(pm.s.velocity[0] / 8.0f);
				pm.s.velocity[1] = (short)(pm.s.velocity[1] / 8.0f);
			}
		}

		// save for debug checking
		VectorCopy (pm.s.origin, cl.predicted_origins[frame]);

		// KP-PORT: retail 0x412A59 -- the vehicle camera follows the
		// slope measured by pmove (PM_VehicleTilt)
		if (pm.s.pm_type == PM_HOVERCAR_GROUND || pm.s.pm_type == PM_BIKE)
			VectorCopy (pm_vehicle_tilt, cl_vehicle_tilt);
	}

	oldframe = (ack-2) & (CMD_BACKUP-1);
	oldz = cl.predicted_origins[oldframe][2];
	step = pm.s.origin[2] - oldz;
	if (step > 63 && step < 160 && (pm.s.pm_flags & PMF_ON_GROUND) )
	{
		cl.predicted_step = step * 0.125;
		cl.predicted_step_time = cls.realtime - cls.frametime * 500;
	}


	// copy results out for rendering
	cl.predicted_origin[0] = pm.s.origin[0]*0.125;
	cl.predicted_origin[1] = pm.s.origin[1]*0.125;
	cl.predicted_origin[2] = pm.s.origin[2]*0.125;

	VectorCopy (pm.viewangles, cl.predicted_angles);
}
