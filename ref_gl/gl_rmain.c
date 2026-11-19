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
// r_main.c
#include "gl_local.h"
// KP-PORT (Shadows menu real semantics + opaque-black shadow fix):
// retail's real "auto" shadows mode (gl_shadows 2) is a genuine FPS-adaptive behavior, not
// just a label -- ref_gl.dll's own R_RenderView (0x100109D0) computes an instantaneous
// per-frame FPS via a small self-contained millisecond timer (sub_100179A0, decompile-
// confirmed to be plain timeGetTime() -- recon/dump_100179a0.txt); winmm.lib is already
// linked into this project's ref_gl.vcxproj for every configuration. See R_UpdateShadowsAuto
// below for the full evidence trail.
#include <windows.h>
#include <mmsystem.h>

void R_Clear (void);

viddef_t	vid;

refimport_t	ri;

int GL_TEXTURE0, GL_TEXTURE1;

model_t		*r_worldmodel;

float		gldepthmin, gldepthmax;

glconfig_t gl_config;
glstate_t  gl_state;

image_t		*r_notexture;		// use for bad textures
image_t		*r_particletexture;	// little dot for particles

entity_t	*currententity;
model_t		*currentmodel;

cplane_t	frustum[4];

int			r_visframecount;	// bumped when going to a new PVS
int			r_framecount;		// used for dlight push checking

int			c_brush_polys, c_alias_polys;

// KP-PORT (Shadows menu real semantics): retail's real gl_shadows
// "auto" (value 2) mode gates the blob shadow behind a per-frame FPS hysteresis latch --
// decompiled from ref_gl.dll's R_DrawAliasModel (0x10009680, decomp/ref_gl/
// 10009680_R_DrawAliasModel.c lines ~377-405) and R_RenderView (0x100109D0, recon/
// dump_shadow_auto.txt): shadows only turn ON once FPS climbs above 40, and turn back OFF
// once FPS drops to <=20 -- between 20 and 40 fps it holds whatever state it was already in.
// gl_shadows==1.0 ("yes"/On) always draws the shadow unconditionally, no FPS check at all
// (retail's LODWORD(gl_shadows->value) != 0x3F800000 branch is only taken for value != 1.0).
// Computed once per frame here (matching retail's real call-site split: fps computed once in
// R_RenderView, consumed per-entity in R_DrawAliasModel) and consumed by ref_gl/gl_mesh.c's
// shadow-draw gate.
qboolean	gl_shadows_auto_active = false;
static float	r_frame_fps = 99.0f;	// retail flt_1006CA74, also used by r_speeds

static void R_UpdateShadowsAutoState (void)
{
	static DWORD	s_last_ms;
	static qboolean	s_have_last = false;
	DWORD	now_ms;
	float	dt, fps;

	now_ms = timeGetTime ();
	if ( !s_have_last )
	{
		s_last_ms = now_ms;
		s_have_last = true;
		// KP-PORT: retail's equivalent (flt_10047B7C) is a zero-initialized BSS global on the
		// very first frame, which produces a huge/degenerate delta and falls into its own
		// fabs(delta)>=2.0 => 99.0 fallback -- replicate that same fallback here rather than
		// guessing a first-frame dt this port has no equivalent global to derive.
		fps = 99.0f;
	}
	else
	{
		dt = (now_ms - s_last_ms) * 0.001f;
		s_last_ms = now_ms;
		if ( fabs(dt) >= 2.0f || dt <= 0 )
			fps = 99.0f;
		else
			fps = 1.0f / dt;
	}
	r_frame_fps = fps;

	if ( !gl_shadows_auto_active )
	{
		if ( fps <= 40.0f )
			return;
		gl_shadows_auto_active = true;
	}
	if ( fps <= 20.0f )
		gl_shadows_auto_active = false;
}

float		v_blend[4];			// final blending color

void GL_Strings_f( void );

//
// view origin
//
vec3_t	vup;
vec3_t	vpn;
vec3_t	vright;
vec3_t	r_origin;

float	r_world_matrix[16];
float	r_base_world_matrix[16];

//
// screen size info
//
refdef_t	r_newrefdef;

int		r_viewcluster, r_viewcluster2, r_oldviewcluster, r_oldviewcluster2;

cvar_t	*r_norefresh;
cvar_t	*r_drawentities;
cvar_t	*r_drawworld;
cvar_t	*r_speeds;
cvar_t	*r_fullbright;
cvar_t	*r_novis;
cvar_t	*r_nocull;
cvar_t	*r_lerpmodels;
cvar_t	*r_lefthand;

cvar_t	*r_lightlevel;	// FIXME: This is a HACK to get the client's light level
cvar_t	*r_painskins;	// Kingpin: pain skin detail (0=off, 1=p2 only, 2=full)

// KP-PORT: retail R_Register (decomp/ref_gl/10010D90_R_Register.c)
// registers these but this port never did at all -- registration-only gap, no renderer
// consumer implemented for most of these yet.
cvar_t	*r_showbbox;
cvar_t	*r_detail_alpha;
cvar_t	*r_detail_scale;
cvar_t	*r_detail_dist;
cvar_t	*r_directional_lighting;	// Kingpin: also registered defensively in client/menu.c and kpgame/G_save.c -- Cvar_Get is idempotent
cvar_t	*gl_reflections;
cvar_t	*gl_specular;
cvar_t	*gl_test_specular;
cvar_t	*gl_test_specpass;	// KP-PORT: retail's unused texture_map 2 pass (1 chrome models, 2 all)
cvar_t	*gl_specular_models;	// KP-PORT: optional model specular (gl_mesh.c KP_VertexSpecular)
cvar_t	*r_sfx_pause;
cvar_t	*r_debug_lighting;
cvar_t	*gl_maxtexsize;
cvar_t	*gl_anisotropy;
cvar_t	*gl_generatemipmap;
cvar_t	*gl_pow2;
cvar_t	*r_hires;
float	r_kpclock;
cvar_t	*burn_enabled;
cvar_t	*burn_r;
cvar_t	*burn_g;
cvar_t	*burn_b;

cvar_t	*gl_nosubimage;
cvar_t	*gl_allow_software;

cvar_t	*gl_vertex_arrays;

cvar_t	*gl_particle_min_size;
cvar_t	*gl_particle_max_size;
cvar_t	*gl_particle_size;
cvar_t	*gl_particle_att_a;
cvar_t	*gl_particle_att_b;
cvar_t	*gl_particle_att_c;

cvar_t	*gl_ext_swapinterval;
cvar_t	*gl_ext_palettedtexture;
cvar_t	*gl_ext_multitexture;
cvar_t	*gl_ext_pointparameters;
cvar_t	*gl_ext_compiled_vertex_array;

cvar_t	*gl_log;
cvar_t	*gl_bitdepth;
cvar_t	*gl_drawbuffer;
cvar_t  *gl_driver;
cvar_t	*gl_lightmap;
cvar_t	*gl_shadows;
cvar_t	*gl_mode;
cvar_t	*gl_dynamic;
cvar_t  *gl_monolightmap;
cvar_t	*gl_modulate;
cvar_t	*gl_nobind;
cvar_t	*gl_round_down;
cvar_t	*gl_picmip;
cvar_t	*gl_skymip;
cvar_t	*gl_showtris;
cvar_t	*gl_ztrick;
cvar_t	*gl_finish;
cvar_t	*gl_clear;
cvar_t	*gl_cull;
cvar_t	*gl_polyblend;
cvar_t	*gl_flashblend;
cvar_t	*gl_playermip;
cvar_t  *gl_saturatelighting;
cvar_t	*gl_swapinterval;
cvar_t	*gl_texturemode;
cvar_t	*gl_lockpvs;

cvar_t	*gl_3dlabs_broken;

cvar_t	*vid_fullscreen;
cvar_t	*vid_gamma;
cvar_t	*vid_ref;

/*
=================
R_CullBox

Returns true if the box is completely outside the frustom
=================
*/
qboolean R_CullBox (vec3_t mins, vec3_t maxs)
{
	int		i;

	if (r_nocull->value)
		return false;

	for (i=0 ; i<4 ; i++)
		if ( BOX_ON_PLANE_SIDE(mins, maxs, &frustum[i]) == 2)
			return true;
	return false;
}


void R_RotateForEntity (entity_t *e)
{
    qglTranslatef (e->origin[0],  e->origin[1],  e->origin[2]);

    qglRotatef (e->angles[1],  0, 0, 1);
    qglRotatef (-e->angles[0],  0, 1, 0);
    qglRotatef (-e->angles[2],  1, 0, 0);
}

/*
=============================================================

  SPRITE MODELS

=============================================================
*/


/*
=================
R_DrawSpriteModel

=================
*/
void R_DrawSpriteModel (entity_t *e)
{
	float alpha = 1.0F;
	vec3_t	point;
	dsprframe_t	*frame;
	float		*up, *right;
	dsprite_t		*psprite;

	// don't even bother culling, because it's just a single
	// polygon without a surface cache

	psprite = (dsprite_t *)currentmodel->extradata;

#if 0
	if (e->frame < 0 || e->frame >= psprite->numframes)
	{
		ri.Con_Printf (PRINT_ALL, "no such sprite frame %i\n", e->frame);
		e->frame = 0;
	}
#endif
	e->frame %= psprite->numframes;

	frame = &psprite->frames[e->frame];

#if 0
	if (psprite->type == SPR_ORIENTED)
	{	// bullet marks on walls
	vec3_t		v_forward, v_right, v_up;

	AngleVectors (currententity->angles, v_forward, v_right, v_up);
		up = v_up;
		right = v_right;
	}
	else
#endif
	{	// normal sprite
		up = vup;
		right = vright;
	}

	// KP-PORT: retail R_DrawSpriteModel 0x1000E880 --
	// RF_FACING / RF_FACINGUP orient the quad by the entity's own angles
	// (RF_FACING also draws both sides), and sprites are always blended
	// with the alpha test off.
	{
		static vec3_t	e_fwd, e_right, e_up;

		if ( e->flags & (RF_FACING | RF_FACINGUP) )
		{
			AngleVectors (e->angles, e_fwd, e_right, e_up);
			up = e_up;
			right = e_right;
		}
	}
	if ( e->flags & RF_FACING )
		qglDisable (GL_CULL_FACE);

	if ( e->flags & RF_TRANSLUCENT )
		alpha = e->alpha;

	qglEnable( GL_BLEND );
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	qglColor4f( 1, 1, 1, alpha );

    GL_Bind(currentmodel->skins[e->frame]->texnum);

	GL_TexEnv( GL_MODULATE );

	qglDisable( GL_ALPHA_TEST );

	qglBegin (GL_QUADS);

	qglTexCoord2f (0, 1);
	VectorMA (e->origin, -frame->origin_y, up, point);
	VectorMA (point, -frame->origin_x, right, point);
	qglVertex3fv (point);

	qglTexCoord2f (0, 0);
	VectorMA (e->origin, frame->height - frame->origin_y, up, point);
	VectorMA (point, -frame->origin_x, right, point);
	qglVertex3fv (point);

	qglTexCoord2f (1, 0);
	VectorMA (e->origin, frame->height - frame->origin_y, up, point);
	VectorMA (point, frame->width - frame->origin_x, right, point);
	qglVertex3fv (point);

	qglTexCoord2f (1, 1);
	VectorMA (e->origin, -frame->origin_y, up, point);
	VectorMA (point, frame->width - frame->origin_x, right, point);
	qglVertex3fv (point);
	
	qglEnd ();

	if ( e->flags & RF_FACING )
		qglEnable (GL_CULL_FACE);
	qglDisable (GL_ALPHA_TEST);
	GL_TexEnv( GL_REPLACE );

	// KP-PORT: retail 0x1000EBE1 keeps Q2's "alpha != 1" test here although
	// it enables blending unconditionally above, so an opaque sprite model
	// leaves GL_BLEND on (the patch does not change it)
	if ( alpha != 1.0F )
		qglDisable( GL_BLEND );

	qglColor4f( 1, 1, 1, 1 );
}

//==================================================================================

/*
=============
R_DrawNullModel
=============
*/
void R_DrawNullModel (void)
{
	vec3_t	shadelight;
	int		i;

	if ( currententity->flags & RF_FULLBRIGHT )
		shadelight[0] = shadelight[1] = shadelight[2] = 1.0F;
	else if ( currententity->flags & RF_DIMLIGHT )	// KP-PORT: retail 0x1000EC20
		shadelight[0] = shadelight[1] = shadelight[2] = 0.6F;
	else
		R_LightPoint (currententity->origin, shadelight);

    qglPushMatrix ();
	R_RotateForEntity (currententity);

	qglDisable (GL_TEXTURE_2D);
	qglColor3fv (shadelight);

	qglBegin (GL_TRIANGLE_FAN);
	qglVertex3f (0, 0, -16);
	for (i=0 ; i<=4 ; i++)
		qglVertex3f (16*cos(i*M_PI/2), 16*sin(i*M_PI/2), 0);
	qglEnd ();

	qglBegin (GL_TRIANGLE_FAN);
	qglVertex3f (0, 0, 16);
	for (i=4 ; i>=0 ; i--)
		qglVertex3f (16*cos(i*M_PI/2), 16*sin(i*M_PI/2), 0);
	qglEnd ();

	qglColor3f (1,1,1);
	qglPopMatrix ();
	qglEnable (GL_TEXTURE_2D);
}

/*
=============
R_DrawEntitiesOnList
=============
*/
/*
=============
R_DrawCollisionBoxes

KP-PORT: NOT in retail. Debug aid for r_showbbox >= 2: draws each
entity's server COLLISION box (decoded from entity_state.solid exactly the way
CL_ClipMoveToEntities decodes it -- x/y = 8*(s&31), z-down = 8*((s>>5)&31),
z-up = 8*((s>>10)&63) - 32, so it has 8-unit precision) as a red wireframe at
the entity origin. Retail's r_showbbox only shows the MDX hit boxes, which
follow the animation; this shows what the physics actually uses.
=============
*/
static void R_DrawCollisionBoxes (void)
{
	int			i, j;
	entity_t	*e;
	vec3_t		mn, mx, c[8];

	if ( r_showbbox->value < 2 )
		return;

	qglDisable( GL_TEXTURE_2D );
	qglColor4f( 1, 0.2f, 0.2f, 1 );
	for ( i = 0; i < r_newrefdef.num_entities; i++ )
	{
		int		s;

		e = &r_newrefdef.entities[i];
		s = e->kp_solid;
		if ( !s || s == 31 || ( e->flags & RF_WEAPONMODEL ) )	// MDX actors are drawn as several parts; each part carries the same box
			continue;
		mx[0] = mx[1] = (float)( 8 * ( s & 31 ) );
		mn[0] = mn[1] = -mx[0];
		mn[2] = (float)( -8 * ( ( s >> 5 ) & 31 ) );
		mx[2] = (float)( 8 * ( ( s >> 10 ) & 63 ) - 32 );
		for ( j = 0; j < 8; j++ )
		{
			c[j][0] = e->origin[0] + ( ( j & 1 ) ? mx[0] : mn[0] );
			c[j][1] = e->origin[1] + ( ( j & 2 ) ? mx[1] : mn[1] );
			c[j][2] = e->origin[2] + ( ( j & 4 ) ? mx[2] : mn[2] );
		}
		qglBegin( GL_LINES );
		for ( j = 0; j < 8; j++ )
		{
			if ( !( j & 1 ) ) { qglVertex3fv( c[j] ); qglVertex3fv( c[j|1] ); }
			if ( !( j & 2 ) ) { qglVertex3fv( c[j] ); qglVertex3fv( c[j|2] ); }
			if ( !( j & 4 ) ) { qglVertex3fv( c[j] ); qglVertex3fv( c[j|4] ); }
		}
		qglEnd();
	}
	qglEnable( GL_TEXTURE_2D );
	qglColor4f( 1, 1, 1, 1 );
}

// PATCH (community patch v1.21p12): the translucent entities, back to front
// (R_DrawEntitiesOnList); they are drawn from R_DrawAlphaSurfaces, among the
// see-through surfaces (MAX_ENTITIES_REF: gl_local.h)
int		*kp_trans_order;	// points at the static sort buffer below
int		kp_num_trans;
byte	kp_trans_done[MAX_ENTITIES_REF];
int		kp_trans_pending;

// PATCH (community patch v1.21p12, "improved effect visibility", report B2
// R_RenderView P:sub_11008FA0 / P:sub_1100872A): when the first translucent
// surface (or brush/MDX translucent entity) is about to be drawn, the effects
// (sprites, beams, particles) are drawn once, under it; the translucent
// pixels then mark the stencil with 2 and write depth, and afterwards the
// effects are drawn a second time on the marked pixels only, where the depth
// test keeps just the parts in front of the glass. The second pass is dimmed
// by the average translucent alpha so they are not twice as bright.
int		kp_fx_stage;
float	kp_fx_alphasum;
int		kp_fx_count;
float	kp_fx_avg = 0.66f;
static float	kp_fx_avg2 = 1.0f;		// avg / 0.66 (P:0x11060A3C)
static int		kp_fx_K = 255;			// (int)(avg / 0.66 * 255) (P:0x1106AF64)

