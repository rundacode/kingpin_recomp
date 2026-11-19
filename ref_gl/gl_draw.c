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

// draw.c

#include "gl_local.h"

image_t		*draw_chars;
// Kingpin: additional console/HUD fonts
image_t		*draw_chars2;		// conchars2.tga (special)
image_t		*draw_chars3;		// conchars3.tga (note font)
image_t		*draw_chars_high;	// conchars_high_11x11.tga (high-res HUD)

extern	qboolean	scrap_dirty;
void Scrap_Upload (void);


/*
===============
Draw_InitLocal
===============
*/
void Draw_InitLocal (void)
{
	// Kingpin: console chars are TGA in the retail pak (pics/conchars.tga).
	// Kingpin's renderer additionally loads conchars2/3 + conchars_high_11x11
	// (multi-font) â€” that comes with the ref_gl port; for now one font.
	draw_chars = GL_FindImage ("pics/conchars.tga", it_pic);
	if (!draw_chars)
	{
		ri.Con_Printf (PRINT_ALL, "KP: no console charset, using fallback\n");
		draw_chars = GL_FindImage ("pics/conchars.pcx", it_pic);
	}
	if (!draw_chars)
		return;		// KP: don't crash on missing charset
	GL_Bind( draw_chars->texnum );
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

	// Kingpin: additional fonts (retail Draw_InitLocal @ 0x10001000)
	draw_chars2 = GL_FindImage ("pics/conchars2.tga", it_pic);
	if (draw_chars2)
	{
		GL_Bind( draw_chars2->texnum );
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}
	draw_chars3 = GL_FindImage ("pics/conchars3.tga", it_pic);
	if (draw_chars3)
	{
		GL_Bind( draw_chars3->texnum );
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}
	draw_chars_high = GL_FindImage ("pics/conchars_high_11x11.tga", it_pic);
}



/*
================
Draw_Char

Draws one 8*8 graphics character with 0 being transparent.
It can be clipped to the top of the screen to allow the console to be
smoothly scrolled off.
================
*/
void Draw_Char (int x, int y, int num)
{
	int				row, col;
	float			frow, fcol, size;

	num &= 255;
	
	if ( (num&127) == 32 )
		return;		// space

	if (y <= -8)
		return;			// totally off screen

	row = num>>4;
	col = num&15;

	frow = row*0.0625;
	fcol = col*0.0625;
	size = 0.0625;

	// PATCH (community patch v1.21p12, P:sub_1100A69C at 0x1000115F, and
	// GL_ResetAlphaState): console characters are blended, not alpha-tested
	qglEnable (GL_BLEND);
	GL_Bind (draw_chars->texnum);

	qglBegin (GL_QUADS);
	qglTexCoord2f (fcol, frow);
	qglVertex2f (x, y);
	qglTexCoord2f (fcol + size, frow);
	qglVertex2f (x+8, y);
	qglTexCoord2f (fcol + size, frow + size);
	qglVertex2f (x+8, y+8);
	qglTexCoord2f (fcol, frow + size);
	qglVertex2f (x, y+8);
	qglEnd ();

	qglDisable (GL_BLEND);
	qglColor4f (1,1,1,1);
}

/*
=============
Draw_FindPic
=============
*/
static struct { char name[MAX_QPATH]; image_t *img; } piccache[32];
static int numpiccache;

void Draw_FlushPicCache (void)	// PATCH: R_FlushAll
{
	numpiccache = 0;
}

