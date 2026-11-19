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
// cl_ents.c -- entity parsing and management

#include "client.h"


extern	struct model_s	*cl_mod_powerscreen;

//PGM
int	vidref_val;
//PGM

/*
=========================================================================

FRAME PARSING

=========================================================================
*/

#if 0

typedef struct
{
	int		modelindex;
	int		num; // entity number
	int		effects;
	vec3_t	origin;
	vec3_t	oldorigin;
	vec3_t	angles;
	qboolean present;
} projectile_t;

#define	MAX_PROJECTILES	64
projectile_t	cl_projectiles[MAX_PROJECTILES];

void CL_ClearProjectiles (void)
{
	int i;

	for (i = 0; i < MAX_PROJECTILES; i++) {
//		if (cl_projectiles[i].present)
//			Com_DPrintf("PROJ: %d CLEARED\n", cl_projectiles[i].num);
		cl_projectiles[i].present = false;
	}
}

/*
=====================
CL_ParseProjectiles

Flechettes are passed as efficient temporary entities
=====================
*/
void CL_ParseProjectiles (void)
{
	int		i, c, j;
	byte	bits[8];
	byte	b;
	projectile_t	pr;
	int lastempty = -1;
	qboolean old = false;

	c = MSG_ReadByte (&net_message);
	for (i=0 ; i<c ; i++)
	{
		bits[0] = MSG_ReadByte (&net_message);
		bits[1] = MSG_ReadByte (&net_message);
		bits[2] = MSG_ReadByte (&net_message);
		bits[3] = MSG_ReadByte (&net_message);
		bits[4] = MSG_ReadByte (&net_message);
		pr.origin[0] = ( ( bits[0] + ((bits[1]&15)<<8) ) <<1) - 4096;
		pr.origin[1] = ( ( (bits[1]>>4) + (bits[2]<<4) ) <<1) - 4096;
		pr.origin[2] = ( ( bits[3] + ((bits[4]&15)<<8) ) <<1) - 4096;
		VectorCopy(pr.origin, pr.oldorigin);

		if (bits[4] & 64)
			pr.effects = EF_BLASTER;
		else
			pr.effects = 0;

		if (bits[4] & 128) {
			old = true;
			bits[0] = MSG_ReadByte (&net_message);
			bits[1] = MSG_ReadByte (&net_message);
			bits[2] = MSG_ReadByte (&net_message);
			bits[3] = MSG_ReadByte (&net_message);
			bits[4] = MSG_ReadByte (&net_message);
			pr.oldorigin[0] = ( ( bits[0] + ((bits[1]&15)<<8) ) <<1) - 4096;
			pr.oldorigin[1] = ( ( (bits[1]>>4) + (bits[2]<<4) ) <<1) - 4096;
			pr.oldorigin[2] = ( ( bits[3] + ((bits[4]&15)<<8) ) <<1) - 4096;
		}

		bits[0] = MSG_ReadByte (&net_message);
		bits[1] = MSG_ReadByte (&net_message);
		bits[2] = MSG_ReadByte (&net_message);

		pr.angles[0] = 360*bits[0]/256;
		pr.angles[1] = 360*bits[1]/256;
		pr.modelindex = bits[2];

		b = MSG_ReadByte (&net_message);
		pr.num = (b & 0x7f);
		if (b & 128) // extra entity number byte
			pr.num |= (MSG_ReadByte (&net_message) << 7);

		pr.present = true;

		// find if this projectile already exists from previous frame 
		for (j = 0; j < MAX_PROJECTILES; j++) {
			if (cl_projectiles[j].modelindex) {
				if (cl_projectiles[j].num == pr.num) {
					// already present, set up oldorigin for interpolation
					if (!old)
						VectorCopy(cl_projectiles[j].origin, pr.oldorigin);
					cl_projectiles[j] = pr;
					break;
				}
			} else
				lastempty = j;
		}

		// not present previous frame, add it
		if (j == MAX_PROJECTILES) {
			if (lastempty != -1) {
				cl_projectiles[lastempty] = pr;
			}
		}
	}
}

/*
=============
CL_LinkProjectiles

=============
*/
void CL_AddProjectiles (void)
{
	int		i, j;
	projectile_t	*pr;
	entity_t		ent;

	memset (&ent, 0, sizeof(ent));

	for (i=0, pr=cl_projectiles ; i < MAX_PROJECTILES ; i++, pr++)
	{
		// grab an entity to fill in
		if (pr->modelindex < 1)
			continue;
		if (!pr->present) {
			pr->modelindex = 0;
			continue; // not present this frame (it was in the previous frame)
		}

		ent.model = cl.model_draw[pr->modelindex];

		// interpolate origin
		for (j=0 ; j<3 ; j++)
		{
			ent.origin[j] = ent.oldorigin[j] = pr->oldorigin[j] + cl.lerpfrac * 
				(pr->origin[j] - pr->oldorigin[j]);

		}

		if (pr->effects & EF_BLASTER)
			CL_BlasterTrail (pr->oldorigin, ent.origin);
		V_AddLight (pr->origin, 200, 1, 1, 0);

		VectorCopy (pr->angles, ent.angles);
		V_AddEntity (&ent);
	}
}
#endif

/*
=================
CL_ParseEntityBits

Returns the entity number and the header bits
=================
*/
int	bitcounts[32];	/// just for protocol profiling
int CL_ParseEntityBits (unsigned *bits)
{
	unsigned	b, total;
	int			i;
	int			number;

	total = MSG_ReadByte (&net_message);
	if (total & U_MOREBITS1)
	{
		b = MSG_ReadByte (&net_message);
		total |= b<<8;
	}
	if (total & U_MOREBITS2)
	{
		b = MSG_ReadByte (&net_message);
		total |= b<<16;
	}
	if (total & U_MOREBITS3)
	{
		b = MSG_ReadByte (&net_message);
		total |= b<<24;
	}

	// count the bits for net profiling
	for (i=0 ; i<32 ; i++)
		if (total&(1<<i))
			bitcounts[i]++;

	if (total & U_NUMBER16)
		number = MSG_ReadShort (&net_message);
	else
		number = MSG_ReadByte (&net_message);

	*bits = total;

	return number;
}

/*
==================
CL_ParseDelta

Kingpin version, ported from retail kingpin.exe @ 0x402940.
Mirrors MSG_WriteDeltaEntity in qcommon/common.c.
Can go from either a baseline or a previous packet_entity
==================
*/
void CL_ParseDelta (entity_state_t *from, entity_state_t *to, int number, int bits)
{
	int		i, j;
	int		partbits, partflags, skinbits;
	int		packed, light_index;

	// set everything to the state we are delta'ing from
	*to = *from;

	VectorCopy (from->origin, to->old_origin);
	to->number = number;

	if (bits & U_MODEL)
		to->modelindex = MSG_ReadByte (&net_message);

	// Kingpin: MDX model parts, right after modelindex
	if (bits & U_NUM_PARTS)
		to->num_parts = MSG_ReadByte (&net_message);
	if (bits & U_MODEL_PARTS)
	{
		partbits = MSG_ReadByte (&net_message);
		for (i = 0; i < MAX_MODEL_PARTS; i++)
		{
			if (!(partbits & (1<<i)))
				continue;
			partflags = MSG_ReadByte (&net_message);
			if (partflags & 1)
				to->model_parts[i].modelindex = MSG_ReadByte (&net_message);
			if (partflags & 2)
				to->model_parts[i].invisible_objects = MSG_ReadByte (&net_message);
			if (partflags & 4)
			{
				skinbits = MSG_ReadByte (&net_message);
				for (j = 0; j < MAX_MODELPART_OBJECTS; j++)
				{
					if (skinbits & (1<<j))
						to->model_parts[i].skinnum[j] = MSG_ReadByte (&net_message);
				}
			}
		}
	}
	if (bits & U_PART3MODEL)
		to->model_parts[3].modelindex = MSG_ReadByte (&net_message);

	if (bits & U_FRAME8)
		to->frame = MSG_ReadByte (&net_message);
	if (bits & U_FRAME16)
		to->frame = MSG_ReadShort (&net_message);

	if ((bits & U_SKIN8) && (bits & U_SKIN16))		//used for laser colors
		to->skinnum = MSG_ReadLong(&net_message);
	else if (bits & U_SKIN8)
		to->skinnum = MSG_ReadByte(&net_message);
	else if (bits & U_SKIN16)
		to->skinnum = MSG_ReadShort(&net_message);

	if ( (bits & (U_EFFECTS8|U_EFFECTS16)) == (U_EFFECTS8|U_EFFECTS16) )
		to->effects = MSG_ReadLong(&net_message);
	else if (bits & U_EFFECTS8)
		to->effects = MSG_ReadByte(&net_message);
	else if (bits & U_EFFECTS16)
		to->effects = MSG_ReadShort(&net_message);

	// Kingpin: renderfx and renderfx2 share the renderfx wire flags
	if ( (bits & (U_RENDERFX8|U_RENDERFX16)) == (U_RENDERFX8|U_RENDERFX16) )
	{
		to->renderfx = MSG_ReadLong(&net_message);
		to->renderfx2 = MSG_ReadLong(&net_message);
	}
	else if (bits & U_RENDERFX8)
	{
		to->renderfx = MSG_ReadByte(&net_message);
		to->renderfx2 = MSG_ReadByte(&net_message);
	}
	else if (bits & U_RENDERFX16)
	{
		to->renderfx = MSG_ReadShort(&net_message);
		to->renderfx2 = MSG_ReadShort(&net_message);
	}

	// Kingpin: origins may arrive as per-component delta bytes
	if (bits & U_ORIGIN_DELTA)
	{
		if (bits & U_ORIGIN1)
			to->origin[0] = (MSG_ReadByte (&net_message) - 128) * 0.25 + from->origin[0];
		if (bits & U_ORIGIN2)
			to->origin[1] = (MSG_ReadByte (&net_message) - 128) * 0.25 + from->origin[1];
		if (bits & U_ORIGIN3)
			to->origin[2] = (MSG_ReadByte (&net_message) - 128) * 0.25 + from->origin[2];
	}
	else
	{
		if (bits & U_ORIGIN1)
			to->origin[0] = MSG_ReadCoord (&net_message);
		if (bits & U_ORIGIN2)
			to->origin[1] = MSG_ReadCoord (&net_message);
		if (bits & U_ORIGIN3)
			to->origin[2] = MSG_ReadCoord (&net_message);
	}

	if (bits & U_ANGLE1)
		to->angles[0] = MSG_ReadAngle(&net_message);
	if (bits & U_ANGLE2)
		to->angles[1] = MSG_ReadAngle(&net_message);
	if (bits & U_ANGLE3)
		to->angles[2] = MSG_ReadAngle(&net_message);

	if (bits & U_OLDORIGIN)
		MSG_ReadPos (&net_message, to->old_origin);

	if (bits & U_SOUND)
		to->sound = MSG_ReadByte (&net_message);
	if (bits & U_SOUND16)
		to->sound = MSG_ReadShort (&net_message);

	if (bits & U_EVENT)
		to->event = MSG_ReadByte (&net_message);
	else
		to->event = 0;

	if (bits & U_SOLID)
		to->solid = MSG_ReadShort (&net_message);

	// Kingpin: entity scale, encoded as (scale + 1.0) * 127
	if (bits & U_SCALE)
		to->scale = MSG_ReadByte (&net_message) * (1.0/127.0) - 1.0;

	// Kingpin: packed directional light indexes, resolved through the
	// client-side table filled from CS_JUNIORS configstrings
	if (bits & U_MODEL_LIGHTING)
	{
		packed = MSG_ReadLong (&net_message);
		to->model_lighting.num_dir_lights = 0;
		for (i = 0; i < MAX_MODEL_DIR_LIGHTS; i++)
		{
			light_index = (packed >> (10*i)) & 1023;
			if (!light_index)
				break;
			light_index--;
			to->model_lighting.light_indexes[i] = light_index;
			// KP-PORT: retail CL_ParseDelta (0x402940) copies the
			// junior's configstring POSITION into light_orgs (state dword 190+),
			// not light_vecs -- the renderer measures range/direction from it.
			VectorCopy (cl_model_dlights[light_index].light_vec, to->model_lighting.light_orgs[i]);
			VectorCopy (cl_model_dlights[light_index].light_color, to->model_lighting.light_colors[i]);
			to->model_lighting.light_intensities[i] = cl_model_dlights[light_index].light_intensity;
			to->model_lighting.light_styles[i] = cl_model_dlights[light_index].light_style;
			to->model_lighting.num_dir_lights++;
		}
	}
}

