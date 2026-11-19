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
#include <ctype.h>
#ifdef _WIN32
#include <io.h>
#endif
#include "client.h"
#include "../client/qmenu.h"

static int	m_main_cursor;

#define NUM_CURSOR_FRAMES 15

// KP-PORT (wrong cursor sound): retail's table at
// 0x454520 is in/move/out = menu1.wav (the click) for all three, and
// menu3.wav (0x45452C) only when M_PopMenu closes the last menu. Stock Q2's
// menu2/menu3 were used for moving and for every Escape.
static char *menu_in_sound		= "misc/menu1.wav";
static char *menu_move_sound	= "misc/menu1.wav";
static char *menu_out_sound		= "misc/menu1.wav";
static char *menu_close_sound	= "misc/menu3.wav";

void M_Menu_Main_f (void);
	void M_Menu_Game_f (void);
		void M_Menu_LoadGame_f (void);
		void M_Menu_SaveGame_f (void);
		void M_Menu_PlayerConfig_f (void);
			void M_Menu_DownloadOptions_f (void);
		void M_Menu_Credits_f( void );
	void M_Menu_Multiplayer_f( void );
		void M_Menu_JoinServer_f (void);
			void M_Menu_AddressBook_f( void );
		void M_Menu_StartServer_f (void);
			void M_Menu_DMOptions_f (void);
	void M_Menu_Video_f (void);
	void M_Menu_Options_f (void);
		void M_Menu_Keys_f (void);
	void M_Menu_Quit_f (void);

	void M_Menu_Credits( void );

qboolean	m_entersound;		// play after drawing a frame, so caching
								// won't disrupt the sound

void	(*m_drawfunc) (void);
const char *(*m_keyfunc) (int key);

//=============================================================================
/* Support Routines */

#define	MAX_MENU_DEPTH	8


typedef struct
{
	void	(*draw) (void);
	const char *(*key) (int k);
} menulayer_t;

menulayer_t	m_layers[MAX_MENU_DEPTH];
int		m_menudepth;

// KP-PORT (menu submenus + splash screen): forward
// declaration -- the real definition of M_Banner_Background() lives after
// KP_DrawMainMenuButton() below (in the MAIN MENU section), since it reuses
// that function and the kp_mainmenu_buttons/kp_mainmenu_state tables, which
// aren't declared yet at this point in the file.
void M_Banner_Background( void );

static void M_Banner( char *name )
{
	// KP-PORT: retail M_Banner 0x42C2D0 is a bare `retn`.
	// The backdrop every submenu sits on is drawn by Menu_Draw itself
	// (retail 0x43A8C0 calls sub_42BA40 first -- qmenu.c), and retail's pak
	// has no m_banner_* pictures.
}

void M_PushMenu ( void (*draw) (void), const char *(*key) (int k) )
{
	int		i;

	if (Cvar_VariableValue ("maxclients") == 1 
		&& Com_ServerState ())
		Cvar_Set ("paused", "1");

	// if this menu is already present, drop back to that level
	// to avoid stacking menus by hotkeys
	for (i=0 ; i<m_menudepth ; i++)
		if (m_layers[i].draw == draw &&
			m_layers[i].key == key)
		{
			m_menudepth = i;
		}

	if (i == m_menudepth)
	{
		if (m_menudepth >= MAX_MENU_DEPTH)
			Com_Error (ERR_FATAL, "M_PushMenu: MAX_MENU_DEPTH");
		m_layers[m_menudepth].draw = m_drawfunc;
		m_layers[m_menudepth].key = m_keyfunc;
		m_menudepth++;
	}

	m_drawfunc = draw;
	m_keyfunc = key;

	m_entersound = true;

	cls.key_dest = key_menu;
}

/*
PATCH (community patch v1.21p12, "larger menus"): menus live in a virtual
screen 600 lines high (the smaller side) when the real one is bigger; they
are laid out in it too, so the retail positions scale with it
*/
float M_Scale (void)
{
	int	m = viddef.width < viddef.height ? viddef.width : viddef.height;

	return m > 600 ? 600.0f / m : 0;
}
#define M_VIRTUAL(call)	{ SCR_BeginVirtual (M_Scale ()); call; SCR_EndVirtual (); }

static qboolean M_VirtualInit (qboolean (*init)(void))
{
	qboolean	r;

	SCR_BeginVirtual (M_Scale ());
	r = init ();
	SCR_EndVirtual ();
	return r;
}

qboolean	m_backdrop_up;	// KP-PORT: retail dword_69C3A4, see M_Banner_Background

void M_ForceMenuOff (void)
{
	// PATCH (community patch v1.21p12, P:sub_11012293): the current menu gets
	// an Escape first, so its own exit code runs (the player setup menu
	// leaked its model lists when the console was opened over it)
	static qboolean	inside;

	if (!inside && m_keyfunc && m_menudepth > 0)
	{
		inside = true;
		m_keyfunc (K_ESCAPE);
		inside = false;
	}

	m_backdrop_up = false;
	m_drawfunc = 0;
	m_keyfunc = 0;
	cls.key_dest = key_game;
	m_menudepth = 0;
	Key_ClearStates ();
	Cvar_Set ("paused", "0");
}

void M_PopMenu (void)
{
	S_StartLocalSound( menu_out_sound );
	if (m_menudepth < 1)
		Com_Error (ERR_FATAL, "M_PopMenu: depth < 1");
	m_menudepth--;

	m_drawfunc = m_layers[m_menudepth].draw;
	m_keyfunc = m_layers[m_menudepth].key;

	if (!m_menudepth)
	{
		M_ForceMenuOff ();
		S_StartLocalSound( menu_close_sound );	// KP-PORT: retail 0x42B7A3
	}
}


const char *Default_MenuKey( menuframework_s *m, int key )
{
	const char *sound = NULL;
	menucommon_s *item;

	if ( m )
	{
		if ( ( item = Menu_ItemAtCursor( m ) ) != 0 )
		{
			if ( item->type == MTYPE_FIELD )
			{
				if ( Field_Key( ( menufield_s * ) item, key ) )
					return NULL;
			}
		}
	}

	switch ( key )
	{
	case K_ESCAPE:
		M_PopMenu();
		return menu_out_sound;
	case K_KP_UPARROW:
	case K_UPARROW:
		if ( m )
		{
			m->cursor--;
			Menu_AdjustCursor( m, -1 );
			sound = menu_move_sound;
		}
		break;
	case K_TAB:
		if ( m )
		{
			m->cursor++;
			Menu_AdjustCursor( m, 1 );
			sound = menu_move_sound;
		}
		break;
	case K_KP_DOWNARROW:
	case K_DOWNARROW:
		if ( m )
		{
			m->cursor++;
			Menu_AdjustCursor( m, 1 );
			sound = menu_move_sound;
		}
		break;
	case K_KP_LEFTARROW:
	case K_LEFTARROW:
		if ( m )
		{
			Menu_SlideItem( m, -1 );
			sound = menu_move_sound;
		}
		break;
	case K_KP_RIGHTARROW:
	case K_RIGHTARROW:
		if ( m )
		{
			Menu_SlideItem( m, 1 );
			sound = menu_move_sound;
		}
		break;

	case K_MOUSE1:
	case K_MOUSE2:
	case K_MOUSE3:
	case K_JOY1:
	case K_JOY2:
	case K_JOY3:
	case K_JOY4:
	case K_AUX1:
	case K_AUX2:
	case K_AUX3:
	case K_AUX4:
	case K_AUX5:
	case K_AUX6:
	case K_AUX7:
	case K_AUX8:
	case K_AUX9:
	case K_AUX10:
	case K_AUX11:
	case K_AUX12:
	case K_AUX13:
	case K_AUX14:
	case K_AUX15:
	case K_AUX16:
	case K_AUX17:
	case K_AUX18:
	case K_AUX19:
	case K_AUX20:
	case K_AUX21:
	case K_AUX22:
	case K_AUX23:
	case K_AUX24:
	case K_AUX25:
	case K_AUX26:
	case K_AUX27:
	case K_AUX28:
	case K_AUX29:
	case K_AUX30:
	case K_AUX31:
	case K_AUX32:
		
	case K_KP_ENTER:
	case K_ENTER:
		if ( m )
			Menu_SelectItem( m );
		sound = menu_move_sound;
		break;
	}

	return sound;
}

//=============================================================================

/*
================
M_DrawCharacter

Draws one solid graphics character
cx and cy are in 320*240 coordinates, and will be centered on
higher res screens.
================
*/
void M_DrawCharacter (int cx, int cy, int num)
{
	re.DrawChar ( cx + ((viddef.width - 320)>>1), cy + ((viddef.height - 240)>>1), num);
}

void M_Print (int cx, int cy, char *str)
{
	while (*str)
	{
		M_DrawCharacter (cx, cy, (*str)+128);
		str++;
		cx += 8;
	}
}

void M_PrintWhite (int cx, int cy, char *str)
{
	while (*str)
	{
		M_DrawCharacter (cx, cy, *str);
		str++;
		cx += 8;
	}
}

void M_DrawPic (int x, int y, char *pic)
{
	re.DrawPic (x + ((viddef.width - 320)>>1), y + ((viddef.height - 240)>>1), pic);
}


/*
=============
M_DrawCursor

Draws an animating cursor with the point at
x,y.  The pic will extend to the left of x,
and both above and below y.
=============
*/
void M_DrawCursor( int x, int y, int f )
{
	char	cursorname[80];
	static qboolean cached;

	if ( !cached )
	{
		int i;

		for ( i = 0; i < NUM_CURSOR_FRAMES; i++ )
		{
			Com_sprintf( cursorname, sizeof( cursorname ), "m_cursor%d", i );

			re.RegisterPic( cursorname );
		}
		cached = true;
	}

	Com_sprintf( cursorname, sizeof(cursorname), "m_cursor%d", f );
	re.DrawPic( x, y, cursorname );
}

void M_DrawTextBox (int x, int y, int width, int lines)
{
	int		cx, cy;
	int		n;

	// draw left side
	cx = x;
	cy = y;
	M_DrawCharacter (cx, cy, 1);
	for (n = 0; n < lines; n++)
	{
		cy += 8;
		M_DrawCharacter (cx, cy, 4);
	}
	M_DrawCharacter (cx, cy+8, 7);

	// draw middle
	cx += 8;
	while (width > 0)
	{
		cy = y;
		M_DrawCharacter (cx, cy, 2);
		for (n = 0; n < lines; n++)
		{
			cy += 8;
			M_DrawCharacter (cx, cy, 5);
		}
		M_DrawCharacter (cx, cy+8, 8);
		width -= 1;
		cx += 8;
	}

	// draw right side
	cy = y;
	M_DrawCharacter (cx, cy, 3);
	for (n = 0; n < lines; n++)
	{
		cy += 8;
		M_DrawCharacter (cx, cy, 6);
	}
	M_DrawCharacter (cx, cy+8, 9);
}

		
/*
=======================================================================

MAIN MENU

=======================================================================
*/
#define	MAIN_ITEMS	5


// Kingpin main menu: ported from retail sub_42BA40 (verified via IDA
// decompile, not guessed). Retail draws a background layer,
// a scaled "main.tga" panel, the "kingpin.tga" logo, and 5 bitmap
// buttons that crossfade between 3 art states (base/"2"/"3") over a
// 12-step counter (0-4 -> base, 5-9 -> "2", 10-11 -> "3") ticking every
// ~25ms: the selected button's counter ramps up toward 11, every other
// button's ramps down toward 0, which reads as buttons "settling" in
// and out of focus. Retail also nudges the selected button by a couple
// pixels on a ~1/32 per-tick random roll (kept here) and plays
// misc/menuamb.wav every 500 ms (KP_MenuAmbient).
//
// Button positions are retail's exact reference-resolution (640x480)
// coordinates, read directly out of the data table at 0x454538:
//   m_game 108,65 / m_gang 64,105 / m_option 56,155 / m_visuals 100,201 / m_exit 98,237
typedef struct
{
	const char	*name;
	int			x, y;
} kp_mainmenu_button_t;

static const kp_mainmenu_button_t kp_mainmenu_buttons[MAIN_ITEMS] =
{
	{ "m_game",    108,  65 },
	{ "m_gang",     64, 105 },
	{ "m_option",   56, 155 },
	{ "m_visuals", 100, 201 },
	{ "m_exit",     98, 237 },
};

static int	kp_mainmenu_state[MAIN_ITEMS];	// 0-11 per-button crossfade counter, persists across frames

// retail sub_42BA40 (main menu and the backdrop of every menu): the menu
// ambience, S_StartLocalSound(0x454530 -> "misc/menuamb.wav") every 500 ms
// (timer dword_4805E0)
static void KP_MenuAmbient (void)
{
	static int	next;
	int			now = Sys_Milliseconds ();

	if (!next || now >= next)
	{
		S_StartLocalSound ("misc/menuamb.wav");
		next = now + 500;
	}
}

static void KP_DrawMainMenuButton (int i, float xscale, float yscale, int jitter)
{
	const char	*suffix;
	char		picname[32];
	int			w, h;

	if (kp_mainmenu_state[i] <= 4)
		suffix = "";
	else if (kp_mainmenu_state[i] <= 9)
		suffix = "2";
	else
		suffix = "3";

	Com_sprintf (picname, sizeof(picname), "/pics/%s%s.tga", kp_mainmenu_buttons[i].name, suffix);
	re.DrawGetPicSize (&w, &h, picname);
	re.DrawStretchPicAlpha (
		jitter + (int)(kp_mainmenu_buttons[i].x * xscale),
		jitter + (int)(kp_mainmenu_buttons[i].y * yscale),
		(int)(w * xscale), (int)(h * yscale), picname, 1.0f);
}

// KP-PORT: retail sub_42BA40 is one function for the main menu and the
// backdrop of every submenu (Menu_Draw 0x43A8C0 calls it first), so the
// buttons keep animating behind submenus. Every 25 ms (timer dword_4805E4)
// the counters step: an unselected button is drawn only while its counter
// is above 0 (main.tga carries the idle buttons) and counts down; the
// selected button counts up to 11 and is drawn last, nudged by 2 pixels on
// a 1-in-32 roll.
static int	kp_mainmenu_last_tick;

static void KP_MainMenuFrame (void)
{
	int		i, w, h, tick, jitter;
	float	xscale, yscale;
	qboolean	advance;

	xscale = viddef.width / 640.0f;
	yscale = viddef.height / 480.0f;

	m_backdrop_up = true;	// retail dword_69C3A4: V_RenderView skips the 3D view
	KP_MenuAmbient ();

	tick = Sys_Milliseconds ();
	advance = false;
	if (!kp_mainmenu_last_tick || tick >= kp_mainmenu_last_tick)
	{
		advance = true;
		kp_mainmenu_last_tick = tick + 25;
	}
	jitter = ((rand() & 0x1F) == 0x16) ? 2 : 0;

	re.DrawStretchPic (0, 0, viddef.width, viddef.height, "/pics/backround.tga");

	re.DrawGetPicSize (&w, &h, "/pics/main.tga");
	re.DrawStretchPic (0, 0, (int)(w * xscale), (int)(h * yscale), "/pics/main.tga");

	re.DrawGetPicSize (&w, &h, "/pics/kingpin.tga");
	re.DrawStretchPicAlpha ((int)(xscale * 373), (int)(yscale * 349),
		(int)(w * xscale), (int)(h * yscale), "/pics/kingpin.tga", 1.0f);

	for (i = 0; i < MAIN_ITEMS; i++)
	{
		if (i == m_main_cursor || !kp_mainmenu_state[i])
			continue;
		KP_DrawMainMenuButton (i, xscale, yscale, 0);
		if (advance)
			kp_mainmenu_state[i]--;
	}

	if (advance && kp_mainmenu_state[m_main_cursor] < 11)
		kp_mainmenu_state[m_main_cursor]++;
	KP_DrawMainMenuButton (m_main_cursor, xscale, yscale, jitter);
}

// KP-PORT (menu submenus + splash screen): real
// definition of the forward-declared M_Banner_Background() above -- reuses
// M_Main_Draw's own background/main-frame/logo/button-drawing logic
// (background + main.tga + kingpin.tga logo + all 5 main-menu buttons at
// their currently-persisted crossfade state); see KP_MainMenuFrame.
void M_Banner_Background( void )
{
	KP_MainMenuFrame ();

	// KP-PORT (menu background too dark): no dim here.
	// The only caller is Menu_Draw (qmenu.c), which then darkens with the
	// patch's 0.75 black (P:sub_11014750 hooked at Menu_Draw+0x7, around
	// retail sub_42BA40). An earlier version also ran DrawFadeScreen (0.8) here,
	// leaving the backdrop at 0.2 * 0.25 = 5% instead of the patch's 25%.
}

// KP-PORT (menu dimming/position + splash fade
// fix): real retail submenu list positioning (kingpin.exe sub_43A870 @
// 0x43A870). Decompile:
//   int __cdecl sub_43A870(_DWORD *a1) {
//     last = a1[a1[3] + 4];           // menu->items[menu->nitems - 1]
//     h = viddef_height_y - (last->y[+0xC] + 10);
//     a1[1] /*menu->y*/ = a1[72] /*y_offset*/ + h/4 + h/16;
//     a1[0] /*menu->x*/ = a1[71] /*x_offset*/ + a1[0] /*old x*/;
//     return a1[71] (unused);
//   }
// a1[71]/a1[72] are two Kingpin-only fields (offsets +0x11C/+0x120) that
// don't exist on stock Q2's menuframework_s -- every real *_MenuInit sets
// them as constants right after nitems=0, before adding items (recon/
// submenu_dump2.txt, submenu_dump6.txt, submenu_dump9.txt, video_offsets.txt
// -- see the per-caller x_offset/y_offset values at each call site below).
// This is called in place of stock Q2's Menu_Center(), which only computes
// menu->y = (viddef.height - height)/2 and never touches x at all -- the
// real reason submenu lists rendered too far left/center instead of near
// the screen's right edge (this port previously called Menu_Center or, for
// Options/LoadGame/SaveGame, no repositioning call at all). menuframework_s
// itself is kept unmodified (stock Q2 shape) -- the two extended fields are
// passed in as arguments instead of living on the struct.
void KP_Menu_PositionSubmenu( menuframework_s *menu, int x_offset, int y_offset )
{
	menucommon_s *last;
	int h;

	if ( menu->nitems <= 0 )
		return;

	last = ( menucommon_s * ) menu->items[menu->nitems - 1];
	h = viddef.height - ( last->y + 10 );

	menu->y = y_offset + h / 4 + h / 16;
	menu->x = menu->x + x_offset;
}

void M_Main_Draw (void)
{
	KP_MainMenuFrame ();	// retail sub_42BA40
}


const char *M_Main_Key (int key)
{
	const char *sound = menu_move_sound;

	switch (key)
	{
	case K_ESCAPE:
		M_PopMenu ();
		break;

	case K_KP_DOWNARROW:
	case K_DOWNARROW:
		if (++m_main_cursor >= MAIN_ITEMS)
			m_main_cursor = 0;
		return sound;

	case K_KP_UPARROW:
	case K_UPARROW:
		if (--m_main_cursor < 0)
			m_main_cursor = MAIN_ITEMS - 1;
		return sound;

	case K_KP_ENTER:
	case K_ENTER:
		m_entersound = true;

		switch (m_main_cursor)
		{
		case 0:
			M_Menu_Game_f ();
			break;

		case 1:
			M_Menu_Multiplayer_f();
			break;

		case 2:
			M_Menu_Options_f ();
			break;

		case 3:
			M_Menu_Video_f ();
			break;

		case 4:
			M_Menu_Quit_f ();
			break;
		}
	}

	return NULL;
}


void M_Menu_Main_f (void)
{
	M_PushMenu (M_Main_Draw, M_Main_Key);
}

/*
=======================================================================

MULTIPLAYER MENU

=======================================================================
*/
static menuframework_s	s_multiplayer_menu;
static menuaction_s		s_join_network_server_action;
static menuaction_s		s_start_network_server_action;
static menuaction_s		s_player_setup_action;
// Retail Multiplayer_MenuInit (0x42C040) sets up a " get new skins" item
// (dword_460C20, callback sub_42C220: WinExec("explorer.exe
// http://www.planetkingpin.com/westside") and quit) but never adds it to the
// menu; the port does the same. The "play on heat.net" item (locale-gated,
// a defunct 1999 service) is disabled by the patch and not ported.
static menuaction_s		s_get_new_skins_action;
static void Multiplayer_MenuDraw (void)
{
	M_Banner( "m_banner_multiplayer" );

	Menu_AdjustCursor( &s_multiplayer_menu, 1 );
	Menu_Draw( &s_multiplayer_menu );
}

static void PlayerSetupFunc( void *unused )
{
	M_Menu_PlayerConfig_f();
}

static void JoinNetworkServerFunc( void *unused )
{
	M_Menu_JoinServer_f();
}

static void StartNetworkServerFunc( void *unused )
{
	M_Menu_StartServer_f ();
}

// KP-PORT (menu submenus + splash screen): real
// retail sub_42C220; unreachable, the item is never added (see above)
static void GetNewSkinsFunc( void *unused )
{
	Com_Printf( "http://www.planetkingpin.com/westside\n" );
}
void Multiplayer_MenuInit( void )
{
	s_multiplayer_menu.x = viddef.width * 0.50 - 64;
	s_multiplayer_menu.nitems = 0;

	s_join_network_server_action.generic.type	= MTYPE_ACTION;
	s_join_network_server_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_join_network_server_action.generic.x		= 0;
	s_join_network_server_action.generic.y		= 0;
	s_join_network_server_action.generic.name	= " join network server";
	s_join_network_server_action.generic.callback = JoinNetworkServerFunc;

	s_start_network_server_action.generic.type	= MTYPE_ACTION;
	s_start_network_server_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_start_network_server_action.generic.x		= 0;
	s_start_network_server_action.generic.y		= 10;
	s_start_network_server_action.generic.name	= " start network server";
	s_start_network_server_action.generic.callback = StartNetworkServerFunc;

	s_player_setup_action.generic.type	= MTYPE_ACTION;
	s_player_setup_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_player_setup_action.generic.x		= 0;
	s_player_setup_action.generic.y		= 20;
	s_player_setup_action.generic.name	= " player setup";
	s_player_setup_action.generic.callback = PlayerSetupFunc;

	// KP-PORT (menu submenus + splash screen):
	// real retail y=45 (sub_42C040's non-heat.net path: v1=30, then
	// "get new skins" y = v1+15 = 45 -- recon/submenu_dump2.txt).
	s_get_new_skins_action.generic.type	= MTYPE_ACTION;
	s_get_new_skins_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_get_new_skins_action.generic.x		= 0;
	s_get_new_skins_action.generic.y		= 45;
	s_get_new_skins_action.generic.name	= " get new skins";
	s_get_new_skins_action.generic.callback = GetNewSkinsFunc;

	Menu_AddItem( &s_multiplayer_menu, ( void * ) &s_join_network_server_action );
	Menu_AddItem( &s_multiplayer_menu, ( void * ) &s_start_network_server_action );
	Menu_AddItem( &s_multiplayer_menu, ( void * ) &s_player_setup_action );
	// (retail never adds s_get_new_skins_action)

	Menu_SetStatusBar( &s_multiplayer_menu, NULL );

	// KP-PORT: retail KP_Menu_PositionSubmenu 0x43A870, now
	// together with the menu font's +width/5 shift (qmenu.c Menu_DrawChar)
	KP_Menu_PositionSubmenu( &s_multiplayer_menu, 0, 15 );
}