image_t	*Draw_FindPic (char *name)
{
	image_t *gl;
	char	fullname[MAX_QPATH];

	if (name[0] == '/' || name[0] == '\\')
		return GL_FindImage (name+1, it_pic);

	// KP: cache resolutions per logical name - the HUD queries pics every
	// frame; without this we re-open files (and re-print) constantly
	{
		int		i;

		for (i = 0; i < numpiccache; i++)
		{
			if (!strcmp (piccache[i].name, name))
				return piccache[i].img;
		}

		// KP-PORT: retail Draw_FindPic 0x10001240 only builds
		// "pics/%s.pcx"; the port keeps a .tga fallback for bare names (the
		// Kingpin pak has 243 pics as .tga and 5 as .pcx) but now tries the
		// .pcx first as retail does (pics/net exists as both), and a miss is
		// not cached, so a pic that turns up later (download) is found
		gl = NULL;
		Com_sprintf (fullname, sizeof(fullname), "pics/%s.pcx", name);
		if (ri.FS_LoadFile (fullname, NULL) != -1)
			gl = GL_FindImage (fullname, it_pic);
		else
		{
			Com_sprintf (fullname, sizeof(fullname), "pics/%s.tga", name);
			if (ri.FS_LoadFile (fullname, NULL) != -1)
				gl = GL_FindImage (fullname, it_pic);
		}

		if (gl && numpiccache < 32)
		{
			Q_strncpyz (piccache[numpiccache].name, name, sizeof(piccache[numpiccache].name));
			piccache[numpiccache].img = gl;
			numpiccache++;
		}
		return gl;
	}
}

/*
=============
Draw_GetPicSize
=============
*/
void Draw_GetPicSize (int *w, int *h, char *pic)
{
	image_t *gl;

	gl = Draw_FindPic (pic);
	if (!gl)
	{
		*w = *h = -1;
		return;
	}
	*w = gl->width;
	*h = gl->height;
}

/*
=============
Draw_StretchPic
=============
*/
void Draw_StretchPic (int x, int y, int w, int h, char *pic)
{
	image_t *gl;

	gl = Draw_FindPic (pic);
	if (!gl)
	{
		ri.Con_Printf (PRINT_ALL, "Can't find pic: %s\n", pic);
		return;
	}

	if (scrap_dirty)
		Scrap_Upload ();

	// PATCH (community patch v1.21p12, 0x10001B27): no alpha test in 2D.
	// The patch leaves stretched pics unblended; the port blends the ones
	// with an alpha channel (menu overlays such as main.tga) so they keep
	// their cut-outs.
	if (gl->has_alpha)
	{
		qglEnable (GL_BLEND);
		qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}

	GL_Bind (gl->texnum);
	qglBegin (GL_QUADS);
	qglTexCoord2f (gl->sl, gl->tl);
	qglVertex2f (x, y);
	qglTexCoord2f (gl->sh, gl->tl);
	qglVertex2f (x+w, y);
	qglTexCoord2f (gl->sh, gl->th);
	qglVertex2f (x+w, y+h);
	qglTexCoord2f (gl->sl, gl->th);
	qglVertex2f (x, y+h);
	qglEnd ();

	if (gl->has_alpha)
		qglDisable (GL_BLEND);
}


/*
=============
Draw_Pic
=============
*/
void Draw_PicTransparent (int x, int y, char *pic, float alpha);

void Draw_Pic (int x, int y, char *pic)
{
	// PATCH (community patch v1.21p12, P:sub_1100A680 at 0x10001B40): every
	// pic goes through the blended path, so soft-alpha TGA pics and
	// crosshairs look right
	Draw_PicTransparent (x, y, pic, 1.0f);
}

/*
=============
Draw_TileClear

This repeats a 64*64 tile graphic to fill the screen around a sized down
refresh window.
=============
*/
void Draw_TileClear (int x, int y, int w, int h, char *pic)
{
	image_t	*image;

	image = Draw_FindPic (pic);
	if (!image)
	{
		ri.Con_Printf (PRINT_ALL, "Can't find pic: %s\n", pic);
		return;
	}

	// PATCH (community patch v1.21p12, 0x10001E09): no alpha test in 2D
	GL_Bind (image->texnum);
	qglBegin (GL_QUADS);
	qglTexCoord2f (x/64.0, y/64.0);
	qglVertex2f (x, y);
	qglTexCoord2f ( (x+w)/64.0, y/64.0);
	qglVertex2f (x+w, y);
	qglTexCoord2f ( (x+w)/64.0, (y+h)/64.0);
	qglVertex2f (x+w, y+h);
	qglTexCoord2f ( x/64.0, (y+h)/64.0 );
	qglVertex2f (x, y+h);
	qglEnd ();
}


