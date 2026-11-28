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

typedef struct
{
	byte	*data;
	int		count;
} cblock_t;

typedef struct
{
	qboolean	restart_sound;
	int		s_rate;
	int		s_width;
	int		s_channels;

	int		width;
	int		height;
	byte	*pic;
	byte	*pic_pending;

	// order 1 huffman stuff
	int		*hnodes1;	// [256][256][2];
	int		numhnodes1[256];

	int		h_used[512];
	int		h_count[512];
} cinematics_t;

cinematics_t	cin;

// KP-PORT (menu submenus + splash screen): holds
// the pics/ path of a genuine Kingpin ".tga" full-screen "picture"
// cinematic (SV_Map's ss_pic .tga case -- see the real retail default.cfg
// alias "d1 = demomap logo.tga", the game's actual boot splash) while one
// is active. Empty when no .tga picture is playing. See SCR_PlayCinematic
// and SCR_DrawCinematic below for the real root-cause fix this supports.
static char cin_pic_name[MAX_QPATH];

/*
=================================================================

PCX LOADING

=================================================================
*/


/*
==============
SCR_LoadPCX
==============
*/
void SCR_LoadPCX (char *filename, byte **pic, byte **palette, int *width, int *height)
{
	byte	*raw;
	pcx_t	*pcx;
	int		x, y;
	int		len;
	int		dataByte, runLength;
	byte	*out, *pix;

	*pic = NULL;

	//
	// load the file
	//
	len = FS_LoadFile (filename, (void **)&raw);
	if (!raw)
		return;	// Com_Printf ("Bad pcx file %s\n", filename);

	//
	// parse the PCX file
	//
	pcx = (pcx_t *)raw;
	raw = &pcx->data;

	if (pcx->manufacturer != 0x0a
		|| pcx->version != 5
		|| pcx->encoding != 1
		|| pcx->bits_per_pixel != 8
		|| pcx->xmax >= 640
		|| pcx->ymax >= 480)
	{
		Com_Printf ("Bad pcx file %s\n", filename);
		return;
	}

	out = Z_Malloc ( (pcx->ymax+1) * (pcx->xmax+1) );

	*pic = out;

	pix = out;

	if (palette)
	{
		*palette = Z_Malloc(768);
		memcpy (*palette, (byte *)pcx + len - 768, 768);
	}

	if (width)
		*width = pcx->xmax+1;
	if (height)
		*height = pcx->ymax+1;

	for (y=0 ; y<=pcx->ymax ; y++, pix += pcx->xmax+1)
	{
		for (x=0 ; x<=pcx->xmax ; )
		{
			dataByte = *raw++;

			if((dataByte & 0xC0) == 0xC0)
			{
				runLength = dataByte & 0x3F;
				dataByte = *raw++;
			}
			else
				runLength = 1;

			while(runLength-- > 0)
				pix[x++] = dataByte;
		}

	}

	if ( raw - (byte *)pcx > len)
	{
		Com_Printf ("PCX file %s was malformed", filename);
		Z_Free (*pic);
		*pic = NULL;
	}

	FS_FreeFile (pcx);
}

//=============================================================

/*
==================
SCR_StopCinematic
==================
*/
void SCR_StopCinematic (void)
{
	cl.cinematictime = 0;	// done
	// KP-PORT (menu splash screen): reset the .tga
	// picture-cinematic state too, see cin_pic_name above.
	cin_pic_name[0] = 0;
	if (cin.pic)
	{
		Z_Free (cin.pic);
		cin.pic = NULL;
	}
	if (cin.pic_pending)
	{
		Z_Free (cin.pic_pending);
		cin.pic_pending = NULL;
	}
	if (cl.cinematicpalette_active)
	{
		re.CinematicSetPalette(NULL);
		cl.cinematicpalette_active = false;
	}
	if (cl.cinematic_file)
	{
		fclose (cl.cinematic_file);
		cl.cinematic_file = NULL;
	}
	if (cin.hnodes1)
	{
		Z_Free (cin.hnodes1);
		cin.hnodes1 = NULL;
	}

	// switch back down to 11 khz sound if necessary
	if (cin.restart_sound)
	{
		cin.restart_sound = false;
		CL_Snd_Restart_f ();
	}

}

