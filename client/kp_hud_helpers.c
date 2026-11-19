/*
kp_hud.c -- Kingpin HUD: layout-string interpreter + helpers.

Ported from retail kingpin.exe:
- SCR_ExecuteLayoutString @ 0x4144A0
- HUD number renderer          @ 0x413AC0 (sub_413AC0)
- alpha number renderer        @ 0x413C10 (sub_413C10)
- DrawHUDString                @ 0x413920
- SCR_DrawRotatingModel        @ 0x413DF0
- SCR_DrawCurrentKingpin       @ 0x414010
- SCR_DrawLayout               @ 0x417170

The digit pics come in 4 color sets (normal/green/red/dark red), 11 pics
each (0-9, minus), table dumped from retail @ 0x4504AC.
*/

#include "client.h"

// digit pic name tables (retail @ 0x4504AC)
static char *hud_digit_prefix[4] = { "/pics/hud_", "/pics/ghud_", "/pics/rhud_", "/pics/rrhud_" };

/*
================
HUD_DrawNumber

Kingpin's right-aligned HUD number (retail sub_413AC0).
offsets = optional per-digit (x,y) offset pairs (used by the fancy
frags/cash displays).
================
*/
// PATCH (community patch v1.21p12, P:sub_1100FFDD / flt_11020028): digit
// alpha, 0.75 as in retail except while the cash-pickup amount fades
float	hud_digit_alpha = 0.75f;

void HUD_DrawNumber (int x, int y, int color, int width, int value, int *offsets)
{
	char	num[16];
	int		len, i;
	int		d;
	char	picname[64];

	if (width < 1)
		return;
	if (width > 5)
		width = 5;

	if (offsets)
	{
		SCR_AddDirtyPoint (x - 10, y - 10);
		SCR_AddDirtyPoint (16 * width + x + 12, y + 33);
	}
	else
	{
		SCR_AddDirtyPoint (x, y);
		SCR_AddDirtyPoint (16 * width + x + 2, y + 23);
	}

	Com_sprintf (num, sizeof(num), "%i", value);
	len = strlen (num);
	if (len > width)
		len = width;

	x += 16 * (width - len) + 2;

	for (i = 0; i < len && num[i]; i++)
	{
		int		dx = x, dy = y;

		if (offsets)
		{
			dx = offsets[0] + x;
			dy = y + offsets[1];
			offsets += 2;
		}

		d = (num[i] == '-') ? 10 : num[i] - '0';
		Com_sprintf (picname, sizeof(picname), "%s%c.tga",
			hud_digit_prefix[color & 3], (d == 10) ? '-' : ('0' + d));
		re.DrawPicTransparent (dx, dy, picname, hud_digit_alpha);
		x += 16;
	}
}

/*
================
KP-PORT (HUD armor-count overlap bug): a fresh headless
decompile of retail's real sub_413C10 (recon/dump_hnum_out.txt, called
from SCR_ExecuteLayoutString's "hnum" branch with the exact same x/y/
color/width/value constants this port's kp_hud.c hnum handler already
used) proved this port's prior version had the function's 6th
parameter completely mis-typed: retail's real sub_413C10 treats it as a
SIZE SCALE factor, not an alpha value. Retail's decompile shows the
per-digit glyph drawn via DrawStretchPicAlpha (not DrawPicTransparent),
with the alpha argument a retail-hardcoded CONSTANT 0.75 (IEEE-754 bit
pattern 0x3F400000, decoded directly from the decompile's literal
"1061158912" argument) -- never driven by the 6th parameter at all --
while both the drawn glyph width/height (via a DrawGetPicSize call this
port's old version never made) AND the per-digit x-advance (16*scale,
not a flat 16px) are multiplied by that same parameter. This port's 3
hnum callers (kp_hud.c) pass 0.5, intending retail's genuine half-size
armor-count digits (a small, easy-to-miss readout tucked at the literal
screen edge, x=(int)xscale per the decompile -- a real, if unusual,
retail HUD detail, not itself a porting bug). The old code instead
misread 0.5 as "half alpha" and drew glyphs at full native pic size via
DrawPicTransparent, causing them to visually collide with the armor
icon directly to their right -- exactly the reported "armor count
showing 0, overlapping something nearby" bug. Fixed to match retail's
real scale/fixed-alpha behavior exactly.
================
HUD_DrawNumberAlpha — alpha variant (retail sub_413C10)
================
*/
void HUD_DrawNumberAlpha (int x, int y, int color, int width, int value, float scale)
{
	char	num[16];
	int		len, i;
	int		d;
	char	picname[64];
	int		picw, pich;

	if (width < 1)
		return;
	if (width > 5)
		width = 5;

	Com_sprintf (num, sizeof(num), "%i", value);
	len = strlen (num);
	if (len > width)
		len = width;

	x += (int)((16 * (width - len) + 2) * scale);

	for (i = 0; i < len && num[i]; i++)
	{
		d = (num[i] == '-') ? 10 : num[i] - '0';
		Com_sprintf (picname, sizeof(picname), "%s%c.tga",
			hud_digit_prefix[color & 3], (d == 10) ? '-' : ('0' + d));
		re.DrawGetPicSize (&picw, &pich, picname);
		re.DrawStretchPicAlpha (x, y, (int)(picw * scale), (int)(pich * scale), picname, 0.75f);
		x += (int)(scale * 16.0f);
	}
}