/*
=============
Draw_Fill

Fills a box of pixels with a single color
=============
*/
void Draw_Fill (int x, int y, int w, int h, int c)
{
	union
	{
		unsigned	c;
		byte		v[4];
	} color;

	if ( (unsigned)c > 255)
		ri.Sys_Error (ERR_FATAL, "Draw_Fill: bad color");

	qglDisable (GL_TEXTURE_2D);

	color.c = d_8to24table[c];
	qglColor3f (color.v[0]/255.0,
		color.v[1]/255.0,
		color.v[2]/255.0);

	qglBegin (GL_QUADS);

	qglVertex2f (x,y);
	qglVertex2f (x+w, y);
	qglVertex2f (x+w, y+h);
	qglVertex2f (x, y+h);

	qglEnd ();
	qglColor3f (1,1,1);
	qglEnable (GL_TEXTURE_2D);
}

//=============================================================================

/*
================
Draw_FadeScreen

================
*/
void Draw_FadeScreen (void)
{
	qglEnable (GL_BLEND);
	// KP-PORT (menu dimming/position + splash fade
	// fix): retail's real ref_gl.dll DrawFillAlpha (sub_10001F50,
	// recon/fadescreen_dump.txt) explicitly sets the blend func itself
	// before drawing rather than trusting whatever was last active --
	// this port's version never did. Defensive hardening, not proven to be
	// the cause of the over-darkening seen in the
	// boot-to-menu case (GL_SetDefaultState already
	// sets this correctly at init and nothing else touches it in that
	// scenario), but closes a real gap vs retail for any scenario where a
	// prior GL call (e.g. 3D world alpha surfaces/dynamic lights) left the
	// blend func in a non-standard state before a menu/pause-screen dim.
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglDisable (GL_TEXTURE_2D);
	qglColor4f (0, 0, 0, 0.8);
	qglBegin (GL_QUADS);

	qglVertex2f (0,0);
	qglVertex2f (vid.width, 0);
	qglVertex2f (vid.width, vid.height);
	qglVertex2f (0, vid.height);

	qglEnd ();
	qglColor4f (1,1,1,1);
	qglEnable (GL_TEXTURE_2D);
	qglDisable (GL_BLEND);
}


//====================================================================


/*
=============
Draw_StretchRaw
=============
*/
extern unsigned	r_rawpalette[256];

void Draw_StretchRaw (int x, int y, int w, int h, int cols, int rows, byte *data)
{
	unsigned	image32[256*256];
	unsigned char image8[256*256];
	int			i, j, trows;
	byte		*source;
	int			frac, fracstep;
	float		hscale;
	int			row;
	float		t;

	GL_Bind (0);

	if (rows<=256)
	{
		hscale = 1;
		trows = rows;
	}
	else
	{
		hscale = rows/256.0;
		trows = 256;
	}
	t = rows*hscale / 256;

	if ( !qglColorTableEXT )
	{
		unsigned *dest;

		for (i=0 ; i<trows ; i++)
		{
			row = (int)(i*hscale);
			if (row > rows)
				break;
			source = data + cols*row;
			dest = &image32[i*256];
			fracstep = cols*0x10000/256;
			frac = fracstep >> 1;
			for (j=0 ; j<256 ; j++)
			{
				dest[j] = r_rawpalette[source[frac>>16]];
				frac += fracstep;
			}
		}

		qglTexImage2D (GL_TEXTURE_2D, 0, 3, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, image32);	// retail: internal format 3
	}
	else
	{
		unsigned char *dest;

		for (i=0 ; i<trows ; i++)
		{
			row = (int)(i*hscale);
			if (row > rows)
				break;
			source = data + cols*row;
			dest = &image8[i*256];
			fracstep = cols*0x10000/256;
			frac = fracstep >> 1;
			for (j=0 ; j<256 ; j++)
			{
				dest[j] = source[frac>>16];
				frac += fracstep;
			}
		}

		qglTexImage2D( GL_TEXTURE_2D, 
			           0, 
					   GL_COLOR_INDEX8_EXT, 
					   256, 256, 
					   0, 
					   GL_COLOR_INDEX, 
					   GL_UNSIGNED_BYTE, 
					   image8 );
	}
	// KP-PORT: retail Draw_StretchRaw 0x10002150 uses GL_NEAREST
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

	// PATCH (community patch v1.21p12, 0x10002427): no alpha test in 2D
	qglBegin (GL_QUADS);
	qglTexCoord2f (0, 0);
	qglVertex2f (x, y);
	qglTexCoord2f (1, 0);
	qglVertex2f (x+w, y);
	qglTexCoord2f (1, t);
	qglVertex2f (x+w, y+h);
	qglTexCoord2f (0, t);
	qglVertex2f (x, y+h);
	qglEnd ();
}