/*
==================
CL_AnimTimebase

PATCH (community patch v1.21p12, P:sub_1101670F, "higher tickrate
support"): when the server sends frames more often than every 100 ms, model
animation stays on a 10 Hz timebase. The game still steps animation frames
ten times a second; lerping each step over one short server frame made
animations jump and then hold (the shotgun's kick running into the pump).
A new frame (or 100 ms without one) starts a 100 ms lerp from the previous
frame. Slot 0 is the view weapon; entity n uses slot n.
==================
*/
static int	kp_anim[MAX_EDICTS][3];		// start time, last frame, frame to lerp from
static qboolean	kp_view_snap;			// CL_CalcViewValues took the no-lerp path

/*
PATCH (community patch v1.21p12, P:sub_1101686D / P:sub_110167E7): with
server frames under 100 ms the view kick eases to each new value over
100 ms (the game changes it ten times a second). A smaller kick arriving
within 96 ms keeps the running ramp, so a decaying kick stays smooth; a
no-lerp frame snaps.
*/
typedef struct
{
	int		start;
	float	from, to;
} kp_ramp_t;

static kp_ramp_t	kp_kick_ramp[3];

static float CL_KickRamp (kp_ramp_t *r, float target)
{
	int		dt = ( !r->start || kp_view_snap ) ? -1 : cl.frame.servertime - r->start;
	int		t;

	if (dt != 0)
	{
		float	from = target;

		if (dt >= 0)
		{
			if (r->to == target)
				goto done;
			if (dt < 96)
			{
				if (fabs (r->to) + 1.0f > fabs (target))
					goto done;
				from = (r->to - r->from) * dt * 0.01f + r->from;
			}
			else
				from = r->to;
		}
		r->from = from;
		r->to = target;
		r->start = cl.frame.servertime;
	}
done:
	t = cl_framemsec + cl.time - r->start;
	if (t < 100)
		return (r->to - r->from) * t * 0.01f + r->from;
	return r->to;
}

static void CL_AnimReset (int slot)
{
	kp_anim[slot][0] = 0;	// P:sub_110049CF
}

static void CL_AnimTimebase (int slot, entity_t *ent)
{
	int		*a = kp_anim[slot];

	if (cl_framemsec >= 100)
		return;
	if (ent->frame != a[1] || (unsigned)(cl.time - a[0]) > 100)
	{
		a[2] = a[0] ? a[1] : ent->oldframe;
		a[1] = ent->frame;
		a[0] = cl.frame.servertime - cl_framemsec;
	}
	ent->oldframe = a[2];
	ent->backlerp = 1.0f - (cl.time - a[0]) * 0.01f;
	if (ent->backlerp < 0)
		ent->backlerp = 0;
	else if (ent->backlerp > 1)
		ent->backlerp = 1;
}

/*
==================
CL_DeltaEntity

Parses deltas from the given base and adds the resulting entity
to the current frame
==================
*/
void CL_DeltaEntity (frame_t *frame, int newnum, entity_state_t *old, int bits)
{
	centity_t	*ent;
	entity_state_t	*state;

	ent = &cl_entities[newnum];

	state = &cl_parse_entities[cl.parse_entities & (MAX_PARSE_ENTITIES-1)];
	cl.parse_entities++;
	frame->num_entities++;

	CL_ParseDelta (old, state, newnum, bits);

	// PATCH (community patch v1.21p12, P:sub_11016B69): fix for "when a packet
	// from a server is lost, moving entities may jump back a bit before
	// warping forward" -- an entity delta-compressed from an older frame (not
	// from its baseline) was in that frame, so keep lerping from its previous
	// state instead of resetting it as "not in the last update"
	if (old != &ent->baseline)
		ent->serverframe = cl.frame.serverframe - 1;
	// PATCH: lift a grenade that origin quantisation put inside the floor
	if ((state->effects & EF_GRENADE) && !VectorCompare (state->origin, old->origin)
		&& (CM_PointContents (state->origin, 0) & CONTENTS_SOLID))
		state->origin[2] += 0.5f;

	// some data changes will force no lerping
	if (state->modelindex != ent->current.modelindex
		|| (state->num_parts > 0 && memcmp (state->model_parts, ent->current.model_parts, sizeof(state->model_parts)))	// Kingpin: MDX parts
		|| abs(state->origin[0] - ent->current.origin[0]) > 512
		|| abs(state->origin[1] - ent->current.origin[1]) > 512
		|| abs(state->origin[2] - ent->current.origin[2]) > 512
		|| state->event == EV_PLAYER_TELEPORT
		|| state->event == EV_OTHER_TELEPORT
		)
	{
		ent->serverframe = -99;
	}

	if (ent->serverframe != cl.frame.serverframe - 1)
	{	// wasn't in last update, so initialize some things
		CL_AnimReset (newnum);		// PATCH (P:0x110049E5)
		ent->trailcount = 1024;		// for diminishing rocket / grenade trails
		// duplicate the current state so lerping doesn't hurt anything
		ent->prev = *state;
		if (state->event == EV_OTHER_TELEPORT)
		{
			VectorCopy (state->origin, ent->prev.origin);
			VectorCopy (state->origin, ent->lerp_origin);
		}
		else
		{
			VectorCopy (state->old_origin, ent->prev.origin);
			VectorCopy (state->old_origin, ent->lerp_origin);
		}
	}
	else
	{	// shuffle the last state to previous
		ent->prev = ent->current;
	}

	ent->serverframe = cl.frame.serverframe;
	ent->current = *state;
}

/*
==================
CL_ParsePacketEntities

An svc_packetentities has just been parsed, deal with the
rest of the data stream.
==================
*/
void CL_ParsePacketEntities (frame_t *oldframe, frame_t *newframe)
{
	int			newnum;
	int			bits;
	entity_state_t	*oldstate = NULL;	// KP-PORT: only read while oldnum != 99999
	int			oldindex, oldnum;

	newframe->parse_entities = cl.parse_entities;
	newframe->num_entities = 0;

	// delta from the entities present in oldframe
	oldindex = 0;
	if (!oldframe)
		oldnum = 99999;
	else
	{
		if (oldindex >= oldframe->num_entities)
			oldnum = 99999;
		else
		{
			oldstate = &cl_parse_entities[(oldframe->parse_entities+oldindex) & (MAX_PARSE_ENTITIES-1)];
			oldnum = oldstate->number;
		}
	}

	while (1)
	{
		newnum = CL_ParseEntityBits (&bits);
		if (newnum >= MAX_EDICTS)
			Com_Error (ERR_DROP,"CL_ParsePacketEntities: bad number:%i", newnum);

		if (net_message.readcount > net_message.cursize)
			Com_Error (ERR_DROP,"CL_ParsePacketEntities: end of message");

		if (!newnum)
			break;

		while (oldnum < newnum)
		{	// one or more entities from the old packet are unchanged
			if (cl_shownet->value == 3)
				Com_Printf ("   unchanged: %i\n", oldnum);
			CL_DeltaEntity (newframe, oldnum, oldstate, 0);
			
			oldindex++;

			if (oldindex >= oldframe->num_entities)
				oldnum = 99999;
			else
			{
				oldstate = &cl_parse_entities[(oldframe->parse_entities+oldindex) & (MAX_PARSE_ENTITIES-1)];
				oldnum = oldstate->number;
			}
		}

		if (bits & U_REMOVE)
		{	// the entity present in oldframe is not in the current frame
			if (cl_shownet->value == 3)
				Com_Printf ("   remove: %i\n", newnum);
			if (oldnum != newnum)
				Com_Printf ("U_REMOVE: oldnum != newnum\n");

			oldindex++;

			if (oldindex >= oldframe->num_entities)
				oldnum = 99999;
			else
			{
				oldstate = &cl_parse_entities[(oldframe->parse_entities+oldindex) & (MAX_PARSE_ENTITIES-1)];
				oldnum = oldstate->number;
			}
			continue;
		}

		if (oldnum == newnum)
		{	// delta from previous state
			if (cl_shownet->value == 3)
				Com_Printf ("   delta: %i\n", newnum);
			CL_DeltaEntity (newframe, newnum, oldstate, bits);

			oldindex++;

			if (oldindex >= oldframe->num_entities)
				oldnum = 99999;
			else
			{
				oldstate = &cl_parse_entities[(oldframe->parse_entities+oldindex) & (MAX_PARSE_ENTITIES-1)];
				oldnum = oldstate->number;
			}
			continue;
		}

		if (oldnum > newnum)
		{	// delta from baseline
			if (cl_shownet->value == 3)
				Com_Printf ("   baseline: %i\n", newnum);
			CL_DeltaEntity (newframe, newnum, &cl_entities[newnum].baseline, bits);
			continue;
		}

	}

	// any remaining entities in the old frame are copied over
	while (oldnum != 99999)
	{	// one or more entities from the old packet are unchanged
		if (cl_shownet->value == 3)
			Com_Printf ("   unchanged: %i\n", oldnum);
		CL_DeltaEntity (newframe, oldnum, oldstate, 0);
		
		oldindex++;

		if (oldindex >= oldframe->num_entities)
			oldnum = 99999;
		else
		{
			oldstate = &cl_parse_entities[(oldframe->parse_entities+oldindex) & (MAX_PARSE_ENTITIES-1)];
			oldnum = oldstate->number;
		}
	}
}



