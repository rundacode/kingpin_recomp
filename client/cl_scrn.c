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
// cl_scrn.c -- master for refresh, status bar, console, chat, notify, etc

/*

  full screen console
  put up loading plaque
  blanked background with loading plaque
  blanked background with menu
  cinematics
  full screen image for quit and victory

  end of unit intermissions

  */

#include "client.h"

float		scr_con_current;	// aproaches scr_conlines at scr_conspeed
float		scr_conlines;		// 0.0 to 1.0 lines of console to display

qboolean	scr_initialized;		// ready to draw

qboolean	stopRender;				// Kingpin: game dll freezes rendering (gi.StopRender)

int			scr_draw_loading;

vrect_t		scr_vrect;		// position of render window on screen


cvar_t		*scr_viewsize;
cvar_t		*scr_conspeed;
cvar_t		*scr_centertime;
cvar_t		*scr_showturtle;
cvar_t		*scr_showpause;
cvar_t		*scr_printspeed;

cvar_t		*scr_netgraph;
cvar_t		*scr_timegraph;
cvar_t		*scr_debuggraph;
cvar_t		*scr_graphheight;
cvar_t		*scr_graphscale;
cvar_t		*scr_graphshift;
cvar_t		*scr_drawall;
cvar_t		*scr_hud;			// Kingpin: HUD mode cvar (retail SCR_Init)

/*
===============================================================================

PATCH (community patch v1.21p12, "HUD enlarging" and "consistent HUD layout",
P:sub_1100A86F / P:sub_1100FB0B / P:sub_1100FBA2): the HUD and the scoreboards
are drawn in a smaller virtual screen stretched over the real one. hudsize
(default 5, 0..10) sets the HUD scale on screens taller than 600 lines:
virtual height = h - (h-600)*hudsize/10. Scoreboards (other layouts, centre
prints) scale only on screens wider than 1280, to at most 1280 columns; that
scale also goes to the "scale" userinfo cvar.

===============================================================================
*/
static float	scr_hudscale, scr_boardscale;
static int		scr_real_w, scr_real_h, scr_in_virtual;

static void SCR_UpdateHudScales (void)
{
	static cvar_t	*hudsize, *scale;
	float	hs;
	int		w = viddef.width, h = viddef.height;

	if (scr_in_virtual)
		return;
	if (!hudsize)
	{
		hudsize = Cvar_Get ("hudsize", "5", CVAR_ARCHIVE);
		scale = Cvar_Get ("scale", "0", CVAR_USERINFO | CVAR_NOSET);
	}
	hs = hudsize->value;
	if (hs < 0)
		hs = 0;
	if (hs > 10)
		hs = 10;

	scr_hudscale = scr_boardscale = 0;
	if (h > 600 && hs > 0)
	{
		int	vh = (int)(h - (h - 600) * hs * 0.1f);

		scr_hudscale = (float)vh / h;
		if (w > 1280)
		{
			scr_boardscale = 1280.0f / w;
			if (scr_boardscale < scr_hudscale)
				scr_boardscale = scr_hudscale;
		}
	}
	if (scale->value != scr_boardscale)
		Cvar_ForceSet ("scale", va ("%.3f", scr_boardscale));
}

void SCR_BeginVirtual (float s)
{
	if (s <= 0 || scr_in_virtual)
		return;
	scr_real_w = viddef.width;
	scr_real_h = viddef.height;
	viddef.width = (int)(scr_real_w * s);
	viddef.height = (int)(scr_real_h * s);
	re.SetOrtho2D (viddef.width, viddef.height);
	scr_in_virtual = 1;
}

void SCR_EndVirtual (void)
{
	if (!scr_in_virtual)
		return;
	viddef.width = scr_real_w;
	viddef.height = scr_real_h;
	re.SetOrtho2D (viddef.width, viddef.height);
	scr_in_virtual = 0;
}

/*
PATCH (P:sub_1100FC2E): a 3D view inside the HUD -- the viewport is given in
the virtual screen, so it is mapped to real pixels, and the virtual 2D
projection is set again afterwards (RenderFrame ends in the real 2D setup)
*/
void SCR_RenderFrameHud (refdef_t *rd)
{
	if (scr_in_virtual)
	{
		float	sx = (float)scr_real_w / viddef.width, sy = (float)scr_real_h / viddef.height;

		rd->x = (int)(rd->x * sx);
		rd->y = (int)(rd->y * sy);
		rd->width = (int)(rd->width * sx);
		rd->height = (int)(rd->height * sy);
	}
	re.RenderFrame (rd);
	if (scr_in_virtual)
		re.SetOrtho2D (viddef.width, viddef.height);
}

void SCR_BeginHudScale (void)
{
	SCR_BeginVirtual (scr_boardscale);	// centre prints: the scoreboard scale
}

void SCR_EndHudScale (void)
{
	SCR_EndVirtual ();
}

typedef struct
{
	int		x1, y1, x2, y2;
} dirty_t;

dirty_t		scr_dirty, scr_old_dirty[2];

char		crosshair_pic[MAX_QPATH];
int			crosshair_width, crosshair_height;

void SCR_TimeRefresh_f (void);
void SCR_Loading_f (void);


/*
===============================================================================

BAR GRAPHS

===============================================================================
*/

/*
==============
CL_AddNetgraph

A new packet was just parsed
==============
*/
void CL_AddNetgraph (void)
{
	int		i;
	int		in;
	int		ping;

	// if using the debuggraph for something else, don't
	// add the net lines
	if (scr_debuggraph->value || scr_timegraph->value)
		return;

	// PATCH (community patch v1.21p12, 0x00412BF5/0x00412C1C/P:sub_1100CE88):
	// dropped/suppressed bars are always full height whatever graphscale is,
	// and the ping is ms/15 with no clamp ("netgraph ping range" 450 ms by
	// default; graphscale 0.5 gives the old 900)
	for (i=0 ; i<cls.netchan.dropped ; i++)
		SCR_DebugGraph (1000, 0x40);

	for (i=0 ; i<cl.surpressCount ; i++)
		SCR_DebugGraph (1000, 0xdf);

	// see what the latency was on this packet
	in = cls.netchan.incoming_acknowledged & (CMD_BACKUP-1);
	ping = cls.realtime - cl.cmd_time[in];
	ping /= 15;
	if (Com_ServerState () == 4)	// playing a demo through the server
		ping = 0;
	else if (!Com_ServerState ())
	{
		// PATCH (P:sub_1100CE88): on a remote server with idle-packet
		// reduction (net_noidle 0), a usercmd without movement says nothing
		// about the ping
		extern cvar_t	*net_noidle;
		usercmd_t		*cmd = &cl.cmds[in];

		if (!net_noidle->value && !cmd->forwardmove && !cmd->sidemove && !cmd->upmove)
			ping = 0;
	}
	SCR_DebugGraph (ping, 0xd0);
}


typedef struct
{
	float	value;
	int		color;
} graphsamp_t;

static	int			current;
static	graphsamp_t	values[4096];	// PATCH: "wider graphs", up to 4096 px (retail 1024)

/*
==============
SCR_DebugGraph
==============
*/
void SCR_DebugGraph (float value, int color)
{
	values[current&4095].value = value;
	values[current&4095].color = color;
	current++;
}

