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
// cl_view.c -- player rendering positioning

#include "client.h"
extern trace_t CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);	// KP-PORT: same extern cl_newfx.c/kp_stubs.c already use

// KP-PORT (reverb): externs for the sound-side
// cvars CL_ReverbTest drives every frame. Declared locally here rather than
// via snd_loc.h since this is client-view code, matching this file's own
// existing local-extern convention for CL_PMTrace above.
extern cvar_t	*s_khz;
extern cvar_t	*s_reverb_test;
extern cvar_t	*s_reverb_delay;
extern cvar_t	*s_reverb_count;
extern cvar_t	*s_reverb_volscale;

// KP-PORT: retail's real-time reverb/echo
// auto-detection, decompiled from kingpin.exe 0x40f6b0 (CL_ReverbTest,
// decomp/engine/KINGPIN-NEW/0040F6B0_CL_ReverbTest.c). Called once per
// frame from CL_Frame (cl_main.c), mirroring retail's own
// "if (s_reverb_test) CL_ReverbTest();" call site in CL_Frame.
//
// Algorithm, fully resolved from the decompile plus this port's own
// trace_t/csurface_t layout:
//   - Only runs at all when s_khz == 22 (retail does a bit-exact float
//     compare, LODWORD(s_khz->value) == 0x41B00000 == 22.0f); forces
//     s_reverb_test off otherwise.
//   - Throttled: only re-traces once the view origin has moved more than
//     8 units since the last trace. Retail's sub_438EB9/sub_438E60 pair
//     is a plain 3D distance check between the current and a cached
//     origin -- NOT an angle check, despite the throttle's two operands
//     being named "refdef_viewangles" and "dword_45B38C" in the raw
//     decompile. Confirmed by CL_Frame's own S_Update call site
//     ("S_Update(&refdef_viewangles, &v_forward, ...)"), which is
//     retail's exact match for this port's own
//     "S_Update (cl.refdef.vieworg, cl.v_forward, ...)" -- proving that
//     global is cl.refdef.vieworg, mislabeled by whatever auto-analysis
//     produced the symbol name, not the view angles. Retail packs
//     the cached origin into three separate scalar globals
//     (dword_45B38C/45B390/45B394); this port keeps the equivalent cache
//     as one static vec3_t below.
//   - Traces straight up 2048 units from the view origin (retail builds
//     the trace endpoint as {origin.x, origin.y, origin.z + 2048} --
//     a plain vertical "ceiling" probe, no AngleVectors involved).
//   - "No reverb" (confidence counter decays by 2/frame, floor 0; once
//     it hits 0, s_reverb_test is forced off) when: the trace hit
//     nothing within 2048 units (fraction >= 1.0), the ceiling is closer
//     than 64 units, or the hit surface is sky (SURF_SKY) -- i.e. wide
//     open or outdoors. tr.surface is guarded against NULL here as a
//     defensive addition (retail's raw pointer deref has no such guard,
//     but surface is effectively always set on a real hit in this
//     engine, so this cannot change observable behaviour -- it only
//     avoids a crash on a degenerate trace result).
//   - Otherwise confidence climbs by 1/frame while reverb is still off;
//     once it reaches 10 consecutive good frames, s_reverb_test turns
//     on. While on, s_reverb_delay/_count/_volscale are recomputed every
//     good frame from the measured ceiling height, using retail's exact
//     thresholds and constants below.
//   - One retail branch condition (a bare FPU c0 flag in the decompile,
//     "v4", whose originating comparison isn't visible in the recovered
//     pseudocode) is INFERRED here as "ceiling height <= 512": the
//     smooth interpolated count/volscale formula on that side reuses the
//     exact same 64..512 range as the delay formula immediately above
//     it, and the other side of the branch is a flat two-tier fallback
//     for heights beyond that range. Flagged explicitly as an inference,
//     not a transcribed value, per this project's decompile-first
//     methodology.
//   - retail S_PaintChannels frees pitch-shifted sfx copies (sfx_t+72 is
//     the pitch) once the reverb tail has played; the port does the same
//     with sfx_t.pitch / S_FreePitchedSfx (snd_mix.c).
void CL_ReverbTest (void)
{
	static vec3_t	kp_reverb_last_org;		// KP-PORT: retail's dword_45B38C/90/94
	static int		kp_reverb_confidence;		// KP-PORT: retail's dword_45B3A0
	vec3_t			end;
	vec3_t			delta;
	trace_t			tr;
	float			ceiling_height;
	qboolean		near_bracket;

	if (s_khz->value != 22.0f)
	{
		s_reverb_test->value = 0;
		return;
	}

	VectorSubtract (cl.refdef.vieworg, kp_reverb_last_org, delta);
	if (VectorLength (delta) <= 8.0f)
		return;		// throttle: haven't moved enough to bother re-tracing

	VectorCopy (cl.refdef.vieworg, kp_reverb_last_org);

	VectorCopy (cl.refdef.vieworg, end);
	end[2] += 2048.0f;

	tr = CL_PMTrace (cl.refdef.vieworg, vec3_origin, vec3_origin, end);
	ceiling_height = tr.endpos[2] - cl.refdef.vieworg[2];

	if (tr.fraction >= 1.0f || ceiling_height <= 64.0f
		|| (tr.surface && (tr.surface->flags & SURF_SKY)))
	{
		kp_reverb_confidence -= 2;
		if (kp_reverb_confidence <= 0)
		{
			if (s_reverb_test->value != 0)
				s_reverb_test->value = 0;
			kp_reverb_confidence = 0;
		}
		return;
	}

	if (s_reverb_test->value == 0)
	{
		if (++kp_reverb_confidence >= 10)
			s_reverb_test->value = 1;
	}

	if (s_reverb_test->value == 0)
		return;

	if (ceiling_height >= 256.0f)
	{
		if (ceiling_height <= 512.0f)
			s_reverb_delay->value = (ceiling_height - 256.0f) * 0.00390625f * 500.0f + 1000.0f;
		else
			s_reverb_delay->value = 1500.0f;
	}
	else
	{
		s_reverb_delay->value = 1000.0f;
	}

	// KP-PORT: inferred branch -- see the big comment above this function.
	near_bracket = (ceiling_height <= 512.0f);

	if (near_bracket)
	{
		float	t = (ceiling_height - 64.0f) * 0.002232142857142857f;

		s_reverb_count->value = 4.0f - (float)ceil (t * 3.0f);
		s_reverb_volscale->value = 0.55f - t * 0.3f;
	}
	else
	{
		s_reverb_count->value = 1.0f;
		if (ceiling_height <= 800.0f)
		{
			s_reverb_volscale->value = 0.25f;
		}
		else
		{
			s_reverb_volscale->value = 0.69999999f;
			s_reverb_delay->value = 2000.0f;
		}
	}
}

