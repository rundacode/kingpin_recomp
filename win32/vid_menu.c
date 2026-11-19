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
#include "../client/client.h"
#include "../client/qmenu.h"

#define REF_SOFT	0
#define REF_OPENGL	1
#define REF_3DFX	2
#define REF_POWERVR	3
#define REF_VERITE	4

extern cvar_t *vid_ref;
extern cvar_t *vid_fullscreen;
extern cvar_t *vid_gamma;
extern cvar_t *scr_viewsize;

static cvar_t *gl_mode;
static cvar_t *gl_driver;
static cvar_t *gl_picmip;
static cvar_t *gl_ext_palettedtexture;
static cvar_t *gl_finish;
// KP-PORT (menu submenus + splash screen): real
// retail OpenGL-only Video menu items (VID_MenuInit, 0x44AA40) this port
// was missing entirely -- "shadows"/"fog"/"pain skins". All 3 cvars
// already exist (ref_gl/gl_rmain.c registers all three with genuine
// Kingpin defaults), just never had Video-menu UI exposing them.
static cvar_t *gl_shadows;
static cvar_t *gl_fog;
static cvar_t *r_painskins;
static cvar_t *sw_mode;
static cvar_t *sw_stipplealpha;

extern void M_ForceMenuOff( void );
extern void M_PopMenu( void );

/*
====================================================================

MENU INTERACTION

====================================================================
*/
#define SOFTWARE_MENU 0
#define OPENGL_MENU   1

static menuframework_s  s_software_menu;
static menuframework_s	s_opengl_menu;
static menuframework_s *s_current_menu;
static int				s_current_menu_index;

static menulist_s		s_mode_list[2];
static menulist_s		s_ref_list[2];
static menuslider_s		s_tq_slider;
static menuslider_s		s_screensize_slider[2];
static menuslider_s		s_brightness_slider[2];
static menulist_s  		s_fs_box[2];
static menulist_s  		s_stipple_box;
static menulist_s  		s_paletted_texture_box;
static menulist_s  		s_finish_box;
static menuaction_s		s_cancel_action[2];
static menuaction_s		s_defaults_action[2];
// KP-PORT (menu submenus + splash screen): real
// retail items, OpenGL menu only (see cvar decls above).
static menulist_s			s_shadows_box;
static menulist_s			s_fog_box;
static menulist_s			s_painskins_box;

// PATCH (community patch v1.21p12, P:sub_11013DF5): the visuals menu items
static menulist_s		s_nativefs_box, s_adjustfov_box, s_vsync_box, s_showfps_box;
static menuslider_s		s_hudsize_slider;
static menulist_s		s_aniso_box, s_msaa_box, s_dirlight_box, s_dynamic_box, s_flares_box;
static menuslider_s		s_fireworks_slider, s_bloodtime_slider, s_brightteam_slider;
static menulist_s		s_dewobble_box, s_hires_box;

// port addition (not in the patch): field of view, 90..120 in steps of 5;
// a value set in the console that is not on the list shows as "custom"
// and is left alone
static menulist_s		s_fov_box;
static const char		*kp_fov_names[] = { "90", "95", "100", "105", "110", "115", "120", 0, 0 };
static char				kp_fov_custom[24];
#define KP_FOV_STEPS	7
static void DriverCallback( void *unused )
{
	s_ref_list[!s_current_menu_index].curvalue = s_ref_list[s_current_menu_index].curvalue;

	if ( s_ref_list[s_current_menu_index].curvalue == 0 )
	{
		s_current_menu = &s_software_menu;
		s_current_menu_index = 0;
	}
	else
	{
		s_current_menu = &s_opengl_menu;
		s_current_menu_index = 1;
	}

}

static void ScreenSizeCallback( void *s )
{
	menuslider_s *slider = ( menuslider_s * ) s;

	Cvar_SetValue( "viewsize", slider->curvalue * 10 );
}

static void BrightnessCallback( void *s )
{
	menuslider_s *slider = ( menuslider_s * ) s;

	if ( s_current_menu_index == SOFTWARE_MENU )
		s_brightness_slider[1].curvalue = s_brightness_slider[0].curvalue;
	else
		s_brightness_slider[0].curvalue = s_brightness_slider[1].curvalue;

	if ( Q_stricmp( vid_ref->string, "soft" ) == 0 )
	{
		float gamma = ( 0.8 - ( slider->curvalue/10.0 - 0.5 ) ) + 0.5;

		Cvar_SetValue( "vid_gamma", gamma );
	}
}

