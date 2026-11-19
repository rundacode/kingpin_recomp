/*
kp_hud.c -- Kingpin HUD layout-string interpreter.

Ported from retail kingpin.exe SCR_ExecuteLayoutString @ 0x4144A0 and
SCR_DrawLayout @ 0x417170.  The HUD is designed at 640x480 and scaled.

Stat map (word_134FCxx aliases in retail -> Kingpin STAT_ indexes):
  stats[STAT_CASH_PICKUP]  (0)  cash pickup flash
  stats[STAT_HEALTH]       (1)  health
  stats[STAT_AMMO]         (3)  ammo in mag
  stats[STAT_ARMOR1/2/3]  (4-6) per-location armor (head/body/legs)
  stats[STAT_ENDPIC]       (9)  end-of-demo fade
  stats[STAT_HELPICON]    (11)  notepad hint
  stats[STAT_CASH]        (16)  cash
  stats[STAT_PICKUP_COUNT](17)  pickup icon fade timer (0-255, NOT an item
                                 count -- see P_HUD.C ~line 1200: ramps
                                 255->0 over the last 1.5s of the 5.5s
                                 pickup message; used to alpha-fade the
                                 icon only, never drawn as text)
  stats[STAT_CLIP]        (18)  clip ammo
  stats[STAT_HUD_INV]     (20)  inventory bitmask (bat/coil/watch/...)
  stats[STAT_HUD_ENEMY_TALK]    (21) enemy talk type
  stats[STAT_HUD_SELF_TALK]     (22) self talk type
  stats[STAT_HUD_ENEMY_TALK_TIME](23) enemy talk time
  stats[STAT_HUD_SELF_TALK_TIME] (24) self talk time
  stats[STAT_FORCE_HUD]   (25)  force HUD
  stats[STAT_HUD_HIRE1]   (26)  hire guy 1 health / DM: TEAM1_SCORE
  stats[STAT_HUD_HIRE2]   (27)  hire guy 2 health / DM: TEAM2_SCORE
  stats[STAT_HUD_HIRE1_CMD](28) hire 1 command / DM: TEAM1_FLASH
  stats[STAT_HUD_HIRE2_CMD](29) hire 2 command / DM: TEAM2_FLASH
*/

#include "client.h"

void HUD_DrawNumber (int x, int y, int color, int width, int value, int *offsets);
void HUD_DrawNumberAlpha (int x, int y, int color, int width, int value, float alpha);
void DrawHUDString (char *string, int x, int y, int centerwidth, int _or);
void HUD_DrawNoteString (char *string, int x, int y, int centerwidth, int xormask);
void SCR_DrawRotatingModel (int x, int y, char *modelname, int width, int height);
void SCR_DrawCurrentKingpin (int x, int y, kp_clientinfo_t *ci, int width, int height);

extern cvar_t	*scr_hud;
extern cvar_t	*hudtalk, *hudguys;	// KP-PORT: cl_main.c

// Per-digit (dx, dy) offset PAIRS, consumed two ints per digit by
// HUD_DrawNumber (retail SCR_DrawField, kingpin.exe 0x00413AC0, which does
// DrawPicTransparent(off[0] + x, y + off[1], ...); off += 2; per digit).
//
// KP-PORT FIX (third ammo digit gets cut off): these
// three tables were mis-transcribed -- the leading (0,0) pair was dropped and
// the remaining values were shifted into the wrong slots, and the ammo table
// was sized for only TWO digits while its num caller passes width 3. A
// 3-digit ammo count therefore read offsets[4]/offsets[5] PAST THE END of a
// 4-int array and drew the third digit at a garbage position -- the reported
// missing digit. Retail builds them inline in SCR_ExecuteLayoutString
// (0x004144A0) as, literally:
//    anum : memset(v134,0,12); v134[3]=-3; v134[4]=0; v134[5]=-6;
//    wanum: memset(v132,0,12); v132[3]=-3;
//    cnum : memset(v135,0,12); v135[3]=3; v135[4]=0; v135[5]=6;
//                              v135[6]=0; v135[7]=9;
// i.e. dx is always 0 and each successive digit is nudged 3px further up
// (ammo/clip) or down (cash), giving Kingpin's staggered readouts.
static int	hud_big_offsets[8]  = { 0, 0,  0,  3,  0,  6,  0, 9 };
static int	hud_clip_offsets[4] = { 0, 0,  0, -3 };
static int	hud_ammo_offsets[6] = { 0, 0,  0, -3,  0, -6 };
// KP-PORT: hnum health, retail 0x004156DD..0x004156F5 (the port drew it flat)
static int	hud_health_offsets[6] = { 0, 0,  0,  3,  0,  6 };

/*
================
Kingpin_SCR_ExecuteLayoutString
================
*/
/*
================
KP_CashIconX

PATCH (community patch v1.21p12, P:sub_1100AAB6): the cash icon next to the
number, right-anchored with a 16 px step per missing digit (retail used fixed
640-space x 540/555/570/585)
================
*/
static float	kp_pica = 0.75f;	// PATCH: "pica" alpha for pic / picn
static int		kp_yi;

static int KP_CashIconX (int value, int off)
{
	int		digits = 1, v = value < 0 ? -value : value;

	while (v >= 10 && digits < 5)
	{
		v /= 10;
		digits++;
	}
	if (value < 0 && digits < 5)
		digits++;
	return 16 * (5 - digits) - off + viddef.width - 84;
}

