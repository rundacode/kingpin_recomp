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
// cl_inv.c -- client inventory screen

#include "client.h"

/*
================
CL_ParseInventory
================
*/
void CL_ParseInventory (void)
{
	int		i;

	for (i=0 ; i<MAX_ITEMS ; i++)
		cl.inventory[i] = MSG_ReadShort (&net_message);
}


/*
================
Inv_DrawString
================
*/
void Inv_DrawString (int x, int y, char *string)
{
	// PATCH (community patch v1.21p12, P:sub_11014D19, replaces retail
	// 0x40CA10's DrawChar_Special at all three call sites): the hi-res
	// font, 8 px advance, the rows 1.5x apart and 40 px higher; the
	// high-bit (unselected) lines in 0.6 grey (P:flt_1101C400), the rest
	// in 0.9 grey; upper case
	static const float	normal[3] = { 0.9f, 0.9f, 0.9f };
	static const float	dim[3] = { 0.6f, 0.6f, 0.6f };
	const float	*clr = normal;
	char		*s;

	if (*string & 0x80)
	{
		for (s = string; *s; s++)
			*s &= 0x7f;
		clr = dim;
	}
	Con_DrawHiText (x, -40 - (int)(y * -1.5), string, 0x7fffffff, 8, 0.59090906f, clr, 1.0f, true);
}

void SetStringHighBit (char *s)
{
	while (*s)
		*s++ |= 128;
}

/*
================
CL_DrawInventoryPreview

KP-PORT: retail CL_DrawPlayerPreview 0x4324D0. In single player the
inventory screen shows a thug (models/actors/thug, skins head_009, body_019,
legs_017) turning one degree per frame in the left part of the screen,
lit by two directional lights and drawn over the background without a
world (RDF_NOWORLDMODELALPHA). Retail also runs CL_LoadPlayerModels
(0x42FFA0) when the preview is first drawn after more than a second without
it (or the clock went back), which among other things sets hand to 0; if
that fails it prints "Unable to load player models" and draws nothing.
================
*/
qboolean KP_LoadPlayerModels (void);	// menu.c
static void CL_DrawInventoryPreview (void)
{
	static int		yaw;
	static const char	*parts[3][2] = {
		{ "legs", "legs_017" }, { "body", "body_019" }, { "head", "head_009" }
	};
	refdef_t		refdef;
	entity_t		ents[3];
	char			name[MAX_QPATH];
	float			xs, ys;
	int				i;

	static int		last_time;

	if (!Com_ServerState () || Cvar_VariableValue ("deathmatch"))
		return;

	if (!last_time || cls.realtime < last_time || last_time < cls.realtime - 1000)
	{
		if (!KP_LoadPlayerModels ())
		{
			Com_Printf ("Unable to load player models\n");
			return;
		}
	}
	last_time = cls.realtime;

	xs = viddef.width * 0.0015625f;
	ys = viddef.height * 0.0020833334f;

	memset (&refdef, 0, sizeof(refdef));
	refdef.x = 0;
	refdef.y = 0;
	refdef.width = (int)(xs * 320.0f);
	refdef.height = (int)(ys * 470.0f);
	refdef.fov_x = 40;
	refdef.fov_y = CalcFov (40, (float)refdef.width, (float)refdef.height);
	refdef.time = cls.realtime * 0.001f;

	memset (ents, 0, sizeof(ents));
	for (i = 0; i < 3; i++)
	{
		entity_t	*e = &ents[i];

		Com_sprintf (name, sizeof(name), "models/actors/thug/%s.mdx", parts[i][0]);
		e->model = re.RegisterModel (name);
		Com_sprintf (name, sizeof(name), "models/actors/thug/%s.tga", parts[i][1]);
		e->skin = re.RegisterSkin (name);
		e->flags = RF_DIMLIGHT;
		e->angles[1] = (float)yaw;
		e->origin[0] = 100;
		e->origin[2] = -10;
		VectorCopy (e->origin, e->oldorigin);

		e->renderfx |= RF2_DIR_LIGHTS | RF2_NOSHADOW;
		e->model_lighting.num_dir_lights = 2;
		VectorSet (e->model_lighting.light_colors[0], 1, 1, 1);
		VectorSet (e->model_lighting.light_colors[1], 1, 1, 1);
		e->model_lighting.light_intensities[0] = 512;
		e->model_lighting.light_intensities[1] = 256;
		VectorSet (e->model_lighting.light_orgs[0], 110, 80, -10);
		VectorSet (e->model_lighting.light_orgs[1], 0, 80, 0);
	}
	if (++yaw > 360)
		yaw -= 360;

	refdef.areabits = 0;
	refdef.num_entities = 3;
	refdef.entities = ents;
	refdef.lightstyles = 0;
	refdef.rdflags = RDF_NOWORLDMODELALPHA;
	refdef.height += 4;

	// PATCH (community patch v1.21p12, P:sub_11014C77, replaces the
	// RenderFrame call at 0x00432A71): the view is w/2 + 40 + h*0.16 wide
	// and the full height with fov_y 55 (fov_x stays 40), mapped out of
	// the 600-line virtual screen (P:sub_1100FC2E)
	refdef.width = (int)(viddef.width * 0.5 + 40.0 + viddef.height * 0.16);
	refdef.height = viddef.height;
	refdef.fov_y = 55;

	SCR_RenderFrameHud (&refdef);
}