/*
====================
SCR_FinishCinematic

Called when either the cinematic completes, or it is aborted
====================
*/
void SCR_FinishCinematic (void)
{
	// tell the server to advance to the next map / cinematic
	MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
	SZ_Print (&cls.netchan.message, va("nextserver %i\n", cl.servercount));
}

//==========================================================================

/*
==================
SmallestNode1
==================
*/
int	SmallestNode1 (int numhnodes)
{
	int		i;
	int		best, bestnode;

	best = 99999999;
	bestnode = -1;
	for (i=0 ; i<numhnodes ; i++)
	{
		if (cin.h_used[i])
			continue;
		if (!cin.h_count[i])
			continue;
		if (cin.h_count[i] < best)
		{
			best = cin.h_count[i];
			bestnode = i;
		}
	}

	if (bestnode == -1)
		return -1;

	cin.h_used[bestnode] = true;
	return bestnode;
}


/*
==================
Huff1TableInit

Reads the 64k counts table and initializes the node trees
==================
*/
void Huff1TableInit (void)
{
	int		prev;
	int		j;
	int		*node, *nodebase;
	byte	counts[256];
	int		numhnodes;

	cin.hnodes1 = Z_Malloc (256*256*2*4);
	memset (cin.hnodes1, 0, 256*256*2*4);

	for (prev=0 ; prev<256 ; prev++)
	{
		memset (cin.h_count,0,sizeof(cin.h_count));
		memset (cin.h_used,0,sizeof(cin.h_used));

		// read a row of counts
		FS_Read (counts, sizeof(counts), cl.cinematic_file);
		for (j=0 ; j<256 ; j++)
			cin.h_count[j] = counts[j];

		// build the nodes
		numhnodes = 256;
		nodebase = cin.hnodes1 + prev*256*2;

		while (numhnodes != 511)
		{
			node = nodebase + (numhnodes-256)*2;

			// pick two lowest counts
			node[0] = SmallestNode1 (numhnodes);
			if (node[0] == -1)
				break;	// no more

			node[1] = SmallestNode1 (numhnodes);
			if (node[1] == -1)
				break;

			cin.h_count[numhnodes] = cin.h_count[node[0]] + cin.h_count[node[1]];
			numhnodes++;
		}

		cin.numhnodes1[prev] = numhnodes-1;
	}
}

/*
==================
Huff1Decompress
==================
*/
cblock_t Huff1Decompress (cblock_t in)
{
	byte		*input;
	byte		*out_p;
	int			nodenum;
	int			count;
	cblock_t	out;
	int			inbyte;
	int			*hnodes, *hnodesbase;
//int		i;

	// get decompressed count
	count = in.data[0] + (in.data[1]<<8) + (in.data[2]<<16) + (in.data[3]<<24);
	input = in.data + 4;
	out_p = out.data = Z_Malloc (count);

	// read bits

	hnodesbase = cin.hnodes1 - 256*2;	// nodes 0-255 aren't stored

	hnodes = hnodesbase;
	nodenum = cin.numhnodes1[0];
	while (count)
	{
		inbyte = *input++;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
		//-----------
		if (nodenum < 256)
		{
			hnodes = hnodesbase + (nodenum<<9);
			*out_p++ = nodenum;
			if (!--count)
				break;
			nodenum = cin.numhnodes1[nodenum];
		}
		nodenum = hnodes[nodenum*2 + (inbyte&1)];
		inbyte >>=1;
	}

	if (input - in.data != in.count && input - in.data != in.count+1)
	{
		Com_Printf ("Decompression overread by %i", (input - in.data) - in.count);
	}
	out.count = out_p - out.data;

	return out;
}

