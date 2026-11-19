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
// console.c

#include "client.h"

console_t	con;

cvar_t		*con_notifytime;

// PATCH (community patch v1.21p12, report D1): console and chat
static cvar_t	*con_maxwidth;		// default 126, at least 78
static cvar_t	*con_scale;			// 0 = from the screen height, else char size / 8
static cvar_t	*con_notifylines;	// default 4, 4..32
static cvar_t	*cl_chatlines;		// default 8, 4..32
static cvar_t	*con_brightness;	// default 1
static cvar_t	*con_alpha;			// default 1
int			con_charsize = 8;		// console character cell (P:0x1105C5D8)
int			kp_edit_time;			// last edit, for the cursor blink (P:0x11061B68)

// colour classes (bits 0-6 of con.attr; bit 7 = continuation of the line above)
// (the patch's table at P:0x1101B5A0; 4.. are for server-set print colours)
static const float con_classclr[12][3] =
{
	{ 0.775f, 0.7f, 0.625f },	// 0 normal
	{ 0.9f, 0.9f, 0.9f },		// 1 chat / highlighted
	{ 1.0f, 1.0f, 0.5f },		// 2 '>' messages
	{ 0.75f, 0.875f, 1.0f },	// 3 non-chat notifications
	{ 1.0f, 0.5f, 0.5f },
	{ 0.5f, 1.0f, 0.5f },
	{ 1.0f, 1.0f, 0.5f },
	{ 0.5f, 0.5f, 1.0f },
	{ 1.0f, 0.5f, 1.0f },
	{ 0.5f, 1.0f, 1.0f },
	{ 0.9f, 0.9f, 0.9f },
	{ 0.75f, 0.0f, 0.0f },
};
#define CON_CLR(a)	con_classclr[((a) & 0x7f) < 12 ? ((a) & 0x7f) : 0]

int		con_printclass = -1;	// PATCH (P:0x1105C688): colour for the next print (svc_print)

#define		MAXCMDLINE	256
extern	char	key_lines[32][MAXCMDLINE];
extern	int		edit_line;
extern	int		key_linepos;

/*
================
Con_DrawHiText

PATCH (hi-res text renderer P:sub_1100F7C7): the 11x11-cell conchars_high font.
cs is the advance, the glyph is scale*22 px. Char 11 is a white '_' cursor,
29-31 (separator bars) are drawn as '='. upper: force upper case.
================
*/
void Con_DrawHiText (int x, int y, const char *s, int n, int cs, float scale, const float *clr, float alpha, qboolean upper)
{
	int		i, ch;
	float	c[3];

	c[0] = clr[0]; c[1] = clr[1]; c[2] = clr[2];
	for (i = 0; i < n && s[i]; i++, x += cs)
	{
		ch = (unsigned char)s[i] & 0x7f;
		if (ch == 11 || ch == 10)
		{
			static const float white[3] = { 1, 1, 1 };
			re.DrawCharOverload (x, y, '_', (float *)white, scale, alpha);
			continue;
		}
		if (ch >= 29 && ch <= 31)
			ch = '=';
		if (upper && ch >= 'a' && ch <= 'z')
			ch -= 32;
		if (ch > 32)
			re.DrawCharOverload (x, y, ch, c, scale, alpha);
	}
}

/*
================
DrawString / DrawAltString

PATCH (community patch v1.21p12, 0x004235E0 / 0x00423620, "hi-res small
text"): the hi-res font, 8 px advance, upper case
================
*/
void DrawString (int x, int y, char *s)
{
	Con_DrawHiText (x, y, s, 9999, 8, 0.5909f, con_classclr[0], 1.0f, true);
}

void DrawAltString (int x, int y, char *s)
{
	Con_DrawHiText (x, y, s, 9999, 8, 0.5909f, con_classclr[1], 1.0f, true);
}


void Key_ClearTyping (void)
{
	key_lines[edit_line][1] = 0;	// clear any typing
	key_linepos = 1;
}