/*
===================
CL_ParsePlayerstate
===================
*/
void CL_ParsePlayerstate (frame_t *oldframe, frame_t *newframe)
{
	int			flags;
	player_state_t	*state;
	int			i;
	int			statbits;

	state = &newframe->playerstate;

	// clear to old value before delta parsing
	if (oldframe)
		*state = oldframe->playerstate;
	else
		memset (state, 0, sizeof(*state));

	flags = MSG_ReadShort (&net_message);

	//
	// parse the pmove_state_t
	//
	if (flags & PS_M_TYPE)
		state->pmove.pm_type = MSG_ReadByte (&net_message);

	if (flags & PS_M_ORIGIN)
	{
		state->pmove.origin[0] = MSG_ReadShort (&net_message);
		state->pmove.origin[1] = MSG_ReadShort (&net_message);
		state->pmove.origin[2] = MSG_ReadShort (&net_message);
	}

	if (flags & PS_M_VELOCITY)
	{
		state->pmove.velocity[0] = MSG_ReadShort (&net_message);
		state->pmove.velocity[1] = MSG_ReadShort (&net_message);
		state->pmove.velocity[2] = MSG_ReadShort (&net_message);
	}

	if (flags & PS_M_TIME)
		state->pmove.pm_time = MSG_ReadByte (&net_message);

	if (flags & PS_M_FLAGS)
		state->pmove.pm_flags = MSG_ReadByte (&net_message);

	if (flags & PS_M_GRAVITY)
		state->pmove.gravity = MSG_ReadShort (&net_message);

	if (flags & PS_M_DELTA_ANGLES)
	{
		state->pmove.delta_angles[0] = MSG_ReadShort (&net_message);
		state->pmove.delta_angles[1] = MSG_ReadShort (&net_message);
		state->pmove.delta_angles[2] = MSG_ReadShort (&net_message);
	}

	// PATCH (community patch v1.21p12, P:sub_11014E99): during demo playback
	// keep the recorded pm_type and just disable prediction (retail forced
	// PM_FREEZE), so the player's own flames, targeted names etc. still see
	// the real state -- "flames from the player's flamethrower are not
	// visible in demos"
	if (cl.attractloop)
		state->pmove.pm_flags |= PMF_NO_PREDICTION;		// demo playback

	//
	// parse the rest of the player_state_t
	//
	if (flags & PS_VIEWOFFSET)
	{
		state->viewoffset[0] = MSG_ReadChar (&net_message) * 0.25;
		state->viewoffset[1] = MSG_ReadChar (&net_message) * 0.25;
		// Kingpin: z read as angle16 in retail binary @ 0x4032B0
		// FIXME: verify against SV_WritePlayerstateToClient when porting sv_ents
		state->viewoffset[2] = MSG_ReadAngle16 (&net_message);
	}

	if (flags & PS_VIEWANGLES)
	{
		state->viewangles[0] = MSG_ReadAngle16 (&net_message);
		state->viewangles[1] = MSG_ReadAngle16 (&net_message);
		state->viewangles[2] = MSG_ReadAngle16 (&net_message);
	}

	if (flags & PS_KICKANGLES)
	{
		state->kick_angles[0] = MSG_ReadChar (&net_message) * 0.25;
		state->kick_angles[1] = MSG_ReadChar (&net_message) * 0.25;
		state->kick_angles[2] = MSG_ReadChar (&net_message) * 0.25;
	}

	if (flags & PS_WEAPONINDEX)
	{
		state->gunindex = MSG_ReadByte (&net_message);

		// Kingpin: MDX weapon model_parts ride along with the weaponindex
		{
			int		partbits, partflags, skinbits;

			partbits = MSG_ReadByte (&net_message);
			for (i = 0; i < MAX_MODEL_PARTS; i++)
			{
				int		j;

				if (!(partbits & (1<<i)))
					continue;
				partflags = MSG_ReadByte (&net_message);
				if (partflags & 1)
					state->model_parts[i].modelindex = MSG_ReadByte (&net_message);
				if (partflags & 2)
					state->model_parts[i].invisible_objects = MSG_ReadByte (&net_message);
				if (partflags & 4)
				{
					skinbits = MSG_ReadByte (&net_message);
					for (j = 0; j < MAX_MODELPART_OBJECTS; j++)
					{
						if (skinbits & (1<<j))
							state->model_parts[i].skinnum[j] = MSG_ReadByte (&net_message);
					}
				}
			}
		}
	}

	if (flags & PS_WEAPONFRAME)
	{
		state->gunframe = MSG_ReadByte (&net_message);
		state->gunoffset[0] = MSG_ReadChar (&net_message)*0.25;
		state->gunoffset[1] = MSG_ReadChar (&net_message)*0.25;
		state->gunoffset[2] = MSG_ReadChar (&net_message)*0.25;
		state->gunangles[0] = MSG_ReadChar (&net_message)*0.25;
		state->gunangles[1] = MSG_ReadChar (&net_message)*0.25;
		state->gunangles[2] = MSG_ReadChar (&net_message)*0.25;
	}

	if (flags & PS_BLEND)
	{
		state->blend[0] = MSG_ReadByte (&net_message)/255.0;
		state->blend[1] = MSG_ReadByte (&net_message)/255.0;
		state->blend[2] = MSG_ReadByte (&net_message)/255.0;
		state->blend[3] = MSG_ReadByte (&net_message)/255.0;
	}

	if (flags & PS_FOV)
		state->fov = MSG_ReadByte (&net_message);

	if (flags & PS_RDFLAGS)
		state->rdflags = MSG_ReadByte (&net_message);

	// parse stats
	statbits = MSG_ReadLong (&net_message);
	for (i=0 ; i<MAX_STATS ; i++)
		if (statbits & (1<<i) )
			state->stats[i] = MSG_ReadShort(&net_message);
}


/*
==================
CL_FireEntityEvents

==================
*/
void CL_FireEntityEvents (frame_t *frame)
{
	entity_state_t		*s1;
	int					pnum, num;

	for (pnum = 0 ; pnum<frame->num_entities ; pnum++)
	{
		num = (frame->parse_entities + pnum)&(MAX_PARSE_ENTITIES-1);
		s1 = &cl_parse_entities[num];
		if (s1->event)
			CL_EntityEvent (s1);

		// EF_TELEPORTER acts like an event, but is not cleared each frame
		if (s1->effects & EF_TELEPORTER)
			CL_TeleporterParticles (s1);
	}
}


/*
================
CL_ParseFrame
================
*/
void CL_ParseFrame (void)
{
	int			cmd;
	int			len;
	frame_t		*old;

	memset (&cl.frame, 0, sizeof(cl.frame));

#if 0
	CL_ClearProjectiles(); // clear projectiles for new frame
#endif

	cl.frame.serverframe = MSG_ReadLong (&net_message);
	cl.frame.deltaframe = MSG_ReadLong (&net_message);
	cl.frame.servertime = cl.frame.serverframe*cl_framemsec;	// PATCH (P:0x110166EB): higher tickrate

	// BIG HACK to let old demos continue to work
	if (cls.serverProtocol != 26)
		cl.surpressCount = MSG_ReadByte (&net_message);

	if (cl_shownet->value == 3)
		Com_Printf ("   frame:%i  delta:%i\n", cl.frame.serverframe,
		cl.frame.deltaframe);

	// If the frame is delta compressed from data that we
	// no longer have available, we must suck up the rest of
	// the frame, but not use it, then ask for a non-compressed
	// message 
	if (cl.frame.deltaframe <= 0)
	{
		cl.frame.valid = true;		// uncompressed frame
		old = NULL;
		cls.demowaiting = false;	// we can start recording now
	}
	else
	{
		old = &cl.frames[cl.frame.deltaframe & UPDATE_MASK];
		if (!old->valid)
		{	// should never happen
			Com_Printf ("Delta from invalid frame (not supposed to happen!).\n");
		}
		if (old->serverframe != cl.frame.deltaframe)
		{	// The frame that the server did the delta from
			// is too old, so we can't reconstruct it properly.
			Com_Printf ("Delta frame too old.\n");
		}
		else if (cl.parse_entities - old->parse_entities > MAX_PARSE_ENTITIES-128)
		{
			Com_Printf ("Delta parse_entities too old.\n");
		}
		else
			cl.frame.valid = true;	// valid delta parse
	}

	// clamp time 
	if (cl.time > cl.frame.servertime)
		cl.time = cl.frame.servertime;
	else if (cl.time < cl.frame.servertime - cl_framemsec)	// PATCH (P:0x110166FF)
		cl.time = cl.frame.servertime - cl_framemsec;

	// read areabits
	len = MSG_ReadByte (&net_message);
	// KP-PORT: the length comes from the server; more than the 32-byte
	// array (MAX_MAP_AREAS/8) wrote over the rest of cl.frame
	if (len > (int)sizeof(cl.frame.areabits))
		Com_Error (ERR_DROP, "CL_ParseFrame: invalid areabits length %i", len);
	MSG_ReadData (&net_message, &cl.frame.areabits, len);

	// read playerinfo
	cmd = MSG_ReadByte (&net_message);
	SHOWNET(svc_strings[cmd]);
	if (cmd != svc_playerinfo)
		Com_Error (ERR_DROP, "CL_ParseFrame: not playerinfo");
	CL_ParsePlayerstate (old, &cl.frame);

	// read packet entities
	cmd = MSG_ReadByte (&net_message);
	SHOWNET(svc_strings[cmd]);
	if (cmd != svc_packetentities)
		Com_Error (ERR_DROP, "CL_ParseFrame: not packetentities");
	CL_ParsePacketEntities (old, &cl.frame);

#if 0
	if (cmd == svc_packetentities2)
		CL_ParseProjectiles();
#endif

	// save the frame off in the backup array for later delta comparisons
	cl.frames[cl.frame.serverframe & UPDATE_MASK] = cl.frame;

	if (cl.frame.valid)
	{
		// getting a valid frame message ends the connection process
		if (cls.state != ca_active)
		{
			cls.state = ca_active;
			cl.force_refdef = true;
			cl.predicted_origin[0] = cl.frame.playerstate.pmove.origin[0]*0.125;
			cl.predicted_origin[1] = cl.frame.playerstate.pmove.origin[1]*0.125;
			cl.predicted_origin[2] = cl.frame.playerstate.pmove.origin[2]*0.125;
			VectorCopy (cl.frame.playerstate.viewangles, cl.predicted_angles);
			if (cls.disable_servercount != cl.servercount
				&& cl.refresh_prepped)
				SCR_EndLoadingPlaque ();	// get rid of loading plaque

			// KP-PORT (Yamagi, cl_loadpaused): in the game, so let it run
			if (cl_paused_at_load)
			{
				extern cvar_t	*cl_loadpaused;

				if (cl_loadpaused->value)
					Cvar_Set ("paused", "0");
				cl_paused_at_load = false;
			}
		}
		cl.sound_prepped = true;	// can start mixing ambient sounds
	
		// fire entity events
		CL_FireEntityEvents (&cl.frame);
		CL_CheckPredictionError ();
	}
}