void Kingpin_SCR_ExecuteLayoutString (char *s, qboolean hudmode)
{
	int		x = 0, y = 0;
	int		xl_save = 0;
	char	*token;
	int		value, i;
	float	xscale, yscale;
	float	clr[3];
	float	alpha;
	static cvar_t *kp_maxclients;

	xscale = viddef.width / 640.0f;
	yscale = viddef.height / 480.0f;

	// PATCH (community patch v1.21p12, "consistent HUD layout", the fmul
	// constants P:sub_1100A86F recomputes): the retail 640x480 positions
	// scaled by the screen size become fixed distances from the screen edges
	// (in the HUD's virtual screen, see hudsize), e.g. x 570 -> W-84.

	if (cls.state != ca_active || !cl.refresh_prepped || !s || !s[0])
		return;

	if (!kp_maxclients && Com_ServerState ())
		kp_maxclients = Cvar_Get ("maxclients", "0", 0);

	// KP-PORT: retail SCR_ExecuteLayoutString's opening gate
	// (0x4144A0: `if (stats[30] && !stats[9]) { dword_45D3DC = 8; return; }
	// if (dword_45D3DC) { --dword_45D3DC; return; }`). While the game sets
	// STAT_HIDE_HUD (cut scenes, level fades) no layout is drawn at all -- the
	// status bar AND any open layout such as the notepad -- and it stays hidden
	// for 8 more calls afterwards. The port never checked the stat, so the HUD
	// and notepad were drawn over cut scenes.
	{
		static int	kp_hud_hide_delay;

		if (cl.frame.playerstate.stats[STAT_HIDE_HUD] && !cl.frame.playerstate.stats[STAT_ENDPIC])
		{
			kp_hud_hide_delay = 8;
			return;
		}
		if (kp_hud_hide_delay)
		{
			kp_hud_hide_delay--;
			return;
		}
	}

	if (cl.frame.playerstate.stats[STAT_FORCE_HUD])
		hudmode = 2;

	kp_pica = 0.75f;	// PATCH (P:sub_1100FD89): per-layout picture alpha

	while (s)
	{
		token = COM_Parse (&s);
		if (!token[0])
			continue;

		// ---- PATCH (community patch v1.21p12, P:sub_1100FDA2): "more
		// efficient scoreboards" -- dt, yi, pica ----
		if (!strcmp (token, "dt"))
		{	// dt RGB clientnum text: the client's name (13 wide) then the text
			char	col[8], line[128], name[16], *p;
			int		cn, n;

			token = COM_Parse (&s);
			Q_strncpyz (col, token, sizeof(col));
			token = COM_Parse (&s);
			cn = atoi (token);
			token = COM_Parse (&s);
			name[0] = 0;
			if (cn >= 0 && cn < MAX_CLIENTS)
			{
				p = cl.configstrings[CS_PLAYERSKINS + cn];
				n = strchr (p, '\\') ? strchr (p, '\\') - p : (int)strlen (p);
				if (n > 13)
					n = 13;
				memcpy (name, p, n);
				name[n] = 0;
			}
			if (!name[0])
				Q_strlcpy (name, "(unknown)", sizeof(name));
			Com_sprintf (line, sizeof(line), "%-13s%s", name, token);
			for (i = 0; i < 3; i++)
				clr[i] = (col[i] >= '0' && col[i] <= '9') ? (col[i] - '0') * 0.1f : 1.0f;
			SCR_DrawStringOverload (x, y, line, clr);
			continue;
		}
		if (!strcmp (token, "yi"))
		{
			token = COM_Parse (&s);
			kp_yi = atoi (token);		// (stored; the patch's use is unclear)
			continue;
		}
		if (!strcmp (token, "pica"))
		{
			token = COM_Parse (&s);
			kp_pica = atoi (token) / 100.0f;
			continue;
		}

		// ---- positioning ----
		if (!strcmp (token, "xl"))
		{
			token = COM_Parse (&s);
			x = atoi (token);
			xl_save = x;
			continue;
		}
		if (!strcmp (token, "xr"))
		{
			token = COM_Parse (&s);
			x = viddef.width + atoi (token);
			xl_save = x;
			continue;
		}
		if (!strcmp (token, "xv"))
		{
			token = COM_Parse (&s);
			x = viddef.width/2 - 160 + atoi (token);
			xl_save = x;
			continue;
		}
		if (!strcmp (token, "xm"))
		{
			token = COM_Parse (&s);
			x = viddef.width/2 + atoi (token);
			xl_save = x;
			continue;
		}
		if (!strcmp (token, "yt"))
		{
			token = COM_Parse (&s);
			y = atoi (token);
			continue;
		}
		if (!strcmp (token, "yb"))
		{
			token = COM_Parse (&s);
			y = viddef.height + atoi (token);
			continue;
		}
		if (!strcmp (token, "yv"))
		{
			token = COM_Parse (&s);
			y = viddef.height/2 - 120 + atoi (token);
			continue;
		}
		if (!strcmp (token, "ym"))
		{
			token = COM_Parse (&s);
			x = viddef.height/2 + atoi (token);
			xl_save = x;
			continue;
		}

		// ---- Bagman: current kingpin portrait ----
		if (!strcmp (token, "leader"))
		{
			char	name[64];
			int		cnum;
			kp_clientinfo_t	*ci;

			token = COM_Parse (&s);
			cnum = atoi (token);
			if ((unsigned)cnum >= MAX_CLIENTS)
				Com_Error (ERR_DROP, "client >= MAX_CLIENTS");
			// retail 0x4144A0: the client's clientinfo record, or the base
			// record when its first part model is not loaded
			ci = &kp_clientinfos[cnum];
			if (!ci->part_models[0])
				ci = &kp_base_clientinfo;

			SCR_DrawCurrentKingpin (0, 0, ci, 2 * viddef.width / 3, viddef.height);

			Com_sprintf (name, sizeof(name), "Current Kingpin");
			clr[0] = 0.4f; clr[1] = 0.4f; clr[2] = 0.2f;
			SCR_DrawStringOverload (viddef.width/4 - 10 * (strlen(name) >> 1), 30, name, clr);

			Com_sprintf (name, sizeof(name), "%s", ci->name);	// retail: the record's name
			clr[0] = 1; clr[1] = 1; clr[2] = 1;
			SCR_DrawStringOverload (viddef.width/4 - 10 * (strlen(name) >> 1), viddef.height - 80, name, clr);
			continue;
		}

		// ---- DM scoreboard row ("ds color nameidx score ping time") ----
		if (!strcmp (token, "ds"))
		{
			char	str[64], nums[64];
			int		nameidx, score, ping, time;

			token = COM_Parse (&s);
			clr[0] = (token[0] - '0') * 0.1f;
			clr[1] = (token[1] - '0') * 0.1f;
			clr[2] = (token[2] - '0') * 0.1f;

			token = COM_Parse (&s);
			nameidx = atoi (token);
			str[0] = 0;
			if (nameidx != 999)
			{
				char	*slash;

				Q_strlcpy (str, cl.clientinfo[nameidx].name, sizeof(str));
				slash = strstr (str, "\\");
				if (slash)
					*slash = 0;
				else if (!str[0])
					Q_strlcpy (str, "(unknown)", sizeof(str));

				if ((int)strlen (str) > 13)
					str[13] = 0;
				else
					while ((int)strlen (str) < 13)
						Q_strlcat (str, " ", sizeof(str));
			}
			token = COM_Parse (&s); score = atoi (token);
			token = COM_Parse (&s); ping = atoi (token);
			token = COM_Parse (&s); time = atoi (token);
			Com_sprintf (nums, sizeof(nums), "%4i %4i %5i", score, ping, time);
			Q_strlcat (str, nums, sizeof(str));
			SCR_DrawStringOverload (x, y, str, clr);
			continue;
		}

		// ---- plain colored string ("dmstr color string") ----
		if (!strcmp (token, "dmstr"))
		{
			token = COM_Parse (&s);
			clr[0] = (token[0] - '1') * 0.1f;
			clr[1] = (token[1] - '1') * 0.1f;
			clr[2] = (token[2] - '1') * 0.1f;
			token = COM_Parse (&s);
			SCR_DrawStringOverload (x, y, token, clr);
			continue;
		}

		// ---- team icon ("teampic N") ----
		if (!strcmp (token, "teampic"))
		{
			char	picname[64];
			int		team;

			token = COM_Parse (&s);
			team = atoi (token);
			Com_sprintf (picname, sizeof(picname), "/pics/team%i_icon.tga", team);
			if (team == 1)
				re.DrawStretchPicAlpha (x, y + 20, 256, 512, picname, 0.2f);	// KP-PORT: retail alpha 0.2 (0x3E4CCCCD)
			else
				re.DrawStretchPicAlpha (x, y + 20, 256, 256, picname, 0.2f);
			x = xl_save;
			continue;
		}

		// ---- DM team scores ("teams") ----
		if (!strcmp (token, "teams"))
		{
			int		flash1, flash2, score1, score2;
			float	ty;

			ty = (int)(yscale * 260.0f) + (viddef.height - 480) * 0.25f;
			re.DrawPicTransparent (viddef.width - 37, (int)ty, "/pics/team1_icon.tga", 0.75f);
			// KP-PORT: retail 0x4144A0 -- flash 0: colour 1; flash 1: colour
			// 1, blinking; flash 2: colour 2/3 alternating (red)
			flash1 = cl.frame.playerstate.stats[STAT_TEAM1_FLASH];
			score1 = cl.frame.playerstate.stats[STAT_TEAM1_SCORE];
			if (flash1 != 1 || ((cl.time / 255) & 1))
				HUD_DrawNumber (viddef.width - 120, (int)(ty + 36),
					flash1 + (flash1 == 2 ? (cl.time / 255) & 1 : flash1 == 0), 5, score1, NULL);

			ty += 68;
			re.DrawPicTransparent (viddef.width - 37, (int)ty, "/pics/team2_icon.tga", 0.75f);
			flash2 = cl.frame.playerstate.stats[STAT_TEAM2_FLASH];
			score2 = cl.frame.playerstate.stats[STAT_TEAM2_SCORE];
			if (flash2 != 1 || ((cl.time / 255) & 1))
				HUD_DrawNumber (viddef.width - 120, (int)(ty + 12),
					flash2 + (flash2 == 2 ? (cl.time / 255) & 1 : flash2 == 0), 5, score2, NULL);
			x = xl_save;
			continue;
		}

		// ---- team score ("tscore team") ----
		if (!strcmp (token, "tscore"))
		{
			int		team, flash, score;

			token = COM_Parse (&s);
			team = atoi (token);
			// KP-PORT: retail 0x4144A0 -- team N: flash stats[27+N], score
			// stats[25+N] (team 1 = 28/26, team 2 = 29/27); colour as "teams"
			if (team < -25 || team > 4)
				continue;		// stay inside stats[] (retail does not check)
			flash = cl.frame.playerstate.stats[STAT_TEAM1_FLASH - 1 + team];
			score = cl.frame.playerstate.stats[STAT_TEAM1_SCORE - 1 + team];
			HUD_DrawNumber (x, y, flash + (flash == 2 ? (cl.time / 255) & 1 : flash == 0), 5, score, NULL);
			continue;
		}

		// ---- bagman cash ("bagcash") ----
		if (!strcmp (token, "bagcash"))
		{
			int		cash = cl.frame.playerstate.stats[STAT_BAGCASH];	// KP-PORT: retail reads stats[21]
			int		mx = 540;

			HUD_DrawNumber (viddef.width - 84, 50, 1, 4, cash, NULL);	// PATCH: 570,32
			mx = KP_CashIconX (cash, 0x28);	// PATCH (P:sub_1100AAB6)
			SCR_DrawRotatingModel (mx, 50, "models/pu_icon/money/money_lg.md2", 32, 32);
			continue;
		}

		// ---- DM client block ("client x y ...) ----
		if (!strcmp (token, "client"))
		{
			int		cnum, score, ping, time;
			char	*name;

			token = COM_Parse (&s);
			x = viddef.width/2 - 160 + atoi (token);
			token = COM_Parse (&s);
			y = viddef.height/2 - 120 + atoi (token);
			SCR_AddDirtyPoint (x, y);
			SCR_AddDirtyPoint (x + 159, y + 31);

			token = COM_Parse (&s); (void)atoi (token);	// icon index, unused by Kingpin
			token = COM_Parse (&s);
			cnum = atoi (token);
			if ((unsigned)cnum >= MAX_CLIENTS)
				Com_Error (ERR_DROP, "client >= MAX_CLIENTS");
			name = cl.clientinfo[cnum].name[0] ? cl.clientinfo[cnum].name : cl.clientinfo[0].name;
			token = COM_Parse (&s); score = atoi (token);
			token = COM_Parse (&s); ping = atoi (token);
			token = COM_Parse (&s); time = atoi (token);

			DrawAltString (x + 32, y, name);
			DrawString (x + 32, y + 8, "Score: ");
			DrawAltString (x + 88, y + 8, va ("%i", score));
			DrawString (x + 32, y + 16, va ("Ping:  %i", ping));
			DrawString (x + 32, y + 24, va ("Time:  %i", time));
			x = xl_save;
			continue;
		}

		// ---- Q2 CTF scoreboard line ("ctf x y client score ping") ----
		// KP-PORT: retail 0x4144A0 still has it (off_4510A8)
		if (!strcmp (token, "ctf"))
		{
			int		cnum, score, ping;
			char	line[64];

			token = COM_Parse (&s);
			x = viddef.width/2 - 160 + atoi (token);
			token = COM_Parse (&s);
			y = viddef.height/2 - 120 + atoi (token);
			SCR_AddDirtyPoint (x, y);
			SCR_AddDirtyPoint (x + 159, y + 31);

			token = COM_Parse (&s);
			cnum = atoi (token);
			if ((unsigned)cnum >= MAX_CLIENTS)
				Com_Error (ERR_DROP, "client >= MAX_CLIENTS");
			token = COM_Parse (&s); score = atoi (token);
			token = COM_Parse (&s); ping = atoi (token);
			if (ping > 999)
				ping = 999;
			Com_sprintf (line, sizeof(line), "%3d %3d %-12.12s", score, ping, cl.clientinfo[cnum].name);
			if (cnum == cl.playernum)
				DrawAltString (x, y, line);
			else
				DrawString (x, y, line);
			continue;
		}

		// ---- number from a stat ("num width stat") ----
		// KP-PORT: retail 0x4144A0 (off_451070), the Q2 token
		if (!strcmp (token, "num"))
		{
			int		width, index;

			token = COM_Parse (&s);
			width = atoi (token);
			token = COM_Parse (&s);
			index = atoi (token);
			if (index < 0 || index >= MAX_STATS)
				continue;		// retail reads past stats[] here
			HUD_DrawNumber (x, y, 0, width, cl.frame.playerstate.stats[index], NULL);
			continue;
		}

		// ---- pic from a stat ("pic N") ----
		// PATCH (community patch v1.21p12, P:sub_1100FDA2): fix for "the pic
		// HUD layout option does nothing" -- retail Kingpin's layout
		// interpreter had no handler for it. For stat N (8..31) the stat's
		// value indexes CS_IMAGES.
		if (!strcmp (token, "pic"))
		{
			int		stat, idx;

			token = COM_Parse (&s);
			stat = atoi (token);
			if (stat < 8 || stat >= MAX_STATS)
				continue;
			idx = cl.frame.playerstate.stats[stat];
			if (idx <= 0 || idx >= MAX_IMAGES || !cl.configstrings[CS_IMAGES + idx][0])
				continue;
			SCR_AddDirtyPoint (x, y);
			SCR_AddDirtyPoint (x + 23, y + 23);
			re.DrawPicTransparent (x, y, cl.configstrings[CS_IMAGES + idx], kp_pica);	// PATCH: pica
			continue;
		}

		// ---- pic by name with alpha ("picn name") ----
		if (!strcmp (token, "picn"))
		{
			token = COM_Parse (&s);
			SCR_AddDirtyPoint (x, y);
			SCR_AddDirtyPoint (x + 23, y + 23);
			re.DrawPicTransparent (x, y, token, kp_pica);	// PATCH: pica
			continue;
		}

		// ---- note ("picnote text") ----
		if (!strcmp (token, "picnote"))
		{
			x = -120 - (int)(xscale * -325.0f);
			xl_save = x;
			y = -160 - (int)(yscale * -300.0f);
			re.DrawPicTransparent (x, y, "/pics/note.tga", 0.5f);
			token = COM_Parse (&s);
			HUD_DrawNoteString (token, x + 16, y + 27, 0, 128);
			// KP-PORT: retail reads the note body with the 256-char
			// parser (sub_439589 == COM_Parse256), not COM_Parse -- log entries
			// longer than 128 characters (e.g. sr2's "Overheard conversation
			// between some Sewer Rats...") were cut off and crashed the port.
			token = COM_Parse256 (&s);
			HUD_DrawNoteString (token, x + 16, y + 75, 0, 128);
			continue;
		}

		// ---- health + per-location armor ("hnum") ----
		if (!strcmp (token, "hnum"))
		{
			int		health, armor_l, armor_b, armor_h;
			int		hx, hy;
			int		endpic = cl.frame.playerstate.stats[STAT_ENDPIC];

			// KP-PORT: retail 0x4144A0 -- the end-of-game fade (/pics/end.tga,
			// STAT_ENDPIC) is part of "hnum", i.e. of the status bar, and ends
			// the layout; it was drawn before any token of every layout
			if (endpic == 100)
			{
				re.DrawStretchPicAlpha (0, 0, viddef.width, viddef.height, "/pics/end.tga", 0);
				return;
			}
			if (endpic)
			{
				re.DrawStretchPicAlpha (0, 0, viddef.width, viddef.height, "/pics/end.tga", endpic * 0.1f);
				return;
			}

			health = cl.frame.playerstate.stats[STAT_HEALTH];
			// KP-PORT FIX (pants armor gives helmet
			// armor and vice versa): the game sets STAT_ARMOR1 from "Helmet
			// Armor" and STAT_ARMOR3 from "Legs Armor" (kpgame P_HUD.C), and
			// retail's hnum block (0x004144A0) draws the head from stats[4]
			// (word_134FC68) and the legs from stats[6] (word_134FC6C). The
			// port had the two swapped, so each pickup lit up the other part.
			armor_h = cl.frame.playerstate.stats[STAT_ARMOR1];
			armor_b = cl.frame.playerstate.stats[STAT_ARMOR2];
			armor_l = cl.frame.playerstate.stats[STAT_ARMOR3];

			hx = 90;						// PATCH: 63 * W/640
			hy = viddef.height - 60;		// PATCH: 448 * H/480

			// health number, blinking when low
			if (health <= 25)
			{
				if ((cl.time / 255) & 1)
					HUD_DrawNumber (hx, hy, 2, 3, health, hud_health_offsets);	// red
				else
					HUD_DrawNumber (hx, hy, 3, 3, health, hud_health_offsets);	// dark red
			}
			else
			{
				HUD_DrawNumber (hx, hy, 0, 3, health, hud_health_offsets);
			}

			// armor pics per location with damage state
			hx = 30;						// PATCH: 20 * W/640
			hy = viddef.height - 96;		// PATCH: 384 * H/480
			re.DrawPicTransparent (hx, hy, "/pics/armor.tga", 0.75f);

			// legs
			// PATCH (0x004157D0 / 0x004157F1): leg overlays at full alpha (0.75)
			if (armor_l > 1024) { re.DrawPicTransparent (hx, hy, "/pics/armor_hv_l.tga", 1.0f); armor_l -= 1024; }
			else if (armor_l)	  re.DrawPicTransparent (hx, hy, "/pics/armor_lt_l.tga", 1.0f);
			if (armor_l >= 75)	re.DrawPicTransparent (hx, hy, "/pics/armor_lg.tga", 1.0f);
			else if (armor_l >= 50)	re.DrawPicTransparent (hx, hy, "/pics/armor_ly.tga", 1.0f);
			else if (armor_l >= 25)	re.DrawPicTransparent (hx, hy, "/pics/armor_lr.tga", 1.0f);
			else if (armor_l) { if ((cl.time/255)&1) re.DrawPicTransparent (hx, hy, "/pics/armor_lr2.tga", 1.0f);
				else re.DrawPicTransparent (hx, hy, "/pics/armor_lr.tga", 1.0f); }
			HUD_DrawNumberAlpha ((int)xscale, 55 + (viddef.height - 96), 0, 3, armor_l, 0.5f);

			// body
			if (armor_b > 1024) { re.DrawPicTransparent (hx, hy, "/pics/armor_hv_b.tga", 1.0f); armor_b -= 1024; }
			else if (armor_b)	  re.DrawPicTransparent (hx, hy, "/pics/armor_lt_b.tga", 1.0f);
			if (armor_b >= 75)	re.DrawPicTransparent (hx, hy, "/pics/armor_bg.tga", 1.0f);
			else if (armor_b >= 50)	re.DrawPicTransparent (hx, hy, "/pics/armor_by.tga", 1.0f);
			else if (armor_b >= 25)	re.DrawPicTransparent (hx, hy, "/pics/armor_br.tga", 1.0f);
			else if (armor_b) { if ((cl.time/255)&1) re.DrawPicTransparent (hx, hy, "/pics/armor_br2.tga", 1.0f);
				else re.DrawPicTransparent (hx, hy, "/pics/armor_br.tga", 1.0f); }
			HUD_DrawNumberAlpha ((int)xscale, 35 + (viddef.height - 96), 0, 3, armor_b, 0.5f);

			// head
			if (armor_h > 1024) { re.DrawPicTransparent (hx, hy, "/pics/armor_hv_h.tga", 1.0f); armor_h -= 1024; }
			else if (armor_h)	  re.DrawPicTransparent (hx, hy, "/pics/armor_lt_h.tga", 1.0f);
			if (armor_h >= 75)	re.DrawPicTransparent (hx, hy, "/pics/armor_hg.tga", 1.0f);
			else if (armor_h >= 50)	re.DrawPicTransparent (hx, hy, "/pics/armor_hy.tga", 1.0f);
			else if (armor_h >= 25)	re.DrawPicTransparent (hx, hy, "/pics/armor_hr.tga", 1.0f);
			else if (armor_h) { if ((cl.time/255)&1) re.DrawPicTransparent (hx, hy, "/pics/armor_hr2.tga", 1.0f);
				else re.DrawPicTransparent (hx, hy, "/pics/armor_hr.tga", 1.0f); }
			HUD_DrawNumberAlpha ((int)xscale, 15 + (viddef.height - 96), 0, 3, armor_h, 0.5f);

			x = xl_save;
			y = viddef.height/2 - 120;	// retail resets y after the armor block
			continue;
		}

		// ---- frags ("frags") ----
		if (!strcmp (token, "frags"))
		{
			// KP-PORT: retail 0x4144A0 reads stats[16] (STAT_CASH), which the
			// game sets to the score in deathmatch (P_HUD.C), not STAT_FRAGS
			int		frags = cl.frame.playerstate.stats[STAT_CASH];

			if (frags < 0)
			{
				if ((cl.time / 255) & 1)
					HUD_DrawNumber (viddef.width - 84, 14, 2, 4, frags, hud_big_offsets);
				else
					HUD_DrawNumber (viddef.width - 84, 14, 3, 4, frags, hud_big_offsets);
			}
			else
			{
				HUD_DrawNumber (viddef.width - 84, 14, 1, 4, frags, hud_big_offsets);
			}
			x = xl_save;
			continue;
		}

		// ---- cash with burning money ("cnum") ----
		if (!strcmp (token, "cnum") && hudmode >= 2)
		{
			int		cash = cl.frame.playerstate.stats[STAT_CASH];
			int		help = cl.frame.playerstate.stats[STAT_HELPICON];
			int		mx;

			if (help)
			{
				alpha = help * 0.0025f;
				re.DrawPicTransparent ((int)(xscale * 630 - 40), (int)(yscale * 375), "/pics/h_notepad3.tga", alpha);
			}

			if ((unsigned)cash >= 10000)
			{
				// Kingpin: money burns over $10000
				re.DrawPicTransparent ((int)(xscale * 540), (int)(yscale * 3), "/pics/h_money.tga", 1.0f);
				re.DrawPicTransparent ((int)(((rand() & 7) - 4) * xscale + 625), (int)(((rand() & 0xF) - 64) * yscale), "/sprites/fire.tga", 0.5f);
				re.DrawPicTransparent ((int)(((rand() & 7) - 4) * xscale + 625), (int)(((rand() & 0xF) - 64) * yscale), "/sprites/fire.tga", 0.5f);
			}
			else
			{
				HUD_DrawNumber (viddef.width - 84, 14, 1, 4, cash, hud_big_offsets);
				// PATCH: anchored icon (P:sub_1100AAB6), y 3 -> 10 px, alpha 0.45 (0.25)
				mx = KP_CashIconX (cash, 0x30);
				re.DrawPicTransparent (mx, 10, "/pics/h_money.tga", 0.45f);
			}

			// inventory item icons (STAT_HUD_INV bitmask)
			{
				static struct { int bit; char *pic; } invpics[] = {
					{ 0x01, "/pics/h_bat.tga" }, { 0x02, "/pics/h_coil.tga" },
					{ 0x04, "/pics/h_watch.tga" }, { 0x08, "/pics/h_safedocs.tga" },
					{ 0x10, "/pics/h_fuse.tga" }, { 0x20, "/pics/h_valve.tga" },
					{ 0x40, "/pics/h_lizzyhead.tga" }, { 0x80, "/pics/h_bottle.tga" },
					{ 0x100, "/pics/h_oilcan.tga" }, { 0x200, "/pics/h_ticket.tga" },
				};
				int		inv = cl.frame.playerstate.stats[STAT_HUD_INV];
				int		ix = (int)(xscale * 600.0f);
				int		iy = (int)(yscale * 10.0f);
				int		step = (int)(yscale * 35.0f);
				int		w, h;

				for (i = 0; i < 10; i++)
				{
					if (!(inv & invpics[i].bit))
						continue;
					iy += step;
					re.DrawGetPicSize (&w, &h, invpics[i].pic);
					re.DrawStretchPicAlpha (ix, iy, (int)(w * 0.6f), (int)(h * 0.6f), invpics[i].pic, 0.75f);
				}
			}
			x = xl_save;
			continue;
		}

		// ---- hire guys (SP) ----
		// KP-PORT: retail gates the hire icons on the hudguys cvar
		// KP-PORT: retail draws each hired guy on its own (hire2 also without
		// hire1), blinks command 3 on serverframe & 2, and leaves x,y at 514,417
		if (!strcmp (token, "hire") && hudguys && hudguys->value)
		{
			int		h1 = cl.frame.playerstate.stats[STAT_HUD_HIRE1];
			int		h1cmd = cl.frame.playerstate.stats[STAT_HUD_HIRE1_CMD];
			int		h2 = cl.frame.playerstate.stats[STAT_HUD_HIRE2];
			int		h2cmd = cl.frame.playerstate.stats[STAT_HUD_HIRE2_CMD];
			char	picname[64];

			if (h1)
			{
				Com_sprintf (picname, sizeof(picname), "/pics/h_man%02d.tga", h1 == 100 ? 100 : (h1 / 10) * 10);
				re.DrawPicTransparent ((int)(xscale * 482), (int)(yscale * 417), picname, 0.8f);
				if (h1cmd == 1 || (h1cmd == 3 && (cl.frame.serverframe & 2)))
					re.DrawPicTransparent ((int)(xscale * 482), (int)(yscale * 417), "/pics/h_man_at.tga", 0.8f);
				else if (h1cmd == 2)
					re.DrawPicTransparent ((int)(xscale * 482), (int)(yscale * 417), "/pics/h_man_hold.tga", 0.8f);
			}
			if (h2)
			{
				Com_sprintf (picname, sizeof(picname), "/pics/h_man%02d.tga", h2 == 100 ? 100 : (h2 / 10) * 10);
				re.DrawPicTransparent ((int)(xscale * 514), (int)(yscale * 417), picname, 0.8f);
				if (h2cmd == 1 || (h2cmd == 3 && (cl.frame.serverframe & 2)))
					re.DrawPicTransparent ((int)(xscale * 514), (int)(yscale * 417), "/pics/h_man_at.tga", 0.8f);
				else if (h2cmd == 2)
					re.DrawPicTransparent ((int)(xscale * 514), (int)(yscale * 417), "/pics/h_man_hold.tga", 0.8f);
			}
			x = xl_save = 514;
			y = 417;
			continue;
		}

		// ---- talk prompts (SP only) ----
		// KP-PORT: rewritten from retail SCR_ExecuteLayoutString 0x4144A0.
		//  * gated on the hudtalk cvar (Options "talk icons"), as in retail;
		//  * four enemy head sets: 1 pos, 2 negx, 3 neg (head_neg1-3 were never
		//    drawn: type 3 had been merged into the negx set), 4 posq;
		//  * animation phase (serverframe >> 1) % 6 ping-pongs base,1,2,3,2,1
		//    (was cls.realtime/255 with a missing frame at phase 4);
		//  * the self "neg" icon uses the self alpha (was the enemy alpha).
		if (!strcmp (token, "talk") && hudtalk && hudtalk->value
			&& (!Com_ServerState () || (kp_maxclients && (int)kp_maxclients->value == 1)))
		{
			static char *talkset[5][4] = {
				{ NULL, NULL, NULL, NULL },
				{ "/pics/head_pos.tga",  "/pics/head_pos1.tga",  "/pics/head_pos2.tga",  "/pics/head_pos3.tga" },
				{ "/pics/head_negx.tga", "/pics/head_negx1.tga", "/pics/head_negx2.tga", "/pics/head_negx3.tga" },
				{ "/pics/head_neg.tga",  "/pics/head_neg1.tga",  "/pics/head_neg2.tga",  "/pics/head_neg3.tga" },
				{ "/pics/head_posq.tga", "/pics/head_posq1.tga", "/pics/head_posq2.tga", "/pics/head_posq3.tga" } };
			static int	phaseframe[6] = { 0, 1, 2, 3, 2, 1 };
			int		etype = cl.frame.playerstate.stats[STAT_HUD_ENEMY_TALK];
			int		stype = cl.frame.playerstate.stats[STAT_HUD_SELF_TALK];
			int		etime = cl.frame.playerstate.stats[STAT_HUD_ENEMY_TALK_TIME];
			int		stime = cl.frame.playerstate.stats[STAT_HUD_SELF_TALK_TIME];
			int		phase = phaseframe[(cl.frame.serverframe >> 1) % 6];
			float	talpha = 1.0f;

			if (etype >= 1 && etype <= 4)
			{
				talpha = etime * (1.0f/255.0f) * 0.6f;
				re.DrawPicTransparent ((int)(xscale * 168), (int)(yscale * 438), talkset[etype][phase], talpha);
			}
			if (stype)
			{
				talpha = stime * (1.0f/255.0f);
				switch (stype)
				{
				case 1: case 8:
					re.DrawPicTransparent ((int)(xscale * 118), (int)(yscale * 438), "/pics/pos.tga", talpha);
					re.DrawPicTransparent ((int)(xscale * 118), (int)(yscale * 438), "/pics/head.tga", talpha * 0.5f);
					break;
				case 3: case 7:
					re.DrawPicTransparent ((int)(xscale * 118), (int)(yscale * 436), "/pics/neg.tga", talpha);
					re.DrawPicTransparent ((int)(xscale * 118), (int)(yscale * 438), "/pics/head.tga", talpha * 0.5f);
					break;
				case 5:
					re.DrawPicTransparent ((int)(xscale * 118), (int)(yscale * 438), "/pics/neutral.tga", talpha);
					re.DrawPicTransparent ((int)(xscale * 118), (int)(yscale * 438), "/pics/head.tga", talpha * 0.5f);
					break;
				case 9:
					re.DrawPicTransparent ((int)(xscale * 118), (int)(yscale * 438), "/pics/head.tga", talpha * 0.5f);
					break;
				}
			}
			continue;
		}

		// ---- ammo number + weapon pic ("anum") ----
		if (!strcmp (token, "anum"))
		{
			int		ammo = cl.frame.playerstate.stats[STAT_AMMO];

			if (ammo >= 0)
			{
				int		picidx;
				char	*picname;

				x = viddef.width - 100;		// PATCH: 562 * W/640
				xl_save = x;
				y = viddef.height - 40;		// PATCH: 453 * H/480
				if (ammo <= 5)
				{
					if ((cl.time / 255) & 1)
						HUD_DrawNumber (x, y, 2, 3, ammo, hud_ammo_offsets);
					else
						HUD_DrawNumber (x, y, 3, 3, ammo, hud_ammo_offsets);
				}
				else
				{
					HUD_DrawNumber (x, y, 0, 3, ammo, hud_ammo_offsets);
				}

				token = COM_Parse (&s);
				picidx = cl.frame.playerstate.stats[atoi(token)];
				if ((unsigned)picidx >= MAX_IMAGES)
					continue;	// was Com_Error; Kingpin HUD port safety
				picname = cl.configstrings[CS_IMAGES + picidx];
				if (picname && picname[0])
				{
					int		w, h;

					re.DrawGetPicSize (&w, &h, picname);
					re.DrawStretchPicAlpha (viddef.width - 45, viddef.height - 50,	// PATCH: 606, 438
						(int)(w * 0.75f), (int)(h * 0.75f), picname, 0.75f);
				}
			}
			x = xl_save;
			continue;
		}

		// ---- clip ammo ("wanum") ----
		if (!strcmp (token, "wanum"))
		{
			int		clip = cl.frame.playerstate.stats[STAT_CLIP];

			if (clip >= 0)
			{
				if (clip <= 1)
				{
					if ((cl.time / 255) & 1)
						HUD_DrawNumber (viddef.width - 52, viddef.height - 85, 2, 2, clip, hud_clip_offsets);
					else
						HUD_DrawNumber (viddef.width - 52, viddef.height - 85, 3, 2, clip, hud_clip_offsets);
				}
				else
				{
					HUD_DrawNumber (viddef.width - 52, viddef.height - 85, 0, 2, clip, hud_clip_offsets);
				}
			}
			x = xl_save;
			continue;
		}

		// ---- pickup icon + count ("stat_string") ----
		if (!strcmp (token, "stat_string"))
		{
			int		statidx, picidx;
			char	*picname;

			token = COM_Parse (&s);
			statidx = atoi (token);
			if ((unsigned)statidx >= 0xC20)
				Com_Error (ERR_DROP, "Bad stat_string index");
			if ((unsigned)cl.frame.playerstate.stats[statidx] >= 0xC20)
				Com_Error (ERR_DROP, "Bad stat_string index");

			token = COM_Parse (&s);
			picidx = cl.frame.playerstate.stats[atoi(token)];
			if ((unsigned)picidx >= MAX_IMAGES)
				continue;
			picname = cl.configstrings[CS_IMAGES + picidx];
			if (picname && picname[0])
			{
				int		w, h, px, py;
				int		amount = cl.frame.playerstate.stats[0];	// STAT_CASH_PICKUP
				static int	pickup_offsets[8] = { 0, 0, 0, 0, 0, 0, 0, 2 };	// retail dword_45D3E4

				re.DrawGetPicSize (&w, &h, picname);
				alpha = cl.frame.playerstate.stats[STAT_PICKUP_COUNT] * (1.0f/255.0f);
				// PATCH (community patch v1.21p12, P:sub_1100FFEE): the icon is
				// drawn at its native size (retail x0.8), centred, kept on
				// screen, and moved 20 right when a cash amount is shown; the
				// amount (stats[0], drawn by retail at 335,445 at full
				// opacity) now fades with the icon -- fix for "after picking
				// up cash, the amount display does not fade-out with the cash
				// icon". The port had lost the amount altogether.
				py = (int)(yscale * 438);
				if (py > viddef.height - h)
					py = viddef.height - h;
				px = (viddef.width - w) / 2;
				if (amount)
					px += 20;
				re.DrawPicTransparent (px, py, picname, alpha);
				if (amount)
				{
					extern float hud_digit_alpha;

					hud_digit_alpha = alpha;
					HUD_DrawNumber (px - 52, py + (h - 20) / 2, 1, 3, amount, pickup_offsets);
					hud_digit_alpha = 0.75f;
				}
			}
			x = xl_save;
			continue;
		}

		// ---- strings ----
		if (!strcmp (token, "cstring"))
		{
			token = COM_Parse (&s);
			DrawHUDString (token, x, y, 320, 0);
			continue;
		}
		if (!strcmp (token, "string"))
		{
			token = COM_Parse (&s);
			DrawString (x, y, token);
			continue;
		}
		if (!strcmp (token, "cstring2"))
		{
			token = COM_Parse (&s);
			DrawHUDString (token, x, y, 320, 128);
			continue;
		}
		if (!strcmp (token, "string2"))
		{
			token = COM_Parse (&s);
			DrawAltString (x, y, token);
			continue;
		}

		// ---- conditional ----
		if (!strcmp (token, "if"))
		{
			token = COM_Parse (&s);
			if (cl.frame.playerstate.stats[atoi(token)])
				continue;
			// skip to endif
			if (!s)
				return;
			while (strcmp (token, "endif"))
			{
				token = COM_Parse (&s);
				if (!s)
					return;
			}
			continue;
		}

		// unknown token: skip (retail does the same — falls to next token)
		x = xl_save;
	}
}

/*
================
Kingpin_SCR_DrawLayout (retail SCR_DrawLayout @ 0x417170)
================
*/
void Kingpin_SCR_DrawLayout (void)
{
	if (cl.frame.playerstate.stats[STAT_LAYOUTS])
		Kingpin_SCR_ExecuteLayoutString (cl.configstrings[CS_STATUSBAR], scr_hud ? (int)scr_hud->value : 0);
}