/*
================
HUD_DrawNoteString — note-font wrapped string (retail sub_4139F0)
================
*/
void HUD_DrawNoteString (char *string, int x, int y, int centerwidth, int xormask)
{
	// KP-PORT: retail sub_4139F0 is (str, x, y, centerwidth, xor): lines are
	// centred in centerwidth when it is set, every char is xor'ed (picnote
	// passes 128, the note font's other half) and lines are 12 px apart
	int		l, i, cx;
	char	line[1024];

	while (*string)
	{
		l = 0;
		for ( ; *string && *string != '\n' && l < (int)sizeof(line) - 1; string++)
			line[l++] = *string;
		line[l] = 0;

		cx = centerwidth ? x + (centerwidth - 8*l)/2 : x;
		for (i = 0; i < l; i++, cx += 8)
			re.DrawChar_NoteFont (cx, y, line[i] ^ xormask);

		if (*string)
		{
			string++;
			y += 12;
		}
	}
}

/*
================
SCR_DrawRotatingModel — rotating pickup model in a HUD viewport
(retail @ 0x413DF0)
================
*/
void SCR_DrawRotatingModel (int x, int y, char *modelname, int width, int height)
{
	refdef_t	refdef;
	entity_t	ent;
	vec3_t		forward;

	memset (&refdef, 0, sizeof(refdef));
	refdef.x = x;
	refdef.y = y;
	refdef.width = width;
	refdef.height = height;
	refdef.fov_x = 40;
	refdef.fov_y = CalcFov (40, (float)width, (float)height);
	refdef.time = cls.realtime * 0.001f;

	memset (&ent, 0, sizeof(ent));
	ent.model = re.RegisterModel (modelname);
	// retail 0x413DF0: flags 0x10010, renderfx 0xA41F (PASSLIGHT level 31,
	// NOSHADOW, DIR_LIGHTS). NOSHADOW matters: without it gl_shadows makes the
	// refresh take a lightmap sample through this refdef's NULL lightstyles.
	ent.flags = RF_DIMLIGHT | RF_DEPTHHACK;
	ent.renderfx = RF2_PASSLIGHT | RF2_NOSHADOW | RF2_DIR_LIGHTS | 31;
	// PATCH (community patch v1.21p12, P:sub_1100FFB4): half transparent,
	// without directional lighting
	ent.flags |= RF_TRANSLUCENT;
	ent.alpha = 0.5f;
	ent.renderfx &= ~RF2_DIR_LIGHTS;
	ent.origin[0] = 61; ent.origin[1] = 10; ent.origin[2] = 5;
	VectorCopy (ent.origin, ent.oldorigin);
	ent.angles[1] = cls.realtime * 0.001f * 22.5f;	// slow spin
	// retail's two directional lights (the refresh reads light_orgs and uses
	// the intensity as the reach)
	ent.model_lighting.num_dir_lights = 2;
	ent.model_lighting.light_colors[0][0] = 1; ent.model_lighting.light_colors[0][1] = 1; ent.model_lighting.light_colors[0][2] = 1;
	ent.model_lighting.light_colors[1][0] = 0.2f; ent.model_lighting.light_colors[1][1] = 0.2f; ent.model_lighting.light_colors[1][2] = 0.2f;
	ent.model_lighting.light_orgs[0][0] = 100; ent.model_lighting.light_orgs[0][1] = 100;
	ent.model_lighting.light_intensities[0] = 512;
	ent.model_lighting.light_intensities[1] = 1024;

	// retail 64 (RDF_NOWORLDMODELALPHA): drawn over the HUD; RDF_NOWORLDMODEL
	// cleared a grey box behind the model
	refdef.rdflags = RDF_NOWORLDMODELALPHA;
	refdef.num_entities = 1;
	refdef.entities = &ent;

	AngleVectors (cl.refdef.viewangles, forward, NULL, NULL);	(void)forward;

	SCR_RenderFrameHud (&refdef);	// PATCH: HUD scale
}