/*
=====================================================================
Kingpin draw family (retail ref_gl.dll ports)
=====================================================================
*/

/*
================
DrawChar_Special â€” conchars2 font (retail @ 0x10001xxx)
================
*/
void DrawChar_Special (int x, int y, int num)
{
	int		row, col;
	float	frow, fcol, size;

	if (!draw_chars2)
		return;

	num &= 255;
	// KP-PORT: retail Draw_CharSpecial 0x10001470 upper-cases
	// a-z (and their high-bit copies) -- conchars2 has no lower case -- and
	// draws blended with alpha test off (sub_100012D0 / GL_ResetAlphaState).
	if ( (num >= 'a' && num <= 'z') || (num >= 'a' + 128 && num <= 'z' + 128) )
		num -= 32;
	if ( (num&127) == 32 )
		return;
	if (y <= -8)
		return;

	row = num>>4;
	col = num&15;
	frow = row*0.0625;
	fcol = col*0.0625;
	size = 0.0625;

	qglDisable (GL_ALPHA_TEST);
	qglEnable (GL_BLEND);
	GL_TexEnv (GL_MODULATE);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglColor4f (1, 1, 1, 1);
	GL_Bind (draw_chars2->texnum);
	qglBegin (GL_QUADS);
	qglTexCoord2f (fcol, frow);			qglVertex2f (x, y);
	qglTexCoord2f (fcol + size, frow);		qglVertex2f (x+8, y);
	qglTexCoord2f (fcol + size, frow + size);	qglVertex2f (x+8, y+8);
	qglTexCoord2f (fcol, frow + size);		qglVertex2f (x, y+8);
	qglEnd ();
	qglDisable (GL_BLEND);	// PATCH: GL_ResetAlphaState no longer enables the alpha test
	GL_TexEnv (GL_REPLACE);
}

/*
================
DrawChar_NoteFont â€” conchars3 font (retail @ 0x100015D0)
================
*/
void DrawChar_NoteFont (int x, int y, int num)
{
	int		row, col;
	float	frow, fcol, size;

	if (!draw_chars3)
		return;

	num &= 255;
	if ( (num&127) == 32 )
		return;
	if (y <= -8)
		return;

	row = num>>4;
	col = num&15;
	frow = row*0.0625;
	fcol = col*0.0625;
	size = 0.0625;

	// PATCH (community patch v1.21p12, 0x1000162F/0x10001701): blended
	qglEnable (GL_BLEND);
	GL_Bind (draw_chars3->texnum);
	qglBegin (GL_QUADS);
	qglTexCoord2f (fcol, frow);			qglVertex2f (x, y);
	qglTexCoord2f (fcol + size, frow);		qglVertex2f (x+8, y);
	qglTexCoord2f (fcol + size, frow + size);	qglVertex2f (x+8, y+8);
	qglTexCoord2f (fcol, frow + size);		qglVertex2f (x, y+8);
	qglEnd ();
	qglDisable (GL_BLEND);
	qglColor4f (1,1,1,1);
}