/*
================
CL_DrawInventory

KP-PORT: retail 0x40CA70 -- the whole screen is covered with
/pics/backround.tga, the list starts at x = 2*((w-256)/2), y = (h-240)/4
and shows up to 40 items (the selected one kept 20 rows down), there is no
blinking cursor, and in single player a turning thug is drawn on the left.
================
*/
#define	DISPLAY_ITEMS	40

void CL_DrawInventory (void)
{
	int		i, j;
	int		num, selected_num, item;
	int		index[MAX_ITEMS];
	char	string[1024];
	int		x, y;
	char	binding[1024];
	char	*bind;
	int		selected;
	int		top;

	selected = cl.frame.playerstate.stats[STAT_SELECTED_ITEM];

	num = 0;
	selected_num = 0;
	for (i=0 ; i<MAX_ITEMS ; i++)
	{
		if (i==selected)
			selected_num = num;
		if (cl.inventory[i])
		{
			index[num] = i;
			num++;
		}
	}

	// determine scroll point
	top = selected_num - DISPLAY_ITEMS/2;
	if (num - top < DISPLAY_ITEMS)
		top = num - DISPLAY_ITEMS;
	if (top < 0)
		top = 0;

	x = 2 * ((viddef.width-256)/2);
	y = (viddef.height-240)/4;

	// repaint everything next frame
	SCR_DirtyScreen ();

	re.DrawStretchPic (0, 0, viddef.width, viddef.height, "/pics/backround.tga");

	Inv_DrawString (x, y, "hotkey ### item");
	Inv_DrawString (x, y+8, "------ --- ----");
	y += 16;
	for (i=top ; i<num && i < top+DISPLAY_ITEMS ; i++)
	{
		item = index[i];
		// search for a binding
		Com_sprintf (binding, sizeof(binding), "use %s", cl.configstrings[CS_ITEMS+item]);
		bind = "";
		for (j=0 ; j<256 ; j++)
			if (keybindings[j] && !Q_stricmp (keybindings[j], binding))
			{
				bind = Key_KeynumToString(j);
				break;
			}

		Com_sprintf (string, sizeof(string), "%6s %3i %s", bind, cl.inventory[item],
			cl.configstrings[CS_ITEMS+item] );
		if (item != selected)
			SetStringHighBit (string);
		Inv_DrawString (x, y, string);
		y += 8;
	}

	CL_DrawInventoryPreview ();
}