/*
==============
SCR_DrawDebugGraph
==============
*/
void SCR_DrawDebugGraph (void)
{
	int		a, x, y, w, i, h;
	float	v;
	int		color;

	// PATCH (community patch v1.21p12, P:sub_1100D0EA): semi-transparent
	// background (graphalpha, default 0.5) across the whole screen bottom,
	// and samples clamped to graphheight instead of wrapped modulo it (the
	// "graphheight does not work properly" fix)
	static cvar_t	*graphalpha;

	if (!graphalpha)
		graphalpha = Cvar_Get ("graphalpha", "0.5", 0);

	w = viddef.width;
	if (w > 4096)
		w = 4096;
	x = 0;
	y = viddef.height;
	if (graphalpha->value > 0)
		re.DrawFillAlpha (x, y - (int)scr_graphheight->value, w, (int)scr_graphheight->value, 0, 0, 0, graphalpha->value);

	for (a=0 ; a<w ; a++)
	{
		i = (current-1-a+4096) & 4095;
		v = values[i].value;
		color = values[i].color;
		v = v*scr_graphscale->value + scr_graphshift->value;

		if (v < 0)
			h = 0;
		else if (v > scr_graphheight->value)
			h = (int)scr_graphheight->value;
		else
			h = (int)v;
		if (h)
			re.DrawFill (x+w-1-a, y - h, 1,	h, color);
	}
}

/*
===============================================================================

CENTER PRINTING

===============================================================================
*/

char		scr_centerstring[1024];
float		scr_centertime_start;	// for slow victory printing
float		scr_centertime_off;
int			scr_center_lines;
int			scr_erase_center;

/*
==============
SCR_CenterPrint

Called for important messages that should stay in the center of the screen
for a few moments
==============
*/
void SCR_CenterPrint (char *str)
{
	char	*s;
	char	line[64];
	int		i, j, l;

	Q_strncpyz (scr_centerstring, str, sizeof(scr_centerstring));
	scr_centertime_off = scr_centertime->value;
	scr_centertime_start = cl.time;

	// count the number of lines for centering
	scr_center_lines = 1;
	s = str;
	while (*s)
	{
		if (*s == '\n')
			scr_center_lines++;
		s++;
	}

	// PATCH (community patch v1.21p12, 0x00412E1C): "centred text is not
	// logged" -- no console copy, and the notify lines are left alone
}


void SCR_DrawCenterString (void)
{
	char	*start;
	int		l;
	int		x, y;
	static const float	grey[3] = { 0.9f, 0.9f, 0.9f };

	scr_erase_center = 0;
	start = scr_centerstring;

	// PATCH (community patch v1.21p12, P:sub_1100FCC5): hi-res font, 10 px
	// advance, 18 px lines, from height/3 up by the number of lines, in the
	// HUD's virtual screen
	SCR_BeginHudScale ();
	y = viddef.height / 3 - 18 * scr_center_lines;
	if (y < 0)
		y = 0;

	do	
	{
	// scan the width of the line
		for (l=0 ; l<40 ; l++)
			if (start[l] == '\n' || !start[l])
				break;
		x = (viddef.width - l*10)/2;
		Con_DrawHiText (x, y, start, l, 10, 1.0f, grey, 1.0f, false);
		y += 18;

		while (*start && *start != '\n')
			start++;

		if (!*start)
			break;
		start++;		// skip the \n
	} while (1);
	SCR_EndHudScale ();
	SCR_AddDirtyPoint (0, 0);
	SCR_AddDirtyPoint (viddef.width-1, viddef.height-1);
}

void SCR_CheckDrawCenterString (void)
{
	scr_centertime_off -= cls.frametime;
	
	if (scr_centertime_off <= 0)
		return;

	SCR_DrawCenterString ();
}

//=============================================================================

/*
=================
SCR_CalcVrect

Sets scr_vrect, the coordinates of the rendered window
=================
*/
static void SCR_CalcVrect (void)
{
	int		size;

	// bound viewsize
	if (scr_viewsize->value < 40)
		Cvar_Set ("viewsize","40");
	if (scr_viewsize->value > 100)
		Cvar_Set ("viewsize","100");

	size = scr_viewsize->value;

	// PATCH (community patch v1.21p12, 0x004178E7/0x004178F8): no rounding
	// to 8/2 pixels, so there are no black borders at odd resolutions
	scr_vrect.width = viddef.width*size/100;

	scr_vrect.height = viddef.height*size/100;

	scr_vrect.x = (viddef.width - scr_vrect.width)/2;
	scr_vrect.y = (viddef.height - scr_vrect.height)/2;
}


/*
=================
SCR_SizeUp_f

Keybinding command
=================
*/
void SCR_SizeUp_f (void)
{
	Cvar_SetValue ("viewsize",scr_viewsize->value+10);
}


/*
=================
SCR_SizeDown_f

Keybinding command
=================
*/
void SCR_SizeDown_f (void)
{
	Cvar_SetValue ("viewsize",scr_viewsize->value-10);
}

/*
=================
SCR_Sky_f

Set a specific sky and rotation speed
=================
*/
void SCR_Sky_f (void)
{
	float	rotate;
	vec3_t	axis;

	if (Cmd_Argc() < 2)
	{
		Com_Printf ("Usage: sky <basename> <rotate> <axis x y z>\n");
		return;
	}
	if (Cmd_Argc() > 2)
		rotate = atof(Cmd_Argv(2));
	else
		rotate = 0;
	if (Cmd_Argc() == 6)
	{
		axis[0] = atof(Cmd_Argv(3));
		axis[1] = atof(Cmd_Argv(4));
		axis[2] = atof(Cmd_Argv(5));
	}
	else
	{
		axis[0] = 0;
		axis[1] = 0;
		axis[2] = 1;
	}

	re.SetSky (Cmd_Argv(1), rotate, axis);
}

//============================================================================

/*
==================
SCR_Init
==================
*/
void SCR_Init (void)
{
	scr_viewsize = Cvar_Get ("viewsize", "100", CVAR_ARCHIVE);
	scr_conspeed = Cvar_Get ("scr_conspeed", "3", 0);
	scr_showturtle = Cvar_Get ("scr_showturtle", "0", 0);
	scr_showpause = Cvar_Get ("scr_showpause", "1", 0);
	scr_centertime = Cvar_Get ("scr_centertime", "2.5", 0);
	scr_printspeed = Cvar_Get ("scr_printspeed", "8", 0);
	scr_netgraph = Cvar_Get ("netgraph", "0", 0);
	scr_timegraph = Cvar_Get ("timegraph", "0", 0);
	scr_debuggraph = Cvar_Get ("debuggraph", "0", 0);
	scr_graphheight = Cvar_Get ("graphheight", "32", 0);
	scr_graphscale = Cvar_Get ("graphscale", "1", 0);
	scr_graphshift = Cvar_Get ("graphshift", "0", 0);
	scr_drawall = Cvar_Get ("scr_drawall", "0", 0);
	scr_hud = Cvar_Get ("scr_hud", "2", 0);		// Kingpin: retail SCR_Init default 2

//
// register our commands
//
	Cmd_AddCommand ("timerefresh",SCR_TimeRefresh_f);
	Cmd_AddCommand ("loading",SCR_Loading_f);
	Cmd_AddCommand ("sizeup",SCR_SizeUp_f);
	Cmd_AddCommand ("sizedown",SCR_SizeDown_f);
	Cmd_AddCommand ("sky",SCR_Sky_f);

	scr_initialized = true;
}