void R_DrawEntitiesOnList (void)
{
	int		i;

	kp_num_trans = 0;		// PATCH: nothing deferred unless sorted below
	kp_trans_pending = 0;

	if (!r_drawentities->value)
		return;

	R_UpdateSfxTicks ();	// KP-PORT: retail 0x1000ED90 prologue

	// KP-PORT: retail's decompiled R_DrawEntitiesOnList
	// (ref_gl.dll @ 0x1000ED90) unconditionally forces qglDepthMask(1) here, before
	// touching a single entity, rather than assuming depth-write state is already
	// enabled left over from whatever ran earlier this frame. Our port previously had
	// no such reset -- it only ever set qglDepthMask(0)/(1) around its own second
	// (translucent) pass below, silently trusting every other GL_BLENDLIGHTMAPS/
	// R_DrawBeam/etc. disable-then-restore pair elsewhere in the frame to have run to
	// completion. Any future early-return added to one of those paired blocks (or a
	// stray depth-mask-disabling 2D/HUD draw) would silently leave every opaque
	// entity this frame -- including MDX characters -- drawn with depth WRITES off,
	// which reads exactly like intermittent z-fighting/flicker against nearby
	// geometry. Restoring retail's explicit reset closes that gap defensively.
	qglDepthMask (1);

	R_DrawCollisionBoxes ();	// KP-PORT: r_showbbox 2 debug aid

	// draw non-transparent first
	for (i=0 ; i<r_newrefdef.num_entities ; i++)
	{
		currententity = &r_newrefdef.entities[i];
		// KP-PORT: retail R_DrawEntitiesOnList 0x1000ED90 flags
		// every entity whose model's skins[0] has an alpha channel with
		// RF_REFL_MAP; such entities are drawn here (env pass, then the
		// skin blended on top) even when RF_TRANSLUCENT is set.
		// (alias models only: retail would also flag sprite models, then skip
		// them in both passes -- a quirk not reproduced)
		if (currententity->model && currententity->model->type == mod_alias
			&& !(currententity->flags & RF_BEAM))
		{
			image_t	*s0 = currententity->model->skins[0];

			if (!s0 && currententity->model->num_actor_skins > 0)
				s0 = currententity->model->actor_skins[0];
			if (s0 && s0->has_alpha)
				currententity->flags |= RF_REFL_MAP;
		}
		// PATCH (community patch v1.21p12, 0x1000EF2D jne->jmp): translucent
		// RF_REFL_MAP entities are no longer drawn in the opaque pass either;
		// they go to the sorted translucent pass below with everything else.
		if (currententity->flags & RF_TRANSLUCENT)
			continue;	// solid
		// KP-PORT (RF2_ alpha-channel wiring): retail's decompiled
		// R_DrawEntitiesOnList (ref_gl.dll @ 0x1000ED90) also defers any entity
		// whose renderfx2 (RF2_ flags) has RF2_SURF_ALPHA or RF2_PASSALPHA set
		// to the second/translucent pass -- entity->renderfx here carries
		// Kingpin's renderfx2 bits (see client/cl_ents.c, "ent.renderfx =
		// renderfx2;"). This port never checked renderfx2 at all, so
		// func_door/func_train (etc.) brush models spawned with the
		// SURF2_ALPHA spawnflag drew in the opaque pass with no blending set
		// up -- their real per-pixel TGA alpha channel was silently ignored
		// and any "transparent" area painted black in the source art
		// rendered as solid opaque black.
		if (currententity->renderfx & (RF2_SURF_ALPHA|RF2_PASSALPHA))
			continue;	// deferred to the translucent pass below


		if ( currententity->flags & RF_BEAM )
		{
			R_DrawBeam( currententity );
		}
		else
		{
			currentmodel = currententity->model;
			if (!currentmodel)
			{
				R_DrawNullModel ();
				continue;
			}
			switch (currentmodel->type)
			{
			case mod_alias:
				if (currententity->flags & RF_REFL_MAP)
					R_DrawAliasModel (currententity, 1);
				R_DrawAliasModel (currententity, 0);
				// KP-PORT: retail's unused specular pass (texture_map 2), as an option
				if (gl_test_specpass->value
					&& (gl_test_specpass->value >= 2 || (currententity->flags & RF_REFL_MAP)))
					R_DrawAliasModel (currententity, 2);
				break;
			case mod_brush:
				R_DrawBrushModel (currententity);
				break;
			case mod_sprite:
				// KP-PORT: retail never draws sprite models in the
				// opaque pass (it marks them drawn and skips them)
				break;
			default:
				ri.Sys_Error (ERR_DROP, "Bad modeltype");
				break;
			}
		}
	}

	// draw transparent entities
	// PATCH (community patch v1.21p12, P:sub_1100A6B8 at 0x1000EFFF): fix for
	// "semi-transparent entities may be drawn in an incorrect order" -- the
	// translucent entities are drawn back to front, by the squared distance
	// from the view to the centre of their model bounds.
	{
		static int		order[MAX_ENTITIES_REF];
		static float	dist[MAX_ENTITIES_REF];
		int		n = 0, j, k;

		for (i=0 ; i<r_newrefdef.num_entities && n < MAX_ENTITIES_REF ; i++)
		{
			entity_t	*e = &r_newrefdef.entities[i];
			vec3_t		c;

			if (!(e->renderfx & (RF2_SURF_ALPHA|RF2_PASSALPHA)) && !(e->flags & RF_TRANSLUCENT))
				continue;	// solid, drawn above
			VectorSubtract (e->origin, r_newrefdef.vieworg, c);
			if (e->model && !(e->flags & RF_BEAM))
			{
				c[0] += (e->model->mins[0] + e->model->maxs[0]) * 0.5f;
				c[1] += (e->model->mins[1] + e->model->maxs[1]) * 0.5f;
				c[2] += (e->model->mins[2] + e->model->maxs[2]) * 0.5f;
			}
			// insertion sort, farthest first, stable for equal distances
			dist[n] = DotProduct (c, c);
			for (j = n; j > 0 && dist[j-1] < dist[n]; j--)
				;
			for (k = n; k > j; k--)
				order[k] = order[k-1];
			{
				float d = dist[n];
				for (k = n; k > j; k--)
					dist[k] = dist[k-1];
				dist[j] = d;
			}
			order[j] = i;
			n++;
		}
		kp_trans_order = order;
		kp_num_trans = n;
	}
	// PATCH (community patch v1.21p12, P:sub_1100A6B8): the translucent
	// entities are not drawn here any more. Beams are drawn with the effects
	// (additive, R_DrawEffects); everything else from R_DrawAlphaSurfaces,
	// interleaved with the see-through surfaces.
	kp_trans_pending = 0;
	for (i=0 ; i<kp_num_trans ; i++)
	{
		kp_trans_done[i] = 0;
		if (!(r_newrefdef.entities[kp_trans_order[i]].flags & RF_BEAM))
			kp_trans_pending++;
	}
}

/*
=============
R_DrawTransEntity

PATCH (community patch v1.21p12, P:sub_11008800): one deferred translucent
entity (slot in kp_trans_order). A brush entity, or an alias model without
a shell, counts as "glass" for the effect pass. Brush entities are
alpha-tested at 0.03 and, like alias models, keep writing depth; the other
kinds do not write depth.
=============
*/
void R_DrawTransEntity (int slot)
{
	entity_t	*e = &r_newrefdef.entities[kp_trans_order[slot]];
	int			type = e->model ? e->model->type : mod_bad;

	if (kp_trans_done[slot])
		return;
	kp_trans_done[slot] = 1;
	if (!(e->flags & RF_BEAM) && kp_trans_pending > 0)
		kp_trans_pending--;

	if (type == mod_brush
		|| (type == mod_alias && !(e->flags & (RF_SHELL_RED|RF_SHELL_GREEN|RF_SHELL_BLUE))))
		R_BeginEffectStage1 ();

	if (type == mod_brush)
	{
		qglEnable (GL_ALPHA_TEST);
		qglAlphaFunc (GL_GREATER, 0.03f);
		qglDepthMask (1);
	}
	else if (type == mod_alias)
		qglDepthMask (1);
	else
		qglDepthMask (0);

	currententity = e;
	kp_drawing_trans = true;
	if ( currententity->flags & RF_BEAM )
	{
		R_DrawBeam( currententity );
	}
	else
	{
		currentmodel = currententity->model;

		if (!currentmodel)
			R_DrawNullModel ();
		else switch (currentmodel->type)
		{
		case mod_alias:
			if (currententity->flags & RF_REFL_MAP)
				R_DrawAliasModel (currententity, 1);	// PATCH: env pass now here
			R_DrawAliasModel (currententity, 0);
			if (gl_test_specpass->value
				&& (gl_test_specpass->value >= 2 || (currententity->flags & RF_REFL_MAP)))
				R_DrawAliasModel (currententity, 2);	// KP-PORT: retail's unused specular pass
			break;
		case mod_brush:
			R_DrawBrushModel (currententity);
			break;
		case mod_sprite:
			R_DrawSpriteModel (currententity);
			break;
		default:
			ri.Sys_Error (ERR_DROP, "Bad modeltype");
			break;
		}
	}
	kp_drawing_trans = false;

	if (type == mod_brush)
	{
		qglDisable (GL_ALPHA_TEST);
		qglAlphaFunc (GL_GREATER, 0.666f);
	}
	qglDepthMask (1);
}

/*
=============
R_BeginEffectStage1

PATCH (community patch v1.21p12, P:sub_1100872A)
=============
*/
void R_BeginEffectStage1 (void)
{
	if (kp_fx_stage || !gl_state.stencil_bits || (r_newrefdef.rdflags & RDF_NOWORLDMODELALPHA))
		return;

	kp_fx_alphasum = 0;
	kp_fx_count = 0;
	kp_fx_stage = 1;

	// effects behind the first translucent surface are drawn now, so the
	// surface blends over them
	qglLoadMatrixf (r_world_matrix);
	R_DrawEffects ();
	qglLoadMatrixf (r_world_matrix);

	qglEnable (GL_STENCIL_TEST);
	qglStencilFunc (GL_ALWAYS, 2, ~0);
	qglStencilOp (GL_KEEP, GL_KEEP, GL_REPLACE);
	qglDepthMask (1);
	qglEnable (GL_BLEND);
	GL_SelectTexture (GL_TEXTURE0);
	GL_TexEnv (GL_MODULATE);
}

/*
=============
KP_DrawEffectBeams

PATCH (community patch v1.21p12, P:sub_1100A4AF): translucent beams are drawn
additively with the effects -- the fix for "laser beams are sometimes black".
In the second effect pass they are dimmed by the average translucent alpha.
=============
*/
static void KP_DrawEffectBeams (void)
{
	int			i;
	entity_t	*e, tmp;

	if (!r_drawentities->value)
		return;
	for (i = 0; i < kp_num_trans; i++)
	{
		e = &r_newrefdef.entities[kp_trans_order[i]];
		if (!(e->flags & RF_BEAM))
			continue;
		qglBlendFunc (GL_SRC_ALPHA, GL_ONE);
		if (kp_fx_stage == 2)
		{
			tmp = *e;
			tmp.alpha *= kp_fx_avg;
			R_DrawBeam (&tmp);
		}
		else
			R_DrawBeam (e);
		qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}
}

/*
=============
R_DrawEffects

Retail R_RenderView: GL_DrawRenderSprites, then R_DrawParticlesAndFlares
(0x1000FEB0: particles, sprite particles, droplets) -- with the patch's
beams in front of the particles.
=============
*/
void R_DrawParticles (void);

void R_DrawEffects (void)
{
	GL_DrawRenderSprites ();	// retail 0x1000E720

	KP_DrawEffectBeams ();		// PATCH

	// retail R_DrawParticlesAndFlares 0x1000FEB0: particles, sprite
	// particles, then the droplet passes
	R_DrawParticles ();
	GL_DrawDropletDots ( r_newrefdef.num_droplets, r_newrefdef.droplets );		// retail 0x1000F980
	GL_DrawDropletSprites ( r_newrefdef.num_droplets, r_newrefdef.droplets );	// retail 0x1000FB70
}

/*
** KP_ParticleRamp
**
** KP-PORT: retail sub_1000F100's hard-coded colour ramps for
** particle types 50/51/52, read straight out of ref_gl.dll's .data at
** 0x1003432C..0x100343A0. Each ramp runs start -> mid -> end as the particle's
** alpha falls from 1 through `thresh` to 0:
**   50  spark        white (255,255,255) -> yellow (255,255,144) -> orange (255,135,0), thresh 0.25
**   51  blue spark   white -> (180,180,255) -> (0,0,128), thresh 0.5, shrinks as it fades
**   52  ember        (244,244,244) -> (215,173,63) -> (80,11,0), thresh 0.5, drawn 2x size
** Returns the size multiplier; writes RGB into color[0..2] (alpha untouched).
*/
static const float kp_ramp[3][10] =
{	// Rstart Rmid Rend  Gstart Gmid Gend  Bstart Bmid Bend  thresh
	{ 255, 255, 255,   255, 255, 135,   255, 144,   0,   0.25f },
	{ 255, 180,   0,   255, 180,   0,   255, 255, 128,   0.5f  },
	{ 244, 215,  80,   244, 173,  11,   244,  63,   0,   0.5f  },
};

static float KP_ParticleRamp (int type, float alpha, byte *color)
{
	const float	*r;
	float		v, scale = 1.0f;
	int			k;

	if (type < 50 || type > 52)
		return 1.0f;
	r = kp_ramp[type - 50];

	if (alpha < r[9])
	{
		v = 1.0f - alpha / r[9];
		for (k = 0; k < 3; k++)
			color[k] = (byte)(int)(r[k*3+1] - (r[k*3+1] - r[k*3+2]) * v);
		if (type == 51)
			scale = 3.0f - 4.0f * alpha;
	}
	else
	{
		v = (alpha - r[9]) / (1.0f - r[9]);
		for (k = 0; k < 3; k++)
			color[k] = (byte)(int)((r[k*3] - r[k*3+1]) * v + r[k*3+1]);
	}

	if (type == 51)
		scale *= 0.75f;
	else if (type == 52)
		scale *= 2.0f;
	return scale;
}

/*
** GL_DrawParticles
**
** KP-PORT: retail sub_1000F100. Differences from stock Q2,
** all ported: only type 0 and types >= 50 are drawn here (1..49 are sprite
** quads, see GL_DrawSpriteParticles); types 50..52 take their colour from
** KP_ParticleRamp; and the distance scale-up is 0.002 per unit, not Q2's 0.004.
*/
void GL_DrawParticles( int num_particles, const particle_t particles[], const unsigned colortable[768] )
{
	const particle_t *p;
	int				i;
	vec3_t			up, right;
	float			scale;
	byte			color[4];

    GL_Bind(r_particletexture->texnum);
	qglDepthMask( GL_FALSE );		// no z buffering
	qglEnable( GL_BLEND );
	GL_TexEnv( GL_MODULATE );
	qglBegin( GL_TRIANGLES );

	VectorScale (vup, 1.5, up);
	VectorScale (vright, 1.5, right);

	for ( p = particles, i=0 ; i < num_particles ; i++,p++)
	{
		if ( p->type && p->type < 50 )
			continue;

		// hack a scale up to keep particles from disapearing
		scale = ( p->origin[0] - r_origin[0] ) * vpn[0] + 
			    ( p->origin[1] - r_origin[1] ) * vpn[1] +
			    ( p->origin[2] - r_origin[2] ) * vpn[2];

		if (scale < 20)
			scale = 1;
		else
			scale = 1 + scale * 0.002;

		*(int *)color = colortable[p->color];
		color[3] = p->alpha*255;
		scale *= KP_ParticleRamp( p->type, p->alpha, color );

		// PATCH (community patch v1.21p12, P:sub_11008F6F): the second effect
		// pass is dimmed by the average translucent alpha
		if ( kp_fx_stage == 2 )
			color[3] = (byte)( ( color[3] * ( color[3] + kp_fx_K ) ) >> 9 );

		qglColor4ubv( color );

		qglTexCoord2f( 0.0625, 0.0625 );
		qglVertex3fv( p->origin );

		qglTexCoord2f( 1.0625, 0.0625 );
		qglVertex3f( p->origin[0] + up[0]*scale, 
			         p->origin[1] + up[1]*scale, 
					 p->origin[2] + up[2]*scale);

		qglTexCoord2f( 0.0625, 1.0625 );
		qglVertex3f( p->origin[0] + right[0]*scale, 
			         p->origin[1] + right[1]*scale, 
					 p->origin[2] + right[2]*scale);
	}

	qglEnd ();
	qglDisable( GL_BLEND );
	qglColor4f( 1,1,1,1 );
	qglDepthMask( 1 );		// back to normal Z buffering
	GL_TexEnv( GL_REPLACE );
}

/*
** GL_DrawSpriteParticles
**
** KP-PORT: retail sub_1000F630, the second particle pass,
** previously missing entirely. Particles of type 1..49 are drawn as textured
** quads using kp_sprites[type]:
**   type 5 (blood pool, bld_pl.tga): 24x24 half-extent, grows from 0 over the
**          first 4 seconds of its REAL spawn time (p->time, see
**          CL_TypedParticles), laid flat on the floor, drawn at 50% grey,
**          alpha 1.
**   type 7 (bld_dr.tga): 0.5 half-extent, white at the particle's alpha.
**   other: 8.0 half-extent, white at the particle's alpha.
** Retail quirk kept on purpose: the floor-aligned basis for type 5 is written
** into the loop's own up/right vectors, so every sprite particle AFTER the
** first blood pool in the list is also drawn flat.
*/
void GL_DrawSpriteParticles( int num_particles, const particle_t particles[] )
{
	const particle_t	*p;
	int					i;
	vec3_t				up, right, corner;
	float				w, h, age;

	VectorCopy( vup, up );
	VectorCopy( vright, right );

	qglDepthMask( GL_FALSE );
	qglDisable( GL_BLEND );
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	qglEnable( GL_BLEND );

	for ( p = particles, i = 0; i < num_particles; i++, p++ )
	{
		if ( !p->type || p->type >= 50 || !kp_sprites[p->type] )
			continue;

		if ( p->type == 5 )
		{
			w = h = 24.0f;
			// retail 0x1000F72B ages the pool against ref_gl's own clock
			// (Sys_Milliseconds, the sprite clock) while the client gives its
			// cl.time at spawn: different bases, so the age is seconds to over
			// a minute from the first frame and retail pools appear at full
			// size (the 4 s growth below is practically never seen). kpgame
			// never sends TE_BLOOD_POOL (commented out in G_combat.c).
			age = r_kpclock - (float)p->time * 0.001f;
			if ( age < 4.0f )
				w = h = age * 0.25f * 24.0f;
			// Kingpin AngleVectors(90, 0, 0): right = (0,-1,0), up = (1,0,0)
			VectorSet( right, 0, -1, 0 );
			VectorSet( up, 1, 0, 0 );
			qglColor4f( 0.5f, 0.5f, 0.5f, 1.0f );
		}
		else
		{
			w = h = ( p->type == 7 ) ? 0.5f : 8.0f;
			qglColor4f( 1.0f, 1.0f, 1.0f, p->alpha );
		}

		GL_Bind( kp_sprites[p->type]->texnum );
		GL_TexEnv( GL_MODULATE );

		qglBegin( GL_QUADS );
		qglTexCoord2f( 1, 0 );
		VectorMA( p->origin, -w, up, corner );	VectorMA( corner, -h, right, corner );	qglVertex3fv( corner );
		qglTexCoord2f( 1, 1 );
		VectorMA( p->origin,  w, up, corner );	VectorMA( corner, -h, right, corner );	qglVertex3fv( corner );
		qglTexCoord2f( 0, 1 );
		VectorMA( p->origin,  w, up, corner );	VectorMA( corner,  h, right, corner );	qglVertex3fv( corner );
		qglTexCoord2f( 0, 0 );
		VectorMA( p->origin, -w, up, corner );	VectorMA( corner,  h, right, corner );	qglVertex3fv( corner );
		qglEnd();
	}

	GL_TexEnv( GL_REPLACE );
	qglDisable( GL_BLEND );
	qglColor4f( 1, 1, 1, 1 );
	qglDepthMask( GL_TRUE );
}