/*
==========================================================================

INTERPOLATE BETWEEN FRAMES TO GET RENDERING PARMS

==========================================================================
*/

struct model_s *S_RegisterSexedModel (entity_state_t *ent, char *base)
{
	int				n;
	char			*p;
	struct model_s	*mdl;
	char			model[MAX_QPATH];
	char			buffer[MAX_QPATH];

	// determine what model the client is using
	model[0] = 0;
	n = CS_PLAYERSKINS + ent->number - 1;
	if (cl.configstrings[n][0])
	{
		p = strchr(cl.configstrings[n], '\\');
		if (p)
		{
			p += 1;
			Q_strlcpy(model, p, sizeof(model));
			p = strchr(model, '/');
			if (p)
				*p = 0;
		}
	}
	// if we can't figure it out, they're male
	if (!model[0])
		Q_strlcpy(model, "male", sizeof(model));

	Com_sprintf (buffer, sizeof(buffer), "players/%s/%s", model, base+1);
	mdl = re.RegisterModel(buffer);
	if (!mdl) {
		// not found, try default weapon model
		Com_sprintf (buffer, sizeof(buffer), "players/%s/weapon.md2", model);
		mdl = re.RegisterModel(buffer);
		if (!mdl) {
			// no, revert to the male model
			Com_sprintf (buffer, sizeof(buffer), "players/%s/%s", "male", base+1);
			mdl = re.RegisterModel(buffer);
			if (!mdl) {
				// last try, default male weapon.md2
				Com_sprintf (buffer, sizeof(buffer), "players/male/weapon.md2");
				mdl = re.RegisterModel(buffer);
			}
		} 
	}

	return mdl;
}

// PMM - used in shell code 
extern int Developer_searchpath (int who);
// pmm
/*
===============
CL_AddPacketEntities

Kingpin version, ported from retail kingpin.exe @ 0x4056A0.

Major changes vs Q2 3.21:
- parental lock gating (RF2_ONLY_PARENTAL_LOCKED / RF2_PASSALPHA)
- per-entity alpha and scale
- MDX model_parts: multipart character assembly (modelindex == 255)
  through the 260-byte clientinfo records, plus num_parts sub-entities
- model_lighting copied into the render entity
- renderfx2 carried as ent.renderfx; ent.flags = entity_state.renderfx
- money bag attachment (RF2_MONEYBAG, Bagman teamplay)
- flame thrower hooks, blob shadows
- effect trail priority chain uses Kingpin's EF_ table

- vehicle camera spring (CL_VehicleCamera, retail 0x405B4F; pm_type
  PM_HOVERCAR/PM_HOVERCAR_GROUND/PM_BIKE). Only reached with g_vehicle_test
  set (retail SV_Init registers it with default "0").
===============
*/

// Kingpin clientinfo: kp_clientinfo_t in client.h (kp_clientinfo.c)

/*
===============
CL_VehicleCamera

KP-PORT: retail CL_AddPacketEntities 0x405B4F..0x406172, the local player's
vehicle (pm_type PM_HOVERCAR, PM_HOVERCAR_GROUND, PM_BIKE; only with
g_vehicle_test set). Springs the vehicle's angles towards a target offset:
the bike leans into the strafe keys (it steers with them, cl_input.c), the
hovercars lean into fast turns and otherwise wobble at random every half
second; the ground slope from pmove (cl_vehicle_tilt) is added on top. The
result is also the first-person view for the grounded vehicles
(CL_CalcViewValues) and the chase camera's basis (CL_ChaseCam). Retail
quirks kept: the timer is never reset, and the speed limit compares twice
the velocity with the remaining distance.
===============
*/
extern vec3_t	cl_vehicle_tilt;						// cl_pred.c, retail 0x1395D8C
extern int		kp_moveleft_down, kp_moveright_down;	// cl_input.c

static int		kp_vcam_time = -999;	// retail 0x44E47C
static vec3_t	kp_vcam_oldangles;		// retail 0x45AB88, cl.viewangles last frame
static vec3_t	kp_vcam_cur;			// retail 0x45ABAC, current offset
static vec3_t	kp_vcam_vel;			// retail 0x45ABB8, spring velocity (deg/s)
static vec3_t	kp_vcam_ofs;			// retail 0x45ABC4, target offset

static void CL_VehicleCamera (vec3_t angles)
{
	int		pm_type = cl.frame.playerstate.pmove.pm_type;
	float	K, d, r;
	int		i, timer;

	angles[PITCH] = cl.viewangles[PITCH];

	if (pm_type == PM_HOVERCAR_GROUND)
		K = 3.5f;
	else if (pm_type == PM_BIKE)
	{
		vec3_t	v;
		float	f;

		for (i = 0; i < 3; i++)
			v[i] = cl.frame.playerstate.pmove.velocity[i] * 0.125f;
		f = VectorLength (v) * (1.0f / 600.0f);
		if (f > 1.0f)
			f = 1.0f;
		K = f * 56.0f;
	}
	else
		K = 7.0f;

	// target offset
	if (kp_vcam_time <= -999)
		kp_vcam_time = cl.time;
	else if (pm_type == PM_BIKE)
	{
		if (kp_moveleft_down)
			kp_vcam_ofs[ROLL] = kp_moveright_down ? 0 : K;
		else
			kp_vcam_ofs[ROLL] = kp_moveright_down ? -K : 0;
		kp_vcam_time = 0;
	}
	else
	{
		d = AngleDiff (cl.viewangles[YAW], kp_vcam_oldangles[YAW]);	// old - new
		if ((float)fabs (d) > cls.frametime * 35.0f)
		{
			r = (float)fabs (d) / (cls.frametime * 90.0f);
			if (d > 0)
				kp_vcam_ofs[ROLL] = -K * r;
			else
				kp_vcam_ofs[ROLL] = r * K;
			kp_vcam_time = 0;
		}
		else if (kp_vcam_time < cl.time - 500)
		{
			for (i = 0; i < 3; i++)
				kp_vcam_ofs[i] = ((float)rand () * 3.0518509e-05f * 2 - 1.0f) * 1.5f;
			kp_vcam_time = cl.time;
		}
	}

	// per-axis spring
	timer = kp_vcam_time;
	for (i = 0; i < 3; i++)
	{
		float	target, D, S, acc, F;

		target = kp_vcam_ofs[i] + cl_vehicle_tilt[i];
		D = target - kp_vcam_cur[i];

		if (pm_type == PM_BIKE)
		{
			S = ((float)fabs (D) * 0.5f + 1.0f) * 2;
			if (S > 60.0f)
				S = 60.0f;
			if (i == 0)
				S = S + S;
		}
		else if (timer == 0 && i == 2)
			S = K;
		else
		{
			float	A = (float)fabs (kp_vcam_cur[i] - cl_vehicle_tilt[i]);

			if (A > K * 0.25f)
				S = A / K * 5.0f;
			else if (A < 3.0f && fabs (kp_vcam_cur[i]) < 1.5f)
				S = 0.3f;
			else
				S = 1.0f;
		}

		acc = ((target < 0) ? 2 : 1) * cls.frametime * S * 7.5f;
		F = (S - 1.0f) * 0.5f + 1.0f;

		if (D > 0)
		{
			if (kp_vcam_vel[i] * 2 < D)
			{
				kp_vcam_vel[i] += acc;
				if (F * 10.0f < kp_vcam_vel[i])
					kp_vcam_vel[i] = F * 10.0f;
				if (kp_vcam_vel[i] * 2 < D)
					kp_vcam_vel[i] = D * 2;
			}
			else
				kp_vcam_vel[i] = D * 2;
		}
		else if (D < 0)
		{
			if (kp_vcam_vel[i] * 2 > D)
			{
				kp_vcam_vel[i] -= acc;
				if (F * -10.0f > kp_vcam_vel[i])
					kp_vcam_vel[i] = F * -10.0f;
				if (kp_vcam_vel[i] * 2 > D)
					kp_vcam_vel[i] = D * 2;
			}
			else
				kp_vcam_vel[i] = D * 2;
		}
		else
		{
			float	ov = kp_vcam_vel[i];
			float	nv = ov - cls.frametime * ov;

			kp_vcam_vel[i] = nv;
			if (ov != 0 && nv != 0 && ((ov > 0) != (nv > 0)))
				kp_vcam_vel[i] = 0;
		}

		if (pm_type == PM_BIKE && fabs (D) < fabs (cls.frametime * kp_vcam_vel[i]))
			kp_vcam_cur[i] = target;
		else
			kp_vcam_cur[i] += cls.frametime * kp_vcam_vel[i];

		angles[i] += kp_vcam_cur[i];
	}

	VectorCopy (cl.viewangles, kp_vcam_oldangles);
}

// flame thrower / self-entity globals (local player, set here, used by CL_CalcViewValues)
entity_state_t	*kp_self_state;
entity_t		*kp_self_rent;
int				kp_self_onfire;
static centity_t	*kp_self_flame_cent;	// KP-PORT: the local flame stream, drawn in CL_CalcViewValues
static vec3_t		kp_self_flame_org;
static int			kp_self_flame_rfx2;
vec3_t			kp_viewforward;
model_lighting_t kp_self_lighting;
int kp_self_dirlit;	// PATCH: local player's entity is in the frame and directionally lit
vec3_t			kp_self_angles;

// effect helpers (kp_stubs.c)
void CL_GibEffect (vec3_t from, vec3_t to, centity_t *cent);
void CL_GrenadeEffect (vec3_t org);
void CL_FliesEffect (centity_t *cent, vec3_t org);
void CL_TrapEffect (entity_t *ent);
void CL_FlagTrail (vec3_t from, vec3_t to, float color);


/*
=====================
CL_SetEntityModel

Kingpin helper (retail sub_405540): resolve a modelindex through
cl.model_draw and point the render entity at it.
=====================
*/
static void CL_SetEntityModel (entity_t *ent, int modelindex)
{
	if (modelindex >= 0 && modelindex < MAX_MODELS)
		ent->model = cl.model_draw[modelindex];
	else
		ent->model = NULL;
}


