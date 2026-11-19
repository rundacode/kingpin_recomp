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
// Main windowed and fullscreen graphics interface module. This module
// is used for both the software and OpenGL rendering versions of the
// Quake refresh engine.
#include <assert.h>
#include <float.h>

#include "..\client\client.h"
#include "winquake.h"
//#include "zmouse.h"

// Structure containing functions exported from refresh DLL
refexport_t	re;

cvar_t *win_noalttab;	// KP-PORT: holds retail "win_allowalttab" (0 = alt-tab blocked); name kept from Q2

#ifndef WM_MOUSEWHEEL
#define WM_MOUSEWHEEL (WM_MOUSELAST+1)  // message that will be supported by the OS 
#endif

static UINT MSH_MOUSEWHEEL;

// Console variables that we need to access from this module
cvar_t		*vid_gamma;
cvar_t		*vid_ref;			// Name of Refresh DLL loaded
cvar_t		*vid_xpos;			// X coordinate of window position
cvar_t		*vid_ypos;			// Y coordinate of window position
cvar_t		*vid_fullscreen;
cvar_t		*r_customwidth;		// KP/QOL: custom window/resolution size
cvar_t		*r_customheight;

// Global variables used internally by this module
viddef_t	viddef;				// global video state; used by other modules
int			vidref_val = VIDREF_GL;	// Kingpin: GL only
HINSTANCE	reflib_library;		// Handle to refresh DLL 
qboolean	reflib_active = 0;

HWND        cl_hwnd;            // Main window handle for life of program

#define VID_NUM_MODES ( sizeof( vid_modes ) / sizeof( vid_modes[0] ) )

LONG WINAPI MainWndProc( HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam );

static qboolean s_alttab_disabled;

// PATCH (community patch v1.21p12): window sizing state, see
// VID_CheckWindowChanges
static int		kp_wm_size;			// last WM_SIZE client size (windowed)
static qboolean	kp_sizing;			// title shows the size while dragging
static qboolean	kp_sizing_cleared, kp_moving_cleared;
static int		kp_desktop_w = 640, kp_desktop_h = 480;
void S_ClearBuffer (void);
void VID_NewWindow (int width, int height);

extern	unsigned	sys_msg_time;

/*
** WIN32 helper functions
*/
extern qboolean s_win95;

// PATCH (community patch v1.21p12, 0x00449B50 / 0x00449E20): fix for
// "Alt-tab does not work even when enabled" -- the SystemParametersInfo /
// RegisterHotKey bodies are skipped, only the flag changes. Alt+Tab and
// Alt+Enter are blocked by the low-level keyboard hook below instead.
static void WIN_DisableAltTab( void )
{
	s_alttab_disabled = true;
}

void WIN_EnableAltTab( void )	// KP-PORT: not static, Com_Error calls it (retail 0x42071A)
{
	s_alttab_disabled = false;
}

/*
** PATCH (community patch v1.21p12, AppActivate hooks P:sub_11011309,
** P:sub_1100E0F1, P:sub_11011233): CPU priority (win_priority -2..2) and a
** WH_KEYBOARD_LL hook while the window is active. The hook swallows the
** Windows keys in game or fullscreen, and Alt+Tab / Alt+Enter when
** win_allowalttab is 0.
*/
static cvar_t	*win_priority;
static HHOOK	kp_kbhook;

static LRESULT CALLBACK WIN_LowLevelKeyboard (int nCode, WPARAM wParam, LPARAM lParam)
{
	if (nCode == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_KEYUP
		|| wParam == WM_SYSKEYDOWN || wParam == WM_SYSKEYUP))
	{
		KBDLLHOOKSTRUCT	*kb = (KBDLLHOOKSTRUCT *)lParam;

		if ((kb->vkCode == VK_LWIN || kb->vkCode == VK_RWIN)
			&& ((cls.key_dest == key_game && cls.state >= ca_connected)
				|| (vid_fullscreen && vid_fullscreen->value)))
			return 1;
		if ((kb->vkCode == VK_TAB || kb->vkCode == VK_RETURN)
			&& (kb->flags & LLKHF_ALTDOWN) && !win_noalttab->value)
			return 1;
	}
	return CallNextHookEx (kp_kbhook, nCode, wParam, lParam);
}

static void WIN_ApplyPriority (void)
{
	static const DWORD	classes[5] = { IDLE_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS,
		NORMAL_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, HIGH_PRIORITY_CLASS };
	int		p;

	if (win_priority->value < -2)
		Cvar_SetValue ("win_priority", -2);
	else if (win_priority->value > 2)
		Cvar_SetValue ("win_priority", 2);
	p = (int)win_priority->value;
	SetPriorityClass (GetCurrentProcess (), classes[p + 2]);
	win_priority->modified = false;
}

static void WIN_ActivateSystem (qboolean active)
{
	if (!win_priority)
		return;
	if (active)
	{
		WIN_ApplyPriority ();
		if (!kp_kbhook)
			kp_kbhook = SetWindowsHookEx (WH_KEYBOARD_LL, WIN_LowLevelKeyboard, global_hInstance, 0);
		return;
	}
	if (win_priority->value > 0)
		SetPriorityClass (GetCurrentProcess (), NORMAL_PRIORITY_CLASS);
	if (kp_kbhook)
	{
		UnhookWindowsHookEx (kp_kbhook);
		kp_kbhook = NULL;
	}
}

/*
==========================================================================

DLL GLUE

==========================================================================
*/