/*
** GL_DrawDropletSprites
**
** KP-PORT: retail ref_gl 0x1000FB70, the last pass of R_DrawParticlesAndFlares
** 0x1000FEB0, run over the droplet array after GL_DrawDropletDots. Elements
** with type 0 are skipped; the others are drawn as one GL_QUADS sprite each from
** kp_sprites[type] with colour (1,1,1,alpha) and GL_MODULATE: type 21 at 1.0
** units and types 124..127 at 6.0, both with GL_CULL_FACE off and the axes taken
** from AngleVectors(currententity->angles), any other type at 8.0 facing the
** camera (vup/vright). Blend SRC_ALPHA/ONE_MINUS_SRC_ALPHA, no depth writes;
** culling is re-enabled once after the loop, as retail does.
**
** Retail's rain and snow never set a type, so this pass draws nothing in
** retail. The client's cl_rainfx option (client/kp_stubs.c) restores the
** unused rain types: 21 (sprites/rain.tga) for falling drops and 124..127
** (splash1..4.tga) for splashes. For those the port does not use retail's
** axes from currententity (whatever entity was drawn last) or its 2-unit rain
** quad: types 21 and 124..127 stand upright (world up, the horizontal part
** of vright), rain is 2 x 8 units scaled with distance like the dots, and a
** splash is retail's 12 x 12 units standing on its floor. The texture
** coordinates are retail's (the splash crown at the bottom).
*/
void GL_DrawDropletSprites( int num, const kp_droplet_t drops[] )
{
	int						i;
	const kp_droplet_t		*bb;
	vec3_t					up, right;
	vec3_t					corner, org;
	float					wsize, hsize;

	if ( num <= 0 )
		return;

	qglDepthMask( GL_FALSE );
	qglDisable( GL_BLEND );
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	qglEnable( GL_BLEND );

	for ( i = 0, bb = drops; i < num; i++, bb++ )
	{
		if ( !bb->type )
			continue;		// type 0: a dot, drawn by GL_DrawDropletDots

		if ( bb->type < 0 || bb->type >= 256 || !kp_sprites[bb->type] )
			continue;		// KP-PORT: bounds/NULL check retail doesn't have

		VectorCopy( vright, right );
		VectorCopy( vup, up );
		VectorCopy( bb->origin, org );
		wsize = hsize = 8.0;

		if ( bb->type == 21 || ( bb->type >= 124 && bb->type <= 127 ) )
		{
			qglDisable( GL_CULL_FACE );
			qglColor4f( 1.0, 1.0, 1.0, bb->alpha );
			// KP-PORT: upright sprite (see the comment above)
			VectorSet( up, 0, 0, 1 );
			right[2] = 0;
			if ( VectorNormalize( right ) < 0.001f )
				VectorSet( right, 1, 0, 0 );
			if ( bb->type == 21 )
			{
				float	scale = ( org[0] - r_origin[0] ) * vpn[0] +
								( org[1] - r_origin[1] ) * vpn[1] +
								( org[2] - r_origin[2] ) * vpn[2];

				scale = ( scale < 20 ) ? 1 : 1 + scale * 0.004f;	// as GL_DrawDropletDots
				hsize = 4.0f * scale;	// retail 1.0
				wsize = 1.0f * scale;	// retail 1.0
			}
			else
			{
				hsize = wsize = 6.0;	// retail
				org[2] += 5.0f;			// crown on the floor
			}
		}
		else
			qglColor4f( 1.0, 1.0, 1.0, bb->alpha );

		GL_Bind( kp_sprites[bb->type]->texnum );
		GL_TexEnv( GL_MODULATE );

		qglBegin( GL_QUADS );

		qglTexCoord2f( 1.0, 0.0 );
		VectorMA( org, -hsize, up, corner );
		VectorMA( corner, -wsize, right, corner );
		qglVertex3fv( corner );

		qglTexCoord2f( 1.0, 1.0 );
		VectorMA( org, hsize, up, corner );
		VectorMA( corner, -wsize, right, corner );
		qglVertex3fv( corner );

		qglTexCoord2f( 0.0, 1.0 );
		VectorMA( org, hsize, up, corner );
		VectorMA( corner, wsize, right, corner );
		qglVertex3fv( corner );

		qglTexCoord2f( 0.0, 0.0 );
		VectorMA( org, -hsize, up, corner );
		VectorMA( corner, wsize, right, corner );
		qglVertex3fv( corner );

		qglEnd();
	}

	GL_TexEnv( GL_REPLACE );
	qglDisable( GL_BLEND );
	qglColor4f( 1.0, 1.0, 1.0, 1.0 );
	qglEnable( GL_CULL_FACE );		// once, after the loop, as retail
	qglDepthMask( GL_TRUE );
}

/*
** GL_DrawDropletDots
**
** KP-PORT: retail ref_gl 0x1000F980, the third pass of R_DrawParticlesAndFlares
** 0x1000FEB0. Every droplet with type 0 -- all of retail's rain and snow -- is
** drawn as a stock-Q2-style particle triangle (r_particletexture, 1.5 units,
** times 1 + dist*0.004 past 20 units) in flat 0.5 grey with the droplet's alpha;
** the droplet's palette colour is not used. Typed elements are left to
** GL_DrawDropletSprites (0x1000FB70), which runs next. (IDA's decompile of this
** function lost track of the stack around the stdcall qgl calls; the
** disassembly reads cleanly.)
*/
void GL_DrawDropletDots( int num, const kp_droplet_t drops[] )
{
	int						i;
	const kp_droplet_t		*d;
	vec3_t					up, right;
	float					scale;

	if ( num <= 0 )
		return;

	GL_Bind( r_particletexture->texnum );
	qglDepthMask( GL_FALSE );
	qglEnable( GL_BLEND );
	GL_TexEnv( GL_MODULATE );
	qglBegin( GL_TRIANGLES );

	VectorScale( vup, 1.5, up );
	VectorScale( vright, 1.5, right );

	for ( i = 0, d = drops; i < num; i++, d++ )
	{
		if ( d->type )
			continue;

		scale = ( d->origin[0] - r_origin[0] ) * vpn[0] +
				( d->origin[1] - r_origin[1] ) * vpn[1] +
				( d->origin[2] - r_origin[2] ) * vpn[2];
		if ( scale < 20 )
			scale = 1;
		else
			scale = 1 + scale * 0.004;

		qglColor4f( 0.5, 0.5, 0.5, d->alpha );

		qglTexCoord2f( 0.0625, 0.0625 );
		qglVertex3fv( d->origin );

		qglTexCoord2f( 1.0625, 0.0625 );
		qglVertex3f( d->origin[0] + up[0]*scale,
					 d->origin[1] + up[1]*scale,
					 d->origin[2] + up[2]*scale );

		qglTexCoord2f( 0.0625, 1.0625 );
		qglVertex3f( d->origin[0] + right[0]*scale,
					 d->origin[1] + right[1]*scale,
					 d->origin[2] + right[2]*scale );
	}

	qglEnd();
	qglDisable( GL_BLEND );
	qglColor4f( 1, 1, 1, 1 );
	qglDepthMask( GL_TRUE );
	GL_TexEnv( GL_REPLACE );
}

/*
** kp_render_sprite_t / R_SpawnSprite / GL_DrawRenderSprites
**
** KP-PORT (RefAPI sprite/decal spawner wiring): the real
** implementation behind retail's client-side `dword_48269C` global function pointer,
** identified as ref_gl.dll's sub_1000D980 (decomp/ref_gl/
** 1000D980_sub_1000D980.c), exported through GetRefAPI (decomp/ref_gl/
** 100124A0_GetRefAPI.c) as the LAST field of refexport_t -- see client/ref.h's
** refexport_t.SpawnSprite comment for the full struct-position evidence.
**
** UNLIKE refdef_t's droplets and burns
** -- both PER-FRAME snapshot arrays the CLIENT rebuilds
** every frame in refdef_t -- this is a PERSISTENT, ref_gl-INTERNAL object system:
** the client calls re.SpawnSprite(...) once per spawn event (e.g. once per blood
** droplet), and ref_gl itself owns a malloc'd linked list of active sprite/decal
** nodes, one list per kp_sprites[] type index (retail: `dword_1006BD00[256]`, a
** global array of list heads, memset 0 once in GetRefAPI and walked/rebuilt by
** RegisterSprites -- decomp/ref_gl/10015DC0_RegisterSprites.c, confirmed via its own
** `for (j = dword_1006BD00[i]; j; ...) sub_1000D2E0(j);` per-type teardown loop).
**
** Real retail call graph, decompile-confirmed:
**   - sub_1000D980 (spawn, called via dword_48269C from client code) -- de-duplicates
**     against an existing same-type node within a merge radius (skips the spawn
**     entirely if found and still "alive"), enforces a population cap per type
**     (200 for type==1, 400 for type==0, decompile-literal), else mallocs a new
**     124-byte node and links it at the head of dword_1006BD00[type].
**   - sub_1000E720 (ref_gl.dll @ 0x1000E720), called from R_RenderView right after
**     R_DrawAlphaSurfaces() and before the particle/droplet pass (sub_1000FEB0) --
**     decomp/ref_gl/100109D0_R_RenderView.c confirms this exact order -- walks every
**     one of the 256 lists, and per node calls sub_1000DC30 (age/expire + the real
**     draw, a complex ~2.6KB function with 4x4 texture-atlas UV selection, growth/
**     fade-lifetime math and rotation) and sub_1000D2E0 (free) once a node expires.
**
** GL_DrawRenderSprites below ports sub_1000DC30: the age/expire/free lifecycle,
** the size/alpha lerps (radius->p11, p12->p13), gravity (flags&1), stored-basis
** orientation (flags&2), world-up billboards (flags&0x20), depth-range hack
** (flags&0x10), distance gate (flags&0x400), the 4x4 flipbook atlas for types
** 110/111/116, the mirror flip, per-node colour and blend mode. What is left out is
** dead in retail too: the r_sfx_pause freeze (debug cvar) and the special geometry
** of types 120/121/123, which nothing spawns.
*/
typedef struct kp_render_sprite_s
{
	int							type;			// kp_sprites[] index -- sub_1000D980's a1
	int							flags;			// a2 (bit 2 = has orientation/dir; bit 0x40 =
												// alternate orientation mode; bit 4 = no random
												// mirror flip -- decompile-confirmed bit tests)
	vec3_t						origin;			// a3
	vec3_t						dir;			// a4 (direction/offset, NOT always a unit normal --
												// e.g. blood passes a randomized per-particle
												// scatter offset, not a surface normal)
	float						life;			// a6 -- offset+44 in the decompile; a value of
												// exactly 0.0099999998f (compiled 0.01f) is a
												// decompile-confirmed sentinel meaning "auto"
	float						begin_val;		// a7
	float						end_val;		// a8
	float						color;			// a9 -- see refexport_t.SpawnSprite comment: IDA
												// types this "int" from sub_1000D980 alone, but
												// the real consumer (sub_1000DC30, Block[14])
												// treats it with float math (fabs()) -- kept float
	float						radius;			// a10 -- merge-distance radius AND (per real call
												// sites, e.g. blood) reused by the caller as a
												// size/scale value
	int							p11, p12, p13;	// a11-a13 -- float bit patterns (see
												// KP_SpriteSizeParam): end sizeA, start/end sizeB
	int							mirror;			// rand()&1 unless (flags&4), decompile-confirmed
	float						spawntime;		// KP-PORT: rolling "last updated" timestamp -- maps
												// to sub_1000DC30's Block[22] (offset+88), which is
												// re-stamped to dword_1006C9B8 every visit and used
												// to compute a per-call time DELTA (current - this),
												// NOT "time since spawn" directly -- initialized to
												// spawn time, matching retail's own initial stamp
	float						age;			// accumulated age, retail Block[21] (offset+84) --
												// starts 0.0, incremented each visit by the delta
												// computed from `spawntime` above (decompile-confirmed:
												// `v53 = now - Block[22]; Block[21] += v53;`)
	qboolean					dontdraw;		// retail Block[10] (offset+40, "not due until" gate,
												// `Block[10] > now` -> free) -- sub_1000D980 itself
												// always stamps this to "now" at spawn (same as
												// `spawntime` above), so the gate is decompile-
												// confirmed to never actually fire for any node this
												// function creates; kept here, always false, purely
												// for structural fidelity to sub_1000DC30's real gate
	float						fall;			// KP-PORT: retail Block[9], the flags & 1
												// fall accumulator (+= dt*100 per visit), 0 at spawn
	float						birthtime;		// KP-PORT: retail Block[10], the
													// real spawn time (never re-stamped). Needed for
													// type 5's first-4-seconds growth below.
	vec3_t						axis_r;			// KP-PORT: retail Block[23..25].
	vec3_t						axis_u;			// retail Block[26..28]. Written by the spawner only
													// when (flags & 2); sub_1000DC30 then orients the
													// quad off these two instead of the camera basis
													// (decompile: if (v19 & 2) { v20 = Block+23;
													// v21 = Block+26; }). This is what makes decals
													// (TE_SURFACE_SPRITE_ENTITY, flags==2) lie FLAT on
													// the surface they were spawned against.
	struct kp_render_sprite_s	*next;
	struct kp_render_sprite_s	*prev;
} kp_render_sprite_t;

static kp_render_sprite_t *kp_render_sprite_lists[256];

/*
================
R_FreeRenderSprite

KP-PORT: retail sub_1000D2E0 (decomp/ref_gl/1000D2E0_sub_1000D2E0.c) -- unlinks a node
from its per-type doubly-linked list (fixing up the list head if it was first, or the
previous node's `next` if not) and frees it.
================
*/
static void R_FreeRenderSprite (kp_render_sprite_t *node)
{
	if ( node->prev )
		node->prev->next = node->next;
	else
		kp_render_sprite_lists[node->type] = node->next;

	if ( node->next )
		node->next->prev = node->prev;

	free( node );
}

/*
================
R_FreeAllRenderSprites

KP-PORT: retail RegisterSprites (decomp/ref_gl/10015DC0_RegisterSprites.c) frees every
existing dword_1006BD00[i] list, per type, before rebuilding the sprites[] texture
table -- called from R_RegisterSprites (kp_fog.c) for the same reason: a level/
registration change can invalidate kp_sprites[] pointers these nodes hold indirectly
(via type -> kp_sprites[type]), so stale nodes must not survive across it.
================
*/
void R_FreeAllRenderSprites (void)
{
	int	i;

	for ( i = 0; i < 256; i++ )
	{
		while ( kp_render_sprite_lists[i] )
			R_FreeRenderSprite( kp_render_sprite_lists[i] );
	}
}

/*
================
R_SpawnSprite

KP-PORT: line-for-line port of retail's sub_1000D980
(decomp/ref_gl/1000D980_sub_1000D980.c) -- the real function behind dword_48269C /
refexport_t.SpawnSprite. See the block comment above kp_render_sprite_t for the full
evidence trail and honest field-meaning caveats (a5 unused, a9 float-not-int).

Gate/de-dup logic (decompile-confirmed): if (flags & 2) is set (has a direction/
orientation) AND radius > 2.0 AND type isn't one of a handful of excluded values
(122, 23, 24, 25, 120 -- decompile-literal, purpose not further identified) AND an
existing list for this type is non-empty, walk that list looking for a same-type node
within (radius + existing.radius) * 0.125 world units of the new origin. If one is
found that's still "alive" (life > 0.01), the spawn is silently dropped (no new node,
existing node untouched) -- this is retail's real de-duplication behavior, not a bug
in this port. While walking, retail also opportunistically expires the *oldest*
same-type node once population exceeds a per-type cap (200 for type==1, 400 for
type==0, decompile-literal magic numbers) by zeroing its life -- ported faithfully
below (GL_DrawRenderSprites' age/expire pass will free it on its next visit).
================
*/
void R_SpawnSprite (int type, int flags, vec3_t org, vec3_t dir, int unused_a5,
					float life, float begin_val, float end_val, float color, float radius,
					int p11, int p12, int p13)
{
	kp_render_sprite_t	*node, *oldest_type1, *oldest_type0;
	int					count_type1, count_type0;

	(void)unused_a5;	// KP-PORT: decompile-confirmed unused (see struct comment)

	if ( type < 0 || type >= 256 )
		return;			// KP-PORT: defensive bounds check, not present in the decompile
						// (retail trusts its own callers) -- this port's callers aren't
						// decompile-verified to always stay in range

	oldest_type1 = NULL;
	oldest_type0 = NULL;
	count_type1 = 0;
	count_type0 = 0;

	if ( (flags & 2) != 0 && radius > 2.0f
		&& type != 122 && type != 23 && type != 24 && type != 25 && type != 120
		&& kp_render_sprite_lists[type] != NULL )
	{
		qboolean	merged = false;
		kp_render_sprite_t	*n2;

		for ( n2 = kp_render_sprite_lists[type]; n2; n2 = n2->next )
		{
			// retail 0x1000DA01: only nodes that were themselves spawned with
			// flags&2 take part in the cap counts and the merge test
			if ( !(n2->flags & 2) )
				continue;

			if ( n2->type == 1 )
			{
				count_type1++;
				if ( n2->life != 0.0f )
					oldest_type1 = n2;
			}
			else if ( n2->type == 0 )
			{
				count_type0++;
				if ( n2->life != 0.0f )
					oldest_type0 = n2;
			}

			if ( n2->life > 0.0099999998f
				&& (radius + n2->radius) * 0.125f > VectorDistance( n2->origin, org ) )
			{
				merged = true;
				break;
			}
		}

		if ( merged )
			return;			// KP-PORT: real retail de-dup -- drop this spawn, matching
							// sub_1000D980's fall-through-with-no-allocation exactly

		if ( count_type1 >= 200 && oldest_type1 )
			oldest_type1->life = 0.0f;
		if ( count_type0 >= 400 && oldest_type0 )
			oldest_type0->life = 0.0f;
	}

	node = (kp_render_sprite_t *)malloc( sizeof(kp_render_sprite_t) );
	if ( !node )
		return;

	memset( node, 0, sizeof(*node) );
	node->type = type;
	node->flags = flags;
	VectorCopy( org, node->origin );

	if ( (flags & 2) != 0 )
	{
		// KP-PORT: retail sub_1000D980's real basis setup, now
		// ported (it was previously skipped, which is why every (flags & 2) sprite --
		// i.e. every surface decal -- drew camera-facing instead of flat on its wall):
		//     if ( a2 & 0x40 ) { sub_10016ED0(a4, v17+23, v17+26, 0);  dir = 0; }
		//     else             { sub_10016BC0(a4, v25); sub_10016ED0(v25, 0, v17+23, v17+26); }
		// sub_10016ED0 is AngleVectors (angles -> forward/right/up) and sub_10016BC0 is
		// vectoangles (vector -> angles); both exist verbatim in q_shared.c, which ref_gl
		// already links, so this port uses those rather than duplicating Kingpin's own
		// copies. Kingpin's AngleVectors differs from Q2's only by a sign flip on two
		// terms, which mirrors the quad's texture but keeps the same plane -- noted here
		// rather than reproduced, since the decal must merely LIE in the surface plane.
		if ( (flags & 0x40) != 0 )
		{
			// retail treats `dir` as ANGLES here: forward -> [23..25], right -> [26..28]
			AngleVectors( dir, node->axis_r, node->axis_u, NULL );
			VectorClear( node->dir );
		}
		else
		{
			vec3_t	kp_ang;

			VectorCopy( dir, node->dir );
			vectoangles( dir, kp_ang );
			AngleVectors( kp_ang, NULL, node->axis_r, node->axis_u );
		}
	}
	else
	{
		VectorCopy( dir, node->dir );
	}

	if ( life == 0.0099999998f )		// KP-PORT: decompile-confirmed "auto" sentinel
	{
		if ( begin_val <= end_val )
			begin_val = end_val;
		else
			end_val = begin_val;
	}

	node->life = life;
	node->begin_val = begin_val;
	node->end_val = end_val;
	node->color = color;
	node->radius = radius;
	node->p11 = p11;
	node->p12 = p12;
	node->p13 = p13;
	node->mirror = (flags & 4) ? 0 : (rand() & 1);
	node->spawntime = r_kpclock;
	node->birthtime = r_kpclock;
	node->age = 0.0f;
	node->dontdraw = false;

	node->next = kp_render_sprite_lists[type];
	node->prev = NULL;
	if ( node->next )
		node->next->prev = node;
	kp_render_sprite_lists[type] = node;
}