/*
=================
CL_ReverbFrame

PATCH (community patch v1.21p12, CL_Frame 0x0040FABC -> P:sub_11011A9B):
"improved reverb effect". s_reverb 0 = off, 1 = retail CL_ReverbTest,
2 = the DirectX Waves Reverb DMO (see snd_win.c), tuned from how open the
space around the view is: six 1200-unit traces along the axes (sky counts
as open; fences are traced through), re-evaluated on a new server frame
once the view moved 32 units horizontally or 48 vertically, or went in or
out of water. Mix and time are smoothed 2/3 old + 1/3 new.
=================
*/
extern qboolean SNDDMA_ReverbInit (void);
extern qboolean SNDDMA_ReverbActive (void);
extern void SNDDMA_ReverbParams (float mix, float time);
extern void SNDDMA_ReverbFlush (void);

void CL_ReverbFrame (void)
{
	static cvar_t	*s_reverb;
	static qboolean	restart = true;
	static int		lastframe;
	static vec3_t	lastorg;
	static int		lastwater;
	static float	prevmix, prevtime;
	vec3_t			d;
	int				water;

	if (!s_reverb_test)
		return;
	if (!s_reverb)
		s_reverb = Cvar_Get ("s_reverb", "2", CVAR_ARCHIVE);

	if (s_reverb->value == 0)
	{
		s_reverb_test->value = 0;
		restart = true;
		return;
	}
	if (s_reverb->value == 1)
	{
		CL_ReverbTest ();
		restart = true;
		return;
	}

	s_reverb_test->value = 0;	// the retail echo is off with the new reverb
	if (cls.state != ca_active)
	{
		restart = true;
		return;
	}
	if (!SNDDMA_ReverbActive ())
	{
		if (!SNDDMA_ReverbInit ())
		{
			Cvar_Set ("s_reverb", "1");
			return;
		}
		restart = true;
	}

	if (!restart && lastframe == cl.frame.serverframe)
		return;
	lastframe = cl.frame.serverframe;

	VectorSubtract (cl.refdef.vieworg, lastorg, d);
	water = cl.refdef.rdflags & RDF_UNDERWATER;
	if (!restart && water == lastwater
		&& d[0]*d[0] + d[1]*d[1] < 1024 && fabs (d[2]) < 48)
		return;

	VectorCopy (cl.refdef.vieworg, lastorg);
	lastwater = water;
	if (restart)
	{
		SNDDMA_ReverbFlush ();
		prevmix = prevtime = 0;
	}
	restart = false;

	if (CM_PointContents (cl.refdef.vieworg, 0) == CONTENTS_SOLID)
	{
		SNDDMA_ReverbParams (-96, 0.001f);
		prevmix = prevtime = 0;
		return;
	}

	{
		float		frac[6], horiz, open, mix, time;
		int			downflags = 0;
		int			i;

		// a jump of more than 256 units (teleport) restarts the smoothing
		if (prevtime != 0 && DotProduct (d, d) > 65536)
			prevmix = prevtime = 0;

		for (i = 0; i < 6; i++)
		{
			vec3_t	end;
			trace_t	tr;

			VectorCopy (cl.refdef.vieworg, end);
			end[i >> 1] += (i & 1) ? -1200 : 1200;
			tr = CM_BoxTrace (cl.refdef.vieworg, end, vec3_origin, vec3_origin, 0,
				CONTENTS_SOLID|CONTENTS_WINDOW|CONTENTS_LAVA|CONTENTS_SLIME|CONTENTS_WATER);
			if (tr.surface && (tr.surface->flags & SURF_ALPHA))
				tr = CM_BoxTrace (cl.refdef.vieworg, end, vec3_origin, vec3_origin, 0, CONTENTS_SOLID);
			if (tr.surface && (tr.surface->flags & SURF_SKY))
				tr.fraction = 1;
			frac[i] = tr.fraction;
			if (i == 5 && tr.surface)
				downflags = tr.surface->flags;
		}

		if (frac[4] == 1 || frac[5] == 1)
			frac[4] = frac[5] = 1;
		horiz = frac[0] + frac[1] + frac[2] + frac[3];
		open = (horiz + frac[4] + frac[5]) / 6;

		mix = -15 - open * 33;
		if (frac[5] < 1 && (downflags & (SURF_FABRIC|SURF_GRAVEL)))
			mix -= 3;	// soft floor
		if (prevmix != 0)
			mix = (prevmix * 2 + mix) / 3;
		prevmix = mix;

		if (frac[4] == 1)
			open = horiz * 0.25f;	// outdoors: only the walls count
		time = open * 2800 + 200;
		if (prevtime != 0)
			time = (prevtime * 2 + time) / 3;
		prevtime = time;

		SNDDMA_ReverbParams (mix, time);
	}
}

//=============
//
// development tools for weapons
//
int			gun_frame;
struct model_s	*gun_model;

//=============

cvar_t		*crosshair;
cvar_t		*cl_testparticles;
cvar_t		*cl_testentities;
cvar_t		*cl_testlights;
cvar_t		*cl_testblend;

cvar_t		*cl_stats;


int			r_numdlights;
dlight_t	r_dlights[MAX_DLIGHTS];

int			r_numentities;
entity_t	r_entities[MAX_ENTITIES];

int			r_numparticles;
particle_t	r_particles[MAX_PARTICLES];

lightstyle_t	r_lightstyles[MAX_LIGHTSTYLES];

// KP-PORT: retail r_explosions/r_numexplosions = lightmap burn list
int			r_numburns;
kp_burn_t	r_burns[MAX_BURNS];

char cl_weaponmodels[MAX_CLIENTWEAPONMODELS][MAX_QPATH];
int num_cl_weaponmodels;

/*
====================
V_ClearScene

Specifies the model that will be used as the world
====================
*/
void V_ClearScene (void)
{
	r_numburns = 0;
	r_numdlights = 0;
	r_numentities = 0;
	r_numparticles = 0;
}