/*
==================
SCR_ReadNextFrame
==================
*/
byte *SCR_ReadNextFrame (void)
{
	int		r;
	int		command;
	byte	samples[22050/14*4];
	byte	compressed[0x20000];
	int		size;
	byte	*pic;
	cblock_t	in, huf1;
	int		start, end, count;

	// read the next frame
	r = fread (&command, 4, 1, cl.cinematic_file);
	if (r == 0)		// we'll give it one more chance
		r = fread (&command, 4, 1, cl.cinematic_file);

	if (r != 1)
		return NULL;
	command = LittleLong(command);
	if (command == 2)
		return NULL;	// last frame marker

	if (command == 1)
	{	// read palette
		FS_Read (cl.cinematicpalette, sizeof(cl.cinematicpalette), cl.cinematic_file);
		cl.cinematicpalette_active=0;	// dubious....  exposes an edge case
	}

	// decompress the next frame
	FS_Read (&size, 4, cl.cinematic_file);
	size = LittleLong(size);
	if (size > sizeof(compressed) || size < 1)
		Com_Error (ERR_DROP, "Bad compressed frame size");
	FS_Read (compressed, size, cl.cinematic_file);

	// read sound
	start = cl.cinematicframe*cin.s_rate/14;
	end = (cl.cinematicframe+1)*cin.s_rate/14;
	count = end - start;

	FS_Read (samples, count*cin.s_width*cin.s_channels, cl.cinematic_file);

	S_RawSamples (count, cin.s_rate, cin.s_width, cin.s_channels, samples);

	in.data = compressed;
	in.count = size;

	huf1 = Huff1Decompress (in);

	pic = huf1.data;

	cl.cinematicframe++;

	return pic;
}


/*
==================
SCR_RunCinematic

==================
*/
void SCR_RunCinematic (void)
{
	int		frame;

	if (cl.cinematictime <= 0)
	{
		SCR_StopCinematic ();
		return;
	}

	if (cl.cinematicframe == -1)
		return;		// static image

	if (cls.key_dest != key_game)
	{	// pause if menu or console is up
		cl.cinematictime = cls.realtime - cl.cinematicframe*1000/14;
		return;
	}

	frame = (cls.realtime - cl.cinematictime)*14.0/1000;
	if (frame <= cl.cinematicframe)
		return;
	if (frame > cl.cinematicframe+1)
	{
		Com_Printf ("Dropped frame: %i > %i\n", frame, cl.cinematicframe+1);
		cl.cinematictime = cls.realtime - cl.cinematicframe*1000/14;
	}
	if (cin.pic)
		Z_Free (cin.pic);
	cin.pic = cin.pic_pending;
	cin.pic_pending = NULL;
	cin.pic_pending = SCR_ReadNextFrame ();
	if (!cin.pic_pending)
	{
		SCR_StopCinematic ();
		SCR_FinishCinematic ();
		cl.cinematictime = 1;	// hack to get the black screen behind loading
		SCR_BeginLoadingPlaque ();
		cl.cinematictime = 0;
		return;
	}
}