/*
==============
SCR_DrawNet
==============
*/
void SCR_DrawNet (void)
{
	if (cls.netchan.outgoing_sequence - cls.netchan.incoming_acknowledged 
		< CMD_BACKUP-1)
		return;

	// KP-PORT: retail SCR_DrawLag 0x413220 draws "/pics/net.tga" (with
	// alpha); a bare "net" finds the pak's 8-bit pics/net.pcx first, which
	// shows as a black box
	re.DrawPic (scr_vrect.x+64, scr_vrect.y, "/pics/net.tga");
}

/*
==============
SCR_DrawPause
==============
*/
/*
==============
SCR_DrawFPS

PATCH (community patch v1.21p12, P:sub_11015531, "FPS display"): with showfps,
"FPS: n | m" (frames in the last second, longest frame in ms) centred at the
bottom, hi-res font, the colour changing at every space
==============
*/
static void SCR_DrawFPS (void)
{
	static cvar_t	*showfps;
	static int		start, frames, longest, shown_fps, shown_long;
	char	text[64];
	int		cs, i, x, y, ms;
	static const float	c1[3] = { 0.7f, 0.7f, 0.55f }, c2[3] = { 0.9f, 0.9f, 0.7f };
	const float	*clr = c1;

	if (!showfps)
		showfps = Cvar_Get ("showfps", "0", 0);

	frames++;
	ms = (int)(cls.frametime * 1000 + 0.5f);
	if (ms > longest)
		longest = ms;
	if (cls.realtime - start >= 1000 || cls.realtime < start)
	{
		shown_fps = frames;
		shown_long = longest;
		frames = 0;
		longest = 0;
		start = cls.realtime;
	}

	// PATCH (community patch v1.21p12, P:sub_11015531): while a demo plays
	// at another speed: "SPEED: 2x | m:ss | 45%"
	{
		extern float	cl_demospeed;
		extern int		cl_demomsgs;
		extern FILE		*SV_DemoFile (void);
		FILE			*demo = SV_DemoFile ();

		if (demo && cl_demospeed != 1)
		{
			long	pos = ftell (demo), len;
			int		secs = cl_demomsgs * cl_framemsec / 1000;

			fseek (demo, 0, SEEK_END);
			len = ftell (demo);
			fseek (demo, pos, SEEK_SET);
			Com_sprintf (text, sizeof(text), "SPEED: %gx | %d:%02d | %d%%", cl_demospeed,
				secs / 60, secs % 60, len ? (int)(100.0 * pos / len) : 0);
			goto draw;
		}
	}

	if (!showfps->value)
		return;

	Com_sprintf (text, sizeof(text), "FPS: %d | %d", shown_fps, shown_long);
draw:
	cs = viddef.height / 96;
	if (cs < 8)
		cs = 8;
	x = (viddef.width - (int)strlen (text) * cs) / 2;
	y = viddef.height - 19 * cs / 11 - 2;
	for (i = 0; text[i]; i++, x += cs)
	{
		if (text[i] == ' ')
			clr = (clr == c1) ? c2 : c1;
		else
			Con_DrawHiText (x, y, text + i, 1, cs, cs / 11.0f, clr, 1.0f, false);
	}
}

void SCR_DrawPause (void)
{
	int		w, h;

	SCR_DrawFPS ();		// PATCH

	if (!scr_showpause->value)		// turn off for screenshots
		return;

	if (!cl_paused->value)
		return;

	// KP-PORT: retail SCR_DrawPause 0x413260 paths (the pak has no pause.pcx,
	// so this is the same picture as before)
	re.DrawGetPicSize (&w, &h, "/pics/pause.tga");
	re.DrawPic ((viddef.width-w)/2, viddef.height/2 + 8, "/pics/pause.tga");
}

/*
==============
SCR_DrawLoading
==============
*/
void SCR_DrawLoading (void)
{
	int		w, h;
		
	if (!scr_draw_loading)
		return;

	// KP-PORT: retail SCR_DrawLoading 0x4132E0
	scr_draw_loading = false;
	re.DrawStretchPic (0, 0, viddef.width, viddef.height, "/pics/conback.tga");
	re.DrawGetPicSize (&w, &h, "/pics/processing.tga");
	re.DrawPic ((viddef.width-w)/2, (viddef.height-h)/2, "/pics/processing.tga");
}

//=============================================================================

/*
==================
SCR_RunConsole

Scroll it up or down
==================
*/
void SCR_RunConsole (void)
{
// decide on the height of the console
	if (cls.key_dest == key_console)
		scr_conlines = 0.5;		// half screen
	else
		scr_conlines = 0;				// none visible
	
	if (scr_conlines < scr_con_current)
	{
		scr_con_current -= scr_conspeed->value*cls.frametime;
		if (scr_conlines > scr_con_current)
			scr_con_current = scr_conlines;

	}
	else if (scr_conlines > scr_con_current)
	{
		scr_con_current += scr_conspeed->value*cls.frametime;
		if (scr_conlines < scr_con_current)
			scr_con_current = scr_conlines;
	}

}

/*
==================
SCR_DrawConsole
==================
*/
void SCR_DrawConsole (void)
{
	Con_CheckResize ();
	
	if (cls.state == ca_disconnected || cls.state == ca_connecting)
	{	// forced full screen console
		Con_DrawConsole (1.0);
		return;
	}

	if (cls.state != ca_active || !cl.refresh_prepped)
	{	// connected, but can't render
		Con_DrawConsole (0.5);
		re.DrawFill (0, viddef.height/2, viddef.width, viddef.height/2, 0);
		return;
	}

	// PATCH (community patch v1.21p12, P:sub_11011182, "chat while the
	// console is open"): the notify lines and chat always, then the console
	Con_DrawNotify ();
	if (scr_con_current)
		Con_DrawConsole (scr_con_current);
}

//=============================================================================

/*
================
SCR_BeginLoadingPlaque
================
*/
void SCR_BeginLoadingPlaque (void)
{
	S_StopAllSounds ();
	cl.sound_prepped = false;		// don't play ambients
	CDAudio_Stop ();
	if (cls.disable_screen)
		return;
	if (developer->value)
		return;
	if (cls.state == ca_disconnected)
		return;	// if at console, don't bring up the plaque
	if (cls.key_dest == key_console)
		return;
	if (cl.cinematictime > 0)
		scr_draw_loading = 2;	// clear to balack first
	else
		scr_draw_loading = 1;
	SCR_UpdateScreen ();
	cls.disable_screen = Sys_Milliseconds ();
	cls.disable_servercount = cl.servercount;
}

/*
================
SCR_EndLoadingPlaque
================
*/
void SCR_EndLoadingPlaque (void)
{
	cls.disable_screen = 0;
	Con_ClearNotifyKeepChat ();	// PATCH (P:0x110107A8): chat across maps
	stopRender = 0;		// Kingpin: retail SCR_EndLoadingPlaque @ 0x413540
}

/*
================
SCR_Loading_f
================
*/
void SCR_Loading_f (void)
{
	SCR_BeginLoadingPlaque ();
}