/*
=====================
V_AddEntity

=====================
*/
void V_AddEntity (entity_t *ent)
{
	entity_t	*e;

	if (r_numentities >= MAX_ENTITIES)
		return;

	// PATCH (community patch v1.21p12, V_AddEntity replaced by P:sub_11016424):
	// weapon transparency (cl_gunalpha)
	if (ent->flags & RF_WEAPONMODEL)
	{
		extern qboolean	cl_demolook;

		if (cl_demolook)	// PATCH: no gun while the demo view is dragged by hand
			return;
		if (cl_gunalpha->value <= 0)
			return;
	}

	e = &r_entities[r_numentities++];
	*e = *ent;

	if ((e->flags & RF_WEAPONMODEL) && cl_gunalpha->value < 1)
	{
		e->alpha = cl_gunalpha->value;
		e->flags |= RF_TRANSLUCENT;
	}

	// PATCH: directional-lighting fixes
	//  - hybrid (r_directional_lighting >= 2): an entity with no junior light
	//    data is lit from the lightmap (classic path) instead of only by
	//    dlights and the 0.05 floor;
	//  - "a server's instruction to disable directional lighting is ignored on
	//    the player's weapon": the weapon is dir-lit only while our own
	//    entity is in the frame and dir-lit.
	if (cl_dirlighting->value && (e->renderfx & RF2_DIR_LIGHTS))
	{
		model_lighting_t *ml = &e->model_lighting;

		if (cl_dirlighting->value >= 2
			&& (ml->num_dir_lights == 0
				|| (!ml->light_colors[0][0] && !ml->light_colors[0][1] && !ml->light_colors[0][2])))
			e->renderfx &= ~RF2_DIR_LIGHTS;
		if ((e->flags & RF_WEAPONMODEL) && !kp_self_dirlit)
			e->renderfx &= ~RF2_DIR_LIGHTS;
	}
}


/*
=====================
V_AddParticle

=====================
*/
void V_AddParticleEx (vec3_t org, int color, float alpha, int type, int time)
{
	particle_t	*p;

	// KP-PORT: retail V_AddParticle (0x41B3F0) takes five
	// arguments -- origin, color, alpha, type, time -- and stores all of them.
	if (r_numparticles >= MAX_PARTICLES)
		return;
	p = &r_particles[r_numparticles++];
	VectorCopy (org, p->origin);
	p->color = color;
	p->alpha = alpha;
	p->type = type;
	p->time = time;
}

void V_AddParticle (vec3_t org, int color, float alpha)
{
	V_AddParticleEx (org, color, alpha, 0, 0);
}

/*
=====================
V_AddBurn

KP-PORT: retail sub_41B510. Queues one lightmap burn for this frame
(radius, intensity < 0 = scorch, > 0 = paint, colour). The renderer bakes it
into the world lightmaps permanently.
=====================
*/
void V_AddBurn (vec3_t org, float radius, float intensity, float r, float g, float b)
{
	kp_burn_t	*bn;

	if (r_numburns >= MAX_BURNS)
		return;
	bn = &r_burns[r_numburns++];
	bn->time = 0;
	VectorCopy (org, bn->origin);
	bn->radius = radius;
	bn->intensity = intensity;
	bn->color[0] = r;
	bn->color[1] = g;
	bn->color[2] = b;
}

/*
=====================
V_AddLight

=====================
*/
void V_AddLight (vec3_t org, float intensity, float r, float g, float b)
{
	dlight_t	*dl;

	if (r_numdlights >= MAX_DLIGHTS)
		return;
	dl = &r_dlights[r_numdlights++];
	VectorCopy (org, dl->origin);
	dl->intensity = intensity;
	dl->color[0] = r;
	dl->color[1] = g;
	dl->color[2] = b;
}


/*
=====================
V_AddLightStyle

=====================
*/
void V_AddLightStyle (int style, float r, float g, float b)
{
	lightstyle_t	*ls;

	if (style < 0 || style > MAX_LIGHTSTYLES)
		Com_Error (ERR_DROP, "Bad light style %i", style);
	ls = &r_lightstyles[style];

	ls->white = r+g+b;
	ls->rgb[0] = r;
	ls->rgb[1] = g;
	ls->rgb[2] = b;
}

/*
================
V_TestParticles

If cl_testparticles is set, create 4096 particles in the view
================
*/
void V_TestParticles (void)
{
	particle_t	*p;
	int			i, j;
	float		d, r, u;

	r_numparticles = MAX_PARTICLES;
	for (i=0 ; i<r_numparticles ; i++)
	{
		d = i*0.25;
		r = 4*((i&7)-3.5);
		u = 4*(((i>>3)&7)-3.5);
		p = &r_particles[i];

		for (j=0 ; j<3 ; j++)
			p->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j]*d +
			cl.v_right[j]*r + cl.v_up[j]*u;

		p->color = 8;
		p->alpha = cl_testparticles->value;
	}
}

/*
================
V_TestEntities

If cl_testentities is set, create 32 player models
================
*/
void V_TestEntities (void)
{
	int			i, j;
	float		f, r;
	entity_t	*ent;

	r_numentities = 32;
	memset (r_entities, 0, sizeof(r_entities));

	for (i=0 ; i<r_numentities ; i++)
	{
		ent = &r_entities[i];

		r = 64 * ( (i%4) - 1.5 );
		f = 64 * (i/4) + 128;

		for (j=0 ; j<3 ; j++)
			ent->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j]*f +
			cl.v_right[j]*r;

		ent->model = cl.baseclientinfo.model;
		ent->skin = cl.baseclientinfo.skin;
	}
}

/*
================
V_TestLights

If cl_testlights is set, create 32 lights models
================
*/
void V_TestLights (void)
{
	int			i, j;
	float		f, r;
	dlight_t	*dl;

	r_numdlights = 32;
	memset (r_dlights, 0, sizeof(r_dlights));

	for (i=0 ; i<r_numdlights ; i++)
	{
		dl = &r_dlights[i];

		r = 64 * ( (i%4) - 1.5 );
		f = 64 * (i/4) + 128;

		for (j=0 ; j<3 ; j++)
			dl->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j]*f +
			cl.v_right[j]*r;
		dl->color[0] = ((i%6)+1) & 1;
		dl->color[1] = (((i%6)+1) & 2)>>1;
		dl->color[2] = (((i%6)+1) & 4)>>2;
		dl->intensity = 200;
	}
}

//===================================================================

