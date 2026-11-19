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
// cl.input.c  -- builds an intended movement command to send to the server

#include "client.h"

cvar_t	*cl_nodelta;

extern	unsigned	sys_frame_time;
unsigned	frame_msec;
unsigned	old_sys_frame_time;

/*
===============================================================================

KEY BUTTONS

Continuous button event tracking is complicated by the fact that two different
input sources (say, mouse button 1 and the control key) can both press the
same button, but the button should only be released when both of the
pressing key have been released.

When a key event issues a button command (+forward, +attack, etc), it appends
its key number as a parameter to the command so it can be matched up with
the release.

state bit 0 is the current state of the key
state bit 1 is edge triggered on the up to down transition
state bit 2 is edge triggered on the down to up transition


Key_Event (int key, qboolean down, unsigned time);

  +mlook src time

===============================================================================
*/


kbutton_t	in_klook;
kbutton_t	in_left, in_right, in_forward, in_back;
kbutton_t	in_lookup, in_lookdown, in_moveleft, in_moveright;
kbutton_t	in_strafe, in_speed, in_use, in_attack;
kbutton_t	in_activate;		// Kingpin: NPC interaction key
kbutton_t	in_up, in_down;

int			in_impulse;


void KeyDown (kbutton_t *b)
{
	int		k;
	char	*c;
	
	c = Cmd_Argv(1);
	if (c[0])
		k = atoi(c);
	else
		k = -1;		// typed manually at the console for continuous down

	if (k == b->down[0] || k == b->down[1])
		return;		// repeating key
	
	if (!b->down[0])
		b->down[0] = k;
	else if (!b->down[1])
		b->down[1] = k;
	else
	{
		Com_Printf ("Three keys down for a button!\n");
		return;
	}
	
	if (b->state & 1)
		return;		// still down

	// save timestamp
	c = Cmd_Argv(2);
	b->downtime = atoi(c);
	if (!b->downtime)
		b->downtime = sys_frame_time - 100;

	b->state |= 1 + 2;	// down + impulse down
}

void KeyUp (kbutton_t *b)
{
	int		k;
	char	*c;
	unsigned	uptime;

	c = Cmd_Argv(1);
	if (c[0])
		k = atoi(c);
	else
	{ // typed manually at the console, assume for unsticking, so clear all
		b->down[0] = b->down[1] = 0;
		b->state = 4;	// impulse up
		return;
	}

	if (b->down[0] == k)
		b->down[0] = 0;
	else if (b->down[1] == k)
		b->down[1] = 0;
	else
		return;		// key up without coresponding down (menu pass through)
	if (b->down[0] || b->down[1])
		return;		// some other key is still holding it down

	if (!(b->state & 1))
		return;		// still up (this should not happen)

	// save timestamp
	c = Cmd_Argv(2);
	uptime = atoi(c);
	if (uptime)
		b->msec += uptime - b->downtime;
	else
		b->msec += 10;

	b->state &= ~1;		// now up
	b->state |= 4; 		// impulse up
}

void IN_KLookDown (void) {KeyDown(&in_klook);}
void IN_KLookUp (void) {KeyUp(&in_klook);}
void IN_UpDown(void) {KeyDown(&in_up);}
void IN_UpUp(void) {KeyUp(&in_up);}
void IN_DownDown(void) {KeyDown(&in_down);}
void IN_DownUp(void) {KeyUp(&in_down);}
void IN_LeftDown(void) {KeyDown(&in_left);}
void IN_LeftUp(void) {KeyUp(&in_left);}
void IN_RightDown(void) {KeyDown(&in_right);}
void IN_RightUp(void) {KeyUp(&in_right);}
void IN_ForwardDown(void) {KeyDown(&in_forward);}
void IN_ForwardUp(void) {KeyUp(&in_forward);}
void IN_BackDown(void) {KeyDown(&in_back);}
void IN_BackUp(void) {KeyUp(&in_back);}
void IN_LookupDown(void) {KeyDown(&in_lookup);}
void IN_LookupUp(void) {KeyUp(&in_lookup);}
void IN_LookdownDown(void) {KeyDown(&in_lookdown);}
void IN_LookdownUp(void) {KeyUp(&in_lookdown);}
void IN_MoveleftDown(void) {KeyDown(&in_moveleft);}
void IN_MoveleftUp(void) {KeyUp(&in_moveleft);}
void IN_MoverightDown(void) {KeyDown(&in_moveright);}
void IN_MoverightUp(void) {KeyUp(&in_moveright);}