/*
================
SCR_TimeRefresh_f
================
*/
int entitycmpfnc( const entity_t *a, const entity_t *b )
{
	/*
	** all other models are sorted by model then skin
	*/
	if ( a->model == b->model )
	{
		return ( ( int ) a->skin - ( int ) b->skin );
	}
	else
	{
		return ( ( int ) a->model - ( int ) b->model );
	}
}

void SCR_TimeRefresh_f (void)
{
	int		i;
	int		start, stop;
	float	time;

	if ( cls.state != ca_active )
		return;

	start = Sys_Milliseconds ();

	if (Cmd_Argc() == 2)
	{	// run without page flipping
		re.BeginFrame( 0 );
		for (i=0 ; i<128 ; i++)
		{
			cl.refdef.viewangles[1] = i/128.0*360.0;
			re.RenderFrame (&cl.refdef);
		}
		re.EndFrame();
	}
	else
	{
		for (i=0 ; i<128 ; i++)
		{
			cl.refdef.viewangles[1] = i/128.0*360.0;

			re.BeginFrame( 0 );
			re.RenderFrame (&cl.refdef);
			re.EndFrame();
		}
	}

	stop = Sys_Milliseconds ();
	time = (stop-start)/1000.0;
	Com_Printf ("%f seconds (%f fps)\n", time, 128/time);
}

/*
=================
SCR_AddDirtyPoint
=================
*/
void SCR_AddDirtyPoint (int x, int y)
{
	if (x < scr_dirty.x1)
		scr_dirty.x1 = x;
	if (x > scr_dirty.x2)
		scr_dirty.x2 = x;
	if (y < scr_dirty.y1)
		scr_dirty.y1 = y;
	if (y > scr_dirty.y2)
		scr_dirty.y2 = y;
}

void SCR_DirtyScreen (void)
{
	SCR_AddDirtyPoint (0, 0);
	SCR_AddDirtyPoint (viddef.width-1, viddef.height-1);
}

/*
==============
SCR_TileClear

Clear any parts of the tiled background that were drawn on last frame
==============
*/
void SCR_TileClear (void)
{
	int		i;
	int		top, bottom, left, right;
	dirty_t	clear;

	if (scr_drawall->value)
		SCR_DirtyScreen ();	// for power vr or broken page flippers...

	if (scr_con_current == 1.0)
		return;		// full screen console
	if (scr_viewsize->value == 100)
		return;		// full screen rendering
	if (cl.cinematictime > 0)
		return;		// full screen cinematic

	// erase rect will be the union of the past three frames
	// so tripple buffering works properly
	clear = scr_dirty;
	for (i=0 ; i<2 ; i++)
	{
		if (scr_old_dirty[i].x1 < clear.x1)
			clear.x1 = scr_old_dirty[i].x1;
		if (scr_old_dirty[i].x2 > clear.x2)
			clear.x2 = scr_old_dirty[i].x2;
		if (scr_old_dirty[i].y1 < clear.y1)
			clear.y1 = scr_old_dirty[i].y1;
		if (scr_old_dirty[i].y2 > clear.y2)
			clear.y2 = scr_old_dirty[i].y2;
	}

	scr_old_dirty[1] = scr_old_dirty[0];
	scr_old_dirty[0] = scr_dirty;

	// PATCH (community patch v1.21p12, 0x004137EE): the next tile clear
	// always covers the whole border (scaled HUD text is not tracked)
	scr_dirty.x1 = -9999;
	scr_dirty.x2 = 9999;
	scr_dirty.y1 = -9999;
	scr_dirty.y2 = 9999;

	// don't bother with anything convered by the console)
	top = scr_con_current*viddef.height;
	if (top >= clear.y1)
		clear.y1 = top;

	if (clear.y2 <= clear.y1)
		return;		// nothing disturbed

	top = scr_vrect.y;
	bottom = top + scr_vrect.height-1;
	left = scr_vrect.x;
	right = left + scr_vrect.width-1;

	if (clear.y1 < top)
	{	// clear above view screen
		i = clear.y2 < top-1 ? clear.y2 : top-1;
		re.DrawTileClear (clear.x1 , clear.y1,
			clear.x2 - clear.x1 + 1, i - clear.y1+1, "/pics/backtile.tga");	// KP-PORT: retail 0x4136F0
		clear.y1 = top;
	}
	if (clear.y2 > bottom)
	{	// clear below view screen
		i = clear.y1 > bottom+1 ? clear.y1 : bottom+1;
		re.DrawTileClear (clear.x1, i,
			clear.x2-clear.x1+1, clear.y2-i+1, "/pics/backtile.tga");	// KP-PORT: retail 0x4136F0
		clear.y2 = bottom;
	}
	if (clear.x1 < left)
	{	// clear left of view screen
		i = clear.x2 < left-1 ? clear.x2 : left-1;
		re.DrawTileClear (clear.x1, clear.y1,
			i-clear.x1+1, clear.y2 - clear.y1 + 1, "/pics/backtile.tga");	// KP-PORT: retail 0x4136F0
		clear.x1 = left;
	}
	if (clear.x2 > right)
	{	// clear left of view screen
		i = clear.x1 > right+1 ? clear.x1 : right+1;
		re.DrawTileClear (i, clear.y1,
			clear.x2-i+1, clear.y2 - clear.y1 + 1, "/pics/backtile.tga");	// KP-PORT: retail 0x4136F0
		clear.x2 = right;
	}

}


//===============================================================


#define STAT_MINUS		10	// num frame for '-' stats digit
// KP-PORT: retail's digit pic table (kingpin.exe @ 0x4504AC), shared
// by SCR_DrawField (0x413AC0) and SCR_TouchPics (0x413D40): four colour sets
// (normal/green/red/dark red) of 0-9 and '-'. The port still had Q2's
// num_*/anum_* names, which don't exist in Kingpin and logged 44 misses
// ("can't find pics/num_0.pcx" ...) on every level load.
#define KP_HUDNUMS(p)	{"/pics/" p "0.tga", "/pics/" p "1.tga", "/pics/" p "2.tga", "/pics/" p "3.tga", \
	"/pics/" p "4.tga", "/pics/" p "5.tga", "/pics/" p "6.tga", "/pics/" p "7.tga", \
	"/pics/" p "8.tga", "/pics/" p "9.tga", "/pics/" p "-.tga"}
char		*sb_nums[4][11] = 
{
	KP_HUDNUMS("hud_"),
	KP_HUDNUMS("ghud_"),
	KP_HUDNUMS("rhud_"),
	KP_HUDNUMS("rrhud_")
};

#define	ICON_WIDTH	24
#define	ICON_HEIGHT	24
#define	CHAR_WIDTH	16
#define	ICON_SPACE	8



/*
================
SizeHUDString

Allow embedded \n in the string
================
*/
void SizeHUDString (char *string, int *w, int *h)
{
	int		lines, width, current;

	lines = 1;
	width = 0;

	current = 0;
	while (*string)
	{
		if (*string == '\n')
		{
			lines++;
			current = 0;
		}
		else
		{
			current++;
			if (current > width)
				width = current;
		}
		string++;
	}

	*w = width * 8;
	*h = lines * 8;
}