/*
================
Con_ToggleConsole_f

PATCH (community patch v1.21p12, 0x004236D0..0x0042374D): the console opens
without developer and during demos (only a cinematic is killed), no attract
demo when disconnected, and the notify/chat lines are kept.
================
*/
void Con_ToggleConsole_f (void)
{
	SCR_EndLoadingPlaque ();	// get rid of loading plaque

	if (cl.attractloop && cl.cinematictime > 0)
	{
		Cbuf_AddText ("killserver\n");
		return;
	}

	Key_ClearTyping ();

	if (cls.key_dest == key_console)
	{
		M_ForceMenuOff ();
		Cvar_Set ("paused", "0");
	}
	else
	{
		M_ForceMenuOff ();
		cls.key_dest = key_console;	

		if (Cvar_VariableValue ("maxclients") == 1 
			&& Com_ServerState ())
			Cvar_Set ("paused", "1");
	}
}

/*
================
Con_ToggleChat_f
================
*/
void Con_ToggleChat_f (void)
{
	Key_ClearTyping ();

	if (cls.key_dest == key_console)
	{
		if (cls.state == ca_active)
		{
			M_ForceMenuOff ();
			cls.key_dest = key_game;
		}
	}
	else
		cls.key_dest = key_console;
	
	Con_ClearNotify ();
}

/*
================
Con_Clear_f
================
*/
void Con_Clear_f (void)
{
	memset (con.text, ' ', CON_TEXTSIZE);
}

						
/*
================
Con_Dump_f

Save the console contents out to a file
================
*/
void Con_Dump_f (void)
{
	int		l, x;
	char	*line;
	FILE	*f;
	char	buffer[1024];
	char	name[MAX_OSPATH];

	if (Cmd_Argc() != 2)
	{
		Com_Printf ("usage: condump <filename>\n");
		return;
	}

	Com_sprintf (name, sizeof(name), "%s/%s.txt", FS_Gamedir(), Cmd_Argv(1));

	Com_Printf ("Dumped console text to %s.\n", name);
	FS_CreatePath (name);
	f = Q_fopen (name, "w");
	if (!f)
	{
		Com_Printf ("ERROR: couldn't open.\n");
		return;
	}

	// skip empty lines
	for (l = con.current - con.totallines + 1 ; l <= con.current ; l++)
	{
		line = con.text + (l%con.totallines)*con.linewidth;
		for (x=0 ; x<con.linewidth ; x++)
			if (line[x] != ' ')
				break;
		if (x != con.linewidth)
			break;
	}

	// write the remaining lines
	buffer[con.linewidth] = 0;
	for ( ; l <= con.current ; l++)
	{
		line = con.text + (l%con.totallines)*con.linewidth;
		Q_strncpyz (buffer, line, con.linewidth + 1);	// line is not terminated
		for (x=con.linewidth-1 ; x>=0 ; x--)
		{
			if (buffer[x] == ' ')
				buffer[x] = 0;
			else
				break;
		}
		for (x=0; buffer[x]; x++)
			buffer[x] &= 0x7f;

		fprintf (f, "%s\n", buffer);
	}

	fclose (f);
}

						
/*
================
Con_ClearNotify
================
*/
void Con_ClearNotify (void)
{
	int		i;
	
	for (i=0 ; i<KP_CON_TIMES ; i++)
		con.times[i] = 0;
}

/*
================
Con_ClearNotifyKeepChat

PATCH (community patch v1.21p12, P:0x110107A8, "chat across maps"): used on
a map change -- chat lines (high-bit text) keep their time and stay up
================
*/
void Con_ClearNotifyKeepChat (void)
{
	int		i;

	for (i=0 ; i<con.totallines && i<KP_CON_TIMES ; i++)
	{
		if ((signed char)con.text[i*con.linewidth] > 0)
			con.times[i] = 0;
	}
}

						
/*
================
Con_MessageMode_f
================
*/
void Con_MessageMode_f (void)
{
	chat_team = false;
	cls.key_dest = key_message;
}