static void ResetDefaults( void *unused )
{
	extern float M_Scale (void);

	SCR_BeginVirtual (M_Scale ());	// PATCH: laid out in the menu screen
	VID_MenuInit();
	SCR_EndVirtual ();
}

static void ApplyChanges( void *unused )
{
	float gamma;

	/*
	** make values consistent
	*/
	s_fs_box[!s_current_menu_index].curvalue = s_fs_box[s_current_menu_index].curvalue;
	s_brightness_slider[!s_current_menu_index].curvalue = s_brightness_slider[s_current_menu_index].curvalue;
	s_ref_list[!s_current_menu_index].curvalue = s_ref_list[s_current_menu_index].curvalue;

	/*
	** invert sense so greater = brighter, and scale to a range of 0.5 to 1.3
	*/
	gamma = ( 0.8 - ( s_brightness_slider[s_current_menu_index].curvalue/10.0 - 0.5 ) ) + 0.5;

	// KP-PORT: this
	// round-trip (curvalue was itself derived from vid_gamma->value at
	// VID_MenuInit time) is algebraically a no-op when the brightness slider
	// was never touched, but /10.0 introduces float rounding noise (e.g.
	// vid_gamma "1" -> curvalue 8 -> recomputed 0.999999, not 1.0). Cvar_Set2
	// does a raw strcmp against the archived string, so "0.999999" != "1"
	// reads as a real change, which unconditionally forces vid_ref->modified
	// (see the vid_gamma->modified check a few lines down) -- live-confirmed
	// via kp_engine.log: simply opening then Escaping this menu with NOTHING
	// changed triggered a full, unnecessary "Loading ref_gl.dll" renderer
	// reload (unload/reload the DLL, recreate the GL context, reload every
	// image) every single time. Round to 0.01 -- finer than the slider's own
	// 0.1 step granularity -- to absorb the noise without affecting any real
	// user-driven brightness change.
	gamma = (float)( (int)( gamma * 100.0f + ( gamma >= 0 ? 0.5f : -0.5f ) ) ) / 100.0f;

	Cvar_SetValue( "vid_gamma", gamma );
	// KP-PORT: retail AcceptChanges 0x44B340 -- texture
	// quality is gl_maxtexsize 128 / 256 (the slider has two steps); gl_picmip
	// is not on the retail menu
	// PATCH (community patch v1.21p12, 0x0044B3E6): skipped -- gl_maxtexsize
	// stays at 4096 ("improved support for any image size")
	// Cvar_SetValue( "gl_maxtexsize", (float)( 256 >> ( 1 - (int)s_tq_slider.curvalue ) ) );
	Cvar_SetValue( "vid_fullscreen", s_fs_box[s_current_menu_index].curvalue );
	// PATCH (community patch v1.21p12, 0x0044B41B): no 8-bit textures / sync
	// every frame items any more
	// KP-PORT (menu submenus + splash screen): real
	// retail items -- write the 3 new widgets back to their cvars, same
	// pattern as every other widget in this function.
	Cvar_SetValue( "gl_shadows", s_shadows_box.curvalue );
	Cvar_SetValue( "gl_fog", s_fog_box.curvalue );
	Cvar_SetValue( "r_painskins", s_painskins_box.curvalue );
	Cvar_SetValue( "sw_mode", s_mode_list[SOFTWARE_MENU].curvalue );
	Cvar_SetValue( "gl_mode", s_mode_list[OPENGL_MENU].curvalue );

	// PATCH (community patch v1.21p12, P:sub_11014478): the visuals cvars
	if ( s_current_menu_index == OPENGL_MENU )
	{
		static const float	swap[] = { 0, 1, -1 };
		float	v;

		Cvar_SetValue( "viewsize", s_screensize_slider[OPENGL_MENU].curvalue * 10 );
		Cvar_SetValue( "hudsize", s_hudsize_slider.curvalue );
		v = (float)( 1 << s_aniso_box.curvalue );
		if ( Cvar_VariableValue( "gl_anisotropy" ) != v )
			Cvar_SetValue( "gl_anisotropy", v );
		v = s_dynamic_box.curvalue ? 3 - s_dynamic_box.curvalue : 0;
		if ( Cvar_VariableValue( "gl_dynamic" ) != v )
			Cvar_SetValue( "gl_dynamic", v );
		v = (float)( 1 << s_msaa_box.curvalue );
		if ( Cvar_VariableValue( "gl_multisample" ) != v )
			Cvar_SetValue( "gl_multisample", v );
		v = swap[s_vsync_box.curvalue];
		if ( Cvar_VariableValue( "gl_swapinterval" ) != v )
			Cvar_SetValue( "gl_swapinterval", v );
		Cvar_SetValue( "r_directional_lighting", s_dirlight_box.curvalue );
		Cvar_SetValue( "r_brightteam", s_brightteam_slider.curvalue );
		// (the patch reloads models / images in place; the port restarts
		// the renderer)
		if ( Cvar_VariableValue( "r_dewobble" ) != s_dewobble_box.curvalue )
		{
			Cvar_SetValue( "r_dewobble", s_dewobble_box.curvalue );
			vid_ref->modified = true;
		}
		if ( Cvar_VariableValue( "r_hires" ) != s_hires_box.curvalue )
		{
			Cvar_SetValue( "r_hires", s_hires_box.curvalue );
			vid_ref->modified = true;
		}
		Cvar_SetValue( "vid_nativefs", s_nativefs_box.curvalue );
		Cvar_SetValue( "showfps", s_showfps_box.curvalue );
		Cvar_SetValue( "cl_adjustfov", s_adjustfov_box.curvalue );
		if ( s_fov_box.curvalue < KP_FOV_STEPS && Cvar_VariableValue( "fov" ) != 90 + 5 * s_fov_box.curvalue )
			Cvar_SetValue( "fov", (float)( 90 + 5 * s_fov_box.curvalue ) );
		Cvar_SetValue( "cl_fireworks", s_fireworks_slider.curvalue );
		Cvar_SetValue( "cl_bloodtime", s_bloodtime_slider.curvalue );
		Cvar_SetValue( "r_lightflares", s_flares_box.curvalue );
	}

	switch ( s_ref_list[s_current_menu_index].curvalue )
	{
	case REF_SOFT:
		/* KP-PORT (software renderer selection
		   removed/guarded): Kingpin never shipped a working software
		   renderer (no ref_soft.dll ships with retail, and this port's
		   ref_soft.vcxproj isn't referenced by quake2.sln so it's never
		   built either) - setting vid_ref to "soft" here would crash on
		   the very next frame (VID_CheckChanges' failed-refresh-load
		   fallback hits Com_Error(ERR_FATAL,...) when vid_ref is already
		   "soft"). Fall through and treat this stock Quake II menu choice
		   as a no-op that silently stays on GL instead of deleting the
		   whole driver-selection widget. */
	case REF_OPENGL:
		Cvar_Set( "vid_ref", "gl" );
		Cvar_Set( "gl_driver", "opengl32" );
		break;
	case REF_3DFX:
		Cvar_Set( "vid_ref", "gl" );
		Cvar_Set( "gl_driver", "3dfxgl" );
		break;
	case REF_POWERVR:
		Cvar_Set( "vid_ref", "gl" );
		Cvar_Set( "gl_driver", "pvrgl" );
		break;
	case REF_VERITE:
		Cvar_Set( "vid_ref", "gl" );
		Cvar_Set( "gl_driver", "veritegl" );
		break;
	}

	/*
	** update appropriate stuff if we're running OpenGL and gamma
	** has been modified
	*/
	if ( Q_stricmp( vid_ref->string, "gl" ) == 0 )
	{
		if ( vid_gamma->modified )
		{
			vid_ref->modified = true;
			if ( Q_stricmp( gl_driver->string, "3dfxgl" ) == 0 )
			{
				char envbuffer[1024];
				float g;

				vid_ref->modified = true;

				g = 2.00 * ( 0.8 - ( vid_gamma->value - 0.5 ) ) + 1.0F;
				Com_sprintf( envbuffer, sizeof(envbuffer), "SSTV2_GAMMA=%f", g );
				Q_putenv( envbuffer );
				Com_sprintf( envbuffer, sizeof(envbuffer), "SST_GAMMA=%f", g );
				Q_putenv( envbuffer );

				vid_gamma->modified = false;
			}
		}

		if ( gl_driver->modified )
			vid_ref->modified = true;
	}

	// PATCH (P:sub_11014478): back to the game when connected, else to the
	// main menu
	if ( cls.state >= ca_connected )
		M_ForceMenuOff();
	else
		M_PopMenu();
}