#define	MAXPRINTMSG	16384
void VID_Printf (int print_level, char *fmt, ...)
{
	va_list		argptr;
	char		msg[MAXPRINTMSG];
	static qboolean	inupdate;
	
	va_start (argptr,fmt);
	Q_vsnprintf (msg, sizeof(msg), fmt,argptr);
	va_end (argptr);

	// PATCH (community patch v1.21p12, VID_LoadRefresh 0x0044A5D0 ->
	// P:sub_11004487): a renderer message identical to the previous one
	// within 100 ms is dropped ("duplicate lines eliminated", r_speeds)
	{
		static char	last[MAXPRINTMSG];
		static int	lasttime;
		int			now = Sys_Milliseconds ();

		if (!strcmp (msg, last) && now - lasttime <= 100)
		{
			lasttime = now;
			return;
		}
		Q_strlcpy (last, msg, sizeof(last));
		lasttime = now;
	}

	if (print_level == PRINT_ALL)
	{
		Com_Printf ("%s", msg);
	}
	else if ( print_level == PRINT_DEVELOPER )
	{
		Com_DPrintf ("%s", msg);
	}
	else if ( print_level == PRINT_ALERT )
	{
		MessageBox( 0, msg, "PRINT_ALERT", MB_ICONWARNING );
		OutputDebugString( msg );
	}
}

void VID_Error (int err_level, char *fmt, ...)
{
	va_list		argptr;
	char		msg[MAXPRINTMSG];
	static qboolean	inupdate;
	
	va_start (argptr,fmt);
	Q_vsnprintf (msg, sizeof(msg), fmt,argptr);
	va_end (argptr);

	Com_Error (err_level,"%s", msg);
}

//==========================================================================

byte        scantokey[128] = 
					{ 
//  0           1       2       3       4       5       6       7 
//  8           9       A       B       C       D       E       F 
	0  ,    27,     '1',    '2',    '3',    '4',    '5',    '6', 
	'7',    '8',    '9',    '0',    '-',    '=',    K_BACKSPACE, 9, // 0 
	'q',    'w',    'e',    'r',    't',    'y',    'u',    'i', 
	'o',    'p',    '[',    ']',    13 ,    K_CTRL,'a',  's',      // 1 
	'd',    'f',    'g',    'h',    'j',    'k',    'l',    ';', 
	'\'' ,    '`',    K_SHIFT,'\\',  'z',    'x',    'c',    'v',      // 2 
	'b',    'n',    'm',    ',',    '.',    '/',    K_SHIFT,'*', 
	K_ALT,' ',   0  ,    K_F1, K_F2, K_F3, K_F4, K_F5,   // 3 
	K_F6, K_F7, K_F8, K_F9, K_F10,  K_PAUSE,    0  , K_HOME, 
	K_UPARROW,K_PGUP,K_KP_MINUS,K_LEFTARROW,K_KP_5,K_RIGHTARROW, K_KP_PLUS,K_END, //4 
	K_DOWNARROW,K_PGDN,K_INS,K_DEL,0,0,             0,              K_F11, 
	K_F12,0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0,        // 5
	0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0, 
	0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0,        // 6 
	0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0, 
	0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0  ,    0         // 7 
}; 

/*
=======
MapKey

Map from windows to quake keynums
=======
*/
int MapKey (int key)
{
	int result;
	int modified = ( key >> 16 ) & 255;
	qboolean is_extended = false;

	if ( modified > 127)
		return 0;

	if ( key & ( 1 << 24 ) )
		is_extended = true;

	result = scantokey[modified];

	if ( !is_extended )
	{
		switch ( result )
		{
		case K_HOME:
			return K_KP_HOME;
		case K_UPARROW:
			return K_KP_UPARROW;
		case K_PGUP:
			return K_KP_PGUP;
		case K_LEFTARROW:
			return K_KP_LEFTARROW;
		case K_RIGHTARROW:
			return K_KP_RIGHTARROW;
		case K_END:
			return K_KP_END;
		case K_DOWNARROW:
			return K_KP_DOWNARROW;
		case K_PGDN:
			return K_KP_PGDN;
		case K_INS:
			return K_KP_INS;
		case K_DEL:
			return K_KP_DEL;
		default:
			return result;
		}
	}
	else
	{
		switch ( result )
		{
		case 0x0D:
			return K_KP_ENTER;
		case 0x2F:
			return K_KP_SLASH;
		case 0xAF:
			return K_KP_PLUS;
		}
		return result;
	}
}

void AppActivate(BOOL fActive, BOOL minimize)
{
	Minimized = minimize;

	Key_ClearStates();

	// we don't want to act like we're active if we're minimized
	if (fActive && !Minimized)
		ActiveApp = true;
	else
		ActiveApp = false;

	// minimize/restore mouse-capture on demand
	if (!ActiveApp)
	{
		IN_Activate (false);
		CDAudio_Activate (false);
		S_AppActivate (false);		// PATCH (community patch v1.21p12): replaces S_Activate
		WIN_ActivateSystem (false);	// PATCH

		if ( !win_noalttab->value )		// KP-PORT: retail AppActivate 0x449D50, win_allowalttab 0
		{
			WIN_EnableAltTab();
		}
	}
	else
	{
		IN_Activate (true);
		CDAudio_Activate (true);
		S_AppActivate (true);		// PATCH (community patch v1.21p12): replaces S_Activate
		WIN_ActivateSystem (true);	// PATCH
		if ( !win_noalttab->value )
		{
			WIN_DisableAltTab();
		}
	}
}