/*
================
Con_MessageMode2_f
================
*/
void Con_MessageMode2_f (void)
{
	chat_team = true;
	cls.key_dest = key_message;
}

/*
================
Con_CheckResize

If the line width has changed, reformat the buffer.
PATCH (community patch v1.21p12, P:sub_1100EEF8 / P:sub_110107D6): the char
size is con_scale*8, or max(8, height/111); the width is what fits in
max(width, 640) - 16 (at least 78 columns, shrinking the chars), at most
con_maxwidth. Line times and attributes follow the text; the notify lines
are not cleared.
================
*/
void Con_CheckResize (void)
{
	int		i, j, width, oldwidth, oldtotallines, numlines, numchars, cs;
	static char		tbuf[CON_TEXTSIZE];
	static float	ttimes[KP_CON_TIMES];
	static byte		tattr[KP_CON_TIMES];

	// KP-PORT (boot console text wrapped short):
	// the patch has no Q2 "38 columns before the video is up" case -- with
	// viddef still 0 the width is max(0, 640) - 16 at 8 px = 78 columns, so
	// the boot text isn't wrapped at 38 and then kept that way on the resize
	{
		int		w = viddef.width < 640 ? 640 : viddef.width;
		int		mw = con_maxwidth ? (int)con_maxwidth->value : 126;

		if (con_scale && con_scale->value >= 1)
			cs = (int)(con_scale->value * 8);
		else
		{
			cs = viddef.height / 111;
			if (cs < 8)
				cs = 8;
		}
		width = (w - 16) / cs;
		if (width < 78)
		{
			width = 78;
			cs = (w - 16) / 78;
		}
		if (mw < 78)
			mw = 78;
		if (width > mw)
			width = mw;
	}
	con_charsize = cs;

	if (width == con.linewidth)
		return;

	if (con.linewidth < 1)			// first time
	{
		con.linewidth = width;
		con.totallines = CON_TEXTSIZE / con.linewidth;
		if (con.totallines > KP_CON_TIMES)
			con.totallines = KP_CON_TIMES;
		memset (con.text, ' ', CON_TEXTSIZE);
		memset (con.times, 0, sizeof(con.times));
		memset (con.attr, 0, sizeof(con.attr));
	}
	else
	{
		oldwidth = con.linewidth;
		con.linewidth = width;
		oldtotallines = con.totallines;
		con.totallines = CON_TEXTSIZE / con.linewidth;
		if (con.totallines > KP_CON_TIMES)
			con.totallines = KP_CON_TIMES;
		numlines = oldtotallines;

		if (con.totallines < numlines)
			numlines = con.totallines;

		numchars = oldwidth;
	
		if (con.linewidth < numchars)
			numchars = con.linewidth;

		memcpy (tbuf, con.text, CON_TEXTSIZE);
		memcpy (ttimes, con.times, sizeof(ttimes));
		memcpy (tattr, con.attr, sizeof(tattr));
		memset (con.text, ' ', CON_TEXTSIZE);
		memset (con.times, 0, sizeof(con.times));
		memset (con.attr, 0, sizeof(con.attr));

		for (i=0 ; i<numlines ; i++)
		{
			int	src = (con.current - i + oldtotallines) % oldtotallines;
			int	dst = con.totallines - 1 - i;

			for (j=0 ; j<numchars ; j++)
				con.text[dst * con.linewidth + j] = tbuf[src * oldwidth + j];
			con.times[dst] = ttimes[src];
			con.attr[dst] = tattr[src];
		}
	}

	con.current = con.totallines - 1;
	con.display = con.current;
}