/*
=================
CL_PrepRefresh

Call before entering a new level, or after changing dlls
=================
*/
void CL_PrepRefresh (void)
{
	char		mapname[32];
	int			i;
	char		name[MAX_QPATH];

	if (!cl.configstrings[CS_MODELS+1][0])
		return;		// no map loaded

	SCR_AddDirtyPoint (0, 0);
	SCR_AddDirtyPoint (viddef.width-1, viddef.height-1);

	// let the render dll load the map
	Q_strlcpy (mapname, cl.configstrings[CS_MODELS+1] + 5, sizeof(mapname));	// skip "maps/"
	mapname[strlen(mapname)-4] = 0;		// cut off ".bsp"

	// register models, pics, and skins
	Com_Printf ("Map: %s\r", mapname); 
	SCR_UpdateScreen ();
	re.BeginRegistration (mapname);
	Com_Printf ("                                     \r");

	CL_ResetActorSkinRegistrations ();	// Kingpin: models (and their actor skins) reload from scratch

	// precache status bar pics
	Com_Printf ("pics\r"); 
	SCR_UpdateScreen ();
	SCR_TouchPics ();
	Com_Printf ("                                     \r");

	CL_RegisterTEntModels ();

	num_cl_weaponmodels = 1;
	Q_strlcpy(cl_weaponmodels[0], "w_tommygun.mdx", sizeof(cl_weaponmodels[0]));	// KP-PORT: retail 0x41B780

	for (i=1 ; i<MAX_MODELS && cl.configstrings[CS_MODELS+i][0] ; i++)
	{
		Q_strlcpy (name, cl.configstrings[CS_MODELS+i], sizeof(name));
		name[37] = 0;	// never go beyond one line
		if (name[0] != '*')
			Com_Printf ("%s\r", name); 
		if (developer->value)	// KP-PORT: retail 0x41B780 redraws per model only with developer
			SCR_UpdateScreen ();
		Sys_SendKeyEvents ();	// pump message loop
		if (name[0] == '#')
		{
			// special player weapon model
			if (num_cl_weaponmodels < MAX_CLIENTWEAPONMODELS)
			{
				Q_strncpyz(cl_weaponmodels[num_cl_weaponmodels], cl.configstrings[CS_MODELS+i]+1, sizeof(cl_weaponmodels[num_cl_weaponmodels]));
				num_cl_weaponmodels++;
			}
		} 
		else
		{
			cl.model_draw[i] = re.RegisterModel (cl.configstrings[CS_MODELS+i]);
			if (name[0] == '*')
				cl.model_clip[i] = CM_InlineModel (cl.configstrings[CS_MODELS+i]);
			else
				cl.model_clip[i] = NULL;
			CL_RegisterActorSkinsForModel (i);	// Kingpin: MDX actor skins
		}
		if (developer->value && name[0] != '*')	// retail
			Com_Printf ("                                     \r");
	}

	Com_Printf ("images\r", i); 
	SCR_UpdateScreen ();
	for (i=1 ; i<MAX_IMAGES && cl.configstrings[CS_IMAGES+i][0] ; i++)
	{
		cl.image_precache[i] = re.RegisterPic (cl.configstrings[CS_IMAGES+i]);
		Sys_SendKeyEvents ();	// pump message loop
	}
	
	Com_Printf ("                                     \r");
	for (i=0 ; i<MAX_CLIENTS ; i++)
	{
		if (!cl.configstrings[CS_PLAYERSKINS+i][0])
			continue;
		Com_Printf ("client %i\r", i); 
		SCR_UpdateScreen ();
		Sys_SendKeyEvents ();	// pump message loop
		CL_ParseClientinfo (i);
		Com_Printf ("                                     \r");
	}

	// KP-PORT: retail 0x41B780 loads only the Kingpin base record below, not
	// Q2's "unnamed\male/grunt" base clientinfo

	// Kingpin: base clientinfo for the MDX character system
	{
		extern void KP_LoadClientinfo (kp_clientinfo_t *ci, char *s);
		KP_LoadClientinfo (&kp_base_clientinfo, "unnamed\\male_thug/001 001 001");	// KP-PORT: retail 0x41B780
	}

	// set sky textures
	// Kingpin: Xatrix removed sky rotation ?????????????????????????????????????????????????????????????????????????????????? Kingpin's SetSky takes only
	// the name (refexport signature update comes with the ref_gl port)
	Com_Printf ("sky\r"); 
	SCR_UpdateScreen ();
	re.SetSky (cl.configstrings[CS_SKY], 0, vec3_origin);
	Com_Printf ("                                     \r");

	// Kingpin: fog values + surface-sprite table come from configstrings
	// (CS_DENSITY/CS_FOGVAL, retail passes them at level registration)
	{
		float	density, density2;
		vec3_t	fogcolor = { 0.5f, 0.5f, 0.5f };
		vec3_t	fogcolor2 = { 0.5f, 0.5f, 0.5f };

		density = atof (cl.configstrings[CS_DENSITY]);
		Q_sscanf (cl.configstrings[CS_FOGVAL], "%f %f %f", &fogcolor[0], &fogcolor[1], &fogcolor[2]);
		density2 = atof (cl.configstrings[CS_DENSITY2]);
		Q_sscanf (cl.configstrings[CS_FOGVAL2], "%f %f %f", &fogcolor2[0], &fogcolor2[1], &fogcolor2[2]);
		re.RegisterSprites (density, fogcolor, density2, fogcolor2);
	}

	// the renderer can now free unneeded stuff
	re.EndRegistration ();

	// clear any lines of console text
	Con_ClearNotifyKeepChat ();	// PATCH (P:0x110107A8): chat across maps

	SCR_UpdateScreen ();
	cl.refresh_prepped = true;
	cl.force_refdef = true;	// make sure we have a valid refdef

	// start the cd track
	CDAudio_Play (atoi(cl.configstrings[CS_CDTRACK]), true);
}

/*
====================
CalcFov
====================
*/
float CalcFov (float fov_x, float width, float height)
{
	float	a;
	float	x;

	if (fov_x < 1 || fov_x > 179)
		Com_Error (ERR_DROP, "Bad fov: %f", fov_x);

	x = width/tan(fov_x/360*M_PI);

	a = atan (height/x);

	a = a*360/M_PI;

	return a;
}

//============================================================================

// gun frame debugging functions
void V_Gun_Next_f (void)
{
	gun_frame++;
	Com_Printf ("frame %i\n", gun_frame);
}

void V_Gun_Prev_f (void)
{
	gun_frame--;
	if (gun_frame < 0)
		gun_frame = 0;
	Com_Printf ("frame %i\n", gun_frame);
}