// KP-PORT (menu submenus + splash screen): retail's
// real 2nd bottom action is named "Accept changes" (decompile:
// dword_482524 = "Accept changes", callback dword_482550 -- a distinct
// AcceptChanges target, not a discard-and-pop "cancel"), consistent with
// this same menu's Escape-key handler already calling ApplyChanges below --
// this port's old "cancel"/CancelChanges (silently discarding without
// applying) didn't match retail and was a real, if minor, behavioral gap.
/*
** VID_MenuInit
*/
void VID_MenuInit( void )
{
	static const char *resolutions[] = 
	{
		// KP-PORT (RC1): retail's list (kingpin.exe 0x45A7A8..), matching
		// the 7-entry vid_modes table in vid_dll.c
		"[640 480  ]",
		"[800 600  ]",
		"[960 720  ]",
		"[1024 768 ]",
		"[1152 864 ]",
		"[1280 960 ]",
		"[1600 1200]",
		0
	};
	static const char *refs[] =
	{
		"[software      ]",
		"[default OpenGL]",
		"[3Dfx OpenGL   ]",
		"[PowerVR OpenGL]",
//		"[Rendition OpenGL]",
		0
	};
	static const char *yesno_names[] =
	{
		"no",
		"yes",
		0
	};
	// KP-PORT (menu submenus + splash screen): see
	// the shadows/pain-skins widget setup below for sourcing.
	static const char *shadow_names[] =
	{
		"no",
		"yes",
		"auto",
		0
	};
	static const char *painskin_names[] =
	{
		"off",
		"p2 only",
		"full",
		0
	};
	int i;

	if ( !gl_driver )
	{
		gl_driver = Cvar_Get( "gl_driver", "opengl32", 0 );
		// KP-PORT: the
		// TRUE root cause of the "Esc from Visuals may crash" report. Cvar_Get
		// unconditionally sets a brand-new cvar's ->modified to true on
		// creation (qcommon/cvar.c) -- and unlike vid_gamma (cleared every
		// frame by ref_gl/gl_rmain.c's own R_SetPalette-adjacent check, grep-
		// confirmed), NOTHING anywhere in this tree (checked win32/, ref_gl/,
		// and the irix/linux reference platforms too) ever clears
		// gl_driver->modified back to false. ApplyChanges below unconditionally
		// forces vid_ref->modified=true whenever gl_driver->modified is true,
		// which VID_CheckChanges (win32/vid_dll.c) turns into a full renderer
		// unload/reload (recreate the GL context, reload every image) -- so
		// simply opening this menu once and pressing Enter or Escape,
		// EVERY SINGLE TIME, forced that full reload even with zero user
		// changes. Live-confirmed via kp_engine.log + temporary debug
		// instrumentation: Cvar_Set2 never took its "value actually changed"
		// path for gl_driver, yet vid_ref->modified still went true, isolating
		// this exact stale-since-creation flag as the cause. Clear it here,
		// the same way gl_rmain.c already does for vid_gamma, so only a real
		// driver change (via DriverCallback) marks it modified again.
		gl_driver->modified = false;
	}
	if ( !gl_picmip )
		gl_picmip = Cvar_Get( "gl_picmip", "0", 0 );
	if ( !gl_mode )
		gl_mode = Cvar_Get( "gl_mode", "3", 0 );
	if ( !sw_mode )
		sw_mode = Cvar_Get( "sw_mode", "0", 0 );
	if ( !gl_ext_palettedtexture )
		gl_ext_palettedtexture = Cvar_Get( "gl_ext_palettedtexture", "0", CVAR_ARCHIVE );	// KP-PORT: retail default 0 (matches ref_gl)
	if ( !gl_finish )
		gl_finish = Cvar_Get( "gl_finish", "0", CVAR_ARCHIVE );


	// KP-PORT (menu submenus + splash screen): real
	// retail items (see decls above) -- defensive Cvar_Get, same pattern
	// this function already uses for every other cvar it reads, and safe/
	// idempotent even though ref_gl/gl_rmain.c also registers these (same
	// justification as the Options-menu port).
	if ( !gl_shadows )
		gl_shadows = Cvar_Get( "gl_shadows", "2", CVAR_ARCHIVE );
	if ( !gl_fog )
		gl_fog = Cvar_Get( "gl_fog", "1", CVAR_ARCHIVE );
	if ( !r_painskins )
		r_painskins = Cvar_Get( "r_painskins", "1", CVAR_ARCHIVE );
	s_mode_list[SOFTWARE_MENU].curvalue = sw_mode->value;
	s_mode_list[OPENGL_MENU].curvalue = gl_mode->value;
	// KP-PORT (RC1): the list has 7 entries now; keep an old Q2-numbered gl_mode in range
	if ( s_mode_list[OPENGL_MENU].curvalue < 0 )
		s_mode_list[OPENGL_MENU].curvalue = 0;
	// PATCH (community patch v1.21p12, 0x0044AE3A): the dynamic mode list
	{
		extern const char *kp_modenames[];
		int		n = 0;

		while ( kp_modenames[n] )
			n++;
		if ( s_mode_list[OPENGL_MENU].curvalue > n - 1 )
			s_mode_list[OPENGL_MENU].curvalue = n - 1;
	}
	if ( s_mode_list[SOFTWARE_MENU].curvalue < 0 || s_mode_list[SOFTWARE_MENU].curvalue > 6 )
		s_mode_list[SOFTWARE_MENU].curvalue = 0;

	if ( !scr_viewsize )
		scr_viewsize = Cvar_Get ("viewsize", "100", CVAR_ARCHIVE);

	s_screensize_slider[SOFTWARE_MENU].curvalue = scr_viewsize->value/10;
	s_screensize_slider[OPENGL_MENU].curvalue = scr_viewsize->value/10;

	if ( strcmp( vid_ref->string, "soft" ) == 0 )
	{
		s_current_menu_index = SOFTWARE_MENU;
		s_ref_list[0].curvalue = s_ref_list[1].curvalue = REF_SOFT;
	}
	else if ( strcmp( vid_ref->string, "gl" ) == 0 )
	{
		s_current_menu_index = OPENGL_MENU;
		if ( strcmp( gl_driver->string, "3dfxgl" ) == 0 )
			s_ref_list[s_current_menu_index].curvalue = REF_3DFX;
		else if ( strcmp( gl_driver->string, "pvrgl" ) == 0 )
			s_ref_list[s_current_menu_index].curvalue = REF_POWERVR;
		else if ( strcmp( gl_driver->string, "opengl32" ) == 0 )
			s_ref_list[s_current_menu_index].curvalue = REF_OPENGL;
		else
//			s_ref_list[s_current_menu_index].curvalue = REF_VERITE;
			s_ref_list[s_current_menu_index].curvalue = REF_OPENGL;
	}

	s_software_menu.x = viddef.width * 0.50;
	s_software_menu.nitems = 0;
	s_opengl_menu.x = viddef.width * 0.50;
	s_opengl_menu.nitems = 0;

	for ( i = 0; i < 2; i++ )
	{
		s_ref_list[i].generic.type = MTYPE_SPINCONTROL;
		s_ref_list[i].generic.name = "driver";
		s_ref_list[i].generic.x = 0;
		s_ref_list[i].generic.y = 0;
		s_ref_list[i].generic.callback = DriverCallback;
		s_ref_list[i].itemnames = refs;

		s_mode_list[i].generic.type = MTYPE_SPINCONTROL;
		s_mode_list[i].generic.name = "video mode";
		s_mode_list[i].generic.x = 0;
		s_mode_list[i].generic.y = 10;
		s_mode_list[i].itemnames = resolutions;
		if ( i == OPENGL_MENU )
		{
			extern const char *kp_modenames[];
			s_mode_list[i].itemnames = kp_modenames;	// PATCH (community patch v1.21p12)
		}

		s_screensize_slider[i].generic.type	= MTYPE_SLIDER;
		s_screensize_slider[i].generic.x		= 0;
		s_screensize_slider[i].generic.y		= 20;
		s_screensize_slider[i].generic.name	= "screen size";
		s_screensize_slider[i].minvalue = 3;
		s_screensize_slider[i].maxvalue = 12;
		s_screensize_slider[i].generic.callback = ScreenSizeCallback;

		s_brightness_slider[i].generic.type	= MTYPE_SLIDER;
		s_brightness_slider[i].generic.x	= 0;
		s_brightness_slider[i].generic.y	= 30;
		s_brightness_slider[i].generic.name	= "brightness";
		s_brightness_slider[i].generic.callback = BrightnessCallback;
		s_brightness_slider[i].minvalue = 5;
		s_brightness_slider[i].maxvalue = 13;
		s_brightness_slider[i].curvalue = ( 1.3 - vid_gamma->value + 0.5 ) * 10;

		s_fs_box[i].generic.type = MTYPE_SPINCONTROL;
		s_fs_box[i].generic.x	= 0;
		s_fs_box[i].generic.y	= 40;
		s_fs_box[i].generic.name	= "fullscreen";
		s_fs_box[i].itemnames = yesno_names;
		s_fs_box[i].curvalue = vid_fullscreen->value;

		s_defaults_action[i].generic.type = MTYPE_ACTION;
		s_defaults_action[i].generic.name = "reset to defaults";
		s_defaults_action[i].generic.x    = 0;
		// KP-PORT (menu submenus + splash screen):
		// shifted from 90 to 130 to make room for the 3 new OpenGL-only
		// items (shadows/fog/pain skins, y=90/100/110) above.
		s_defaults_action[i].generic.y    = 130;
		s_defaults_action[i].generic.callback = ResetDefaults;

		s_cancel_action[i].generic.type = MTYPE_ACTION;
		s_cancel_action[i].generic.name = "accept changes";
		s_cancel_action[i].generic.x    = 0;
		s_cancel_action[i].generic.y    = 140;
		s_cancel_action[i].generic.callback = ApplyChanges;
	}

	s_stipple_box.generic.type = MTYPE_SPINCONTROL;
	s_stipple_box.generic.x	= 0;
	s_stipple_box.generic.y	= 60;
	s_stipple_box.generic.name	= "stipple alpha";
	s_stipple_box.curvalue = 0;	// KP-PORT: Q2 sw_stipplealpha dropped (retail has no such cvar)
	s_stipple_box.itemnames = yesno_names;

	s_shadows_box.generic.type = MTYPE_SPINCONTROL;
	s_shadows_box.generic.name	= "shadows";
	s_shadows_box.curvalue = gl_shadows->value;
	s_shadows_box.itemnames = shadow_names;

	s_fog_box.generic.type = MTYPE_SPINCONTROL;
	s_fog_box.generic.name	= "fog";
	s_fog_box.curvalue = gl_fog->value;
	s_fog_box.itemnames = yesno_names;

	s_painskins_box.generic.type = MTYPE_SPINCONTROL;
	s_painskins_box.generic.name	= "pain skins";
	s_painskins_box.curvalue = r_painskins->value;
	s_painskins_box.itemnames = painskin_names;

	Menu_AddItem( &s_software_menu, ( void * ) &s_ref_list[SOFTWARE_MENU] );
	Menu_AddItem( &s_software_menu, ( void * ) &s_mode_list[SOFTWARE_MENU] );
	Menu_AddItem( &s_software_menu, ( void * ) &s_screensize_slider[SOFTWARE_MENU] );
	Menu_AddItem( &s_software_menu, ( void * ) &s_brightness_slider[SOFTWARE_MENU] );
	Menu_AddItem( &s_software_menu, ( void * ) &s_fs_box[SOFTWARE_MENU] );

	/*
	** PATCH (community patch v1.21p12, P:sub_11013DF5): the visuals menu --
	** texture quality, 8-bit textures and sync every frame are gone; the
	** patch's options are added; fireworks, blood time and directional
	** lighting come here from the options menu. (Fullscreen resolution
	** "desktop" needs vid_nativefs; the patch's "FPS limit" field comes with
	** cl_async.)
	*/
	{
		static const char	*fs_names[] = { "same", "desktop", 0 };
		static const char	*fov_names[] = { "vert-", "hor+", 0 };
		static const char	*vsync_names[] = { "off", "on", "adaptive", 0 };
		static const char	*aniso_names[] = { "off", "2x", "4x", "8x", "16x", 0 };
		static const char	*msaa_names[] = { "off", "2x", "4x", "8x", 0 };
		static const char	*dir_names[] = { "no", "yes", "hybrid", 0 };
		static const char	*dyn_names[] = { "off", "partial", "full", 0 };
		int		y = 0, v;
		float	f;

#define KP_VSPIN(s, nm, names, val)	{ (s).generic.type = MTYPE_SPINCONTROL; (s).generic.x = 0; (s).generic.y = y; \
			(s).generic.name = nm; (s).itemnames = names; (s).curvalue = val; y += 10; \
			Menu_AddItem( &s_opengl_menu, ( void * ) &(s) ); }
#define KP_VSLIDER(s, nm, lo, hi, val)	{ (s).generic.type = MTYPE_SLIDER; (s).generic.x = 0; (s).generic.y = y; \
			(s).generic.name = nm; (s).minvalue = lo; (s).maxvalue = hi; (s).curvalue = val; y += 10; \
			Menu_AddItem( &s_opengl_menu, ( void * ) &(s) ); }