/*
==================
SCR_DrawCinematic

Returns true if a cinematic is active, meaning the view rendering
should be skipped
==================
*/
qboolean SCR_DrawCinematic (void)
{
	if (cl.cinematictime <= 0)
	{
		return false;
	}

	if (cls.key_dest == key_menu)
	{	// blank screen and pause if menu is up
		re.CinematicSetPalette(NULL);
		cl.cinematicpalette_active = false;
		return true;
	}

	// KP-PORT (menu submenus + splash screen):
	// a genuine Kingpin .tga "picture" cinematic is a normal truecolor
	// renderer image (cin_pic_name, set by SCR_PlayCinematic's .tga
	// branch above) -- draw it directly and skip the legacy 8-bit
	// palette/raw-frame pipeline below entirely, which only applies to
	// real .cin/.pcx assets and would otherwise read cl.cinematicpalette
	// uninitialized for this case.
	// KP-PORT: retail SCR_DrawCinematic 0x4023E0 -- "credits.tga" (the
	// target_changelevel at the end of kpcut7) is not drawn as a picture:
	// black, M_Menu_Main_f, M_Menu_Credits_f (0x42E1F0). Retail stays
	// connected to the ss_pic server with the cinematic running, so leaving
	// the menus (Esc from the credits, Esc from the main menu) started the
	// credits again, over and over. Disconnect first (and shut the local
	// server down, as the "disconnect" command does), then open the menus.
	if (!strcmp (cin_pic_name, "/pics/credits.tga"))
	{
		re.DrawFillAlpha (0, 0, viddef.width, viddef.height, 0, 0, 0, 1.0f);
		cin_pic_name[0] = 0;
		CL_Disconnect ();		// clears the cinematic, forces the menus off
		if (Com_ServerState ())
			SV_Shutdown ("Server quit\n", false);
		M_Menu_Main_f ();
		{
			extern void M_Menu_Credits_f (void);
			M_Menu_Credits_f ();
		}
		return true;
	}

	if (cin_pic_name[0])
	{
		// KP-PORT (splash fade + submenu dimming/
		// positioning): real retail draw algorithm, decompiled from
		// kingpin.exe's sub_4023E0 (the function
		// SCR_UpdateScreen's real decompile, 004174F0_SCR_UpdateScreen.c,
		// calls in place of this port's SCR_DrawCinematic for exactly this
		// "cinematictime > 0, not console/menu, .tga picture active" case --
		// same call site this port's cin_pic_name branch already occupies).
		// Retail does NOT alpha-blend the picture itself: it draws the
		// picture at full opacity every frame via a plain DrawStretchPic,
		// then layers a fullscreen BLACK re.DrawFillAlpha quad on top whose
		// alpha ramps 1.0->0.0 over the first 3000ms (fade in), sits at 0.0
		// for the middle 3000ms (hold), and ramps 0.0->1.0 over the last
		// 3000ms (fade out) of the 9000ms window SCR_PlayCinematic's .tga
		// branch now sets (cl.cinematictime = cls.realtime + 9000, see
		// above). Once the deadline passes, retail's real function itself
		// draws solid black and calls M_Menu_Main_f() -- ported directly,
		// not left to a separate mechanism, since that is exactly what the
		// decompile shows:
		//
		//   else if (cinematictime >= cls_realtime) {
		//     v0 = (double)(cinematictime - cls_realtime);
		//     if (v0 <= 6000.0) v1 = (v0 >= 3000.0) ? 0.0 : 1.0 - v0*0.000333;
		//     else               v1 = (v0 - 6000.0) * 0.000333;
		//     DrawStretchPic(...); re_DrawFillAlpha(..., v1);
		//   } else {
		//     re_DrawFillAlpha(..., 1.0); M_Menu_Main_f();
		//   }
		//
		// (the function's "/pics/credits.tga" branch is handled above)
		float remaining = (float)(cl.cinematictime - cls.realtime);

		if (remaining >= 0.0f)
		{
			float blackAlpha;

			if (remaining <= 6000.0f)
				blackAlpha = (remaining >= 3000.0f) ? 0.0f : (1.0f - remaining * 0.000333f);
			else
				blackAlpha = (remaining - 6000.0f) * 0.000333f;

			re.DrawStretchPic (0, 0, viddef.width, viddef.height, cin_pic_name);
			re.DrawFillAlpha (0, 0, viddef.width, viddef.height, 0, 0, 0, blackAlpha);
		}
		else
		{
			// KP-PORT: retail keeps the picture "playing" (cinematictime and
			// the name stay set): the main menu is forced over black, and
			// closing it brings it back, until a new game/map clears it
			re.DrawFillAlpha (0, 0, viddef.width, viddef.height, 0, 0, 0, 1.0f);
			M_Menu_Main_f ();
		}

		return true;
	}

	if (!cl.cinematicpalette_active)
	{
		re.CinematicSetPalette(cl.cinematicpalette);
		cl.cinematicpalette_active = true;
	}

	if (!cin.pic)
		return true;

	re.DrawStretchRaw (0, 0, viddef.width, viddef.height,
		cin.width, cin.height, cin.pic);

	return true;
}