void IN_SpeedDown(void) {KeyDown(&in_speed);}
void IN_SpeedUp(void) {KeyUp(&in_speed);}
void IN_StrafeDown(void) {KeyDown(&in_strafe);}
void IN_StrafeUp(void) {KeyUp(&in_strafe);}

void IN_AttackDown(void) {KeyDown(&in_attack);}
void IN_AttackUp(void) {KeyUp(&in_attack);}

void IN_UseDown (void) {KeyDown(&in_use);}
void IN_UseUp (void) {KeyUp(&in_use);}
void IN_ActivateDown (void) {KeyDown(&in_activate);}	// Kingpin
void IN_ActivateUp (void) {KeyUp(&in_activate);}	// Kingpin

void IN_Impulse (void) {in_impulse=atoi(Cmd_Argv(1));}

/*
===============
CL_KeyState

Returns the fraction of the frame that the key was down
===============
*/
float CL_KeyState (kbutton_t *key)
{
	float		val;
	int			msec;

	key->state &= 1;		// clear impulses

	msec = key->msec;
	key->msec = 0;

	if (key->state)
	{	// still down
		msec += sys_frame_time - key->downtime;
		key->downtime = sys_frame_time;
	}

#if 0
	if (msec)
	{
		Com_Printf ("%i ", msec);
	}
#endif

	val = (float)msec / frame_msec;
	if (val < 0)
		val = 0;
	if (val > 1)
		val = 1;

	return val;
}




//==========================================================================

cvar_t	*cl_upspeed;
cvar_t	*cl_forwardspeed;
cvar_t	*cl_sidespeed;

cvar_t	*cl_yawspeed;
cvar_t	*cl_pitchspeed;

cvar_t	*cl_run;

cvar_t	*cl_anglespeedkey;


/*
================
CL_AdjustAngles

Moves the local angle positions
================
*/
// KP-PORT: vehicle input state (retail; only used with g_vehicle_test set)
int			kp_left_down;		// retail 0x1396014, in_left.state & 1
int			kp_right_down;		// retail 0x1395EB4, in_right.state & 1
int			kp_moveleft_down;	// retail 0x1395E34, in_moveleft.state & 1 (vehicle camera)
int			kp_moveright_down;	// retail 0x1395E04, in_moveright.state & 1
usercmd_t	kp_basecmd;			// retail 0x1395F60, keyboard-only cmd from CL_BaseMove

void CL_AdjustAngles (void)
{
	float	speed;
	float	up, down;
	
	if (in_speed.state & 1)
		speed = cls.frametime * cl_anglespeedkey->value;
	else
		speed = cls.frametime;

	// KP-PORT: retail CL_AdjustAngles 0x40B8FA snapshots the turn/strafe keys
	kp_left_down = in_left.state & 1;
	kp_right_down = in_right.state & 1;
	kp_moveleft_down = in_moveleft.state & 1;
	kp_moveright_down = in_moveright.state & 1;

	if (!(in_strafe.state & 1))
	{
		cl.viewangles[YAW] -= speed*cl_yawspeed->value*CL_KeyState (&in_right);
		cl.viewangles[YAW] += speed*cl_yawspeed->value*CL_KeyState (&in_left);

		// KP-PORT: retail 0x40B975 -- on the bike the strafe keys steer
		if (cl.frame.playerstate.pmove.pm_type == PM_BIKE)
		{
			cl.viewangles[YAW] -= (float)(in_moveright.state & 1) * speed * cl_yawspeed->value;
			cl.viewangles[YAW] += (float)(in_moveleft.state & 1) * speed * cl_yawspeed->value;
		}
	}
	if (in_klook.state & 1)
	{
		cl.viewangles[PITCH] -= speed*cl_pitchspeed->value * CL_KeyState (&in_forward);
		cl.viewangles[PITCH] += speed*cl_pitchspeed->value * CL_KeyState (&in_back);
	}
	
	up = CL_KeyState (&in_lookup);
	down = CL_KeyState(&in_lookdown);
	
	cl.viewangles[PITCH] -= speed*cl_pitchspeed->value * up;
	cl.viewangles[PITCH] += speed*cl_pitchspeed->value * down;
}