/*
================
DrawChar_11x11 â€” high-res HUD font with color/scale/alpha
(retail @ 0x10001710; 11 cells per row in conchars_high_11x11.tga)
================
*/
void DrawChar_11x11 (int x, int y, int character, float *clr, float scale, float alpha)
{
	int		row, col;
	float	frow, fcol, cell;
	float	size;

	if (!draw_chars_high)
		return;

	character &= 0x7F;
	if (character - 32 <= 0)
		return;		// space and control chars
	if (y <= -11)
		return;		// totally off screen

	row = (character - 32) / 11;
	col = (character - 32) % 11;

	frow = row * 0.08984375f;
	fcol = col * 0.08984375f;
	cell = 0.086956523f;

	GL_TexEnv (GL_MODULATE);
	// KP-PORT: retail 0x10001710 calls sub_100012D0 when
	// alpha != 1 (alpha test off, SRC_ALPHA blend on).  Without it the
	// engine-wide 0.666 alpha test discards the whole glyph, which hid the
	// half-alpha chat box and its fade-out.  Retail never restores; the port
	// does, as in Draw_PicTransparent.
	// PATCH (community patch v1.21p12, 0x1000178C): always blended, which
	// gives the glyphs smooth edges
	qglDisable (GL_ALPHA_TEST);
	qglEnable (GL_BLEND);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglColor4f (clr[0], clr[1], clr[2], alpha);

	GL_Bind (draw_chars_high->texnum);
	size = scale * 22.0f;

	qglBegin (GL_QUADS);
	qglTexCoord2f (fcol, frow);			qglVertex2f (x, y);
	qglTexCoord2f (fcol + cell, frow);		qglVertex2f (x + size, y);
	qglTexCoord2f (fcol + cell, frow + cell);	qglVertex2f (x + size, y + size);
	qglTexCoord2f (fcol, frow + cell);		qglVertex2f (x, y + size);
	qglEnd ();

	qglDisable (GL_BLEND);
	GL_TexEnv (GL_REPLACE);
	qglColor4f (1, 1, 1, 1);
}

/*
================
DrawPicTransparent â€” pic with alpha (retail ref_gl)
================
*/
void Draw_PicTransparent (int x, int y, char *pic, float alpha)
{
	image_t *gl;

	gl = Draw_FindPic (pic);
	if (!gl)
	{
		ri.Con_Printf (PRINT_ALL, "Can't find pic: %s\n", pic);
		return;
	}
	if (scrap_dirty)
		Scrap_Upload ();

	// KP-PORT (notepad UI background/icon invisible fix):
	// retail's real DrawPicTransparent (sub_100018D0) and DrawStretchPicAlpha
	// (sub_10001360) both route through a shared helper (sub_100012D0) that
	// explicitly disables GL_ALPHA_TEST (0xBC0) before drawing and restores
	// it via GL_ResetAlphaState (0x10001320) after -- this port never did,
	// for either function. GL_SetDefaultState (gl_rmisc.c) leaves
	// GL_ALPHA_TEST permanently enabled with qglAlphaFunc(GL_GREATER, 0.666)
	// as the engine-wide default, so without this disable, any call here
	// with alpha <= 0.666 has its ENTIRE quad discarded by the alpha test
	// before blending ever applies -- not just dimmed, literally invisible.
	// This is the root cause of the reported notepad background
	// (kp_hud.c picnote: DrawPicTransparent(...,"/pics/note.tga", 0.5f)) and
	// HUD notepad-icon (kp_hud.c cnum: DrawPicTransparent(...,
	// "/pics/h_notepad3.tga", help*0.0025f, max ~0.6375)) both being
	// invisible, while alpha>=0.666 draws (e.g. the 0.75-alpha HUD digit
	// glyphs and base armor icon, same DrawPicTransparent call) render fine
	// -- live-confirmed via steel1.bsp F1/notepad test (both missing) and
	// asset inspection (both textures load fine, non-degenerate pixel/alpha
	// data -- not a missing-asset or wrong-path bug). Matches the identical,
	// already-fixed pattern in Draw_FillAlpha above -- that fix covered
	// DrawFadeScreen/DrawFillAlpha's variable-alpha callers but missed this
	// function's.
	qglDisable (GL_ALPHA_TEST);
	GL_TexEnv (GL_MODULATE);
	qglEnable (GL_BLEND);
	// KP-PORT (menu dimming/position + splash fade
	// fix): same defensive blendfunc hardening as Draw_FadeScreen -- see
	// that function's comment.
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglColor4f (1, 1, 1, alpha);
	GL_Bind (gl->texnum);
	qglBegin (GL_QUADS);
	qglTexCoord2f (gl->sl, gl->tl);	qglVertex2f (x, y);
	qglTexCoord2f (gl->sh, gl->tl);	qglVertex2f (x+gl->width, y);
	qglTexCoord2f (gl->sh, gl->th);	qglVertex2f (x+gl->width, y+gl->height);
	qglTexCoord2f (gl->sl, gl->th);	qglVertex2f (x, y+gl->height);
	qglEnd ();
	qglColor4f (1, 1, 1, 1);
	// PATCH (community patch v1.21p12, 0x10001320): GL_ResetAlphaState no
	// longer turns the alpha test back on
	qglDisable (GL_BLEND);
	GL_TexEnv (GL_REPLACE);
}