void V_Gun_Model_f (void)
{
	char	name[MAX_QPATH];

	if (Cmd_Argc() != 2)
	{
		gun_model = NULL;
		return;
	}
	Com_sprintf (name, sizeof(name), "models/%s/tris.md2", Cmd_Argv(1));
	gun_model = re.RegisterModel (name);
}

//============================================================================


/*
=================
SCR_DrawCrosshair
=================
*/
void SCR_DrawCrosshair (void)
{
	if (!crosshair->value)
		return;

	// KP-PORT: retail SCR_DrawCrosshair (0x41BD90) also skips the
	// crosshair while STAT_HIDE_HUD is set (cut scenes).
	if (cl.frame.playerstate.stats[STAT_HIDE_HUD])
		return;

	if (crosshair->modified)
	{
		crosshair->modified = false;
		SCR_TouchPics ();
	}

	if (!crosshair_pic[0])
		return;

	// PATCH (community patch v1.21p12, P:sub_110074C4): colour, size and
	// transparency, and no crosshair without a view weapon (spectating;
	// eyecam keeps it) except for the menu preview
	{
		static cvar_t	*crosshaircolor, *crosshairsize, *crosshairalpha;
		float	rgba[4], size;
		char	*cc;
		int		w, h, x, y;

		if (!crosshaircolor)
		{
			crosshaircolor = Cvar_Get ("crosshaircolor", "", CVAR_ARCHIVE);
			crosshairsize = Cvar_Get ("crosshairsize", "1", CVAR_ARCHIVE);
			crosshairalpha = Cvar_Get ("crosshairalpha", "1", 0);
		}
		if (cls.key_dest != key_menu && !cl.frame.playerstate.gunindex)
			return;

		rgba[0] = rgba[1] = rgba[2] = 1;
		rgba[3] = crosshairalpha->value;
		cc = crosshaircolor->string;
		if (strlen (cc) == 3)
		{
			rgba[0] = (cc[0] - '0') * 0.11f;
			rgba[1] = (cc[1] - '0') * 0.11f;
			rgba[2] = (cc[2] - '0') * 0.11f;
		}
		else if (strlen (cc) == 7)
		{	// "RGB-RGB": full health .. no health
			int		hp, k;
			float	w1, w2;

			if (cls.key_dest == key_menu)
				hp = (int)(Sys_Milliseconds () % 4000) * 100 / 4000;
			else
				hp = cl.frame.playerstate.stats[STAT_HEALTH];
			if (hp < 0)
				hp = 0;
			if (hp > 100)
				hp = 100;
			w1 = (hp < 50 ? hp : 50) * 0.02f;
			w2 = (100 - hp < 50 ? 100 - hp : 50) * 0.02f;
			for (k = 0; k < 3; k++)
			{
				rgba[k] = ((cc[k] - '0') * w1 + (cc[k+4] - '0') * w2) * 0.11f;
				if (rgba[k] > 1)
					rgba[k] = 1;
			}
		}

		size = crosshairsize->value;
		if (size <= 0)
			size = 1;
		w = (int)(crosshair_width * size);
		h = (int)(crosshair_height * size);
		x = scr_vrect.x + ((scr_vrect.width - w)>>1);
		y = scr_vrect.y + ((scr_vrect.height - h)>>1);
		re.DrawStretchPicColor (x, y, w, h, crosshair_pic, rgba);
	}
}