void DrawHUDString (char *string, int x, int y, int centerwidth, int xor)
{
	int		margin;
	char	line[1024];
	int		width;
	int		i;

	margin = x;

	while (*string)
	{
		// scan out one line of text from the string
		width = 0;
		while (*string && *string != '\n')
			line[width++] = *string++;
		line[width] = 0;

		if (centerwidth)
			x = margin + (centerwidth - width*8)/2;
		else
			x = margin;
		for (i=0 ; i<width ; i++)
		{
			re.DrawChar (x, y, line[i]^xor);
			x += 8;
		}
		if (*string)
		{
			string++;	// skip the \n
			x = margin;
			y += 8;
		}
	}
}


/*
==============
SCR_DrawField
==============
*/
void SCR_DrawField (int x, int y, int color, int width, int value)
{
	char	num[16], *ptr;
	int		l;
	int		frame;

	if (width < 1)
		return;

	// draw number string
	if (width > 5)
		width = 5;

	SCR_AddDirtyPoint (x, y);
	SCR_AddDirtyPoint (x+width*CHAR_WIDTH+2, y+23);

	Com_sprintf (num, sizeof(num), "%i", value);
	l = strlen(num);
	if (l > width)
		l = width;
	x += 2 + CHAR_WIDTH*(width - l);

	ptr = num;
	while (*ptr && l)
	{
		if (*ptr == '-')
			frame = STAT_MINUS;
		else
			frame = *ptr -'0';

		re.DrawPic (x,y,sb_nums[color&3][frame]);
		x += CHAR_WIDTH;
		ptr++;
		l--;
	}
}


/*
===============
SCR_TouchPics

Allows rendering code to cache all needed sbar graphics
===============
*/
void SCR_TouchPics (void)
{
	int		i, j;

	for (i=0 ; i<4 ; i++)
		for (j=0 ; j<11 ; j++)
			re.RegisterPic (sb_nums[i][j]);

	if (crosshair->value)
	{
		// PATCH (community patch v1.21p12, P:sub_11012192): "more crosshairs" /
		// "TGA crosshairs" -- no upper limit (retail clamped to 3); pics/chN.pcx
		// is tried first, then pics/chN.tga
		if (crosshair->value < 0)
			crosshair->value = 0;

		Com_sprintf (crosshair_pic, sizeof(crosshair_pic), "/pics/ch%i.pcx", (int)(crosshair->value));
		crosshair_width = 0;
		re.DrawGetPicSize (&crosshair_width, &crosshair_height, crosshair_pic);
		if (crosshair_width <= 0)
		{
			Com_sprintf (crosshair_pic, sizeof(crosshair_pic), "/pics/ch%i.tga", (int)(crosshair->value));
			crosshair_width = 0;
			re.DrawGetPicSize (&crosshair_width, &crosshair_height, crosshair_pic);
		}
		if (crosshair_width <= 0)
			crosshair_pic[0] = 0;
	}
}

/*
================
SCR_ExecuteLayoutString 

================
*/
void SCR_ExecuteLayoutString (char *s)
{
	int		x, y;
	int		value;
	char	*token;
	int		width;
	int		index;
	clientinfo_t	*ci;

	if (cls.state != ca_active || !cl.refresh_prepped)
		return;

	if (!s[0])
		return;

	x = 0;
	y = 0;
	width = 3;

	while (s)
	{
		token = COM_Parse (&s);
		if (!strcmp(token, "xl"))
		{
			token = COM_Parse (&s);
			x = atoi(token);
			continue;
		}
		if (!strcmp(token, "xr"))
		{
			token = COM_Parse (&s);
			x = viddef.width + atoi(token);
			continue;
		}
		if (!strcmp(token, "xv"))
		{
			token = COM_Parse (&s);
			x = viddef.width/2 - 160 + atoi(token);
			continue;
		}

		if (!strcmp(token, "yt"))
		{
			token = COM_Parse (&s);
			y = atoi(token);
			continue;
		}
		if (!strcmp(token, "yb"))
		{
			token = COM_Parse (&s);
			y = viddef.height + atoi(token);
			continue;
		}
		if (!strcmp(token, "yv"))
		{
			token = COM_Parse (&s);
			y = viddef.height/2 - 120 + atoi(token);
			continue;
		}

		if (!strcmp(token, "pic"))
		{	// draw a pic from a stat number
			token = COM_Parse (&s);
			value = cl.frame.playerstate.stats[atoi(token)];
			// KP: don't crash on out-of-range stats until Kingpin's HUD
			// interpreter (retail 0x4144A0) is ported
			if (value >= MAX_IMAGES)
				continue;
			if (cl.configstrings[CS_IMAGES+value])
			{
				SCR_AddDirtyPoint (x, y);
				SCR_AddDirtyPoint (x+23, y+23);
				re.DrawPic (x, y, cl.configstrings[CS_IMAGES+value]);
			}
			continue;
		}

		if (!strcmp(token, "client"))
		{	// draw a deathmatch client block
			int		score, ping, time;

			token = COM_Parse (&s);
			x = viddef.width/2 - 160 + atoi(token);
			token = COM_Parse (&s);
			y = viddef.height/2 - 120 + atoi(token);
			SCR_AddDirtyPoint (x, y);
			SCR_AddDirtyPoint (x+159, y+31);

			token = COM_Parse (&s);
			value = atoi(token);
			if (value >= MAX_CLIENTS || value < 0)
				Com_Error (ERR_DROP, "client >= MAX_CLIENTS");
			ci = &cl.clientinfo[value];

			token = COM_Parse (&s);
			score = atoi(token);

			token = COM_Parse (&s);
			ping = atoi(token);

			token = COM_Parse (&s);
			time = atoi(token);

			DrawAltString (x+32, y, ci->name);
			DrawString (x+32, y+8,  "Score: ");
			DrawAltString (x+32+7*8, y+8,  va("%i", score));
			DrawString (x+32, y+16, va("Ping:  %i", ping));
			DrawString (x+32, y+24, va("Time:  %i", time));

			if (!ci->icon)
				ci = &cl.baseclientinfo;
			re.DrawPic (x, y, ci->iconname);
			continue;
		}

		if (!strcmp(token, "ctf"))
		{	// draw a ctf client block
			int		score, ping;
			char	block[80];

			token = COM_Parse (&s);
			x = viddef.width/2 - 160 + atoi(token);
			token = COM_Parse (&s);
			y = viddef.height/2 - 120 + atoi(token);
			SCR_AddDirtyPoint (x, y);
			SCR_AddDirtyPoint (x+159, y+31);

			token = COM_Parse (&s);
			value = atoi(token);
			if (value >= MAX_CLIENTS || value < 0)
				Com_Error (ERR_DROP, "client >= MAX_CLIENTS");
			ci = &cl.clientinfo[value];

			token = COM_Parse (&s);
			score = atoi(token);

			token = COM_Parse (&s);
			ping = atoi(token);
			if (ping > 999)
				ping = 999;

			Com_sprintf(block, sizeof(block), "%3d %3d %-12.12s", score, ping, ci->name);

			if (value == cl.playernum)
				DrawAltString (x, y, block);
			else
				DrawString (x, y, block);
			continue;
		}

		if (!strcmp(token, "picn"))
		{	// draw a pic from a name
			token = COM_Parse (&s);
			SCR_AddDirtyPoint (x, y);
			SCR_AddDirtyPoint (x+23, y+23);
			re.DrawPic (x, y, token);
			continue;
		}

		if (!strcmp(token, "num"))
		{	// draw a number
			token = COM_Parse (&s);
			width = atoi(token);
			token = COM_Parse (&s);
			value = cl.frame.playerstate.stats[atoi(token)];
			SCR_DrawField (x, y, 0, width, value);
			continue;
		}

		if (!strcmp(token, "hnum"))
		{	// health number
			int		color;

			width = 3;
			value = cl.frame.playerstate.stats[STAT_HEALTH];
			if (value > 25)
				color = 0;	// green
			else if (value > 0)
				color = (cl.frame.serverframe>>2) & 1;		// flash
			else
				color = 1;

			if (cl.frame.playerstate.stats[STAT_FLASHES] & 1)
				re.DrawPic (x, y, "field_3");

			SCR_DrawField (x, y, color, width, value);
			continue;
		}

		if (!strcmp(token, "anum"))
		{	// ammo number
			int		color;

			width = 3;
			value = cl.frame.playerstate.stats[STAT_AMMO];
			if (value > 5)
				color = 0;	// green
			else if (value >= 0)
				color = (cl.frame.serverframe>>2) & 1;		// flash
			else
				continue;	// negative number = don't show

			if (cl.frame.playerstate.stats[STAT_FLASHES] & 4)
				re.DrawPic (x, y, "field_3");

			SCR_DrawField (x, y, color, width, value);
			continue;
		}

		if (!strcmp(token, "rnum"))
		{	// armor number
			int		color;

			width = 3;
			value = cl.frame.playerstate.stats[STAT_ARMOR2];	// Kingpin: was STAT_ARMOR
			if (value < 1)
				continue;

			color = 0;	// green

			if (cl.frame.playerstate.stats[STAT_FLASHES] & 2)
				re.DrawPic (x, y, "field_3");

			SCR_DrawField (x, y, color, width, value);
			continue;
		}


		if (!strcmp(token, "stat_string"))
		{
			token = COM_Parse (&s);
			index = atoi(token);
			if (index < 0 || index >= MAX_CONFIGSTRINGS)
				Com_Error (ERR_DROP, "Bad stat_string index");
			index = cl.frame.playerstate.stats[index];
			if (index < 0 || index >= MAX_CONFIGSTRINGS)
				Com_Error (ERR_DROP, "Bad stat_string index");
			DrawString (x, y, cl.configstrings[index]);
			continue;
		}

		if (!strcmp(token, "cstring"))
		{
			token = COM_Parse (&s);
			DrawHUDString (token, x, y, 320, 0);
			continue;
		}

		if (!strcmp(token, "string"))
		{
			token = COM_Parse (&s);
			DrawString (x, y, token);
			continue;
		}

		if (!strcmp(token, "cstring2"))
		{
			token = COM_Parse (&s);
			DrawHUDString (token, x, y, 320,0x80);
			continue;
		}

		if (!strcmp(token, "string2"))
		{
			token = COM_Parse (&s);
			DrawAltString (x, y, token);
			continue;
		}

		if (!strcmp(token, "if"))
		{	// draw a number
			token = COM_Parse (&s);
			value = cl.frame.playerstate.stats[atoi(token)];
			if (!value)
			{	// skip to endif
				while (s && strcmp(token, "endif") )
				{
					token = COM_Parse (&s);
				}
			}

			continue;
		}


	}
}