void CL_AddPacketEntities (frame_t *frame)
{
	entity_t			ent;
	entity_state_t		*s1;
	float				autorotate;
	int					pnum;
	centity_t			*cent;
	int					autoanim;
	int					effects, renderfx, renderfx2;
	int					i;

	autorotate = anglemod (cl.time / 10.0f);
	autoanim = 2 * cl.time / 1000;

	memset (&ent, 0, sizeof(ent));
	kp_self_dirlit = 0;	// PATCH: set below if our own entity is in this frame with RF2_DIR_LIGHTS

	AngleVectors (cl.refdef.viewangles, kp_viewforward, NULL, NULL);

	for (pnum = 0; pnum < frame->num_entities; pnum++)
	{
		s1 = &cl_parse_entities[(frame->parse_entities + pnum) & (MAX_PARSE_ENTITIES-1)];

		cent = &cl_entities[s1->number];

		effects = s1->effects;
		renderfx = s1->renderfx;
		renderfx2 = s1->renderfx2;

		// Kingpin: parental lock gating
		if (renderfx2 & RF2_ONLY_PARENTAL_LOCKED)
		{
			if (!cl_parental_lock->value || cl_parental_override->value)
				continue;
		}

		// Kingpin: RF2_PASSALPHA carries a computed alpha
		if (renderfx2 & RF2_PASSALPHA)
		{
			if (s1->effects)
			{
				// retail 0x4056A0: 1.0 - (effects - 1) * dbl_44C508 (= 1/254)
				s1->alpha = 1.0f - (s1->effects - 1) * (1.0f/254.0f);
				ent.alpha = s1->alpha;
			}
			else
			{
				ent.alpha = s1->alpha;
			}
			effects = 0;
		}
		else
		{
			ent.alpha = 0;
		}

		ent.invisible_objects = 0;
		// Kingpin: retail's per-entity reset here clears the FULL
		// 8-byte object_skins[] array (two 4-byte writes covering indices
		// 0-3 and 4-7 -- decompile @ CL_AddPacketEntities, entity+77/+81),
		// not just indices 0 and 4. The old per-index version left indices
		// 1,2,3,5,6,7 unreset across entities within the same packet-entity
		// loop (ent is a single struct reused for the whole frame, memset
		// only once before the loop, matching retail). Currently dormant
		// (every is_part=1 path does a full memcpy of object_skins right
		// before use) but a real, fixable deviation from retail.
		memset (ent.object_skins, 0, sizeof(ent.object_skins));
		ent.is_part = 0;

		//
		// frame animations
		//
		if (effects & EF_ANIM01)
			ent.frame = autoanim & 1;
		else if (effects & EF_ANIM23)
			ent.frame = (autoanim & 1) + 2;
		else if (effects & EF_ANIM_ALL)
			ent.frame = autoanim;
		else if (effects & (EF_ANIM_ALLFAST | EF_ANIM_ALLFAST_NEW))
			ent.frame = cl.time / 100;
		else
			ent.frame = s1->frame;

		//
		// powerup shells (retail 0x4056A0: pent red, quad blue, as Q2;
		// each only clears its own bit)
		//
		if (effects & EF_PENT)
		{
			effects = (effects & ~EF_PENT) | EF_COLOR_SHELL;
			renderfx |= RF_SHELL_RED;
		}
		if (effects & EF_QUAD)
		{
			effects = (effects & ~EF_QUAD) | EF_COLOR_SHELL;
			renderfx |= RF_SHELL_BLUE;
		}

		// KP-PORT, test aid (not in retail): r_testshell puts colour shells
		// on entities, red/green/blue by entity number % 3, to exercise the
		// shell paths of the renderer. 1: characters (entities with model
		// parts) as solid shells (shell bits in renderfx, as a client hook
		// on CL_DeltaEntity would); 2: every entity the same way; 3: every
		// entity through the EF_COLOR_SHELL translucent overlay pass.
		if (r_testshell->value && (r_testshell->value != 1 || s1->num_parts))
		{
			int	shell = (s1->number % 3 == 0) ? RF_SHELL_RED
				: (s1->number % 3 == 1) ? RF_SHELL_GREEN : RF_SHELL_BLUE;

			renderfx |= shell;
			if (r_testshell->value >= 3)
				effects |= EF_COLOR_SHELL;
		}

		ent.backlerp = 1.0 - cl.lerpfrac;
		ent.oldframe = cent->prev.frame;
		CL_AnimTimebase (s1->number, &ent);	// PATCH (P:0x110058D1): 10 Hz animation
		ent.scale = s1->scale;
		ent.kp_solid = s1->solid;	// KP-PORT: for r_showbbox 2

		//
		// interpolate origin
		//
		// PATCH (community patch v1.21p12, 0x004058D1): only beams step
		// discretely; RF_FRAMELERP models are origin-lerped too
		if (renderfx & RF_BEAM)
		{
			// step origin discretely, for frame lerped models and beams
			VectorCopy (s1->origin, ent.origin);
			VectorCopy (s1->old_origin, ent.oldorigin);
		}
		else
		{
			for (i = 0; i < 3; i++)
			{
				ent.origin[i] = cent->prev.origin[i] + cl.lerpfrac * (s1->origin[i] - cent->prev.origin[i]);
				ent.oldorigin[i] = ent.origin[i];
			}
		}

		// Kingpin: directional lighting rides along
		memcpy (&ent.model_lighting, &s1->model_lighting, sizeof(model_lighting_t));

		if (renderfx == RF_TRANSLUCENT)
			ent.alpha = 0.7;

		ent.renderfx = renderfx2;
		ent.flags = (effects & EF_COLOR_SHELL) ? 0 : renderfx;

		//
		// angles
		//
		if (effects & EF_ROTATE)
		{
			// bonus items rotate at a fixed rate
			ent.angles[0] = 0;
			ent.angles[1] = autorotate;
			ent.angles[2] = 0;
		}
		else
		{
			if (effects & EF_SPINNINGLIGHTS)
			{
				vec3_t	lightorg, forward;
				vec3_t	lightangles;

				ent.angles[0] = 0;
				ent.angles[1] = anglemod (cl.time / 2) + s1->angles[1];	// retail 0x4056A0, as Q2
				ent.angles[2] = 180;
				AngleVectors (ent.angles, forward, NULL, NULL);
				VectorMA (ent.origin, 64, forward, lightorg);
				V_AddLight (lightorg, 100, 1, 0, 0);
			}
			else if (effects & EF_FLASHLIGHT)
			{
				V_AddLight (ent.origin, 300, 0.8, 0.6, 0.6);
				V_AddLight (ent.origin, 100, 1, 1, 1);
			}
			else
			{
				// interpolate angles
				for (i = 0; i < 3; i++)
					ent.angles[i] = LerpAngle (cent->prev.angles[i], s1->angles[i], cl.lerpfrac);
			}
		}

		if (s1->number == cl.playernum + 1)
		{
			//
			// the local player
			//
			// KP-PORT (metal-sparks decal array +
			// flamethrower fix): ROOT CAUSE of the "flamethrower doesn't throw
			// any flames" bug. kp_self_state/kp_self_rent/kp_self_onfire were
			// captured here but had ZERO consumers anywhere in the codebase --
			// confirmed via a whole-tree grep finding only these 4 assignment
			// sites and no read of kp_self_onfire anywhere. This branch is
			// reached only for the local player's OWN entity; a few lines
			// below, the non-chasecam first-person case does `continue;`
			// before ever reaching the effects-trail code (EF_FLAMETHROWER
			// etc.) that the "other entities" branch below uses to call
			// CL_FlameEffects -- so retail's real local-player flame path is
			// genuinely reached through a DIFFERENT mechanism. Decompiled the
			// two retail addresses this port's TODO comments already cited
			// for this call site: sub_403A70 (decomp/engine/unidentified/
			// 00403A70_sub_403A70.c, ~600 lines) turns out to be the REAL,
			// much larger flamethrower flame-STREAM system -- it CL_PMTrace's
			// a beam out from the view/weapon, maintains its own malloc'd
			// linked list of "flame junction" nodes (matching this port's
			// existing, already-declared but never-produced
			// cent->current.flamejunc_head/flamejunc_head2 fields), and
			// spawns real dword_48269C/re.SpawnSprite type=120/122 sprites
			// (kp_sprites[120]="sprites/fthrow1.tga", kp_sprites[122]=
			// "sprites/fthrow_blue4.tga" -- both already present in this
			// port's ref_gl/kp_fog.c sprite table, and both explicitly
			// excluded from R_SpawnSprite's merge-radius de-dup gate, which
			// matches a continuous flame stream needing many overlapping
			// spawns) in a 9-sprite angular fan plus a trailing per-junction-
			// node chain. This is genuinely large, separate infrastructure
			// (a new persistent junction-node system, not just a spawn call)
			// -- now ported (see below and
			// client/cl_newfx.c's CL_FlameStreamEffects for the full
			// algorithm writeup).
			//
			// FIX APPLIED (closing the "zero
			// flames" bug): rather than leave kp_self_onfire as dead-end
			// state, the local player got a CL_FlameEffects call matching
			// the "other entities" branch below -- a decompile-informed
			// stopgap (not a full sub_403A70 port), confirmed live to
			// produce a real but STATIONARY puff (sprites never travelled
			// forward).
			//
			// KP-PORT (flamethrower stream/beam
			// effect): replaced that stopgap with the real sub_403A70 port,
			// CL_FlameStreamEffects -- the actual forward-travelling
			// beam/junction-chain system. Condition now checks
			// cent->flame_junc_head, this port's own client-local storage
			// (NOT cent->current.flamejunc_head -- see
			// CL_FlameStreamEffects's header comment for why that field
			// is unsafe to write from here).
			// KP-PORT: retail CL_AddPacketEntities 0x4056A0 only notes the
			// local flame stream here; CL_CalcViewValues (which retail runs
			// after all entities, see CL_AddEntities) draws it from the new
			// view position, unless the player is dead
			if ((renderfx2 & RF2_FLAMETHROWER) || cent->flame_junc_head)
			{
				kp_self_state = s1;
				kp_self_rent = NULL;
				kp_self_onfire = 1;
				kp_self_flame_cent = cent;
				VectorCopy (ent.origin, kp_self_flame_org);
				kp_self_flame_rfx2 = renderfx2;
			}
			else
			{
				kp_self_onfire = 0;
			}

			memcpy (&kp_self_lighting, &s1->model_lighting, sizeof(model_lighting_t));
			kp_self_dirlit = (renderfx2 & RF2_DIR_LIGHTS) != 0;	// PATCH (V_AddEntity weapon test)

			if (cl.frame.playerstate.pmove.pm_type == PM_HOVERCAR
				|| cl.frame.playerstate.pmove.pm_type == PM_HOVERCAR_GROUND
				|| cl.frame.playerstate.pmove.pm_type == PM_BIKE)
				CL_VehicleCamera (ent.angles);
			VectorCopy (ent.angles, kp_self_angles);

			if (!(cl.frame.playerstate.pmove.pm_flags & PMF_CHASECAM))
			{
				// only render through mirrors in first person
				ent.flags |= RF_VIEWERMODEL;

				if (effects & EF_FLAG1)
					V_AddLight (ent.origin, 225, 1.0, 0.1, 0.1);
				else if (effects & EF_FLAG2)
					V_AddLight (ent.origin, 225, 0.1, 0.1, 1.0);

				continue;
			}
			// chase cam: fall through and draw the player model like any other
			// (retail keeps the effects as adjusted above)
		}
		else
		{
			//
			// other entities: flames and shadows
			//
			// KP-PORT (flamethrower stream/beam
			// effect): real sub_403A70 port -- see CL_FlameStreamEffects's
			// header comment (client/cl_newfx.c) for the full algorithm
			// writeup. Replaces the earlier CL_FlameEffects
			// stopgap this TODO used to point at; condition now checks
			// cent->flame_junc_head (client-local storage, not
			// cent->current.flamejunc_head -- see that header for why).
			if ((renderfx2 & RF2_FLAMETHROWER) || cent->flame_junc_head)
				CL_FlameStreamEffects (cent, ent.origin, ent.angles, renderfx2, false);

			// retail 0x4056A0 -> sub_404A20: the flame shooter's flame
			// stream (target_flamethrower sets RF2_FLAMESHOOTER, plus _MOD),
			// see CL_FlameShooterEffects (cl_newfx.c)
			if (((renderfx2 & RF2_FLAMESHOOTER) && !(renderfx2 & RF2_PASSLIGHT)) || cent->current.flamejunc_head2)
			{
				if (renderfx2 & RF2_FLAMESHOOTER_MOD)
				{
					CL_FlameShooterEffects (&ent, s1, ent.origin);
				}
				else
				{
					vec3_t	flameorg;

					VectorCopy (ent.origin, flameorg);
					flameorg[2] += 20;	// retail flt_44C4A8
					CL_FlameShooterEffects (&ent, s1, flameorg);
				}
			}
		}

		if (renderfx & RF_BEAM)
		{
			// beams: no model, palette-cycled skin
			ent.alpha = 0.3;
			ent.model = NULL;
			ent.skinnum = (s1->skinnum >> ((rand() % 4) * 8)) & 0xFF;
		}
		else if (s1->modelindex == 255)
		{
			//
			// Kingpin: multipart MDX character (players and cast)
			//
			kp_clientinfo_t	*ci;
			int				part;

			ci = &kp_clientinfos[s1->skinnum & 0xFF];

			// PATCH (community patch v1.21p12, P:sub_1101658B at 0x004062E6):
			// "bright team skins" -- in team games (the statusbar layout has
			// "teams ") players are drawn fullbright, or at 150% for
			// r_brightteam 2 (RF_BRIGHTTEAM, see gl_mesh.c).
			if (r_brightteam->value && strstr (cl.configstrings[CS_STATUSBAR], "teams "))
				ent.flags |= (r_brightteam->value >= 2) ? (RF_FULLBRIGHT | RF_BRIGHTTEAM) : RF_FULLBRIGHT;

			// PATCH (community patch v1.21p12, P:sub_1101658B): "chasecam
			// transparency" -- spectating or in the chasecam, a character
			// the view is inside or very close to (32 units) fades to
			// between 50% and opaque. The view origin is last frame's (the
			// port keeps retail's late CL_CalcViewValues).
			if (cl_entities[cl.playernum+1].serverframe != cl.frame.serverframe
				|| ((cl.frame.playerstate.pmove.pm_flags & PMF_CHASECAM)
					&& cl.frame.playerstate.pmove.pm_type < 7))
			{
				float	dx = cl.refdef.vieworg[0] - ent.origin[0];
				float	dy = cl.refdef.vieworg[1] - ent.origin[1];
				float	d2 = dx*dx + dy*dy;

				if (d2 < 1024)
				{
					float	top = ent.origin[2] + 48 - 12;	// patch: frame bbox top - 12
					float	z = cl.refdef.vieworg[2];
					float	dz = 0;

					if (z > top)
						dz = z - top;
					else if (z < ent.origin[2] - 24)
						dz = z - (ent.origin[2] - 24);
					d2 += dz*dz;
					if (d2 < 1024)
					{
						ent.flags |= RF_TRANSLUCENT;
						ent.alpha = d2 / 1024 > 0.5f ? d2 / 1024 : 0.5f;
					}
				}
			}

			if (ci->part_models[0])
			{
				for (part = 0; part < MAX_MODEL_PARTS; part++)
				{
					struct model_s	*pmodel;
					struct image_s	*pskin;

					if (part >= 3)
						break;	// parts 0..2 are head/legs/body; part 3 (weapon) handled below

					ent.skinnum = 0;
					pskin = ci->part_skins[part];
					pmodel = ci->part_models[part];
					ent.skin = pskin;
					ent.model = pmodel;

					if ((part <= 2 && pskin == NULL) || pmodel == NULL)
					{
						// fall back to the base clientinfo record
						pmodel = kp_base_clientinfo.part_models[part];
						pskin = kp_base_clientinfo.part_skins[part];
						ent.model = pmodel;
						ent.skin = pskin;
					}

					if (pmodel)
					{
						// retail 0x406368: the part's hidden objects apply
						// only without the parental lock
						if (!cl_parental_lock->value)
							ent.invisible_objects = s1->model_parts[part].invisible_objects;
						else
							ent.invisible_objects = 0;
						V_AddEntity (&ent);
					}
				}

				// KP-PORT: retail 0x4056A0 -- the extras.txt models (hats,
				// cigar, ...) follow head/legs/body in the clientinfo record
				// and are drawn with their own skins, unless part 3 is not a
				// player weapon and model_parts[0].invisible_objects is set
				if (s1->model_parts[3].modelindex == 255 || !s1->model_parts[0].invisible_objects)
				{
					for (part = 0; part < 8 && ci->extras[part]; part++)
					{
						ent.skinnum = 0;
						ent.skin = NULL;
						ent.model = ci->extras[part];
						if (!cl_parental_lock->value && 3 + part < MAX_MODEL_PARTS)
							ent.invisible_objects = s1->model_parts[3 + part].invisible_objects;
						else
							ent.invisible_objects = 0;
						V_AddEntity (&ent);
					}
				}
			}
			else
			{
				// no clientinfo model yet: bare model. KP-PORT: retail 0x4056A0
				// skips only the body parts and extras here; the weapon (base gun
				// fallback) and the money bag below are still drawn
				ent.skin = NULL;
				ent.skinnum = s1->skinnum;
				CL_SetEntityModel (&ent, s1->modelindex);
			}

			//
			// part 3: the weapon, with pain-skin variants
			//
			ent.skin = NULL;
			ent.invisible_objects = 0;
			if (s1->model_parts[3].modelindex == 255)
			{
				int		painskin;

				painskin = (s1->skinnum >> 8) & 0xFF;
				if (!cl_vwep->value || painskin > 15)	// KP-PORT: retail 0x4056A0 tests cl_vwep here, not cl_parental_lock
					painskin = 0;

				ent.model = ci->gun_models[painskin];
				if (!ent.model)
				{
					if (painskin)
						ent.model = ci->gun_models[0];
					if (!ent.model)
						ent.model = kp_base_clientinfo.gun_models[0];	// retail 0x406441
				}
				V_AddEntity (&ent);
			}

			//
			// Bagman money bag
			//
			if (renderfx2 & RF2_MONEYBAG)
			{
				vec3_t	forward, right, up, bagorg;
				entity_t	saved = ent;	// PATCH: restore the whole entity afterwards

				ent.flags &= ~(RF_FULLBRIGHT | RF_BRIGHTTEAM);	// PATCH: no bright-team light on the bag
				ent.model = re.RegisterModel ("models/pu_icon/money/money_lg.md2");
				ent.skinnum = 0;
				ent.frame = 0;
				ent.oldframe = 0;
				AngleVectors (s1->angles, forward, right, up);
				// retail 0x406468: offset origin and oldorigin by
				// -18 forward, +14 up, -4 right, and pitch the bag 30
				// degrees (flt_44C4A4)
				VectorScale (forward, -18, bagorg);
				VectorMA (bagorg, 14, up, bagorg);
				VectorMA (bagorg, -4, right, bagorg);
				VectorAdd (ent.origin, bagorg, ent.origin);
				VectorAdd (ent.oldorigin, bagorg, ent.oldorigin);
				ent.angles[0] += 30;
				V_AddEntity (&ent);
				// PATCH (community patch, P:0x11016095 / 0x0040656B): restore
				// the model, angles, origin and frames too. The port (like
				// retail) left ent.model on the money bag, so effects added
				// for this player below (e.g. the spawn-protection shell)
				// drew the bag with the player's frame numbers: the
				// "r_cullaliasmodel" errors with a cashbag during spawn
				// protection.
				ent = saved;
				ent.skinnum = s1->skinnum;
				ent.skin = NULL;
			}
		}
		else
		{
			//
			// regular model
			//
			ent.skin = NULL;
			ent.skinnum = s1->skinnum;
			CL_SetEntityModel (&ent, s1->modelindex);
		}

		//
		// add the base entity and any MDX sub-parts
		//
		if (s1->modelindex || s1->num_parts)
		{
			qboolean	is_bfg;

			is_bfg = (effects & EF_BFG) != 0;
			if (is_bfg)
			{
				ent.alpha = 0.3;
				ent.flags |= RF_TRANSLUCENT;
			}

			// retail 0x40661F: EF_PLASMA (as Q2), not EF_TRAP
			if (effects & EF_PLASMA)
			{
				ent.alpha = 0.6;
				ent.flags |= RF_TRANSLUCENT;
			}

			if (s1->modelindex && s1->modelindex != 255)
				V_AddEntity (&ent);

			if (s1->num_parts && s1->modelindex != 255)
			{
				for (i = 0; i < MAX_MODEL_PARTS; i++)
				{
					if (!s1->model_parts[i].modelindex)
						continue;
					ent.invisible_objects = s1->model_parts[i].invisible_objects;
					CL_SetEntityModel (&ent, s1->model_parts[i].modelindex);
					memcpy (ent.object_skins, s1->model_parts[i].skinnum, sizeof(ent.object_skins));
					ent.is_part = 1;
					V_AddEntity (&ent);
				}
			}

			// color shell pass (retail 0x4066DA: renderfx with the shell
			// bits, as Q2; the model pass above had flags 0)
			if (effects & EF_COLOR_SHELL)
			{
				ent.flags = renderfx | RF_TRANSLUCENT;
				ent.alpha = 0.3;
				V_AddEntity (&ent);
			}

			ent.skinnum = 0;
			ent.alpha = 0;
			ent.skin = NULL;
			ent.flags = 0;

			if (effects & EF_POWERSCREEN)
			{
				ent.model = cl_mod_powerscreen;
				ent.oldframe = 0;
				ent.frame = 0;
				ent.flags = RF_TRANSLUCENT | RF_SHELL_GREEN;
				ent.alpha = 0.3;
				V_AddEntity (&ent);
			}

			//
			// effect trails (priority chain)
			//
			if (effects & ~EF_ROTATE)
			{
				if (effects & EF_ROCKET)
				{
					CL_KPRocketTrail (cent->lerp_origin, ent.origin);	// KP-PORT: retail sub_40A220, flame sprites, no light
				}
				else if (effects & EF_BLASTER)
				{
					CL_BlasterTrail (cent->lerp_origin, ent.origin);
					V_AddLight (ent.origin, 200, 1, 1, 0);
				}
				else if (effects & EF_FLAMETHROWER)
				{
					CL_FlameEffects (cent, ent.origin);	// retail sub_409690 (cl_newfx.c)
				}
				else if (effects & EF_HYPERBLASTER)
				{
					V_AddLight (ent.origin, 200, 1, 1, 0);
				}
				else if (effects & EF_GIB)
				{
					CL_GibEffect (cent->lerp_origin, ent.origin, cent);
				}
				else if (effects & EF_GRENADE)
				{
					CL_GrenadeEffect (ent.origin);
					V_AddLight (ent.origin, 64, 0.9, 0.8, 0.8);
				}
				else if (effects & EF_FLIES)
				{
					CL_FliesEffect (cent, ent.origin);
				}
				else if (is_bfg)
				{
					if (effects & EF_ANIM_ALLFAST)
					{
						CL_BfgParticles (&ent);
						i = 200;
					}
					else
					{
						static int bfg_lightramp[6] = {300, 400, 600, 300, 150, 75};

						i = s1->frame;
						i = bfg_lightramp[i % 6];	// retail indexes by frame (0..5)
					}
					V_AddLight (ent.origin, i, 0, 1, 0);
				}
				else if (effects & EF_TRAP)
				{
					ent.origin[2] += 32;	// retail flt_44C490
					CL_TrapEffect (&ent);
					V_AddLight (ent.origin, (rand() % 100) + 100, 1, 0.8, 0.1);
				}
				else if (effects & EF_FLAG1)
				{
					CL_FlagTrail (cent->lerp_origin, ent.origin, 242);	// retail 0x43720000, as Q2
					V_AddLight (ent.origin, 225, 1, 0.1, 0.1);
				}
				else if (effects & EF_FLAG2)
				{
					CL_FlagTrail (cent->lerp_origin, ent.origin, 115);	// retail 0x42E60000, as Q2
					V_AddLight (ent.origin, 225, 0.1, 0.1, 1);
				}
				else if (effects & EF_IONRIPPER)
				{
					CL_IonripperTrail (cent->lerp_origin, ent.origin);
					V_AddLight (ent.origin, 100, 1, 0.5, 0.5);
				}
				else if (effects & EF_BLUEHYPERBLASTER)
				{
					V_AddLight (ent.origin, 255, 0.5, 0.5, 0.5);
				}
				else if (effects & EF_PLASMA)
				{
					if (effects & EF_ANIM_ALLFAST)
						CL_BlasterTrail (cent->lerp_origin, ent.origin);
					V_AddLight (ent.origin, 130, 1, 0.5, 0.5);
				}
			}

			VectorCopy (ent.origin, cent->lerp_origin);
		}
	}
}