/*
================
CL_BaseMove

Send the intended movement message to the server
================
*/
void CL_BaseMove (usercmd_t *cmd)
{	
	CL_AdjustAngles ();
	
	memset (cmd, 0, sizeof(*cmd));
	
	VectorCopy (cl.viewangles, cmd->angles);
	if (in_strafe.state & 1)
	{
		cmd->sidemove += cl_sidespeed->value * CL_KeyState (&in_right);
		cmd->sidemove -= cl_sidespeed->value * CL_KeyState (&in_left);
	}

	cmd->sidemove += cl_sidespeed->value * CL_KeyState (&in_moveright);
	cmd->sidemove -= cl_sidespeed->value * CL_KeyState (&in_moveleft);

	cmd->upmove += cl_upspeed->value * CL_KeyState (&in_up);
	cmd->upmove -= cl_upspeed->value * CL_KeyState (&in_down);

	if (! (in_klook.state & 1) )
	{	
		cmd->forwardmove += cl_forwardspeed->value * CL_KeyState (&in_forward);
		cmd->forwardmove -= cl_forwardspeed->value * CL_KeyState (&in_back);
	}	

//
// adjust for speed key / running
//
	// KP-PORT: retail CL_BaseMove 0x40BA80 runs at x2.5 forward/side
	// (160 -> 400) and x2 up; Q2 used x2 for all three
	if ( (in_speed.state & 1) ^ (int)(cl_run->value) )
	{
		cmd->forwardmove = (short)(cmd->forwardmove * 2.5);
		cmd->sidemove = (short)(cmd->sidemove * 2.5);
		cmd->upmove *= 2;
	}	

	// KP-PORT: retail 0x40BC96 keeps the keyboard-only move for the vehicle
	// steering in CL_ClampPitch (before the mouse adds anything)
	kp_basecmd = *cmd;
}

/*
==============
CL_VehicleClampAngles

KP-PORT: the vehicle path of retail CL_ClampPitch 0x40BCC0 (pm_type
PM_HOVERCAR, PM_HOVERCAR_GROUND, PM_BIKE; only reached with g_vehicle_test
set). Grounded vehicles keep the pitch level, the hovercar clamps it to
+-59; then the turn rate (A deg/s yaw, 90 deg/s pitch) and the change of
the turn rate (B deg/s per frame) are limited. The bike's limits grow with
its speed, and it turns more slowly when not steered with the turn keys.
Retail quirks kept: the old angles are never reset, and the first bike
frame computes a NaN that is never used.
==============
*/
static vec3_t	kp_vturn_old = {-999, -999, -999};	// retail 0x44E994
static vec3_t	kp_vturn_delta;						// retail 0x45B370
static vec3_t	kp_vturn_ddelta;					// retail 0x45B37C
static float	kp_vturn_frametime;					// retail 0x45B36C