/*
================
Draw_StretchPicAlpha â€” stretched pic with alpha (retail ref_gl)
================
*/
void Draw_StretchPicAlpha (int x, int y, int w, int h, char *pic, float alpha)
{
	image_t *gl;

	gl = Draw_FindPic (pic);
	if (!gl)
	{
		ri.Con_Printf (PRINT_ALL, "Can't find pic: %s\n", pic);
		return;
	}
	if (scrap_dirty)
		Scrap_Upload ();

	// KP-PORT (notepad UI background/icon invisible fix):
	// retail's real DrawPicTransparent (sub_100018D0) and DrawStretchPicAlpha
	// (sub_10001360) both route through a shared helper (sub_100012D0) that
	// explicitly disables GL_ALPHA_TEST (0xBC0) before drawing and restores
	// it via GL_ResetAlphaState (0x10001320) after -- this port never did,
	// for either function. GL_SetDefaultState (gl_rmisc.c) leaves
	// GL_ALPHA_TEST permanently enabled with qglAlphaFunc(GL_GREATER, 0.666)
	// as the engine-wide default, so without this disable, any call here
	// with alpha <= 0.666 has its ENTIRE quad discarded by the alpha test
	// before blending ever applies -- not just dimmed, literally invisible.
	// This is the root cause of the reported notepad background
	// (kp_hud.c picnote: DrawPicTransparent(...,"/pics/note.tga", 0.5f)) and
	// HUD notepad-icon (kp_hud.c cnum: DrawPicTransparent(...,
	// "/pics/h_notepad3.tga", help*0.0025f, max ~0.6375)) both being
	// invisible, while alpha>=0.666 draws (e.g. the 0.75-alpha HUD digit
	// glyphs and base armor icon, same DrawPicTransparent call) render fine
	// -- live-confirmed via steel1.bsp F1/notepad test (both missing) and
	// asset inspection (both textures load fine, non-degenerate pixel/alpha
	// data -- not a missing-asset or wrong-path bug). Matches the identical,
	// already-fixed pattern in Draw_FillAlpha above -- that fix covered
	// DrawFadeScreen/DrawFillAlpha's variable-alpha callers but missed this
	// function's.
	qglDisable (GL_ALPHA_TEST);
	GL_TexEnv (GL_MODULATE);
	qglEnable (GL_BLEND);
	// KP-PORT (menu dimming/position + splash fade
	// fix): same defensive blendfunc hardening as Draw_FadeScreen -- see
	// that function's comment.
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglColor4f (1, 1, 1, alpha);
	GL_Bind (gl->texnum);
	qglBegin (GL_QUADS);
	qglTexCoord2f (gl->sl, gl->tl);	qglVertex2f (x, y);
	qglTexCoord2f (gl->sh, gl->tl);	qglVertex2f (x+w, y);
	qglTexCoord2f (gl->sh, gl->th);	qglVertex2f (x+w, y+h);
	qglTexCoord2f (gl->sl, gl->th);	qglVertex2f (x, y+h);
	qglEnd ();
	qglColor4f (1, 1, 1, 1);
	// PATCH (community patch v1.21p12, 0x10001320): GL_ResetAlphaState no
	// longer turns the alpha test back on
	qglDisable (GL_BLEND);
	GL_TexEnv (GL_REPLACE);
}