/*
====================
MainWndProc

main window procedure
====================
*/
LONG WINAPI MainWndProc (
    HWND    hWnd,
    UINT    uMsg,
    WPARAM  wParam,
    LPARAM  lParam)
{
	LONG			lRet = 0;

	// PATCH (community patch v1.21p12, MainWndProc pre-filter, report D2):
	// the wheel scrolls the console directly, like PgUp/PgDn, while it is open
	// (or in game while not connected), and nothing else sees it -- no
	// "MWHEEL_U is unbound, hit F4 to set." from Key_Event
	if ( ( uMsg == WM_MOUSEWHEEL || uMsg == MSH_MOUSEWHEEL )
		&& ( cls.key_dest == key_console || ( cls.key_dest == key_game && cls.state != ca_active ) ) )
	{
		extern void Key_Console (int key);
		int	delta = ( uMsg == WM_MOUSEWHEEL ) ? ( short ) HIWORD( wParam ) : ( int ) wParam;

		Key_Console( delta > 0 ? K_PGUP : K_PGDN );
		return 0;
	}

	if ( uMsg == MSH_MOUSEWHEEL )
	{
		if ( ( ( int ) wParam ) > 0 )
		{
			Key_Event( K_MWHEELUP, true, sys_msg_time );
			Key_Event( K_MWHEELUP, false, sys_msg_time );
		}
		else
		{
			Key_Event( K_MWHEELDOWN, true, sys_msg_time );
			Key_Event( K_MWHEELDOWN, false, sys_msg_time );
		}
        return DefWindowProc (hWnd, uMsg, wParam, lParam);
	}

	// PATCH (community patch v1.21p12, MainWndProc pre-filter P:0x110149D8):
	// during demo playback the wheel drives the demo controls and the left
	// button gives free look
	{
		extern FILE		*SV_DemoFile (void);
		extern int		cl_demowheel;
		extern qboolean	cl_demolook;

		if (SV_DemoFile ())
		{
			if (uMsg == WM_MOUSEWHEEL && cls.key_dest == key_game)
			{
				cl_demowheel = (int)wParam;
				return 0;
			}
			if (uMsg == WM_LBUTTONDOWN)
			{
				cl_demolook = true;
				VectorCopy (cl.refdef.viewangles, cl.viewangles);
			}
			else if (uMsg == WM_LBUTTONUP)
				cl_demolook = false;
		}
		else
			cl_demolook = false;
	}

	switch (uMsg)
	{
	case WM_MOUSEWHEEL:
		/*
		** this chunk of code theoretically only works under NT4 and Win98
		** since this message doesn't exist under Win95
		*/
		if ( ( short ) HIWORD( wParam ) > 0 )
		{
			Key_Event( K_MWHEELUP, true, sys_msg_time );
			Key_Event( K_MWHEELUP, false, sys_msg_time );
		}
		else
		{
			Key_Event( K_MWHEELDOWN, true, sys_msg_time );
			Key_Event( K_MWHEELDOWN, false, sys_msg_time );
		}
		break;

	case WM_MOUSEHWHEEL:
		// PATCH (community patch v1.21p12, P:sub_1100F402): horizontal wheel
		{
			int	key = ((short)HIWORD(wParam) > 0) ? K_MWHEEL_R : K_MWHEEL_L;

			Key_Event( key, true, sys_msg_time );
			Key_Event( key, false, sys_msg_time );
		}
		break;

	case WM_INPUT:
		// PATCH (community patch v1.21p12, P:sub_1100F402): raw mouse deltas
		{
			extern void IN_RawMouseInput (LPARAM lParam);
			IN_RawMouseInput (lParam);
		}
		break;

	case WM_HOTKEY:
		return 0;

	// PATCH (community patch v1.21p12, P:sub_1100F402): resizable window
	case WM_SIZE:
		if ( wParam != SIZE_MINIMIZED && lParam && vid_fullscreen && !vid_fullscreen->value )
		{
			kp_wm_size = (int)lParam;
			if ( kp_sizing_cleared )
			{
				kp_sizing = true;
				SetWindowText( hWnd, va("Kingpin - %d x %d", LOWORD(lParam), HIWORD(lParam)) );
			}
		}
		return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case WM_SIZING:
		if ( !kp_sizing_cleared )
		{
			S_ClearBuffer ();
			kp_sizing_cleared = true;
		}
		return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case WM_MOVING:
		if ( !kp_moving_cleared )
		{
			S_ClearBuffer ();
			kp_moving_cleared = true;
		}
		return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case WM_EXITSIZEMOVE:
		kp_sizing_cleared = false;
		return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case 0x02E0:	// WM_DPICHANGED
		// KP-PORT: the window moved to a monitor with another
		// display scale. Windows only suggests a new place; the picture
		// keeps its pixel size and just the frame is resized for the new
		// scale (so vid_size stays as it is).
		if ( vid_fullscreen && !vid_fullscreen->value )
		{
			typedef BOOL (WINAPI *AdjustForDpi_t)(LPRECT, DWORD, BOOL, DWORD, UINT);
			AdjustForDpi_t	pAdjust = (AdjustForDpi_t)GetProcAddress (GetModuleHandleA ("user32.dll"), "AdjustWindowRectExForDpi");
			RECT			*suggested = (RECT *)lParam;
			RECT			r;

			GetClientRect( hWnd, &r );
			if ( pAdjust && r.right > 0 && r.bottom > 0
				&& pAdjust( &r, GetWindowLong( hWnd, GWL_STYLE ), FALSE, 0, HIWORD(wParam) ) )
			{
				SetWindowPos( hWnd, NULL, suggested->left, suggested->top, r.right - r.left, r.bottom - r.top,
					SWP_NOZORDER | SWP_NOACTIVATE );
				return 0;
			}
		}
		return 0;

	case WM_GETMINMAXINFO:
		{
			MINMAXINFO	*mmi = (MINMAXINFO *)lParam;
			RECT		r = { 0, 0, 640, 480 };

			KP_AdjustWindowRect( &r, GetWindowLong( hWnd, GWL_STYLE ), hWnd, 0, 0 );	// KP-PORT: frame at the window's scale
			mmi->ptMinTrackSize.x = r.right - r.left;
			mmi->ptMinTrackSize.y = r.bottom - r.top;
			if ( mmi->ptMaxTrackSize.x < r.right - r.left + kp_desktop_w - 640 )
				mmi->ptMaxTrackSize.x = r.right - r.left + kp_desktop_w - 640;
			if ( mmi->ptMaxTrackSize.y < r.bottom - r.top + kp_desktop_h - 480 )
				mmi->ptMaxTrackSize.y = r.bottom - r.top + kp_desktop_h - 480;
		}
		return 0;

	case WM_CREATE:
		cl_hwnd = hWnd;

		MSH_MOUSEWHEEL = RegisterWindowMessage("MSWHEEL_ROLLMSG"); 
        return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case WM_PAINT:
		SCR_DirtyScreen ();	// force entire screen to update next frame
        return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case WM_DESTROY:
		// let sound and input know about this?
		cl_hwnd = NULL;
        return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case WM_ACTIVATE:
		{
			int	fActive, fMinimized;

			// KJB: Watch this for problems in fullscreen modes with Alt-tabbing.
			fActive = LOWORD(wParam);
			fMinimized = (BOOL) HIWORD(wParam);

			AppActivate( fActive != WA_INACTIVE, fMinimized);

			if ( reflib_active )
				re.AppActivate( !( fActive == WA_INACTIVE ) );
		}
        return DefWindowProc (hWnd, uMsg, wParam, lParam);

	case WM_MOVE:
		{
			int		xPos, yPos;
			RECT r;
			int		style;

			if (!vid_fullscreen->value)
			{
				xPos = (short) LOWORD(lParam);    // horizontal position 
				yPos = (short) HIWORD(lParam);    // vertical position 

				r.left   = 0;
				r.top    = 0;
				r.right  = 1;
				r.bottom = 1;

				style = GetWindowLong( hWnd, GWL_STYLE );
				KP_AdjustWindowRect( &r, style, hWnd, 0, 0 );

				Cvar_SetValue( "vid_xpos", xPos + r.left);
				Cvar_SetValue( "vid_ypos", yPos + r.top);
				vid_xpos->modified = false;
				vid_ypos->modified = false;
				if (ActiveApp)
					IN_Activate (true);
			}
		}
        return DefWindowProc (hWnd, uMsg, wParam, lParam);

// this is complicated because Win32 seems to pack multiple mouse events into
// one update sometimes, so we always check all states and look for events
	case WM_LBUTTONDOWN:
	case WM_LBUTTONUP:
	case WM_RBUTTONDOWN:
	case WM_RBUTTONUP:
	case WM_MBUTTONDOWN:
	case WM_MBUTTONUP:
	case WM_XBUTTONDOWN:	// PATCH (community patch v1.21p12): side buttons
	case WM_XBUTTONUP:
	case WM_MOUSEMOVE:
		{
			int	temp;

			temp = 0;

			if (wParam & MK_LBUTTON)
				temp |= 1;

			if (wParam & MK_RBUTTON)
				temp |= 2;

			if (wParam & MK_MBUTTON)
				temp |= 4;

			// PATCH (community patch v1.21p12, P:0x11014A8F): MOUSE4/MOUSE5
			if (wParam & MK_XBUTTON1)
				temp |= 8;

			if (wParam & MK_XBUTTON2)
				temp |= 16;

			IN_MouseEvent (temp);
		}
		if (uMsg == WM_XBUTTONDOWN || uMsg == WM_XBUTTONUP)
			return TRUE;	// XBUTTON messages report TRUE when handled
		break;

	case WM_SYSCOMMAND:
		if ( wParam == SC_SCREENSAVE )
			return 0;
		// PATCH (community patch v1.21p12, P:sub_11012134): fix for "Alt+F4
		// results in an error message" -- closing the window quits cleanly
		if ( (wParam & 0xFFF0) == SC_CLOSE )
		{
			Cbuf_AddText ("quit\n");
			return 0;
		}
        return DefWindowProc (hWnd, uMsg, wParam, lParam);
	case WM_SYSKEYDOWN:
		if ( wParam == 13 )
		{
			if ( vid_fullscreen )
			{
				Cvar_SetValue( "vid_fullscreen", !vid_fullscreen->value );
			}
			return 0;
		}
		// fall through
	case WM_KEYDOWN:
		Key_Event( MapKey( lParam ), true, sys_msg_time);
		break;

	case WM_CHAR:
		// PATCH (community patch v1.21p12, P:sub_1100EFF8): typed characters
		// for the console and chat, in the keyboard's own layout
		{
			extern void Key_CharEvent (int ch);
			Key_CharEvent ((int)wParam);
		}
		return 0;

	case WM_SYSKEYUP:
	case WM_KEYUP:
		Key_Event( MapKey( lParam ), false, sys_msg_time);
		break;

	case MM_MCINOTIFY:
		{
			LONG CDAudio_MessageHandler(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
			lRet = CDAudio_MessageHandler (hWnd, uMsg, wParam, lParam);
		}
		break;

	default:	// pass all unhandled messages to DefWindowProc
        return DefWindowProc (hWnd, uMsg, wParam, lParam);
    }

    /* return 0 if handled message, 1 if not */
    return DefWindowProc( hWnd, uMsg, wParam, lParam );
}

/*
============
VID_Restart_f

Console command to re-start the video mode and refresh DLL. We do this
simply by setting the modified flag for the vid_ref variable, which will
cause the entire video mode and refresh DLL to be reset on the next frame.
============
*/
void VID_Restart_f (void)
{
	vid_ref->modified = true;
}

void VID_Front_f( void )
{
	SetWindowLong( cl_hwnd, GWL_EXSTYLE, WS_EX_TOPMOST );
	SetForegroundWindow( cl_hwnd );
}

/*
** VID_GetModeInfo
*/
typedef struct vidmode_s
{
	const char *description;
	int         width, height;
	int         mode;
} vidmode_t;

// KP-PORT (RC1): retail's mode table (kingpin.exe .data 0x45A3B8, read by
// VID_GetModeInfo at 0x44A420 with `mode < 7`). Kingpin dropped Q2's three
// low modes and 2048x1536, so gl_mode 0 is 640x480 -- the value retail's
// default.cfg sets. With Q2's table a fresh install started at 320x240.
// (Unused since the community patch mode list below.)
vidmode_t vid_modes[] =
{
	{ "Mode 3: 640x480",   640, 480,   3 },
	{ "Mode 4: 800x600",   800, 600,   4 },
	{ "Mode 5: 960x720",   960, 720,   5 },
	{ "Mode 6: 1024x768",  1024, 768,  6 },
	{ "Mode 7: 1152x864",  1152, 864,  7 },
	{ "Mode 8: 1280x960",  1280, 960,  8 },
	{ "Mode 9: 1600x1200", 1600, 1200, 9 }
};

/*
** PATCH (community patch v1.21p12, P:sub_11005A8B / sub_110059D7 /
** sub_11005B07 / sub_11005B52): "more screen resolution options". gl_mode
** indexes a list built at startup: 640x480, 1024x768, the desktop size and
** every display mode at least 480 high, sorted, at most 30, named
** "W x H - a:b". The chosen windowed size is saved as vid_size "WxH";
** gl_mode is no longer archived and reads "N (WxH)". Fullscreen with
** vid_nativefs (default 1) uses the desktop size.
*/
#define KP_MAX_MODES	30

typedef struct
{
	char	name[24];
	int		width, height;
} kpmode_t;

static kpmode_t		kp_modes[KP_MAX_MODES];
static int			kp_nummodes;
const char			*kp_modenames[KP_MAX_MODES + 1];	// the visuals menu list
static cvar_t		*vid_size;
static cvar_t		*vid_nativefs;
static cvar_t		*gl_mode;

static void VID_NameMode (kpmode_t *m, int w, int h)
{
	double	r = (double)w / h, best = 1.0;
	int		d, den = 1;

	for (d = 1; d <= 10; d++)
	{
		double	e = fabs ((int)(r * d + 1e-9) / (double)d - r);

		if (e < best)
		{
			den = d;
			best = e;
			if (e == 0)
				break;
		}
	}
	if (den == 5 && 5.0 * r == 8.0)
		den = 10;	// 16:10, not 8:5
	m->width = w;
	m->height = h;
	Com_sprintf (m->name, 21, "%d x %d - %.0f:%d", w, h, r * den, den);
}

static void VID_AddMode (int w, int h)
{
	int		i;

	if (kp_nummodes == KP_MAX_MODES)
		return;
	for (i = 0; i < kp_nummodes; i++)
	{
		if (kp_modes[i].width == w && kp_modes[i].height == h)
			return;
		if (w < kp_modes[i].width || (w == kp_modes[i].width && h < kp_modes[i].height))
			break;
	}
	memmove (&kp_modes[i + 1], &kp_modes[i], (kp_nummodes - i) * sizeof(kpmode_t));
	VID_NameMode (&kp_modes[i], w, h);
	kp_nummodes++;
	for (i = 0; i < kp_nummodes; i++)
		kp_modenames[i] = kp_modes[i].name;
	kp_modenames[kp_nummodes] = NULL;
}

// index of w x h, added to the list if missing (a full list reuses the last slot)
static int VID_FindMode (int w, int h)
{
	int		i;

	for (i = 0; i < kp_nummodes; i++)
		if (kp_modes[i].width == w && kp_modes[i].height == h)
			return i;
	if (kp_nummodes == KP_MAX_MODES)
	{
		VID_NameMode (&kp_modes[KP_MAX_MODES - 1], w, h);
		return KP_MAX_MODES - 1;
	}
	VID_AddMode (w, h);
	for (i = 0; i < kp_nummodes; i++)
		if (kp_modes[i].width == w && kp_modes[i].height == h)
			return i;
	return 0;
}

static qboolean VID_Is3dfx (void)
{
	return !Q_stricmp (Cvar_Get ("gl_driver", "opengl32", 0)->string, "3dfxgl");
}

static void VID_InitModes (void)
{
	DEVMODE	dm;
	int		i, w = 0, h = 0;
	char	*x;

	kp_desktop_w = GetSystemMetrics (SM_CXSCREEN);
	kp_desktop_h = GetSystemMetrics (SM_CYSCREEN);
	VID_AddMode (640, 480);
	VID_AddMode (1024, 768);
	VID_AddMode (kp_desktop_w, kp_desktop_h);
	memset (&dm, 0, sizeof(dm));
	dm.dmSize = sizeof(dm);
	for (i = 0; EnumDisplaySettings (NULL, i, &dm); i++)
		if (dm.dmPelsHeight >= 480)
			VID_AddMode (dm.dmPelsWidth, dm.dmPelsHeight);

	vid_size = Cvar_Get ("vid_size", "", CVAR_ARCHIVE);
	vid_nativefs = Cvar_Get ("vid_nativefs", "1", CVAR_ARCHIVE);
	gl_mode = Cvar_Get ("gl_mode", "3", 0);	// PATCH (0x0044AA90): not archived
	gl_mode->flags &= ~CVAR_ARCHIVE;

	// KP-PORT: the port's own r_customwidth/r_customheight become vid_size
	if (!vid_size->string[0] && (int)r_customwidth->value > 320 && (int)r_customheight->value > 200)
	{
		Cvar_Set ("vid_size", va("%dx%d", (int)r_customwidth->value, (int)r_customheight->value));
		Cvar_Set ("r_customwidth", "0");
		Cvar_Set ("r_customheight", "0");
	}

	if (!vid_size->string[0])
	{
		// PATCH (installer P:sub_11016FF7): first run with the patch
		Cvar_Set ("gl_shadows", "1");
		Cvar_Set ("gl_swapinterval", "0");
		Cvar_SetValue ("s_mixahead", 0.12f);
		Cvar_SetValue ("s_volume", 0.7f);
	}
	else if ((x = strchr (vid_size->string, 'x')) != NULL)
	{
		w = atoi (vid_size->string);
		h = atoi (x + 1);
	}
	if (w && h)
		i = VID_FindMode (w, h);
	else
		i = VID_FindMode (1024, 768);
	Cvar_SetValue ("gl_mode", i);
	vid_size->modified = false;
}

qboolean VID_GetModeInfo( int *width, int *height, int mode )
{
	if ( mode < 0 || mode >= kp_nummodes )
		return false;

	if ( vid_fullscreen->value && vid_nativefs->value && !VID_Is3dfx () )
	{
		*width = kp_desktop_w;
		*height = kp_desktop_h;
	}
	else
	{
		*width  = kp_modes[mode].width;
		*height = kp_modes[mode].height;
	}

	// the saved setting is the windowed size (the patch writes it from the
	// mode list in Cvar_WriteVariables)
	Cvar_Set ("vid_size", va("%dx%d", kp_modes[mode].width, kp_modes[mode].height));
	vid_size->modified = false;
	Cvar_Set ("gl_mode", va("%d (%dx%d)", mode, *width, *height));
	gl_mode->modified = false;

	return true;
}

/*
** VID_CheckWindowChanges
**
** PATCH (community patch v1.21p12, VID_CheckChanges 0x0044A731 ->
** P:sub_1100AB8F): "applying any changes in the visuals menu results in a
** graphics reinitialisation" fixed, resizable window. Window size,
** windowed/desktop-fullscreen and the resizable style change in place;
** only an exclusive fullscreen mode (vid_nativefs 0), 3Dfx or a new pixel
** format (gl_multisample) restart the renderer.
*/
static void VID_CheckWindowChanges (void)
{
	int			w, h;
	char		*x;
	cvar_t		*ms = Cvar_Get ("gl_multisample", "1", CVAR_ARCHIVE);
	qboolean	is3dfx = VID_Is3dfx ();

	if (!reflib_active)
		return;

	if (!is3dfx && !vid_ref->modified && ms->modified)
		vid_ref->modified = true;	// needs a new pixel format

	kp_moving_cleared = false;
	if (kp_sizing)
	{
		if (cl_hwnd)
			SetWindowText (cl_hwnd, "Kingpin Recomp");	// the port's window title
		kp_sizing = false;
	}

	if (kp_wm_size)
	{
		if (!vid_fullscreen->value)
			Cvar_Set ("vid_size", va("%dx%d", LOWORD(kp_wm_size), HIWORD(kp_wm_size)));
		kp_wm_size = 0;
	}

	if (vid_size->modified)
	{
		w = atoi (vid_size->string);
		x = strchr (vid_size->string, 'x');
		h = x ? atoi (x + 1) : 0;
		if (w >= 640 && h >= 480)
		{
			if (w != viddef.width || h != viddef.height)
			{
				if (vid_fullscreen->value && vid_nativefs->value)
					Cvar_Set ("vid_nativefs", "0");
				Cvar_SetValue ("gl_mode", VID_FindMode (w, h));
			}
		}
		else
		{
			Com_Printf ("vid_size must be at least 640x480\n");
			Cvar_Set ("vid_size", va("%dx%d", viddef.width, viddef.height));
		}
		vid_size->modified = false;
	}

	if (is3dfx)
		vid_nativefs->modified = false;

	if (vid_ref->modified)
		return;
	if (!gl_mode->modified && !vid_fullscreen->modified && !vid_nativefs->modified)
		return;

	{
		int			mode = (int)gl_mode->value;
		qboolean	restyle = false;
		RECT		r;
		int			px = 0, py = 0;

		if (!VID_GetModeInfo (&w, &h, mode))
		{
			Com_Printf ("Invalid mode\n");
			Cvar_Set ("gl_mode", va("%d (%dx%d)", VID_FindMode (viddef.width, viddef.height),
				viddef.width, viddef.height));
			gl_mode->modified = false;
			return;
		}

		if (w == viddef.width && h == viddef.height
			&& !vid_fullscreen->modified && !vid_nativefs->modified)
			return;

		if (!cl_hwnd || is3dfx || (vid_fullscreen->value && !vid_nativefs->value))
		{
			vid_ref->modified = true;	// a real display mode change
			return;
		}

		// leave an exclusive fullscreen mode
		{
			DEVMODE	cur, reg;

			memset (&cur, 0, sizeof(cur));
			memset (&reg, 0, sizeof(reg));
			cur.dmSize = reg.dmSize = sizeof(DEVMODE);
			if (EnumDisplaySettings (NULL, ENUM_CURRENT_SETTINGS, &cur)
				&& EnumDisplaySettings (NULL, ENUM_REGISTRY_SETTINGS, &reg)
				&& (cur.dmPelsWidth != reg.dmPelsWidth || cur.dmPelsHeight != reg.dmPelsHeight))
				ChangeDisplaySettings (NULL, 0);
		}

		if (vid_fullscreen->modified || vid_nativefs->modified)
		{
			LONG	style;

			if (!vid_fullscreen->value)
			{
				style = WS_VISIBLE|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX
					| (vid_nativefs->value ? WS_THICKFRAME : WS_BORDER);
				px = (int)vid_xpos->value;
				py = (int)vid_ypos->value;
			}
			else
			{
				style = WS_POPUP|WS_VISIBLE;
				px = py = 0;
			}
			SetWindowLong (cl_hwnd, GWL_STYLE, style);
			vid_fullscreen->modified = false;
			vid_nativefs->modified = false;
			restyle = true;
		}

		r.left = 0;
		r.top = 0;
		r.right = w;
		r.bottom = h;
		KP_AdjustWindowRect (&r, GetWindowLong (cl_hwnd, GWL_STYLE), restyle ? NULL : cl_hwnd, px, py);
		SetWindowPos (cl_hwnd, vid_fullscreen->value ? HWND_TOPMOST : HWND_NOTOPMOST,
			px, py, r.right - r.left, r.bottom - r.top,
			(restyle ? SWP_FRAMECHANGED : SWP_NOMOVE) | SWP_NOOWNERZORDER);
		kp_wm_size = 0;		// our own resize

		GetClientRect (cl_hwnd, &r);
		VID_NewWindow (r.right, r.bottom);
		if (re.SetVidSize)
			re.SetVidSize (r.right, r.bottom);
		if (ActiveApp)
			IN_Activate (true);	// new mouse clip rectangle
	}
}

/*
** VID_UpdateWindowPosAndSize
*/
void VID_UpdateWindowPosAndSize( int x, int y )
{
	RECT r;
	int		style;
	int		w, h;

	r.left   = 0;
	r.top    = 0;
	r.right  = viddef.width;
	r.bottom = viddef.height;

	style = GetWindowLong( cl_hwnd, GWL_STYLE );
	KP_AdjustWindowRect( &r, style, NULL, (int)vid_xpos->value, (int)vid_ypos->value );

	w = r.right - r.left;
	h = r.bottom - r.top;

	MoveWindow( cl_hwnd, vid_xpos->value, vid_ypos->value, w, h, TRUE );
}

/*
** VID_NewWindow
*/
void VID_NewWindow ( int width, int height)
{
	viddef.width  = width;
	viddef.height = height;

	cl.force_refdef = true;		// can't use a paused refdef
}

void VID_FreeReflib (void)
{
	if ( !FreeLibrary( reflib_library ) )
		Com_Error( ERR_FATAL, "Reflib FreeLibrary failed" );
	memset (&re, 0, sizeof(re));
	reflib_library = NULL;
	reflib_active  = false;
}

/*
==============
VID_LoadRefresh
==============
*/
qboolean VID_LoadRefresh( char *name )
{
	refimport_t	ri;
	GetRefAPI_t	GetRefAPI;
	
	if ( reflib_active )
	{
		re.Shutdown();
		VID_FreeReflib ();
	}

	Com_Printf( "------- Loading %s -------\n", name );

	if ( ( reflib_library = LoadLibrary( name ) ) == 0 )
	{
		Com_Printf( "LoadLibrary(\"%s\") failed\n", name );

		return false;
	}

	ri.Cmd_AddCommand = Cmd_AddCommand;
	ri.Cmd_RemoveCommand = Cmd_RemoveCommand;
	ri.Cmd_Argc = Cmd_Argc;
	ri.Cmd_Argv = Cmd_Argv;
	ri.Cmd_ExecuteText = Cbuf_ExecuteText;
	ri.Con_Printf = VID_Printf;
	ri.Sys_Error = VID_Error;
	ri.FS_LoadFile = FS_LoadFile;
	ri.FS_FreeFile = FS_FreeFile;
	ri.FS_Gamedir = FS_Gamedir;
	ri.Cvar_Get = Cvar_Get;
	ri.Cvar_Set = Cvar_Set;
	ri.Cvar_SetValue = Cvar_SetValue;
	ri.Vid_GetModeInfo = VID_GetModeInfo;
	ri.Vid_MenuInit = VID_MenuInit;
	ri.Vid_NewWindow = VID_NewWindow;
	ri.Com_ServerState = Com_ServerState;	// retail refimport slot 16

	if ( ( GetRefAPI = (void *) GetProcAddress( reflib_library, "GetRefAPI" ) ) == 0 )
		Com_Error( ERR_FATAL, "GetProcAddress failed on %s", name );

	re = GetRefAPI( ri );

	if (re.api_version != API_VERSION)
	{
		VID_FreeReflib ();
		Com_Error (ERR_FATAL, "%s has incompatible api_version", name);
	}

	if ( re.Init( global_hInstance, MainWndProc ) == -1 )
	{
		re.Shutdown();
		VID_FreeReflib ();
		return false;
	}

	Com_Printf( "------------------------------------\n");
	reflib_active = true;

//======
//PGM
	vidref_val = VIDREF_OTHER;
	if(vid_ref)
	{
		if(!strcmp (vid_ref->string, "gl"))
			vidref_val = VIDREF_GL;
		else if(!strcmp(vid_ref->string, "soft"))
			vidref_val = VIDREF_SOFT;
	}
//PGM
//======

	return true;
}

/*
============
VID_CheckChanges

This function gets called once just before drawing each frame, and it's sole purpose in life
is to check to see if any of the video mode parameters have changed, and if they have to 
update the rendering DLL and/or video mode to match.
============
*/
void VID_CheckChanges (void)
{
	char name[100];

	if ( win_noalttab->modified )
	{
		if ( !win_noalttab->value )		// KP-PORT: retail VID_CheckChanges, win_allowalttab 0 blocks
		{
			WIN_DisableAltTab();
		}
		else
		{
			WIN_EnableAltTab();
		}
		win_noalttab->modified = false;
	}

	// PATCH (community patch v1.21p12): win_priority applies at once
	if ( win_priority->modified && ActiveApp )
		WIN_ApplyPriority ();

	VID_CheckWindowChanges ();	// PATCH (community patch v1.21p12)

	if ( vid_ref->modified )
	{
		cl.force_refdef = true;		// can't use a paused refdef
		// PATCH (community patch v1.21p12, 0x0044A748): only the DMA buffer
		// is cleared, sounds keep playing
		S_ClearBuffer();
	}
	// KP-PORT: retail VID_CheckChanges 0x44A6F0. Kingpin
	// has only the GL renderer: vid_ref is forced to "gl", and when the
	// renderer fails to start retail drops to gl_mode 0 and retries with
	// gl_driver "3dfxgl", then "opengl32", and only then gives up with its
	// "Hardware Device not found" error. Q2's fallback to vid_ref "soft"
	// (there is no ref_soft.dll) always ended in a fatal error.
	{
		qboolean	tried_3dfx = false, tried_opengl = false;

		while (vid_ref->modified)
		{
			/*
			** refresh has changed
			*/
			vid_ref->modified = false;
			vid_fullscreen->modified = true;
			cl.refresh_prepped = false;
			cls.disable_screen = true;
			// KP-PORT (Yamagi): explosions, beams and the like hold model
			// pointers into the refresh that is about to be unloaded
			CL_ClearTEnts ();

			Cvar_Set ("vid_ref", "gl");
			vid_ref->modified = false;
			Com_sprintf( name, sizeof(name), "ref_%s.dll", vid_ref->string );
			if ( VID_LoadRefresh( name ) )
			{
				// KP-PORT: retail first-run gamma (see VID_Init)
				if (vid_gamma->value < 0)
				{
					if (!strcmp (Cvar_Get ("gl_driver", "opengl32", 0)->string, "3dfxgl"))
						Cvar_Set ("vid_gamma", "1.2");
					else
						Cvar_Set ("vid_gamma", "0.6");
					VID_LoadRefresh (name);
				}
			}
			else
			{
				if (tried_3dfx && tried_opengl)
					Com_Error (ERR_FATAL, "Hardware Device not found.\n\n"
						"An OpenGL supported video card is required\nto run Kingpin.\n\n"
						"Please make sure you have an OpenGL\nsupported card installed, and the latest\n"
						"drivers from the manufacturer.\n");
				Cvar_Set ("gl_mode", "0");
				if (!tried_3dfx)
				{
					Cvar_Set ("gl_driver", "3dfxgl");
					tried_3dfx = true;
				}
				else
				{
					Cvar_Set ("gl_driver", "opengl32");
					tried_opengl = true;
				}
				vid_ref->modified = true;

				/*
				** drop the console if we fail to load a refresh
				*/
				if ( cls.key_dest != key_console )
				{
					Con_ToggleConsole_f();
				}
			}
			cls.disable_screen = false;
		}
	}

	/*
	** update our window position
	*/
	if ( vid_xpos->modified || vid_ypos->modified )
	{
		if (!vid_fullscreen->value)
			VID_UpdateWindowPosAndSize( vid_xpos->value, vid_ypos->value );

		vid_xpos->modified = false;
		vid_ypos->modified = false;
	}
}

/*
============
VID_Init
============
*/
void VID_Init (void)
{
	/* Create the video variables so we know how to start the graphics drivers */
	// KP-PORT (software renderer selection removed/guarded):
	// Kingpin never shipped a working software renderer - retail's own
	// Kingpin\ install has ref_gl.dll and 3dfxgl.dll only, no ref_soft.dll
	// equivalent, and this port's ref_soft.vcxproj (a stock Q2 3.21 leftover)
	// isn't even referenced by quake2.sln, so it's never built. Default to
	// "gl", not stock Quake II's "soft" (retail's own VID_MenuInit decompile still carries the
	// vestigial Q2 software-driver branch, but nothing in this tree can ever
	// back a "soft" selection with a real renderer DLL).
	vid_ref = Cvar_Get ("vid_ref", "gl", CVAR_ARCHIVE);
	if ( !strcmp( vid_ref->string, "soft" ) )
	{
		// A pre-existing config.cfg (archived from before this fix, or a
		// stray "vid_ref soft" console command) would otherwise reach
		// VID_CheckChanges's failed-refresh-load fallback below, which is
		// Com_Error(ERR_FATAL, ...) specifically when vid_ref is ALREADY
		// "soft" (no second fallback to try) - i.e. an unrecoverable crash
		// on the very next frame. Silently correct it here instead.
		Cvar_Set( "vid_ref", "gl" );
	}
	vid_xpos = Cvar_Get ("vid_xpos", "3", CVAR_ARCHIVE);
	vid_ypos = Cvar_Get ("vid_ypos", "22", CVAR_ARCHIVE);
	vid_fullscreen = Cvar_Get ("vid_fullscreen", "0", CVAR_ARCHIVE);
	r_customwidth = Cvar_Get ("r_customwidth", "0", CVAR_ARCHIVE);	// KP/QOL
	r_customheight = Cvar_Get ("r_customheight", "0", CVAR_ARCHIVE);	// KP/QOL
	// KP-PORT: retail VID_Init 0x44A960 registers vid_gamma as "-1", a
	// first-run marker that VID_CheckChanges turns into 0.6 (1.2 on 3dfx)
	// once the renderer is up. A config that already has vid_gamma keeps it.
	vid_gamma = Cvar_Get( "vid_gamma", "-1", CVAR_ARCHIVE );
	// KP-PORT: retail VID_Init 0x44A960 registers "win_allowalttab" (default 0 =
	// alt-tab blocked while the game is active) -- the cvar the Options menu writes.
	// The port read Q2's "win_noalttab", so the menu toggle did nothing.
	// PATCH (community patch v1.21p12, 0x0044A9CC): default "1" (alt-tab allowed)
	win_noalttab = Cvar_Get( "win_allowalttab", "1", CVAR_ARCHIVE );
	win_priority = Cvar_Get( "win_priority", "1", 0 );	// PATCH (community patch v1.21p12)
	VID_InitModes ();	// PATCH (community patch v1.21p12)

	/* Add some console commands that we want to handle */
	Cmd_AddCommand ("vid_restart", VID_Restart_f);
	Cmd_AddCommand ("vid_front", VID_Front_f);

	/*
	** this is a gross hack but necessary to clamp the mode for 3Dfx
	*/
#if 0
	{
		cvar_t *gl_driver = Cvar_Get( "gl_driver", "opengl32", 0 );
		cvar_t *gl_mode = Cvar_Get( "gl_mode", "3", 0 );

		if ( Q_stricmp( gl_driver->string, "3dfxgl" ) == 0 )
		{
			Cvar_SetValue( "gl_mode", 3 );
			viddef.width  = 640;
			viddef.height = 480;
		}
	}
#endif

	/* Disable the 3Dfx splash screen */
	Q_putenv("FX_GLIDE_NO_SPLASH=0");
		
	/* Start the graphics mode and load refresh DLL */
	VID_CheckChanges();
}

/*
============
VID_Shutdown
============
*/
void VID_Shutdown (void)
{
	if ( reflib_active )
	{
		re.Shutdown ();
		VID_FreeReflib ();
	}
}