/*
================
SCR_DrawStats

The status bar is a small layout program that
is based on the stats array
================
*/
void SCR_DrawStats (void)
{
	// Kingpin HUD interpreter (retail SCR_ExecuteLayoutString @ 0x4144A0)
	// KP-PORT: retail SCR_DrawStats 0x417140 draws the status bar only
	// while scr_hud != 0 -- svc_hud cycles the player through 0 (HUD off)
	if (!scr_hud || !scr_hud->value)
		return;
		Kingpin_SCR_ExecuteLayoutString (cl.configstrings[CS_STATUSBAR], (int)scr_hud->value);

}


/*
================
SCR_DrawLayout

================
*/
#define	STAT_LAYOUTS		13

void SCR_DrawLayout (void)
{
	if (!cl.frame.playerstate.stats[STAT_LAYOUTS])
		return;
	// PATCH (community patch v1.21p12, P:sub_11010087): "hud ..." layouts in
	// the HUD scale, the others (scoreboards) in the scoreboard scale
	if (scr_hudscale > 0 && !strncmp (cl.layout, "hud ", 4))
		SCR_BeginVirtual (scr_hudscale);
	else
		SCR_BeginVirtual (scr_boardscale);
	Kingpin_SCR_ExecuteLayoutString (cl.layout, scr_hud ? (int)scr_hud->value : 2);
	SCR_EndVirtual ();
}

/*
================
SCR_DrawStatsScaled

PATCH (community patch v1.21p12, P:sub_110106F8): the status bar in the HUD
scale, then the targeted player's name
================
*/
void SCR_DrawStatsScaled (void)
{
	SCR_BeginVirtual (scr_hudscale);
	SCR_DrawStats ();
	SCR_DrawTargetName ();
	SCR_EndVirtual ();
}

//=======================================================

/*
==================
SCR_UpdateScreen

This is called every frame, and can also be called explicitly to flush
text to the screen.
==================
*/
/*
PATCH (community patch v1.21p12, "cleaner screenshots", P:sub_1100588F):
"screenshot nomsg / nohud / nogun" -- the renderer's screenshot command sets
cl_cleanshot to the flags (1 nomsg, 2 nohud, 4 nogun); the next frame is drawn
with the 3D view, the crosshair and gun unless nogun, the HUD and layout
unless nohud, the notify lines unless nomsg, and nothing else, and is saved
by "screenshot" before it is shown. Only while playing; otherwise a plain shot.
*/
static int	scr_cleanshot;