/*
================
GL_DrawRenderSprites

KP-PORT: per-frame draw + age/expire pass, retail sub_1000E720
(ref_gl.dll @ 0x1000E720). Called from R_RenderView right after R_DrawAlphaSurfaces(),
matching retail's decompiled call order (decomp/ref_gl/100109D0_R_RenderView.c) exactly
relative to alpha surfaces -- this port's own particle/droplet passes already
run BEFORE R_DrawAlphaSurfaces (a pre-existing order, not
changed here), so this is inserted right after alpha surfaces rather than literally
reproducing retail's full ordering relative to those three, which would require
reordering pre-existing, already-verified code -- flagged here rather than silently
changed.

Age/expire logic below ports the real, decompile-confirmed gate from sub_1000DC30's
own opening lines (Block[10] > time, or life<=age when life isn't the 0.01 "auto"
sentinel, both -> free the node) faithfully; the draw itself follows sub_1000DC30
(see the note on kp_render_sprite_t above).
================
*/
/*
================
KP_SpriteSizeParam

KP-PORT: R_SpawnSprite's p11/p12/p13 are declared int for ABI
fidelity with retail's own signature, but every real retail call site pushes a FLOAT
BIT PATTERN through them (verified in kingpin.exe's disassembly at 0x0040405A). The
draw path reads them as floats, so reinterpret rather than convert.
================
*/
static float KP_SpriteSizeParam (int v, float fallback)
{
	float	f = *(float *)&v;

	// KP-PORT GUARD, not in retail: retail trusts its callers to pass real float bit
	// patterns here, and every call site in this tree now does. An integer passed by
	// mistake reinterprets as a denormal (or NaN/inf for huge values); only those fall
	// back to the node's radius. Zero and other small sizes are real (a sprite that
	// shrinks to nothing), as in retail 0x1000DC30.
	if ( f != f || f > 1.0e30f || f < -1.0e30f || ( f != 0.0f && fabs( f ) < 1.0e-30f ) )
		return fallback;
	return f;
}

/*
================
KP_SetSpriteBlendMode

KP-PORT: retail GL_SetSpriteBlendMode 0x1000E6C0 -- additive for types
9/16/110/111/128, type 8 on 3dfx, and flags 8 or 0x80; alpha blend otherwise.
Returns 1 when additive (the patch's stage-2 dimming needs it).
================
*/
static int KP_SetSpriteBlendMode (kp_render_sprite_t *node)
{
	if ( node->type == 9 || node->type == 16 || node->type == 110
		|| node->type == 111 || node->type == 128
		|| ( node->type == 8 && ( gl_config.renderer & GL_RENDERER_3DFX ) )
		|| ( node->flags & 0x08 ) || ( node->flags & 0x80 ) )
	{
		qglBlendFunc( GL_SRC_ALPHA, GL_ONE );
		KP_FogAdditive( true );
		return 1;
	}
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	KP_FogAdditive( false );
	return 0;
}

void GL_DrawRenderSprites (void)
{
	int					i;
	kp_render_sprite_t	*node, *next;
	vec3_t				up, right, corner, center;
	float				alpha, size, dt;
	float				prog, sizeA, sizeB, cr, cg, cb;

	int					depthhack = 0;
	int					additive = 0;	// PATCH (P:sub_11008EEB): blend dst is GL_ONE
	int					perblend = 0;	// KP-PORT: retail 0x1000E720's latch (v0)
	int					nostencil = 0;

	// KP-PORT: retail sub_1000E720's real pass state. Setting only
	// depth-mask/blend/texenv would let the pass inherit
	// whatever GL_CULL_FACE and GL_ALPHA_TEST the preceding passes left behind:
	//  - with face culling on, every quad whose corner winding happens to face
	//    away is dropped -- which is exactly what an oriented (flags & 2) decal
	//    quad does from half the possible viewing sides, so wall decals came and
	//    went depending on which pass ran before;
	//  - with alpha test on (Q2's GREATER 0.666), faint sprites such as the
	//    0.2-alpha gunshot puffs are discarded outright.
	// Retail disables both for the pass, draws smooth-shaded, and restores
	// everything (including the depth range, see flags & 0x10) at the end.
	qglDisable( GL_ALPHA_TEST );
	qglDisable( GL_CULL_FACE );
	qglDepthMask( GL_FALSE );
	qglDisable( GL_BLEND );
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	qglEnable( GL_BLEND );
	GL_TexEnv( GL_MODULATE );
	qglShadeModel( GL_SMOOTH );

	for ( i = 0; i < 256; i++ )
	{
		// KP-PORT: retail 0x1000E720 sets the blend mode once per type list,
		// from the list head. A node with flags 0x200 forces alpha blending,
		// and from then on (for the rest of the frame) the mode is chosen
		// again for every following node of a list.
		if ( kp_render_sprite_lists[i] )
			additive = KP_SetSpriteBlendMode( kp_render_sprite_lists[i] );

		for ( node = kp_render_sprite_lists[i]; node; node = next )
		{
			next = node->next;

			if ( perblend && node != kp_render_sprite_lists[i] )
				additive = KP_SetSpriteBlendMode( node );
			if ( node->flags & 0x200 )
			{
				qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
				KP_FogAdditive( false );
				additive = 0;
				perblend = 1;
			}

			// PATCH (community patch v1.21p12, P:sub_11008E51): "draw in front"
			// sprites are drawn once, in the second effect pass, over the glass
			if ( kp_fx_stage == 1 && ( node->flags & 0x18 ) )
				continue;

			dt = r_kpclock - node->spawntime;

			// KP-PORT: the client's time restarts on a level change, and a
			// node spawned just before that keeps the old, larger timestamp. The
			// resulting negative delta drives its age far below zero, so `age >= life`
			// never comes true and the node lives forever -- leftover flares and
			// effect sprites from the previous map, hanging in mid-air and drawn in
			// front of walls by the flags & 0x10 depth hack, until some new sprite
			// recycled the slot. Treat a backwards step as the end of the node's life.
			if ( dt < 0.0f )
			{
				R_FreeRenderSprite( node );
				continue;
			}

			// PATCH (P:sub_11008EBC / P:sub_11008EA3): with two effect passes a
			// sprite ages in the first one and takes the timestamp in the second
			if ( kp_fx_stage != 2 || ( node->flags & 0x18 ) )
				node->age += dt;
			if ( kp_fx_stage != 1 )
				node->spawntime = r_kpclock;

			// KP-PORT: retail 0x1000DC30 first turns a life of 0 back into the 0.01
			// "one more frame" sentinel when no time has passed since the node's
			// last visit (or the r_sfx_pause debug freeze is on, except for the
			// flame atlases 110/111 and types 120/121)
			if ( node->life == 0.0f && ( dt == 0.0f || r_sfx_pause->value )
				&& ( dt == 0.0f || ( ( node->type < 120 || node->type > 121 )
					&& node->type != 110 && node->type != 111 ) ) )
				node->life = 0.0099999998f;

			// KP-PORT: real retail expire gate (sub_1000DC30) -- a life of exactly 0
			// (set by R_SpawnSprite's population-cap eviction above) or age exceeding
			// life (when life isn't the 0.01 "auto" sentinel) frees the node this frame
			if ( node->dontdraw || node->life <= 0.0f
				|| (node->life != 0.0099999998f && node->age >= node->life) )
			{
				R_FreeRenderSprite( node );
				continue;
			}

			// KP-PORT (flamethrower-stream sprites piling up
			// in a dense never-clearing grid -- "flames drawn in a 4x4
			// matrix and don't disappear"): retail's life==0.0099999998f ("auto")
			// sentinel is NOT a "never expire" marker -- it is a ONE-MORE-FRAME marker.
			// Decompile-confirmed (decomp/ref_gl/1000DC30_sub_1000DC30.c, ~line 186,
			// sub_1000DC30's real per-node age/draw function): `if ( v53 != 0.0 &&
			// *(int*)&Block[11] == 1008981770 ) Block[11] = 0.0;` -- 1008981770 is the
			// exact IEEE-754 bit pattern of 0.01f, i.e. the same sentinel. Once a real
			// (nonzero) frame delta has elapsed since the node's last visit, retail
			// converts the sentinel to a real life=0.0f, so the free-check above
			// correctly frees the node on its *next* visit (life<=age && life!=sentinel
			// both become true then). This port's earlier draft ported only the "skip
			// the age check while life==sentinel" half of this and never ported this
			// companion "arm real expiry" half, so any sentinel-life node lived forever
			// once spawned. This directly caused the reported bug: CL_FlameStreamEffects
			// (client/cl_newfx.c) spawns its per-segment flame-body sprites (type=110)
			// AND its type=122 impact-fan sprites with life=0.0099999998f every single
			// frame the stream is active -- decompile-confirmed to be retail's own real
			// call-site constant too, not a value this port invented (decomp/engine/
			// unidentified/00403A70_sub_403A70.c: both the `dword_48269C(110, ...)` and
			// `dword_48269C(122, ...)` calls pass the identical 0.0099999998 literal) --
			// so every frame's fresh spawns piled up on top of every earlier frame's
			// un-freed ones, forever, producing the reported dense, static,
			// never-clearing grid of sprites.
			// The conversion itself is further down: retail (and the patch,
			// P:sub_11008ED8 at the same site 0x1000DF66) does it only after the
			// node's progress, sizes and alpha were computed with the sentinel still
			// in place, so a one-frame sprite is drawn once at age/0.01.

			if ( node->type < 0 || node->type >= 256 || !kp_sprites[node->type] )
				continue;	// KP-PORT: defensive bounds/NULL check, as in GL_DrawDropletSprites

			// ===== KP-PORT: retail sub_1000DC30 math, ported =====
			//
			// Replaces this port's earlier "camera-facing quad with an invented
			// 1 - age/life fade" simplification with ref_gl.dll's real per-node math
			// (R_DrawRenderSprite_Real @ 0x1000DC30). The node field layout was pinned
			// from the CLEAN side -- retail's own spawner R_SpawnSprite (0x1000D980),
			// which writes, in float-index terms:
			//   [1]=type [2]=flags [3..5]=origin [6..8]=dir [9]=rotation accumulator
			//   [10]=spawntime [11]=life [12]=begin_val [13]=end_val [14]=color
			//   [15]=radius [16]=p11 [17]=p12 [18]=p13
			//   [19]=(flags&4)?0:rand()&1  (mirror)   [20]=0.0
			//
			// IMPORTANT: p11/p12/p13 are declared int but carry FLOAT BIT PATTERNS.
			// Verified in retail's own disassembly -- CL_FlameStreamEffects' type-122
			// call at kingpin.exe 0x0040405A does `fstp [ebp+Block]; mov ebx,[ebp+Block];
			// push ebx` and pushes that same dword for a12/a13.
			prog = ( node->life > 0.0f ) ? ( node->age / node->life ) : 0.0f;

			// --- ALPHA. Retail lerps begin_val -> end_val across the life, and uses
			// `color` (a9) NOT as a colour but as a fade-in / hold window in seconds.
			// This port previously ignored begin_val/end_val entirely and used its own
			// linear fade-out, which is why e.g. the flamethrower's type-110 sprites
			// (life 0.6, begin 1.0, end 1.0, color 0.15 -- i.e. "fade in over 0.15s then
			// hold at full") faded OUT instead of holding.
			if ( node->color == 0.0f )
			{
				alpha = ( node->end_val - node->begin_val ) * prog + node->begin_val;
			}
			else
			{
				float	hold = (float)fabs( node->color );
				int		overrun = 0;

				if ( hold > node->life )
				{
					hold -= node->life;
					overrun = 1;
				}

				if ( node->age <= hold )
				{
					if ( node->color < 0.0f || ( node->flags & 2 ) )
					{
						if ( overrun )
							continue;				// retail returns without drawing
						alpha = node->begin_val;
					}
					else
					{
						alpha = ( hold > 0.0f )
							? ( node->begin_val * node->age / hold )	// ramp 0 -> begin_val
							: node->begin_val;
					}
				}
				else
				{
					alpha = ( node->age - hold ) / ( node->life - hold )
						  * ( node->end_val - node->begin_val ) + node->begin_val;
				}
			}

			// KP-PORT: retail 0x1000DF66 -- the one-frame sentinel becomes a real
			// life of 0 here, after prog/alpha were computed (and not at all on the
			// colour-hold "return" above), so the node is freed on its next visit
			if ( kp_fx_stage != 1 && dt != 0.0f && node->life == 0.0099999998f )	// PATCH (P:sub_11008ED8)
				node->life = 0.0f;

			if ( alpha >= 1.0f )
				alpha = 1.0f;
			else if ( alpha <= 0.0f )
				continue;								// fully transparent -> not drawn

			// --- SIZE. Retail carries TWO independent axis sizes, each lerped over the
			// node's life: axis A from radius -> p11, axis B from p12 -> p13. The quad
			// is +/- 0.5 * size on each axis, i.e. `size` is the FULL extent (this port
			// previously used +/- radius, drawing every sprite at twice retail's size).
			{
			float	sizeB0 = KP_SpriteSizeParam( node->p12, node->radius );
			float	sizeB1 = KP_SpriteSizeParam( node->p13, sizeB0 );

			sizeA = ( KP_SpriteSizeParam( node->p11, node->radius ) - node->radius ) * prog + node->radius;
			sizeB = ( sizeB1 - sizeB0 ) * prog + sizeB0;
			}

			// KP-PORT: retail type-5 (blood pool, bld_pl.tga)
			// growth, sub_1000DC30 lines 100-111: for the first four seconds after
			// spawn, all four stored sizes are overwritten with (now - birth) * 12,
			// so a pool spreads from nothing to 48 units and then stays there.
			// Retail writes the node AFTER this frame's sizes were computed, so
			// the new value shows from the next frame -- kept. Without this every
			// blood pool (kpgame sends them 2x2 units wide) stayed a 2-unit speck.
			if ( node->type == 5 )
			{
				float	grow = r_kpclock - node->birthtime;
				if ( grow < 4.0f )
				{
					float	g12 = grow * 12.0f;
					node->radius = g12;
					node->p11 = *(int *)&g12;
					node->p12 = *(int *)&g12;
					node->p13 = *(int *)&g12;
				}
			}

			// KP-PORT: retail draws whatever size the lerp gives, 0 included (a
			// sprite that shrinks to nothing); only a NaN from bad input is caught
			if ( sizeA != sizeA )
				sizeA = node->radius;
			if ( sizeB != sizeB )
				sizeB = sizeA;

			// --- ATLAS FLIPBOOK (types 110/111/116 only; every other type keeps the
			// full [0,1] UV range, which is correct -- those textures are single images).
			{
			float	atlas_u0 = 0.0f, atlas_v0 = 0.0f, atlas_u1 = 1.0f, atlas_v1 = 1.0f;

			if ( node->type == 110 || node->type == 111 || node->type == 116 )
			{
				float	ap = prog;
				int		ucell, vcell;

				// flags & 0x100: retail drives the flipbook from the computed alpha
				// instead of from age/life, and forces the drawn alpha to 1.0.
				if ( node->flags & 0x100 )
				{
					ap = alpha;
					alpha = 1.0f;
				}
				if ( ap < 0.0f ) ap = 0.0f;
				if ( ap > 0.999f ) ap = 0.999f;

				// Retail: row = floor(p*4)*0.25 (slow, 4 steps over the life),
				//         col = (floor(p*16) % 4)*0.25 (fast, 16 steps cycling 0-3).
				// A 4x4 atlas is laid out row-major, so frame = floor(p*16), with
				// col = frame % 4 on U and row = frame / 4 = floor(p*4) on V. This
				// port previously had these two axes TRANSPOSED, so the 16 frames
				// played in the order 0,4,8,12,1,5,9,13,... instead of 0..15.
				vcell = (int)floor( ap * 4.0f );
				ucell = ( (int)floor( ap * 16.0f ) ) % 4;
				if ( vcell < 0 ) vcell = 0;
				if ( vcell > 3 ) vcell = 3;
				if ( ucell < 0 ) ucell = 0;
				if ( ucell > 3 ) ucell = 3;

				// Retail refuses to draw type 110's last two cells of the last row
				// (decompile: skip when row > 0.7 && col > 0.4).
				if ( node->type == 110 && vcell == 3 && ucell >= 2 )
					continue;

				atlas_u0 = ucell * 0.25f;
				atlas_u1 = atlas_u0 + 0.25f;
				atlas_v0 = vcell * 0.25f;
				atlas_v1 = atlas_v0 + 0.25f;
			}

			// Block[19] mirror flag: retail swaps which U edge each corner samples,
			// i.e. a horizontal flip. It applies to every sprite, not just the atlas
			// types: the plain path emits TexCoord(m,1)/(m,0)/(1-m,0)/(1-m,1) with
			// m = Block[19].
			if ( node->mirror )
			{
				float	tmp = atlas_u0;
				atlas_u0 = atlas_u1;
				atlas_u1 = tmp;
			}

			// --- COLOUR. Retail takes the node's own RGB (Block[6..8], the `dir`
			// field) when flags & 0x200, or when flags & 8 and r+g+b > 0.01;
			// otherwise white. This port always drew white.
			cr = cg = cb = 1.0f;
			if ( node->flags & 0x200 )
			{
				cr = node->dir[0];
				cg = node->dir[1];
				cb = node->dir[2];
			}
			else if ( node->flags & 8 )
			{
				if ( node->dir[0] + node->dir[1] + node->dir[2] > 0.0099999998f )
				{
					cr = node->dir[0];
					cg = node->dir[1];
					cb = node->dir[2];
				}
			}

			// --- BLEND MODE: set per list / per node at the top of the loop
			// (KP_SetSpriteBlendMode, retail 0x1000E6C0 / 0x1000E720).

			// --- BASIS + CENTRE. KP-PORT, both ported from
			// sub_1000DC30's own opening:
			//   * (flags & 2) orients the quad off the node's stored basis vectors
			//     (Block[23..25] / Block[26..28]) instead of the camera's vright/vup.
			//     Block+23 pairs with sizeB and Block+26 with sizeA, matching the
			//     vright/vup pairing used for camera-facing sprites.
			//   * The node's `dir` is a VELOCITY, not a static offset: retail draws at
			//         VectorMA(origin, age, dir, centre)         (sub_10017550 == VectorMA)
			//     and only falls through to `centre = origin` when (flags & 8) or
			//     (flags & 2) is set. This port drew every sprite at its raw spawn origin,
			//     so e.g. gunshot puffs -- spawned exactly ON the impacted surface with
			//     dir = normal*12 plus a random upward kick -- stayed buried in the wall
			//     and were depth-clipped away for their whole life.
			if ( node->flags & 2 )
			{
				VectorCopy( node->axis_r, right );
				VectorCopy( node->axis_u, up );
			}
			else
			{
				// retail 0x1000E006: flags & 0x20 keeps the camera's right axis but
				// uses world up (0,0,1, 0x10034320) -- an upright billboard that only
				// turns around Z, used by fire sprites
				VectorCopy( vright, right );
				if ( node->flags & 0x20 )
					VectorSet( up, 0, 0, 1 );
				else
					VectorCopy( vup, up );
			}

			if ( ( node->flags & 8 ) || ( node->flags & 2 ) )
				VectorCopy( node->origin, center );
			else
			{
				VectorMA( node->origin, node->age, node->dir, center );

				// KP-PORT: retail flags & 1 is GRAVITY, not spin
				// (sub_1000DC30: `v15 = v53*100 + Block[9]; Block[9] = v15;
				// v72 = v72 - v15*a2;` -- v72 is the centre's Z, a2 the age). The
				// accumulator grows by 100/s, so the drop is ~100*age^2 (an
				// acceleration of ~200 u/s^2). Blood (sub_409330 type 7) passes
				// flags = (count != 1), so every multi-drop burst falls; without
				// this the drops flew outward in straight lines like a star.
				if ( node->flags & 1 )
				{
					node->fall += dt * 100.0f;
					center[2] -= node->fall * node->age;
				}
			}

			// KP-PORT: retail lifts the flamethrower sprite
			// types 120..123 by a quarter of their axis-B size (sub_1000DC30:
			// `v72 = v52 * 0.25 + v72`).
			if ( node->type >= 120 && node->type <= 123 )
				center[2] += sizeB * 0.25f;

			// KP-PORT: retail flags & 0x400 distance gate
			// (sub_1000DC30: `(v19 & 0x400) == 0 || v56 >= 32.0 &&
			// (v54 * 0.03125 + 1.0) * 32.0 <= v56`) -- used by the spark-pool
			// flame trails so their sprites don't fill the screen up close.
			if ( node->flags & 0x400 )
			{
				float	vd = VectorDistance( center, r_newrefdef.vieworg );
				if ( vd < 32.0f || ( sizeA * 0.03125f + 1.0f ) * 32.0f > vd )
					continue;
			}

			// KP-PORT: retail flags & 0x10 "draw in front" --
			// the depth range is squeezed into its nearest 30% so the sprite wins
			// against nearby geometry. sub_1000E720 also ORs 0x10 into every
			// flags & 8 node before drawing it; both ported. State is only touched
			// when it changes (retail's dword_10047B88 latch).
			if ( node->flags & 8 )
				node->flags |= 0x10;
			if ( ( node->flags & 0x10 ) && !depthhack )
			{
				qglDepthRange( gldepthmin, ( gldepthmax - gldepthmin ) * 0.3f + gldepthmin );
				depthhack = 1;
			}
			else if ( !( node->flags & 0x10 ) && depthhack )
			{
				qglDepthRange( gldepthmin, gldepthmax );
				depthhack = 0;
			}

			// PATCH (community patch v1.21p12, P:sub_11008F07): the second
			// effect pass is dimmed by the average translucent alpha; "draw in
			// front" sprites ignore the stencil there
			if ( kp_fx_stage == 2 )
			{
				if ( !depthhack )
				{
					if ( additive )
						alpha *= kp_fx_avg;
					else
						alpha *= ( kp_fx_avg2 + alpha ) * 0.5f;
				}
				if ( ( node->flags & 0x10 ) && !nostencil )
				{
					qglDisable( GL_STENCIL_TEST );
					nostencil = 1;
				}
				else if ( !( node->flags & 0x10 ) && nostencil )
				{
					qglEnable( GL_STENCIL_TEST );
					nostencil = 0;
				}
			}

			GL_Bind( kp_sprites[node->type]->texnum );
			qglColor4f( cr, cg, cb, alpha );

			qglBegin( GL_QUADS );

			// KP-PORT: texture orientation fixed too. Retail maps u = 0 at
			// -sizeA (ebx) and 1 at +sizeA, v = 1 at -sizeB (edi) and 0 at +sizeB
			// (Block[19] mirror flips u). The port had both reversed (a 180 degree
			// turn): camera sprites drew upside down, and the type-122 pilot fan had
			// its bright end at the far tip instead of at the nozzle.
			qglTexCoord2f( atlas_u0, atlas_v1 );
			// KP-PORT: axis pairing fixed. sub_1000DC30 (raw disassembly,
			// correcting IDA's 4-byte stack-delta slip after the stdcall qglBegin) puts
			// sizeA (lerp radius->p11) along ebx = vright / Block+23 and sizeB (lerp
			// p12->p13) along edi = vup / Block+26. This port had them swapped, which
			// turned the flamethrower's type-122 fan (long axis = sizeA, meant to run
			// ALONG the flame via AngleVectors forward) into a flat star, and drew the
			// type-110 flame sprites (w, w, h, h) wide instead of tall.
			VectorMA( center, -0.5f * sizeB, up, corner );
			VectorMA( corner, -0.5f * sizeA, right, corner );
			qglVertex3fv( corner );

			qglTexCoord2f( atlas_u0, atlas_v0 );
			VectorMA( center, 0.5f * sizeB, up, corner );
			VectorMA( corner, -0.5f * sizeA, right, corner );
			qglVertex3fv( corner );

			qglTexCoord2f( atlas_u1, atlas_v0 );
			VectorMA( center, 0.5f * sizeB, up, corner );
			VectorMA( corner, 0.5f * sizeA, right, corner );
			qglVertex3fv( corner );

			qglTexCoord2f( atlas_u1, atlas_v1 );
			VectorMA( center, -0.5f * sizeB, up, corner );
			VectorMA( corner, 0.5f * sizeA, right, corner );
			qglVertex3fv( corner );

			qglEnd();
			}
		}
	}

	if ( nostencil )
		qglEnable( GL_STENCIL_TEST );
	qglDepthRange( gldepthmin, gldepthmax );
	qglShadeModel( GL_FLAT );
	GL_TexEnv( GL_REPLACE );
	// KP-PORT: put the blend function back to the engine default.
	// Additive sprites (coronas, fire, flames) switch it to GL_ONE per node, and
	// the last one drawn left it that way for the rest of the frame. R_PolyBlend
	// relies on the default: with an additive func a black view blend adds
	// nothing, which is why the black fade-in at the start of sr1's cut scene
	// (and every other fade to/from black) was invisible.
	qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	KP_FogAdditive( false );
	qglDisable( GL_BLEND );
	qglEnable( GL_CULL_FACE );
	qglColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	qglDepthMask( GL_TRUE );
}