/*
==================
V_RenderView

==================
*/
void V_RenderView( float stereo_separation )
{
	extern int entitycmpfnc( const entity_t *, const entity_t * );

	if (cls.state != ca_active)
		return;

	if (!cl.refresh_prepped)
		return;			// still loading

	// KP-PORT: retail 0x41BE10 skips the 3D view while the menu backdrop
	// (M_Banner_Background, retail sub_42BA40) is up; it covers the screen.
	// Retail clears the flag in M_ForceMenuOff/M_PopMenu only; the key_dest
	// test here is a safety net so the world can never stay hidden.
	if (m_backdrop_up)
	{
		if (cls.key_dest == key_menu)
			return;
		m_backdrop_up = false;
	}

	if (cl_timedemo->value)
	{
		if (!cl.timedemo_start)
			cl.timedemo_start = Sys_Milliseconds ();
		cl.timedemo_frames++;
	}

	// an invalid frame will just use the exact previous refdef
	// we can't use the old frame if the video mode has changed, though...
	if ( cl.frame.valid && (cl.force_refdef || !cl_paused->value) )
	{
		cl.force_refdef = false;

		V_ClearScene ();

		// build a refresh entity list and calc cl.sim*
		// this also calls CL_CalcViewValues which loads
		// v_forward, etc.
		CL_AddEntities ();

		if (cl_testparticles->value)
			V_TestParticles ();
		// KP-PORT: retail V_RenderView calls an empty stub (nullsub_1
		// 0x41B680) for cl_testentities, so the cvar does nothing
		// if (cl_testentities->value)
		//	V_TestEntities ();
		if (cl_testlights->value)
			V_TestLights ();
		if (cl_testblend->value)
		{
			cl.refdef.blend[0] = 1;
			cl.refdef.blend[1] = 0.5;
			cl.refdef.blend[2] = 0.25;
			cl.refdef.blend[3] = 0.5;
		}

		// offset vieworg appropriately if we're doing stereo separation
		if ( stereo_separation != 0 )
		{
			vec3_t tmp;

			VectorScale( cl.v_right, stereo_separation, tmp );
			VectorAdd( cl.refdef.vieworg, tmp, cl.refdef.vieworg );
		}

		// never let it sit exactly on a node line, because a water plane can
		// dissapear when viewed with the eye exactly on it.
		// the server protocol only specifies to 1/8 pixel, so add 1/16 in each axis
		cl.refdef.vieworg[0] += 1.0/16;
		cl.refdef.vieworg[1] += 1.0/16;
		cl.refdef.vieworg[2] += 1.0/16;

		cl.refdef.x = scr_vrect.x;
		cl.refdef.y = scr_vrect.y;
		cl.refdef.width = scr_vrect.width;
		cl.refdef.height = scr_vrect.height;
		// PATCH (community patch v1.21p12, P:sub_11004818, "FOV scaling"):
		// with cl_adjustfov the fov is for a 4:3 view and widened ("hor+")
		// on other aspect ratios, up to 160
		{
			static cvar_t	*cl_adjustfov;

			if (!cl_adjustfov)
				cl_adjustfov = Cvar_Get ("cl_adjustfov", "1", CVAR_ARCHIVE);
			if (cl_adjustfov->value && cl.refdef.height != cl.refdef.width * 0.75f)
			{
				cl.refdef.fov_x = CalcFov (cl.refdef.fov_x, cl.refdef.height, cl.refdef.width * 0.75f);
				if (cl.refdef.fov_x > 160)
					cl.refdef.fov_x = 160;
			}
		}
		cl.refdef.fov_y = CalcFov (cl.refdef.fov_x, cl.refdef.width, cl.refdef.height);
		cl.refdef.time = cl.time*0.001;

		cl.refdef.areabits = cl.frame.areabits;

		if (!cl_add_entities->value)
			r_numentities = 0;
		if (!cl_add_particles->value)
			r_numparticles = 0;
		if (!cl_add_lights->value)
			r_numdlights = 0;
		if (!cl_add_blend->value)
		{
			VectorClear (cl.refdef.blend);
		}

		cl.refdef.num_entities = r_numentities;
		cl.refdef.entities = r_entities;
		cl.refdef.num_particles = r_numparticles;
		cl.refdef.particles = r_particles;
		cl.refdef.num_dlights = r_numdlights;
		cl.refdef.dlights = r_dlights;
		cl.refdef.lightstyles = r_lightstyles;
		cl.refdef.num_burns = r_numburns;		// KP-PORT
		cl.refdef.burns = r_burns;

		// KP-PORT (lightflare distance-dimming fix): REWRITTEN.
		//
		// Lightflares are NOT static billboards with a constant alpha of 1.0 (an
		// earlier version of this port drew them through the droplet array). Retail's
		// own V_RenderView (kingpin.exe @ 0x0041BE10) walks cl_lightflares[]
		// itself and emits one re.SpawnSprite() render-sprite per visible flare per
		// frame, with a distance-derived alpha. That alpha ramp is precisely the
		// "dims as you walk up to it, comes back as you back away" behaviour this
		// port was missing.
		//
		// Decompile-confirmed rules, all from kingpin.exe 0x0041BE10:
		//   delta = pos - vieworg ; dist = VectorNormalize(delta)
		//   dist < 0.1   -> clamped to 0.1
		//   dist > 2000  -> flare skipped this frame (state bit0 set)
		//   dot = DotProduct(delta, forward)        ; forward from refdef.viewangles
		//   dot < 0.1    -> skipped (behind camera / far off-axis)
		//   ALPHA: a = (dist <= 256) ? dist/256 : 1.0 ;  a = a*a ;  clamp to [0, 0.8]
		//   SIZE : (state bit1) ? lf->size
		//                       : (2.0 - dot) * 0.5 * lf->size,
		//                         and additionally * (dist/384) when dist > 64
		//   OCCLUSION: CL_PMTrace vieworg -> flare, stepping 6 units past any surface
		//   whose contents has bit 0x80000000 / 0x20000000 / 0x00010000 set, stopping
		//   at CONTENTS_SOLID; visible = (fraction >= 1.0 && !startsolid).
		//   SPAWN: visible        -> life 0.01 (the one-more-frame sentinel), begin=end=a
		//          just-occluded  -> life 0.1, begin=a end=0 (one smooth fade-out)
		//          already-occluded -> nothing spawned at all
		//   STATE: retail reuses lightflare_t's `lightstyle` byte as runtime state --
		//          bit0 = "was occluded last frame", bit1 = "use lf->size verbatim".
		//   SPRITE index by flare colour (decompile-literal switch at 0x0041BE10):
		//          FLARE_NORMAL/FLARE_SUN -> 10, AMBER -> 17, RED -> 18,
		//          BLUE -> 20, GREEN -> 19.
		//
		// FLARE_SUN (retail 0x41C0A3-0x41C56D) takes its own path: a +-8 box trace
		// toward the sun (stepping 12 units through CONTENTS_ALPHA); if that is
		// stopped by a non-SURF_SKY surface, a 5x5 point-trace grid (view right/up
		// offsets -8..8 step 4) counts how many samples reach sky and scales the
		// alpha by that ratio. It then strings a lens-flare chain (sprite types
		// 15/14/13/11) along the line from a 320-unit forward point to a 640-unit
		// sun point, and draws the main sprite 10 at the sun point, enlarged as
		// the sun nears the screen edge. The sun is never "occluded" in the state
		// machine sense: bit0 is always cleared and the life is always 0.01.
		{
			int		lf_i;
			vec3_t	lf_forward;

			AngleVectors (cl.refdef.viewangles, lf_forward, NULL, NULL);

			// KP-PORT: retail V_RenderView 0x41BE10 runs the flare loop only
			// when r_lightflares != 0 and the game isn't paused (r_sfx_pause is a
			// renderer debug cvar, registered in ref_gl here)
			{
				extern cvar_t	*r_lightflares;
				cvar_t			*sfxpause = Cvar_Get ("r_sfx_pause", "0", 0);

				if (!r_lightflares || !r_lightflares->value || cl_paused->value || sfxpause->value)
					lf_i = cl_num_lightflares;	// skip the loop
				else
					lf_i = 0;
			}
			for ( ; lf_i < cl_num_lightflares; lf_i++)
			{
				lightflare_t	*lf = &cl_lightflares[lf_i];
				vec3_t			lf_pos, lf_delta, lf_step;
				float			lf_dist, lf_dot, lf_alpha, lf_size;
				int				lf_sprite, lf_guard;
				trace_t			lf_tr;
				qboolean		lf_visible;

				if (lf->type == FLARE_SUN)
					VectorMA (cl.refdef.vieworg, 9999.0f, lf->pos, lf_pos);
				else
					VectorCopy (lf->pos, lf_pos);

				VectorSubtract (lf_pos, cl.refdef.vieworg, lf_delta);
				lf_dist = VectorNormalize (lf_delta);

				if (lf_dist < 0.1f)
				{
					lf_dist = 0.1f;
				}
				else if (lf_dist > 2000.0f && lf->type != FLARE_SUN)
				{
					lf->lightstyle |= 1;
					continue;
				}

				lf_dot = DotProduct (lf_delta, lf_forward);
				// KP-PORT: retail 0x41BE10 -- a sun flare is only
				// dropped when well behind the view (dot < -0.2, state kept);
				// other flares need dot >= 0.1 and must be in the viewer's PVS
				// (PF_inPVS, which also honours closed area portals)
				if (lf->type == FLARE_SUN)
				{
					if (lf_dot < -0.2f)
						continue;
				}
				else
				{
					extern qboolean PF_inPVS (vec3_t p1, vec3_t p2);

					if (lf_dot < 0.1f || !PF_inPVS (cl.refdef.vieworg, lf_pos))
					{
						lf->lightstyle |= 1;
						continue;
					}
				}

				if (lf->type == FLARE_SUN)
				{
					static vec3_t	sun_mins = {-8, -8, -8}, sun_maxs = {8, 8, 8};
					vec3_t	sf_f, sf_r, sf_u, sf_a, sf_b, sf_p, sf_q, sf_d, sf_o, sf_rgb;
					float	sf_x, sf_y, sf_len, sf_t, sf_s2, sf_a2;
					int		sf_samples = 0, sf_hits = 0;

					lf_tr = CL_PMTrace (cl.refdef.vieworg, sun_mins, sun_maxs, lf_pos);
					for (lf_guard = 0; lf_guard < 64 && (lf_tr.contents & CONTENTS_ALPHA); lf_guard++)
					{
						VectorMA (lf_tr.endpos, 12.0f, lf_delta, lf_step);
						lf_tr = CL_PMTrace (lf_step, sun_mins, sun_maxs, lf_pos);
					}

					AngleVectors (cl.refdef.viewangles, sf_f, sf_r, sf_u);

					if (lf_tr.fraction < 1.0f && !(lf_tr.surface && (lf_tr.surface->flags & SURF_SKY)))
					{
						for (sf_x = -8.0f; sf_x <= 8.0f; sf_x += 4.0f)
						{
							for (sf_y = -8.0f; sf_y <= 8.0f; sf_y += 4.0f)
							{
								VectorMA (cl.refdef.vieworg, sf_x, sf_r, sf_a);
								VectorMA (lf_pos, sf_y, sf_u, sf_b);
								lf_tr = CL_PMTrace (sf_a, vec3_origin, vec3_origin, sf_b);
								if (lf_tr.fraction != 1.0f && lf_tr.surface && (lf_tr.surface->flags & SURF_SKY))
									sf_hits++;
								sf_samples++;
							}
						}
					}

					lf_alpha = 0.7f - lf_dot - 0.5f + 1.0f;
					if (lf_alpha > 1.0f)
						lf_alpha = 1.0f;
					if (sf_samples)
						lf_alpha *= (float)sf_hits / (float)sf_samples;

					lf_size = (1.0f - lf_dot + 1.0f) * 0.5f * lf->size * 10.0f;

					VectorMA (cl.refdef.vieworg, 640.0f, lf->pos, sf_p);
					VectorMA (cl.refdef.vieworg, 320.0f, sf_f, sf_q);
					VectorSubtract (sf_p, sf_q, sf_d);
					sf_len = VectorNormalize (sf_d);

					// lens chain: type, offset along D (x len), rgb, alpha x A, size x S
					sf_s2 = lf_size * 0.2f;
					VectorMA (sf_q, sf_len * 0.5f, sf_d, sf_o);
					VectorSet (sf_rgb, 0.3f, 1.0f, 0.6f);
					sf_a2 = lf_alpha * 0.3f;
					re.SpawnSprite (15, 12, sf_o, sf_rgb, 0, 0.0099999998f, sf_a2, sf_a2, 0.0f, sf_s2,
						*(int *)&sf_s2, *(int *)&sf_s2, *(int *)&sf_s2);

					VectorMA (sf_q, sf_len * 0.25f, sf_d, sf_o);
					VectorSet (sf_rgb, 0.6f, 0.8f, 1.0f);
					sf_a2 = lf_alpha * 0.2f;
					re.SpawnSprite (14, 12, sf_o, sf_rgb, 0, 0.0099999998f, sf_a2, sf_a2, 0.0f, sf_s2,
						*(int *)&sf_s2, *(int *)&sf_s2, *(int *)&sf_s2);

					sf_s2 = lf_size * 0.4f;
					VectorMA (sf_q, sf_len * -0.25f, sf_d, sf_o);
					VectorSet (sf_rgb, 0.8f, 1.0f, 0.5f);
					sf_a2 = lf_alpha * 0.1f;
					re.SpawnSprite (13, 12, sf_o, sf_rgb, 0, 0.0099999998f, sf_a2, sf_a2, 0.0f, sf_s2,
						*(int *)&sf_s2, *(int *)&sf_s2, *(int *)&sf_s2);

					sf_s2 = lf_size;
					VectorMA (sf_q, sf_len * -0.75f, sf_d, sf_o);
					VectorSet (sf_rgb, 1.0f, 1.0f, 1.0f);
					sf_a2 = lf_alpha + lf_alpha;
					re.SpawnSprite (11, 12, sf_o, sf_rgb, 0, 0.0099999998f, sf_a2, sf_a2, 0.0f, sf_s2,
						*(int *)&sf_s2, *(int *)&sf_s2, *(int *)&sf_s2);

					// main sun sprite grows toward the screen edge
					if (lf_dot < 0.3f)
					{
						sf_t = (0.3f - lf_dot) * 3.3333333f;
						lf_size *= sf_t * sf_t * lf_alpha * 5.0f + 1.0f;
					}

					lf->lightstyle &= ~1;
					re.SpawnSprite (10, 12, sf_p, vec3_origin, 0, 0.0099999998f, lf_alpha, lf_alpha, 0.0f, lf_size,
						*(int *)&lf_size, *(int *)&lf_size, *(int *)&lf_size);
					continue;
				}

				// Occlusion trace. Retail's loop steps 6 units past each non-opaque
				// surface and re-traces, stopping once it hits CONTENTS_SOLID. The
				// iteration guard is this port's own addition (retail has none) --
				// purely defensive against a degenerate trace, not decompiled.
				lf_tr = CL_PMTrace (cl.refdef.vieworg, vec3_origin, vec3_origin, lf_pos);
				for (lf_guard = 0; lf_guard < 16; lf_guard++)
				{
					// KP-PORT: retail tests the low byte's sign bit,
					// i.e. CONTENTS_ALPHA (0x80) -- see-through fences -- not
					// 0x80000000; plus ladder / playerclip brushes
					if ( !(lf_tr.contents & CONTENTS_ALPHA) && !(lf_tr.contents & (CONTENTS_LADDER|CONTENTS_PLAYERCLIP)) )
						break;
					VectorMA (lf_tr.endpos, 6.0f, lf_delta, lf_step);
					lf_tr = CL_PMTrace (lf_step, vec3_origin, vec3_origin, lf_pos);
					if (lf_tr.contents & CONTENTS_SOLID)
						break;
				}
				lf_visible = (lf_tr.fraction >= 1.0f && !lf_tr.startsolid);

				// Already faded out last frame and still hidden -> emit nothing.
				if (!lf_visible && (lf->lightstyle & 1))
					continue;

				if (lf_dist <= 256.0f)
					lf_alpha = lf_dist * (1.0f / 256.0f);
				else
					lf_alpha = 1.0f;
				lf_alpha = lf_alpha * lf_alpha;
				if (lf_alpha > 0.8f)
					lf_alpha = 0.8f;
				if (lf_alpha < 0.0f)
					lf_alpha = 0.0f;

				if (lf->lightstyle & 2)
				{
					lf_size = lf->size;
				}
				else
				{
					lf_size = (2.0f - lf_dot) * 0.5f * lf->size;
					if (lf_dist > 64.0f)
						lf_size = lf_dist * (1.0f / 384.0f) * lf_size;
				}

				switch (lf->type)
				{
				case FLARE_AMBER:	lf_sprite = 17; break;
				case FLARE_RED:		lf_sprite = 18; break;
				case FLARE_BLUE:	lf_sprite = 20; break;
				case FLARE_GREEN:	lf_sprite = 19; break;
				default:			lf_sprite = 10; break;	// FLARE_NORMAL
				}

				if (!lf_visible)
				{
					lf->lightstyle |= 1;
					re.SpawnSprite (lf_sprite, 12, lf_pos, vec3_origin, 0,
						0.1f, lf_alpha, 0.0f, 0.0f, lf_size,
						*(int *)&lf_size, *(int *)&lf_size, *(int *)&lf_size);
				}
				else
				{
					lf->lightstyle &= ~1;
					re.SpawnSprite (lf_sprite, 12, lf_pos, vec3_origin, 0,
						0.0099999998f, lf_alpha, lf_alpha, 0.0f, lf_size,
						*(int *)&lf_size, *(int *)&lf_size, *(int *)&lf_size);
				}
			}
		}
		// KP-PORT (weather droplet wiring): per-frame weather
		// (rain/snow) droplet population, same call-order slot as retail's sub_41B390-
		// then-populate sequence in its own V_RenderView (0x41BE10) -- CL_AddDropletEmitters
		// (client/kp_stubs.c) walks the emitter list spawned by CL_SnowArea/CL_RainArea
		// (from TE_SNOW/TE_RAIN, client/cl_tent.c) and fills r_numdroplets/r_droplets.
		CL_AddDropletEmitters ();
		// retail V_RenderView 0x41BE10: refdef +0x68, drawn by ref_gl 0x1000F980
		// (type 0 dots) and 0x1000FB70 (typed sprites), see kp_droplet_t
		cl.refdef.num_droplets = r_numdroplets;
		cl.refdef.droplets = r_droplets;


		cl.refdef.rdflags = cl.frame.playerstate.rdflags;
		if (cl_paused->value)
			cl.refdef.rdflags |= RDF_PAUSED;	// KP-PORT: retail 0x41BE10 (stops MDX effects in ref_gl)

		// sort entities for better cache locality
        qsort( cl.refdef.entities, cl.refdef.num_entities, sizeof( cl.refdef.entities[0] ), (int (*)(const void *, const void *))entitycmpfnc );
	}

	re.RenderFrame (&cl.refdef);
	// PATCH (community patch v1.21p12, P:sub_110156B8, "improved stats"):
	// particles include the droplets, plus the frame's entity count; a line
	// identical to the last one within 100 ms is not repeated
	if (cl_stats->value)
	{
		static char	last[128];
		static int	lasttime;
		char		line[128];

		Com_sprintf (line, sizeof(line), "ent:%i  lt:%i  part:%i  fent:%i\n", r_numentities,
			r_numdlights, r_numparticles + cl.refdef.num_droplets, cl.frame.num_entities);
		if (strcmp (line, last) || cls.realtime - lasttime > 100)
		{
			Com_Printf ("%s", line);
			Q_strlcpy (last, line, sizeof(last));
			lasttime = cls.realtime;
		}
	}
	if ( log_stats->value && ( log_stats_file != 0 ) )
		fprintf( log_stats_file, "%i,%i,%i,",r_numentities, r_numdlights, r_numparticles);


	SCR_AddDirtyPoint (scr_vrect.x, scr_vrect.y);
	SCR_AddDirtyPoint (scr_vrect.x+scr_vrect.width-1,
		scr_vrect.y+scr_vrect.height-1);

	SCR_DrawCrosshair ();
}