void SCR_UpdateScreen (void)
{
	int numframes;
	int i;
	float separation[2] = { 0, 0 };
	char	oldgun[16], oldch[16];

	// if the screen is disabled (loading plaque is up, or vid mode changing)
	// do nothing at all
	if (cls.disable_screen)
	{
		if (Sys_Milliseconds() - cls.disable_screen > 120000)
		{
			cls.disable_screen = 0;
			Com_Printf ("Loading plaque timed out.\n");
		}
		return;
	}

	// Kingpin: game dll can freeze rendering (script cameras, intro)
	// KP-PORT: retail 0x4174F0 draws the loading screen while the
	// game has stopped rendering, instead of freezing the last frame
	if (stopRender)
		scr_draw_loading = 2;

	if (!scr_initialized || !con.initialized)
		return;				// not initialized yet

	// PATCH: clean screenshot requested by the renderer
	scr_cleanshot = 0;
	{
		cvar_t	*cs = Cvar_Get ("cl_cleanshot", "0", 0);

		if (cs->value)
		{
			scr_cleanshot = (int)cs->value | 0x100;
			Cvar_Set ("cl_cleanshot", "0");
			if (cls.state != ca_active || cls.key_dest != key_game || cl.cinematictime > 0 || scr_draw_loading)
				scr_cleanshot = 0x100;		// plain shot
			if (scr_cleanshot & 4)
			{
				Q_strncpyz (oldgun, Cvar_VariableString ("cl_gun"), sizeof(oldgun));
				Q_strncpyz (oldch, Cvar_VariableString ("crosshair"), sizeof(oldch));
				Cvar_Set ("cl_gun", "0");
				Cvar_Set ("crosshair", "0");
			}
		}
	}

	/*
	** range check cl_camera_separation so we don't inadvertently fry someone's
	** brain
	*/
	if ( cl_stereo_separation->value > 1.0 )
		Cvar_SetValue( "cl_stereo_separation", 1.0 );
	else if ( cl_stereo_separation->value < 0 )
		Cvar_SetValue( "cl_stereo_separation", 0.0 );

	if ( cl_stereo->value )
	{
		numframes = 2;
		separation[0] = -cl_stereo_separation->value / 2;
		separation[1] =  cl_stereo_separation->value / 2;
	}		
	else
	{
		separation[0] = 0;
		separation[1] = 0;
		numframes = 1;
	}

	for ( i = 0; i < numframes; i++ )
	{
		re.BeginFrame( separation[i] );

		if (scr_draw_loading == 2)
		{	//  loading plaque over black screen
			int		w, h;

			// KP-PORT: retail SCR_UpdateScreen 0x4174F0 -- the console
			// background stretched over the screen with processing.tga
			// centred on it
			re.CinematicSetPalette(NULL);
			scr_draw_loading = 1;
			re.DrawStretchPic (0, 0, viddef.width, viddef.height, "/pics/conback.tga");
			re.DrawGetPicSize (&w, &h, "/pics/processing.tga");
			re.DrawPic ((viddef.width-w)/2, (viddef.height-h)/2, "/pics/processing.tga");
//			re.EndFrame();
//			return;
		} 
		// if a cinematic is supposed to be running, handle menus
		// and console specially
		else if (cl.cinematictime > 0)
		{
			if (cls.key_dest == key_menu)
			{
				if (cl.cinematicpalette_active)
				{
					re.CinematicSetPalette(NULL);
					cl.cinematicpalette_active = false;
				}
				M_Draw ();
//				re.EndFrame();
//				return;
			}
			else if (cls.key_dest == key_console)
			{
				if (cl.cinematicpalette_active)
				{
					re.CinematicSetPalette(NULL);
					cl.cinematicpalette_active = false;
				}
				SCR_DrawConsole ();
//				re.EndFrame();
//				return;
			}
			else
			{
				SCR_DrawCinematic();
//				re.EndFrame();
//				return;
			}
		}
		else 
		{

			// make sure the game palette is active
			if (cl.cinematicpalette_active)
			{
				re.CinematicSetPalette(NULL);
				cl.cinematicpalette_active = false;
			}

			// do 3D refresh drawing, and then update the screen
			SCR_CalcVrect ();

			// clear any dirty part of the background
			SCR_TileClear ();

			V_RenderView ( separation[i] );

			SCR_UpdateHudScales ();	// PATCH: hudsize

			if (scr_cleanshot & 7)
			{	// PATCH: clean screenshot frame
				if (!(scr_cleanshot & 2))
				{
					SCR_DrawStatsScaled ();
					if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 1)
						SCR_DrawLayout ();
				}
				if (!(scr_cleanshot & 1))
					Con_DrawNotify ();
				continue;
			}

			SCR_DrawStatsScaled ();		// PATCH: HUD scale + targeted names
			if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 1)
				SCR_DrawLayout ();
			if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 2)
			{
				// PATCH (community patch v1.21p12, P:sub_11014CC6): the
				// inventory in a 600-line virtual screen on bigger screens
				int	m = viddef.width < viddef.height ? viddef.width : viddef.height;

				if (m > 600)
					SCR_BeginVirtual (600.0f / m);
				CL_DrawInventory ();
				SCR_EndVirtual ();
			}

			SCR_DrawNet ();
			SCR_CheckDrawCenterString ();
			// KP-PORT: retail 0x4174F0 -- multiplayer name overlay
			// PATCH (community patch v1.21p12, 0x0041777F): replaced by
			// SCR_DrawTargetName (drawn with the status bar)

			if (scr_timegraph->value)
				SCR_DebugGraph (cls.frametime*300, 0xe7);	// PATCH: visible on the translucent background

			if (scr_debuggraph->value || scr_timegraph->value || scr_netgraph->value)
				SCR_DrawDebugGraph ();

			SCR_DrawPause ();

			SCR_DrawConsole ();

			M_Draw ();

			SCR_DrawLoading ();
		}
	}

	if (scr_cleanshot)
	{	// PATCH: save the frame before it is shown
		Cmd_ExecuteString ("screenshot");
		if (scr_cleanshot & 4)
		{
			Cvar_Set ("cl_gun", oldgun);
			Cvar_Set ("crosshair", oldch);
		}
		scr_cleanshot = 0;
	}
	re.EndFrame();
}

/*
================
SCR_DrawTargetName

PATCH (community patch v1.21p12, P:sub_110100F2 / P:sub_110104FF, "targeted
player name placement"): the player nearest the view axis (within
2048 - fog density*200000 units, at least 512) is picked from the frame's
entities -- so it also works with cl_predict 0 and in demos -- and confirmed
with a trace that windows and see-through surfaces do not block. The name
stays 500 ms and fades over its last 100 ms; crosshairnames sets the height
(1: 88%, 2: 56%, 3: 44% of the screen less 19; 0: off). Teammates are green
(red otherwise), and a bagman teammate's cash is shown 20 px below (2) or
above. Only with a view weapon or in eyecam (pm_type 6), and not while
stats[31] is set.
================
*/
static int	scr_target, scr_target_until, scr_target_cash;

static void SCR_SelectTarget (float names)
{
	extern int	cl_clipmask;
	int		i, best = 0, own = cl.playernum;
	float	range, d, dot;
	vec3_t	dir, c, end;
	entity_state_t	*s;
	trace_t	tr;
	int		maxclients = atoi (cl.configstrings[CS_MAXCLIENTS]);

	if (!names || (!cl.frame.playerstate.gunindex && cl.frame.playerstate.pmove.pm_type != 6))
	{
		scr_target = 0;
		return;
	}
	if (scr_target_until - cl.time <= 0)
		scr_target = 0;
	if (maxclients < 1)
		maxclients = MAX_CLIENTS;

	range = 2048 - atof (cl.configstrings[CS_DENSITY]) * 200000;
	if (range < 512)
		range = 512;

	for (i = 0; i < cl.frame.num_entities; i++)
	{
		int		zd, zu;

		s = &cl_parse_entities[(cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES-1)];
		if (s->number > maxclients)
			break;
		if (s->number == own + 1 || !s->solid)
			continue;
		zd = 8 * ((s->solid >> 5) & 31);
		zu = 8 * ((s->solid >> 10) & 63) - 32;
		c[0] = s->origin[0];
		c[1] = s->origin[1];
		c[2] = s->origin[2] + (zu - zd) * 0.5f;
		VectorSubtract (c, cl.refdef.vieworg, dir);
		d = VectorNormalize (dir) - 20;
		if (d <= 0 || d >= range)
			continue;
		dot = DotProduct (cl.v_forward, dir);
		if (dot > 1 - 4 / d)
		{
			VectorCopy (c, end);
			range = d;
			best = 2;
		}
		else if (s->number == scr_target && dot > 1 - 40 / d && best < 2)
			best = 3;	// keep the current one
	}

	if (best == 2)
	{
		cl_clipmask = CONTENTS_SOLID|CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_MONSTER;
		tr = CM_BoxTrace (cl.refdef.vieworg, end, vec3_origin, vec3_origin, 0, cl_clipmask);
		if (tr.fraction < 1.0)
			tr.ent = (struct edict_s *)1;
		CL_ClipMoveToEntities (cl.refdef.vieworg, vec3_origin, vec3_origin, end, &tr);
		cl_clipmask = MASK_PLAYERSOLID;

		if (tr.ent && tr.ent != (struct edict_s *)1
			&& ((entity_state_t *)tr.ent)->number <= maxclients)
		{
			scr_target = ((entity_state_t *)tr.ent)->number;
			scr_target_until = cl.time + 500;
			scr_target_cash = 0;
			if (strstr (cl.configstrings[CS_STATUSBAR], "teams "))
			{
				char	*mine, *theirs;

				theirs = strchr (cl.configstrings[CS_PLAYERSKINS + scr_target - 1], '\\');
				mine = strchr (cl.configstrings[CS_PLAYERSKINS + own], '\\');
				theirs = theirs ? strchr (theirs, '/') : NULL;
				mine = mine ? strchr (mine, '/') : NULL;
				if (theirs && mine && strlen (theirs) > 10 && strlen (mine) > 10
					&& theirs[10] == mine[10])
					scr_target_cash = -1;		// teammate
				if (scr_target_cash && cl.frame.playerstate.stats[23] > 0
					&& strstr (cl.configstrings[CS_STATUSBAR], "\"CA$H\""))
					scr_target_cash = cl.frame.playerstate.stats[23];
			}
			return;
		}
	}

	// the target is no longer in view: fade it out
	if (scr_target && best < 2 && scr_target_until - cl.time > 100)
		scr_target_until = cl.time + 100;
}