/*
==============
CL_AddViewWeapon
==============
*/
void CL_AddViewWeapon (player_state_t *ps, player_state_t *ops)
{
	entity_t	gun;		// view model
	int			i;

	// allow the gun to be completely removed
	if (!cl_gun->value)
		return;

	// don't draw gun if in wide angle view
	// KP-PORT: retail cuts off at 90; patched retail
	// (wsock32.dll) and this port allow wider FOVs with the gun visible.
	if (ps->fov > 180)
		return;

	memset (&gun, 0, sizeof(gun));

	if (gun_model)
		gun.model = gun_model;	// development tool
	else
		gun.model = cl.model_draw[ps->gunindex];
	if (!gun.model)
		return;

	// set up gun position
	for (i=0 ; i<3 ; i++)
	{
		gun.origin[i] = cl.refdef.vieworg[i] + ops->gunoffset[i]
			+ cl.lerpfrac * (ps->gunoffset[i] - ops->gunoffset[i]);
		gun.angles[i] = cl.refdef.viewangles[i] + LerpAngle (ops->gunangles[i],
			ps->gunangles[i], cl.lerpfrac);
	}

	if (gun_frame)
	{
		gun.frame = gun_frame;	// development tool
		gun.oldframe = gun_frame;	// development tool
	}
	else
	{
		gun.frame = ps->gunframe;
		if (gun.frame == 0)
			gun.oldframe = 0;	// just changed weapons, don't lerp from old
		else
			gun.oldframe = ops->gunframe;
	}

	gun.flags = RF_MINLIGHT | RF_DEPTHHACK | RF_WEAPONMODEL;
	gun.backlerp = 1.0 - cl.lerpfrac;

	// PATCH (community patch v1.21p12, P:sub_11016798): the view weapon on
	// the 10 Hz animation timebase (slot 0); a new gun model, frame 0 or a
	// no-lerp frame starts it afresh
	{
		static struct model_s	*lastmodel;

		if (gun.model != lastmodel)
		{
			lastmodel = gun.model;
			gun.oldframe = gun.frame;
			CL_AnimReset (0);
		}
		else if (gun.frame == 0 || kp_view_snap)
			CL_AnimReset (0);
		CL_AnimTimebase (0, &gun);
	}

	VectorCopy (gun.origin, gun.oldorigin);	// don't lerp at all

	// KP-PORT (viewmodel junior-light bug): retail's
	// real CL_AddViewWeapon (kingpin.exe 0x406A80, decomp/engine/client__cl_ents.c/
	// 00406A80_CL_AddViewWeapon.c) copies the local player's current
	// model_lighting into the gun entity's own model_lighting
	// (qmemcpy(&gun[22], &unk_1458EA0, 0x8Cu) -- unk_1458EA0 is retail's own
	// per-frame cache of the local player's model_lighting) and
	// unconditionally sets RF2_DIR_LIGHTS on the gun's renderfx
	// (gun[18] |= 0x400u), so the viewmodel gets the same per-vertex
	// directional "junior" lighting (see gl_mesh.c's KP_VertexDirLight etc.)
	// the player's own third-person body does.
	// kp_self_lighting (this file, CL_AddPacketEntities's s1->number ==
	// cl.playernum+1 branch, ~330 lines above) is exactly retail's
	// unk_1458EA0 equivalent -- captured but formerly without
	// consumers, same dead-leftover-global pattern as
	// kp_self_onfire/kp_self_state/kp_self_rent documented in that branch.
	gun.model_lighting = kp_self_lighting;
	gun.renderfx |= RF2_DIR_LIGHTS;

	// KP-PORT (shotgun kick cut short): retail
	// CL_AddViewWeapon (0x406A80) turns RDF_NOLERP into renderfx2 bit 8 on the
	// gun only, and ref_gl then draws that frame without frame lerp
	// (0x10007C80). The view itself keeps lerping.
	if (ps->rdflags & RDF_NOLERP)
		gun.renderfx |= RF2_8;

	// Kingpin: the view weapon is a multi-part MDX assembly (gun, hands,
	// clip, ...) â€” retail CL_AddViewWeapon @ 0x406A80 adds one entity per
	// model_parts record in the playerstate, all sharing the gunframe
	for (i = 0; i < MAX_MODEL_PARTS; i++)
	{
		model_part_t	*part = &ps->model_parts[i];

		if (!part->modelindex)
			continue;

		if (gun_model)
			gun.model = gun_model;	// development tool
		else
		{
			gun.model = cl.model_draw[part->modelindex];
			if (!gun.model && part->modelindex >= 0 && part->modelindex < MAX_MODELS
				&& cl.configstrings[CS_MODELS+part->modelindex][0])
			{
				// lazily register from the configstring (retail sub_405540)
				gun.model = re.RegisterModel (cl.configstrings[CS_MODELS+part->modelindex]);
				cl.model_draw[part->modelindex] = gun.model;
				CL_RegisterActorSkinsForModel (part->modelindex);
			}
		}
		if (!gun.model)
			continue;

		gun.invisible_objects = part->invisible_objects;
		memcpy (gun.object_skins, part->skinnum, sizeof(gun.object_skins));
		gun.is_part = 1;
		V_AddEntity (&gun);
	}
}