/*
================
Draw_StretchPicColor

PATCH (community patch v1.21p12, P:sub_110074C4): a stretched pic modulated
by rgba (the crosshair)
================
*/
void Draw_StretchPicColor (int x, int y, int w, int h, char *pic, float *rgba)
{
	image_t *gl;

	gl = Draw_FindPic (pic);
	if (!gl)
		return;
	if (scrap_dirty)
		Scrap_Upload ();

	qglDisable (GL_ALPHA_TEST);
	GL_TexEnv (GL_MODULATE);
	qglEnable (GL_BLEND);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglColor4f (rgba[0], rgba[1], rgba[2], rgba[3]);
	GL_Bind (gl->texnum);
	qglBegin (GL_QUADS);
	qglTexCoord2f (gl->sl, gl->tl);	qglVertex2f (x, y);
	qglTexCoord2f (gl->sh, gl->tl);	qglVertex2f (x+w, y);
	qglTexCoord2f (gl->sh, gl->th);	qglVertex2f (x+w, y+h);
	qglTexCoord2f (gl->sl, gl->th);	qglVertex2f (x, y+h);
	qglEnd ();
	qglColor4f (1, 1, 1, 1);
	qglDisable (GL_BLEND);
	GL_TexEnv (GL_REPLACE);
}

/*
================
KP_CheckCrosshairColor

PATCH (community patch v1.21p12, P:sub_110074C4): when crosshaircolor turns
on or off, the loaded crosshair pictures are thrown away so they load again
(grey for tinting, or in their own colours)
================
*/
void KP_CheckCrosshairColor (void)
{
	static cvar_t	*cc;
	static int		wason = -1;
	int		on, i;
	image_t	*image;

	if (!cc)
		cc = ri.Cvar_Get ("crosshaircolor", "", CVAR_ARCHIVE);
	on = cc->string[0] != 0;
	if (wason == -1)
		wason = on;
	if (on == wason)
		return;
	wason = on;
	for (i = 0, image = gltextures; i < numgltextures; i++, image++)
	{
		if (!image->texnum || image->scrap || Q_strncasecmp (image->name, "pics/ch", 7))
			continue;
		qglDeleteTextures (1, (GLuint *)&image->texnum);
		memset (image, 0, sizeof(*image));
	}
}

/*
================
Draw_FillAlpha â€” filled rect with RGBA (retail ref_gl)
================
*/
void Draw_FillAlpha (int x, int y, int w, int h, float r, float g, float b, float alpha)
{
	qglDisable (GL_TEXTURE_2D);
	// KP-PORT (menu dimming/position + splash fade
	// fix): retail's real DrawFillAlpha (sub_10001F50,
	// recon/fadescreen_dump.txt) explicitly disables GL_ALPHA_TEST
	// (0xBC0) before drawing and re-enables it afterward -- this port never
	// did. GL_SetDefaultState (gl_rmisc.c) leaves GL_ALPHA_TEST permanently
	// enabled with qglAlphaFunc(GL_GREATER, 0.666) as the engine-wide
	// default (for normal cutout-sprite rendering), so without this disable,
	// any call here with alpha <= 0.666 -- most of the splash-fade curve in
	// client/cl_cin.c's SCR_DrawCinematic, which is this function's only
	// variable-alpha caller -- has its ENTIRE quad discarded by the alpha
	// test rather than blended. This is the real root cause of the reported
	// "fades a little, then suddenly snaps to fully visible" splash bug:
	// only the narrow alpha band above 0.666 (the first ~1s of the coded
	// 3s fade-in, and the last ~1s of the 3s fade-out) was ever actually
	// drawn -- live-confirmed via timestamped screenshot brightness
	// sampling (recon/capture_splash_fine.ps1) before this fix.
	qglDisable (GL_ALPHA_TEST);
	qglEnable (GL_BLEND);
	// KP-PORT (menu dimming/position + splash fade
	// fix): matches retail's real DrawFillAlpha (sub_10001F50), which
	// explicitly sets this itself -- see Draw_FadeScreen's comment above.
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglColor4f (r, g, b, alpha);

	qglBegin (GL_QUADS);
	qglVertex2f (x, y);
	qglVertex2f (x+w, y);
	qglVertex2f (x+w, y+h);
	qglVertex2f (x, y+h);
	qglEnd ();

	qglColor4f (1, 1, 1, 1);
	// PATCH (community patch v1.21p12, 0x10002025): the alpha test stays off
	qglDisable (GL_BLEND);
	qglEnable (GL_TEXTURE_2D);
}
