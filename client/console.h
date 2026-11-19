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

//
// console
//

#define	NUM_CON_TIMES 4
// KP-PORT: retail keeps one timestamp per line (float[0x8000] at
// 0x6A80E4, cleared by Con_ClearNotify with a 0x20000-byte memset) so the
// chat box can look back further than the 4 notify lines.
// PATCH (community patch v1.21p12): the times (and the per-line attributes)
// are rings of con.totallines entries, indexed line % totallines -- retail
// indexed times[] by the raw line number and crashed after 32768 lines
#define	KP_CON_TIMES 4096

#define		CON_TEXTSIZE	131072		// PATCH: 128 KB (retail 32 KB)
typedef struct
{
	qboolean	initialized;

	char	text[CON_TEXTSIZE];
	int		current;		// line where next message will be printed
	int		x;				// offset in current line for next print
	int		display;		// bottom of console displays this line

	int		ormask;			// high bit mask for colored characters

	int 	linewidth;		// characters across screen
	int		totallines;		// total lines in console scrollback

	float	cursorspeed;

	int		vislines;

	float	times[KP_CON_TIMES];	// cls.realtime time the line was generated
								// for transparent notify lines
	byte	attr[KP_CON_TIMES];		// PATCH: colour class (0-6), 0x80 = continues the line above
} console_t;

extern	int		con_charsize;		// PATCH: console character size
extern	int		kp_edit_time;		// PATCH: last edit of an input line (cursor blink)
void Con_ClearNotifyKeepChat (void);
void Con_DrawHiText (int x, int y, const char *s, int n, int cs, float scale, const float *clr, float alpha, qboolean upper);
extern	int		kp_chat_cursor;		// PATCH: cursor position in chat_buffer

extern	console_t	con;

void Con_DrawCharacter (int cx, int line, int num);

void Con_CheckResize (void);
void Con_Init (void);
void Con_DrawConsole (float frac);
void Con_Print (char *txt);
void Con_CenteredPrint (char *text);
void Con_Clear_f (void);
void Con_DrawNotify (void);
void Con_ClearNotify (void);
void Con_ToggleConsole_f (void);