/*
===============
CL_CalcViewValues

Sets cl.refdef view values
===============
*/
/*
===============
CL_ChaseCam

KP-PORT: retail CL_CalcViewValues 0x406C70, the third-person camera the
game turns on with "togglecam" (PMF_CHASECAM). The camera sits cam_dist
units behind the eye, cam_zofs-12 units up, springs towards that spot at
cam_speed per second (snapping when more than a second has passed), stops
8 units off walls (8x8x8 box trace that ignores entities) and looks at a
point 64 units ahead of and 12 units below the eye.
For the grounded vehicles (pm_type 3/4) the camera works off the vehicle's
angles (CL_VehicleCamera) instead of the view, and for the bike it sits 8
units higher.
===============
*/
static void CL_ChaseCam (void)
{
	static vec3_t	camofs;
	static int		lasttime = -1;
	static cvar_t	*cam_dist, *cam_speed, *cam_zofs;
	static vec3_t	cmins = {-8, -8, -8}, cmaxs = {8, 8, 8};
	extern int		cl_pmtrace_noents;
	vec3_t			fwd, up, target, delta, dir, end, look;
	float			dist;
	trace_t			tr;
	int				dt;

	if (!cam_dist)
	{
		// PATCH (community patch v1.21p12, 0x0040F083..0x0040F0AA): hidden
		// cvars, no longer archived
		cam_dist = Cvar_Get ("cam_dist", "45", 0);
		cam_speed = Cvar_Get ("cam_speed", "4", 0);
		cam_zofs = Cvar_Get ("cam_zofs", "30", 0);
	}

	dist = cam_dist->value;
	// KP-PORT: retail 0x406F35 -- vehicles steer the camera with their own angles
	if (cl.frame.playerstate.pmove.pm_type == PM_HOVERCAR_GROUND
		|| cl.frame.playerstate.pmove.pm_type == PM_BIKE)
		AngleVectors (kp_self_angles, fwd, NULL, up);
	else
	{
		VectorCopy (cl.v_forward, fwd);
		VectorCopy (cl.v_up, up);
	}

	dt = -1;
	if (lasttime == -1)
		lasttime = cl.time;
	else
		dt = cl.time - lasttime;

	if (dt >= 0 && dt <= 1000)
	{
		VectorScale (fwd, -fabs (dist), target);
		VectorSubtract (target, camofs, delta);
		VectorMA (camofs, dt * 0.001f * cam_speed->value, delta, camofs);
		VectorNormalize2 (camofs, dir);
	}
	else
	{
		VectorScale (fwd, -dist, camofs);
		VectorScale (fwd, -1, dir);
	}

	// KP-PORT: retail 0x407020 -- the bike camera sits 8 units higher
	if (cl.frame.playerstate.pmove.pm_type == PM_BIKE)
		cl.refdef.vieworg[2] += 8.0f;

	VectorMA (cl.refdef.vieworg, dist, dir, end);
	end[2] += cam_zofs->value - 12;
	cl_pmtrace_noents = 1;
	tr = CL_PMTrace (cl.refdef.vieworg, cmins, cmaxs, end);
	cl_pmtrace_noents = 0;

	VectorMA (cl.refdef.vieworg, 64, fwd, look);
	VectorMA (look, -12, up, look);
	VectorSubtract (look, tr.endpos, dir);
	VectorNormalize (dir);
	vectoangles (dir, cl.refdef.viewangles);
	VectorCopy (tr.endpos, cl.refdef.vieworg);
	lasttime = cl.time;
}