/*
================
Con_Init
================
*/
void Con_Init (void)
{
	con.linewidth = -1;

	Con_CheckResize ();
	
	Com_Printf ("Console initialized.\n");

//
// register our commands
//
	con_notifytime = Cvar_Get ("con_notifytime", "8", 0);	// KP-PORT: retail Con_Init 0x423B10 default 8 (Q2: 3)
	// PATCH (community patch v1.21p12, installer)
	con_maxwidth = Cvar_Get ("con_maxwidth", "126", CVAR_ARCHIVE);
	con_scale = Cvar_Get ("con_scale", "0", CVAR_ARCHIVE);
	con_notifylines = Cvar_Get ("con_notifylines", "4", CVAR_ARCHIVE);
	cl_chatlines = Cvar_Get ("cl_chatlines", "8", CVAR_ARCHIVE);
	con_brightness = Cvar_Get ("con_brightness", "1", CVAR_ARCHIVE);
	con_alpha = Cvar_Get ("con_alpha", "1", CVAR_ARCHIVE);
	// KP-PORT: retail Con_Init 0x423B10 also registers these (no code reads them)
	Cvar_Get ("con_highres", "0", 0);
	Cvar_Get ("con_autosize", Cvar_VariableString ("gl_driver")[0] == '3' ? "0" : "1", 0);

	Cmd_AddCommand ("toggleconsole", Con_ToggleConsole_f);
	Cmd_AddCommand ("togglechat", Con_ToggleChat_f);
	Cmd_AddCommand ("messagemode", Con_MessageMode_f);
	Cmd_AddCommand ("messagemode2", Con_MessageMode2_f);
	Cmd_AddCommand ("clear", Con_Clear_f);
	Cmd_AddCommand ("condump", Con_Dump_f);
	con.initialized = true;
}


/*
===============
Con_Linefeed
===============
*/
static int	con_lineattr;	// attribute of the line being printed

void Con_Linefeed (void)
{
	int		idx;

	con.x = 0;
	if (con.display == con.current)
		con.display++;
	con.current++;
	idx = con.current % con.totallines;
	memset (&con.text[idx*con.linewidth], ' ', con.linewidth);
	con.attr[idx] = con_lineattr;
	// PATCH (P:0x11010999): only text printed while playing becomes notify lines
	con.times[idx] = (cls.state == ca_active) ? cls.realtime : 0;
}

/*
================
Con_Print

Handles cursor positioning, line wrapping, etc
All console printing must go through this in order to be logged to disk
If no console is visible, the text will appear at the top of the game window
PATCH (community patch v1.21p12, P:sub_110108D1 / P:sub_1101093A): every line
gets a colour class (chat, '>' messages, other notifications) and a
"continued" bit when it was broken for width; a word is moved to the next
line only when it starts after a space and is not longer than the text
already on the line.
================
*/
void Con_Print (char *txt)
{
	int		y;
	int		c, l;
	static int	cr;
	static int	cont;		// the next line continues this one (width break)
	int		mask, class;
	char	*start;

	if (!con.initialized)
		return;

	class = 0;
	if (con.ormask & 0x80)
	{
		if (txt[0] == '>')
			class = 2;
		else if (txt[0] == ':' && strstr (txt, ": "))
			class = 1;
		else
			class = 3;
	}
	else if (txt[0] == 1 || txt[0] == 2)
		class = 1;
	if (con_printclass >= 0)
	{
		class = con_printclass;
		con_printclass = -1;
	}

	if (txt[0] == 1 || txt[0] == 2)
	{
		mask = 128;		// go to colored text
		txt++;
	}
	else
		mask = 0;

	start = txt;
	while ( (c = *txt) )
	{
	// count word length
		for (l=0 ; l< con.linewidth ; l++)
			if ( txt[l] <= ' ')
				break;

	// word wrap
		if (l != con.linewidth && (con.x + l > con.linewidth)
			&& (txt == start || txt[-1] == ' ') && l <= con.x)
		{
			con.x = 0;
			cont = 0x80;
		}

		txt++;

		if (cr)
		{
			con.current--;
			cr = false;
		}

		
		if (!con.x)
		{
			con_lineattr = class | cont;
			cont = 0;
			Con_Linefeed ();
		}

		switch (c)
		{
		case '\n':
			con.x = 0;
			cont = 0;
			break;

		case '\r':
			con.x = 0;
			cont = 0;
			cr = 1;
			break;

		default:	// display character and advance
			y = con.current % con.totallines;
			con.text[y*con.linewidth+con.x] = c | mask | con.ormask;
			con.x++;
			if (con.x >= con.linewidth)
			{
				con.x = 0;
				cont = 0x80;
			}
			break;
		}
		
	}
}