/*
===============
R_DrawParticles
===============
*/
void R_DrawParticles (void)
{
	// KP-PORT: retail R_DrawParticlesAndFlares 0x1000FEB0 always draws
	// particles as textured triangles (GL_DrawParticles, 0x1000F100); it sets
	// point parameters up but never draws points. The Q2 GL_POINTS path below
	// lost the particle texture, distance scale and the KP_ParticleRamp size
	// multipliers whenever the extension was present. Kept, but never taken.
	if ( 0 && gl_ext_pointparameters->value && qglPointParameterfEXT )
	{
		int i;
		unsigned char color[4];
		const particle_t *p;

		qglDepthMask( GL_FALSE );
		qglEnable( GL_BLEND );
		qglDisable( GL_TEXTURE_2D );

		qglPointSize( gl_particle_size->value );

		qglBegin( GL_POINTS );
		for ( i = 0, p = r_newrefdef.particles; i < r_newrefdef.num_particles; i++, p++ )
		{
			if ( p->type && p->type < 50 )
				continue;		// KP-PORT: sprite particles, drawn below
			*(int *)color = d_8to24table[p->color];
			color[3] = p->alpha*255;
			KP_ParticleRamp( p->type, p->alpha, color );

			qglColor4ubv( color );

			qglVertex3fv( p->origin );
		}
		qglEnd();

		qglDisable( GL_BLEND );
		qglColor4f( 1.0F, 1.0F, 1.0F, 1.0F );
		qglDepthMask( GL_TRUE );
		qglEnable( GL_TEXTURE_2D );

	}
	else
	{
		GL_DrawParticles( r_newrefdef.num_particles, r_newrefdef.particles, d_8to24table );
	}

	// KP-PORT: retail's second particle pass (sub_1000F630),
	// same call order as retail's sub_1000FEB0 wrapper.
	GL_DrawSpriteParticles( r_newrefdef.num_particles, r_newrefdef.particles );
}

/*
============
R_PolyBlend
============
*/
extern image_t *sprite_firescreen;	// kp_fog.c

void R_PolyBlend (void)
{
	if (!gl_polyblend->value)
		return;
	if (!v_blend[3])
		return;

	// KP-PORT: retail R_PolyBlend (0x1000FF30). A "fire"-coloured
	// view blend (r > 0.8, g > 0.5, g < r, b < 0.2 -- what the game sends while
	// the player burns) is not drawn as a flat tint but as sprites/firescreen.tga,
	// additively, at alpha blend_a*5, with its texture window jumping to a new
	// random 0.8x0.8 crop every frame -- the flickering flames over the screen.
	if ( !( v_blend[0] <= 0.8f || v_blend[1] <= 0.5f || v_blend[1] >= v_blend[0] || v_blend[2] >= 0.2f )
		&& sprite_firescreen )
	{
		float	s0, t0;

		qglDisable (GL_ALPHA_TEST);
		qglBlendFunc (GL_SRC_ALPHA, GL_ONE);
		qglEnable (GL_BLEND);
		qglDisable (GL_DEPTH_TEST);
		GL_Bind (sprite_firescreen->texnum);
		// KP-PORT: retail sets no texture env here, and every pass before it
		// (render sprites, particles, droplets, muzzle flash, alpha surfaces)
		// ends with GL_REPLACE, so the flames are drawn with the texture's own
		// colour and alpha: the blend_a*5 colour below has no effect
		GL_TexEnv (GL_REPLACE);

		qglLoadIdentity ();
		qglRotatef (-90,  1, 0, 0);
		qglRotatef (90,  0, 0, 1);

		qglColor4f (1, 1, 1, v_blend[3] * 5.0f);

		s0 = ((float)rand () / RAND_MAX) * 0.2f;
		t0 = ((float)rand () / RAND_MAX) * 0.2f;

		qglBegin (GL_QUADS);
		qglTexCoord2f (s0 + 0.8f, t0 + 0.8f);
		qglVertex3f (10, 50, 50);
		qglTexCoord2f (s0, t0 + 0.8f);
		qglVertex3f (10, -50, 50);
		qglTexCoord2f (s0, t0);
		qglVertex3f (10, -50, -50);
		qglTexCoord2f (s0 + 0.8f, t0);
		qglVertex3f (10, 50, -50);
		qglEnd ();

		GL_TexEnv (GL_REPLACE);
		qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		qglDisable (GL_BLEND);
		qglColor4f (1, 1, 1, 1);	// PATCH (0x10010133): alpha test stays off
		return;
	}

	qglDisable (GL_ALPHA_TEST);
	qglEnable (GL_BLEND);
	qglDisable (GL_DEPTH_TEST);
	qglDisable (GL_TEXTURE_2D);

    qglLoadIdentity ();

	// FIXME: get rid of these
    qglRotatef (-90,  1, 0, 0);	    // put Z going up
    qglRotatef (90,  0, 0, 1);	    // put Z going up

	qglColor4fv (v_blend);

	qglBegin (GL_QUADS);

	qglVertex3f (10, 100, 100);
	qglVertex3f (10, -100, 100);
	qglVertex3f (10, -100, -100);
	qglVertex3f (10, 100, -100);
	qglEnd ();

	qglDisable (GL_BLEND);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);	// PATCH (P:sub_1100A612)
	qglEnable (GL_TEXTURE_2D);
	// PATCH (community patch v1.21p12, 0x1001023C): alpha test stays off

	qglColor4f(1,1,1,1);
}

//=======================================================================

int SignbitsForPlane (cplane_t *out)
{
	int	bits, j;

	// for fast box on planeside test

	bits = 0;
	for (j=0 ; j<3 ; j++)
	{
		if (out->normal[j] < 0)
			bits |= 1<<j;
	}
	return bits;
}


void R_SetFrustum (void)
{
	int		i;

#if 0
	/*
	** this code is wrong, since it presume a 90 degree FOV both in the
	** horizontal and vertical plane
	*/
	// front side is visible
	VectorAdd (vpn, vright, frustum[0].normal);
	VectorSubtract (vpn, vright, frustum[1].normal);
	VectorAdd (vpn, vup, frustum[2].normal);
	VectorSubtract (vpn, vup, frustum[3].normal);

	// we theoretically don't need to normalize these vectors, but I do it
	// anyway so that debugging is a little easier
	VectorNormalize( frustum[0].normal );
	VectorNormalize( frustum[1].normal );
	VectorNormalize( frustum[2].normal );
	VectorNormalize( frustum[3].normal );
#else
	// rotate VPN right by FOV_X/2 degrees
	RotatePointAroundVector( frustum[0].normal, vup, vpn, -(90-r_newrefdef.fov_x / 2 ) );
	// rotate VPN left by FOV_X/2 degrees
	RotatePointAroundVector( frustum[1].normal, vup, vpn, 90-r_newrefdef.fov_x / 2 );
	// rotate VPN up by FOV_X/2 degrees
	RotatePointAroundVector( frustum[2].normal, vright, vpn, 90-r_newrefdef.fov_y / 2 );
	// rotate VPN down by FOV_X/2 degrees
	RotatePointAroundVector( frustum[3].normal, vright, vpn, -( 90 - r_newrefdef.fov_y / 2 ) );
#endif

	for (i=0 ; i<4 ; i++)
	{
		frustum[i].type = PLANE_ANYZ;
		frustum[i].dist = DotProduct (r_origin, frustum[i].normal);
		frustum[i].signbits = SignbitsForPlane (&frustum[i]);
	}
}

//=======================================================================

/*
===============
R_SetupFrame
===============
*/
void R_SetupFrame (void)
{
	int i;
	mleaf_t	*leaf;

	r_framecount++;

// build the transformation matrix for the given view angles
	VectorCopy (r_newrefdef.vieworg, r_origin);

	AngleVectors (r_newrefdef.viewangles, vpn, vright, vup);

// current viewcluster
	// KP-PORT: retail R_SetupFrame 0x100103B0 tests 0x42
	// (RDF_NOWORLDMODEL | RDF_NOWORLDMODELALPHA, the inventory preview)
	if ( !( r_newrefdef.rdflags & (RDF_NOWORLDMODEL|RDF_NOWORLDMODELALPHA) ) )
	{
		r_oldviewcluster = r_viewcluster;
		r_oldviewcluster2 = r_viewcluster2;
		leaf = Mod_PointInLeaf (r_origin, r_worldmodel);
		r_viewcluster = r_viewcluster2 = leaf->cluster;

		// check above and below so crossing solid water doesn't draw wrong
		if (!leaf->contents)
		{	// look down a bit
			vec3_t	temp;

			VectorCopy (r_origin, temp);
			temp[2] -= 16;
			leaf = Mod_PointInLeaf (temp, r_worldmodel);
			if ( !(leaf->contents & CONTENTS_SOLID) &&
				(leaf->cluster != r_viewcluster2) )
				r_viewcluster2 = leaf->cluster;
		}
		else
		{	// look up a bit
			vec3_t	temp;

			VectorCopy (r_origin, temp);
			temp[2] += 16;
			leaf = Mod_PointInLeaf (temp, r_worldmodel);
			if ( !(leaf->contents & CONTENTS_SOLID) &&
				(leaf->cluster != r_viewcluster2) )
				r_viewcluster2 = leaf->cluster;
		}
	}

	for (i=0 ; i<4 ; i++)
		v_blend[i] = r_newrefdef.blend[i];

	c_brush_polys = 0;
	c_alias_polys = 0;

	// KP-PORT: retail -- RDF_NOWORLDMODELALPHA draws over what is
	// already on screen, so only the depth buffer of its rectangle is cleared
	if ( r_newrefdef.rdflags & RDF_NOWORLDMODELALPHA )
	{
		qglEnable( GL_SCISSOR_TEST );
		qglScissor( r_newrefdef.x, vid.height - r_newrefdef.height - r_newrefdef.y, r_newrefdef.width, r_newrefdef.height );
		qglClear( GL_DEPTH_BUFFER_BIT );
		qglDisable( GL_SCISSOR_TEST );
	}
	// clear out the portion of the screen that the NOWORLDMODEL defines
	else if ( r_newrefdef.rdflags & RDF_NOWORLDMODEL )
	{
		qglEnable( GL_SCISSOR_TEST );
		qglClearColor( 0.3, 0.3, 0.3, 1 );
		qglScissor( r_newrefdef.x, vid.height - r_newrefdef.height - r_newrefdef.y, r_newrefdef.width, r_newrefdef.height );
		qglClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );
		qglClearColor( 1, 0, 0.5, 0.5 );
		qglDisable( GL_SCISSOR_TEST );
	}
}