static void CL_VehicleClampAngles (int pm_type)
{
	float	pitch, A, B, speed = 0, ft, d, lim, r, n;
	int		i;

	pitch = SHORT2ANGLE(cl.frame.playerstate.pmove.delta_angles[PITCH]);
	if (pitch > 180)
		pitch -= 360;

	ft = cls.frametime;

	if (pm_type == PM_BIKE)
	{
		vec3_t	v;

		for (i = 0; i < 3; i++)
			v[i] = cl.frame.playerstate.pmove.velocity[i] * 0.125f;
		speed = VectorLength (v);

		if (speed < 50)
		{
			A = (speed > 10) ? 45.0f : 0.0f;
			B = 6.75f;
		}
		else if (speed > 100)
		{
			A = 90.0f;
			B = 13.5f;
		}
		else
		{
			float t = speed * 0.01f;
			A = t * 90.0f;
			B = t * 13.5f;
		}

		// stiffer while the yaw rate is steady
		r = (float)fabs (kp_vturn_ddelta[YAW] / kp_vturn_frametime);
		if (!(r >= 5.0f))	// NaN passes too, as in retail
			B = (r * 0.2f + 1.0f) * B * 0.5f;

		// turn more slowly when not steering with the turn keys
		d = AngleDiff (cl.viewangles[YAW], kp_vturn_old[YAW]);
		if (kp_basecmd.sidemove == 0
			|| (d < 0 && kp_basecmd.sidemove > 0)
			|| (d > 0 && kp_basecmd.sidemove < 0))
		{
			if (!kp_left_down && !kp_right_down)
			{
				if (speed < 100)
					A = ((100 - speed) * 0.01f * 0.6f + 0.4f) * A;
				else
					A = A * 0.4f;
			}
		}
	}
	else
	{
		A = 180.0f;
		B = 45.0f;
	}

	if (pm_type == PM_HOVERCAR_GROUND || pm_type == PM_BIKE)
	{
		if (cl.viewangles[PITCH] + pitch > 0)
			cl.viewangles[PITCH] = -pitch;
		if (cl.viewangles[PITCH] + pitch < 0)
			cl.viewangles[PITCH] = -pitch;
	}
	else
	{
		if (cl.viewangles[PITCH] + pitch > 59)
			cl.viewangles[PITCH] = 59 - pitch;
		if (cl.viewangles[PITCH] + pitch < -59)
			cl.viewangles[PITCH] = -59 - pitch;
	}

	if (kp_vturn_old[YAW] > -990.0f)
	{
		if (ft > 1.0f / 30.0f)
			B = (1.0f - (1.0f - ft * 30.0f) * 0.5f) * B;

		// yaw turn rate
		d = AngleDiff (cl.viewangles[YAW], kp_vturn_old[YAW]);
		lim = A * ft;
		if (lim < (float)fabs (d))
		{
			n = (d > 0) ? kp_vturn_old[YAW] - lim : lim + kp_vturn_old[YAW];
			cl.viewangles[YAW] = anglemod (n);
			if (cl.viewangles[YAW] > 180)
				cl.viewangles[YAW] -= 360;
		}

		// pitch turn rate, 90 deg/s
		d = AngleDiff (cl.viewangles[PITCH], kp_vturn_old[PITCH]);
		if ((float)fabs (d) > ft * 90.0f)
		{
			n = (d > 0) ? kp_vturn_old[PITCH] - ft * 90.0f : ft * 90.0f + kp_vturn_old[PITCH];
			cl.viewangles[PITCH] = anglemod (n);
			if (cl.viewangles[PITCH] > 180)
				cl.viewangles[PITCH] -= 360;
		}

		// change of the turn rate
		for (i = 0; i < 3; i++)
		{
			if (i == 0 && pm_type == PM_BIKE)
				continue;
			d = AngleDiff (cl.viewangles[i], kp_vturn_old[i]) - kp_vturn_delta[i];
			lim = B * ft;
			if (lim < (float)fabs (d))
			{
				n = kp_vturn_old[i] - kp_vturn_delta[i];
				n = (d > 0) ? n - lim : n + lim;
				cl.viewangles[i] = anglemod (n);
				if (cl.viewangles[i] > 180)
					cl.viewangles[i] -= 360;
			}
		}
	}
	else
		VectorCopy (cl.viewangles, kp_vturn_old);

	for (i = 0; i < 3; i++)
	{
		kp_vturn_ddelta[i] = AngleDiff (cl.viewangles[i], kp_vturn_old[i]) - kp_vturn_delta[i];
		kp_vturn_delta[i] = AngleDiff (cl.viewangles[i], kp_vturn_old[i]);
		kp_vturn_old[i] = cl.viewangles[i];
	}
	kp_vturn_frametime = ft;
}