#define KP_VITEM(item)	{ (item).generic.x = 0; (item).generic.y = y; y += 10; \
			Menu_AddItem( &s_opengl_menu, ( void * ) &(item) ); }

		KP_VITEM( s_ref_list[OPENGL_MENU] );
		y += 0;
		s_mode_list[OPENGL_MENU].generic.name = "windowed resolution";
		KP_VITEM( s_mode_list[OPENGL_MENU] );
		KP_VSPIN( s_nativefs_box, "fullscreen resolution", fs_names, Cvar_VariableValue ("vid_nativefs") != 0 );
		KP_VITEM( s_fs_box[OPENGL_MENU] );
		f = Cvar_VariableValue ("fov");
		v = (int)f;
		if ( f == v && v >= 90 && v <= 120 && ( v - 90 ) % 5 == 0 )
		{
			v = ( v - 90 ) / 5;
			kp_fov_names[KP_FOV_STEPS] = 0;
		}
		else
		{
			Com_sprintf( kp_fov_custom, sizeof( kp_fov_custom ), "custom (%g)", f );
			kp_fov_names[KP_FOV_STEPS] = kp_fov_custom;
			v = KP_FOV_STEPS;
		}
		KP_VSPIN( s_fov_box, "field of view", kp_fov_names, v );
		KP_VSPIN( s_adjustfov_box, "fov scaling", fov_names, Cvar_VariableValue ("cl_adjustfov") != 0 );
		v = (int)Cvar_VariableValue ("gl_swapinterval");
		KP_VSPIN( s_vsync_box, "vertical sync", vsync_names, v < 0 ? 2 : v ? 1 : 0 );
		KP_VSPIN( s_showfps_box, "show fps", yesno_names, Cvar_VariableValue ("showfps") != 0 );
		y += 10;
		s_screensize_slider[OPENGL_MENU].maxvalue = 10;
		KP_VITEM( s_screensize_slider[OPENGL_MENU] );
		KP_VSLIDER( s_hudsize_slider, "HUD size", 0, 10, Cvar_VariableValue ("hudsize") );
		KP_VITEM( s_brightness_slider[OPENGL_MENU] );
		y += 10;
		f = Cvar_VariableValue ("gl_anisotropy");
		v = f >= 16 ? 4 : f >= 8 ? 3 : f >= 4 ? 2 : f >= 2 ? 1 : 0;
		KP_VSPIN( s_aniso_box, "anisotropic filter", aniso_names, v );
		f = Cvar_VariableValue ("gl_multisample");
		v = f >= 8 ? 3 : f >= 4 ? 2 : f >= 2 ? 1 : 0;
		KP_VSPIN( s_msaa_box, "anti-aliasing", msaa_names, v );
		v = (int)Cvar_VariableValue ("r_directional_lighting");
		KP_VSPIN( s_dirlight_box, "directional lighting", dir_names, v < 0 ? 0 : v > 2 ? 2 : v );
		f = Cvar_VariableValue ("gl_dynamic");
		KP_VSPIN( s_dynamic_box, "dynamic lighting", dyn_names, f == 0 ? 0 : f == 1 ? 2 : 1 );
		KP_VSPIN( s_flares_box, "flares", yesno_names, Cvar_VariableValue ("r_lightflares") != 0 );
		KP_VITEM( s_shadows_box );
		KP_VITEM( s_fog_box );
		KP_VSLIDER( s_fireworks_slider, "fireworks", 0, 3, Cvar_VariableValue ("cl_fireworks") );
		KP_VSLIDER( s_bloodtime_slider, "blood time", 0, 10, Cvar_VariableValue ("cl_bloodtime") );
		KP_VITEM( s_painskins_box );
		KP_VSLIDER( s_brightteam_slider, "bright team skins", 0, 2, Cvar_VariableValue ("r_brightteam") );
		KP_VSPIN( s_dewobble_box, "dewobble models", yesno_names, Cvar_VariableValue ("r_dewobble") != 0 );
		KP_VSPIN( s_hires_box, "hires files", yesno_names, Cvar_VariableValue ("r_hires") != 0 );
		y += 10;
		s_defaults_action[OPENGL_MENU].generic.name = "revert to current";
		s_cancel_action[OPENGL_MENU].generic.name = "Accept changes";
		KP_VITEM( s_defaults_action[OPENGL_MENU] );
		KP_VITEM( s_cancel_action[OPENGL_MENU] );
		Menu_SetStatusBar( &s_opengl_menu, "press enter to accept changes, esc to cancel" );
	}

	Menu_AddItem( &s_software_menu, ( void * ) &s_defaults_action[SOFTWARE_MENU] );
	Menu_AddItem( &s_software_menu, ( void * ) &s_cancel_action[SOFTWARE_MENU] );

	Menu_Center( &s_software_menu );
	// KP-PORT: retail KP_Menu_PositionSubmenu 0x43A870, now
	// together with the menu font's +width/5 shift (qmenu.c Menu_DrawChar)
	KP_Menu_PositionSubmenu( &s_opengl_menu, 30, -10 );
	s_opengl_menu.x -= 8;
	s_software_menu.x -= 8;
}