/*
================
SCR_DrawCurrentKingpin -- animated leader portrait (Bagman), retail 0x414010.

The part models (with their skins) and the first weapon model play the idle
animation 0-31, and after it, one time in five, one of the variants 37-46,
47-62 or 63-77 (tables at 0x45058C..0x4505A8), at 5 frames a second.
Retail draws them RF_DIMLIGHT with RF2_NOSHADOW, so the refresh never takes
a lightmap sample (this refdef has no lightstyles; the port's former
RF_MINLIGHT version crashed in RecursiveLightPoint as soon as a teamplay
map showed the portrait), plus two directional lights set up here.
================
*/
static const int kp_leader_anims[3][2] = { { 37, 46 }, { 47, 62 }, { 63, 77 } };

void SCR_DrawCurrentKingpin (int x, int y, kp_clientinfo_t *ci, int width, int height)
{
	static int	lasttime;		// dword_45D3D0
	static int	oldframe;		// dword_45B3A8
	static int	frame;			// dword_45B3C0
	static int	endframe = 31;	// dword_450588
	static int	animstart;		// dword_45D3D8, 0 = the idle loop
	refdef_t	refdef;
	entity_t	ents[9];
	vec3_t		forward;
	float		backlerp;
	int			numents = 0;
	int			i;

	memset (&refdef, 0, sizeof(refdef));
	refdef.x = x;
	refdef.y = y;
	refdef.width = width;
	refdef.height = height;
	refdef.fov_x = 40;
	refdef.fov_y = CalcFov (40, (float)width, (float)height);
	refdef.time = cls.realtime * 0.001f;

	if (lasttime)
	{
		if (cls.realtime / 200 != lasttime / 200)
		{
			oldframe = frame++;
			if (frame > endframe)
			{
				if (animstart || rand () % 100 >= 20)
				{
					animstart = 0;
					endframe = 31;
				}
				else
				{
					i = rand () % 3;
					animstart = kp_leader_anims[i][0];
					endframe = kp_leader_anims[i][1];
				}
				frame = animstart;
			}
		}
	}
	else
	{
		oldframe = animstart;
		frame = animstart + 1;
	}
	lasttime = cls.realtime;
	backlerp = 1.0f - (float)(cls.realtime * 0.005 - (double)(cls.realtime / 200));

	AngleVectors (cl.refdef.viewangles, forward, NULL, NULL);

	memset (ents, 0, sizeof(ents));

	// retail walks the record's 8 model slots (head, legs, body, then the
	// extras.txt models) and adds every loaded one, then always adds the
	// weapon entity (gun_models[0], no skin; a NULL model draws as the
	// null model, as in retail). The caller picks the record.
	for (i = 0; i < 9; i++)
	{
		entity_t	*e = &ents[numents];

		if (i < 3)
		{
			if (!ci->part_models[i])
				continue;
			e->model = ci->part_models[i];
			e->skin = ci->part_skins[i];
		}
		else if (i < 8)
		{
			if (!ci->extras[i - 3])
				continue;
			e->model = ci->extras[i - 3];
		}
		else
			e->model = ci->gun_models[0];

		e->angles[1] = 200;
		e->origin[0] = 120; e->origin[1] = 8; e->origin[2] = -10;
		VectorCopy (e->origin, e->oldorigin);
		e->frame = frame;
		e->oldframe = oldframe;
		e->backlerp = backlerp;
		e->flags = RF_DIMLIGHT | RF_DEPTHHACK;
		e->renderfx = RF2_NOSHADOW | RF2_DIR_LIGHTS;
		e->model_lighting.num_dir_lights = 2;
		e->model_lighting.light_colors[0][0] = e->model_lighting.light_colors[0][1] = e->model_lighting.light_colors[0][2] = 1.0f;
		e->model_lighting.light_colors[1][0] = e->model_lighting.light_colors[1][1] = e->model_lighting.light_colors[1][2] = 0.15f;
		e->model_lighting.light_intensities[0] = 384;
		e->model_lighting.light_intensities[1] = 1024;
		VectorScale (forward, 128, e->model_lighting.light_orgs[0]);
		numents++;
	}

	refdef.height += 4;
	refdef.rdflags = RDF_NOWORLDMODELALPHA;
	refdef.num_entities = numents;
	refdef.entities = ents;

	// PATCH (community patch v1.21p12, 0x00414482 -> P:sub_11014C28): the
	// viewport runs from the layout's x/y to the bottom of the (HUD) screen,
	// W*0.5 + 40 + H*0.16 wide, with fov_y 45 (fov_x stays 40), so the leader
	// keeps his size at any resolution and aspect
	refdef.height = viddef.height;
	refdef.width = (int)(viddef.width * 0.5 + 40 + viddef.height * 0.16);
	refdef.fov_y = 45;

	SCR_RenderFrameHud (&refdef);	// PATCH: HUD scale
}