const char *Multiplayer_MenuKey( int key )
{
	return Default_MenuKey( &s_multiplayer_menu, key );
}

void M_Menu_Multiplayer_f( void )
{
	M_VIRTUAL( Multiplayer_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( Multiplayer_MenuDraw, Multiplayer_MenuKey );
}

/*
=======================================================================

KEYS MENU

=======================================================================
*/
// KP-PORT: retail bind table off_454598 (31 entries, read
// straight from kingpin.exe .data): Kingpin labels ("sneak", notebook pages)
// plus activate, holster, flashlight, hud, reload and the three hire orders.
char *bindnames[][2] =
{
{"+attack", 		"attack"},
{"weapnext", 		"next weapon"},
{"+forward", 		"walk forward"},
{"+back", 			"backpedal"},
{"+left", 			"turn left"},
{"+right", 			"turn right"},
{"+speed", 			"sneak"},
{"+moveleft", 		"step left"},
{"+moveright", 		"step right"},
{"+strafe", 		"sidestep"},
{"+lookup", 		"look up"},
{"+lookdown", 		"look down"},
{"centerview", 		"center view"},
{"+mlook", 			"mouse look"},
{"+klook", 			"keyboard look"},
{"+moveup",			"up / jump"},
{"+movedown",		"down / crouch"},
{"inven",			"inventory"},
{"invuse",			"use item"},
{"invdrop",			"drop item"},
{"invprev",			"prev notebook page"},
{"invnext",			"next notebook page"},
{"cmd help", 		"notebook" },
{"+activate",		"activate" },
{"holster",			"holster" },
{"flashlight",		"flashlight" },
{"hud",				"hud" },
{"reload",			"reload" },
{"key1",			"Positive / Follow" },
{"key2",			"Give Special Orders" },
{"key3",			"Negative /   Hold" },
// PATCH (community patch v1.21p12, bindnames copy at P:0x11060B08): "weapon
// key binding", "chat key binding"
{"messagemode",		"chat" },
{"messagemode2",	"team chat" },
{"weapprev",		"previous weapon" },
{"use pipe",		"pipe" },
{"use pistol",		"pistol" },
{"use shotgun",		"shotgun" },
{"use tommygun",	"tommygun" },
{"use heavy machinegun",	"heavy machinegun" },
{"use grenade launcher",	"grenade launcher" },
{"use bazooka",		"bazooka" },
{"use flamethrower",	"flamethrower" },
{ 0, 0 }
};
#define	KP_NUM_BINDS	42

int				keys_cursor;
static int		bind_grab;

static menuframework_s	s_keys_menu;
static menuaction_s		s_keys_actions[KP_NUM_BINDS];	// KP-PORT: one per bindnames entry
static menuseparator_s	s_keys_separators[2];	// retail 0x47E150 (the patch adds it twice)

static void M_UnbindCommand (char *command)
{
	int		j;
	int		l;
	char	*b;

	l = strlen(command);

	for (j=0 ; j<256 ; j++)
	{
		b = keybindings[j];
		if (!b)
			continue;
		if (!strncmp (b, command, l) )
			Key_SetBinding (j, "");
	}
}

static void M_FindKeysForCommand (char *command, int *twokeys)
{
	int		count;
	int		j;
	int		l;
	char	*b;

	twokeys[0] = twokeys[1] = -1;
	l = strlen(command);
	count = 0;

	for (j=0 ; j<256 ; j++)
	{
		b = keybindings[j];
		if (!b)
			continue;
		// PATCH (community patch v1.21p12, 0x0042CD8C): exact case-insensitive
		// match; the prefix compare matched e.g. "use pistol" for other
		// commands starting with the same text
		if (!Q_stricmp (b, command) )
		{
			twokeys[count] = j;
			count++;
			if (count == 2)
				break;
		}
	}
}

static void KeyCursorDrawFunc( menuframework_s *menu )
{
	// KP-PORT: retail sub_42CBE0 -- console font, shifted by width/5.
	// PATCH (community patch v1.21p12, P:sub_11014609): 10 px rows, and the
	// grab marker is the alternate-colour '=' (189)
	if ( bind_grab )
		re.DrawChar( menu->x + viddef.width / 5, menu->y + menu->cursor * 10, 189 );
	else
		re.DrawChar( menu->x + viddef.width / 5, menu->y + menu->cursor * 10, 12 + ( ( int ) ( Sys_Milliseconds() / 250 ) & 1 ) );
}

static void DrawKeyBindingFunc( void *self )
{
	int keys[2];
	menuaction_s *a = ( menuaction_s * ) self;

	M_FindKeysForCommand( bindnames[a->generic.localdata[0]][0], keys);
		
	if (keys[0] == -1)
	{
		Menu_DrawString( a->generic.x + a->generic.parent->x + 16, a->generic.y + a->generic.parent->y, "???" );
	}
	else
	{
		int x;
		const char *name;

		name = Key_KeynumToString (keys[0]);

		Menu_DrawString( a->generic.x + a->generic.parent->x + 16, a->generic.y + a->generic.parent->y, name );

		x = strlen(name) * 8;

		if (keys[1] != -1)
		{
			Menu_DrawString( a->generic.x + a->generic.parent->x + 24 + x, a->generic.y + a->generic.parent->y, "or" );
			Menu_DrawString( a->generic.x + a->generic.parent->x + 48 + x, a->generic.y + a->generic.parent->y, Key_KeynumToString (keys[1]) );
		}
	}
}

static void KeyBindingFunc( void *self )
{
	menuaction_s *a = ( menuaction_s * ) self;

	// PATCH (community patch v1.21p12, 0x0042D01F / P:sub_11014681): fix for
	// "when changing a control that has 2 keys set, they are unset before a
	// new key is pressed, making it impossible to cancel" -- the unbind now
	// happens in Keys_MenuKey once a key is actually pressed
	bind_grab = true;

	Menu_SetStatusBar( &s_keys_menu, "press a key or button for this action" );
}

static void Keys_AddBind( int i )
{
	memset( &s_keys_actions[i], 0, sizeof( s_keys_actions[i] ) );
	s_keys_actions[i].generic.type	= MTYPE_ACTION;
	s_keys_actions[i].generic.flags	= QMF_GRAYED;
	s_keys_actions[i].generic.x		= 0;
	s_keys_actions[i].generic.y		= s_keys_menu.nitems * 10;	// PATCH: 10 apart (retail 9)
	s_keys_actions[i].generic.ownerdraw = DrawKeyBindingFunc;
	s_keys_actions[i].generic.localdata[0] = i;
	s_keys_actions[i].generic.name	= bindnames[i][1];
	Menu_AddItem( &s_keys_menu, ( void * ) &s_keys_actions[i] );
}

static void Keys_AddSeparator( int n )
{
	memset( &s_keys_separators[n], 0, sizeof( s_keys_separators[n] ) );
	s_keys_separators[n].generic.type	= MTYPE_SEPARATOR;
	s_keys_separators[n].generic.y		= s_keys_menu.nitems * 10;
	Menu_AddItem( &s_keys_menu, ( void * ) &s_keys_separators[n] );
}

static void Keys_MenuInit( void )
{
	int i;

	// KP-PORT: retail Keys_MenuInit 0x42C300 -- grayed action items drawn
	// by DrawKeyBindingFunc, with an empty separator row before the three
	// hire orders.
	// PATCH (community patch v1.21p12, 0x0042C9DF and P:sub_11014690): "next
	// weapon" moves down; after the hire orders come chat and team chat, the
	// separator again, next weapon, previous weapon and the eight weapons;
	// every row is 10 px apart.
	s_keys_menu.x = viddef.width * 0.50;
	s_keys_menu.nitems = 0;
	s_keys_menu.cursordraw = KeyCursorDrawFunc;

	Keys_AddBind( 0 );
	for ( i = 2; i < 28; i++ )
		Keys_AddBind( i );
	Keys_AddSeparator( 0 );
	for ( i = 28; i < 33; i++ )		// hire orders, chat, team chat
		Keys_AddBind( i );
	Keys_AddSeparator( 1 );
	Keys_AddBind( 1 );				// next weapon
	for ( i = 33; i < KP_NUM_BINDS; i++ )
		Keys_AddBind( i );

	Menu_SetStatusBar( &s_keys_menu, "enter to change, backspace to clear" );
	// KP-PORT: retail KP_Menu_PositionSubmenu 0x43A870, now
	// together with the menu font's +width/5 shift (qmenu.c Menu_DrawChar)
	KP_Menu_PositionSubmenu( &s_keys_menu, 10, -30 );
}

static void Keys_MenuDraw (void)
{
	Menu_AdjustCursor( &s_keys_menu, 1 );
	Menu_Draw( &s_keys_menu );
}

static const char *Keys_MenuKey( int key )
{
	menuaction_s *item = ( menuaction_s * ) Menu_ItemAtCursor( &s_keys_menu );

	if ( bind_grab )
	{	
		if ( key != K_ESCAPE && key != '`' )
		{
			char cmd[1024];
			int keys[2];

			// PATCH: see KeyBindingFunc
			M_FindKeysForCommand( bindnames[item->generic.localdata[0]][0], keys );
			if (keys[1] != -1)
				M_UnbindCommand( bindnames[item->generic.localdata[0]][0] );

			Com_sprintf (cmd, sizeof(cmd), "bind \"%s\" \"%s\"\n", Key_KeynumToString(key), bindnames[item->generic.localdata[0]][0]);
			Cbuf_InsertText (cmd);
		}
		
		Menu_SetStatusBar( &s_keys_menu, "enter to change, backspace to clear" );
		bind_grab = false;
		return menu_out_sound;
	}

	switch ( key )
	{
	case K_KP_ENTER:
	case K_ENTER:
		KeyBindingFunc( item );
		return menu_in_sound;
	case K_BACKSPACE:		// delete bindings
	case K_DEL:				// delete bindings
	case K_KP_DEL:
		M_UnbindCommand( bindnames[item->generic.localdata[0]][0] );
		return menu_out_sound;
	default:
		return Default_MenuKey( &s_keys_menu, key );
	}
}

void M_Menu_Keys_f (void)
{
	M_VIRTUAL( Keys_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( Keys_MenuDraw, Keys_MenuKey );
}


/*
=======================================================================

CONTROLS MENU

=======================================================================
*/
static cvar_t *win_allowalttab;
static cvar_t *hudtalk;
static cvar_t *hudguys;
static cvar_t *cl_captions;
static cvar_t *cl_fireworks;
static cvar_t *r_directional_lighting;
static cvar_t *cl_oldchat;
static cvar_t *cl_bloodtime;
static cvar_t *props_cvar;			// Kingpin: real cvar name is "props"; renamed here to avoid clashing with kpgame's own props global (different module)
extern cvar_t *in_joystick;

static menuframework_s	s_options_menu;
static menuaction_s		s_options_defaults_action;
static menuaction_s		s_options_customize_options_action;
static menuslider_s		s_options_sensitivity_slider;
static menulist_s		s_options_freelook_box;
static menulist_s		s_options_alttab_box;
static menulist_s		s_options_talkicons_box;
static menulist_s		s_options_hireicons_box;
static menulist_s		s_options_captions_box;
static menuslider_s	s_options_fireworks_slider;
static menulist_s		s_options_directionallighting_box;
static menulist_s		s_options_oldchat_box;
static menuslider_s	s_options_bloodtime_slider;
static menulist_s		s_options_props_box;
static menulist_s		s_options_alwaysrun_box;
static menulist_s		s_options_invertmouse_box;
static menulist_s		s_options_lookspring_box;
static menulist_s		s_options_lookstrafe_box;
static menulist_s		s_options_crosshair_box;

// PATCH (community patch v1.21p12, P:sub_110133E9): "more crosshairs" -- the
// list is "none" + the retail names, then one entry per extra pics/chN.pcx or
// .tga found in sequence (up to 30 in total, stopping at the first missing one)
static const char **KP_CrosshairNames (const char **retail)
{
	static char		numbers[31][4];
	static const char	*names[32];
	int		n, i;
	char	path[MAX_QPATH];

	for (n = 0; retail[n] && n < 31; n++)
		names[n] = retail[n];
	for ( ; n < 31; n++)
	{
		Com_sprintf (path, sizeof(path), "pics/ch%i.pcx", n);
		if (FS_LoadFile (path, NULL) == -1)
		{
			Com_sprintf (path, sizeof(path), "pics/ch%i.tga", n);
			if (FS_LoadFile (path, NULL) == -1)
				break;
		}
		Com_sprintf (numbers[n], sizeof(numbers[n]), "%i", n);
		names[n] = numbers[n];
	}
	names[n] = 0;
	for (i = n + 1; i < 32; i++)
		names[i] = 0;
	return names;
}

static void KP_ClampCrosshairItem (void)
{
	int	n = 0;

	if (s_options_crosshair_box.itemnames)
		while (s_options_crosshair_box.itemnames[n])
			n++;
	if (s_options_crosshair_box.curvalue < 0 || s_options_crosshair_box.curvalue >= n)
		s_options_crosshair_box.curvalue = 0;
}
static menuslider_s		s_options_sfxvolume_slider;
static menulist_s		s_options_joystick_box;
static menulist_s		s_options_cdvolume_box;
static menulist_s		s_options_quality_list;
static menulist_s		s_options_compatibility_list;
static menulist_s		s_options_console_action;

static void CrosshairFunc( void *unused )
{
	Cvar_SetValue( "crosshair", s_options_crosshair_box.curvalue );
}

static void JoystickFunc( void *unused )
{
	Cvar_SetValue( "in_joystick", s_options_joystick_box.curvalue );
}

static void CustomizeControlsFunc( void *unused )
{
	M_Menu_Keys_f();
}

static void AlwaysRunFunc( void *unused )
{
	Cvar_SetValue( "cl_run", s_options_alwaysrun_box.curvalue );
}

static void FreeLookFunc( void *unused )
{
	Cvar_SetValue( "freelook", s_options_freelook_box.curvalue );
}

static void MouseSpeedFunc( void *unused )
{
	Cvar_SetValue( "sensitivity", s_options_sensitivity_slider.curvalue / 2.0F );
}

// Kingpin: the following callbacks (through PropsFunc) are new relative to
// stock Quake II -- ported from retail Options_MenuInit (sub_42D050 @
// 0x42D050) and its per-item callback functions, decompiled via IDA.
static void AllowAltTabFunc( void *unused )
{
	Cvar_SetValue( "win_allowalttab", s_options_alttab_box.curvalue );
}

static void TalkIconsFunc( void *unused )
{
	Cvar_SetValue( "hudtalk", s_options_talkicons_box.curvalue );
}

static void HireIconsFunc( void *unused )
{
	Cvar_SetValue( "hudguys", s_options_hireicons_box.curvalue );
}

static void CaptionsFunc( void *unused )
{
	Cvar_SetValue( "cl_captions", s_options_captions_box.curvalue );
}

static void FireworksFunc( void *unused )
{
	Cvar_SetValue( "cl_fireworks", s_options_fireworks_slider.curvalue );
}

static void DirectionalLightingFunc( void *unused )
{
	Cvar_SetValue( "r_directional_lighting", s_options_directionallighting_box.curvalue );
}

static void OldChatFunc( void *unused )
{
	Cvar_SetValue( "cl_oldchat", s_options_oldchat_box.curvalue );
}

static void BloodTimeFunc( void *unused )
{
	Cvar_SetValue( "cl_bloodtime", s_options_bloodtime_slider.curvalue );
}

static void PropsFunc( void *unused )
{
	Cvar_SetValue( "props", s_options_props_box.curvalue );

	// retail: toggling props off/on also issues the hideprops/showprops
	// server command (sub_42D9B0 @ 0x42D9B0)
	if ( s_options_props_box.curvalue != 0 )
		Cbuf_AddText( "cmd hideprops\n" );
	else
		Cbuf_AddText( "cmd showprops\n" );
}

static float ClampCvar( float min, float max, float value )
{
	if ( value < min ) return min;
	if ( value > max ) return max;
	return value;
}

static void ControlsSetMenuItemValues( void )
{
	s_options_sfxvolume_slider.curvalue		= Cvar_VariableValue( "s_volume" ) * 10;
	s_options_cdvolume_box.curvalue 		= !Cvar_VariableValue("cd_nocd");
	s_options_quality_list.curvalue			= !Cvar_VariableValue( "s_loadas8bit" );
	s_options_sensitivity_slider.curvalue	= ( sensitivity->value ) * 2;

	Cvar_SetValue( "cl_run", ClampCvar( 0, 1, cl_run->value ) );
	s_options_alwaysrun_box.curvalue		= cl_run->value;

	s_options_invertmouse_box.curvalue		= m_pitch->value < 0;

	Cvar_SetValue( "lookspring", ClampCvar( 0, 1, lookspring->value ) );
	s_options_lookspring_box.curvalue		= lookspring->value;

	Cvar_SetValue( "lookstrafe", ClampCvar( 0, 1, lookstrafe->value ) );
	s_options_lookstrafe_box.curvalue		= lookstrafe->value;

	Cvar_SetValue( "freelook", ClampCvar( 0, 1, freelook->value ) );
	s_options_freelook_box.curvalue			= freelook->value;

	// PATCH (community patch v1.21p12): no 0..3 clamp ("more crosshairs")
	s_options_crosshair_box.curvalue		= crosshair->value;
	KP_ClampCrosshairItem ();

	Cvar_SetValue( "in_joystick", ClampCvar( 0, 1, in_joystick->value ) );
	s_options_joystick_box.curvalue		= in_joystick->value;

	Cvar_SetValue( "hudtalk", ClampCvar( 0, 1, hudtalk->value ) );
	s_options_talkicons_box.curvalue		= hudtalk->value;

	Cvar_SetValue( "hudguys", ClampCvar( 0, 1, hudguys->value ) );
	s_options_hireicons_box.curvalue		= hudguys->value;

	Cvar_SetValue( "cl_captions", ClampCvar( 0, 1, cl_captions->value ) );
	s_options_captions_box.curvalue		= cl_captions->value;

	// retail 0x42D9F0: the slider is capped at 3, the cvar is not written
	s_options_fireworks_slider.curvalue	= cl_fireworks->value;
	if (s_options_fireworks_slider.curvalue > 3)
		s_options_fireworks_slider.curvalue = 3;

	Cvar_SetValue( "r_directional_lighting", ClampCvar( 0, 2, r_directional_lighting->value ) );	// PATCH: 2 = hybrid
	s_options_directionallighting_box.curvalue	= r_directional_lighting->value;

	Cvar_SetValue( "cl_oldchat", ClampCvar( 0, 1, cl_oldchat->value ) );
	s_options_oldchat_box.curvalue			= cl_oldchat->value;

	// retail does not clamp/write back blood time here -- it just mirrors
	// the cvar's current value onto the slider (sub_42D9F0 @ 0x42D9F0)
	s_options_bloodtime_slider.curvalue	= cl_bloodtime->value;

	Cvar_SetValue( "props", ClampCvar( 0, 1, props_cvar->value ) );
	s_options_props_box.curvalue			= props_cvar->value;

	s_options_alttab_box.curvalue			= win_allowalttab->value;
}

static void ControlsResetDefaultsFunc( void *unused )
{
	Cbuf_AddText ("exec default.cfg\n");
	Cbuf_Execute();

	ControlsSetMenuItemValues();
}

static void InvertMouseFunc( void *unused )
{
	Cvar_SetValue( "m_pitch", -m_pitch->value );
}

static void LookspringFunc( void *unused )
{
	Cvar_SetValue( "lookspring", !lookspring->value );
}

static void LookstrafeFunc( void *unused )
{
	Cvar_SetValue( "lookstrafe", !lookstrafe->value );
}

static void UpdateVolumeFunc( void *unused )
{
	Cvar_SetValue( "s_volume", s_options_sfxvolume_slider.curvalue / 10 );
}

static void UpdateCDVolumeFunc( void *unused )
{
	Cvar_SetValue( "cd_nocd", !s_options_cdvolume_box.curvalue );
}

static void ConsoleFunc( void *unused )
{
	/*
	** the proper way to do this is probably to have ToggleConsole_f accept a parameter
	*/
	extern void Key_ClearTyping( void );

	if ( cl.attractloop )
	{
		Cbuf_AddText ("killserver\n");
		return;
	}

	Key_ClearTyping ();
	Con_ClearNotify ();

	M_ForceMenuOff ();
	cls.key_dest = key_console;
}

static void UpdateSoundQualityFunc( void *unused )
{
	if ( s_options_quality_list.curvalue )
	{
		Cvar_SetValue( "s_khz", 22 );
		Cvar_SetValue( "s_loadas8bit", false );
	}
	else
	{
		Cvar_SetValue( "s_khz", 11 );
		Cvar_SetValue( "s_loadas8bit", true );
	}
	
	Cvar_SetValue( "s_primary", s_options_compatibility_list.curvalue );

	// KP-PORT: retail UpdateSoundQualityFunc 0x42DF40 prints the three lines
	// at (180, 192/200/208) with no text box
	M_Print( 180, 192, "Restarting the sound system. This" );
	M_Print( 180, 200, "could take up to a minute, so" );
	M_Print( 180, 208, "please be patient." );

	// the text won't show up unless we do a buffer swap
	re.EndFrame();

	CL_Snd_Restart_f();
}

/*
=======================================================================

PATCH (community patch v1.21p12, P:sub_110133E9): the options menu rebuilt
after the volume/CD items -- sound (custom model sounds, reverb, buffer,
mute when inactive), raw mouse, the retail mouse items, crosshair (list of
every pics/chN, size, colour, names), the talk/hire/captions icons, console
(brightness, opacity, font size, line width, notification lines, chat
lines, old chat display), auto-redownload, screenshots (format, naming), lower cpu
usage, alt-tab/enter, F12, customize controls and (always) go to console.
"sound quality" (always high now), "sound compatibility", "props", "reset
defaults", and the items that moved to the visuals menu (fireworks, blood
time, directional lighting) are gone. Port additions: "gib sound every
bounce" (snd_gibsplash) and "prop prediction fix" (cl_predict_fix).

=======================================================================
*/
static menulist_s	s_opt_models_box, s_opt_reverb_box, s_opt_focus_box, s_opt_rawmouse_box;
static menulist_s	s_opt_gibsplash_box;	// port addition: snd_gibsplash
static menulist_s	s_opt_predictfix_box;	// port addition: cl_predict_fix
static menuslider_s	s_opt_mixahead_slider;
static menulist_s	s_opt_chsize_box, s_opt_chcolor_box, s_opt_chnames_box;
static menuslider_s	s_opt_conbright_slider, s_opt_conalpha_slider;
static menulist_s	s_opt_conscale_box;
static menufield_s	s_opt_conwidth_field, s_opt_notify_field, s_opt_chatlines_field;
static menulist_s	s_opt_redownload_box, s_opt_shotformat_box, s_opt_shotname_box;
static menulist_s	s_opt_cpusleep_box, s_opt_f12_box;

static const char	*kp_chcolor_values[] = { "", "999", "900", "090", "009", "990", "909", "099", "090-900", "999-900" };
static const char	*kp_chcolor_names[] = { "default", "white", "red", "green", "blue", "yellow", "magenta", "cyan", "health", "health2", 0, 0 };
static char			kp_chcolor_custom[16];

static void KP_OptSetValue (const char *name, float v)
{
	Cvar_SetValue ((char *)name, v);
}

static void OptModelsFunc (void *u)		{ KP_OptSetValue ("s_models", s_opt_models_box.curvalue); }
static void OptReverbFunc (void *u)		{ KP_OptSetValue ("s_reverb", s_opt_reverb_box.curvalue); }
static void OptGibSplashFunc (void *u)	{ KP_OptSetValue ("snd_gibsplash", s_opt_gibsplash_box.curvalue); }
static void OptPredictFixFunc (void *u)	{ KP_OptSetValue ("cl_predict_fix", s_opt_predictfix_box.curvalue); }
static void OptMixaheadFunc (void *u)	{ KP_OptSetValue ("s_mixahead", 0.06f + s_opt_mixahead_slider.curvalue / 50.0f); }
static void OptFocusFunc (void *u)		{ KP_OptSetValue ("s_focus", s_opt_focus_box.curvalue); }
static void OptRawMouseFunc (void *u)	{ KP_OptSetValue ("in_mouse", s_opt_rawmouse_box.curvalue ? 2 : 1); }
static void OptChSizeFunc (void *u)		{ KP_OptSetValue ("crosshairsize", s_opt_chsize_box.curvalue + 1); }
static void OptChNamesFunc (void *u)	{ KP_OptSetValue ("crosshairnames", s_opt_chnames_box.curvalue); }
static void OptConBrightFunc (void *u)	{ KP_OptSetValue ("con_brightness", s_opt_conbright_slider.curvalue / 10.0f); }
static void OptConAlphaFunc (void *u)	{ KP_OptSetValue ("con_alpha", s_opt_conalpha_slider.curvalue / 10.0f); }
static void OptConScaleFunc (void *u)
{
	KP_OptSetValue ("con_scale", s_opt_conscale_box.curvalue ? (s_opt_conscale_box.curvalue + 7) * 0.125f : 0);
}
static void OptRedownloadFunc (void *u)	{ KP_OptSetValue ("cl_redownload", s_opt_redownload_box.curvalue); }
static void OptShotFormatFunc (void *u)
{
	static const int	q[] = { 95, 85, 90, 95, 100, 0 };

	if (s_opt_shotformat_box.curvalue > 0)
		KP_OptSetValue ("screenshot_quality", q[s_opt_shotformat_box.curvalue]);
}
static void OptShotNameFunc (void *u)	{ KP_OptSetValue ("screenshot_name", s_opt_shotname_box.curvalue); }
static void OptCpuSleepFunc (void *u)	{ KP_OptSetValue ("cpusleep", s_opt_cpusleep_box.curvalue); }
static void OptChColorFunc (void *u)
{
	int	i = s_opt_chcolor_box.curvalue;

	if (i < 10)
		Cvar_Set ("crosshaircolor", (char *)kp_chcolor_values[i]);
	else
		Cvar_Set ("crosshaircolor", kp_chcolor_custom);
}
static void OptF12Func (void *u)
{
	if (s_opt_f12_box.curvalue == 1)
		Key_SetBinding (K_F12, "quit");
	else if (s_opt_f12_box.curvalue == 2)
		Key_SetBinding (K_F12, "menu_quit");
	else
		Key_SetBinding (K_F12, "");
}

static void KP_OptSpin (menulist_s *s, int y, char *name, void (*cb)(void *), const char **names, int value)
{
	s->generic.type = MTYPE_SPINCONTROL;
	s->generic.x = 0;
	s->generic.y = y;
	s->generic.name = name;
	s->generic.callback = cb;
	s->itemnames = names;
	s->curvalue = value;
}

static void KP_OptSlider (menuslider_s *s, int y, char *name, void (*cb)(void *), int max, float value)
{
	s->generic.type = MTYPE_SLIDER;
	s->generic.x = 0;
	s->generic.y = y;
	s->generic.name = name;
	s->generic.callback = cb;
	s->minvalue = 0;
	s->maxvalue = max;
	s->curvalue = value;
}

static void KP_OptField (menufield_s *f, int y, char *name, int len, const char *value)
{
	memset (f, 0, sizeof(*f));
	f->generic.type = MTYPE_FIELD;
	f->generic.flags = QMF_NUMBERSONLY;
	f->generic.x = 0;
	f->generic.y = y;
	f->generic.name = name;
	f->length = len;
	f->visible_length = len;
	Q_strncpyz (f->buffer, value, sizeof(f->buffer));
	f->cursor = strlen (f->buffer);
}

/*
** the text fields write their cvars when the menu is left (P:sub_11013DAD)
*/
static void KP_OptFieldsToCvars (void)
{
	if (s_opt_conwidth_field.buffer[0])
		Cvar_SetValue ("con_maxwidth", atoi (s_opt_conwidth_field.buffer));
	if (s_opt_notify_field.buffer[0])
		Cvar_SetValue ("con_notifylines", atoi (s_opt_notify_field.buffer));
	if (s_opt_chatlines_field.buffer[0])
		Cvar_SetValue ("cl_chatlines", atoi (s_opt_chatlines_field.buffer));
}

static void KP_Options_AddPatchItems (int y)
{
	static const char	*yesno_names[] = { "no", "yes", 0 };
	static const char	*reverb_names[] = { "off", "original", "new", 0 };
	static const char	*size_names[] = { "1x", "2x", "3x", 0 };
	static const char	*names_names[] = { "off", "bottom", "below", "above", 0 };
	static const char	*scale_names[] = { "auto", "100%", "113%", "125%", "138%", "150%", "163%", "175%", "188%", "200%", 0 };
	static const char	*format_names[] = { "jpeg", "jpeg (85% qual)", "jpeg (90% qual)", "jpeg (95% qual)", "jpeg (100% qual)", "targa", 0 };
	static const char	*naming_names[] = { "default", "map", 0 };
	static const char	*f12_names[] = { "no", "yes", "ask", 0 };
	char	*cc, *bind;
	int		i, v;
	float	f;

	// sound
	KP_OptSpin (&s_opt_models_box, y, "custom model sounds", OptModelsFunc, yesno_names, Cvar_VariableValue ("s_models") != 0);	y += 10;
	v = (int)Cvar_VariableValue ("s_reverb");
	KP_OptSpin (&s_opt_reverb_box, y, "reverb", OptReverbFunc, reverb_names, v < 0 ? 0 : v > 2 ? 2 : v);	y += 10;
	// port addition (not in the patch): gib sound on each bounce, snd_gibsplash
	KP_OptSpin (&s_opt_gibsplash_box, y, "gib sound every bounce", OptGibSplashFunc, yesno_names, Cvar_VariableValue ("snd_gibsplash") != 0);	y += 10;
	KP_OptSlider (&s_opt_mixahead_slider, y, "buffer / delay", OptMixaheadFunc, 7,
		(Cvar_VariableValue ("s_mixahead") - 0.06f) * 50);	y += 10;
	KP_OptSpin (&s_opt_focus_box, y, "mute when inactive", OptFocusFunc, yesno_names, Cvar_VariableValue ("s_focus") != 0);	y += 20;
	KP_OptSpin (&s_opt_rawmouse_box, y, "raw mouse input", OptRawMouseFunc, yesno_names, Cvar_VariableValue ("in_mouse") == 2);	y += 10;
	Menu_AddItem (&s_options_menu, &s_opt_models_box);
	Menu_AddItem (&s_options_menu, &s_opt_reverb_box);
	Menu_AddItem (&s_options_menu, &s_opt_gibsplash_box);
	Menu_AddItem (&s_options_menu, &s_opt_mixahead_slider);
	Menu_AddItem (&s_options_menu, &s_opt_focus_box);
	Menu_AddItem (&s_options_menu, &s_opt_rawmouse_box);

	// the retail mouse items, in the patch's order (P:sub_110133E9); "sound
	// compatibility" is not re-added (the patch's jump skips it)
	s_options_sensitivity_slider.generic.y = y;	y += 10;
	s_options_invertmouse_box.generic.y = y;	y += 10;
	s_options_freelook_box.generic.y = y;		y += 10;
	s_options_lookspring_box.generic.y = y;		y += 10;
	s_options_lookstrafe_box.generic.y = y;		y += 10;
	s_options_alwaysrun_box.generic.y = y;		y += 10;
	s_options_joystick_box.generic.y = y;		y += 20;
	Menu_AddItem (&s_options_menu, &s_options_sensitivity_slider);
	Menu_AddItem (&s_options_menu, &s_options_invertmouse_box);
	Menu_AddItem (&s_options_menu, &s_options_freelook_box);
	Menu_AddItem (&s_options_menu, &s_options_lookspring_box);
	Menu_AddItem (&s_options_menu, &s_options_lookstrafe_box);
	Menu_AddItem (&s_options_menu, &s_options_alwaysrun_box);
	Menu_AddItem (&s_options_menu, &s_options_joystick_box);

	// crosshair
	s_options_crosshair_box.generic.y = y;	y += 10;
	Menu_AddItem (&s_options_menu, &s_options_crosshair_box);
	f = Cvar_VariableValue ("crosshairsize") - 1;
	KP_OptSpin (&s_opt_chsize_box, y, "crosshair size", OptChSizeFunc, size_names, f < 0 ? 0 : f > 2 ? 2 : (int)f);	y += 10;
	cc = Cvar_VariableString ("crosshaircolor");
	for (i = 0; i < 10 && strcmp (cc, kp_chcolor_values[i]); i++)
		;
	if (i == 10)
	{
		Q_strncpyz (kp_chcolor_custom, cc, sizeof(kp_chcolor_custom));
		kp_chcolor_names[10] = "custom";
	}
	else
		kp_chcolor_names[10] = 0;
	KP_OptSpin (&s_opt_chcolor_box, y, "crosshair color", OptChColorFunc, kp_chcolor_names, i);	y += 10;
	v = (int)Cvar_VariableValue ("crosshairnames");
	KP_OptSpin (&s_opt_chnames_box, y, "crosshair names", OptChNamesFunc, names_names, v < 0 ? 0 : v > 3 ? 3 : v);	y += 20;
	Menu_AddItem (&s_options_menu, &s_opt_chsize_box);
	Menu_AddItem (&s_options_menu, &s_opt_chcolor_box);
	Menu_AddItem (&s_options_menu, &s_opt_chnames_box);

	// the retail HUD items
	s_options_talkicons_box.generic.y = y;	y += 10;
	s_options_hireicons_box.generic.y = y;	y += 10;
	s_options_captions_box.generic.y = y;	y += 20;
	Menu_AddItem (&s_options_menu, &s_options_talkicons_box);
	Menu_AddItem (&s_options_menu, &s_options_hireicons_box);
	Menu_AddItem (&s_options_menu, &s_options_captions_box);

	// console
	KP_OptSlider (&s_opt_conbright_slider, y, "console brightness", OptConBrightFunc, 10, Cvar_VariableValue ("con_brightness") * 10);	y += 10;
	KP_OptSlider (&s_opt_conalpha_slider, y, "console opacity", OptConAlphaFunc, 10, Cvar_VariableValue ("con_alpha") * 10);	y += 10;
	f = Cvar_VariableValue ("con_scale");
	v = f <= 0 ? 0 : (int)(f / 0.125f + 0.5f) - 7;
	KP_OptSpin (&s_opt_conscale_box, y, "console font size", OptConScaleFunc, scale_names, v < 0 ? 0 : v > 9 ? 9 : v);	y += 10;
	KP_OptField (&s_opt_conwidth_field, y, "console line width", 3, Cvar_VariableString ("con_maxwidth"));	y += 10;
	KP_OptField (&s_opt_notify_field, y, "notification lines", 2, Cvar_VariableString ("con_notifylines"));	y += 10;
	KP_OptField (&s_opt_chatlines_field, y, "chat display lines", 2, Cvar_VariableString ("cl_chatlines"));	y += 10;
	Menu_AddItem (&s_options_menu, &s_opt_conbright_slider);
	Menu_AddItem (&s_options_menu, &s_opt_conalpha_slider);
	Menu_AddItem (&s_options_menu, &s_opt_conscale_box);
	Menu_AddItem (&s_options_menu, &s_opt_conwidth_field);
	Menu_AddItem (&s_options_menu, &s_opt_notify_field);
	Menu_AddItem (&s_options_menu, &s_opt_chatlines_field);

	// the retail "old chat display" (the patch adds no "props" item)
	s_options_oldchat_box.generic.y = y;	y += 20;
	Menu_AddItem (&s_options_menu, &s_options_oldchat_box);

	// the rest
	KP_OptSpin (&s_opt_redownload_box, y, "auto-redownload", OptRedownloadFunc, yesno_names, Cvar_VariableValue ("cl_redownload") != 0);	y += 10;
	f = Cvar_VariableValue ("screenshot_quality");
	v = f < 1 ? 5 : f == 85 ? 1 : f == 90 ? 2 : f == 95 ? 3 : f == 100 ? 4 : 0;
	KP_OptSpin (&s_opt_shotformat_box, y, "screenshot format", OptShotFormatFunc, format_names, v);	y += 10;
	KP_OptSpin (&s_opt_shotname_box, y, "screenshot naming", OptShotNameFunc, naming_names, Cvar_VariableValue ("screenshot_name") != 0);	y += 10;
	KP_OptSpin (&s_opt_cpusleep_box, y, "lower cpu usage", OptCpuSleepFunc, yesno_names, Cvar_VariableValue ("cpusleep") != 0);	y += 10;
	// port addition (not in the patch): exact prop boxes for prediction in
	// local games, cl_predict_fix (cl_pred.c)
	KP_OptSpin (&s_opt_predictfix_box, y, "prop prediction fix", OptPredictFixFunc, yesno_names, Cvar_VariableValue ("cl_predict_fix") != 0);	y += 10;
	Menu_AddItem (&s_options_menu, &s_opt_redownload_box);
	Menu_AddItem (&s_options_menu, &s_opt_shotformat_box);
	Menu_AddItem (&s_options_menu, &s_opt_shotname_box);
	Menu_AddItem (&s_options_menu, &s_opt_cpusleep_box);
	Menu_AddItem (&s_options_menu, &s_opt_predictfix_box);
	s_options_alttab_box.generic.y = y;	y += 10;
	s_options_alttab_box.generic.name = "allow alt-tab/enter";
	Menu_AddItem (&s_options_menu, &s_options_alttab_box);
	bind = keybindings[K_F12];
	v = !bind ? 0 : !Q_stricmp (bind, "quit") ? 1 : !Q_stricmp (bind, "menu_quit") ? 2 : 0;
	KP_OptSpin (&s_opt_f12_box, y, "allow f12 to quit", OptF12Func, f12_names, v);	y += 20;
	Menu_AddItem (&s_options_menu, &s_opt_f12_box);

	s_options_customize_options_action.generic.y = y;	y += 10;
	s_options_console_action.generic.y = y;
	Menu_AddItem (&s_options_menu, &s_options_customize_options_action);
	Menu_AddItem (&s_options_menu, &s_options_console_action);
}

void Options_MenuInit( void )
{
	static const char *cd_music_items[] =
	{
		"disabled",
		"enabled",
		0
	};
	static const char *quality_items[] =
	{
		"low", "high", 0
	};

	static const char *compatibility_items[] =
	{
		"max compatibility", "max performance", 0
	};

	static const char *yesno_names[] =
	{
		"no",
		"yes",
		0
	};

	static const char *crosshair_names[] =
	{
		"none",
		"cross",
		"dot",
		"angle",
		0
	};

	win_allowalttab = Cvar_Get( "win_allowalttab", "1", CVAR_ARCHIVE );	// PATCH: default 1
	hudtalk = Cvar_Get( "hudtalk", "1", CVAR_ARCHIVE );
	hudguys = Cvar_Get( "hudguys", "1", CVAR_ARCHIVE );
	cl_captions = Cvar_Get( "cl_captions", "0", CVAR_ARCHIVE );
	cl_fireworks = Cvar_Get( "cl_fireworks", "1", CVAR_ARCHIVE );	// KP-PORT: retail default 1
	r_directional_lighting = Cvar_Get( "r_directional_lighting", "2", CVAR_ARCHIVE );	// PATCH: default hybrid
	cl_oldchat = Cvar_Get( "cl_oldchat", "0", CVAR_ARCHIVE );
	cl_bloodtime = Cvar_Get( "cl_bloodtime", "1", CVAR_ARCHIVE );	// KP-PORT: retail default "1" (CL_InitLocal 0x40EC30), was a guessed "3"
	props_cvar = Cvar_Get( "props", "1", CVAR_ARCHIVE );

	/*
	** configure controls menu and menu items
	*/
	s_options_menu.x = viddef.width / 2;
	s_options_menu.y = viddef.height / 2 - 58;
	s_options_menu.nitems = 0;

	s_options_sfxvolume_slider.generic.type	= MTYPE_SLIDER;
	s_options_sfxvolume_slider.generic.x	= 0;
	s_options_sfxvolume_slider.generic.y	= 0;
	s_options_sfxvolume_slider.generic.name	= "effects volume";
	s_options_sfxvolume_slider.generic.callback	= UpdateVolumeFunc;
	s_options_sfxvolume_slider.minvalue		= 0;
	s_options_sfxvolume_slider.maxvalue		= 10;
	s_options_sfxvolume_slider.curvalue		= Cvar_VariableValue( "s_volume" ) * 10;

	s_options_cdvolume_box.generic.type	= MTYPE_SPINCONTROL;
	s_options_cdvolume_box.generic.x		= 0;
	s_options_cdvolume_box.generic.y		= 10;
	s_options_cdvolume_box.generic.name	= "CD music";
	s_options_cdvolume_box.generic.callback	= UpdateCDVolumeFunc;
	s_options_cdvolume_box.itemnames		= cd_music_items;
	s_options_cdvolume_box.curvalue 		= !Cvar_VariableValue("cd_nocd");

	s_options_quality_list.generic.type	= MTYPE_SPINCONTROL;
	s_options_quality_list.generic.x		= 0;
	s_options_quality_list.generic.y		= 20;;
	s_options_quality_list.generic.name		= "sound quality";
	s_options_quality_list.generic.callback = UpdateSoundQualityFunc;
	s_options_quality_list.itemnames		= quality_items;
	s_options_quality_list.curvalue			= !Cvar_VariableValue( "s_loadas8bit" );

	s_options_compatibility_list.generic.type	= MTYPE_SPINCONTROL;
	s_options_compatibility_list.generic.x		= 0;
	s_options_compatibility_list.generic.y		= 30;
	s_options_compatibility_list.generic.name	= "sound compatibility";
	s_options_compatibility_list.generic.callback = UpdateSoundQualityFunc;
	s_options_compatibility_list.itemnames		= compatibility_items;
	s_options_compatibility_list.curvalue		= Cvar_VariableValue( "s_primary" );

	s_options_sensitivity_slider.generic.type	= MTYPE_SLIDER;
	s_options_sensitivity_slider.generic.x		= 0;
	s_options_sensitivity_slider.generic.y		= 50;
	s_options_sensitivity_slider.generic.name	= "mouse speed";
	s_options_sensitivity_slider.generic.callback = MouseSpeedFunc;
	s_options_sensitivity_slider.minvalue		= 2;
	s_options_sensitivity_slider.maxvalue		= 22;

	s_options_alwaysrun_box.generic.type = MTYPE_SPINCONTROL;
	s_options_alwaysrun_box.generic.x	= 0;
	s_options_alwaysrun_box.generic.y	= 60;
	s_options_alwaysrun_box.generic.name	= "always run";
	s_options_alwaysrun_box.generic.callback = AlwaysRunFunc;
	s_options_alwaysrun_box.itemnames = yesno_names;

	s_options_invertmouse_box.generic.type = MTYPE_SPINCONTROL;
	s_options_invertmouse_box.generic.x	= 0;
	s_options_invertmouse_box.generic.y	= 70;
	s_options_invertmouse_box.generic.name	= "invert mouse";
	s_options_invertmouse_box.generic.callback = InvertMouseFunc;
	s_options_invertmouse_box.itemnames = yesno_names;

	s_options_lookspring_box.generic.type = MTYPE_SPINCONTROL;
	s_options_lookspring_box.generic.x	= 0;
	s_options_lookspring_box.generic.y	= 80;
	s_options_lookspring_box.generic.name	= "lookspring";
	s_options_lookspring_box.generic.callback = LookspringFunc;
	s_options_lookspring_box.itemnames = yesno_names;

	s_options_lookstrafe_box.generic.type = MTYPE_SPINCONTROL;
	s_options_lookstrafe_box.generic.x	= 0;
	s_options_lookstrafe_box.generic.y	= 90;
	s_options_lookstrafe_box.generic.name	= "lookstrafe";
	s_options_lookstrafe_box.generic.callback = LookstrafeFunc;
	s_options_lookstrafe_box.itemnames = yesno_names;

	s_options_freelook_box.generic.type = MTYPE_SPINCONTROL;
	s_options_freelook_box.generic.x	= 0;
	s_options_freelook_box.generic.y	= 100;
	s_options_freelook_box.generic.name	= "free look";
	s_options_freelook_box.generic.callback = FreeLookFunc;
	s_options_freelook_box.itemnames = yesno_names;

	// Kingpin: retail order is "use joystick" before "crosshair" (swapped
	// vs. this port's previous order), confirmed via sub_42D050 decompile.
	s_options_joystick_box.generic.type = MTYPE_SPINCONTROL;
	s_options_joystick_box.generic.x	= 0;
	s_options_joystick_box.generic.y	= 110;
	s_options_joystick_box.generic.name	= "use joystick";
	s_options_joystick_box.generic.callback = JoystickFunc;
	s_options_joystick_box.itemnames = yesno_names;

	s_options_crosshair_box.generic.type = MTYPE_SPINCONTROL;
	s_options_crosshair_box.generic.x	= 0;
	s_options_crosshair_box.generic.y	= 130;
	s_options_crosshair_box.generic.name	= "crosshair";
	s_options_crosshair_box.generic.callback = CrosshairFunc;
	s_options_crosshair_box.itemnames = KP_CrosshairNames (crosshair_names);

	// Kingpin: the following 9 items (through "allow alt-tab") are new
	// relative to stock Quake II -- ported from retail Options_MenuInit
	// (sub_42D050 @ 0x42D050); order, cvar names and widget types (spin
	// vs. slider) confirmed via IDA decompile of that function.
	s_options_talkicons_box.generic.type = MTYPE_SPINCONTROL;
	s_options_talkicons_box.generic.x	= 0;
	s_options_talkicons_box.generic.y	= 140;
	s_options_talkicons_box.generic.name	= "talk icons";
	s_options_talkicons_box.generic.callback = TalkIconsFunc;
	s_options_talkicons_box.itemnames = yesno_names;

	s_options_hireicons_box.generic.type = MTYPE_SPINCONTROL;
	s_options_hireicons_box.generic.x	= 0;
	s_options_hireicons_box.generic.y	= 150;
	s_options_hireicons_box.generic.name	= "hire icons";
	s_options_hireicons_box.generic.callback = HireIconsFunc;
	s_options_hireicons_box.itemnames = yesno_names;

	s_options_captions_box.generic.type = MTYPE_SPINCONTROL;
	s_options_captions_box.generic.x	= 0;
	s_options_captions_box.generic.y	= 160;
	s_options_captions_box.generic.name	= "captions";
	s_options_captions_box.generic.callback = CaptionsFunc;
	s_options_captions_box.itemnames = yesno_names;

	s_options_fireworks_slider.generic.type	= MTYPE_SLIDER;
	s_options_fireworks_slider.generic.x	= 0;
	s_options_fireworks_slider.generic.y	= 180;
	s_options_fireworks_slider.generic.name	= "fireworks";
	s_options_fireworks_slider.generic.callback = FireworksFunc;
	s_options_fireworks_slider.minvalue	= 0;
	s_options_fireworks_slider.maxvalue	= 3;
	s_options_fireworks_slider.curvalue	= Cvar_VariableValue( "cl_fireworks" );

	s_options_directionallighting_box.generic.type = MTYPE_SPINCONTROL;
	s_options_directionallighting_box.generic.x	= 0;
	s_options_directionallighting_box.generic.y	= 190;
	s_options_directionallighting_box.generic.name	= "directional lighting";
	s_options_directionallighting_box.generic.callback = DirectionalLightingFunc;
	{
		// PATCH (community patch): third setting "hybrid" (lightmap floor)
		static const char *dirlight_names[] = { "no", "yes", "hybrid", 0 };
		s_options_directionallighting_box.itemnames = dirlight_names;
	}

	s_options_oldchat_box.generic.type = MTYPE_SPINCONTROL;
	s_options_oldchat_box.generic.x	= 0;
	s_options_oldchat_box.generic.y	= 200;
	s_options_oldchat_box.generic.name	= "old chat display";
	s_options_oldchat_box.generic.callback = OldChatFunc;
	s_options_oldchat_box.itemnames = yesno_names;

	s_options_bloodtime_slider.generic.type	= MTYPE_SLIDER;
	s_options_bloodtime_slider.generic.x	= 0;
	s_options_bloodtime_slider.generic.y	= 210;
	s_options_bloodtime_slider.generic.name	= "blood time";
	s_options_bloodtime_slider.generic.callback = BloodTimeFunc;
	s_options_bloodtime_slider.minvalue	= 0;
	s_options_bloodtime_slider.maxvalue	= 10;
	s_options_bloodtime_slider.curvalue	= Cvar_VariableValue( "cl_bloodtime" );

	s_options_props_box.generic.type = MTYPE_SPINCONTROL;
	s_options_props_box.generic.x	= 0;
	s_options_props_box.generic.y	= 220;
	s_options_props_box.generic.name	= "props";
	s_options_props_box.generic.callback = PropsFunc;
	s_options_props_box.itemnames = yesno_names;

	s_options_alttab_box.generic.type = MTYPE_SPINCONTROL;
	s_options_alttab_box.generic.x	= 0;
	s_options_alttab_box.generic.y	= 240;
	s_options_alttab_box.generic.name	= "allow alt-tab";
	s_options_alttab_box.generic.callback = AllowAltTabFunc;
	s_options_alttab_box.itemnames = yesno_names;

	s_options_customize_options_action.generic.type	= MTYPE_ACTION;
	s_options_customize_options_action.generic.x		= 0;
	s_options_customize_options_action.generic.y		= 260;
	s_options_customize_options_action.generic.name	= "customize controls";
	s_options_customize_options_action.generic.callback = CustomizeControlsFunc;

	s_options_defaults_action.generic.type	= MTYPE_ACTION;
	s_options_defaults_action.generic.x		= 0;
	s_options_defaults_action.generic.y		= 270;
	s_options_defaults_action.generic.name	= "reset defaults";
	s_options_defaults_action.generic.callback = ControlsResetDefaultsFunc;

	s_options_console_action.generic.type	= MTYPE_ACTION;
	s_options_console_action.generic.x		= 0;
	s_options_console_action.generic.y		= 280;
	s_options_console_action.generic.name	= "go to console";
	s_options_console_action.generic.callback = ConsoleFunc;

	ControlsSetMenuItemValues();

	// KP-PORT: retail Options_MenuInit 0x42D050 -- "CD music" only
	// without the parental lock
	// PATCH (community patch v1.21p12, 0x0042D686 -> P:sub_110133E9): the rest
	// of the menu is built by KP_Options_AddPatchItems
	{
		extern cvar_t	*cl_parental_lock;
		int		y = 10;

		Menu_AddItem( &s_options_menu, ( void * ) &s_options_sfxvolume_slider );
		if (!cl_parental_lock->value)
		{
			s_options_cdvolume_box.generic.y = y;
			Menu_AddItem( &s_options_menu, ( void * ) &s_options_cdvolume_box );
			y += 10;
		}
		KP_Options_AddPatchItems (y + 10);
	}

	// KP-PORT: retail KP_Menu_PositionSubmenu 0x43A870, now
	// together with the menu font's +width/5 shift (qmenu.c Menu_DrawChar)
	KP_Menu_PositionSubmenu( &s_options_menu, 30, -15 );
}

void Options_MenuDraw (void)
{
	M_Banner( "m_banner_options" );
	Menu_AdjustCursor( &s_options_menu, 1 );
	Menu_Draw( &s_options_menu );
}

const char *Options_MenuKey( int key )
{
	if ( key == K_ESCAPE )
	{
		KP_OptFieldsToCvars ();		// PATCH (P:sub_11013DAD)
		CL_WriteConfiguration ();	// retail 0x42E010 (the patch keeps it)
	}
	return Default_MenuKey( &s_options_menu, key );
}

void M_Menu_Options_f (void)
{
	M_VIRTUAL( Options_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu ( Options_MenuDraw, Options_MenuKey );
}

/*
=======================================================================

VIDEO MENU

=======================================================================
*/

void M_Menu_Video_f (void)
{
	M_VIRTUAL( VID_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( VID_MenuDraw, VID_MenuKey );
}

/*
=============================================================================

END GAME MENU

=============================================================================
*/
static int credits_start_time;
static const char **credits;
static char *creditsIndex[256];
static char *creditsBuffer;
// KP-PORT (RC1b): retail's credits (kingpin.exe string table off_4546DC,
// shown by M_Menu_Credits_f 0x42E1F0). Retail always uses this list -- no
// "credits" file, no Xatrix/Rogue/id selection -- over /pics/credits.tga.
static const char *kpcredits[] =
{
	"+KINGPIN",
	"+LIFE OF CRIME",
	"",
	"+BY",
	"",
	"+XATRIX ENTERTAINMENT, INC.",
	"",
	"",
	"",
	"",
	"",
	"",
	"+ORIGINAL CONCEPT, DESIGN AND DIRECTION",
	"Drew Markham",
	"",
	"",
	"+LEAD PROGRAMMER",
	"Rafael Paiz",
	"",
	"",
	"+CG SUPERVISOR AND ANIMATION DIRECTION",
	"Barry Dempsey",
	"",
	"",
	"+ART DIRECTION",
	"Michael \"Maxx\" Kaufman",
	"",
	"",
	"+TECHNICAL LEAD AND SENIOR LEVEL DESIGN",
	"Dan Koppel",
	"",
	"",
	"+SENIOR LEVEL DESIGN",
	"Mal Blackwell",
	"",
	"",
	"+A.I. AND EFFECTS PROGRAMMING",
	"Ryan Feltrin",
	"",
	"",
	"+CHARACTER ART AND DESIGN",
	"Corky Lehmkuhl",
	"",
	"",
	"+SENIOR ANIMATOR AND MODELER",
	"Jason Hoover",
	"",
	"",
	"+SENIOR GAME PROGRAMMER",
	"Joseph Aurili",
	"",
	"",
	"+ARTISTS",
	"Claire Praderie-Markham",
	"Viktor Antonov",
	"",
	"",
	"+LEVEL DESIGN",
	"Aaron Barber",
	"Richard Farrelly",
	"Alex Mayberry",
	"",
	"",
	"+LEAD CHARACTER ANIMATOR",
	"+AND MOTION CAPTURE",
	"Amit Doron",
	"",
	"",
	"+ANIMATOR",
	"Dominique Drozdz",
	"",
	"",
	"+GAME PROGRAMMING AND AUDIO ENGINEERING",
	"Sherman Archibald",
	"",
	"",
	"+ADDITIONAL TOOLS PROGRAMMING",
	"Robert Duffy",
	"Tim Wright",
	"Alexander Malmberg",
	"",
	"",
	"+3D CHARACTER ANIMATION TOOLS PROGRAMMING",
	"Gerry Tyra, SA Technology",
	"Mark Rubin",
	"",
	"",
	"+SOUND DESIGN AND FOLEY ARTIST",
	"Gary Bradfield",
	"",
	"",
	"+PRODUCTION COORDINATOR",
	"Vicki Sylvester",
	"",
	"",
	"+PRODUCTION ASSISTANT",
	"Joey Geiger",
	"",
	"",
	"+NETWORK ADMINISTRATION",
	"+AND ADDITIONAL DIALOG",
	"Steve Goldberg",
	"",
	"",
	"+ADMINISTRATION",
	"Max Yoshikawa",
	"Minnie Mayberry",
	"",
	"",
	"+ADDITIONAL BAG MAN MAPS",
	"Brandon Fish",
	"Dave \"KungFu\" Ward",
	"",
	"",
	"+GAME TESTERS",
	"Dan \"The Humongous\" Levin",
	"Edward \"Agent Smith\" Kang",
	"Chris Bokitch",
	"Mike Weber",
	"Steve Rosenthal",
	"",
	"",
	"+PRODUCTION BABIES",
	"Mark Benjamin Paiz",
	"Jake Harrison Kaufman",
	"Pauline Marie Markham",
	"",
	"",
	"",
	"",
	"",
	"",
	"+MUSIC WRITTEN AND PERFORMED",
	"+BY",
	"+CYPRESS HILL",
	"B-Real",
	"DJ Muggs",
	"Sen Dog",
	"Bobo",
	"",
	"",
	"",
	"",
	"",
	"",
	"+EXECUTIVE PRODUCERS",
	"Drew Markham",
	"Greg Goodrich",
	"",
	"",
	"",
	"",
	"",
	"",
	"+CHARACTER VOICES WRITTEN AND PERFORMED",
	"+BY",
	"Drew Markham",
	"",
	"",
	"+FEMALE VOICES",
	"Tasia Valenza",
	"Zeena Wild",
	"",
	"",
	"+ADDITIONAL VOICES",
	"B-Real",
	"DJ Muggs",
	"Sen Dog",
	"Bobo",
	"",
	"",
	"+MOTION CAPTURE ACTOR AND STUNTMAN",
	"Brian Simpson",
	"",
	"",
	"+MOTION CAPTURE ACTRESS",
	"Shawn Wolfe",
	"",
	"",
	"",
	"",
	"",
	"",
	"+SPECIAL THANKS",
	"+TO",
	"+OUR FRIENDS AT ID SOFTWARE",
	"",
	"John Carmack",
	"John Cash",
	"Adrian Carmack",
	"Kevin Cloud",
	"Kenneth Scott",
	"Paul Steed",
	"Graeme Devine",
	"Tim Willits",
	"Christian Antkow",
	"Paul Jaquays",
	"Brandon James",
	"Todd Hollenshead",
	"Anna Kang",
	"Miss Donna Jackson",
	"",
	"",
	"",
	"",
	"",
	"",
	"+SPECIAL THANKS",
	"+TO",
	"+INTERPLAY PRODUCTIONS",
	"",
	"",
	"+INTERPLAY KINGPIN",
	"Brian Fargo",
	"",
	"",
	"+VICE PRESIDENT OF MARKETING",
	"Cal Morrell",
	"",
	"",
	"+MARKETING MANAGER",
	"Alison Quirion",
	"",
	"",
	"+PUBLIC RELATIONS",
	"Erin Courtney",
	"Lisa Fleury",
	"",
	"",
	"+CONSIGLIERE",
	"Phil Terzian",
	"",
	"",
	"+INTERNATIONAL AFFAIRS",
	"Aileen McKeagney",
	"Richard Barker",
	"Sue Ganz-Schmitt",
	"Kellee McKeever",
	"",
	"",
	"+INTERPLAY PRODUCER",
	"Alan Barasch",
	"",
	"",
	"+ADDITIONAL PROGRAMMING",
	"Darren Monahan",
	"",
	"",
	"+VIDEO COMPRESSION",
	"Bill Stoudt",
	"",
	"",
	"+DIRECTOR OF QUALITY ASSURANCE",
	"Jeremy Barnes",
	"",
	"",
	"+QUALITY ASSURANCE MANAGERS",
	"Greg Baumeister",
	"Mike Motoda",
	"",
	"",
	"+PROJECT SUPERVISOR",
	"Jeremy Ray",
	"",
	"",
	"+COMPATIBILITY TECHNICIANS",
	"Josh Walters",
	"Derek Gibbs",
	"John Parker",
	"Dave Parkyn",
	"",
	"",
	"+IS TECHNICIANS",
	"Bill Delk",
	"Tom Quast",
	"",
	"",
	"+QUALITY ASSURANCE TESTERS",
	"Dany Martinez",
	"Ismael Quijano",
	"Richard Avalos",
	"Ed Hyland",
	"Henry Lee",
	"Rob Lark",
	"Shanna Takayama",
	"Kevin Osburn",
	"Jay Nielson",
	"Sean Johnson",
	"Rob Giampa",
	"Mark Holtzclaw",
	"Monica Vallejo",
	"Stephen Hearst",
	"Erik Hernandez",
	"Harold Kim",
	"Cory Nelson",
	"Don Pierce",
	"Gabriel Dibble",
	"Jason Holmes",
	"",
	"",
	"",
	"",
	"",
	"",
	"+SPECIAL THANKS",
	"+TO",
	"+ACTIVISION",
	"",
	"Marty Stratton",
	"Marc Bennett",
	"Steve Stringer",
	"Sean Dunn",
	"Mitch Lasky",
	"Brian Kelly",
	"",
	"",
	"+ACTIVISION QUALITY ASSURANCE",
	"Daniel Whittier",
	"Jeff Nachbaur",
	"Glenn Ige",
	"Michael Spann",
	"Gary Bolduc",
	"Eric Baudoin",
	"Mark Robertshaw",
	"Tim Vanlaw",
	"Jason Wong",
	"Neil Barizo",
	"",
	"",
	"",
	"",
	"",
	"",
	"+THE PRODUCERS WISH TO THANK FOR",
	"+ALL THEIR HELP AND SUPPORT",
	"",
	"Don Maggi",
	"Wes Stevens",
	"Tricia Eherman",
	"Jermaine Rogers",
	"Paul Vais",
	"Henk \"The Original Ripper\" Hartong",
	"Bill \"Weez\" Dugan",
	"Mary Jane",
	"",
	"",
	"",
	"",
	"",
	"",
	"+\"16 MEN TIL THERE'S NO MEN LEFT\"",
	"Written by: Louis Freese/ Lawrence Muggerud",
	"",
	"(C)1998 BMG SONGS, INC. (ASCAP)/",
	"HITS FROM DA BONG MUSIC (ASCAP)/",
	"SOUL ASSASSINS MUSIC/",
	"MCA MUSIC PUBLISHING.",
	"All Rights On Behalf Of Hits From Da Bong Music.",
	"Administered By BMG Songs, Inc.",
	"",
	"Performed by Cypress Hill",
	"Courtesy of Ruffhouse/Columbia Records",
	"by arrangement with Sony Music New Media Licensing",
	"",
	"",
	"",
	"",
	"+\"LIGHTNING STRIKES\"",
	"Written by: Louis Freese/ Senen Reyes/",
	"Lawrence Muggerud",
	"",
	"(C)1998 BMG SONGS, INC.(ASCAP)/",
	"HITS FROM DA BONG MUSIC (ASCAP)/",
	"PHREAKAS ADA PHUNK MUSIC (ASCAP)/",
	"SOUL ASSASSINS MUSIC/",
	"MCA MUSIC PUBLISHING.",
	"All Rights On Behalf Of Hits From Da Bong Music",
	"And Phreakas Ada Phunk Music.",
	"Administered By BMG Songs, Inc.",
	"",
	"Performed by Cypress Hill",
	"Courtesy of Ruffhouse/Columbia Records",
	"by arrangement with Sony Music New Media Licensing",
	"",
	"",
	"",
	"",
	"+\"CHECKMATE\"",
	"Written by: Louis Freese/ Senen Reyes/",
	"Lawrence Muggerud",
	"",
	"(C)1998 BMG SONGS, INC.(ASCAP)/",
	"HITS FROM DA BONG MUSIC (ASCAP)/",
	"PHREAKAS ADA PHUNK MUSIC (ASCAP)/",
	"SOUL ASSASSINS MUSIC/",
	"MCA MUSIC PUBLISHING.",
	"All Rights On Behalf Of Hits From Da Bong Music",
	"And Phreakas Ada Phunk Music.",
	"Administered By BMG Songs, Inc.",
	"",
	"Performed by Cypress Hill",
	"Courtesy of Ruffhouse/Columbia Records",
	"by arrangement with Sony Music New Media Licensing",
	"",
	"",
	"",
	"",
	"For more information contact us at",
	"",
	"+WWW.CYPRESSONLINE.COM",
	"",
	"",
	"",
	"",
	"",
	"",
	"The characters and incidents portrayed and",
	"the names herein are fictitious, and any",
	"similarity to the name, character or history",
	"of any person living or dead is entirely",
	"coincidental and unintentional.",
	"",
	"Celebrity voices are impersonated",
	"",
	"",
	"",
	"",
	"",
	"",
	"KINGPIN: Life of Crime: (c)1999 Xatrix",
	"Entertainment, Inc. All rights reserved.",
	"This product contains software technology",
	"licensed from ID Software, Inc. (\"ID Technology\").",
	"ID Technology (c)1996, 1997, 1998, 1999",
	"ID Software, Inc. All rights reserved",
	"Kingpin, Kingpin: Life of Crime, Interplay,",
	"the Interplay logo, and \"By Gamers. For Gamers.\"",
	"are trademarks of Interplay Productions.",
	"Xatrix and the Xatrix logo are trademarks of",
	"Xatrix Entertainment, Inc. All rights reserved.",
	"",
	"",
	"",
	"",
	"",
	"",
	"+www.xatrix.com",
	"",
	"",
	"",
	"",
	"",
	"",
	0
};



void M_Credits_MenuDraw( void )
{
	int i, y;

	// KP-PORT (RC1b): retail M_Credits_MenuDraw (0x42E070) draws the credits
	// backdrop stretched over the screen first
	re.DrawStretchPic (0, 0, viddef.width, viddef.height, "/pics/credits.tga");

	/*
	** draw the credits
	*/
	for ( i = 0, y = viddef.height - ( ( cls.realtime - credits_start_time ) / 40.0F ); credits[i] && y < viddef.height; y += 10, i++ )
	{
		int j, stringoffset = 0;
		int bold = false;

		if ( y <= -8 )
			continue;

		if ( credits[i][0] == '+' )
		{
			bold = true;
			stringoffset = 1;
		}
		else
		{
			bold = false;
			stringoffset = 0;
		}

		for ( j = 0; credits[i][j+stringoffset]; j++ )
		{
			int x;

			x = ( viddef.width - strlen( credits[i] ) * 8 - stringoffset * 8 ) / 2 + ( j + stringoffset ) * 8;

			if ( bold )
				re.DrawChar( x, y, credits[i][j+stringoffset] + 128 );
			else
				re.DrawChar( x, y, credits[i][j+stringoffset] );
		}
	}

	if ( y < 0 )
		credits_start_time = cls.realtime;
}

const char *M_Credits_Key( int key )
{
	switch (key)
	{
	case K_ESCAPE:
		if (creditsBuffer)
			FS_FreeFile (creditsBuffer);
		M_PopMenu ();
		break;
	}

	return menu_out_sound;

}

extern int Developer_searchpath (int who);

void M_Menu_Credits_f( void )
{
	// KP-PORT (RC1b): retail (0x42E1F0) just points at its own list; the Q2
	// "credits" file / id / Xatrix / Rogue selection is gone.
	creditsBuffer = NULL;
	credits = kpcredits;

	credits_start_time = cls.realtime;
	M_PushMenu( M_Credits_MenuDraw, M_Credits_Key);
}

/*
=============================================================================

GAME MENU

=============================================================================
*/

static int		m_game_cursor;

static menuframework_s	s_game_menu;
static menuaction_s		s_novice_game_action;
static menuaction_s		s_easy_game_action;
static menuaction_s		s_medium_game_action;
static menuaction_s		s_hard_game_action;
static menuaction_s		s_real_game_action;static menuaction_s		s_load_game_action;
static menuaction_s		s_save_game_action;
static menuaction_s		s_credits_action;
static menuseparator_s	s_blankline;

static void StartGame( void )
{
	// disable updates and start the cinematic going
	cl.servercount = -1;
	M_ForceMenuOff ();
	Cvar_SetValue( "deathmatch", 0 );
	// KP-PORT: retail StartGame 0x42E4A0 sets neither coop nor Rogue's gamerules

	Cbuf_AddText ("loading ; killserver ; wait ; newgame\n");
	cls.key_dest = key_game;
}

// KP-PORT (menu submenus + splash screen): retail's
// real Game_MenuInit (sub_42E230, recon/submenu_dump2.txt) has 5 difficulty
// levels -- novice/easy/medium/hard/real -- not 3. The real skill cvar's
// 0-4 range is independently confirmed by genuine Kingpin SDK AI code
// (e.g. kpgame/AI_BITCH.C, AI_THUG.C, etc.: "1.0 - (skill->value/4.0)" and
// "if (skill->value >= 3)"), not just the menu decompile -- so this is a
// real correctness fix, not only new buttons: the old 0/1/2 scale meant
// "hard" never actually reached skill>=3, leaving those genuine SDK
// harder-AI branches unreachable from the menu. Callbacks are numbered by
// MENU POSITION on this confirmed 0-4 scale; the retail decompile's exact
// per-item callback POINTER pairing is not blindly trusted (all 5 retail
// skill-setting callbacks are near-identical templates, so bindiff-style pointer/symbol matching across them is weak
// evidence for anything beyond "this is one of the skill callbacks").
static void NoviceGameFunc( void *data )
{
	Cvar_ForceSet( "skill", "0" );
	StartGame();
}

static void EasyGameFunc( void *data )
{
	Cvar_ForceSet( "skill", "1" );
	StartGame();
}

static void MediumGameFunc( void *data )
{
	Cvar_ForceSet( "skill", "2" );
	StartGame();
}

static void HardGameFunc( void *data )
{
	Cvar_ForceSet( "skill", "3" );
	StartGame();
}

static void RealGameFunc( void *data )
{
	Cvar_ForceSet( "skill", "4" );
	StartGame();
}
static void LoadGameFunc( void *unused )
{
	M_Menu_LoadGame_f ();
}

static void SaveGameFunc( void *unused )
{
	M_Menu_SaveGame_f();
}

static void CreditsFunc( void *unused )
{
	M_Menu_Credits_f();
}

void Game_MenuInit( void )
{
	// KP-PORT (menu submenus + splash screen):
	// real retail item names/order (sub_42E230) -- novice/easy/medium/
	// hard/real, not just easy/medium/hard. See the callback block above
	// for the skill-value-range evidence.
	static const char *difficulty_names[] =
	{
		"novice",
		"easy",
		"medium",
		"hard",
		"real",
		0
	};

	s_game_menu.x = viddef.width * 0.50;
	s_game_menu.nitems = 0;

	// KP-PORT (menu submenus + splash screen):
	// new item, retail y=0 (recon/submenu_dump2.txt: dword_47F9A4 =
	// "novice", y=0) -- existing items below shifted down by 10 to make
	// room, matching retail's own y spacing (0/10/20/30/41).
	s_novice_game_action.generic.type	= MTYPE_ACTION;
	s_novice_game_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_novice_game_action.generic.x		= 0;
	s_novice_game_action.generic.y		= 0;
	s_novice_game_action.generic.name	= "novice";
	s_novice_game_action.generic.callback = NoviceGameFunc;

	s_easy_game_action.generic.type	= MTYPE_ACTION;
	s_easy_game_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_easy_game_action.generic.x		= 0;
	s_easy_game_action.generic.y		= 10;
	s_easy_game_action.generic.name	= "easy";
	s_easy_game_action.generic.callback = EasyGameFunc;

	s_medium_game_action.generic.type	= MTYPE_ACTION;
	s_medium_game_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_medium_game_action.generic.x		= 0;
	s_medium_game_action.generic.y		= 20;
	s_medium_game_action.generic.name	= "medium";
	s_medium_game_action.generic.callback = MediumGameFunc;

	s_hard_game_action.generic.type	= MTYPE_ACTION;
	s_hard_game_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_hard_game_action.generic.x		= 0;
	s_hard_game_action.generic.y		= 30;
	s_hard_game_action.generic.name	= "hard";
	s_hard_game_action.generic.callback = HardGameFunc;

	// KP-PORT (menu submenus + splash screen):
	// new item, retail y=41 (recon/submenu_dump2.txt: dword_47D4EC =
	// "real", dword_47D4F4 = 41) -- rounded to 40 to match this file's
	// clean 10-step grid, same as every other item here.
	s_real_game_action.generic.type	= MTYPE_ACTION;
	s_real_game_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_real_game_action.generic.x		= 0;
	s_real_game_action.generic.y		= 41;	// KP-PORT: retail Game_MenuInit 0x42E230 y values 0/10/20/30/41/70/80/95
	s_real_game_action.generic.name	= "real";
	s_real_game_action.generic.callback = RealGameFunc;

	s_blankline.generic.type = MTYPE_SEPARATOR;

	s_load_game_action.generic.type	= MTYPE_ACTION;
	s_load_game_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_load_game_action.generic.x		= 0;
	s_load_game_action.generic.y		= 70;
	s_load_game_action.generic.name	= "load game";
	s_load_game_action.generic.callback = LoadGameFunc;

	s_save_game_action.generic.type	= MTYPE_ACTION;
	s_save_game_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_save_game_action.generic.x		= 0;
	s_save_game_action.generic.y		= 80;
	s_save_game_action.generic.name	= "save game";
	s_save_game_action.generic.callback = SaveGameFunc;

	s_credits_action.generic.type	= MTYPE_ACTION;
	s_credits_action.generic.flags  = QMF_LEFT_JUSTIFY;
	s_credits_action.generic.x		= 0;
	s_credits_action.generic.y		= 95;
	s_credits_action.generic.name	= "credits";
	s_credits_action.generic.callback = CreditsFunc;

	Menu_AddItem( &s_game_menu, ( void * ) &s_novice_game_action );
	Menu_AddItem( &s_game_menu, ( void * ) &s_easy_game_action );
	Menu_AddItem( &s_game_menu, ( void * ) &s_medium_game_action );
	Menu_AddItem( &s_game_menu, ( void * ) &s_hard_game_action );
	Menu_AddItem( &s_game_menu, ( void * ) &s_real_game_action );
	Menu_AddItem( &s_game_menu, ( void * ) &s_blankline );
	Menu_AddItem( &s_game_menu, ( void * ) &s_load_game_action );
	Menu_AddItem( &s_game_menu, ( void * ) &s_save_game_action );
	Menu_AddItem( &s_game_menu, ( void * ) &s_blankline );
	Menu_AddItem( &s_game_menu, ( void * ) &s_credits_action );

	// KP-PORT: retail KP_Menu_PositionSubmenu 0x43A870, now
	// together with the menu font's +width/5 shift (qmenu.c Menu_DrawChar)
	KP_Menu_PositionSubmenu( &s_game_menu, -50, 0 );
	s_game_menu.cursor = 2;		// KP-PORT: retail Game_MenuInit 0x42E230 opens on "medium"
}

void Game_MenuDraw( void )
{
	M_Banner( "m_banner_game" );
	Menu_AdjustCursor( &s_game_menu, 1 );
	Menu_Draw( &s_game_menu );
}

const char *Game_MenuKey( int key )
{
	return Default_MenuKey( &s_game_menu, key );
}

void M_Menu_Game_f (void)
{
	M_VIRTUAL( Game_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( Game_MenuDraw, Game_MenuKey );
	m_game_cursor = 1;
}

/*
=============================================================================

LOADGAME MENU

=============================================================================
*/

#define	MAX_SAVEGAMES	15

static menuframework_s	s_savegame_menu;

static menuframework_s	s_loadgame_menu;
static menuaction_s		s_loadgame_actions[MAX_SAVEGAMES];
// KP-PORT: retail's real
// LoadGame_MenuInit (kingpin.exe sub_42E6F0, recon/submenu_dump6.txt) draws a
// "Load Game" title/separator row at (x=20,y=0) above the save-slot list --
// this port had no title row at all. Added to match.
static menuseparator_s	s_loadgame_title;

char		m_savestrings[MAX_SAVEGAMES][32];
qboolean	m_savevalid[MAX_SAVEGAMES];

void Create_Savestrings (void)
{
	int		i;
	FILE	*f;
	char	name[MAX_OSPATH];

	for (i=0 ; i<MAX_SAVEGAMES ; i++)
	{
		Com_sprintf (name, sizeof(name), "%s/save/save%i/server.ssv", FS_Gamedir(), i);
		f = Q_fopen (name, "rb");
		if (!f)
		{
			Q_strlcpy (m_savestrings[i], "<EMPTY>", sizeof(m_savestrings[i]));
			m_savevalid[i] = false;
		}
		else
		{
			FS_Read (m_savestrings[i], sizeof(m_savestrings[i]), f);
			fclose (f);
			m_savevalid[i] = true;
		}
	}
}

void LoadGameCallback( void *self )
{
	menuaction_s *a = ( menuaction_s * ) self;

	if ( m_savevalid[ a->generic.localdata[0] ] )
		Cbuf_AddText (va("load save%i\n",  a->generic.localdata[0] ) );
	M_ForceMenuOff ();
}

void LoadGame_MenuInit( void )
{
	int i;

	s_loadgame_menu.x = viddef.width / 2 - 120;
	s_loadgame_menu.y = viddef.height / 2 - 58;
	s_loadgame_menu.nitems = 0;

	Create_Savestrings();

	// KP-PORT: real
	// retail LoadGame_MenuInit (sub_42E6F0) adds a "Load Game" title
	// separator at x=20,y=0 before the slot list -- ported.
	s_loadgame_title.generic.type = MTYPE_SEPARATOR;
	s_loadgame_title.generic.name = "Load Game";
	s_loadgame_title.generic.x    = 20;
	s_loadgame_title.generic.y    = 0;
	Menu_AddItem( &s_loadgame_menu, &s_loadgame_title );

	for ( i = 0; i < MAX_SAVEGAMES; i++ )
	{
		s_loadgame_actions[i].generic.name			= m_savestrings[i];
		s_loadgame_actions[i].generic.flags			= QMF_LEFT_JUSTIFY;
		s_loadgame_actions[i].generic.localdata[0]	= i;
		s_loadgame_actions[i].generic.callback		= LoadGameCallback;

		s_loadgame_actions[i].generic.x = 0;
		// KP-PORT: real retail y offsets
		// (sub_42E6F0: autosave slot y=30, slots 1-14 y=50..180 step 10)
		// are shifted down by the real "Load Game" title row above.
		s_loadgame_actions[i].generic.y = 30 + ( i ) * 10;
		if (i>0)	// separate from autosave
			s_loadgame_actions[i].generic.y += 10;

		s_loadgame_actions[i].generic.type = MTYPE_ACTION;

		Menu_AddItem( &s_loadgame_menu, &s_loadgame_actions[i] );
	}

	// KP-PORT: retail KP_Menu_PositionSubmenu 0x43A870, now
	// together with the menu font's +width/5 shift (qmenu.c Menu_DrawChar)
	KP_Menu_PositionSubmenu( &s_loadgame_menu, 90, -10 );

	// KP-PORT (RC1b): retail ends the init with `menu.cursor = 1` (sub_42E6F0
	// 0x47FC68), i.e. on the first slot. Item 0 is the title row, so starting at 0
	// left the blinking cursor on the title, above the slots.
	s_loadgame_menu.cursor = 1;
}

void LoadGame_MenuDraw( void )
{
	M_Banner( "m_banner_load_game" );
//	Menu_AdjustCursor( &s_loadgame_menu, 1 );
	Menu_Draw( &s_loadgame_menu );
}

const char *LoadGame_MenuKey( int key )
{
	if ( key == K_ESCAPE || key == K_ENTER )
	{
		s_savegame_menu.cursor = s_loadgame_menu.cursor - 1;
		if ( s_savegame_menu.cursor < 0 )
			s_savegame_menu.cursor = 0;
	}
	return Default_MenuKey( &s_loadgame_menu, key );
}

void M_Menu_LoadGame_f (void)
{
	M_VIRTUAL( LoadGame_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( LoadGame_MenuDraw, LoadGame_MenuKey );
}


/*
=============================================================================

SAVEGAME MENU

=============================================================================
*/
static menuframework_s	s_savegame_menu;
static menuaction_s		s_savegame_actions[MAX_SAVEGAMES];
// KP-PORT: retail's real
// SaveGame_MenuInit (sub_42E8C0, recon/submenu_dump6.txt) draws a
// "Save Game" title/separator row at (x=20,y=0) above the slot list --
// this port had no title row at all. Added to match.
static menuseparator_s	s_savegame_title;

void SaveGameCallback( void *self )
{
	menuaction_s *a = ( menuaction_s * ) self;

	Cbuf_AddText (va("save save%i\n", a->generic.localdata[0] ));
	M_ForceMenuOff ();
}

void SaveGame_MenuDraw( void )
{
	M_Banner( "m_banner_save_game" );
	Menu_AdjustCursor( &s_savegame_menu, 1 );
	Menu_Draw( &s_savegame_menu );
}

void SaveGame_MenuInit( void )
{
	int i;

	s_savegame_menu.x = viddef.width / 2 - 120;
	s_savegame_menu.y = viddef.height / 2 - 58;
	s_savegame_menu.nitems = 0;

	Create_Savestrings();

	// KP-PORT: real
	// retail SaveGame_MenuInit (sub_42E8C0) adds a "Save Game" title
	// separator at x=20,y=0 before the slot list -- ported.
	s_savegame_title.generic.type = MTYPE_SEPARATOR;
	s_savegame_title.generic.name = "Save Game";
	s_savegame_title.generic.x    = 20;
	s_savegame_title.generic.y    = 0;
	Menu_AddItem( &s_savegame_menu, &s_savegame_title );

	// don't include the autosave slot
	for ( i = 0; i < MAX_SAVEGAMES-1; i++ )
	{
		s_savegame_actions[i].generic.name = m_savestrings[i+1];
		s_savegame_actions[i].generic.localdata[0] = i+1;
		s_savegame_actions[i].generic.flags = QMF_LEFT_JUSTIFY;
		s_savegame_actions[i].generic.callback = SaveGameCallback;

		s_savegame_actions[i].generic.x = 0;
		// KP-PORT: real retail y offsets
		// (sub_42E8C0: slots y=30..160 step 10) shifted down by the real
		// "Save Game" title row above.
		s_savegame_actions[i].generic.y = 30 + ( i ) * 10;

		s_savegame_actions[i].generic.type = MTYPE_ACTION;

		Menu_AddItem( &s_savegame_menu, &s_savegame_actions[i] );
	}

	// KP-PORT: retail KP_Menu_PositionSubmenu 0x43A870, now
	// together with the menu font's +width/5 shift (qmenu.c Menu_DrawChar)
	KP_Menu_PositionSubmenu( &s_savegame_menu, 80, -10 );

	// KP-PORT (RC1b): retail ends the init with `menu.cursor = 1` (sub_42E8C0
	// 0x47F2F0), i.e. on the first slot. Item 0 is the title row, so starting at 0
	// left the blinking cursor on the title, above the slots.
	s_savegame_menu.cursor = 1;
}

const char *SaveGame_MenuKey( int key )
{
	if ( key == K_ENTER || key == K_ESCAPE )
	{
		s_loadgame_menu.cursor = s_savegame_menu.cursor - 1;
		if ( s_loadgame_menu.cursor < 0 )
			s_loadgame_menu.cursor = 0;
	}
	return Default_MenuKey( &s_savegame_menu, key );
}

void M_Menu_SaveGame_f (void)
{
	if (!Com_ServerState())
		return;		// not playing a game

	M_VIRTUAL( SaveGame_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( SaveGame_MenuDraw, SaveGame_MenuKey );
	Create_Savestrings ();
}


/*
=============================================================================

JOIN SERVER MENU

=============================================================================
*/
// PATCH (community patch v1.21p12, "internet server browsing"): 50 servers
// (the patch's item array 0x11060EA0), fed from the master server list
#define MAX_LOCAL_SERVERS 50

void	Sys_SleepMs (int ms);
void	S_ClearBuffer (void);
void	Menu_DrawStatusBar (const char *string);

static menuframework_s	s_joinserver_menu;
static menuseparator_s	s_joinserver_server_title;
static menuaction_s		s_joinserver_search_action;
static menuaction_s		s_joinserver_address_book_action;
static menuaction_s		s_joinserver_server_actions[MAX_LOCAL_SERVERS];

int		m_num_servers;
#define	NO_SERVER_STRING	"<no server>"

// user readable information
static char local_server_names[MAX_LOCAL_SERVERS][80];

// network address
static netadr_t local_server_netadr[MAX_LOCAL_SERVERS];

/*
PATCH (community patch v1.21p12, P:sub_11012735 / P:sub_1101274A /
P:sub_1101316A): the servers pinged by CL_PingServers_f that have not
answered yet; they get "info" again once a second, two more rounds at most
*/
#define MAX_PENDING_PINGS	50
static netadr_t	m_pending_pings[MAX_PENDING_PINGS];
static int		m_num_pending, m_ping_rounds, m_last_ping;

void M_PingReset (void)
{
	m_num_pending = 0;
	m_ping_rounds = 0;
}

void M_PingAddress (netadr_t adr, char *msg)
{
	int		i;

	for (i = 0; i < m_num_pending; i++)
		if (NET_CompareAdr (adr, m_pending_pings[i]))
			return;		// already asked
	if (m_num_pending < MAX_PENDING_PINGS)
		m_pending_pings[m_num_pending++] = adr;
	if (m_num_pending > 1)
		Sys_SleepMs (1);
	Netchan_OutOfBandPrint (NS_CLIENT, adr, "%s", msg);
}

// the virtual menu screen's height (see M_Scale)
static int M_VirtualHeight (void)
{
	float	s = M_Scale ();

	return s > 0 ? (int)(viddef.height * s) : viddef.height;
}

// the name part of a "pp/mm name" entry: the count is always five
// characters ("%2i/%2i" as the server sends it), so the patch compares from
// offset 6 -- a max player count below 10 (" 0/ 4") holds a space of its own
static char *M_ServerEntryName (char *entry)
{
	return strlen (entry) > 6 ? entry + 6 : entry;
}

/*
PATCH (community patch v1.21p12, P:sub_110127E9): replies only count while
the menu is up. "hostname map players/max" becomes "players/max hostname";
the list is kept sorted by player count and then name, and the menu moves
up once there are more than 30
*/
void M_AddToServerList (netadr_t adr, char *info)
{
	char	entry[80], *slash, *p;
	int		i, players, h, y;

	if (cls.key_dest != key_menu)
		return;

	for (i = 0; i < m_num_pending; i++)
		if (NET_CompareAdr (adr, m_pending_pings[i]))
		{
			memmove (&m_pending_pings[i], &m_pending_pings[i+1], (m_num_pending - i - 1) * sizeof(netadr_t));
			m_num_pending--;
			break;
		}

	// ignore if duplicated
	for (i = 0; i < m_num_servers; i++)
		if (NET_CompareAdr (adr, local_server_netadr[i]))
			return;

	while (*info == ' ')
		info++;
	slash = strrchr (info, '/');
	if (!slash || slash - info < 4 || strlen (slash) < 3)
		return;
	slash[-3] = 0;
	slash[3] = 0;
	for (p = slash - 4; p > info && *p > ' '; p--)
		;
	if (p == info)
		return;
	*p = 0;		// the map name is dropped
	Com_sprintf (entry, sizeof(entry) - 1, "%s %s", slash - 2, info);

	if (m_num_servers < MAX_LOCAL_SERVERS)
		Menu_AddItem (&s_joinserver_menu, &s_joinserver_server_actions[m_num_servers]);

	players = atoi (entry);
	if (players <= 0 && m_num_servers == MAX_LOCAL_SERVERS)
		return;

	for (i = 0; i < m_num_servers; i++)
	{
		int	n = atoi (local_server_names[i]);

		if (players > n || (players == n && Q_stricmp (M_ServerEntryName (entry), M_ServerEntryName (local_server_names[i])) < 0))
			break;
	}
	if (i == MAX_LOCAL_SERVERS)
		return;
	if (m_num_servers == MAX_LOCAL_SERVERS)
		m_num_servers--;		// the last one drops out
	memmove (&local_server_netadr[i+1], &local_server_netadr[i], (m_num_servers - i) * sizeof(netadr_t));
	memmove (local_server_names[i+1], local_server_names[i], (m_num_servers - i) * sizeof(local_server_names[0]));
	local_server_netadr[i] = adr;
	Q_strlcpy (local_server_names[i], entry, sizeof(local_server_names[i]));
	m_num_servers++;

	if (m_num_servers > 30)
	{
		h = M_VirtualHeight ();
		y = -5 * (4 + m_num_servers);
		if (y < -0.4 * h)
			y = (int)(-0.4 * h);
		s_joinserver_menu.y = h / 2 + y;
	}
}

// PATCH (community patch v1.21p12, P:sub_11012A78): the status bar shows
// the server's address
static void JoinServer_StatusBar (void *self)
{
	int		index = (menuaction_s *)self - s_joinserver_server_actions;

	if (index >= 0 && index < m_num_servers)
		Menu_DrawStatusBar (NET_AdrToString (local_server_netadr[index]));
}


void JoinServerFunc( void *self )
{
	char	buffer[128];
	int		index;

	index = ( menuaction_s * ) self - s_joinserver_server_actions;

	// PATCH (community patch v1.21p12, 0x0042EAF4): no "<no server>" items
	if (index >= m_num_servers)
		return;

	Com_sprintf (buffer, sizeof(buffer), "connect %s\n", NET_AdrToString (local_server_netadr[index]));
	Cbuf_AddText (buffer);
	M_ForceMenuOff ();
}

void AddressBookFunc( void *self )
{
	M_Menu_AddressBook_f();
}

void NullCursorDraw( void *self )
{
}

/*
PATCH (community patch v1.21p12, P:sub_11012CD9 / P:sub_11012AB7): the
live server list from master.kingpin.info, fetched at most once a minute.
The master lists query ports; the game port is 10 above. The list is kept
in servers.txt for when the master can't be reached.
*/
#define MAX_MASTER_SERVERS	111		// adr16..adr126
static int	m_master_servers, m_last_fetch;

static qboolean M_AddMasterAddress (const char *s)
{
	char		adr[32], name[16];
	const char	*p;
	int			dots = 0;

	for (p = s; *p != ':'; p++)
	{
		if (*p == '.')
		{
			if (dots == 3)
				return false;
			dots++;
		}
		else if (*p < '0' || *p > '9')
			return false;
	}
	if (dots != 3 || p - s > 15)
		return false;
	Com_sprintf (adr, sizeof(adr), "%.*s:%i", (int)(p - s), s, atoi (p + 1) + 10);
	Com_sprintf (name, sizeof(name), "adr%i", 16 + m_master_servers);
	Cvar_Set (name, adr);
	m_master_servers++;
	return true;
}

static void M_FetchMasterList (void)
{
	static char	list[4096];
	char		line[32], name[16], *p, *end;
	FILE		*f;
	int			i;

	if (NET_FetchMasterList ("master.kingpin.info:28900", list, sizeof(list)) > 0)
	{
		for (i = 0; i < m_master_servers; i++)
		{
			Com_sprintf (name, sizeof(name), "adr%i", 16 + i);
			Cvar_Set (name, "");
		}
		m_master_servers = 0;

		f = NULL;
		p = list;
		while (!strncmp (p, "\\ip\\", 4))
		{
			p += 4;
			end = strchr (p, '\\');
			if (!end)
				break;
			*end = 0;
			if (!f)
				f = Q_fopen ("servers.txt", "w");
			if (f)
				fprintf (f, "%s\n", p);
			M_AddMasterAddress (p);
			*end = '\\';
			p = end;
			if (m_master_servers == MAX_MASTER_SERVERS)
				break;
		}
		if (f)
			fclose (f);
	}

	if (!m_master_servers)
	{
		Com_Printf ("Failed to get live server list\n");
		f = Q_fopen ("servers.txt", "r");
		if (f)
		{
			while (m_master_servers < MAX_MASTER_SERVERS && fgets (line, sizeof(line) - 1, f))
				M_AddMasterAddress (line);
			fclose (f);
			if (m_master_servers)
				Com_Printf ("Using saved server list\n");
		}
	}
}

void SearchLocalGames( void )
{
	int		now = Sys_Milliseconds ();

	m_num_servers = 0;

	if (!m_last_fetch || now - m_last_fetch > 60000)
	{
		m_last_fetch = now;
		S_ClearBuffer ();

		M_DrawTextBox( 8, 120 - 48, 36, 1 );
		M_Print( 160 - 44, 120 - 48 + 8, "Please wait" );

		// the text box won't show up unless we do a buffer swap
		re.EndFrame();

		M_FetchMasterList ();
	}

	// send out info packets
	CL_PingServers_f();
	m_last_ping = now;
}

void SearchLocalGamesFunc( void *self )
{
	// PATCH (community patch v1.21p12, P:sub_11013141): the server items go
	// and come back as the servers answer
	s_joinserver_menu.nitems = 3;
	s_joinserver_menu.cursor = 0;
	M_VIRTUAL( SearchLocalGames() );
}

void JoinServer_MenuInit( void )
{
	int i;

	s_joinserver_menu.x = viddef.width * 0.50 - 120;
	s_joinserver_menu.nitems = 0;

	s_joinserver_address_book_action.generic.type	= MTYPE_ACTION;
	s_joinserver_address_book_action.generic.name	= "address book";
	s_joinserver_address_book_action.generic.flags	= QMF_LEFT_JUSTIFY;
	s_joinserver_address_book_action.generic.x		= 0;
	s_joinserver_address_book_action.generic.y		= 0;
	s_joinserver_address_book_action.generic.callback = AddressBookFunc;

	s_joinserver_search_action.generic.type = MTYPE_ACTION;
	s_joinserver_search_action.generic.name	= "refresh server list";
	s_joinserver_search_action.generic.flags	= QMF_LEFT_JUSTIFY;
	s_joinserver_search_action.generic.x	= 0;
	s_joinserver_search_action.generic.y	= 10;
	s_joinserver_search_action.generic.callback = SearchLocalGamesFunc;
	s_joinserver_search_action.generic.statusbar = "search for servers";

	s_joinserver_server_title.generic.type = MTYPE_SEPARATOR;
	s_joinserver_server_title.generic.name = "connect to...";
	s_joinserver_server_title.generic.x    = 80;
	s_joinserver_server_title.generic.y	   = 30;

	// PATCH (community patch v1.21p12, 0x0042ECE4): the server items are
	// added as the servers answer (M_AddToServerList)
	for ( i = 0; i < MAX_LOCAL_SERVERS; i++ )
	{
		s_joinserver_server_actions[i].generic.type	= MTYPE_ACTION;
		local_server_names[i][0] = 0;
		s_joinserver_server_actions[i].generic.name	= local_server_names[i];
		s_joinserver_server_actions[i].generic.flags	= QMF_LEFT_JUSTIFY;
		s_joinserver_server_actions[i].generic.x		= 0;
		s_joinserver_server_actions[i].generic.y		= 40 + i*10;
		s_joinserver_server_actions[i].generic.callback = JoinServerFunc;
		s_joinserver_server_actions[i].generic.statusbar = "press ENTER to connect";
		s_joinserver_server_actions[i].generic.statusbarfunc = JoinServer_StatusBar;
	}

	Menu_AddItem( &s_joinserver_menu, &s_joinserver_address_book_action );
	Menu_AddItem( &s_joinserver_menu, &s_joinserver_server_title );
	Menu_AddItem( &s_joinserver_menu, &s_joinserver_search_action );

	// PATCH (community patch v1.21p12, P:sub_11013154): fixed place, 120
	// left of and 170 above the centre, in place of KP_Menu_PositionSubmenu
	s_joinserver_menu.x = viddef.width / 2 - 120;
	s_joinserver_menu.y = viddef.height / 2 - 170;
	s_joinserver_menu.cursor = 0;

	SearchLocalGames();
}

void JoinServer_MenuDraw(void)
{
	int		i, now;

	// PATCH (community patch v1.21p12, P:sub_1101316A): servers that have
	// not answered are asked again once a second, twice at most
	now = Sys_Milliseconds ();
	if (m_num_pending && m_ping_rounds < 2 && now - m_last_ping > 1000)
	{
		for (i = 0; i < m_num_pending; i++)
			Netchan_OutOfBandPrint (NS_CLIENT, m_pending_pings[i], va("info %i", PROTOCOL_VERSION));
		m_ping_rounds++;
		m_last_ping = now;
	}

	M_Banner( "m_banner_join_server" );
	Menu_Draw( &s_joinserver_menu );
}


const char *JoinServer_MenuKey( int key )
{
	return Default_MenuKey( &s_joinserver_menu, key );
}

void M_Menu_JoinServer_f (void)
{
	M_VIRTUAL( JoinServer_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( JoinServer_MenuDraw, JoinServer_MenuKey );
}


/*
=============================================================================

START SERVER MENU

=============================================================================
*/
static menuframework_s s_startserver_menu;
static char **mapnames;
static int	  nummaps;

static menuaction_s	s_startserver_start_action;
static menuaction_s	s_startserver_dmoptions_action;
static menufield_s	s_timelimit_field;
static menufield_s	s_fraglimit_field;
static menufield_s	s_cashlimit_field;
static menufield_s	s_maxclients_field;
static menufield_s	s_hostname_field;
static menulist_s	s_startmap_list;
static menulist_s	s_rules_box;
static menulist_s	s_realmode_box;

/*
KP-PORT: the Start Server menu is retail's (kingpin.exe
sub_42F310 init, sub_42EE20 map list, sub_42F150 rules change, sub_42F180
begin, sub_42F780 key), replacing the stock Q2/Rogue one:
  - rules: "deathmatch" or "bagman / teamplay"; teamplay reads teammaps.lst
    instead of maps.lst and sets the teamplay cvar;
  - adds cash limit (cashlimit) and real-mode (dm_realmode) items;
  - no cooperative/tag rules, coop start spots or gamerules.
*/
static void StartServer_FreeMaps( void )
{
	int i;

	if ( mapnames )
	{
		for ( i = 0; i < nummaps; i++ )
			free( mapnames[i] );
		free( mapnames );
	}
	mapnames = 0;
	nummaps = 0;
}

// retail sub_42EE20: (re)load maps.lst or teammaps.lst for the current rules
static void StartServer_LoadMaps( void )
{
	static const char *lists[2] = { "maps", "teammaps" };
	const char *list = lists[s_rules_box.curvalue ? 1 : 0];
	char	*buffer;
	char	mapsname[1024];
	char	*s;
	int		length;
	int		i, inword;
	FILE	*fp;

	StartServer_FreeMaps();

	Com_sprintf( mapsname, sizeof( mapsname ), "%s/%s.lst", FS_Gamedir(), list );
	if ( ( fp = Q_fopen( mapsname, "rb" ) ) == 0 )
	{
		if ( ( length = FS_LoadFile( va( "%s.lst", list ), ( void ** ) &buffer ) ) == -1 )
			Com_Error( ERR_DROP, "couldn't find %s.lst\n", list );
	}
	else
	{
		fseek( fp, 0, SEEK_END );	// KP-PORT: was filelength( fileno( fp ) )
		length = ftell( fp );
		fseek( fp, 0, SEEK_SET );
		buffer = malloc( length );
		fread( buffer, length, 1, fp );
	}

	// retail counts lines that contain a lower-case letter or an 'A'
	inword = 0;
	for ( i = 0; i < length; i++ )
	{
		char c = buffer[i];

		if ( ( c >= 'a' && c <= 'z' ) || c == 'A' )
			inword = 1;
		if ( ( c == '\r' || i == length - 1 ) && inword )
		{
			inword = 0;
			nummaps++;
		}
	}

	if ( nummaps == 0 )
		Com_Error( ERR_DROP, "no maps in %s.lst\n", list );

	mapnames = malloc( sizeof( char * ) * ( nummaps + 1 ) );
	memset( mapnames, 0, sizeof( char * ) * ( nummaps + 1 ) );

	s = buffer;
	for ( i = 0; i < nummaps; i++ )
	{
		char	shortname[MAX_TOKEN_CHARS];
		char	longname[MAX_TOKEN_CHARS];
		char	scratch[200];
		int		j, l;

		Q_strlcpy( shortname, COM_Parse( &s ), sizeof(shortname) );
		l = strlen( shortname );
		for ( j = 0; j < l; j++ )
			shortname[j] = toupper( shortname[j] );
		Q_strlcpy( longname, COM_Parse( &s ), sizeof(longname) );
		Com_sprintf( scratch, sizeof( scratch ), "%s\n%s", longname, shortname );

		mapnames[i] = malloc( strlen( scratch ) + 1 );
		Q_strlcpy( mapnames[i], scratch, strlen( scratch ) + 1 );
	}
	mapnames[nummaps] = 0;

	if ( fp != 0 )
	{
		fclose( fp );
		free( buffer );
	}
	else
	{
		FS_FreeFile( buffer );
	}
}

void DMOptionsFunc( void *self )
{
	M_Menu_DMOptions_f();	// retail sub_42EE10: no coop check
}

void RulesChangeFunc ( void *self )
{
	// retail sub_42F150
	s_maxclients_field.generic.statusbar = NULL;
	s_startserver_dmoptions_action.generic.statusbar = NULL;
	StartServer_LoadMaps();
	s_startmap_list.curvalue = 0;
	s_startmap_list.itemnames = mapnames;
}

void StartServerActionFunc( void *self )
{
	char	startmap[1024];
	int		timelimit, fraglimit, cashlimit, maxclients;

	// retail sub_42F180
	Q_strlcpy( startmap, strchr( mapnames[s_startmap_list.curvalue], '\n' ) + 1, sizeof(startmap) );

	maxclients	= atoi( s_maxclients_field.buffer );
	timelimit	= atoi( s_timelimit_field.buffer );
	fraglimit	= atoi( s_fraglimit_field.buffer );
	cashlimit	= atoi( s_cashlimit_field.buffer );

	Cvar_SetValue( "maxclients", ClampCvar( 0, maxclients, maxclients ) );
	Cvar_SetValue( "timelimit", ClampCvar( 0, timelimit, timelimit ) );
	Cvar_SetValue( "fraglimit", ClampCvar( 0, fraglimit, fraglimit ) );
	Cvar_SetValue( "cashlimit", ClampCvar( 0, cashlimit, cashlimit ) );
	Cvar_Set( "hostname", s_hostname_field.buffer );
	Cvar_SetValue( "deathmatch", 1 );
	Cvar_SetValue( "teamplay", s_rules_box.curvalue );
	Cvar_SetValue( "coop", 0 );
	Cvar_SetValue( "dm_realmode", s_realmode_box.curvalue );

	Cbuf_AddText( va( "map %s\n", startmap ) );

	M_ForceMenuOff ();
}

void StartServer_MenuInit( void )
{
	static const char *rules_names[] =
	{
		"deathmatch",
		"bagman / teamplay",
		0
	};
	static const char *realmode_names[] =
	{
		"no",
		"yes",
		0
	};

	s_startserver_menu.x = viddef.width * 0.50;
	s_startserver_menu.nitems = 0;

	memset( &s_startmap_list, 0, sizeof( s_startmap_list ) );
	s_startmap_list.generic.type = MTYPE_SPINCONTROL;
	s_startmap_list.generic.x	= 0;
	s_startmap_list.generic.y	= 0;
	s_startmap_list.generic.name	= "initial map";

	memset( &s_rules_box, 0, sizeof( s_rules_box ) );
	s_rules_box.generic.type = MTYPE_SPINCONTROL;
	s_rules_box.generic.x	= 0;
	s_rules_box.generic.y	= 20;
	s_rules_box.generic.name	= "rules";
	s_rules_box.itemnames = rules_names;
	s_rules_box.curvalue = ( Cvar_VariableValue( "teamplay" ) != 0 );
	s_rules_box.generic.callback = RulesChangeFunc;

	s_timelimit_field.generic.type = MTYPE_FIELD;
	s_timelimit_field.generic.name = "time limit";
	s_timelimit_field.generic.flags = QMF_NUMBERSONLY;
	s_timelimit_field.generic.x	= 0;
	s_timelimit_field.generic.y	= 36;
	s_timelimit_field.generic.statusbar = "0 = no limit";
	s_timelimit_field.length = 3;
	s_timelimit_field.visible_length = 3;
	Q_strlcpy( s_timelimit_field.buffer, Cvar_VariableString("timelimit"), sizeof(s_timelimit_field.buffer) );

	s_fraglimit_field.generic.type = MTYPE_FIELD;
	s_fraglimit_field.generic.name = "frag limit";
	s_fraglimit_field.generic.flags = QMF_NUMBERSONLY;
	s_fraglimit_field.generic.x	= 0;
	s_fraglimit_field.generic.y	= 54;
	s_fraglimit_field.generic.statusbar = "0 = no limit";
	s_fraglimit_field.length = 3;
	s_fraglimit_field.visible_length = 3;
	Q_strlcpy( s_fraglimit_field.buffer, Cvar_VariableString("fraglimit"), sizeof(s_fraglimit_field.buffer) );

	s_cashlimit_field.generic.type = MTYPE_FIELD;
	s_cashlimit_field.generic.name = "cash limit";
	s_cashlimit_field.generic.flags = QMF_NUMBERSONLY;
	s_cashlimit_field.generic.x	= 0;
	s_cashlimit_field.generic.y	= 72;
	s_cashlimit_field.generic.statusbar = "0 = no limit";
	s_cashlimit_field.length = 5;
	s_cashlimit_field.visible_length = 5;
	Q_strlcpy( s_cashlimit_field.buffer, Cvar_VariableString("cashlimit"), sizeof(s_cashlimit_field.buffer) );

	/*
	** maxclients determines the maximum number of players that can join
	** the game.  If maxclients is only "1" then we should default the menu
	** option to 8 players, otherwise use whatever its current value is.
	*/
	s_maxclients_field.generic.type = MTYPE_FIELD;
	s_maxclients_field.generic.name = "max players";
	s_maxclients_field.generic.flags = QMF_NUMBERSONLY;
	s_maxclients_field.generic.x	= 0;
	s_maxclients_field.generic.y	= 90;
	s_maxclients_field.generic.statusbar = NULL;
	s_maxclients_field.length = 3;
	s_maxclients_field.visible_length = 3;
	if ( Cvar_VariableValue( "maxclients" ) == 1 )
		Q_strlcpy( s_maxclients_field.buffer, "8", sizeof(s_maxclients_field.buffer) );
	else
		Q_strlcpy( s_maxclients_field.buffer, Cvar_VariableString("maxclients"), sizeof(s_maxclients_field.buffer) );

	s_hostname_field.generic.type = MTYPE_FIELD;
	s_hostname_field.generic.name = "hostname";
	s_hostname_field.generic.flags = 0;
	s_hostname_field.generic.x	= 0;
	s_hostname_field.generic.y	= 108;
	s_hostname_field.generic.statusbar = NULL;
	s_hostname_field.length = 12;
	s_hostname_field.visible_length = 12;
	Q_strlcpy( s_hostname_field.buffer, Cvar_VariableString("hostname"), sizeof(s_hostname_field.buffer) );

	memset( &s_realmode_box, 0, sizeof( s_realmode_box ) );
	s_realmode_box.generic.type = MTYPE_SPINCONTROL;
	s_realmode_box.generic.x	= 0;
	s_realmode_box.generic.y	= 126;
	s_realmode_box.generic.name	= "real-mode";
	s_realmode_box.itemnames = realmode_names;
	s_realmode_box.curvalue = ( int ) Cvar_VariableValue( "dm_realmode" ) ? 1 : 0;

	s_startserver_dmoptions_action.generic.type = MTYPE_ACTION;
	s_startserver_dmoptions_action.generic.name	= " deathmatch flags";
	s_startserver_dmoptions_action.generic.flags= QMF_LEFT_JUSTIFY;
	s_startserver_dmoptions_action.generic.x	= 24;
	s_startserver_dmoptions_action.generic.y	= 153;
	s_startserver_dmoptions_action.generic.statusbar = NULL;
	s_startserver_dmoptions_action.generic.callback = DMOptionsFunc;

	s_startserver_start_action.generic.type = MTYPE_ACTION;
	s_startserver_start_action.generic.name	= " begin";
	s_startserver_start_action.generic.flags= QMF_LEFT_JUSTIFY;
	s_startserver_start_action.generic.x	= 24;
	s_startserver_start_action.generic.y	= 183;
	s_startserver_start_action.generic.callback = StartServerActionFunc;

	Menu_AddItem( &s_startserver_menu, &s_startmap_list );
	Menu_AddItem( &s_startserver_menu, &s_rules_box );
	Menu_AddItem( &s_startserver_menu, &s_timelimit_field );
	Menu_AddItem( &s_startserver_menu, &s_fraglimit_field );
	Menu_AddItem( &s_startserver_menu, &s_cashlimit_field );
	Menu_AddItem( &s_startserver_menu, &s_maxclients_field );
	Menu_AddItem( &s_startserver_menu, &s_hostname_field );
	Menu_AddItem( &s_startserver_menu, &s_realmode_box );
	Menu_AddItem( &s_startserver_menu, &s_startserver_dmoptions_action );
	Menu_AddItem( &s_startserver_menu, &s_startserver_start_action );

	// retail KP_Menu_PositionSubmenu 0x43A870 (offsets 0/0)
	KP_Menu_PositionSubmenu( &s_startserver_menu, 0, 0 );

	// retail ends with sub_42F150: load the list for the current rules
	RulesChangeFunc ( NULL );
}

void StartServer_MenuDraw(void)
{
	Menu_Draw( &s_startserver_menu );
}

const char *StartServer_MenuKey( int key )
{
	if ( key == K_ESCAPE )
		StartServer_FreeMaps();

	return Default_MenuKey( &s_startserver_menu, key );
}

void M_Menu_StartServer_f (void)
{
	M_VIRTUAL( StartServer_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( StartServer_MenuDraw, StartServer_MenuKey );
}

/*
=============================================================================

DMOPTIONS BOOK MENU

=============================================================================
*/
static char dmoptions_statusbar[128];

static menuframework_s s_dmoptions_menu;

static menulist_s	s_falls_box;
static menulist_s	s_weapons_stay_box;
static menulist_s	s_health_box;
static menulist_s	s_armor_box;
static menulist_s	s_spawn_farthest_box;
static menulist_s	s_samelevel_box;
static menulist_s	s_force_respawn_box;
static menulist_s	s_teamplay_box;
static menulist_s	s_allow_exit_box;
static menulist_s	s_infinite_ammo_box;
static menulist_s	s_fixed_fov_box;
static menulist_s	s_friendlyfire_box;
static menulist_s	s_autoassign_box;

/*
KP-PORT: retail DMOptions_MenuInit 0x42F810 / DMFlagCallback
0x42FC20 -- the Kingpin flag list (no quad drop / powerups / Rogue items;
adds "Friendly Damage" (inverted 0x100) and "Auto Assign Teams" (0x2)).
Two retail init quirks are not copied: "force respawn" starts from bit 0x80
instead of 0x400 (the bit its callback toggles), and "teamplay by model &
skin" (0x80) is never initialised; both start from the bits they edit here.
*/
static void DMFlagCallback( void *self )
{
	menulist_s *f = ( menulist_s * ) self;
	int flags;
	int bit = 0;

	flags = Cvar_VariableValue( "dmflags" );

	if ( f == &s_friendlyfire_box )
	{
		if ( f->curvalue )
			flags &= ~DF_NO_FRIENDLY_FIRE;
		else
			flags |= DF_NO_FRIENDLY_FIRE;
		goto setvalue;
	}
	else if ( f == &s_falls_box )
	{
		if ( f->curvalue )
			flags &= ~DF_NO_FALLING;
		else
			flags |= DF_NO_FALLING;
		goto setvalue;
	}
	else if ( f == &s_weapons_stay_box )
		bit = DF_WEAPONS_STAY;
	else if ( f == &s_allow_exit_box )
		bit = DF_ALLOW_EXIT;
	else if ( f == &s_health_box )
	{
		if ( f->curvalue )
			flags &= ~DF_NO_HEALTH;
		else
			flags |= DF_NO_HEALTH;
		goto setvalue;
	}
	else if ( f == &s_spawn_farthest_box )
		bit = DF_SPAWN_FARTHEST;
	else if ( f == &s_teamplay_box )
	{
		if ( f->curvalue )
			flags |= DF_MODELTEAMS;
		else
			flags &= ~DF_MODELTEAMS;
		goto setvalue;
	}
	else if ( f == &s_samelevel_box )
		bit = DF_SAME_LEVEL;
	else if ( f == &s_force_respawn_box )
		bit = DF_FORCE_RESPAWN;
	else if ( f == &s_armor_box )
	{
		if ( f->curvalue )
			flags &= ~DF_NO_ARMOR;
		else
			flags |= DF_NO_ARMOR;
		goto setvalue;
	}
	else if ( f == &s_infinite_ammo_box )
		bit = DF_INFINITE_AMMO;
	else if ( f == &s_fixed_fov_box )
		bit = DF_FIXED_FOV;
	else if ( f == &s_autoassign_box )
		bit = DF_AUTO_JOIN_TEAM;	// Kingpin: auto assign teams

	if ( f )
	{
		if ( f->curvalue == 0 )
			flags &= ~bit;
		else
			flags |= bit;
	}

setvalue:
	Cvar_SetValue ("dmflags", flags);

	Com_sprintf( dmoptions_statusbar, sizeof( dmoptions_statusbar ), "dmflags = %d", flags );
}

static void DMOptions_InitBox( menulist_s *box, const char *name, int y, int value )
{
	static const char *yes_no_names[] =
	{
		"no", "yes", 0
	};

	memset( box, 0, sizeof( *box ) );
	box->generic.type = MTYPE_SPINCONTROL;
	box->generic.x	= 0;
	box->generic.y	= y;
	box->generic.name	= name;
	box->generic.callback = DMFlagCallback;
	box->itemnames = yes_no_names;
	box->curvalue = value != 0;
	Menu_AddItem( &s_dmoptions_menu, box );
}

void DMOptions_MenuInit( void )
{
	int dmflags = Cvar_VariableValue( "dmflags" );

	s_dmoptions_menu.x = viddef.width * 0.50;
	s_dmoptions_menu.nitems = 0;

	DMOptions_InitBox( &s_falls_box,			"falling damage",			0,	!( dmflags & DF_NO_FALLING ) );
	DMOptions_InitBox( &s_weapons_stay_box,		"weapons stay",				10,	dmflags & DF_WEAPONS_STAY );
	DMOptions_InitBox( &s_health_box,			"allow health",				20,	!( dmflags & DF_NO_HEALTH ) );
	DMOptions_InitBox( &s_armor_box,			"allow armor",				30,	!( dmflags & DF_NO_ARMOR ) );
	DMOptions_InitBox( &s_spawn_farthest_box,	"spawn farthest",			40,	dmflags & DF_SPAWN_FARTHEST );
	DMOptions_InitBox( &s_samelevel_box,		"same map",					50,	dmflags & DF_SAME_LEVEL );
	DMOptions_InitBox( &s_force_respawn_box,	"force respawn",			60,	dmflags & DF_FORCE_RESPAWN );
	DMOptions_InitBox( &s_teamplay_box,			"teamplay by model & skin",	70,	dmflags & DF_MODELTEAMS );
	DMOptions_InitBox( &s_allow_exit_box,		"allow exit",				80,	dmflags & DF_ALLOW_EXIT );
	DMOptions_InitBox( &s_infinite_ammo_box,	"infinite ammo",			90,	dmflags & DF_INFINITE_AMMO );
	DMOptions_InitBox( &s_fixed_fov_box,		"fixed FOV",				100,	dmflags & DF_FIXED_FOV );
	DMOptions_InitBox( &s_friendlyfire_box,		"Friendly Damage",			110,	!( dmflags & DF_NO_FRIENDLY_FIRE ) );
	DMOptions_InitBox( &s_autoassign_box,		"Auto Assign Teams",		120,	dmflags & DF_AUTO_JOIN_TEAM );

	// retail KP_Menu_PositionSubmenu 0x43A870 (offsets 0/0)
	KP_Menu_PositionSubmenu( &s_dmoptions_menu, 0, 0 );

	// set the original dmflags statusbar
	DMFlagCallback( 0 );
	Menu_SetStatusBar( &s_dmoptions_menu, dmoptions_statusbar );
}

void DMOptions_MenuDraw(void)
{
	Menu_Draw( &s_dmoptions_menu );
}

const char *DMOptions_MenuKey( int key )
{
	return Default_MenuKey( &s_dmoptions_menu, key );
}

void M_Menu_DMOptions_f (void)
{
	M_VIRTUAL( DMOptions_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( DMOptions_MenuDraw, DMOptions_MenuKey );
}

/*
=============================================================================

DOWNLOADOPTIONS BOOK MENU

=============================================================================
*/
static menuframework_s s_downloadoptions_menu;

static menuseparator_s	s_download_title;
static menulist_s	s_allow_download_box;
static menulist_s	s_allow_download_maps_box;
static menulist_s	s_allow_download_models_box;
static menulist_s	s_allow_download_players_box;
static menulist_s	s_allow_download_sounds_box;

static void DownloadCallback( void *self )
{
	menulist_s *f = ( menulist_s * ) self;

	if (f == &s_allow_download_box)
	{
		Cvar_SetValue("allow_download", f->curvalue);
	}

	else if (f == &s_allow_download_maps_box)
	{
		Cvar_SetValue("allow_download_maps", f->curvalue);
	}

	else if (f == &s_allow_download_models_box)
	{
		Cvar_SetValue("allow_download_models", f->curvalue);
	}

	else if (f == &s_allow_download_players_box)
	{
		Cvar_SetValue("allow_download_players", f->curvalue);
	}

	else if (f == &s_allow_download_sounds_box)
	{
		Cvar_SetValue("allow_download_sounds", f->curvalue);
	}
}

void DownloadOptions_MenuInit( void )
{
	static const char *yes_no_names[] =
	{
		"no", "yes", 0
	};
	int y = 0;

	s_downloadoptions_menu.x = viddef.width * 0.50;
	s_downloadoptions_menu.nitems = 0;

	s_download_title.generic.type = MTYPE_SEPARATOR;
	s_download_title.generic.name = "Download Options";
	s_download_title.generic.x    = 48;
	s_download_title.generic.y	 = y;

	s_allow_download_box.generic.type = MTYPE_SPINCONTROL;
	s_allow_download_box.generic.x	= 0;
	s_allow_download_box.generic.y	= y += 20;
	s_allow_download_box.generic.name	= "allow downloading";
	s_allow_download_box.generic.callback = DownloadCallback;
	s_allow_download_box.itemnames = yes_no_names;
	s_allow_download_box.curvalue = (Cvar_VariableValue("allow_download") != 0);

	s_allow_download_maps_box.generic.type = MTYPE_SPINCONTROL;
	s_allow_download_maps_box.generic.x	= 0;
	s_allow_download_maps_box.generic.y	= y += 20;
	s_allow_download_maps_box.generic.name	= "maps";
	s_allow_download_maps_box.generic.callback = DownloadCallback;
	s_allow_download_maps_box.itemnames = yes_no_names;
	s_allow_download_maps_box.curvalue = (Cvar_VariableValue("allow_download_maps") != 0);

	s_allow_download_players_box.generic.type = MTYPE_SPINCONTROL;
	s_allow_download_players_box.generic.x	= 0;
	s_allow_download_players_box.generic.y	= y += 10;
	s_allow_download_players_box.generic.name	= "player models/skins";
	s_allow_download_players_box.generic.callback = DownloadCallback;
	s_allow_download_players_box.itemnames = yes_no_names;
	s_allow_download_players_box.curvalue = (Cvar_VariableValue("allow_download_players") != 0);

	s_allow_download_models_box.generic.type = MTYPE_SPINCONTROL;
	s_allow_download_models_box.generic.x	= 0;
	s_allow_download_models_box.generic.y	= y += 10;
	s_allow_download_models_box.generic.name	= "models";
	s_allow_download_models_box.generic.callback = DownloadCallback;
	s_allow_download_models_box.itemnames = yes_no_names;
	s_allow_download_models_box.curvalue = (Cvar_VariableValue("allow_download_models") != 0);

	s_allow_download_sounds_box.generic.type = MTYPE_SPINCONTROL;
	s_allow_download_sounds_box.generic.x	= 0;
	s_allow_download_sounds_box.generic.y	= y += 10;
	s_allow_download_sounds_box.generic.name	= "sounds";
	s_allow_download_sounds_box.generic.callback = DownloadCallback;
	s_allow_download_sounds_box.itemnames = yes_no_names;
	s_allow_download_sounds_box.curvalue = (Cvar_VariableValue("allow_download_sounds") != 0);

	Menu_AddItem( &s_downloadoptions_menu, &s_download_title );
	Menu_AddItem( &s_downloadoptions_menu, &s_allow_download_box );
	Menu_AddItem( &s_downloadoptions_menu, &s_allow_download_maps_box );
	Menu_AddItem( &s_downloadoptions_menu, &s_allow_download_players_box );
	Menu_AddItem( &s_downloadoptions_menu, &s_allow_download_models_box );
	Menu_AddItem( &s_downloadoptions_menu, &s_allow_download_sounds_box );

	Menu_Center( &s_downloadoptions_menu );

	// skip over title
	if (s_downloadoptions_menu.cursor == 0)
		s_downloadoptions_menu.cursor = 1;
}

void DownloadOptions_MenuDraw(void)
{
	Menu_Draw( &s_downloadoptions_menu );
}

const char *DownloadOptions_MenuKey( int key )
{
	return Default_MenuKey( &s_downloadoptions_menu, key );
}

void M_Menu_DownloadOptions_f (void)
{
	M_VIRTUAL( DownloadOptions_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( DownloadOptions_MenuDraw, DownloadOptions_MenuKey );
}
/*
=============================================================================

ADDRESS BOOK MENU

=============================================================================
*/
#define NUM_ADDRESSBOOK_ENTRIES 9

static menuframework_s	s_addressbook_menu;
static menufield_s		s_addressbook_fields[NUM_ADDRESSBOOK_ENTRIES];

void AddressBook_MenuInit( void )
{
	int i;

	s_addressbook_menu.x = viddef.width / 2 - 142;
	s_addressbook_menu.y = viddef.height / 2 - 58;
	s_addressbook_menu.nitems = 0;

	for ( i = 0; i < NUM_ADDRESSBOOK_ENTRIES; i++ )
	{
		cvar_t *adr;
		char buffer[20];

		Com_sprintf( buffer, sizeof( buffer ), "adr%d", i );

		adr = Cvar_Get( buffer, "", CVAR_ARCHIVE );

		s_addressbook_fields[i].generic.type = MTYPE_FIELD;
		s_addressbook_fields[i].generic.name = 0;
		s_addressbook_fields[i].generic.callback = 0;
		s_addressbook_fields[i].generic.x		= 0;
		s_addressbook_fields[i].generic.y		= i * 18 + 0;
		s_addressbook_fields[i].generic.localdata[0] = i;
		s_addressbook_fields[i].cursor			= 0;
		s_addressbook_fields[i].length			= 60;
		s_addressbook_fields[i].visible_length	= 30;

		Q_strlcpy( s_addressbook_fields[i].buffer, adr->string, sizeof(s_addressbook_fields[i].buffer) );

		Menu_AddItem( &s_addressbook_menu, &s_addressbook_fields[i] );
	}
}

const char *AddressBook_MenuKey( int key )
{
	if ( key == K_ESCAPE )
	{
		int index;
		char buffer[20];

		for ( index = 0; index < NUM_ADDRESSBOOK_ENTRIES; index++ )
		{
			Com_sprintf( buffer, sizeof( buffer ), "adr%d", index );
			Cvar_Set( buffer, s_addressbook_fields[index].buffer );
		}
	}
	return Default_MenuKey( &s_addressbook_menu, key );
}

void AddressBook_MenuDraw(void)
{
	M_Banner( "m_banner_addressbook" );
	Menu_Draw( &s_addressbook_menu );
}

void M_Menu_AddressBook_f(void)
{
	M_VIRTUAL( AddressBook_MenuInit() );	// PATCH: laid out in the menu screen
	M_PushMenu( AddressBook_MenuDraw, AddressBook_MenuKey );
}

/*
=============================================================================

PLAYER CONFIG MENU

KP-PORT: retail Player Setup -- CL_ParseSkins 0x430370,
CL_LoadPlayerModels 0x42FFA0, PlayerConfig_MenuInit 0x431420, the extras list
rebuild 0x431980, the model callback 0x431A50, PlayerConfig_MenuDraw 0x431AC0,
PlayerConfig_MenuKey 0x432A90. Kingpin characters are players/<model>/ with
head/body/legs.mdx and head_NNN/body_NNN/legs_NNN.tga skins (possibly in
another folder named by skinfolder.txt) plus optional extras.txt; the menu
picks model, head, body and legs skins, up to four extras, connect speed and
"download skins", and writes skin "<model>/<head> <body> <legs>" and the
extras digits on exit. The preview is the three MDX parts plus w_shotgun and
the chosen extras, drawn over the menu with three moving lights and a random
idle animation.

=============================================================================
*/
static menuframework_s	s_player_config_menu;
static menufield_s		s_player_name_field;
static menulist_s		s_player_model_box;
static menulist_s		s_player_head_box;
static menulist_s		s_player_body_box;
static menulist_s		s_player_legs_box;
static menulist_s		s_player_extras_box[4];
static menulist_s		s_player_rate_box;
static menulist_s		s_player_download_box;
static menuseparator_s	s_player_model_title;
static menuseparator_s	s_player_head_title;
static menuseparator_s	s_player_body_title;
static menuseparator_s	s_player_legs_title;
static menuseparator_s	s_player_extras_title[4];
static menuseparator_s	s_player_rate_title;
static menuseparator_s	s_player_download_title;

#define KP_MAX_PLAYERMODELS	128

typedef struct
{
	int		nbody, nhead, nlegs;
	char	**body, **legs, **head;		// "body_001" ..., NULL terminated
	char	displayname[16];
	char	directory[64];
	char	bodyfolder[64], headfolder[64], legsfolder[64];
	char	extras[4][8][16];			// [0] is "N/A" or "none"
	char	extralabels[4][16];
} kp_playermodel_t;

static kp_playermodel_t	kp_pm[KP_MAX_PLAYERMODELS];
static int				kp_numpm;
static char				*kp_pmnames[KP_MAX_PLAYERMODELS + 1];
static int				kp_pm_sel[KP_MAX_PLAYERMODELS][3];	// legs, head, body (retail 0x47C3B8)
static const char		*kp_extra_lists[4][9];
static int				kp_cur_model;
static int				kp_sel_head = -1, kp_sel_body = -1, kp_sel_legs = -1;	// retail 0x454E6C..74
static int				kp_extras_val[4];

static void KP_strncpyz( char *dest, const char *src, int size )
{
	Q_strncpyz( dest, src, size );
}

static int rate_tbl[] = { 2500, 3200, 4000, 5000, 10000, 25000, 0 };
static const char *rate_names[] = { "28.8 Modem", "33.6 Modem", "56 Modem", "64k ISDN",
	"128k ISDN/Cable", "T1/LAN", "User defined", 0 };
static const char *kp_noyes_names[] = { "no", "yes", 0 };

static void RateCallback( void *unused )
{
	if (s_player_rate_box.curvalue != 6)
		Cvar_SetValue( "rate", rate_tbl[s_player_rate_box.curvalue] );
}

static void DownloadSkinsCallback( void *unused )
{
	Cvar_SetValue( "allow_download_players", s_player_download_box.curvalue );
}

static void FreeFileList( char **list, int n )
{
	int i;

	for ( i = 0; i < n; i++ )
	{
		if ( list[i] )
		{
			free( list[i] );
			list[i] = 0;
		}
	}
	free( list );
}

extern char **FS_ListFiles( char *, int *, unsigned, unsigned );

// list <dir>/<prefix>_*.tga without the p1/p2 pain skins, sorted, as
// malloc'd "prefix_NNN" names (NULL terminated)
static char **KP_ListSkins( char *dir, char *prefix, int *count )
{
	char	findname[1024], name[1024], *s, *t;
	char	**files, **list;
	int		nfiles, i, j, n;

	*count = 0;
	Com_sprintf( findname, sizeof(findname), "%s/%s_*.tga", dir, prefix );
	files = FS_ListFiles( findname, &nfiles, 0, SFF_SUBDIR | SFF_HIDDEN | SFF_SYSTEM );
	if ( !files )
		return NULL;
	if ( !nfiles )
	{
		free( files );
		return NULL;
	}

	list = malloc( sizeof(char *) * (nfiles + 1) );
	memset( list, 0, sizeof(char *) * (nfiles + 1) );
	n = 0;
	for ( i = 0; i < nfiles - 1; i++ )
	{
		if ( !files[i] || strstr( files[i], "p1.tga" ) || strstr( files[i], "p2.tga" ) )
			continue;
		s = strrchr( files[i], '/' );
		t = strrchr( files[i], '\\' );
		if ( t > s )
			s = t;
		Q_strlcpy( name, s ? s + 1 : files[i], sizeof(name) );
		if ( strrchr( name, '.' ) )
			*strrchr( name, '.' ) = 0;
		for ( j = 0; j < n && strcmp( list[j], name ) <= 0; j++ )
			;
		memmove( list + j + 1, list + j, sizeof(char *) * (n - j) );
		list[j] = Q_strdup( name );
		n++;
	}
	FreeFileList( files, nfiles );
	*count = n;
	return list;
}

static void KP_FreeSkinList( char **list, int n )
{
	if ( list )
		FreeFileList( list, n );
}

static void KP_FreePlayerModels( void )
{
	int		i;

	for ( i = 0; i < kp_numpm; i++ )
	{
		KP_FreeSkinList( kp_pm[i].head, kp_pm[i].nhead );
		KP_FreeSkinList( kp_pm[i].body, kp_pm[i].nbody );
		KP_FreeSkinList( kp_pm[i].legs, kp_pm[i].nlegs );
		kp_pm[i].head = kp_pm[i].body = kp_pm[i].legs = NULL;
		kp_pm[i].nhead = kp_pm[i].nbody = kp_pm[i].nlegs = 0;
	}
	kp_numpm = 0;
}

// retail CL_ParseSkins 0x430370
static qboolean KP_ParseSkins( void )
{
	char	findname[1024], scratch[1024], folders[3][64], label[64], *body, *head, *legs;
	char	**dirnames = NULL, *path = NULL, *base, *t, c;
	int		ndirs = 0, i, j, slot;
	FILE	*f;
	kp_playermodel_t	*pm;

	KP_FreePlayerModels ();

	do
	{
		path = FS_NextPath( path );
		Com_sprintf( findname, sizeof(findname), "%s/players/*.*", path );
		if ( ( dirnames = FS_ListFiles( findname, &ndirs, SFF_SUBDIR, 0 ) ) != 0 )
			break;
	} while ( path );

	if ( !dirnames )
		return false;

	for ( i = 0; i < ndirs && i < 128; i++ )
	{
		if ( !dirnames[i] )
			continue;
		if ( kp_numpm >= KP_MAX_PLAYERMODELS )
			break;

		// skinfolder.txt: "body:<dir> head:<dir> legs:<dir>" or one dir for all
		memset( folders, 0, sizeof(folders) );
		body = head = legs = folders[0];
		Com_sprintf( scratch, sizeof(scratch), "%s/skinfolder.txt", dirnames[i] );
		f = Q_fopen( scratch, "r" );
		if ( f )
		{
			Q_fscanf( f, "%63s\n%63s\n%63s", folders[0] Q_SCANSIZE(folders[0]), folders[1] Q_SCANSIZE(folders[1]), folders[2] Q_SCANSIZE(folders[2]) );
			fclose( f );
			if ( folders[0][0] && ( strstr( folders[0], "body:" ) || strstr( folders[0], "legs:" ) || strstr( folders[0], "head:" ) ) )
			{
				for ( j = 0; j < 3; j++ )
				{
					if ( strstr( folders[j], "body:" ) )
						body = folders[j] + 5;
					else if ( strstr( folders[j], "head:" ) )
						head = folders[j] + 5;
					else if ( strstr( folders[j], "legs:" ) )
						legs = folders[j] + 5;
				}
			}
		}

		pm = &kp_pm[kp_numpm];
		memset( pm, 0, sizeof(*pm) );

		// extras.txt: "<n> <label>" starts extra slot n (1-9), "+<model>" adds
		// a model to the current slot (8 at most)
		for ( j = 0; j < 4; j++ )
		{
			Q_strlcpy( pm->extralabels[j], "(unused)", sizeof(pm->extralabels[j]) );
			Q_strlcpy( pm->extras[j][0], "N/A", sizeof(pm->extras[j][0]) );
		}
		Com_sprintf( scratch, sizeof(scratch), "%s/extras.txt", dirnames[i] );
		f = Q_fopen( scratch, "r" );
		if ( f )
		{
			slot = 0;
			while ( Q_fscanf( f, "%c", &c Q_SCANSIZE(c) ) == 1 )
			{
				if ( c >= '1' && c <= '9' )
				{
					slot = c - '1';
					if ( Q_fscanf( f, " %63s\n", label Q_SCANSIZE(label) ) != 1 )
						break;
					if ( slot < 4 )
					{
						KP_strncpyz( pm->extralabels[slot], label, sizeof(pm->extralabels[slot]) );
						Q_strlcpy( pm->extras[slot][0], "none", sizeof(pm->extras[slot][0]) );
					}
				}
				else if ( c == '+' )
				{
					if ( Q_fscanf( f, "%63s\n", label Q_SCANSIZE(label) ) != 1 )
						break;
					if ( slot < 4 )
					{
						for ( j = 0; j < 8 && pm->extras[slot][j][0]; j++ )
							;
						if ( j < 8 )
							KP_strncpyz( pm->extras[slot][j], label, sizeof(pm->extras[slot][j]) );
					}
				}
			}
			fclose( f );
		}

		Com_sprintf( scratch, sizeof(scratch), "%s/body.mdx", dirnames[i] );
		if ( !Sys_FindFirst( scratch, 0, SFF_SUBDIR | SFF_HIDDEN | SFF_SYSTEM ) )
		{
			Sys_FindClose();
			continue;
		}
		Sys_FindClose();

		// the skin folders are relative to the game dir ("players/x")
		t = strstr( dirnames[i], "players/" );
		if ( !t )
			continue;
		KP_strncpyz( scratch, dirnames[i], t - dirnames[i] + 1 );		// "<gamedir>/"
		{
			char	bdir[1024], hdir[1024], ldir[1024];

			Com_sprintf( bdir, sizeof(bdir), "%s%s", scratch, *body ? body : t );
			Com_sprintf( hdir, sizeof(hdir), "%s%s", scratch, *head ? head : t );
			Com_sprintf( ldir, sizeof(ldir), "%s%s", scratch, *legs ? legs : t );

			pm->body = KP_ListSkins( bdir, "body", &pm->nbody );
			if ( !pm->body )
				continue;
			pm->head = KP_ListSkins( hdir, "head", &pm->nhead );
			if ( !pm->head )
			{
				KP_FreeSkinList( pm->body, pm->nbody );
				continue;
			}
			pm->legs = KP_ListSkins( ldir, "legs", &pm->nlegs );
			if ( !pm->legs )
			{
				KP_FreeSkinList( pm->body, pm->nbody );
				KP_FreeSkinList( pm->head, pm->nhead );
				continue;
			}
		}

		base = strrchr( dirnames[i], '/' );
		t = strrchr( dirnames[i], '\\' );
		if ( t > base )
			base = t;
		base = base ? base + 1 : dirnames[i];
		KP_strncpyz( pm->displayname, base, sizeof(pm->displayname) );
		KP_strncpyz( pm->directory, base, sizeof(pm->directory) );
		t = strstr( dirnames[i], "players" );
		KP_strncpyz( pm->bodyfolder, *body ? body : t, sizeof(pm->bodyfolder) );
		KP_strncpyz( pm->headfolder, *head ? head : t, sizeof(pm->headfolder) );
		KP_strncpyz( pm->legsfolder, *legs ? legs : t, sizeof(pm->legsfolder) );
		kp_numpm++;
	}

	FreeFileList( dirnames, ndirs );
	return kp_numpm > 0;
}

// retail SortingFunc 0x4312D0: male, then female, then alphabetical
static int KP_PlayerModelSort( const void *_a, const void *_b )
{
	const kp_playermodel_t	*a = _a, *b = _b;

	if ( !strcmp( a->directory, "male" ) )
		return -1;
	if ( !strcmp( b->directory, "male" ) )
		return 1;
	if ( !strcmp( a->directory, "female" ) )
		return -1;
	if ( !strcmp( b->directory, "female" ) )
		return 1;
	return strcmp( a->directory, b->directory );
}

static int KP_FindSkin( char **list, int n, char *num )
{
	int		i;

	for ( i = 0; i < n; i++ )
		if ( !Q_stricmp( list[i] + 5, num ) )
			return i;
	return -1;
}

// retail CL_LoadPlayerModels 0x42FFA0 (also called by the inventory preview, cl_inv.c)
qboolean KP_LoadPlayerModels( void )
{
	char	group[64], set[64], *s;
	int		i, idx;

	if ( !KP_ParseSkins() )
		return false;

	Cvar_SetValue( "hand", 0 );

	KP_strncpyz( group, Cvar_VariableString( "skin" ), sizeof(group) );
	if ( ( s = strchr( group, '/' ) ) != NULL || ( s = strchr( group, '\\' ) ) != NULL )
	{
		KP_strncpyz( set, s + 1, sizeof(set) );
		*s = 0;
	}
	else
	{
		Q_strlcpy( group, "male_thug", sizeof(group) );
		Q_strlcpy( set, "001 001 001", sizeof(set) );
	}

	qsort( kp_pm, kp_numpm, sizeof(kp_pm[0]), KP_PlayerModelSort );

	for ( i = 0; i < kp_numpm; i++ )
	{
		kp_pmnames[i] = kp_pm[i].displayname;
		if ( Q_stricmp( kp_pm[i].directory, group ) )
			continue;
		kp_cur_model = i;
		if ( strlen( set ) < 11 )
			break;
		set[3] = set[7] = 0;
		if ( ( idx = KP_FindSkin( kp_pm[i].head, kp_pm[i].nhead, set ) ) >= 0 )
			kp_sel_head = idx;
		if ( ( idx = KP_FindSkin( kp_pm[i].body, kp_pm[i].nbody, set + 4 ) ) >= 0 )
			kp_sel_body = idx;
		if ( ( idx = KP_FindSkin( kp_pm[i].legs, kp_pm[i].nlegs, set + 8 ) ) >= 0 )
			kp_sel_legs = idx;
		set[3] = set[7] = ' ';
	}
	kp_pmnames[kp_numpm] = NULL;
	if ( kp_cur_model >= kp_numpm )
		kp_cur_model = 0;

	if ( kp_sel_head < 0 )
		kp_sel_head = 0;
	if ( kp_sel_body < 0 )
		kp_sel_body = 0;
	if ( kp_sel_legs < 0 )
		kp_sel_legs = 0;

	memset( kp_extras_val, 0, sizeof(kp_extras_val) );
	s = Cvar_VariableString( "extras" );
	for ( i = 0; i < 4 && s[i]; i++ )
		kp_extras_val[i] = s[i] - '0';

	return true;
}

// retail 0x431980: the extras lists of the current model
static void KP_RebuildExtras( void )
{
	kp_playermodel_t	*pm = &kp_pm[kp_cur_model];
	int		i, j;

	for ( i = 0; i < 4; i++ )
	{
		memset( kp_extra_lists[i], 0, sizeof(kp_extra_lists[i]) );
		for ( j = 0; j < 8 && pm->extras[i][j][0]; j++ )
			kp_extra_lists[i][j] = pm->extras[i][j];
		s_player_extras_box[i].itemnames = kp_extra_lists[i];
		if ( s_player_extras_box[i].curvalue < 0 || s_player_extras_box[i].curvalue > 7
			|| !pm->extras[i][s_player_extras_box[i].curvalue][0] )
			s_player_extras_box[i].curvalue = 0;
		s_player_extras_title[i].generic.name = pm->extralabels[i];
	}
}

static void KP_ClampSpin( menulist_s *box )
{
	int	n = 0;

	if ( box->itemnames )
		while ( box->itemnames[n] )
			n++;
	if ( box->curvalue < 0 || box->curvalue >= n )
		box->curvalue = 0;
}

// retail 0x431A50
static void ModelCallback( void *unused )
{
	kp_playermodel_t	*pm;

	kp_cur_model = s_player_model_box.curvalue;
	pm = &kp_pm[kp_cur_model];
	s_player_legs_box.curvalue = kp_pm_sel[kp_cur_model][0];
	s_player_head_box.curvalue = kp_pm_sel[kp_cur_model][1];
	s_player_body_box.curvalue = kp_pm_sel[kp_cur_model][2];
	s_player_head_box.itemnames = (const char **)pm->head;
	s_player_body_box.itemnames = (const char **)pm->body;
	s_player_legs_box.itemnames = (const char **)pm->legs;
	// PATCH (community patch v1.21p12, P:sub_1101225D): fix for "changing model
	// in player setup after a model was downloaded can crash" -- a remembered
	// selection can be past the end of the new model's skin list.
	KP_ClampSpin (&s_player_head_box);
	KP_ClampSpin (&s_player_body_box);
	KP_ClampSpin (&s_player_legs_box);
	KP_RebuildExtras ();
}

static void KP_PlayerSpin( menulist_s *box, menuseparator_s *title, char *name, int y, void (*callback)(void *) )
{
	title->generic.type = MTYPE_SEPARATOR;
	title->generic.name = name;
	title->generic.x = -16;
	title->generic.y = y;
	box->generic.type = MTYPE_SPINCONTROL;
	box->generic.x = -86;
	box->generic.y = y + 10;
	box->generic.name = 0;
	box->generic.cursor_offset = -8;
	box->generic.callback = callback;
}

qboolean PlayerConfig_MenuInit( void )
{
	extern cvar_t *name;
	kp_playermodel_t	*pm;
	int		i;
	float	rate;

	if ( !KP_LoadPlayerModels() )
		return false;

	memset( &s_player_config_menu, 0, sizeof(s_player_config_menu) );
	s_player_config_menu.x = viddef.width / 2;
	s_player_config_menu.y = viddef.height / 2;
	s_player_config_menu.nitems = 0;

	s_player_name_field.generic.type = MTYPE_FIELD;
	s_player_name_field.generic.name = "name";
	s_player_name_field.generic.callback = 0;
	s_player_name_field.generic.x = 0;
	s_player_name_field.generic.y = 0;
	s_player_name_field.length = 20;
	s_player_name_field.visible_length = 20;
	Q_strlcpy( s_player_name_field.buffer, name->string, sizeof(s_player_name_field.buffer) );
	s_player_name_field.cursor = strlen( name->string );

	pm = &kp_pm[kp_cur_model];

	KP_PlayerSpin( &s_player_model_box, &s_player_model_title, "model", 60, ModelCallback );
	s_player_model_box.curvalue = kp_cur_model;
	s_player_model_box.itemnames = (const char **)kp_pmnames;

	KP_PlayerSpin( &s_player_head_box, &s_player_head_title, "head skin", 90, 0 );
	s_player_head_box.curvalue = kp_sel_head;
	s_player_head_box.itemnames = (const char **)pm->head;

	KP_PlayerSpin( &s_player_body_box, &s_player_body_title, "body skin", 110, 0 );
	s_player_body_box.curvalue = kp_sel_body;
	s_player_body_box.itemnames = (const char **)pm->body;

	KP_PlayerSpin( &s_player_legs_box, &s_player_legs_title, "legs skin", 130, 0 );
	s_player_legs_box.curvalue = kp_sel_legs;
	s_player_legs_box.itemnames = (const char **)pm->legs;

	for ( i = 0; i < 4; i++ )
	{
		KP_PlayerSpin( &s_player_extras_box[i], &s_player_extras_title[i], "extras", 165 + 20*i, 0 );
		s_player_extras_box[i].curvalue = kp_extras_val[i];
		s_player_extras_box[i].itemnames = rate_names;
	}

	rate = Cvar_VariableValue( "rate" );
	for ( i = 0; i < 6; i++ )
		if ( rate_tbl[i] == rate )
			break;
	KP_PlayerSpin( &s_player_rate_box, &s_player_rate_title, "connect speed", 275, RateCallback );
	s_player_rate_box.curvalue = i;
	s_player_rate_box.itemnames = rate_names;

	KP_PlayerSpin( &s_player_download_box, &s_player_download_title, "download skins", 300, DownloadSkinsCallback );
	s_player_download_box.curvalue = Cvar_VariableValue( "allow_download_players" ) ? 1 : 0;
	s_player_download_box.itemnames = kp_noyes_names;

	Menu_AddItem( &s_player_config_menu, &s_player_name_field );
	Menu_AddItem( &s_player_config_menu, &s_player_model_title );
	Menu_AddItem( &s_player_config_menu, &s_player_model_box );
	if ( s_player_head_box.itemnames )
	{
		Menu_AddItem( &s_player_config_menu, &s_player_head_title );
		Menu_AddItem( &s_player_config_menu, &s_player_head_box );
	}
	if ( s_player_body_box.itemnames )
	{
		Menu_AddItem( &s_player_config_menu, &s_player_body_title );
		Menu_AddItem( &s_player_config_menu, &s_player_body_box );
	}
	if ( s_player_legs_box.itemnames )
	{
		Menu_AddItem( &s_player_config_menu, &s_player_legs_title );
		Menu_AddItem( &s_player_config_menu, &s_player_legs_box );
	}
	for ( i = 0; i < 4; i++ )
	{
		Menu_AddItem( &s_player_config_menu, &s_player_extras_title[i] );
		Menu_AddItem( &s_player_config_menu, &s_player_extras_box[i] );
	}
	// PATCH (community patch v1.21p12, 0x004318D4/0x004318E3): "connect speed
	// setting obsoleted" -- the item is not added (rate defaults to 25000)
	Menu_AddItem( &s_player_config_menu, &s_player_download_title );
	Menu_AddItem( &s_player_config_menu, &s_player_download_box );

	KP_Menu_PositionSubmenu( &s_player_config_menu, -70, -20 );
	KP_RebuildExtras ();

	return true;
}

/*
retail PlayerConfig_MenuDraw 0x431AC0: preview animation -- idle frames 0-31,
and after each idle loop a 20% chance of one of 37-46, 47-62, 63-77; a new
frame every 200 ms, lerped
*/
static int	kp_pv_lasttime, kp_pv_frame, kp_pv_oldframe, kp_pv_start, kp_pv_end = 31;

void PlayerConfig_MenuDraw( void )
{
	static const int	anims[3][2] = { { 37, 46 }, { 47, 62 }, { 63, 77 } };
	kp_playermodel_t	*pm = &kp_pm[kp_cur_model];
	refdef_t	refdef;
	entity_t	ents[8];
	char		scratch[MAX_QPATH];
	int			n, i;
	float		backlerp;
	vec3_t		ang, fwd;

	if ( !kp_numpm )
		return;

	// remember this model's skin choice (retail 0x47C3B8)
	kp_pm_sel[kp_cur_model][0] = s_player_legs_box.curvalue;
	kp_pm_sel[kp_cur_model][1] = s_player_head_box.curvalue;
	kp_pm_sel[kp_cur_model][2] = s_player_body_box.curvalue;

	memset( &refdef, 0, sizeof(refdef) );
	refdef.x = viddef.width / 2 + viddef.width / 8;
	refdef.y = viddef.height / 5;
	refdef.width = (int)(viddef.width * 0.0015625 * 220.0);
	refdef.height = (int)(viddef.height * 0.0020833334 * 350.0);
	refdef.fov_x = 40;
	refdef.fov_y = CalcFov( refdef.fov_x, refdef.width, refdef.height );
	refdef.time = cls.realtime * 0.001;
	refdef.viewangles[PITCH] = 20;

	if ( kp_pv_lasttime )
	{
		if ( cls.realtime / 200 != kp_pv_lasttime / 200 )
		{
			kp_pv_oldframe = kp_pv_frame++;
			if ( kp_pv_frame > kp_pv_end )
			{
				if ( kp_pv_start || rand() % 100 >= 20 )
				{
					kp_pv_start = 0;
					kp_pv_end = 31;
				}
				else
				{
					i = rand() % 3;
					kp_pv_start = anims[i][0];
					kp_pv_end = anims[i][1];
				}
				kp_pv_frame = kp_pv_start;
			}
		}
	}
	else
	{
		kp_pv_oldframe = kp_pv_start;
		kp_pv_frame = kp_pv_start + 1;
	}
	kp_pv_lasttime = cls.realtime;
	backlerp = 1.0f - ( cls.realtime * 0.005f - ( cls.realtime / 200 ) );

	memset( ents, 0, sizeof(ents) );

	// legs, body, head, weapon
	Com_sprintf( scratch, sizeof(scratch), "players/%s/legs.mdx", pm->directory );
	ents[0].model = re.RegisterModel( scratch );
	Com_sprintf( scratch, sizeof(scratch), "%s/%s.tga", pm->legsfolder, pm->legs[s_player_legs_box.curvalue] );
	ents[0].skin = re.RegisterSkin( scratch );

	Com_sprintf( scratch, sizeof(scratch), "players/%s/body.mdx", pm->directory );
	ents[1].model = re.RegisterModel( scratch );
	Com_sprintf( scratch, sizeof(scratch), "%s/%s.tga", pm->bodyfolder, pm->body[s_player_body_box.curvalue] );
	ents[1].skin = re.RegisterSkin( scratch );

	{
		char	c = pm->head[s_player_head_box.curvalue][5];

		ents[2].model = NULL;
		if ( c >= '5' )
		{	// head skins 5xx and up use head1.mdx, head2.mdx ...
			Com_sprintf( scratch, sizeof(scratch), "players/%s/head%i.mdx", pm->directory, c - '4' );
			ents[2].model = re.RegisterModel( scratch );
		}
		if ( !ents[2].model )
		{
			Com_sprintf( scratch, sizeof(scratch), "players/%s/head.mdx", pm->directory );
			ents[2].model = re.RegisterModel( scratch );
		}
	}
	Com_sprintf( scratch, sizeof(scratch), "%s/%s.tga", pm->headfolder, pm->head[s_player_head_box.curvalue] );
	ents[2].skin = re.RegisterSkin( scratch );

	Com_sprintf( scratch, sizeof(scratch), "players/%s/w_shotgun.mdx", pm->directory );
	ents[3].model = re.RegisterModel( scratch );

	for ( i = 0; i < 4; i++ )
	{
		VectorSet( ents[i].origin, 150, 0, -25 );
		ents[i].angles[YAW] = 180;
	}

	n = 4;
	for ( i = 0; i < 4; i++ )
	{
		int		v = s_player_extras_box[i].curvalue;

		if ( v < 1 || v > 7 || !kp_extra_lists[i][v] )
			continue;
		Com_sprintf( scratch, sizeof(scratch), "players/%s/%s.mdx", pm->directory, kp_extra_lists[i][v] );
		ents[n].model = re.RegisterModel( scratch );
		// KP-PORT (cigar/hats floating above the
		// head): the extras share the body's origin, as they do in game.
		// Retail's menu code writes (120, 0, -15) here, yet retail draws them
		// in place (checked side by side, male_thug cap and female_chick
		// cigar), so the port matches the picture, not that constant.
		VectorSet( ents[n].origin, 150, 0, -25 );
		ents[n].angles[YAW] = 180;
		n++;
	}

	for ( i = 0; i < n; i++ )
	{
		entity_t	*e = &ents[i];
		model_lighting_t	*ml = &e->model_lighting;
		float		c;
		int			k;

		e->flags = RF_DIMLIGHT;
		e->origin[0] -= 20 + 10;
		e->origin[2] += -30 + 10;
		VectorCopy( e->origin, e->oldorigin );
		e->renderfx |= RF2_DIR_LIGHTS | RF2_NOSHADOW;
		e->frame = kp_pv_frame;
		e->oldframe = kp_pv_oldframe;
		e->backlerp = backlerp;

		// three lights: a coloured one circling the model, two white fills
		ml->num_dir_lights = 3;
		ang[PITCH] = (float)( ( cls.realtime / 50 ) % 360 - 180 );
		ang[YAW] = (float)( ( cls.realtime / 100 ) % 360 - 180 );
		ang[ROLL] = 0;
		AngleVectors( ang, fwd, NULL, NULL );
		for ( k = 0; k < 3; k++ )
		{
			c = -( fwd[k] * fwd[k] ) - 0.3f;
			ml->light_colors[0][k] = 1.0f - c * 0.8f;
		}
		ang[PITCH] = 0;
		ang[YAW] = (float)( ( cls.realtime / 20 ) % 360 - 180 );
		AngleVectors( ang, fwd, NULL, NULL );
		fwd[0] = -( fwd[0] * fwd[0] ) - 0.3f;
		VectorMA( e->origin, 80, fwd, ml->light_orgs[0] );
		ml->light_orgs[0][2] = -10;
		ml->light_intensities[0] = 300;
		VectorSet( ml->light_colors[1], 1, 1, 1 );
		VectorSet( ml->light_orgs[1], 60, 60, 0 );
		ml->light_intensities[1] = 200;
		VectorSet( ml->light_colors[2], 1, 1, 1 );
		VectorSet( ml->light_orgs[2], -60, 60, 0 );
		ml->light_intensities[2] = 200;
	}

	refdef.num_entities = n;
	refdef.entities = ents;
	refdef.lightstyles = 0;
	refdef.areabits = 0;
	refdef.rdflags = RDF_NOWORLDMODELALPHA;

	Menu_Draw( &s_player_config_menu );

	refdef.height += 4;
	SCR_RenderFrameHud( &refdef );	// PATCH: the preview inside the menu screen
}

const char *PlayerConfig_MenuKey (int key)
{
	char	scratch[1024];
	int		i;

	if ( key == K_ESCAPE )
	{
		kp_playermodel_t	*pm = &kp_pm[kp_cur_model];

		Cvar_Set( "name", s_player_name_field.buffer );

		Com_sprintf( scratch, sizeof(scratch), "%s/%s %s %s", pm->directory,
			pm->head[s_player_head_box.curvalue] + 5,
			pm->body[s_player_body_box.curvalue] + 5,
			pm->legs[s_player_legs_box.curvalue] + 5 );
		Cvar_Set( "skin", scratch );

		for ( i = 0; i < 4; i++ )
			scratch[i] = '0' + s_player_extras_box[i].curvalue;
		scratch[4] = 0;
		Cvar_Set( "extras", scratch );

		KP_FreePlayerModels ();
	}
	return Default_MenuKey( &s_player_config_menu, key );
}


void M_Menu_PlayerConfig_f (void)
{
	if (!M_VirtualInit (PlayerConfig_MenuInit))	// PATCH: menu screen
	{
		Menu_SetStatusBar( &s_multiplayer_menu, "No valid player models found" );
		return;
	}
	Menu_SetStatusBar( &s_multiplayer_menu, NULL );
	M_PushMenu( PlayerConfig_MenuDraw, PlayerConfig_MenuKey );
}


/*
=======================================================================

GALLERY MENU

=======================================================================
*/
#if 0
void M_Menu_Gallery_f( void )
{
	extern void Gallery_MenuDraw( void );
	extern const char *Gallery_MenuKey( int key );

	M_PushMenu( Gallery_MenuDraw, Gallery_MenuKey );
}
#endif

/*
=======================================================================

QUIT MENU

=======================================================================
*/

const char *M_Quit_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
	case 'n':
	case 'N':
		M_PopMenu ();
		break;

	case 'Y':
	case 'y':
		cls.key_dest = key_console;
		CL_Quit_f ();
		break;

	default:
		break;
	}

	return NULL;

}


void M_Quit_Draw (void)
{
	int		w, h;

	// KP-PORT: retail M_Quit_Draw 0x432D70 -- black screen, then the
	// centred /pics/quit.tga (Q2 drew "quit" over the faded screen)
	re.DrawFillAlpha (0, 0, viddef.width, viddef.height, 0, 0, 0, 1.0f);
	re.DrawGetPicSize (&w, &h, "/pics/quit.tga");
	re.DrawPic ( (viddef.width-w)/2, (viddef.height-h)/2, "/pics/quit.tga");
}


void M_Menu_Quit_f (void)
{
	M_PushMenu (M_Quit_Draw, M_Quit_Key);
}



//=============================================================================
/* Menu Subsystem */


/*
=================
M_Init
=================
*/
void M_Init (void)
{
	Cmd_AddCommand ("menu_main", M_Menu_Main_f);
	Cmd_AddCommand ("menu_game", M_Menu_Game_f);
		Cmd_AddCommand ("menu_loadgame", M_Menu_LoadGame_f);
		Cmd_AddCommand ("menu_savegame", M_Menu_SaveGame_f);
		Cmd_AddCommand ("menu_joinserver", M_Menu_JoinServer_f);
			Cmd_AddCommand ("menu_addressbook", M_Menu_AddressBook_f);
		Cmd_AddCommand ("menu_startserver", M_Menu_StartServer_f);
			Cmd_AddCommand ("menu_dmoptions", M_Menu_DMOptions_f);
		Cmd_AddCommand ("menu_playerconfig", M_Menu_PlayerConfig_f);
			// KP-PORT: retail M_Init 0x432E00 has no menu_downloadoptions (Q2's menu)
			// Cmd_AddCommand ("menu_downloadoptions", M_Menu_DownloadOptions_f);
		Cmd_AddCommand ("menu_credits", M_Menu_Credits_f );
	Cmd_AddCommand ("menu_multiplayer", M_Menu_Multiplayer_f );
	Cmd_AddCommand ("menu_video", M_Menu_Video_f);
	Cmd_AddCommand ("menu_options", M_Menu_Options_f);
		Cmd_AddCommand ("menu_keys", M_Menu_Keys_f);
	Cmd_AddCommand ("menu_quit", M_Menu_Quit_f);
}


/*
=================
M_Draw
=================
*/
void M_Draw (void)
{
	if (cls.key_dest != key_menu)
		return;

	// repaint everything next frame
	SCR_DirtyScreen ();

	// dim everything behind it down
	if (cl.cinematictime > 0)
		re.DrawFill (0,0,viddef.width, viddef.height, 0);
	else
		re.DrawFadeScreen ();

	// PATCH (community patch v1.21p12, P:sub_11012474, "larger menus"): the
	// menus are drawn in a 600-line virtual screen on bigger screens
	SCR_BeginVirtual (M_Scale ());
	m_drawfunc ();
	SCR_EndVirtual ();

	// PATCH (community patch v1.21p12, P:sub_11012474): the version in
	// small text bottom right (retail's "v1.21" in Menu_Draw is skipped),
	// and in the settings menus a note when config.cfg will not be written
	// (a mod was played this session, see CL_BeforeGamedirChange)
	{
		static const float	grey[3] = { 0.9f, 0.9f, 0.9f };
		static const float	white[3] = { 1, 1, 1 };
		static const char	*note[3] = {
			"Note: Changes made now will be lost the next",
			"      time Kingpin is run. Changes should be",
			"      made without playing a mod to keep them." };
		const char	*ver = "v1.21p12";
		int			y = viddef.height - 13;
		int			i;
		extern void	VID_MenuDraw (void);

		Con_DrawHiText (viddef.width - (int)strlen (ver) * 7 - 4, y, ver, 99, 7, 0.59090906f, grey, 1, false);

		if (cl_noconfigwrite && (m_drawfunc == Options_MenuDraw || m_drawfunc == Keys_MenuDraw
			|| m_drawfunc == VID_MenuDraw || m_drawfunc == PlayerConfig_MenuDraw))
		{
			for (i = 0; i < 3; i++)
				Con_DrawHiText (viddef.width - (int)strlen (note[2]) * 7 - 4, y - 40 + i * 11,
					note[i], 99, 7, 0.59090906f, white, 1, false);
		}
	}

	// delay playing the enter sound until after the
	// menu has been drawn, to avoid delay while
	// caching images
	if (m_entersound)
	{
		S_StartLocalSound( menu_in_sound );
		m_entersound = false;
	}
}


/*
=================
M_Keydown
=================
*/
void M_Keydown (int key)
{
	const char *s;

	if (m_keyfunc)
		if ( ( s = m_keyfunc( key ) ) != 0 )
			S_StartLocalSound( ( char * ) s );
}