/*
================
VID_MenuDraw
================
*/
void VID_MenuDraw (void)
{
	int w, h;

	if ( s_current_menu_index == 0 )
		s_current_menu = &s_software_menu;
	else
		s_current_menu = &s_opengl_menu;

	/*
	** draw the banner
	*/
	// KP-PORT (menu submenus + splash screen):
	// same M_Banner dead-background gap as every other submenu -- draw the shared darkened main-menu backdrop
	// (client/menu.c's M_Banner_Background) before the (still-missing)
	// "m_banner_video" pic, instead of plain black.
	// (the backdrop is now drawn by Menu_Draw, as in retail)

	// KP-PORT: retail VID_MenuDraw 0x44B620 draws no banner (the pak has
	// no m_banner_video either)
	(void)w; (void)h;

	/*
	** move cursor to a reasonable starting position
	*/
	Menu_AdjustCursor( s_current_menu, 1 );

	/*
	** draw the menu
	*/
	Menu_Draw( s_current_menu );
}

/*
================
VID_MenuKey
================
*/
const char *VID_MenuKey( int key )
{
	menuframework_s *m = s_current_menu;
	static const char *sound = "misc/menu1.wav";

	switch ( key )
	{
	case K_ESCAPE:
		// PATCH (community patch v1.21p12, P:sub_11014438): Escape cancels,
		// Enter on a setting accepts ("quicker visuals option changes")
		M_PopMenu ();
		return NULL;
	case K_KP_UPARROW:
	case K_UPARROW:
		m->cursor--;
		Menu_AdjustCursor( m, -1 );
		break;
	case K_KP_DOWNARROW:
	case K_DOWNARROW:
		m->cursor++;
		Menu_AdjustCursor( m, 1 );
		break;
	case K_KP_LEFTARROW:
	case K_LEFTARROW:
		Menu_SlideItem( m, -1 );
		break;
	case K_KP_RIGHTARROW:
	case K_RIGHTARROW:
		Menu_SlideItem( m, 1 );
		break;
	case K_KP_ENTER:
	case K_ENTER:
		if ( !Menu_SelectItem( m ) )
			ApplyChanges( NULL );
		break;
	}

	return sound;
}