void SCR_DrawTargetName (void)
{
	static cvar_t	*crosshairnames;
	static const float	red[3] = { 1.0f, 0.5f, 0.5f }, green[3] = { 0.5f, 1.0f, 0.5f };
	char	name[16], *p;
	int		n, left, y;
	float	alpha, names;

	if (!crosshairnames)
		crosshairnames = Cvar_Get ("crosshairnames", "2", CVAR_ARCHIVE);
	names = crosshairnames->value;

	if (cl.frame.playerstate.stats[31])
		scr_target = 0;
	SCR_SelectTarget (names);

	left = scr_target_until - cl.time;
	if (left <= 0)
		scr_target = 0;
	if (!scr_target || !names)
		return;

	p = strchr (cl.configstrings[CS_PLAYERSKINS + scr_target - 1], '\\');
	if (!p)
		return;
	n = p - cl.configstrings[CS_PLAYERSKINS + scr_target - 1];
	if (n > 13)
		n = 13;
	memcpy (name, cl.configstrings[CS_PLAYERSKINS + scr_target - 1], n);
	name[n] = 0;

	alpha = (left < 100 ? left : 100) * 0.01f;
	if (names == 1)
		y = (int)(viddef.height * 0.88);
	else if (names == 2)
		y = (int)(viddef.height * 0.56);
	else
		y = (int)(viddef.height * 0.44 - 19);
	Con_DrawHiText ((viddef.width - 10 * n) / 2, y, name, n, 10, 1.0f,
		scr_target_cash ? green : red, alpha, false);
	if (scr_target_cash > 0)
	{
		char	cash[16];

		Com_sprintf (cash, sizeof(cash), "$%d", scr_target_cash);
		y += (names == 2) ? 20 : -20;
		Con_DrawHiText ((viddef.width - 10 * (int)strlen (cash)) / 2, y, cash, 16, 10, 1.0f,
			green, alpha, false);
	}
}

/*
================
SCR_DrawCrosshairName

KP-PORT: retail sub_4171A0. In multiplayer the name of the player
closest to the view direction is drawn above the bottom of the screen as
"( name )": the player must be within 2048 units, inside a cone that narrows
from 0.9 (dot product) up close to 0.96 at 512 units, and visible (the trace
gets within 64 units). With a "teams " status bar the colour is green for a
team mate and red for an enemy (the middle digit of the body skin tells the
teams apart), grey otherwise. The x position is retail's (half the screen
width minus half the character count).
================
*/
void SCR_DrawCrosshairName (void)
{
	int				i, best;
	float			bestdist, dist, clampd, dot;
	vec3_t			dir;
	entity_state_t	*s;
	trace_t			tr;
	char			str[128], *p, *mine, *theirs;
	float			clr[3];

	best = -1;
	bestdist = 2048;
	for (i = 0; i < cl.frame.num_entities; i++)
	{
		s = &cl_parse_entities[(cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES-1)];
		if (s->number > MAX_CLIENTS || !s->solid)
			continue;
		if (s->number == cl.playernum + 1)
			continue;
		if (!cl.configstrings[CS_PLAYERSKINS + s->number - 1][0])
			continue;

		VectorSubtract (s->origin, cl.predicted_origin, dir);
		dist = VectorNormalize (dir);
		if (dist > bestdist)
			continue;
		clampd = dist <= 512 ? dist : 512;
		dot = DotProduct (cl.v_forward, dir);
		if (clampd * 0.0001171875 + 0.9 >= dot)
			continue;
		tr = CL_PMTrace (cl.predicted_origin, vec3_origin, vec3_origin, s->origin);
		if (dist - 64 < tr.fraction * dist)
		{
			bestdist = dist;
			best = s->number;
		}
	}

	if (best <= 0)
		return;

	Q_strlcpy (str, "( ", sizeof(str));
	theirs = cl.configstrings[CS_PLAYERSKINS + best - 1];
	Q_strlcat (str, theirs, sizeof(str) - 5);	// "( " + at most sizeof(str) - 8 chars, as the strncat allowed
	p = strstr (str, "\\");
	if (!p)
		return;
	*p = 0;
	Q_strlcat (str, " )", sizeof(str));

	clr[0] = clr[1] = clr[2] = 0.5f;
	if (strstr (cl.configstrings[CS_STATUSBAR], "teams "))
	{
		mine = strstr (cl.configstrings[CS_PLAYERSKINS + cl.playernum], "\\");
		mine = mine ? strstr (mine + 1, "/") : NULL;
		theirs = strstr (theirs, "\\");
		theirs = theirs ? strstr (theirs + 1, "/") : NULL;
		if (mine && theirs && strlen (mine) > 10 && strlen (theirs) > 10)
		{
			if (theirs[10] == mine[10])
			{
				clr[0] = 0.3f;
				clr[1] = 0.8f;
			}
			else
			{
				clr[0] = 0.8f;
				clr[1] = 0.3f;
			}
			clr[2] = 0.3f;
		}
	}

	SCR_DrawStringOverload (viddef.width / 2 - (strlen (str) >> 1), viddef.height - 32, str, clr);
}

/*
================
SCR_DrawStringOverload

Kingpin: draws a string with the high-res 11x11 HUD font.
Retail @ 0x423660 (engine wrapper over ref's DrawCharOverload).
================
*/
void SCR_DrawStringOverload (int x, int y, char *text, float *clr)
{
	for ( ; *text; text++, x += 10 )
		re.DrawCharOverload (x, y, *text, clr, 1.0f, 1.0f);
}