void CL_ClampPitch (void)
{
	float	delta, total;
	int		pm_type = cl.frame.playerstate.pmove.pm_type;

	// KP-PORT: retail CL_ClampPitch 0x40BCC0 handles vehicles first. The
	// community patch's replacement (below) has no vehicle path; it is kept
	// here so the retail vehicle code stays usable.
	if (pm_type == PM_HOVERCAR || pm_type == PM_HOVERCAR_GROUND || pm_type == PM_BIKE)
	{
		CL_VehicleClampAngles (pm_type);
		return;
	}

	// PATCH (community patch v1.21p12, P:sub_110046D0): fix for "you are
	// sometimes left facing the ceiling/floor after spawning or teleporting"
	// -- wrap the real pitch (view + delta_angles) into -180..180 before
	// clamping it to +-89. Clamping the unwrapped sum could pin the view at
	// +-89 when delta_angles pushed it past 180.
	// PATCH (P:sub_110046D0): not while the demo view is turned by hand
	{
		extern qboolean	cl_demolook;

		if (cl_demolook)
			return;
	}

	delta = SHORT2ANGLE(cl.frame.playerstate.pmove.delta_angles[PITCH]);
	total = cl.viewangles[PITCH] + delta;
	while (total > 180)
		total -= 360;
	while (total < -180)
		total += 360;
	if (total > 89)
		total = 89;
	if (total < -89)
		total = -89;
	cl.viewangles[PITCH] = total - delta;
}

/*
==============
CL_FinishMove
==============
*/
void CL_FinishMove (usercmd_t *cmd)
{
	int		ms;
	int		i;

//
// figure button bits
//	
	if ( in_attack.state & 3 )
		cmd->buttons |= BUTTON_ATTACK;
	in_attack.state &= ~2;
	
	if (in_use.state & 3)
		cmd->buttons |= BUTTON_USE;
	if (in_activate.state & 3)
		cmd->buttons |= BUTTON_ACTIVATE;	// Kingpin
	// KP-PORT: clear the impulse-down bit like attack/use do. Without
	// it a real key press ("+activate <key> <time>", which KeyUp only clears bit 1
	// of) left BUTTON_ACTIVATE set forever, so the server's latched_buttons never
	// saw another rising edge and every later activate was ignored.
	in_activate.state &= ~2;
	in_use.state &= ~2;

	if (anykeydown && cls.key_dest == key_game)
		cmd->buttons |= BUTTON_ANY;

	// send milliseconds of time to apply the move
	ms = cls.frametime * 1000;
	if (ms > 250)
		ms = 100;		// time was unreasonable
	cmd->msec = ms;

	CL_ClampPitch ();
	for (i=0 ; i<3 ; i++)
		cmd->angles[i] = ANGLE2SHORT(cl.viewangles[i]);

	cmd->impulse = in_impulse;
	in_impulse = 0;

// send the ambient light level at the player's current position
	cmd->lightlevel = (byte)cl_lightlevel->value;
}