/*
==============
Con_CenteredPrint
==============
*/
void Con_CenteredPrint (char *text)
{
	int		l;
	char	buffer[1024];

	l = strlen(text);
	l = (con.linewidth-l)/2;
	if (l < 0)
		l = 0;
	memset (buffer, ' ', l);
	Q_strlcpy (buffer+l, text, sizeof(buffer)-l);
	Q_strlcat (buffer, "\n", sizeof(buffer));
	Con_Print (buffer);
}

/*
==============================================================================

DRAWING

==============================================================================
*/

/*
================
Con_DrawEditLine

PATCH (P:sub_1101485C / P:sub_11010F5A): an edit line scrolled horizontally
to keep the cursor in view, with a blinking '_' cursor (solid for 50 ms after
an edit)
================
*/
static void Con_DrawEditLine (int x, int y, const char *text, int cursor, int cols, int cs, float scale, const float *clr)
{
	int		len = strlen (text), first = 0;

	if (cols < 2)
		cols = 2;
	if (cursor > len)
		cursor = len;
	if (cursor >= cols)
		first = cursor - cols + 1;
	Con_DrawHiText (x, y, text + first, cols, cs, scale, clr, 1.0f, false);
	if ((cls.realtime & 0x100) || cls.realtime - kp_edit_time < 50)
	{
		char	cur[2] = { 11, 0 };
		Con_DrawHiText (x + (cursor - first) * cs, y, cur, 1, cs, scale, clr, 1.0f, false);
	}
}

/*
================
Con_DrawInput

The input line scrolls horizontally if typing goes beyond the right edge
================
*/
void Con_DrawInput (void)
{
	int		cs = con_charsize, lh = 19 * con_charsize / 11;

	if (cls.key_dest == key_menu)
		return;
	if (cls.key_dest != key_console && cls.state == ca_active)
		return;		// don't draw anything (always draw if not active)

	Con_DrawEditLine (8, con.vislines - lh - 4, key_lines[edit_line], key_linepos,
		con.linewidth, cs, cs / 11.0f, con_classclr[0]);
}