void MYgluPerspective( GLdouble fovy, GLdouble aspect,
		     GLdouble zNear, GLdouble zFar )
{
   GLdouble xmin, xmax, ymin, ymax;

   ymax = zNear * tan( fovy * M_PI / 360.0 );
   ymin = -ymax;

   xmin = ymin * aspect;
   xmax = ymax * aspect;

   xmin += -( 2 * gl_state.camera_separation ) / zNear;
   xmax += -( 2 * gl_state.camera_separation ) / zNear;

   qglFrustum( xmin, xmax, ymin, ymax, zNear, zFar );
}


/*
=============
R_SetupGL
=============
*/
void R_SetupGL (void)
{
	float	screenaspect;
//	float	yfov;
	int		x, x2, y2, y, w, h;

	//
	// set up viewport
	//
	x = floor(r_newrefdef.x * vid.width / vid.width);
	x2 = ceil((r_newrefdef.x + r_newrefdef.width) * vid.width / vid.width);
	y = floor(vid.height - r_newrefdef.y * vid.height / vid.height);
	y2 = ceil(vid.height - (r_newrefdef.y + r_newrefdef.height) * vid.height / vid.height);

	w = x2 - x;
	h = y - y2;

	qglViewport (x, y2, w, h);

	//
	// set up projection matrix
	//
    screenaspect = (float)r_newrefdef.width/r_newrefdef.height;
//	yfov = 2*atan((float)r_newrefdef.height/r_newrefdef.width)*180/M_PI;
	qglMatrixMode(GL_PROJECTION);
    qglLoadIdentity ();
    MYgluPerspective (r_newrefdef.fov_y,  screenaspect,  4,  57344);	// PATCH (0x100107A2): far plane 57344 (retail 4096)

	qglCullFace(GL_FRONT);

	qglMatrixMode(GL_MODELVIEW);
    qglLoadIdentity ();

    qglRotatef (-90,  1, 0, 0);	    // put Z going up
    qglRotatef (90,  0, 0, 1);	    // put Z going up
    qglRotatef (-r_newrefdef.viewangles[2],  1, 0, 0);
    qglRotatef (-r_newrefdef.viewangles[0],  0, 1, 0);
    qglRotatef (-r_newrefdef.viewangles[1],  0, 0, 1);
    qglTranslatef (-r_newrefdef.vieworg[0],  -r_newrefdef.vieworg[1],  -r_newrefdef.vieworg[2]);

//	if ( gl_state.camera_separation != 0 && gl_state.stereo_enabled )
//		qglTranslatef ( gl_state.camera_separation, 0, 0 );

	qglGetFloatv (GL_MODELVIEW_MATRIX, r_world_matrix);

	//
	// set drawing parms
	//
	if (gl_cull->value)
		qglEnable(GL_CULL_FACE);
	else
		qglDisable(GL_CULL_FACE);

	qglDisable(GL_BLEND);
	qglDisable(GL_ALPHA_TEST);
	qglEnable(GL_DEPTH_TEST);
}