/*
=================
CL_CreateCmd
=================
*/
usercmd_t CL_CreateCmd (void)
{
	usercmd_t	cmd;

	frame_msec = sys_frame_time - old_sys_frame_time;
	if (frame_msec < 1)
		frame_msec = 1;
	if (frame_msec > 200)
		frame_msec = 200;
	
	// get basic movement from keyboard
	CL_BaseMove (&cmd);

	// allow mice or other external controllers to add to the move
	IN_Move (&cmd);

	CL_FinishMove (&cmd);

	old_sys_frame_time = sys_frame_time;

//cmd.impulse = cls.framecount;

	return cmd;
}


void IN_CenterView (void)
{
	cl.viewangles[PITCH] = -SHORT2ANGLE(cl.frame.playerstate.pmove.delta_angles[PITCH]);
}

/*
============
CL_InitInput
============
*/
void CL_InitInput (void)
{
	Cmd_AddCommand ("centerview",IN_CenterView);

	Cmd_AddCommand ("+moveup",IN_UpDown);
	Cmd_AddCommand ("-moveup",IN_UpUp);
	Cmd_AddCommand ("+movedown",IN_DownDown);
	Cmd_AddCommand ("-movedown",IN_DownUp);
	Cmd_AddCommand ("+left",IN_LeftDown);
	Cmd_AddCommand ("-left",IN_LeftUp);
	Cmd_AddCommand ("+right",IN_RightDown);
	Cmd_AddCommand ("-right",IN_RightUp);
	Cmd_AddCommand ("+forward",IN_ForwardDown);
	Cmd_AddCommand ("-forward",IN_ForwardUp);
	Cmd_AddCommand ("+back",IN_BackDown);
	Cmd_AddCommand ("-back",IN_BackUp);
	Cmd_AddCommand ("+lookup", IN_LookupDown);
	Cmd_AddCommand ("-lookup", IN_LookupUp);
	Cmd_AddCommand ("+lookdown", IN_LookdownDown);
	Cmd_AddCommand ("-lookdown", IN_LookdownUp);
	Cmd_AddCommand ("+strafe", IN_StrafeDown);
	Cmd_AddCommand ("-strafe", IN_StrafeUp);
	Cmd_AddCommand ("+moveleft", IN_MoveleftDown);
	Cmd_AddCommand ("-moveleft", IN_MoveleftUp);
	Cmd_AddCommand ("+moveright", IN_MoverightDown);
	Cmd_AddCommand ("-moveright", IN_MoverightUp);
	Cmd_AddCommand ("+speed", IN_SpeedDown);
	Cmd_AddCommand ("-speed", IN_SpeedUp);
	Cmd_AddCommand ("+attack", IN_AttackDown);
	Cmd_AddCommand ("-attack", IN_AttackUp);
	Cmd_AddCommand ("+use", IN_UseDown);
	// KP-PORT: retail registers no local +activate/-activate: they are
	// forwarded to the server (CL_InitLocal), where SV_ExecuteUserCommand
	// presses in_activate on a listen server and the game runs
	// Cmd_Activate_f. in_activate still feeds BUTTON_ACTIVATE below.
	Cmd_AddCommand ("-use", IN_UseUp);
	Cmd_AddCommand ("impulse", IN_Impulse);
	Cmd_AddCommand ("+klook", IN_KLookDown);
	Cmd_AddCommand ("-klook", IN_KLookUp);

	cl_nodelta = Cvar_Get ("cl_nodelta", "0", 0);
}