/*
==================
SCR_PlayCinematic

==================
*/
void SCR_PlayCinematic (char *arg)
{
	int		width, height;
	byte	*palette;
	char	name[MAX_OSPATH], *dot;
	int		old_khz;

	// make sure CD isn't playing music
	CDAudio_Stop();

	cl.cinematicframe = 0;
	dot = strstr (arg, ".");
	if (dot && !strcmp (dot, ".pcx"))
	{	// static pcx image
		Com_sprintf (name, sizeof(name), "pics/%s", arg);
		SCR_LoadPCX (name, &cin.pic, &palette, &cin.width, &cin.height);
		cl.cinematicframe = -1;
		cl.cinematictime = 1;
		SCR_EndLoadingPlaque ();
		// KP-PORT: retail 0x402530 sets ca_active only for a .cin video;
		// for a .pcx or .tga picture the client stays connected
		if (!cin.pic)
		{
			Com_Printf ("%s not found.\n", name);
			cl.cinematictime = 0;
		}
		else
		{
			memcpy (cl.cinematicpalette, palette, sizeof(cl.cinematicpalette));
			Z_Free (palette);
		}
		return;
	}

	// KP-PORT (menu submenus + splash screen):
	// genuine Kingpin SDK extension -- server/sv_init.c's SV_Map already
	// recognizes ".tga" as a real fullscreen-picture map type (its own
	// pre-existing "Kingpin: TGA fullscreen pictures (logo screen)"
	// comment), used for the real retail boot splash (default.cfg's
	// "d1 = demomap logo.tga" alias, confirmed via a direct Pak0.pak
	// extraction). Before this fix, ".tga" had no dedicated
	// branch here and fell through to the generic .cin binary-video path
	// below, which hardcodes a "video/" search prefix -- but the real
	// asset lives at pics/logo.tga (also confirmed via a direct pak
	// scan), not video/logo.tga, so the file was never found
	// (live-confirmed: "FindFile: can't find video/logo.tga" in
	// kp_engine.log on every boot) and the screen stayed on the raw GL
	// clear color (a flat gray) forever, since SCR_PlayCinematic's
	// file-not-found fallback silently no-ops rather than erroring.
	// pics/logo.tga is an ordinary truecolor renderer image (same as
	// e.g. pics/backround.tga, already drawn via re.DrawStretchPic by
	// M_Main_Draw) -- not an 8-bit indexed .cin/.pcx frame -- so this
	// draws it with the normal image path (see SCR_DrawCinematic below)
	// instead of forcing it through the legacy palette/raw-frame
	// pipeline the rest of this file uses for real .cin/.pcx assets.
	if (dot && !strcmp (dot, ".tga"))
	{
		Com_sprintf (cin_pic_name, sizeof(cin_pic_name), "/pics/%s", arg);
		cl.cinematicframe = -1;
		// KP-PORT (splash fade + submenu dimming/
		// positioning): retail's real SCR_PlayCinematic (kingpin.exe
		// sub_402530 @ 0x402530) sets
		// "cinematictime = cls_realtime + 9000" for the .tga branch, NOT a
		// flat "= 1" -- a real 9000ms deadline the real draw routine
		// (sub_4023E0, see SCR_DrawCinematic below) measures against to
		// drive a fade-in/hold/fade-out, then auto-transitions to the main
		// menu once it passes. It replaces a flat "= 1" from the first
		// .tga-branch fix, made before the timed fade was found.
		cl.cinematictime = cls.realtime + 9000;
		SCR_EndLoadingPlaque ();
		// KP-PORT: as retail 0x402530, no ca_active and no check that the
		// picture exists (the draw shows black for a missing one)
		return;
	}

	Com_sprintf (name, sizeof(name), "video/%s", arg);
	FS_FOpenFile (name, &cl.cinematic_file);
	if (!cl.cinematic_file)
	{
//		Com_Error (ERR_DROP, "Cinematic %s not found.\n", name);
		SCR_FinishCinematic ();
		cl.cinematictime = 0;	// done
		return;
	}

	SCR_EndLoadingPlaque ();

	cls.state = ca_active;

	FS_Read (&width, 4, cl.cinematic_file);
	FS_Read (&height, 4, cl.cinematic_file);
	cin.width = LittleLong(width);
	cin.height = LittleLong(height);

	FS_Read (&cin.s_rate, 4, cl.cinematic_file);
	cin.s_rate = LittleLong(cin.s_rate);
	FS_Read (&cin.s_width, 4, cl.cinematic_file);
	cin.s_width = LittleLong(cin.s_width);
	FS_Read (&cin.s_channels, 4, cl.cinematic_file);
	cin.s_channels = LittleLong(cin.s_channels);

	Huff1TableInit ();

	// switch up to 22 khz sound if necessary
	old_khz = Cvar_VariableValue ("s_khz");
	if (old_khz != cin.s_rate/1000)
	{
		cin.restart_sound = true;
		Cvar_SetValue ("s_khz", cin.s_rate/1000);
		CL_Snd_Restart_f ();
		Cvar_SetValue ("s_khz", old_khz);
	}

	cl.cinematicframe = 0;
	cin.pic = SCR_ReadNextFrame ();
	cl.cinematictime = Sys_Milliseconds ();
}
