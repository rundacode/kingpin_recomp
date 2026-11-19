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
// winquake.h: Win32-specific Quake header file

#pragma warning( disable : 4229 )  // mgraph gets this

#include <windows.h>

#include <dsound.h>

#define	WINDOW_STYLE	(WS_OVERLAPPED|WS_BORDER|WS_CAPTION|WS_VISIBLE)

extern	HINSTANCE	global_hInstance;

extern LPDIRECTSOUND pDS;
extern LPDIRECTSOUNDBUFFER pDSBuf;

extern DWORD gSndBufSize;

extern HWND			cl_hwnd;
extern qboolean		ActiveApp, Minimized;

void IN_Activate (qboolean active);
void IN_MouseEvent (int mstate);

extern int		window_center_x, window_center_y;
extern RECT		window_rect;

/*
KP-PORT: Windows display scaling. The process is per-monitor DPI
aware (sys_win.c KP_SetDpiAware), so sizes are real pixels, but the window
frame is as thick as the monitor's scale makes it. This is AdjustWindowRect
with the DPI of the window (hwnd), or else of the monitor at (x,y). It falls
back to the plain call on Windows versions without the per-DPI functions.
*/
static __inline void KP_AdjustWindowRect (RECT *r, LONG style, HWND hwnd, int x, int y)
{
	typedef BOOL (WINAPI *AdjustForDpi_t)(LPRECT, DWORD, BOOL, DWORD, UINT);
	typedef UINT (WINAPI *DpiForWindow_t)(HWND);
	typedef HRESULT (WINAPI *DpiForMonitor_t)(HMONITOR, int, UINT *, UINT *);
	HMODULE			user32 = GetModuleHandleA ("user32.dll");
	AdjustForDpi_t	pAdjust = (AdjustForDpi_t)GetProcAddress (user32, "AdjustWindowRectExForDpi");
	UINT			dpi = 0, dpiy;

	if (pAdjust)
	{
		if (hwnd)
		{
			DpiForWindow_t pForWindow = (DpiForWindow_t)GetProcAddress (user32, "GetDpiForWindow");
			if (pForWindow)
				dpi = pForWindow (hwnd);
		}
		else
		{
			HMODULE			shcore = GetModuleHandleA ("shcore.dll") ? GetModuleHandleA ("shcore.dll") : LoadLibraryA ("shcore.dll");
			DpiForMonitor_t	pForMonitor = shcore ? (DpiForMonitor_t)GetProcAddress (shcore, "GetDpiForMonitor") : NULL;
			POINT			pt;

			pt.x = x;
			pt.y = y;
			if (!pForMonitor || pForMonitor (MonitorFromPoint (pt, MONITOR_DEFAULTTOPRIMARY), 0 /* MDT_EFFECTIVE_DPI */, &dpi, &dpiy) != S_OK)
				dpi = 0;
		}
		if (dpi && pAdjust (r, (DWORD)style, FALSE, 0, dpi))
			return;
	}
	AdjustWindowRect (r, style, FALSE);
}