/*
=================
CL_SendCmd
=================
*/
/*
=================
CL_PacketDue

PATCH (community patch v1.21p12, CL_SendCmd 0x0040C6A2 -> P:sub_1101572D):
the packet scheduler of the asynchronous frame. In game, usercmds are
merged (buttons or-ed, moves msec-weighted, msec summed up to 250, latest
angles) until a packet is due: at the cl_maxfps rate (at least the server
rate), on a new server packet, or at once when attack is pressed ("instant
shots"). Standing still sends about 20 packets a second (unless
net_noidle); an unchanged spectator view sends one per server frame.
Returns false when nothing is to be sent now.
=================
*/
static qboolean CL_PacketDue (void)
{
	extern int		cl_nextpacket;
	extern cvar_t	*net_noidle;
	extern cvar_t	*cl_maxfps;
	static int		lastpacketframe;
	usercmd_t	*cur, *prev;
	int			minint, maxint, ms;
	qboolean	send;
	centity_t	*self;

	if (cls.state != ca_active)
	{
		cl_nextpacket = 0;
		return true;
	}

	cur = &cl.cmds[cls.netchan.outgoing_sequence & (CMD_BACKUP-1)];
	prev = &cl.cmds[(cls.netchan.outgoing_sequence - 1) & (CMD_BACKUP-1)];

	minint = (int)ceil (1000 / cl_maxfps->value);
	if (minint > 1000 / cl_serverfps)
		minint = 1000 / cl_serverfps;	// at least the server's frame rate
	maxint = minint;
	ms = cur->msec;
	self = &cl_entities[cl.playernum + 1];

	if (!cur->forwardmove && !cur->sidemove && !cur->upmove
		&& !cl.frame.playerstate.pmove.velocity[0] && !cl.frame.playerstate.pmove.velocity[1]
		&& !Netchan_NeedReliable (&cls.netchan))
	{
		qboolean	sameangles = cur->angles[0] == prev->angles[0]
			&& cur->angles[1] == prev->angles[1] && cur->angles[2] == prev->angles[2];

		if (self->serverframe == cl.frame.serverframe)
		{
			if (minint < 51 && !(cur->buttons & BUTTON_ATTACK) && !net_noidle->value
				&& sameangles && VectorCompare (self->current.origin, self->prev.origin))
				maxint = 51;	// idle
		}
		else
		{
			maxint = 999;		// not in the frame (spectating)
			if (sameangles)
				minint = 100 - cl_framemsec / 2;
		}
	}

	if (cl_nextpacket)
	{
		ms += prev->msec;
		if (maxint > cl_nextpacket + prev->msec)
			maxint = cl_nextpacket + prev->msec;
	}

	send = ms >= maxint
		|| (lastpacketframe != cls.netchan.incoming_sequence && ms >= minint)
		|| (cur->buttons & BUTTON_ATTACK & ~prev->buttons);

	if (cl_nextpacket)
	{
		// merge the new command into the pending one
		prev->buttons |= cur->buttons;
		if (cur->msec)
		{
			int	a = prev->msec, b = cur->msec;

			prev->forwardmove = (b * cur->forwardmove + a * prev->forwardmove) / (a + b);
			prev->sidemove = (b * cur->sidemove + a * prev->sidemove) / (a + b);
			prev->upmove = (b * cur->upmove + a * prev->upmove) / (a + b);
			prev->msec = (a + b > 250) ? 250 : a + b;
			cur->msec = 0;
		}
		prev->angles[0] = cur->angles[0];
		prev->angles[1] = cur->angles[1];
		prev->angles[2] = cur->angles[2];
		if (cur->impulse)
			prev->impulse = cur->impulse;
		prev->lightlevel = cur->lightlevel;
		cls.netchan.outgoing_sequence--;
	}

	if (send && ms)
	{
		lastpacketframe = cls.netchan.incoming_sequence;
		cl_nextpacket = 0;
		return true;
	}

	if (maxint == 999)
		lastpacketframe = cls.netchan.incoming_sequence;
	cls.netchan.outgoing_sequence++;	// hold a slot; merged next time
	if (send)
		cl_nextpacket = 1;
	else if (maxint <= minint)
		cl_nextpacket = maxint - ms;
	else
		cl_nextpacket = 9999;
	return false;
}