/*
=============
R_Clear
=============
*/
void R_Clear (void)
{
	// PATCH (community patch v1.21p12, R_Clear 0x100108E0 / 0x1001096E): gl_ztrick
	// is ignored (depth range always 0..1, GL_LEQUAL), and the stencil buffer is
	// cleared every frame together with the depth buffer.
	if (gl_state.stencil_bits)
	{
		qglClearStencil (0);
		if (gl_clear->value)
			qglClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
		else
			qglClear (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
		gldepthmin = 0;
		gldepthmax = 1;
		qglDepthFunc (GL_LEQUAL);
		qglDepthRange (gldepthmin, gldepthmax);
		return;
	}

	if (0 && gl_ztrick->value)
	{
		static int trickframe;

		if (gl_clear->value)
			qglClear (GL_COLOR_BUFFER_BIT);

		trickframe++;
		if (trickframe & 1)
		{
			gldepthmin = 0;
			gldepthmax = 0.49999;
			qglDepthFunc (GL_LEQUAL);
		}
		else
		{
			gldepthmin = 1;
			gldepthmax = 0.5;
			qglDepthFunc (GL_GEQUAL);
		}
	}
	else
	{
		if (gl_clear->value)
			qglClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		else
			qglClear (GL_DEPTH_BUFFER_BIT);
		gldepthmin = 0;
		gldepthmax = 1;
		qglDepthFunc (GL_LEQUAL);
	}

	qglDepthRange (gldepthmin, gldepthmax);

}

void R_Flash( void )
{
	R_PolyBlend ();
}

/*
================
R_RenderView

r_newrefdef must be set before the first call
================
*/
void R_RenderView (refdef_t *fd)
{
	if (r_norefresh->value)
		return;

	// KP-PORT: retail ages render sprites and ticks model sfx
	// on real time captured here, not game time (sprites keep ageing while
	// the game is paused, as in retail)
	r_kpclock = Sys_Milliseconds () * 0.001f;

	// KP-PORT (Shadows menu real semantics): see
	// R_UpdateShadowsAutoState's header comment above for the full decompile evidence --
	// retail computes its equivalent per-frame FPS value at this exact point too (very top of
	// R_RenderView, before the worldmodel-null check).
	R_UpdateShadowsAutoState ();

	r_newrefdef = *fd;

	if (!r_worldmodel && !( r_newrefdef.rdflags & (RDF_NOWORLDMODEL|RDF_NOWORLDMODELALPHA) ) )
		ri.Sys_Error (ERR_DROP, "R_RenderView: NULL worldmodel");

	if (r_speeds->value)
	{
		c_brush_polys = 0;
		c_alias_polys = 0;
	}

	// PATCH (community patch v1.21p12, P:0x110098C6/0x110098E6): "dynamic light
	// disabling" -- gl_dynamic 0: no dlights and no charring; 1: both;
	// anything else ("partial"): charring and map lights, no dlights
	if (gl_dynamic->value == 1.0f)
		R_PushDlights ();
	if (gl_dynamic->value != 0.0f)
		R_ApplyBurns ();		// KP-PORT: retail sub_10006760, same spot

	// KP-PORT: retail only calls glFinish on 3dfx drivers (gl_driver
	// "3dfxgl"); every frame elsewhere just stalls the pipeline
	if (gl_finish->value && gl_driver->string[0] == '3')
		qglFinish ();

	R_SetupFrame ();

	R_SetFrustum ();

	R_SetupGL ();

	R_MarkLeaves ();	// done here so we know if we're in water

	KP_SetupFog ();		// KP-PORT: retail R_SetupFog, per 3D view, right after R_MarkLeaves

	R_DrawWorld ();

	R_DrawWindowReflections ();	// KP-PORT: retail 0x10012C60

	R_DrawEntitiesOnList ();

	R_RenderDlights ();

	// KP-PORT: retail R_RenderView 0x100109D0 order -- alpha surfaces
	// (water, glass) BEFORE the effect passes, and the effect passes are
	// skipped for RDF 0x40 views. The port drew particles, billboards and
	// droplets before the alpha surfaces, so effects behind water/glass were
	// drawn over and effects in front sank under the translucent surface.
	// PATCH (community patch v1.21p12, P:sub_11008FA0 at 0x10010AF6): the
	// alpha pass also draws the deferred translucent entities, and may start
	// the effect-visibility pass (R_BeginEffectStage1); the effects are then
	// drawn a second time on the translucent pixels only.
	kp_fx_stage = 0;
	if (r_newrefdef.rdflags & 0x40)
	{
		if (r_alpha_surfaces || kp_trans_pending)
			R_DrawAlphaSurfaces ();
	}
	else
	{
		if (r_alpha_surfaces || kp_trans_pending)
		{
			R_DrawAlphaSurfaces ();
			if (kp_fx_stage)
			{
				kp_fx_avg = kp_fx_count ? kp_fx_alphasum / kp_fx_count : 0.66f;
				kp_fx_avg2 = kp_fx_avg * 1.5151515f;
				kp_fx_K = (int)(kp_fx_avg2 * 255);
				kp_fx_stage = 2;
				qglStencilFunc (GL_LEQUAL, 2, ~0);		// stencil >= 2: translucent pixels
				qglStencilOp (GL_KEEP, GL_KEEP, GL_KEEP);
			}
		}

		qglLoadMatrixf (r_world_matrix);
		R_DrawEffects ();

		if (kp_fx_stage)
		{
			kp_fx_stage = 0;
			qglDisable (GL_STENCIL_TEST);
		}

		R_DrawMuzzleFlash ();		// retail 0x10008560
	}

	R_Flash();

	// KP-PORT: retail R_RenderView 0x100109D0 -- r_speeds only prints
	// while r_detail_alpha > 0 (default 0.2) and adds an fps figure averaged
	// over 15 frames (it shows 0 until the first 15 have passed)
	if (r_speeds->value && r_detail_alpha->value > 0)
	{
		static int		nframes;
		static float	fpssum, fpsavg;

		if (nframes < 15)
		{
			nframes++;
			fpssum += r_frame_fps;
		}
		else
		{
			fpsavg = fpssum / nframes;
			nframes = 0;
			fpssum = 0;
		}
		ri.Con_Printf (PRINT_ALL, "%4i wpoly %4i epoly %i tex %i lmaps %i fps\n",
			c_brush_polys, 
			c_alias_polys, 
			c_visible_textures, 
			c_visible_lightmaps,
			(int)fpsavg); 
	}
}


/*
=============
R_SetOrtho2D

PATCH (community patch v1.21p12, P:sub_1100FB0B): 2D drawing in a virtual
w x h screen stretched over the real one
=============
*/
/*
PATCH (community patch v1.21p12, P:sub_1100AAFE(0)): after a game directory
change every model and image is dropped and the init-time textures and
fonts are made again from the new search path; the client re-registers the
map (refresh_prepped = false)
*/
void R_FlushAll (void)
{
	extern void Draw_FlushPicCache (void);

	Mod_FreeAll ();
	GL_ShutdownImages ();
	Draw_FlushPicCache ();
	GL_InitImages ();
	Mod_Init ();
	R_InitParticleTexture ();
	Draw_InitLocal ();
}

void R_SetVidSize (int width, int height)
{
	vid.width = width;
	vid.height = height;
}

void R_SetOrtho2D (int w, int h)
{
	qglMatrixMode (GL_PROJECTION);
	qglLoadIdentity ();
	qglOrtho (0, w, h, 0, -99999, 99999);
	qglMatrixMode (GL_MODELVIEW);
	qglLoadIdentity ();
}

void	R_SetGL2D (void)
{
	// set 2D virtual screen size
	qglViewport (0,0, vid.width, vid.height);
	qglMatrixMode(GL_PROJECTION);
    qglLoadIdentity ();
	qglOrtho  (0, vid.width, vid.height, 0, -99999, 99999);
	qglMatrixMode(GL_MODELVIEW);
    qglLoadIdentity ();
	qglDisable (GL_DEPTH_TEST);
	qglDisable (GL_CULL_FACE);
	qglDisable (GL_BLEND);
	// PATCH (community patch v1.21p12, 0x10010C96): no alpha test in 2D, the
	// pictures are blended instead
	qglDisable (GL_ALPHA_TEST);
	qglColor4f (1,1,1,1);
}

static void GL_DrawColoredStereoLinePair( float r, float g, float b, float y )
{
	qglColor3f( r, g, b );
	qglVertex2f( 0, y );
	qglVertex2f( vid.width, y );
	qglColor3f( 0, 0, 0 );
	qglVertex2f( 0, y + 1 );
	qglVertex2f( vid.width, y + 1 );
}

static void GL_DrawStereoPattern( void )
{
	int i;

	if ( !( gl_config.renderer & GL_RENDERER_INTERGRAPH ) )
		return;

	if ( !gl_state.stereo_enabled )
		return;

	R_SetGL2D();

	qglDrawBuffer( GL_BACK_LEFT );

	for ( i = 0; i < 20; i++ )
	{
		qglBegin( GL_LINES );
			GL_DrawColoredStereoLinePair( 1, 0, 0, 0 );
			GL_DrawColoredStereoLinePair( 1, 0, 0, 2 );
			GL_DrawColoredStereoLinePair( 1, 0, 0, 4 );
			GL_DrawColoredStereoLinePair( 1, 0, 0, 6 );
			GL_DrawColoredStereoLinePair( 0, 1, 0, 8 );
			GL_DrawColoredStereoLinePair( 1, 1, 0, 10);
			GL_DrawColoredStereoLinePair( 1, 1, 0, 12);
			GL_DrawColoredStereoLinePair( 0, 1, 0, 14);
		qglEnd();
		
		GLimp_EndFrame();
	}
}


/*
====================
R_SetLightLevel

====================
*/
void R_SetLightLevel (void)
{
	vec3_t		shadelight;

	if (r_newrefdef.rdflags & (RDF_NOWORLDMODEL|RDF_NOWORLDMODELALPHA))
		return;

	// save off light value for server to look at (BIG HACK!)

	currentmodel = NULL;	// PATCH (P:sub_11009B17): the uncharred lighting, as for players
	R_LightPoint (r_newrefdef.vieworg, shadelight);

	// pick the greatest component, which should be the same
	// as the mono value returned by software
	if (shadelight[0] > shadelight[1])
	{
		if (shadelight[0] > shadelight[2])
			r_lightlevel->value = 150*shadelight[0];
		else
			r_lightlevel->value = 150*shadelight[2];
	}
	else
	{
		if (shadelight[1] > shadelight[2])
			r_lightlevel->value = 150*shadelight[1];
		else
			r_lightlevel->value = 150*shadelight[2];
	}

}

/*
@@@@@@@@@@@@@@@@@@@@@
R_RenderFrame

@@@@@@@@@@@@@@@@@@@@@
*/
/*
================
R_ClearDepth

KP-PORT: retail QGL_Clear 0x10010BD0 (refexport dword 12), unused by the
engine: clears the depth buffer.
================
*/
void R_ClearDepth (void)
{
	qglClear (GL_DEPTH_BUFFER_BIT);
}

void R_RenderFrame (refdef_t *fd)
{
	R_RenderView( fd );
	R_SetLightLevel ();
	R_SetGL2D ();
}


/*
=================
R_BurnPickColor_f

KP-PORT: retail 0x100067A0, LightPaint tool -- samples the lightmap
colour where the view points and puts it in burn_r/g/b.
=================
*/
extern vec3_t	pointcolor;
int RecursiveLightPoint (mnode_t *node, vec3_t start, vec3_t end);

void R_BurnPickColor_f (void)
{
	vec3_t	start, fwd, end;
	int		i;

	if (!r_worldmodel || !r_worldmodel->lightdata)
		return;

	VectorCopy (r_newrefdef.vieworg, start);
	AngleVectors (r_newrefdef.viewangles, fwd, NULL, NULL);
	VectorMA (start, 8000, fwd, end);
	if (RecursiveLightPoint (r_worldmodel->nodes, start, end) == -1)
	{
		ri.Con_Printf (PRINT_ALL, "Couldn't find a color\n");
		return;
	}
	for (i = 0; i < 3; i++)
	{
		if (pointcolor[i] > 1)
			pointcolor[i] = 1;
		if (pointcolor[i] < 0)
			pointcolor[i] = 0;
	}
	ri.Cvar_SetValue ("burn_r", pointcolor[0]);
	ri.Cvar_SetValue ("burn_g", pointcolor[1]);
	ri.Cvar_SetValue ("burn_b", pointcolor[2]);
}

/*
=================
R_EndFrame

KP-PORT: retail 0x100123F0 -- with burn_enabled a 50x50 swatch of the
LightPaint colour is drawn at (10,10) before the buffer swap.
=================
*/
void R_EndFrame (void)
{
	if (burn_enabled && burn_enabled->value)
	{
		qglDisable (GL_TEXTURE_2D);
		qglColor4f (burn_r->value, burn_g->value, burn_b->value, 1);
		qglBegin (GL_QUADS);
		qglVertex2f (10, 10);
		qglVertex2f (60, 10);
		qglVertex2f (60, 60);
		qglVertex2f (10, 60);
		qglEnd ();
		qglEnable (GL_TEXTURE_2D);
		qglColor4f (1, 1, 1, 1);
	}
	GLimp_EndFrame ();
}

void R_Register( void )
{
	r_lefthand = ri.Cvar_Get( "hand", "0", CVAR_USERINFO | CVAR_ARCHIVE );
	r_norefresh = ri.Cvar_Get ("r_norefresh", "0", 0);
	r_fullbright = ri.Cvar_Get ("r_fullbright", "0", 0);
	r_drawentities = ri.Cvar_Get ("r_drawentities", "1", 0);
	r_drawworld = ri.Cvar_Get ("r_drawworld", "1", 0);
	r_novis = ri.Cvar_Get ("r_novis", "0", 0);
	r_nocull = ri.Cvar_Get ("r_nocull", "0", 0);
	r_lerpmodels = ri.Cvar_Get ("r_lerpmodels", "1", 0);
	r_speeds = ri.Cvar_Get ("r_speeds", "0", 0);

	r_lightlevel = ri.Cvar_Get ("r_lightlevel", "0", 0);

	gl_nosubimage = ri.Cvar_Get( "gl_nosubimage", "0", 0 );
	gl_allow_software = ri.Cvar_Get( "gl_allow_software", "0", 0 );

	gl_particle_min_size = ri.Cvar_Get( "gl_particle_min_size", "2", 0 );	// KP-PORT: retail 0x10010D90 registers the six particle cvars with flags 0
	gl_particle_max_size = ri.Cvar_Get( "gl_particle_max_size", "40", 0 );
	gl_particle_size = ri.Cvar_Get( "gl_particle_size", "40", 0 );
	gl_particle_att_a = ri.Cvar_Get( "gl_particle_att_a", "0.01", 0 );
	gl_particle_att_b = ri.Cvar_Get( "gl_particle_att_b", "0.0", 0 );
	gl_particle_att_c = ri.Cvar_Get( "gl_particle_att_c", "0.01", 0 );

	// PATCH (community patch v1.21p12, R_Register): hidden cvar, no longer archived
	gl_modulate = ri.Cvar_Get ("gl_modulate", "1", 0 );
	gl_log = ri.Cvar_Get( "gl_log", "0", 0 );
	gl_bitdepth = ri.Cvar_Get( "gl_bitdepth", "0", 0 );
	gl_mode = ri.Cvar_Get( "gl_mode", "3", 0 );	// PATCH (community patch v1.21p12): not archived, vid_size is saved
	gl_lightmap = ri.Cvar_Get ("gl_lightmap", "0", 0);
	gl_shadows = ri.Cvar_Get ("gl_shadows", "2", CVAR_ARCHIVE );	// KP-PORT: retail default is 2, was 0
	gl_dynamic = ri.Cvar_Get ("gl_dynamic", "1", CVAR_ARCHIVE);	// PATCH: archived (visuals menu)
	gl_nobind = ri.Cvar_Get ("gl_nobind", "0", 0);
	gl_round_down = ri.Cvar_Get ("gl_round_down", "0", 0);	// PATCH (0x1001106B): any image size
	gl_picmip = ri.Cvar_Get ("gl_picmip", "0", 0);
	gl_skymip = ri.Cvar_Get ("gl_skymip", "0", 0);
	gl_showtris = ri.Cvar_Get ("gl_showtris", "0", 0);
	gl_ztrick = ri.Cvar_Get ("gl_ztrick", "0", 0);
	gl_finish = ri.Cvar_Get ("gl_finish", "0", 0);	// PATCH (0x100110DF): default 0, not archived (retail: "1", archived)
	gl_clear = ri.Cvar_Get ("gl_clear", "0", 0);
	gl_cull = ri.Cvar_Get ("gl_cull", "1", 0);
	gl_polyblend = ri.Cvar_Get ("gl_polyblend", "1", 0);
	gl_flashblend = ri.Cvar_Get ("gl_flashblend", "0", 0);
	gl_playermip = ri.Cvar_Get ("gl_playermip", "0", 0);
	gl_monolightmap = ri.Cvar_Get( "gl_monolightmap", "0", 0 );
	gl_driver = ri.Cvar_Get( "gl_driver", "opengl32", CVAR_ARCHIVE );
	// PATCH (community patch v1.21p12, R_Register): hidden cvar, no longer archived
	gl_texturemode = ri.Cvar_Get( "gl_texturemode", "GL_LINEAR_MIPMAP_NEAREST", 0 );
	// KP-PORT: Q2's gl_texturealphamode / gl_texturesolidmode are gone in
	// retail ref_gl; the internal formats stay at their defaults (RGB / RGBA)
	gl_lockpvs = ri.Cvar_Get( "gl_lockpvs", "0", 0 );

	// PATCH (community patch v1.21p12, R_Register): hidden cvar, no longer archived
	gl_vertex_arrays = ri.Cvar_Get( "gl_vertex_arrays", "0", 0 );

	gl_ext_swapinterval = ri.Cvar_Get( "gl_ext_swapinterval", "1", 0 );
	gl_ext_palettedtexture = ri.Cvar_Get( "gl_ext_palettedtexture", "0", 0 );	// KP-PORT: retail default is 0, was 1
	gl_ext_multitexture = ri.Cvar_Get( "gl_ext_multitexture", "1", 0 );
	gl_ext_pointparameters = ri.Cvar_Get( "gl_ext_pointparameters", "1", 0 );
	gl_ext_compiled_vertex_array = ri.Cvar_Get( "gl_ext_compiled_vertex_array", "1", 0 );

	gl_drawbuffer = ri.Cvar_Get( "gl_drawbuffer", "GL_BACK", 0 );
	// PATCH (installer): default 0; -1 = adaptive (WGL_EXT_swap_control_tear)
	gl_swapinterval = ri.Cvar_Get( "gl_swapinterval", "0", CVAR_ARCHIVE );

	gl_saturatelighting = ri.Cvar_Get( "gl_saturatelighting", "0", 0 );

	// PATCH (community patch v1.21p12, R_Register): hidden cvar, no longer archived
	gl_3dlabs_broken = ri.Cvar_Get( "gl_3dlabs_broken", "1", 0 );

	vid_fullscreen = ri.Cvar_Get( "vid_fullscreen", "0", CVAR_ARCHIVE );
	vid_gamma = ri.Cvar_Get( "vid_gamma", "1.0", CVAR_ARCHIVE );
	vid_ref = ri.Cvar_Get( "vid_ref", "gl", CVAR_ARCHIVE );	// KP-PORT: retail default is gl, was soft

	r_painskins = ri.Cvar_Get( "r_painskins", "1", CVAR_ARCHIVE );	// Kingpin -- KP-PORT: retail default is 1, was 2

	// KP-PORT: registration-completeness gap vs retail R_Register -- these 15 cvars
	// exist in the real ref_gl.dll's registration function but this port never called Cvar_Get
	// on them at all. Defaults/flags below are taken directly from the retail decompile
	// (decomp/ref_gl/10010D90_R_Register.c) except where noted. Most have NO renderer-side
	// consumer implemented yet in this port -- this is registration only.
	r_showbbox = ri.Cvar_Get( "r_showbbox", "0", 0 );
	r_detail_alpha = ri.Cvar_Get( "r_detail_alpha", "0.2", 0 );
	r_detail_scale = ri.Cvar_Get( "r_detail_scale", "8.0", 0 );
	r_detail_dist = ri.Cvar_Get( "r_detail_dist", "256", 0 );
	r_directional_lighting = ri.Cvar_Get( "r_directional_lighting", "2", CVAR_ARCHIVE );	// PATCH: default 2 (hybrid)	// Kingpin (also reg'd in menu.c/kpgame, idempotent)
	gl_reflections = ri.Cvar_Get( "gl_reflections", "1", 0 );
	gl_specular = ri.Cvar_Get( "gl_specular", "1", 0 );
	gl_test_specular = ri.Cvar_Get( "gl_test_specular", "0", 0 );
	gl_test_specpass = ri.Cvar_Get( "gl_test_specpass", "0", 0 );
	gl_specular_models = ri.Cvar_Get( "gl_specular_models", "0", CVAR_ARCHIVE );
	r_sfx_pause = ri.Cvar_Get( "r_sfx_pause", "0", 0 );
	r_debug_lighting = ri.Cvar_Get( "r_debug_lighting", "0", 0 );
	// PATCH (installer, 0x100111DF): default 4096, not archived (the client registers it first)
	gl_maxtexsize = ri.Cvar_Get( "gl_maxtexsize", "4096", 0 );
	gl_anisotropy = ri.Cvar_Get( "gl_anisotropy", "16", CVAR_ARCHIVE );	// PATCH
	gl_generatemipmap = ri.Cvar_Get( "gl_generatemipmap", "1", CVAR_ARCHIVE );	// PATCH
	gl_pow2 = ri.Cvar_Get( "gl_pow2", "0", 0 );		// PATCH: 1 = power-of-two textures only
	r_hires = ri.Cvar_Get( "r_hires", "1", CVAR_ARCHIVE );	// PATCH: hires/ replacement images and models
	burn_enabled = ri.Cvar_Get( "burn_enabled", "0", 0 );
	burn_r = ri.Cvar_Get( "burn_r", "1.0", 0 );
	burn_g = ri.Cvar_Get( "burn_g", "1.0", 0 );
	burn_b = ri.Cvar_Get( "burn_b", "1.0", 0 );

	ri.Cmd_AddCommand( "imagelist", GL_ImageList_f );
	ri.Cmd_AddCommand( "screenshot", GL_ScreenShot_f );
	ri.Cmd_AddCommand( "modellist", Mod_Modellist_f );
	ri.Cmd_AddCommand( "gl_strings", GL_Strings_f );
	ri.Cmd_AddCommand( "burn_pickcolor", R_BurnPickColor_f );	// KP-PORT: retail R_Register 0x10010D90
}

/*
==================
R_SetMode
==================
*/
qboolean R_SetMode (void)
{
	rserr_t err;
	qboolean fullscreen;

	if ( vid_fullscreen->modified && !gl_config.allow_cds )
	{
		ri.Con_Printf( PRINT_ALL, "R_SetMode() - CDS not allowed with this driver\n" );
		ri.Cvar_SetValue( "vid_fullscreen", !vid_fullscreen->value );
		vid_fullscreen->modified = false;
	}

	fullscreen = vid_fullscreen->value;

	vid_fullscreen->modified = false;
	gl_mode->modified = false;

	if ( ( err = GLimp_SetMode( &vid.width, &vid.height, gl_mode->value, fullscreen ) ) == rserr_ok )
	{
		gl_state.prev_mode = gl_mode->value;
	}
	else
	{
		if ( err == rserr_invalid_fullscreen )
		{
			ri.Cvar_SetValue( "vid_fullscreen", 0);
			vid_fullscreen->modified = false;
			ri.Con_Printf( PRINT_ALL, "ref_gl::R_SetMode() - fullscreen unavailable in this mode\n" );
			if ( ( err = GLimp_SetMode( &vid.width, &vid.height, gl_mode->value, false ) ) == rserr_ok )
				return true;
		}
		else if ( err == rserr_invalid_mode )
		{
			ri.Cvar_SetValue( "gl_mode", gl_state.prev_mode );
			gl_mode->modified = false;
			ri.Con_Printf( PRINT_ALL, "ref_gl::R_SetMode() - invalid mode\n" );
		}

		// try setting it back to something safe
		if ( ( err = GLimp_SetMode( &vid.width, &vid.height, gl_state.prev_mode, false ) ) != rserr_ok )
		{
			ri.Con_Printf( PRINT_ALL, "ref_gl::R_SetMode() - could not revert to safe mode\n" );
			return false;
		}
	}
	return true;
}

/*
===============
R_Init
===============
*/
int R_Init( void *hinstance, void *hWnd )
{	
	char renderer_buffer[1000];
	char vendor_buffer[1000];
	int		err;
	int		j;
	extern float r_turbsin[256];

	for ( j = 0; j < 256; j++ )
	{
		r_turbsin[j] *= 0.5;
	}

	ri.Con_Printf (PRINT_ALL, "ref_gl version: "REF_VERSION"\n");

	Draw_GetPalette ();

	R_Register();

	// initialize our QGL dynamic bindings
	if ( !QGL_Init( gl_driver->string ) )
	{
		QGL_Shutdown();
        ri.Con_Printf (PRINT_ALL, "ref_gl::R_Init() - could not load \"%s\"\n", gl_driver->string );
		return -1;
	}

	// initialize OS-specific parts of OpenGL
	if ( !GLimp_Init( hinstance, hWnd ) )
	{
		QGL_Shutdown();
		return -1;
	}

	// set our "safe" modes
	gl_state.prev_mode = 6;		// PATCH (0x10011696): 1024x768 (retail 3)

	// create the window and set up the context
	if ( !R_SetMode () )
	{
		QGL_Shutdown();
        ri.Con_Printf (PRINT_ALL, "ref_gl::R_Init() - could not R_SetMode()\n" );
		return -1;
	}

	ri.Vid_MenuInit();

	/*
	** get our various GL strings
	*/
	gl_config.vendor_string = qglGetString (GL_VENDOR);
	ri.Con_Printf (PRINT_ALL, "GL_VENDOR: %s\n", gl_config.vendor_string );
	gl_config.renderer_string = qglGetString (GL_RENDERER);
	ri.Con_Printf (PRINT_ALL, "GL_RENDERER: %s\n", gl_config.renderer_string );
	gl_config.version_string = qglGetString (GL_VERSION);
	ri.Con_Printf (PRINT_ALL, "GL_VERSION: %s\n", gl_config.version_string );
	gl_config.extensions_string = qglGetString (GL_EXTENSIONS);
	// PATCH (community patch v1.21p12, P:sub_1100B709): the texture limits
	// instead of the (huge) extension string
	{
		GLint	mx = 0;
		GLfloat	ma = 0;

		qglGetIntegerv (GL_MAX_TEXTURE_SIZE, &mx);
		gl_state.kp_maxtexsize = mx;
		gl_state.kp_maxaniso = 0;
		if (strstr (gl_config.extensions_string, "GL_EXT_texture_filter_anisotropic"))
		{
			qglGetFloatv (GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &ma);
			gl_state.kp_maxaniso = ma;
		}
		ri.Con_Printf (PRINT_ALL, "GL_MAX_TEXTURE_SIZE: %i\n", mx);
		ri.Con_Printf (PRINT_ALL, "GL_MAX_TEXTURE_MAX_ANISOTROPY: %g\n", ma);
	}

	// PATCH (report B1/D2): non-power-of-two textures unless gl_pow2
	if (strstr (gl_config.extensions_string, "GL_ARB_texture_non_power_of_two") && !gl_pow2->value)
	{
		gl_state.kp_npot = true;
		ri.Con_Printf (PRINT_ALL, "...using GL_ARB_texture_non_power_of_two\n");
	}
	else
	{
		gl_state.kp_npot = false;
		ri.Con_Printf (PRINT_ALL, "...ignoring GL_ARB_texture_non_power_of_two\n");
	}

	// PATCH (P:sub_1100B760): GL mipmap generation
	qglGenerateMipmap = NULL;
	if (gl_generatemipmap->value)
		qglGenerateMipmap = (void (APIENTRY *)(GLenum)) qwglGetProcAddress ("glGenerateMipmap");

	Q_strlcpy( renderer_buffer, gl_config.renderer_string, sizeof(renderer_buffer) );
	kp_strlwr( renderer_buffer );

	Q_strlcpy( vendor_buffer, gl_config.vendor_string, sizeof(vendor_buffer) );
	kp_strlwr( vendor_buffer );

	if ( strstr( renderer_buffer, "voodoo" ) )
	{
		if ( !strstr( renderer_buffer, "rush" ) )
			gl_config.renderer = GL_RENDERER_VOODOO;
		else
			gl_config.renderer = GL_RENDERER_VOODOO_RUSH;
	}
	else if ( strstr( vendor_buffer, "sgi" ) )
		gl_config.renderer = GL_RENDERER_SGI;
	else if ( strstr( renderer_buffer, "permedia" ) )
		gl_config.renderer = GL_RENDERER_PERMEDIA2;
	else if ( strstr( renderer_buffer, "glint" ) )
		gl_config.renderer = GL_RENDERER_GLINT_MX;
	else if ( strstr( renderer_buffer, "glzicd" ) )
		gl_config.renderer = GL_RENDERER_REALIZM;
	else if ( strstr( renderer_buffer, "gdi" ) )
		gl_config.renderer = GL_RENDERER_MCD;
	else if ( strstr( renderer_buffer, "pcx2" ) )
		gl_config.renderer = GL_RENDERER_PCX2;
	else if ( strstr( renderer_buffer, "verite" ) )
		gl_config.renderer = GL_RENDERER_RENDITION;
	else
		gl_config.renderer = GL_RENDERER_OTHER;

	if ( toupper( gl_monolightmap->string[1] ) != 'F' )
	{
		if ( gl_config.renderer == GL_RENDERER_PERMEDIA2 )
		{
			ri.Cvar_Set( "gl_monolightmap", "A" );
			ri.Con_Printf( PRINT_ALL, "...using gl_monolightmap 'a'\n" );
		}
		else if ( gl_config.renderer & GL_RENDERER_POWERVR ) 
		{
			ri.Cvar_Set( "gl_monolightmap", "0" );
		}
		else
		{
			ri.Cvar_Set( "gl_monolightmap", "0" );
		}
	}

	// power vr can't have anything stay in the framebuffer, so
	// the screen needs to redraw the tiled background every frame
	if ( gl_config.renderer & GL_RENDERER_POWERVR ) 
	{
		ri.Cvar_Set( "scr_drawall", "1" );
	}
	else
	{
		ri.Cvar_Set( "scr_drawall", "0" );
	}

#ifdef __linux__
	ri.Cvar_SetValue( "gl_finish", 1 );
#endif

	// MCD has buffering issues
	if ( gl_config.renderer == GL_RENDERER_MCD )
	{
		ri.Cvar_SetValue( "gl_finish", 1 );
	}

	if ( gl_config.renderer & GL_RENDERER_3DLABS )
	{
		if ( gl_3dlabs_broken->value )
			gl_config.allow_cds = false;
		else
			gl_config.allow_cds = true;
	}
	else
	{
		gl_config.allow_cds = true;
	}

	if ( gl_config.allow_cds )
		ri.Con_Printf( PRINT_ALL, "...allowing CDS\n" );
	else
		ri.Con_Printf( PRINT_ALL, "...disabling CDS\n" );

	/*
	** grab extensions
	*/
	if ( strstr( gl_config.extensions_string, "GL_EXT_compiled_vertex_array" ) || 
		 strstr( gl_config.extensions_string, "GL_SGI_compiled_vertex_array" ) )
	{
		ri.Con_Printf( PRINT_ALL, "...enabling GL_EXT_compiled_vertex_array\n" );
		qglLockArraysEXT = ( void * ) qwglGetProcAddress( "glLockArraysEXT" );
		qglUnlockArraysEXT = ( void * ) qwglGetProcAddress( "glUnlockArraysEXT" );
	}
	else
	{
		ri.Con_Printf( PRINT_ALL, "...GL_EXT_compiled_vertex_array not found\n" );
	}

#ifdef _WIN32
	// PATCH (community patch v1.21p12, P:sub_1100B760): wglSwapIntervalEXT is
	// fetched directly (modern drivers list WGL extensions only through
	// wglGetExtensionsStringEXT), and WGL_EXT_swap_control_tear enables
	// adaptive vsync (gl_swapinterval -1)
	qwglSwapIntervalEXT = ( BOOL (WINAPI *)(int)) qwglGetProcAddress( "wglSwapIntervalEXT" );
	if ( qwglSwapIntervalEXT )
		ri.Con_Printf( PRINT_ALL, "...enabling WGL_EXT_swap_control\n" );
	else
		ri.Con_Printf( PRINT_ALL, "...WGL_EXT_swap_control not found\n" );
	{
		const char * (WINAPI *getext)(void) = ( const char * (WINAPI *)(void) ) qwglGetProcAddress( "wglGetExtensionsStringEXT" );
		const char *s = getext ? getext() : NULL;

		gl_state.kp_swaptear = ( s && strstr( s, "WGL_EXT_swap_control_tear" ) ) ? true : false;
		if ( gl_state.kp_swaptear )
			ri.Con_Printf( PRINT_ALL, "...WGL_EXT_swap_control_tear available (gl_swapinterval -1)\n" );
	}
	gl_swapinterval->modified = true;
#endif

	if ( strstr( gl_config.extensions_string, "GL_EXT_point_parameters" ) )
	{
		if ( gl_ext_pointparameters->value )
		{
			qglPointParameterfEXT = ( void (APIENTRY *)( GLenum, GLfloat ) ) qwglGetProcAddress( "glPointParameterfEXT" );
			qglPointParameterfvEXT = ( void (APIENTRY *)( GLenum, const GLfloat * ) ) qwglGetProcAddress( "glPointParameterfvEXT" );
			ri.Con_Printf( PRINT_ALL, "...using GL_EXT_point_parameters\n" );
		}
		else
		{
			ri.Con_Printf( PRINT_ALL, "...ignoring GL_EXT_point_parameters\n" );
		}
	}
	else
	{
		ri.Con_Printf( PRINT_ALL, "...GL_EXT_point_parameters not found\n" );
	}

#ifdef __linux__
	if ( strstr( gl_config.extensions_string, "3DFX_set_global_palette" ))
	{
		if ( gl_ext_palettedtexture->value )
		{
			ri.Con_Printf( PRINT_ALL, "...using 3DFX_set_global_palette\n" );
			qgl3DfxSetPaletteEXT = ( void ( APIENTRY * ) (GLuint *) )qwglGetProcAddress( "gl3DfxSetPaletteEXT" );
			qglColorTableEXT = Fake_glColorTableEXT;
		}
		else
		{
			ri.Con_Printf( PRINT_ALL, "...ignoring 3DFX_set_global_palette\n" );
		}
	}
	else
	{
		ri.Con_Printf( PRINT_ALL, "...3DFX_set_global_palette not found\n" );
	}
#endif

	if ( !qglColorTableEXT &&
		strstr( gl_config.extensions_string, "GL_EXT_paletted_texture" ) && 
		strstr( gl_config.extensions_string, "GL_EXT_shared_texture_palette" ) )
	{
		if ( gl_ext_palettedtexture->value )
		{
			ri.Con_Printf( PRINT_ALL, "...using GL_EXT_shared_texture_palette\n" );
			qglColorTableEXT = ( void ( APIENTRY * ) ( int, int, int, int, int, const void * ) ) qwglGetProcAddress( "glColorTableEXT" );
		}
		else
		{
			ri.Con_Printf( PRINT_ALL, "...ignoring GL_EXT_shared_texture_palette\n" );
		}
	}
	else
	{
		ri.Con_Printf( PRINT_ALL, "...GL_EXT_shared_texture_palette not found\n" );
	}

	// port: GL_ARB_texture_env_combine lets the lightmap unit keep the
	// texture's alpha (KP_LightmapTexEnv, gl_rsurf.c)
	gl_state.texenv_combine = ( strstr( gl_config.extensions_string, "GL_ARB_texture_env_combine" )
		|| strstr( gl_config.extensions_string, "GL_EXT_texture_env_combine" ) ) ? true : false;

	if ( strstr( gl_config.extensions_string, "GL_ARB_multitexture" ) )
	{
		if ( gl_ext_multitexture->value )
		{
			ri.Con_Printf( PRINT_ALL, "...using GL_ARB_multitexture\n" );
			qglMTexCoord2fSGIS = ( void * ) qwglGetProcAddress( "glMultiTexCoord2fARB" );
			qglActiveTextureARB = ( void * ) qwglGetProcAddress( "glActiveTextureARB" );
			qglClientActiveTextureARB = ( void * ) qwglGetProcAddress( "glClientActiveTextureARB" );
			GL_TEXTURE0 = GL_TEXTURE0_ARB;
			GL_TEXTURE1 = GL_TEXTURE1_ARB;
		}
		else
		{
			ri.Con_Printf( PRINT_ALL, "...ignoring GL_ARB_multitexture\n" );
		}
	}
	else
	{
		ri.Con_Printf( PRINT_ALL, "...GL_ARB_multitexture not found\n" );
	}

	if ( strstr( gl_config.extensions_string, "GL_SGIS_multitexture" ) )
	{
		if ( qglActiveTextureARB )
		{
			ri.Con_Printf( PRINT_ALL, "...GL_SGIS_multitexture deprecated in favor of ARB_multitexture\n" );
		}
		else if ( gl_ext_multitexture->value )
		{
			ri.Con_Printf( PRINT_ALL, "...using GL_SGIS_multitexture\n" );
			qglMTexCoord2fSGIS = ( void * ) qwglGetProcAddress( "glMTexCoord2fSGIS" );
			qglSelectTextureSGIS = ( void * ) qwglGetProcAddress( "glSelectTextureSGIS" );
			GL_TEXTURE0 = GL_TEXTURE0_SGIS;
			GL_TEXTURE1 = GL_TEXTURE1_SGIS;
		}
		else
		{
			ri.Con_Printf( PRINT_ALL, "...ignoring GL_SGIS_multitexture\n" );
		}
	}
	else
	{
		ri.Con_Printf( PRINT_ALL, "...GL_SGIS_multitexture not found\n" );
	}

	GL_SetDefaultState();

	KPFog_BindGL ();	// Kingpin: bind glFog* (needs a live GL context)

	/*
	** draw our stereo patterns
	*/
	// KP-PORT: retail R_Init (0x100115F0) does call it (Q2 3.21 had it in
	// #if 0); it only draws on Intergraph cards with stereo enabled
	GL_DrawStereoPattern();

	GL_InitImages ();
	Mod_Init ();
	R_InitParticleTexture ();
	Draw_InitLocal ();

	err = qglGetError();
	if ( err != GL_NO_ERROR )
		ri.Con_Printf (PRINT_ALL, "glGetError() = 0x%x\n", err);

	return true;	// KP-PORT: returned garbage; the engine treats -1 as failure
}

/*
===============
R_Shutdown
===============
*/
void R_Shutdown (void)
{	
	ri.Cmd_RemoveCommand ("modellist");
	ri.Cmd_RemoveCommand ("screenshot");
	ri.Cmd_RemoveCommand ("imagelist");
	ri.Cmd_RemoveCommand ("gl_strings");
	ri.Cmd_RemoveCommand ("burn_pickcolor");

	Mod_FreeAll ();

	GL_ShutdownImages ();

	/*
	** shut down OS specific OpenGL stuff like contexts, etc.
	*/
	GLimp_Shutdown();

	/*
	** shutdown our QGL subsystem
	*/
	QGL_Shutdown();
}



/*
@@@@@@@@@@@@@@@@@@@@@
R_BeginFrame
@@@@@@@@@@@@@@@@@@@@@
*/
void R_BeginFrame( float camera_separation )
{

	gl_state.camera_separation = camera_separation;

	/*
	** change modes if necessary
	*/
	// PATCH (community patch v1.21p12, re.Init hook): a gl_multisample change
	// needs a new window and pixel format
	{
		static cvar_t	*ms;

		if (!ms)
			ms = ri.Cvar_Get ("gl_multisample", "1", CVAR_ARCHIVE);
		if (ms->modified)
		{
			ms->modified = false;
			vid_fullscreen->modified = true;
		}
	}

	if ( gl_mode->modified || vid_fullscreen->modified )
	{	// FIXME: only restart if CDS is required
		cvar_t	*ref;

		ref = ri.Cvar_Get ("vid_ref", "gl", 0);
		ref->modified = true;
	}

	if ( gl_log->modified )
	{
		GLimp_EnableLogging( gl_log->value );
		gl_log->modified = false;
	}

	if ( gl_log->value )
	{
		GLimp_LogNewFrame();
	}

	/*
	** update 3Dfx gamma -- it is expected that a user will do a vid_restart
	** after tweaking this value
	*/
	if ( vid_gamma->modified )
	{
		vid_gamma->modified = false;

		// KP-PORT: retail 0x10011E60 -- only for the 3dfxgl minidriver and only
		// when it has no wglSetDeviceGammaRamp (dword_1006793C)
		if ( !qwglSetDeviceGammaRampEXT && !Q_stricmp( gl_driver->string, "3dfxgl" ) )
		{
			char envbuffer[1024];
			float g;

			g = 2.00 * ( 0.8 - ( vid_gamma->value - 0.5 ) ) + 1.0F;
			Com_sprintf( envbuffer, sizeof(envbuffer), "SSTV2_GAMMA=%f", g );
			Q_putenv( envbuffer );
			Com_sprintf( envbuffer, sizeof(envbuffer), "SST_GAMMA=%f", g );
			Q_putenv( envbuffer );
		}
	}

	GLimp_BeginFrame( camera_separation );

	/*
	** go into 2D mode
	*/
	qglViewport (0,0, vid.width, vid.height);
	qglMatrixMode(GL_PROJECTION);
    qglLoadIdentity ();
	qglOrtho  (0, vid.width, vid.height, 0, -99999, 99999);
	qglMatrixMode(GL_MODELVIEW);
    qglLoadIdentity ();
	qglDisable (GL_DEPTH_TEST);
	qglDisable (GL_CULL_FACE);
	// PATCH (community patch v1.21p12, P:sub_1100A639 at 0x10012030): blend
	// func reset, alpha test left off, no pending see-through state
	qglDisable (GL_BLEND);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglDisable (GL_ALPHA_TEST);
	if (gl_state.stencil_bits)
		qglDisable (GL_STENCIL_TEST);
	GL_EnableMultitexture (false);
	r_alpha_surfaces = NULL;
	kp_trans_pending = 0;
	kp_fx_stage = 0;
	qglColor4f (1,1,1,1);

	/*
	** draw buffer stuff
	*/
	if ( gl_drawbuffer->modified )
	{
		gl_drawbuffer->modified = false;

		if ( gl_state.camera_separation == 0 || !gl_state.stereo_enabled )
		{
			if ( Q_stricmp( gl_drawbuffer->string, "GL_FRONT" ) == 0 )
				qglDrawBuffer( GL_FRONT );
			else
				qglDrawBuffer( GL_BACK );
		}
	}

	/*
	** texturemode stuff
	*/
	if ( gl_texturemode->modified )
	{
		GL_TextureMode( gl_texturemode->string );
		gl_texturemode->modified = false;
	}


	/*
	** swapinterval stuff
	*/
	GL_UpdateSwapInterval();

	KP_UpdateAnisotropy ();		// PATCH: live gl_anisotropy
	KP_CheckCrosshairColor ();	// PATCH: crosshaircolor on/off reloads the crosshair

	//
	// clear screen if desired
	//
	// KP-PORT: the fog (and its clear colour) is set per 3D view in
	// R_RenderView as retail 0x100109D0, so this clear uses the colour
	// the previous view left, as in retail
	R_Clear ();
}

/*
=============
R_SetPalette
=============
*/
unsigned r_rawpalette[256];

void R_SetPalette ( const unsigned char *palette)
{
	int		i;

	byte *rp = ( byte * ) r_rawpalette;

	if ( palette )
	{
		for ( i = 0; i < 256; i++ )
		{
			rp[i*4+0] = palette[i*3+0];
			rp[i*4+1] = palette[i*3+1];
			rp[i*4+2] = palette[i*3+2];
			rp[i*4+3] = 0xff;
		}
	}
	else
	{
		for ( i = 0; i < 256; i++ )
		{
			rp[i*4+0] = d_8to24table[i] & 0xff;
			rp[i*4+1] = ( d_8to24table[i] >> 8 ) & 0xff;
			rp[i*4+2] = ( d_8to24table[i] >> 16 ) & 0xff;
			rp[i*4+3] = 0xff;
		}
	}
	GL_SetTexturePalette( r_rawpalette );

	qglClearColor (0,0,0,0);
	qglClear (GL_COLOR_BUFFER_BIT);
	qglClearColor (1,0, 0.5 , 0.5);
}

/*
** R_DrawBeam
*/
void R_DrawBeam( entity_t *e )
{
#define NUM_BEAM_SEGS 6

	int	i;
	float r, g, b;

	vec3_t perpvec;
	vec3_t direction, normalized_direction;
	vec3_t	start_points[NUM_BEAM_SEGS], end_points[NUM_BEAM_SEGS];
	vec3_t oldorigin, origin;

	oldorigin[0] = e->oldorigin[0];
	oldorigin[1] = e->oldorigin[1];
	oldorigin[2] = e->oldorigin[2];

	origin[0] = e->origin[0];
	origin[1] = e->origin[1];
	origin[2] = e->origin[2];

	normalized_direction[0] = direction[0] = oldorigin[0] - origin[0];
	normalized_direction[1] = direction[1] = oldorigin[1] - origin[1];
	normalized_direction[2] = direction[2] = oldorigin[2] - origin[2];

	if ( VectorNormalize( normalized_direction ) == 0 )
		return;

	PerpendicularVector( perpvec, normalized_direction );
	VectorScale( perpvec, e->frame / 2, perpvec );

	for ( i = 0; i < 6; i++ )
	{
		RotatePointAroundVector( start_points[i], normalized_direction, perpvec, (360.0/NUM_BEAM_SEGS)*i );
		VectorAdd( start_points[i], origin, start_points[i] );
		VectorAdd( start_points[i], direction, end_points[i] );
	}

	qglDisable( GL_TEXTURE_2D );
	qglEnable( GL_BLEND );
	qglDepthMask( GL_FALSE );

	r = ( d_8to24table[e->skinnum & 0xFF] ) & 0xFF;
	g = ( d_8to24table[e->skinnum & 0xFF] >> 8 ) & 0xFF;
	b = ( d_8to24table[e->skinnum & 0xFF] >> 16 ) & 0xFF;

	r *= 1/255.0F;
	g *= 1/255.0F;
	b *= 1/255.0F;

	qglColor4f( r, g, b, e->alpha );

	qglBegin( GL_TRIANGLE_STRIP );
	for ( i = 0; i < NUM_BEAM_SEGS; i++ )
	{
		qglVertex3fv( start_points[i] );
		qglVertex3fv( end_points[i] );
		qglVertex3fv( start_points[(i+1)%NUM_BEAM_SEGS] );
		qglVertex3fv( end_points[(i+1)%NUM_BEAM_SEGS] );
	}
	qglEnd();

	qglEnable( GL_TEXTURE_2D );
	qglDisable( GL_BLEND );
	qglDepthMask( GL_TRUE );
}

//===================================================================


void	R_BeginRegistration (char *map);
struct model_s	*R_RegisterModel (char *name);
struct image_s	*R_RegisterSkin (char *name);
void R_SetSky (char *name, float rotate, vec3_t axis);
void	R_EndRegistration (void);

void	R_RenderFrame (refdef_t *fd);

struct image_s	*Draw_FindPic (char *name);

void	Draw_Pic (int x, int y, char *name);
void	Draw_Char (int x, int y, int c);
void	Draw_TileClear (int x, int y, int w, int h, char *name);
void	Draw_Fill (int x, int y, int w, int h, int c);
void	Draw_FadeScreen (void);

/*
@@@@@@@@@@@@@@@@@@@@@
GetRefAPI

@@@@@@@@@@@@@@@@@@@@@
*/
refexport_t GetRefAPI (refimport_t rimp )
{
	refexport_t	re;

	ri = rimp;

	re.api_version = API_VERSION;

	re.BeginRegistration = R_BeginRegistration;
	re.RegisterModel = R_RegisterModel;
	re.RegisterSkin = R_RegisterSkin;
	re.RegisterPic = Draw_FindPic;
	re.SetSky = R_SetSky;
	re.RegisterSprites = R_RegisterSprites;		// Kingpin
	re.RegisterPainSkins = R_RegisterPainSkins;	// Kingpin, kp_fog.c (retail 0x1000CBD0)
	// KP-PORT (RefAPI sprite/decal spawner wiring): real
	// dword_48269C implementation (retail ref_gl.dll sub_1000D980), decompile-
	// confirmed as the LAST field of refexport_t -- see client/ref.h's
	// refexport_t.SpawnSprite comment for the full struct-position evidence.
	re.SpawnSprite = R_SpawnSprite;
	re.FogBrush = R_FogBrush;	// KP-PORT: retail's unfilled slot 32 (kp_fog.c)
	re.SetOrtho2D = R_SetOrtho2D;		// PATCH: HUD virtual screen
	re.DrawStretchPicColor = Draw_StretchPicColor;	// PATCH: crosshair colour
	re.SetVidSize = R_SetVidSize;		// PATCH: in-place window resize
	re.FlushAll = R_FlushAll;			// PATCH: game directory change
	re.ClearDepth = R_ClearDepth;		// KP-PORT: retail dword 12 (QGL_Clear)
	re.EndRegistration = R_EndRegistration;

	re.RenderFrame = R_RenderFrame;

	re.DrawGetPicSize = Draw_GetPicSize;
	re.DrawPic = Draw_Pic;
	re.DrawStretchPic = Draw_StretchPic;
	re.DrawChar = Draw_Char;

	// Kingpin draw family
	re.DrawPicTransparent = Draw_PicTransparent;
	re.DrawStretchPicAlpha = Draw_StretchPicAlpha;
	re.DrawChar_Special = DrawChar_Special;
	re.DrawChar_NoteFont = DrawChar_NoteFont;
	re.DrawCharOverload = DrawChar_11x11;
	re.DrawFillAlpha = Draw_FillAlpha;

	re.DrawTileClear = Draw_TileClear;
	re.DrawFill = Draw_Fill;
	re.DrawFadeScreen= Draw_FadeScreen;

	re.DrawStretchRaw = Draw_StretchRaw;

	re.Init = R_Init;
	re.Shutdown = R_Shutdown;

	re.CinematicSetPalette = R_SetPalette;
	re.BeginFrame = R_BeginFrame;
	re.EndFrame = R_EndFrame;	// KP-PORT: retail 0x100123F0

	re.AppActivate = GLimp_AppActivate;

	Swap_Init ();

	return re;
}


#ifndef REF_HARD_LINKED
// this is only here so the functions in q_shared.c and q_shwin.c can link
void Sys_Error (char *error, ...)
{
	va_list		argptr;
	char		text[1024];

	va_start (argptr, error);
	Q_vsnprintf (text, sizeof(text), error, argptr);
	va_end (argptr);

	ri.Sys_Error (ERR_FATAL, "%s", text);
}

void Com_Printf (char *fmt, ...)
{
	va_list		argptr;
	char		text[1024];

	va_start (argptr, fmt);
	Q_vsnprintf (text, sizeof(text), fmt, argptr);
	va_end (argptr);

	ri.Con_Printf (PRINT_ALL, "%s", text);
}

#endif