/*
================
Con_DrawChat

PATCH (community patch v1.21p12, P:sub_110109C5): the chat box. Laid out in a
960-line virtual screen (825/width when narrow) above the lower quarter:
chat lines newest first, wrapped lines joined back together and re-wrapped
at word boundaries, up to cl_chatlines rows, fading over the second
con_notifytime.
================
*/
static void Con_DrawChat (void)
{
	int		maxrows, cols, i, first, rows, r, len, age;
	float	s, y, alpha, vscale;
	char	buf[512];
	int		rowstart[64], rowlen[64];
	float	glyph;

	maxrows = cl_chatlines ? (int)cl_chatlines->value : 8;
	if (maxrows < 4)
		maxrows = 4;
	if (maxrows > 32)
		maxrows = 32;

	s = 960.0f / viddef.height;
	cols = (int)(viddef.width * s / 27.5f);
	if (cols < 30)
	{
		cols = 30;
		s = 825.0f / viddef.width;
	}
	if (cols > 300)
		cols = 300;
	vscale = 1.0f / s;			// virtual -> real
	glyph = vscale;		// 22 virtual px, 11 px advance
	y = viddef.height * s * 0.775f;

	for (i = con.current ; i > con.current - con.totallines && i >= 0 && maxrows > 0 ; i--)
	{
		int		idx = i % con.totallines;
		char	*text;
		int		n, k;

		if (!con.times[idx])
			continue;
		if (con.times[idx] < cls.realtime - 2 * con_notifytime->value * 1000)
			break;
		if (con.attr[idx] & 0x80)
			continue;			// continuation, joined to its first line below
		text = con.text + idx * con.linewidth;
		if (!((unsigned char)text[0] & 0x80))
			continue;			// not chat

		// the line and its continuations
		len = 0;
		for (k = i ; k <= con.current ; k++)
		{
			int		kidx = k % con.totallines;
			char	*t = con.text + kidx * con.linewidth;

			if (k != i && !(con.attr[kidx] & 0x80))
				break;
			for (n = con.linewidth ; n > 0 && (t[n-1] & 0x7f) == ' ' ; n--)
				;
			if (k != i && len && len < 300)
				buf[len++] = ' ';
			if (n > 300 - len)
				n = 300 - len;
			for (first = 0 ; first < n ; first++)
				buf[len++] = t[first] & 0x7f;
		}
		buf[len] = 0;
		first = (buf[0] == ':') ? 1 : 0;

		// rows: break after a space or '-', hard-split long words
		rows = 0;
		while (first < len && rows < 64)
		{
			int		end = first + cols, br;

			if (end >= len)
			{
				rowstart[rows] = first;
				rowlen[rows++] = len - first;
				break;
			}
			for (br = end ; br > first ; br--)
				if (buf[br-1] == ' ' || buf[br-1] == '-')
					break;
			if (br == first)
				br = end;
			rowstart[rows] = first;
			rowlen[rows++] = br - first;
			first = br;
			while (first < len && buf[first] == ' ')
				first++;
		}

		age = cls.realtime - (int)con.times[idx];
		alpha = 2.0f - age / (con_notifytime->value * 1000);
		if (alpha > 1)
			alpha = 1;
		alpha *= 0.75f;
		y -= 18 * rows;
		for (r = 0 ; r < rows ; r++)
		{
			int		x = r ? 22 : 11;
			float	clr[3];

			clr[0] = CON_CLR(con.attr[idx])[0];
			clr[1] = CON_CLR(con.attr[idx])[1];
			clr[2] = CON_CLR(con.attr[idx])[2];
			for (n = 0 ; n < rowlen[r] ; n++)
			{
				int	ch = (unsigned char)buf[rowstart[r] + n];

				if (ch > 32)
					re.DrawCharOverload ((int)((x + n * 11) * vscale), (int)((y + r * 18) * vscale),
						ch, clr, glyph, alpha);
			}
		}
		maxrows -= rows;
	}
}

/*
================
Con_DrawNotify

Draws the last few lines of output transparently over the game top
PATCH (community patch v1.21p12, P:sub_11010734 / P:sub_11010EBE /
P:sub_110109C5 / P:sub_1101485C): con_notifylines lines (none while the
console is down) in the hi-res font at the console size, coloured by class;
the chat box (cl_oldchat 1 keeps the old style); the say prompt in the hi-res
font with a cursor.
================
*/
void Con_DrawNotify (void)
{
	static cvar_t	*cl_oldchat;
	extern float	scr_con_current;
	int		v, i, n, time, cs = con_charsize, lh = 19 * con_charsize / 11;
	char	*text;

	if (!cl_oldchat)
		cl_oldchat = Cvar_Get ("cl_oldchat", "0", CVAR_ARCHIVE);

	n = con_notifylines ? (int)con_notifylines->value : 4;
	if (n < 4)
		n = 4;
	if (n > 32)
		n = 32;
	if (scr_con_current)
		n = 0;

	v = 0;
	for (i= con.current-n+1 ; i<=con.current ; i++)
	{
		int	idx;

		if (i < 0)
			continue;
		idx = i % con.totallines;
		time = (int)con.times[idx];
		if (time == 0)
			continue;
		text = con.text + idx*con.linewidth;
		if (cls.realtime - time > con_notifytime->value*1000)
			continue;
		if (!cl_oldchat->value && ((unsigned char)text[0] & 0x80))
			continue;

		Con_DrawHiText (8, v, text, con.linewidth, cs, cs / 11.0f, CON_CLR(con.attr[idx]), 1.0f, false);
		v += lh;
	}

	if (!cl_oldchat->value)
		Con_DrawChat ();

	if (cls.key_dest == key_message)
	{
		int		size = cs + 2 > 11 ? cs + 2 : 11;
		int		x = (size - 1) * (chat_team ? 10 : 5) + 7;
		static const float white[3] = { 1, 1, 1 };

		if (v)
			v += 2;
		Con_DrawHiText (7, v, chat_team ? "say_team:" : "say:", 9, size - 1, size / 11.0f, white, 1.0f, false);
		Con_DrawEditLine (x, v, chat_buffer, kp_chat_cursor,
			(viddef.width - x - 8) / size, size, size / 11.0f, white);
		v += 19 * size / 11;
	}

	if (v)
	{
		SCR_AddDirtyPoint (0,0);
		SCR_AddDirtyPoint (viddef.width-1, v);
	}
}