/*
=============
V_Viewpos_f
=============
*/
void V_Viewpos_f (void)
{
	Com_Printf ("(%i %i %i) : %i\n", (int)cl.refdef.vieworg[0],
		(int)cl.refdef.vieworg[1], (int)cl.refdef.vieworg[2], 
		(int)cl.refdef.viewangles[YAW]);
}

/*
=============
V_Cam_Pos_f

KP-PORT: retail 0x41CC00
=============
*/
void V_Cam_Pos_f (void)
{
	Com_Printf ("pos : (%i %i %i) : ang : (%i %i %i)\n",
		(int)cl.refdef.vieworg[0], (int)cl.refdef.vieworg[1], (int)cl.refdef.vieworg[2],
		(int)cl.refdef.viewangles[0], (int)cl.refdef.viewangles[1], (int)cl.refdef.viewangles[2]);
}

/*
=============
V_Init
=============
*/
void V_Init (void)
{
	Cmd_AddCommand ("cam_pos", V_Cam_Pos_f);	// KP-PORT: retail V_Init 0x41CC60
	Cmd_AddCommand ("gun_next", V_Gun_Next_f);
	Cmd_AddCommand ("gun_prev", V_Gun_Prev_f);
	Cmd_AddCommand ("gun_model", V_Gun_Model_f);

	Cmd_AddCommand ("viewpos", V_Viewpos_f);
	Cmd_AddCommand ("testrain", CL_TestRain_f);	// KP-PORT test aid (kp_stubs.c), not in retail

	crosshair = Cvar_Get ("crosshair", "0", CVAR_ARCHIVE);

	cl_testblend = Cvar_Get ("cl_testblend", "0", 0);
	cl_testparticles = Cvar_Get ("cl_testparticles", "0", 0);
	cl_testentities = Cvar_Get ("cl_testentities", "0", 0);
	cl_testlights = Cvar_Get ("cl_testlights", "0", 0);

	cl_stats = Cvar_Get ("cl_stats", "0", 0);
	Cvar_Get ("cl_rearviewmirror", "0", 0);	// KP-PORT: retail V_Init 0x41CC60 (nothing reads it)
}