void CL_SendCmd (void)
{
	sizebuf_t	buf;
	byte		data[128];
	int			i;
	usercmd_t	*cmd, *oldcmd;
	usercmd_t	nullcmd;
	int			checksumIndex;

	// build a command even if not connected

	// KP-PORT: buf is only passed with length 0 on the connected path
	// below; clear it as Yamagi does so no stack garbage is handed out
	memset (&buf, 0, sizeof(buf));

	// save this command off for prediction
	i = cls.netchan.outgoing_sequence & (CMD_BACKUP-1);
	cmd = &cl.cmds[i];
	cl.cmd_time[i] = cls.realtime;	// for netgraph ping calculation

	*cmd = CL_CreateCmd ();

	cl.cmd = *cmd;

	if (!CL_PacketDue ())
		return;		// PATCH (community patch v1.21p12): not due yet

	if (cls.state == ca_disconnected || cls.state == ca_connecting)
		return;

	if ( cls.state == ca_connected)
	{
		// KP-PORT: retail CL_SendCmd 0x40C630 -- during a chunked
		// download each tick asks for the next chunk with an unreliable
		// "nextdl2 <n>" (this packet also carries any reliable data)
		// PATCH (community patch v1.21p12, 0x0040C710 -> P:sub_1100DDE8):
		// batches of chunk requests at an adaptive rate
		{
			extern qboolean KP_ChunkDownloadActive (void);
			extern int KP_ChunkRequests (byte *buf, int bufsize);

			if (KP_ChunkDownloadActive ())
			{
				int		len = KP_ChunkRequests (data, sizeof(data));

				if (len)
				{
					Netchan_Transmit (&cls.netchan, len, data);
					return;
				}
			}
		}
		if (cls.netchan.message.cursize	|| curtime - cls.netchan.last_sent > 1000 )
			Netchan_Transmit (&cls.netchan, 0, buf.data);	
		return;
	}

	// send a userinfo update if needed
	if (userinfo_modified)
	{
		CL_FixUpGender();
		userinfo_modified = false;
		MSG_WriteByte (&cls.netchan.message, clc_userinfo);
		MSG_WriteString (&cls.netchan.message, Cvar_Userinfo() );
	}

	SZ_Init (&buf, data, sizeof(data));

	if (cmd->buttons && cl.cinematictime > 0 && !cl.attractloop 
		&& cls.realtime - cl.cinematictime > 1000)
	{	// skip the rest of the cinematic
		SCR_FinishCinematic ();
	}

	// begin a client move command
	MSG_WriteByte (&buf, clc_move);

	// save the position for a checksum byte
	checksumIndex = buf.cursize;
	MSG_WriteByte (&buf, 0);

	// let the server know what the last frame we
	// got was, so the next message can be delta compressed
	if (cl_nodelta->value || !cl.frame.valid || cls.demowaiting)
		MSG_WriteLong (&buf, -1);	// no compression
	else
		MSG_WriteLong (&buf, cl.frame.serverframe);

	// send this and the previous cmds in the message, so
	// if the last packet was dropped, it can be recovered
	i = (cls.netchan.outgoing_sequence-2) & (CMD_BACKUP-1);
	cmd = &cl.cmds[i];
	memset (&nullcmd, 0, sizeof(nullcmd));
	MSG_WriteDeltaUsercmd (&buf, &nullcmd, cmd);
	oldcmd = cmd;

	i = (cls.netchan.outgoing_sequence-1) & (CMD_BACKUP-1);
	cmd = &cl.cmds[i];
	MSG_WriteDeltaUsercmd (&buf, oldcmd, cmd);
	oldcmd = cmd;

	i = (cls.netchan.outgoing_sequence) & (CMD_BACKUP-1);
	cmd = &cl.cmds[i];
	MSG_WriteDeltaUsercmd (&buf, oldcmd, cmd);

	// calculate a checksum over the move commands
	buf.data[checksumIndex] = COM_BlockSequenceCRCByte(
		buf.data + checksumIndex + 1, buf.cursize - checksumIndex - 1,
		cls.netchan.outgoing_sequence, cls.challenge); // retail passes the connect-time challenge too

	//
	// deliver the message
	//
	Netchan_Transmit (&cls.netchan, buf.cursize, buf.data);	
}