/*
================
Con_DrawConsole

Draws the console with the solid background
PATCH (community patch v1.21p12, P:sub_1100F704 / P:sub_11010F5A): the
background with con_brightness and (in game) con_alpha, no version string,
hi-res text coloured by class, a faint row of '^' when scrolled back, and a
text download progress line.
================
*/
void Con_DrawConsole (float frac)
{
	int				i, x, y, cs = con_charsize, lh;
	int				rows;
	char			*text;
	int				row;
	int				lines;
	float			a, b;

	lines = viddef.height * frac;
	if (lines <= 0)
		return;

	if (lines > viddef.height)
		lines = viddef.height;

	lh = 19 * cs / 11;

// draw the background
	a = (cls.state == ca_active && cl.refresh_prepped && con_alpha) ? con_alpha->value : 1.0f;
	b = con_brightness ? con_brightness->value : 1.0f;
	if (a > 1)
		a = 1;
	if (b > 1)
		b = 1;
	if (b < 0)
		b = 0;
	if (a >= 1 && b >= 1)
		re.DrawStretchPic (0, -viddef.height+lines, viddef.width, viddef.height, "/pics/conback.tga");
	else
	{
		re.DrawStretchPicAlpha (0, -viddef.height+lines, viddef.width, viddef.height, "/pics/conback.tga", a);
		if (b < 1)
			re.DrawFillAlpha (0, 0, viddef.width, lines, 0, 0, 0, a * (1 - b));
	}
	SCR_AddDirtyPoint (0,0);
	SCR_AddDirtyPoint (viddef.width-1,lines-1);

// draw the text
	con.vislines = lines;

	y = lines - 2*lh - 6;		// above the input line

	// download progress as text
	if (cls.download)
	{
		extern void KP_ChunkProgress (int *received, int *total);
		int		got, total;
		char	dl[256];

		if ((text = strrchr(cls.downloadname, '/')) != NULL)
			text++;
		else
			text = cls.downloadname;
		KP_ChunkProgress (&got, &total);
		Com_sprintf (dl, sizeof(dl), "%s: %dk / %dk (%d%%)", text, got, total, cls.downloadpercent);
		Con_DrawHiText (8, y, dl, con.linewidth, cs, cs / 11.0f, con_classclr[1], 1.0f, false);
		y -= lh;
	}

	rows = y / lh + 1;

// draw from the bottom up
	if (con.display != con.current)
	{
	// draw arrows to show the buffer is backscrolled
		for (x=0 ; x<con.linewidth ; x+=4)
			Con_DrawHiText (8 + x*cs, y, "^", 1, cs, cs / 11.0f, con_classclr[0], 0.5f, false);
	
		y -= lh;
		rows--;
	}
	
	row = con.display;
	for (i=0 ; i<rows ; i++, y-=lh, row--)
	{
		int	idx;

		if (row < 0)
			break;
		if (con.current - row >= con.totallines)
			break;		// past scrollback wrap point
			
		idx = row % con.totallines;
		text = con.text + idx*con.linewidth;
		Con_DrawHiText (8, y, text, con.linewidth, cs, cs / 11.0f, CON_CLR(con.attr[idx]), 1.0f, false);
	}

// draw the input prompt, user text, and cursor if desired
	Con_DrawInput ();
}