extern cvar_t	*cl_predict_fix;	// cl_pred.c

void CL_CalcViewValues (void)
{
	int			i;
	float		lerp, backlerp;
	centity_t	*ent;
	frame_t		*oldframe;
	player_state_t	*ps, *ops;

	// find the previous frame to interpolate from
	ps = &cl.frame.playerstate;
	i = (cl.frame.serverframe - 1) & UPDATE_MASK;
	oldframe = &cl.frames[i];
	if (oldframe->serverframe != cl.frame.serverframe-1 || !oldframe->valid)
		oldframe = &cl.frame;		// previous frame was dropped or involid
	ops = &oldframe->playerstate;

	// see if the player entity was teleported this frame
	if ( fabs(ops->pmove.origin[0] - ps->pmove.origin[0]) > 256*8
		|| abs(ops->pmove.origin[1] - ps->pmove.origin[1]) > 256*8
		|| abs(ops->pmove.origin[2] - ps->pmove.origin[2]) > 256*8
		|| ps->stats[STAT_SWITCH_CAMERA] )	// KP-PORT: retail's 4th condition is word 0x134FC9E = playerstate+0xB6 = stats[31] (STAT_SWITCH_CAMERA, a cut scene camera cut), not RDF_NOLERP; RDF_NOLERP only affects the gun (CL_AddViewWeapon)
	{
		ops = ps;		// don't interpolate
		kp_view_snap = true;	// PATCH (P:sub_11016A5F): the 10 Hz trackers snap too
	}
	else
		kp_view_snap = false;

	ent = &cl_entities[cl.playernum+1];
	lerp = cl.lerpfrac;

	// calculate the origin
	// KP-PORT: retail 0x406C70 also turns prediction off in chase cam
	// KP-PORT (cl_predict_fix): and frozen (cut scenes), where the game
	// moves the view and interpolating it is smoother
	if ((cl_predict->value) && !(cl.frame.playerstate.pmove.pm_flags & (PMF_NO_PREDICTION|PMF_CHASECAM))
		&& !(cl_predict_fix && cl_predict_fix->value && cl.frame.playerstate.pmove.pm_type == PM_FREEZE))
	{	// use predicted values
		unsigned	delta;

		backlerp = 1.0 - lerp;
		for (i=0 ; i<3 ; i++)
		{
			cl.refdef.vieworg[i] = cl.predicted_origin[i] + ops->viewoffset[i] 
				+ cl.lerpfrac * (ps->viewoffset[i] - ops->viewoffset[i])
				- backlerp * cl.prediction_error[i];
		}

		// smooth out stair climbing
		delta = cls.realtime - cl.predicted_step_time;
		if (delta < 100)
			cl.refdef.vieworg[2] -= cl.predicted_step * (100 - delta) * 0.01;
	}
	else
	{	// just use interpolated values
		for (i=0 ; i<3 ; i++)
			cl.refdef.vieworg[i] = ops->pmove.origin[i]*0.125 + ops->viewoffset[i] 
				+ lerp * (ps->pmove.origin[i]*0.125 + ps->viewoffset[i] 
				- (ops->pmove.origin[i]*0.125 + ops->viewoffset[i]) );
	}

	// if not running a demo or on a locked frame, add the local angle movement
	if ( !cl.attractloop && cl.frame.playerstate.pmove.pm_type < PM_DEAD )	// PATCH (P:0x11014E9E): demos use the recorded angles
	{	// use predicted values
		for (i=0 ; i<3 ; i++)
			cl.refdef.viewangles[i] = cl.predicted_angles[i];
	}
	else
	{	// just use interpolated values
		for (i=0 ; i<3 ; i++)
			cl.refdef.viewangles[i] = LerpAngle (ops->viewangles[i], ps->viewangles[i], lerp);
	}

	for (i=0 ; i<3 ; i++)
		if (cl_framemsec < 100)	// PATCH (P:sub_1101686D): 10 Hz kick ramp
			cl.refdef.viewangles[i] += CL_KickRamp (&kp_kick_ramp[i], ps->kick_angles[i]);
		else
		cl.refdef.viewangles[i] += LerpAngle (ops->kick_angles[i], ps->kick_angles[i], lerp);

	// PATCH (community patch v1.21p12, 0x00406EE2 -> P:sub_11015443): "demo
	// angle adjustment" -- with the left button held the mouse turns the
	// view of a playing demo
	{
		extern qboolean	cl_demolook;

		if (cl_demolook && cl.attractloop)
		{
			if (cl.viewangles[PITCH] > 89)
				cl.viewangles[PITCH] = 89;
			if (cl.viewangles[PITCH] < -89)
				cl.viewangles[PITCH] = -89;
			VectorCopy (cl.viewangles, cl.refdef.viewangles);
		}
	}

	AngleVectors (cl.refdef.viewangles, cl.v_forward, cl.v_right, cl.v_up);

	// KP-PORT: retail 0x406C70 -- the local player's flame stream,
	// noted by CL_AddPacketEntities this frame, not while dead
	// PATCH (0x00406F06): the own flames are processed whatever the pm_type
	// (demos, spectating); the junctions die out by themselves
	if (kp_self_onfire && kp_self_flame_cent)
		CL_FlameStreamEffects (kp_self_flame_cent, kp_self_flame_org, NULL, kp_self_flame_rfx2, true);

	if (ps->pmove.pm_flags & PMF_CHASECAM)
		CL_ChaseCam ();
	else if (ps->pmove.pm_type == PM_HOVERCAR_GROUND || ps->pmove.pm_type == PM_BIKE)
	{
		// KP-PORT: retail 0x407246 -- in a grounded vehicle the view takes
		// the vehicle's sprung angles (roll mirrored) and the eye height is
		// applied along the tilted up axis
		cl.refdef.viewangles[PITCH] = ps->kick_angles[PITCH] + kp_self_angles[PITCH];
		cl.refdef.viewangles[YAW] = ps->kick_angles[YAW] + kp_self_angles[YAW];
		cl.refdef.viewangles[ROLL] = ps->kick_angles[ROLL] - kp_self_angles[ROLL];
		AngleVectors (cl.refdef.viewangles, cl.v_forward, cl.v_right, cl.v_up);
		cl.refdef.vieworg[2] -= ps->viewoffset[2];
		VectorMA (cl.refdef.vieworg, ps->viewoffset[2], cl.v_up, cl.refdef.vieworg);
	}

	// interpolate field of view
	cl.refdef.fov_x = ops->fov + lerp * (ps->fov - ops->fov);

	// don't interpolate blend color
	for (i=0 ; i<4 ; i++)
		cl.refdef.blend[i] = ps->blend[i];

	// add the weapon (retail: not in chase cam)
	if (!(ps->pmove.pm_flags & PMF_CHASECAM))
		CL_AddViewWeapon (ps, ops);
}

/*
===============
CL_AddEntities

Emits all entities, particles, and lights to the refresh
===============
*/
void CL_AddEntities (void)
{
	if (cls.state != ca_active)
		return;

	if (cl.time > cl.frame.servertime)
	{
		if (cl_showclamp->value)
			Com_Printf ("high clamp %i\n", cl.time - cl.frame.servertime);
		cl.time = cl.frame.servertime;
		cl.lerpfrac = 1.0;
	}
	else if (cl.time < cl.frame.servertime - cl_framemsec)
	{
		if (cl_showclamp->value)
			Com_Printf ("low clamp %i\n", cl.frame.servertime-cl_framemsec - cl.time);
		cl.time = cl.frame.servertime - cl_framemsec;	// PATCH
		cl.lerpfrac = 0;
	}
	else
		cl.lerpfrac = 1.0 - (cl.frame.servertime - cl.time) / (float)cl_framemsec;	// PATCH (P:0x11016708)

	if (cl_timedemo->value)
		cl.lerpfrac = 1.0;

//	CL_AddPacketEntities (&cl.frame);
//	CL_AddTEnts ();
//	CL_AddParticles ();
//	CL_AddDLights ();
//	CL_AddLightStyles ();

	// KP-PORT: retail CL_AddEntities 0x407330 order -- the view values
	// come last (Kingpin undid Q2 3.20's move to the front), so the entities
	// and effects added this frame see last frame's view origin; the local
	// flame stream is drawn from CL_CalcViewValues itself
	kp_self_onfire = 0;
	CL_AddPacketEntities (&cl.frame);
	CL_AddTEnts ();
	CL_AddParticles ();
	CL_AddDLights ();
	CL_AddLightStyles ();
	CL_CalcViewValues ();
}



/*
===============
CL_GetEntitySoundOrigin

Called to get the sound spatialization origin
===============
*/
void CL_GetEntitySoundOrigin (int ent, vec3_t org)
{
	centity_t	*old;

	if (ent < 0 || ent >= MAX_EDICTS)
		Com_Error (ERR_DROP, "CL_GetEntitySoundOrigin: bad ent");
	old = &cl_entities[ent];

	// PATCH (community patch v1.21p12, P:sub_110119AE): the local player's
	// sounds come from the listener; a bmodel's sounds come from the point of
	// its bounds nearest to the listener (doors/platforms were heard at the
	// map origin or their start position)
	if (ent == cl.playernum+1)
	{
		extern vec3_t listener_origin;

		VectorCopy (listener_origin, org);
		return;
	}

	VectorCopy (old->lerp_origin, org);

	if (old->current.solid == 31)
	{
		extern vec3_t listener_origin;
		cmodel_t	*cm = cl.model_clip[old->current.modelindex];
		int			i;

		if (cm)
		{
			for (i = 0; i < 3; i++)
			{
				float lo = org[i] + cm->mins[i];
				float hi = org[i] + cm->maxs[i];
				float v = listener_origin[i];

				org[i] = v < lo ? lo : (v > hi ? hi : v);
			}
		}
	}
}
