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
// gl_mesh.c: triangle model functions

#include "gl_local.h"

// Kingpin: Q2 mission-pack render flags without Kingpin equivalents.
// Inert (0) until the ref_gl Kingpin port replaces this file's shell logic.
#define RF_SHELL_DOUBLE		0
#define RF_SHELL_HALF_DAM	0
#define RF_IR_VISIBLE		0
#define RDF_IRGOGGLES		0

/*
=============================================================

  ALIAS MODELS

=============================================================
*/

#define NUMVERTEXNORMALS	162

float	r_avertexnormals[NUMVERTEXNORMALS][3] = {
#include "anorms.h"
};

typedef float vec4_t[4];

static	vec4_t	s_lerped[MAX_VERTS];
//static	vec3_t	lerped[MAX_VERTS];

// KP-PORT: chrome/glass environment-map pass (RF_REFL_MAP).
// Set while R_DrawAliasModel runs its texture_map == 1 pass; the frame-lerp
// loops then emit sphere-map texcoords (retail sub_10020750) instead of the
// skin's, and skip per-object skin binds and model sfx.
static	int		kp_envmap_pass;
static	void	KP_EnvMapSetup (void);
static	void	KP_EnvMapTexCoord (int index, int newnormal, int oldnormal, float backlerp);
static	float	kp_env_st[MAX_VERTS][2];
extern	image_t	*tex_reflmap;
extern	image_t	*tex_specular;

vec3_t	shadevector;
float	shadelight[3];

// precalculated dot products for quantized angles
#define SHADEDOT_QUANT 16
float	r_avertexnormal_dots[SHADEDOT_QUANT][256] =
#include "anormtab.h"
;

float	*shadedots = r_avertexnormal_dots[0];

// ============================================================================
// KP-PORT ("junior" directional-lighting green-tint bug,
// full accurate port): Kingpin's real-time colored per-vertex directional
// lighting system for alias/MDX models, ported from retail ref_gl.dll's
// R_DrawAliasModel (0x10009680), sub_10020640 (rotation matrix builder),
// sub_10006C20 (per-entity light prep) and sub_10007370 (per-vertex lit
// color) -- all fully decompiled and cited on each function below. Gated by
// cvar r_directional_lighting (already registered, gl_rmain.c) and
// per-entity RF2_DIR_LIGHTS (game/q_shared.h), matching retail's real
// activation gate exactly (R_DrawAliasModel 0x10009680: dword_100FA53C).
//
// Coverage: the top-3 junior selection (weight sort), the world-dlight layer
// (replaced by the community patch's version, see below) and the per-vertex
// cache are all ported. sub_10007370's specular branch (its a5 != 0 path),
// dead in retail, is available as an option (gl_specular_models,
// KP_VertexSpecular).
//
// KP-PORT: CORRECTION -- the note below is wrong. Retail's
// CL_ParseDelta writes the junior position from the CS_JUNIORS table into
// light_orgs (entity_state dwords 190..198), so light_orgs IS the light's map
// position client-side. The old (0,0,0) assumption made every junior "shine"
// from the world origin with a negative weight, turning models black.
// Original (superseded) note:
// entity_t.model_lighting.light_orgs[] is NEVER populated on the client in
// retail either -- confirmed by decompiling retail's real CL_ParseDelta
// (kingpin.exe 0x402940) and CL_AddPacketEntities (0x4056A0): the
// U_MODEL_LIGHTING wire block only ever transmits light_indexes/light_vecs/
// light_colors/light_intensities/light_styles/num_dir_lights, and
// CL_AddPacketEntities copies the whole 140-byte model_lighting_t struct
// verbatim (qmemcpy) with no light_orgs reconstruction anywhere. So
// light_orgs reads as (0,0,0) client-side in BOTH retail and this port --
// this is retail's actual real behavior (every junior light's "direction"
// on the client ends up computed relative to world-origin (0,0,0), not the
// light's real map position), not a bug to work around.
// ============================================================================

#define KP_MAX_DIR_LIGHTS MAX_MODEL_DIR_LIGHTS

qboolean	kp_dir_lighting_active;
static	float		kp_dir_light_matrix[9];
#define KP_MAX_LIT_SLOTS 12		// KP-PORT: retail sub_10006C20 total slots (juniors + dlights)
static	vec3_t		kp_dir_light_dirs[KP_MAX_LIT_SLOTS];
static	vec3_t		kp_dir_light_colors[KP_MAX_LIT_SLOTS];
static	vec3_t		kp_dir_light_orgs[KP_MAX_LIT_SLOTS];	// KP-PORT: world positions, for the directional MDX shadow
static	qboolean	kp_dir_light_omni[KP_MAX_LIT_SLOTS];	// KP-PORT: see dlight pass
static	vec3_t		kp_dir_light_raw[KP_MAX_LIT_SLOTS];		// KP-PORT: unweighted colour (retail 0x100F4400), specular
static	int			kp_num_dir_lights;
static	vec3_t		kp_amb;			// PATCH: hybrid ambient floor colour
extern	vec3_t		pointcolor;		// gl_light.c, set by RecursiveLightPoint
static	vec3_t		kp_flat_add;	// PATCH: flat light from origin dlights / own muzzle flash
extern int RecursiveLightPoint (mnode_t *node, vec3_t start, vec3_t end);
static	qboolean	kp_dir_menu;	// PATCH: RDF_NOWORLDMODEL(ALPHA) view, no dlights/floor/clamp

// PATCH (community patch v1.21p12, P:sub_11007FF5/8018/803A): bright team
// skins at 150% -- the per-vertex light is a flat 0.75, doubled by
// GL_RGB_SCALE in the texture combiner (R_DrawAliasModel).
#define KP_SHADEDOT(v)	((currententity->flags & RF_BRIGHTTEAM) ? 0.75f : shadedots[verts[v].lightnormalindex])

static	qboolean	kp_vertex_lit_cached[MAX_VERTS];
static	vec3_t		kp_vertex_lit_color[MAX_VERTS];

// KP-PORT: model specular (gl_specular_models, see KP_VertexSpecular)
static	qboolean	kp_spec_on;
static	qboolean	kp_spec_pervertex;
static	vec3_t		kp_spec_eye;		// model space
static	float		kp_spec_axis[9];
static	qboolean	kp_spec_flip;		// MD2: model space X mirrored, as the light dirs
static void KP_EntityAxis (float m[9]);
static void KP_ModelToWorld (const float m[9], const float *v, vec3_t out);
static void KP_SpecToModel (const vec3_t w, vec3_t out);

/*
=============
KP_BuildDirLightMatrix

Ported from retail ref_gl.dll sub_10020640 @ 0x10020640
(decomp/ref_gl/10020640_sub_10020640.c). Builds the world->model space
rotation matrix used to rotate each junior light's world-space direction
into the entity's local model space for the per-vertex dot product below.

neg_angles must be the entity's angles pre-negated by the caller
(VectorScale(angles, -1, neg_angles)), exactly matching retail's own
calling convention (R_DrawAliasModel 0x10009680). Inside retail's real
function, pitch and roll get negated a SECOND time (net: original sign
used), while yaw does not (net: negated yaw used) -- this looks like an
asymmetry at first glance, but it's retail's real, decompile-confirmed
behavior, so it's preserved exactly rather than "cleaned up".
=============
*/
static void KP_BuildDirLightMatrix (vec3_t neg_angles)
{
	float sy = sin (neg_angles[YAW]   * (M_PI / 180.0));
	float cy = cos (neg_angles[YAW]   * (M_PI / 180.0));
	float sp = sin (neg_angles[PITCH] * -(M_PI / 180.0));
	float cp = cos (neg_angles[PITCH] * -(M_PI / 180.0));
	float sr = sin (neg_angles[ROLL]  * -(M_PI / 180.0));
	float cr = cos (neg_angles[ROLL]  * -(M_PI / 180.0));

	kp_dir_light_matrix[0] = sr*sp*sy + cr*cy;
	kp_dir_light_matrix[1] = sr*sp*cy - cr*sy;
	kp_dir_light_matrix[2] = sr*cp;
	kp_dir_light_matrix[3] = cp*sy;
	kp_dir_light_matrix[4] = cp*cy;
	kp_dir_light_matrix[5] = -sp;
	kp_dir_light_matrix[6] = cr*sp*sy - sr*cy;
	kp_dir_light_matrix[7] = cr*sp*cy - sr*sy;
	kp_dir_light_matrix[8] = cr*cp;
}

/*
=============
KP_PrepareDirLighting

Ported from retail ref_gl.dll sub_10006C20 @ 0x10006C20
(decomp/ref_gl/10006C20_sub_10006C20.c), scoped to the model_lighting
("junior") lights plus the dlight layer -- see the note at the top of this
block; also sets up the optional specular (KP_VertexSpecular).

Fills kp_dir_light_dirs[]/kp_dir_light_colors[]/kp_num_dir_lights from
e->model_lighting, ready for KP_VertexDirLight's per-vertex dot product.
Also resets the per-vertex lit-color cache (kp_vertex_lit_cached[]) --
retail's sub_10006C20 clears its own equivalent cache (byte_100ED120[])
at the very top, once per entity draw, for exactly the same reason: a
model_lighting-lit vertex shared by multiple triangle strips/fans must
only be lit once per entity, not once per strip that references it.
=============
*/
// KP-PORT: add one selected junior (retail sub_10006C20 second pass)
static void KP_AddDirLight (model_lighting_t *ml, int i, float weight, vec3_t world_dir)
{
	vec3_t	color;

	VectorCopy (ml->light_colors[i], color);
	if (r_worldmodel && r_newrefdef.lightstyles)
	{
		lightstyle_t *ls = &r_newrefdef.lightstyles[ml->light_styles[i]];
		color[0] *= ls->rgb[0];
		color[1] *= ls->rgb[1];
		color[2] *= ls->rgb[2];
	}
	VectorScale (color, weight, kp_dir_light_colors[kp_num_dir_lights]);
	VectorCopy (ml->light_colors[i], kp_dir_light_raw[kp_num_dir_lights]);
	kp_dir_light_omni[kp_num_dir_lights] = false;
	VectorCopy (ml->light_orgs[i], kp_dir_light_orgs[kp_num_dir_lights]);

	kp_dir_light_dirs[kp_num_dir_lights][0] =
		kp_dir_light_matrix[0]*world_dir[0] + kp_dir_light_matrix[1]*world_dir[1] + kp_dir_light_matrix[2]*world_dir[2];
	kp_dir_light_dirs[kp_num_dir_lights][1] =
		kp_dir_light_matrix[3]*world_dir[0] + kp_dir_light_matrix[4]*world_dir[1] + kp_dir_light_matrix[5]*world_dir[2];
	kp_dir_light_dirs[kp_num_dir_lights][2] =
		kp_dir_light_matrix[6]*world_dir[0] + kp_dir_light_matrix[7]*world_dir[1] + kp_dir_light_matrix[8]*world_dir[2];

	kp_num_dir_lights++;
}

static void KP_PrepareDirLighting (entity_t *e)
{
	model_lighting_t *ml = &e->model_lighting;
	int		i, n;

	memset (kp_vertex_lit_cached, 0, sizeof(kp_vertex_lit_cached));
	kp_spec_on = false;

	kp_num_dir_lights = 0;
	n = ml->num_dir_lights;
	if (n < 0)
		n = 0;
	if (n > KP_MAX_DIR_LIGHTS)
		n = KP_MAX_DIR_LIGHTS;

	// KP-PORT: retail sub_10006C20's selection pass. Three slots
	// start at weight 0 / index -1; each light's weight (intensity - distance)
	// / 255 is insertion-sorted in only if it is STRICTLY greater than a slot's
	// weight -- so lights out of range (weight <= 0) are never used.
	{
		int		sel[KP_MAX_DIR_LIGHTS];
		float	selw[KP_MAX_DIR_LIGHTS];
		int		k, m;

		for (k = 0; k < KP_MAX_DIR_LIGHTS; k++)
		{
			sel[k] = -1;
			selw[k] = 0;
		}
		for (i = 0; i < n; i++)
		{
			vec3_t	d;
			float	w;

			VectorSubtract (e->origin, ml->light_orgs[i], d);
			w = (ml->light_intensities[i] - VectorLength (d)) * (1.0f / 255.0f);
			for (k = 0; k < KP_MAX_DIR_LIGHTS; k++)
			{
				if (w > selw[k])
				{
					for (m = KP_MAX_DIR_LIGHTS - 1; m > k; m--)
					{
						sel[m] = sel[m-1];
						selw[m] = selw[m-1];
					}
					sel[k] = i;
					selw[k] = w;
					break;
				}
			}
		}

		for (k = 0; k < KP_MAX_DIR_LIGHTS; k++)
		{
			vec3_t	world_dir;
			float	weight;
			vec3_t	color;

			if (sel[k] == -1)
				continue;
			i = sel[k];
			weight = selw[k];
			VectorSubtract (ml->light_orgs[i], e->origin, world_dir);
			VectorNormalize (world_dir);
			KP_AddDirLight (ml, i, weight, world_dir);
		}
	}

	// PATCH (community patch v1.21p12, P:sub_1100B100 over retail
	// 0x1000713C..0x10007354): replaces retail's world-dlight pass. Retail
	// (still in kingpin-src-vanilla) weighted dlights by (0.6*I - d)/256,
	// multiplied them by a running max-component sum and -- the visible bug --
	// lit the model from the direction of the last junior (or stack garbage),
	// so muzzle flashes/explosions did not show on dir-lit players/NPCs.
	// The patch:
	//  - adds no dlights at all in menus (RDF_NOWORLDMODEL|RDF_NOWORLDMODELALPHA);
	//  - skips a dlight sitting exactly at the entity origin (added flat, per
	//    vertex, in KP_VertexDirLight);
	//  - raises the light by 30 for the view weapon;
	//  - uses the real direction, weight (I - d)/255, colour*weight;
	// then sets the hybrid ambient floor and flips X for MD2 models.
	if (r_newrefdef.rdflags & (RDF_NOWORLDMODEL | RDF_NOWORLDMODELALPHA))
	{
		kp_dir_menu = true;
		return;
	}
	kp_dir_menu = false;
	{
		dlight_t	*dl;
		vec3_t		pos, dir;
		float		dist, weight;

		dl = r_newrefdef.dlights;
		for (i = 0; dl && i < r_newrefdef.num_dlights; i++, dl++)
		{
			if (VectorCompare (dl->origin, e->origin))
				continue;
			VectorCopy (dl->origin, pos);
			if (e->flags & RF_WEAPONMODEL)
				pos[2] += 30.0f;
			VectorSubtract (pos, e->origin, dir);
			dist = VectorNormalize (dir);
			weight = dl->intensity - dist;
			if (weight <= 0)
				continue;
			weight *= (1.0f / 255.0f);

			kp_dir_light_omni[kp_num_dir_lights] = false;
			VectorScale (dl->color, weight, kp_dir_light_colors[kp_num_dir_lights]);
			VectorCopy (dl->color, kp_dir_light_raw[kp_num_dir_lights]);
			VectorCopy (pos, kp_dir_light_orgs[kp_num_dir_lights]);
			kp_dir_light_dirs[kp_num_dir_lights][0] =
				kp_dir_light_matrix[0]*dir[0] + kp_dir_light_matrix[1]*dir[1] + kp_dir_light_matrix[2]*dir[2];
			kp_dir_light_dirs[kp_num_dir_lights][1] =
				kp_dir_light_matrix[3]*dir[0] + kp_dir_light_matrix[4]*dir[1] + kp_dir_light_matrix[5]*dir[2];
			kp_dir_light_dirs[kp_num_dir_lights][2] =
				kp_dir_light_matrix[6]*dir[0] + kp_dir_light_matrix[7]*dir[1] + kp_dir_light_matrix[8]*dir[2];
			if (++kp_num_dir_lights == KP_MAX_LIT_SLOTS)
				break;
		}
	}

	// PATCH: hybrid ambient floor (r_directional_lighting >= 2, the patch's
	// default) and RF_FULLBRIGHT on dir-lit models. The floor is the raw
	// lightmap sample found within 1024 units below the model (P:sub_1100B100
	// copies RecursiveLightPoint's pointcolor, REF 0x100FA540: no dlights, no
	// gl_modulate), or 1.0 when nothing is found.
	if (e->flags & RF_FULLBRIGHT)
		VectorSet (kp_amb, 1, 1, 1);
	else if (r_directional_lighting->value >= 2)
	{
		vec3_t	end;

		VectorSet (end, e->origin[0], e->origin[1], e->origin[2] - 1024);
		if (!r_worldmodel || !r_worldmodel->lightdata
			|| RecursiveLightPoint (r_worldmodel->nodes, e->origin, end) <= 0)
			VectorSet (kp_amb, 1, 1, 1);
		else
			VectorCopy (pointcolor, kp_amb);
	}

	// PATCH: dlights at the entity's own origin, and the view weapon's own
	// muzzle flash (colour 1, 0.6, 0.23 within 60 units), add flat light.
	VectorClear (kp_flat_add);
	{
		dlight_t	*dl;
		vec3_t		d;

		dl = r_newrefdef.dlights;
		for (i = 0; dl && i < r_newrefdef.num_dlights; i++, dl++)
		{
			if (!VectorCompare (dl->origin, e->origin))
			{
				if (!(e->flags & RF_WEAPONMODEL))
					continue;
				if (dl->color[0] != 1.0f || dl->color[1] != 0.6f || dl->color[2] != 0.23f)
					continue;
				VectorSubtract (e->origin, dl->origin, d);
				if (VectorLength (d) > 60.0f)
					continue;
			}
			VectorMA (kp_flat_add, dl->intensity * (1.0f / 256.0f), dl->color, kp_flat_add);
		}
	}

	// PATCH: retail's rotation mirrors X for MD2 models (the patch's
	// model->type == 3 test); MDX models are unaffected.
	kp_spec_flip = ((dmdl_t *)currentmodel->extradata)->ident != MDX_IDENT;
	if (kp_spec_flip)
	{
		for (i = 0; i < kp_num_dir_lights; i++)
			kp_dir_light_dirs[i][0] = -kp_dir_light_dirs[i][0];
	}

	// KP-PORT: model specular setup, as retail R_DrawAliasModel 0x10009E3E:
	// the view direction is the entity's, or per vertex when the viewer is
	// closer than 196 units
	if (gl_specular_models->value && kp_num_dir_lights)
	{
		vec3_t	d;

		VectorSubtract (e->origin, r_newrefdef.vieworg, d);
		kp_spec_pervertex = VectorLength (d) < 196.0f;
		VectorNormalize (d);
		KP_SpecToModel (d, kp_spec_eye);
		if (kp_spec_pervertex)
			KP_EntityAxis (kp_spec_axis);
		kp_spec_on = true;
	}
}

/*
=============
KP_VertexSpecular

KP-PORT: the specular branch of retail sub_10007370 (its a5 != 0 path).
Retail computes it into a colour array of its own (0x100EE400) that nothing
ever draws, and no call site passes a5 != 0, so retail models never show
it. Here it is added to the vertex light when gl_specular_models is set
(default 0 = retail look; the value scales the highlight). Per light:
r = view direction reflected about the normal; where r . light_dir > 0.7
the highlight is ((dot - 0.7) * 3.333)^2 of the light's unweighted colour,
summed up to that colour, as retail.
=============
*/
static void KP_SpecToModel (const vec3_t w, vec3_t out)
{
	out[0] = kp_dir_light_matrix[0]*w[0] + kp_dir_light_matrix[1]*w[1] + kp_dir_light_matrix[2]*w[2];
	out[1] = kp_dir_light_matrix[3]*w[0] + kp_dir_light_matrix[4]*w[1] + kp_dir_light_matrix[5]*w[2];
	out[2] = kp_dir_light_matrix[6]*w[0] + kp_dir_light_matrix[7]*w[1] + kp_dir_light_matrix[8]*w[2];
	if (kp_spec_flip)
		out[0] = -out[0];
}

static void KP_VertexSpecular (int vertidx, const vec3_t normal, vec3_t color)
{
	vec3_t	eye, r, spec;
	float	d;
	int		i, c;

	if (kp_spec_pervertex)
	{
		vec3_t	w;

		KP_ModelToWorld (kp_spec_axis, s_lerped[vertidx], w);
		VectorSubtract (w, r_newrefdef.vieworg, w);
		VectorNormalize (w);
		KP_SpecToModel (w, eye);
	}
	else
		VectorCopy (kp_spec_eye, eye);

	d = 2.0f * DotProduct (eye, normal);
	r[0] = eye[0] - d * normal[0];
	r[1] = eye[1] - d * normal[1];
	r[2] = eye[2] - d * normal[2];
	VectorNormalize (r);

	VectorClear (spec);
	for (i = 0; i < kp_num_dir_lights; i++)
	{
		if (kp_dir_light_omni[i])
			continue;
		d = DotProduct (r, kp_dir_light_dirs[i]);
		if (d <= 0.7f)
			continue;
		d = (d - 0.7f) * 3.3333333f;
		d *= d;
		for (c = 0; c < 3; c++)
		{
			if (spec[c] <= kp_dir_light_raw[i][c])
			{
				spec[c] += d * kp_dir_light_raw[i][c];
				if (spec[c] > kp_dir_light_raw[i][c])
					spec[c] = kp_dir_light_raw[i][c];
			}
		}
	}
	VectorMA (color, gl_specular_models->value, spec, color);
}

/*
=============
KP_VertexDirLight

Ported from retail ref_gl.dll sub_10007370 @ 0x10007370
(decomp/ref_gl/10007370_sub_10007370.c), diffuse branch (the specular one is
KP_VertexSpecular, optional). Computes vertex "vertidx"'s
final lit RGB color: a fixed 0.05 ambient floor plus each active junior
light's color weighted by max(0, dot(normal, light_dir)), clamped to 1.0
per channel -- and caches it per vertex index for the rest of this entity's
draw, matching retail's own per-vertex cache exactly (a vertex shared by
multiple triangle strips/fans must only be lit once).

oldNormalIdx/newNormalIdx are the vertex's lightnormalindex in the old and
new animation frames; retail genuinely lerps between the two normals by
backlerp (unlike the shadedots fallback path, which only ever reads the
new frame's normal) -- ported here exactly as decompiled.
=============
*/
static void KP_VertexDirLight (int vertidx, int oldNormalIdx, int newNormalIdx, float backlerp, vec3_t outColor)
{
	vec3_t	normal;
	int		i;

	if (kp_vertex_lit_cached[vertidx])
	{
		VectorCopy (kp_vertex_lit_color[vertidx], outColor);
		if (currententity->flags & RF_BRIGHTTEAM)
			VectorScale (outColor, 0.75f, outColor);
		return;
	}
	kp_vertex_lit_cached[vertidx] = true;

	// KP-PORT: retail sub_10007370 lerps
	//   normal = backlerp * N[old] + (1 - backlerp) * N[new]
	// (a4 * N[arg8=old] + N[arg4=new] * (1 - a4)). The port had the weights
	// swapped, so every 100 ms frame step the shading snapped from the old
	// frame's normals back toward the new ones -- the jumpy arm/torso
	// shading on directionally lit characters (sr2).
	normal[0] = backlerp * r_avertexnormals[oldNormalIdx][0] + (1.0f - backlerp) * r_avertexnormals[newNormalIdx][0];
	normal[1] = backlerp * r_avertexnormals[oldNormalIdx][1] + (1.0f - backlerp) * r_avertexnormals[newNormalIdx][1];
	normal[2] = backlerp * r_avertexnormals[oldNormalIdx][2] + (1.0f - backlerp) * r_avertexnormals[newNormalIdx][2];
	VectorNormalize (normal);

	VectorSet (kp_vertex_lit_color[vertidx], 0.05f, 0.05f, 0.05f);

	for (i = 0; i < kp_num_dir_lights; i++)
	{
		float dot = kp_dir_light_omni[i] ? 1.0f : DotProduct (normal, kp_dir_light_dirs[i]);
		if (dot >= 0.0f)
		{
			if (dot > 1.0f)
				dot = 1.0f;
			VectorMA (kp_vertex_lit_color[vertidx], dot, kp_dir_light_colors[i], kp_vertex_lit_color[vertidx]);
		}
	}

	if (kp_spec_on)
		KP_VertexSpecular (vertidx, normal, kp_vertex_lit_color[vertidx]);

	// PATCH (community patch v1.21p12, P:sub_1100B368 over retail's
	// per-channel clamp at 0x100076A3). In menus nothing is done (no clamp).
	if (!kp_dir_menu)
	{
		float	*c = kp_vertex_lit_color[vertidx];
		float	k, mx;
		qboolean fullbright = (currententity->flags & RF_FULLBRIGHT) != 0;

		// hybrid floor: 60% of the lightmap ambient for up/side facing
		// normals, down to 10% for normals pointing straight down
		k = ((normal[2] < 0 ? normal[2] : 0.0f) + 1.0f) * (fullbright ? 0.9f : 0.5f) + 0.1f;
		if (fullbright || r_directional_lighting->value >= 2)
		{
			for (i = 0; i < 3; i++)
				if (kp_amb[i] * k > c[i])
					c[i] = kp_amb[i] * k;
		}
		for (i = 0; i < 3; i++)
			if (c[i] > 1.0f)
				c[i] = 1.0f;

		VectorAdd (c, kp_flat_add, c);

		// scale down to keep the hue instead of clamping each channel
		mx = c[0];
		if (mx < c[1]) mx = c[1];
		if (mx < c[2]) mx = c[2];
		if (mx > 1.0f)
			VectorScale (c, 1.0f / mx, c);

		if (currententity->flags & RF_GLOW)
		{
			float pulse = sin (r_newrefdef.time * 7) * 0.02f;

			for (i = 0; i < 3; i++)
			{
				float floor = c[i] * 0.2f;

				c[i] += pulse;
				if (c[i] < floor)
					c[i] = floor;
			}
		}
	}

	VectorCopy (kp_vertex_lit_color[vertidx], outColor);
	if (currententity->flags & RF_BRIGHTTEAM)
		VectorScale (outColor, 0.75f, outColor);	// PATCH: bright team skins (x2 in the TexEnv)
}

// PATCH (community patch v1.21p12, P:sub_1100709E): frames of the 16-bit
// vertex format (framesize 7*num_xyz + 40, see KP_DewobbleMDX) -- set by the
// callers from the model header
static qboolean	kp_lerp16;

void GL_LerpVerts( int nverts, dtrivertx_t *v, dtrivertx_t *ov, dtrivertx_t *verts, float *lerp, float move[3], float frontv[3], float backv[3] )
{
	int i;

	if ( kp_lerp16 )
	{
		signed char	*lo = (signed char *)( v + nverts );
		signed char	*olo = (signed char *)( ov + nverts );
		qboolean	shell = ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE ) ) != 0;
		const float	s = 1.0f / 256;

		for (i=0 ; i < nverts; i++, v++, ov++, lerp+=4, lo+=3, olo+=3 )
		{
			lerp[0] = move[0] + ( ov->v[0] + olo[0]*s )*backv[0] + ( v->v[0] + lo[0]*s )*frontv[0];
			lerp[1] = move[1] + ( ov->v[1] + olo[1]*s )*backv[1] + ( v->v[1] + lo[1]*s )*frontv[1];
			lerp[2] = move[2] + ( ov->v[2] + olo[2]*s )*backv[2] + ( v->v[2] + lo[2]*s )*frontv[2];
			if ( shell )
			{
				float *normal = r_avertexnormals[verts[i].lightnormalindex];

				lerp[0] += normal[0] * POWERSUIT_SCALE;
				lerp[1] += normal[1] * POWERSUIT_SCALE;
				lerp[2] += normal[2] * POWERSUIT_SCALE;
			}
		}
		return;
	}

	//PMM -- added RF_SHELL_DOUBLE, RF_SHELL_HALF_DAM
	if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM) )
	{
		for (i=0 ; i < nverts; i++, v++, ov++, lerp+=4 )
		{
			float *normal = r_avertexnormals[verts[i].lightnormalindex];

			lerp[0] = move[0] + ov->v[0]*backv[0] + v->v[0]*frontv[0] + normal[0] * POWERSUIT_SCALE;
			lerp[1] = move[1] + ov->v[1]*backv[1] + v->v[1]*frontv[1] + normal[1] * POWERSUIT_SCALE;
			lerp[2] = move[2] + ov->v[2]*backv[2] + v->v[2]*frontv[2] + normal[2] * POWERSUIT_SCALE; 
		}
	}
	else
	{
		for (i=0 ; i < nverts; i++, v++, ov++, lerp+=4)
		{
			lerp[0] = move[0] + ov->v[0]*backv[0] + v->v[0]*frontv[0];
			lerp[1] = move[1] + ov->v[1]*backv[1] + v->v[1]*frontv[1];
			lerp[2] = move[2] + ov->v[2]*backv[2] + v->v[2]*frontv[2];
		}
	}

}

/*
=============
GL_LerpVerts_Single

KP-PORT: retail sub_10006AF0, the one-frame path both frame-lerp functions
take when frame == oldframe or renderfx2 & 8 (RF2_8, the view weapon on an
RDF_NOLERP frame): the current frame's vertices at full scale plus `move`,
which the callers still blend with backlerp (and the dir-light normals stay
lerped too). PATCH (P:sub_110072E1): 16-bit frames likewise.
Retail's shell branch reads the normal of vertex 2*i (it steps both the
pointer and the index), which runs past the frame and the normal table for
the upper half of the vertices; the port uses vertex i.
=============
*/
static void GL_LerpVerts_Single( int nverts, dtrivertx_t *v, float *lerp, float move[3], float scale[3] )
{
	int			i;
	qboolean	shell = ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM ) ) != 0;

	if ( kp_lerp16 )
	{
		signed char	*lo = (signed char *)( v + nverts );
		const float	s = 1.0f / 256;

		for (i=0 ; i < nverts; i++, lerp+=4, lo+=3 )
		{
			lerp[0] = move[0] + ( v[i].v[0] + lo[0]*s )*scale[0];
			lerp[1] = move[1] + ( v[i].v[1] + lo[1]*s )*scale[1];
			lerp[2] = move[2] + ( v[i].v[2] + lo[2]*s )*scale[2];
			if ( shell )
			{
				float *normal = r_avertexnormals[v[i].lightnormalindex];

				lerp[0] += normal[0] * POWERSUIT_SCALE;
				lerp[1] += normal[1] * POWERSUIT_SCALE;
				lerp[2] += normal[2] * POWERSUIT_SCALE;
			}
		}
		return;
	}

	for (i=0 ; i < nverts; i++, lerp+=4 )
	{
		lerp[0] = move[0] + v[i].v[0]*scale[0];
		lerp[1] = move[1] + v[i].v[1]*scale[1];
		lerp[2] = move[2] + v[i].v[2]*scale[2];
		if ( shell )
		{
			float *normal = r_avertexnormals[v[i].lightnormalindex];

			lerp[0] += normal[0] * POWERSUIT_SCALE;
			lerp[1] += normal[1] * POWERSUIT_SCALE;
			lerp[2] += normal[2] * POWERSUIT_SCALE;
		}
	}
}

/*
=============
GL_DrawAliasFrameLerp

interpolates between two frames and origins
FIXME: batch lerp all vertexes
=============
*/
void GL_DrawAliasFrameLerp (dmdl_t *paliashdr, float backlerp)
{
	float 	l;
	daliasframe_t	*frame, *oldframe;
	dtrivertx_t	*v, *ov, *verts;
	int		*order;
	int		count;
	float	frontlerp;
	float	alpha;
	vec3_t	move, delta, vectors[3];
	vec3_t	frontv, backv;
	int		i;
	int		index_xyz;
	float	*lerp;

	frame = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames 
		+ currententity->frame * paliashdr->framesize);
	verts = v = frame->verts;

	oldframe = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames 
		+ currententity->oldframe * paliashdr->framesize);
	ov = oldframe->verts;

	order = (int *)((byte *)paliashdr + paliashdr->ofs_glcmds);

//	glTranslatef (frame->translate[0], frame->translate[1], frame->translate[2]);
//	glScalef (frame->scale[0], frame->scale[1], frame->scale[2]);

	if (currententity->flags & RF_TRANSLUCENT)
		alpha = currententity->alpha;
	else
		alpha = 1.0;

	// PMM - added double shell
	if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM) )
		qglDisable( GL_TEXTURE_2D );

	frontlerp = 1.0 - backlerp;

	// move should be the delta back to the previous frame * backlerp
	VectorSubtract (currententity->oldorigin, currententity->origin, delta);
	AngleVectors (currententity->angles, vectors[0], vectors[1], vectors[2]);

	move[0] = DotProduct (delta, vectors[0]);	// forward
	move[1] = -DotProduct (delta, vectors[1]);	// left
	move[2] = DotProduct (delta, vectors[2]);	// up

	VectorAdd (move, oldframe->translate, move);

	for (i=0 ; i<3 ; i++)
	{
		move[i] = backlerp*move[i] + frontlerp*frame->translate[i];
	}

	for (i=0 ; i<3 ; i++)
	{
		frontv[i] = frontlerp*frame->scale[i];
		backv[i] = backlerp*oldframe->scale[i];
	}

	lerp = s_lerped[0];

	kp_lerp16 = ( paliashdr->framesize == 7 * paliashdr->num_xyz + 40 );	// PATCH
	if ( currententity->frame == currententity->oldframe || ( currententity->renderfx & RF2_8 ) )
		GL_LerpVerts_Single( paliashdr->num_xyz, v, lerp, move, frame->scale );	// KP-PORT: retail 0x10007D00
	else
		GL_LerpVerts( paliashdr->num_xyz, v, ov, verts, lerp, move, frontv, backv );

	if ( gl_vertex_arrays->value && !kp_envmap_pass )
	{
		float colorArray[MAX_VERTS*4];

		qglEnableClientState( GL_VERTEX_ARRAY );
		qglVertexPointer( 3, GL_FLOAT, 16, s_lerped );	// padded for SIMD

//		if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE ) )
		// PMM - added double damage shell
		if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM) )
		{
			qglColor4f( shadelight[0], shadelight[1], shadelight[2], alpha );
		}
		else
		{
			qglEnableClientState( GL_COLOR_ARRAY );
			qglColorPointer( 3, GL_FLOAT, 0, colorArray );

			//
			// pre light everything
			//
			for ( i = 0; i < paliashdr->num_xyz; i++ )
			{
				// KP-PORT ("junior" directional-lighting
				// green-tint bug): retail's real per-vertex directional
				// lighting (sub_10007370 @ 0x10007370) replaces the classic
				// shadedots lookup here when active -- see the
				// KP_VertexDirLight block above GL_DrawAliasFrameLerp for
				// the full citation.
				if (kp_dir_lighting_active)
				{
					vec3_t litcolor;

					KP_VertexDirLight (i, ov[i].lightnormalindex, verts[i].lightnormalindex, backlerp, litcolor);
					colorArray[i*3+0] = litcolor[0];
					colorArray[i*3+1] = litcolor[1];
					colorArray[i*3+2] = litcolor[2];
				}
				else
				{
					l = KP_SHADEDOT(i);

					colorArray[i*3+0] = l * shadelight[0];
					colorArray[i*3+1] = l * shadelight[1];
					colorArray[i*3+2] = l * shadelight[2];
				}
			}		}

		if ( qglLockArraysEXT != 0 )
			qglLockArraysEXT( 0, paliashdr->num_xyz );

		while (1)
		{
			// get the vertex count and primitive type
			count = *order++;
			if (!count)
				break;		// done
			if (count < 0)
			{
				count = -count;
				qglBegin (GL_TRIANGLE_FAN);
			}
			else
			{
				qglBegin (GL_TRIANGLE_STRIP);
			}

			// PMM - added double damage shell
			if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM) )
			{
				do
				{
					index_xyz = order[2];
					order += 3;

					qglVertex3fv( s_lerped[index_xyz] );

				} while (--count);
			}
			else
			{
				do
				{
					// texture coordinates come from the draw list
					qglTexCoord2f (((float *)order)[0], ((float *)order)[1]);
					index_xyz = order[2];

					order += 3;

					// normals and vertexes come from the frame list
//					l = shadedots[verts[index_xyz].lightnormalindex];
					
//					qglColor4f (l* shadelight[0], l*shadelight[1], l*shadelight[2], alpha);
					qglArrayElement( index_xyz );

				} while (--count);
			}
			qglEnd ();
		}

		if ( qglUnlockArraysEXT != 0 )
			qglUnlockArraysEXT();
	}
	else
	{
		while (1)
		{
			// get the vertex count and primitive type
			count = *order++;
			if (!count)
				break;		// done
			if (count < 0)
			{
				count = -count;
				qglBegin (GL_TRIANGLE_FAN);
			}
			else
			{
				qglBegin (GL_TRIANGLE_STRIP);
			}

			if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE ) )
			{
				do
				{
					index_xyz = order[2];
					order += 3;

					qglColor4f( shadelight[0], shadelight[1], shadelight[2], alpha);
					qglVertex3fv (s_lerped[index_xyz]);

				} while (--count);
			}
			else
			{
				do
				{
					// texture coordinates come from the draw list
					index_xyz = order[2];
					if (kp_envmap_pass)
					{
						KP_EnvMapTexCoord (index_xyz, verts[index_xyz].lightnormalindex, ov[index_xyz].lightnormalindex, backlerp);
						qglTexCoord2f (kp_env_st[index_xyz][0], kp_env_st[index_xyz][1]);
					}
					else
						qglTexCoord2f (((float *)order)[0], ((float *)order)[1]);
					order += 3;

					// normals and vertexes come from the frame list
					// normals and vertexes come from the frame list
					// KP-PORT ("junior" directional-lighting green-tint
					// bug): retail's real per-vertex directional lighting (sub_10007370
					// @ 0x10007370) replaces the classic shadedots lookup here when
					// active -- see the KP_VertexDirLight block above GL_DrawAliasFrameLerp
					// for the full citation.
					if (kp_dir_lighting_active)
					{
						vec3_t litcolor;

						KP_VertexDirLight (index_xyz, ov[index_xyz].lightnormalindex, verts[index_xyz].lightnormalindex, backlerp, litcolor);
						qglColor4f (litcolor[0], litcolor[1], litcolor[2], alpha);
					}
					else
					{
						l = KP_SHADEDOT(index_xyz);
						qglColor4f (l* shadelight[0], l*shadelight[1], l*shadelight[2], alpha);
					}
					qglVertex3fv (s_lerped[index_xyz]);
				} while (--count);
			}

			qglEnd ();
		}
	}

//	if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE ) )
	// PMM - added double damage shell
	if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM) )
		qglEnable( GL_TEXTURE_2D );
}

extern void MYgluPerspective( GLdouble fovy, GLdouble aspect, GLdouble zNear, GLdouble zFar );
/*
=============================================================================

  KP-PORT: MDX model SFX -- muzzle flashes and
  model-attached sprite emitters.

  Retail ref_gl.dll R_SpawnModelSprites_UNK (0x10008890, called from the end of
  GL_DrawAliasFrameLerp 0x10007AD0) and R_DrawUnkWorldPass_UNK (0x10008560,
  called from R_RenderView right after the particle pass) -- both names in the
  IDB are wrong; they are the MDX sfx walker and the muzzle-flash draw. Neither
  existed in this port, which is why viewmodels (and NPC weapons) never showed
  a muzzle flash.

  The data was already being loaded, just misnamed at the time: header
  [10]/[18] (68-byte records) are the SFX DEFINITIONS, [11]/[19] (140-byte
  records) the SFX ENTRIES, and [17] is one int per vertex holding that
  vertex's sub-object bit (retail tests it against the invisible-objects mask).
  mdxheader_t now uses the community names (num_sfx_defines, num_sfx_entries,
  ofs_vertex_info, ...), and gl_model.h has mdxsfxdefine_t / mdxsfxentry_t
  with the wiki's field names next to the uses below.

  SFX entry (140 bytes):
    int  index      -- vertex index (kind 0) or triangle index (kind 1)
    int  def        -- index into the definition table
    int  kind       -- 0 = vertex, 1 = triangle
    byte frames[128]-- bit (128 >> (frame & 7)) of byte frame >> 3: active frames

  SFX definition (17 dwords):
    [0] sprite type       [1] sprite flags     [2] direction mode (0 = up, 1 = normal)
    [3] int speed         [4] float offset along the direction (skipped if flags & 1)
    [5] rate mask vs. the 0.05/0.1/0.2/0.5/1.0 s tick bits (0 = every frame)
    [6] spawn probability per frame (vertex kind only)
    [7] begin value / flash alpha   [8] end value   [9] color (hold window)
    [10] life   [11] life/color jitter (also flash size jitter)
    [12..15] radius, p11, p12, p13 (flash: [12] = half-width, [14] = half-height)
    [16] size jitter

  Sprite types 99..109 (sprites/muzz*.tga) are NOT spawned as sprites: the
  matching vertex, the current MODELVIEW matrix and the flash size are latched
  into a single global slot and drawn once, at the end of the frame, by
  R_DrawMuzzleFlash -- so only the last flash touched in a frame is shown, as
  in retail. Type 102 is re-rolled each time to 102/107/108 and the result is
  written back into the model's definition (a retail quirk, kept).

=============================================================================
*/

static int		kp_sfx_ticks;
static float	kp_sfx_tick_time[5];

static struct
{
	qboolean	active;
	image_t		*image;
	float		matrix[16];
	vec3_t		org;
	vec3_t		up, right;
	float		w, h;
	float		alpha;
} kp_muzzle;

/*
** R_UpdateSfxTicks -- retail R_DrawEntitiesOnList (0x1000ED90) prologue.
*/
void R_UpdateSfxTicks (void)
{
	static const float	period[5] = { 0.05f, 0.1f, 0.2f, 0.5f, 1.0f };
	int					i;

	kp_sfx_ticks = 0;
	for (i = 0; i < 5; i++)
	{
		if (fabs (r_kpclock - kp_sfx_tick_time[i]) >= period[i])
		{
			kp_sfx_ticks |= 1 << i;
			kp_sfx_tick_time[i] = r_kpclock;
		}
	}
}

/*
** KP_EntityAxis -- retail sub_10008480: model -> world rotation for currententity.
*/
static void KP_EntityAxis (float m[9])
{
	float	sy, cy, sp, cp, sr, cr;

	sy = (float)sin (currententity->angles[1] * (M_PI / 180.0));
	cy = (float)cos (currententity->angles[1] * (M_PI / 180.0));
	sp = (float)sin (currententity->angles[0] * -(M_PI / 180.0));
	cp = (float)cos (currententity->angles[0] * -(M_PI / 180.0));
	sr = (float)sin (currententity->angles[2] * -(M_PI / 180.0));
	cr = (float)cos (currententity->angles[2] * -(M_PI / 180.0));

	m[0] = sr * sp * sy + cr * cy;
	m[1] = sr * sp * cy - cr * sy;
	m[2] = sr * cp;
	m[3] = cp * sy;
	m[4] = cp * cy;
	m[5] = -sp;
	m[6] = cr * sp * sy - sr * cy;
	m[7] = cr * sp * cy - sr * sy;
	m[8] = cr * cp;
}

static void KP_ModelToWorld (const float m[9], const float *v, vec3_t out)
{
	out[0] = m[0] * v[0] + m[1] * v[1] + m[2] * v[2] + currententity->origin[0];
	out[1] = m[3] * v[0] + m[4] * v[1] + m[5] * v[2] + currententity->origin[1];
	out[2] = m[6] * v[0] + m[7] * v[1] + m[8] * v[2] + currententity->origin[2];
}

/*
** KP_EnvMapSetup / KP_EnvMapTexCoord -- retail R_DrawAliasModel 0x10009680
** (texture_map setup: eye direction, entity axis via sub_10020640, per-vertex
** cache reset) and sub_10020750 (sphere-map texcoord for one vertex).
** World-space vertex = axis * lerped + origin; normal = lerp of the rotated
** anorms (new * (1 - backlerp) + old * backlerp); eye direction is the
** entity's, or per vertex when the viewer is closer than 196 units;
** r = reflect(eye, normal), s = 0.5 + r.y/2, t = 0.5 - r.z/2.
*/
static	float		kp_env_axis[9];
static	vec3_t		kp_env_eye;
static	qboolean	kp_env_pervertex;
static	byte		kp_env_done[MAX_VERTS];

static void KP_EnvMapSetup (void)
{
	vec3_t	d;

	VectorSubtract (currententity->origin, r_newrefdef.vieworg, d);
	kp_env_pervertex = VectorLength (d) < 196.0f;
	VectorNormalize (d);
	VectorCopy (d, kp_env_eye);
	KP_EntityAxis (kp_env_axis);
	memset (kp_env_done, 0, sizeof(kp_env_done));
}

static void KP_EnvMapTexCoord (int index, int newnormal, int oldnormal, float backlerp)
{
	const float	*m = kp_env_axis;
	const float	*a, *b;
	vec3_t		na, nb, n, e, r;
	float		d;

	if (index < 0 || index >= MAX_VERTS || kp_env_done[index])
		return;
	kp_env_done[index] = 1;

	a = r_avertexnormals[newnormal];
	b = r_avertexnormals[oldnormal];
	na[0] = m[0]*a[0] + m[1]*a[1] + m[2]*a[2];
	na[1] = m[3]*a[0] + m[4]*a[1] + m[5]*a[2];
	na[2] = m[6]*a[0] + m[7]*a[1] + m[8]*a[2];
	nb[0] = m[0]*b[0] + m[1]*b[1] + m[2]*b[2];
	nb[1] = m[3]*b[0] + m[4]*b[1] + m[5]*b[2];
	nb[2] = m[6]*b[0] + m[7]*b[1] + m[8]*b[2];
	n[0] = na[0] * (1.0f - backlerp) + nb[0] * backlerp;
	n[1] = na[1] * (1.0f - backlerp) + nb[1] * backlerp;
	n[2] = na[2] * (1.0f - backlerp) + nb[2] * backlerp;

	if (kp_env_pervertex)
	{
		vec3_t	w;

		KP_ModelToWorld (m, s_lerped[index], w);
		VectorSubtract (w, r_newrefdef.vieworg, e);
		VectorNormalize (e);
	}
	else
		VectorCopy (kp_env_eye, e);

	d = 2.0f * DotProduct (e, n);
	r[0] = e[0] - d * n[0];
	r[1] = e[1] - d * n[1];
	r[2] = e[2] - d * n[2];
	VectorNormalize (r);

	// KP-PORT: retail's texture_map 2 (specular) branch of sub_10020750:
	// the reflection vector goes through sub_100203F0 (vectoangles with
	// whole degrees) minus an angle offset nothing ever sets (flt_10067160,
	// 0) and back through sub_100204F0 (AngleVectors), i.e. it is
	// quantised to whole degrees. Retail never draws this pass;
	// gl_test_specpass turns it on.
	if (kp_envmap_pass == 2)
	{
		float	pitch, yaw, sp, cp, sy, cy;

		if (r[0] == 0 && r[1] == 0)
		{
			pitch = (r[2] > 0) ? -90.0f : -270.0f;
			yaw = 0;
		}
		else
		{
			yaw = (float)(int)(atan2 (r[1], r[0]) * 57.29577950560105);
			if (yaw < 0)
				yaw += 360;
			pitch = (float)(int)(atan2 (r[2], sqrt (r[0]*r[0] + r[1]*r[1])) * 57.29577950560105);
			if (pitch < 0)
				pitch += 360;
			pitch = -pitch;
		}
		sp = sin (pitch * 0.01745329252222222);
		cp = cos (pitch * 0.01745329252222222);
		sy = sin (yaw * 0.01745329252222222);
		cy = cos (yaw * 0.01745329252222222);
		r[0] = cp * cy;
		r[1] = cp * sy;
		r[2] = -sp;
	}

	kp_env_st[index][0] = r[1] * 0.5f + 0.5f;
	kp_env_st[index][1] = 0.5f - r[2] * 0.5f;
}

#define KP_CRAND()	((float)rand () * 0.00006103701895199438f - 1.0f)
#define KP_FBITS(f)	(*(int *)&(f))

/*
** R_MDXModelSfx -- retail 0x10008890.
*/
static void R_MDXModelSfx (mdxheader_t *hdr, int objectmask, dtrivertx_t *verts)
{
	byte		*entries = (byte *)hdr + hdr->ofs_sfx_entries;		// mdxsfxentry_t
	byte		*defs = (byte *)hdr + hdr->ofs_sfx_defines;			// mdxsfxdefine_t
	int			*vertobj = (int *)((byte *)hdr + hdr->ofs_vertex_info);	// per-vertex sub-object bit
	dtriangle_t	*tris = (dtriangle_t *)((byte *)hdr + hdr->ofs_tris);
	int			frame = currententity->frame;
	float		m[9];
	qboolean	haveaxis = false;
	int			n;

	for (n = 0; n < hdr->num_sfx_entries; n++)
	{
		int		*e = (int *)(entries + n * 140);
		byte	*framebits = (byte *)(e + 3);
		int		*d;
		float	*df;
		vec3_t	org, vel;

		if (frame < 0 || frame >= 1024 || !(framebits[frame >> 3] & (128 >> (frame & 7))))
			continue;

		d = (int *)(defs + e[1] * 68);
		df = (float *)d;

		if (e[2] == 1)
		{
			// ---- triangle-attached emitter
			dtriangle_t	*t = &tris[e[0]];
			vec3_t		p0, p1, p2, a, b, n3;
			float		life, color, radius, p11, p12, p13;

			if (objectmask & vertobj[t->index_xyz[0]])
				continue;
			if (d[5] && !(d[5] & kp_sfx_ticks))
				continue;
			if (!haveaxis)
			{
				KP_EntityAxis (m);
				haveaxis = true;
			}
			KP_ModelToWorld (m, s_lerped[t->index_xyz[0]], p0);
			KP_ModelToWorld (m, s_lerped[t->index_xyz[1]], p1);
			KP_ModelToWorld (m, s_lerped[t->index_xyz[2]], p2);

			if (d[2] == 1)
			{
				VectorSubtract (p1, p0, a);
				VectorNormalize (a);
				VectorSubtract (p2, p0, b);
				VectorNormalize (b);
				CrossProduct (a, b, n3);
				VectorNormalize (n3);
				VectorScale (n3, -1.0f, n3);
				VectorScale (n3, (float)d[3], vel);
			}
			else
			{
				VectorSet (vel, 0, 0, (float)d[3]);
			}

			org[0] = (p0[0] + p1[0] + p2[0]) * 0.33333334f;
			org[1] = (p0[1] + p1[1] + p2[1]) * 0.33333334f;
			org[2] = (p0[2] + p1[2] + p2[2]) * 0.33333334f;

			if (!(d[1] & 1) && df[4] > 0)
			{
				if (d[2] == 1)
					VectorMA (org, df[4], n3, org);
				else if (d[2] == 0)
					org[2] += df[4];
			}

			p13 = KP_CRAND () * (df[15] * df[16]) + df[15];
			p12 = KP_CRAND () * (df[16] * df[14]) + df[14];
			p11 = KP_CRAND () * (df[13] * df[16]) + df[13];
			radius = KP_CRAND () * (df[16] * df[12]) + df[12];
			color = KP_CRAND () * (df[11] * df[9]) + df[9];
			life = KP_CRAND () * (df[11] * df[10]) + df[10];

			R_SpawnSprite (d[0], d[1], org, vel, d[4],
				life, df[7], df[8], color, radius,
				KP_FBITS(p11), KP_FBITS(p12), KP_FBITS(p13));
			continue;
		}

		if (e[2] != 0)
			continue;

		// ---- vertex-attached
		if (objectmask & vertobj[e[0]])
			continue;

		if (d[0] >= 99 && d[0] <= 109)
		{
			// muzzle flash: latch for R_DrawMuzzleFlash
			float	w = KP_CRAND () * (df[11] * df[14]) + df[14];
			float	h = KP_CRAND () * (df[11] * df[12]) + df[12];

			if (d[0] == 102)
			{
				int r = rand () % 3;
				if (r == 1)
					d[0] = 107;
				else if (r == 2)
					d[0] = 108;
			}
			if (!kp_sprites[d[0]])
				continue;

			qglGetFloatv (GL_MODELVIEW_MATRIX, kp_muzzle.matrix);
			kp_muzzle.w = w;
			kp_muzzle.h = h;
			VectorSet (kp_muzzle.up, 0, 0, 1);		// Kingpin AngleVectors(0,0,0)
			VectorSet (kp_muzzle.right, 0, -1, 0);
			VectorCopy (s_lerped[e[0]], kp_muzzle.org);
			kp_muzzle.image = kp_sprites[d[0]];
			kp_muzzle.alpha = df[7];
			kp_muzzle.active = true;
			continue;
		}

		if (d[5] && !(d[5] & kp_sfx_ticks))
			continue;
		if ((float)rand () * 0.00003051850947599719f >= df[6])
			continue;

		{
			float	*nrm = r_avertexnormals[verts[e[0]].lightnormalindex];
			float	life, color, radius, p11, p12, p13;

			if (!haveaxis)
			{
				KP_EntityAxis (m);
				haveaxis = true;
			}

			if (d[2] == 1)
				VectorScale (nrm, (float)d[3], vel);	// retail: model-space normal, not rotated
			else
				VectorSet (vel, 0, 0, (float)d[3]);

			KP_ModelToWorld (m, s_lerped[e[0]], org);

			if (!(d[1] & 1) && df[4] > 0)
			{
				if (d[2] == 1)
					VectorMA (org, df[4], nrm, org);
				else if (d[2] == 0)
					org[2] += df[4];
			}

			p13 = (KP_CRAND () * df[16] * 0.3f + 1.0f) * df[15];
			p12 = (KP_CRAND () * df[16] * 0.3f + 1.0f) * df[14];
			p11 = (KP_CRAND () * df[16] * 0.3f + 1.0f) * df[13];
			radius = (KP_CRAND () * df[16] * 0.3f + 1.0f) * df[12];
			color = KP_CRAND () * (df[11] * df[9]) + df[9];
			life = KP_CRAND () * (df[11] * df[10]) + df[10];

			R_SpawnSprite (d[0], d[1], org, vel, d[4],
				life, df[7], df[8], color, radius,
				KP_FBITS(p11), KP_FBITS(p12), KP_FBITS(p13));
		}
	}
}

/*
=============
KP_BeginGunProjection / KP_EndGunProjection

PATCH (community patch v1.21p12, P:sub_1100B598 / P:sub_1100B6C4, hooked at
R_DrawAliasModel 0x10009BB5/0x1000A098 and the muzzle-flash pass
0x1000857F/0x100087FE): "weapon visible with any FOV". When the view is
wider than 74 degrees (or the gun is left-handed) the view weapon and its
muzzle flash get their own projection with
fovy = min(95, 74 + 0.4 * (fov_x - 74)), near 4, far 8192, mirrored for
hand 1. Retail only did this for hand 1, with the scene's fov_y and far 4096.
=============
*/
static qboolean kp_gunproj;

void KP_BeginGunProjection (void)
{
	double	fovy;

	if (r_lefthand->value != 1.0f && r_newrefdef.fov_x <= 74.0f)
	{
		kp_gunproj = false;
		return;
	}
	kp_gunproj = true;
	qglMatrixMode (GL_PROJECTION);
	qglPushMatrix ();
	qglLoadIdentity ();
	if (r_lefthand->value == 1.0f)
		qglScalef (-1, 1, 1);
	fovy = (r_newrefdef.fov_x - 74.0) * 0.4 + 74.0;
	if (fovy >= 95.0)
		fovy = 95.0;
	MYgluPerspective (fovy, (double)r_newrefdef.width / (double)r_newrefdef.height, 4.0, 8192.0);
	qglMatrixMode (GL_MODELVIEW);
	if (r_lefthand->value == 1.0f)
		qglCullFace (GL_BACK);
}

void KP_EndGunProjection (void)
{
	if (!kp_gunproj)
		return;
	kp_gunproj = false;
	qglMatrixMode (GL_PROJECTION);
	qglPopMatrix ();
	qglMatrixMode (GL_MODELVIEW);
	qglCullFace (GL_FRONT);
}

/*
** R_DrawMuzzleFlash -- retail 0x10008560 (IDB: R_DrawUnkWorldPass_UNK).
** Called once per frame from R_RenderView after the sprite/particle passes.
*/
void R_DrawMuzzleFlash (void)
{
	vec3_t	c;

	if (!kp_muzzle.active)
		return;
	kp_muzzle.active = false;

	KP_BeginGunProjection ();	// PATCH: gun FOV (was: hand 1 only, scene fov_y)

	qglMatrixMode (GL_MODELVIEW);
	qglPushMatrix ();
	qglLoadMatrixf (kp_muzzle.matrix);

	GL_Bind (kp_muzzle.image->texnum);
	qglDisable (GL_ALPHA_TEST);
	qglDisable (GL_CULL_FACE);
	qglDepthMask (GL_FALSE);
	qglEnable (GL_BLEND);
	GL_TexEnv (GL_MODULATE);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	{
		// PATCH (P:0x100088xx hook, report B1): weapon transparency also
		// fades the muzzle flash
		static cvar_t *cl_gunalpha;
		float	a = kp_muzzle.alpha;

		if (!cl_gunalpha)
			cl_gunalpha = ri.Cvar_Get ("cl_gunalpha", "1", 0);
		if (cl_gunalpha->value < 1.0f)
			a *= cl_gunalpha->value;
		qglColor4f (1, 1, 1, a);
	}

	qglBegin (GL_QUADS);
	qglTexCoord2f (1, 0);
	VectorMA (kp_muzzle.org, -kp_muzzle.w, kp_muzzle.up, c);	VectorMA (c, -kp_muzzle.h, kp_muzzle.right, c);	qglVertex3fv (c);
	qglTexCoord2f (1, 1);
	VectorMA (kp_muzzle.org,  kp_muzzle.w, kp_muzzle.up, c);	VectorMA (c, -kp_muzzle.h, kp_muzzle.right, c);	qglVertex3fv (c);
	qglTexCoord2f (0, 1);
	VectorMA (kp_muzzle.org,  kp_muzzle.w, kp_muzzle.up, c);	VectorMA (c,  kp_muzzle.h, kp_muzzle.right, c);	qglVertex3fv (c);
	qglTexCoord2f (0, 0);
	VectorMA (kp_muzzle.org, -kp_muzzle.w, kp_muzzle.up, c);	VectorMA (c,  kp_muzzle.h, kp_muzzle.right, c);	qglVertex3fv (c);
	qglEnd ();

	qglPopMatrix ();

	KP_EndGunProjection ();

	qglEnable (GL_DEPTH_TEST);
	GL_TexEnv (GL_REPLACE);
	qglDisable (GL_BLEND);
	qglEnable (GL_CULL_FACE);
	qglDepthMask (GL_TRUE);
	qglColor4f (1, 1, 1, 1);
}

/*
=============
GL_DrawAliasFrameLerp_MDX

Kingpin MDX variant, ported from retail ref_gl.dll @ 0x10007AD0.
Each strip record in the glcmds carries a sub-object index dword after
the count; strips whose object bit is set in the entity's
invisible_objects mask are skipped (this is how Kingpin's location-based
damage hides blown-off/missing sub-objects).
=============
*/
void GL_DrawAliasFrameLerp_MDX (mdxheader_t *paliashdr, float backlerp)
{
	float 	l;
	daliasframe_t	*frame, *oldframe;
	dtrivertx_t	*v, *ov, *verts;
	int		*order;
	int		count, object;
	int		objectmask;
	float	frontlerp;
	float	alpha;
	vec3_t	move, delta, vectors[3];
	vec3_t	frontv, backv;
	int		i;
	int		index_xyz;
	float	*lerp;

	objectmask = currententity->invisible_objects;

	frame = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
		+ currententity->frame * paliashdr->framesize);
	verts = v = frame->verts;

	oldframe = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
		+ currententity->oldframe * paliashdr->framesize);
	ov = oldframe->verts;

	order = (int *)((byte *)paliashdr + paliashdr->ofs_glcmds);

	if (currententity->flags & RF_TRANSLUCENT)
		alpha = currententity->alpha;
	else
		alpha = 1.0;

	if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM) )
		qglDisable( GL_TEXTURE_2D );

	frontlerp = 1.0 - backlerp;

	// move should be the delta back to the previous frame * backlerp
	VectorSubtract (currententity->oldorigin, currententity->origin, delta);
	AngleVectors (currententity->angles, vectors[0], vectors[1], vectors[2]);

	move[0] = DotProduct (delta, vectors[0]);	// forward
	move[1] = -DotProduct (delta, vectors[1]);	// left
	move[2] = DotProduct (delta, vectors[2]);	// up

	VectorAdd (move, oldframe->translate, move);

	for (i=0 ; i<3 ; i++)
	{
		move[i] = backlerp*move[i] + frontlerp*frame->translate[i];
	}

	for (i=0 ; i<3 ; i++)
	{
		frontv[i] = frontlerp*frame->scale[i];
		backv[i] = backlerp*oldframe->scale[i];
	}

	lerp = s_lerped[0];

	kp_lerp16 = ( paliashdr->framesize == 7 * paliashdr->num_xyz + 40 );	// PATCH
	if ( currententity->frame == currententity->oldframe || ( currententity->renderfx & RF2_8 ) )
		GL_LerpVerts_Single( paliashdr->num_xyz, v, lerp, move, frame->scale );	// KP-PORT: retail 0x10007D00
	else
		GL_LerpVerts( paliashdr->num_xyz, v, ov, verts, lerp, move, frontv, backv );

	while (1)
	{
		// get the vertex count and primitive type
		count = *order++;
		if (!count)
			break;		// done

		object = *order++;		// MDX: sub-object index

		// Kingpin: retail checks the hidden-object mask BEFORE
		// the per-object skin bind below and skips both entirely for a
		// hidden strip (GL_DrawAliasFrameLerp @ 0x10007AD0, decompile
		// verified). Our previous ordering bound the (about-to-be-skipped)
		// skin first -- harmless for the final draw state since the next
		// visible strip's bind always overwrote it before anything was
		// drawn, but it didn't match retail's order and did unnecessary
		// GL_Bind calls for hidden sub-objects. Reordered to match exactly.
		if (objectmask & (1 << object))
		{
			order += 3 * (count < 0 ? -count : count);	// object hidden, skip the strip
			continue;
		}

		// Kingpin: MDX sub-parts bind a per-object actor skin
		// (retail GL_DrawAliasFrameLerp @ 0x10007AD0).  Props without
		// actor skins keep the entity-level texture (model skins[0]).
		if (!kp_envmap_pass && currententity->is_part && currentmodel->num_actor_skins > 0)
		{
			image_t	*oskin = NULL;

			if (object < 8 && currententity->object_skins[object] < currentmodel->num_actor_skins)
				oskin = currentmodel->actor_skins[currententity->object_skins[object]];
			if (!oskin)
				oskin = currentmodel->actor_skins[0];
			if (!oskin)
				oskin = r_notexture;	// retail always binds *something* here (dword_1006C134 fallback @ 0x10007AD0) -- an unbound GL texture unit samples as flat white, which combined with vertex lighting looks 'gray-white'
			GL_Bind (oskin->texnum);
		}

		if (count < 0)
		{
			count = -count;
			qglBegin (GL_TRIANGLE_FAN);
		}
		else
		{
			qglBegin (GL_TRIANGLE_STRIP);
		}

		if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM ) )
		{
			do
			{
				index_xyz = order[2];
				order += 3;

				qglColor4f( shadelight[0], shadelight[1], shadelight[2], alpha);
				qglVertex3fv (s_lerped[index_xyz]);

			} while (--count);
		}
		else
		{
			do
			{
				// texture coordinates come from the draw list
				index_xyz = order[2];
				if (kp_envmap_pass)
				{
					KP_EnvMapTexCoord (index_xyz, verts[index_xyz].lightnormalindex, ov[index_xyz].lightnormalindex, backlerp);
					qglTexCoord2f (kp_env_st[index_xyz][0], kp_env_st[index_xyz][1]);
				}
				else
					qglTexCoord2f (((float *)order)[0], ((float *)order)[1]);
				order += 3;

				// normals and vertexes come from the frame list
				// normals and vertexes come from the frame list
				// KP-PORT ("junior" directional-lighting green-tint
				// bug): retail's real per-vertex directional lighting (sub_10007370
				// @ 0x10007370) replaces the classic shadedots lookup here when
				// active -- see the KP_VertexDirLight block above GL_DrawAliasFrameLerp
				// for the full citation.
				if (kp_dir_lighting_active)
				{
					vec3_t litcolor;

					KP_VertexDirLight (index_xyz, ov[index_xyz].lightnormalindex, verts[index_xyz].lightnormalindex, backlerp, litcolor);
					qglColor4f (litcolor[0], litcolor[1], litcolor[2], alpha);
				}
				else
				{
					l = KP_SHADEDOT(index_xyz);
					qglColor4f (l* shadelight[0], l*shadelight[1], l*shadelight[2], alpha);
				}
				qglVertex3fv (s_lerped[index_xyz]);
			} while (--count);
		}

		qglEnd ();
	}

	if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM ) )
		qglEnable( GL_TEXTURE_2D );

	// KP-PORT: retail GL_DrawAliasFrameLerp tail --
	// run the model's sfx (muzzle flashes, attached emitters) unless this is
	// the env-map pass, the model has none, rdflags bit 4 is set, or
	// r_sfx_pause. KP-PORT: retail 0x10007FB5 also runs them for shell
	// entities (no 0x1C00 test there)
	if ( !kp_envmap_pass
		&& paliashdr->num_sfx_entries > 0 && !( r_newrefdef.rdflags & 4 ) && !r_sfx_pause->value )
		R_MDXModelSfx (paliashdr, objectmask, verts);

	// KP-PORT: retail r_showbbox (GL_DrawAliasFrameLerp tail,
	// 0x10007AD0). Draws every MDX part's per-frame bounding box (the hit
	// boxes stored at ofs_bbox_frames: 6 floats per part per frame, indexed
	// [frame + part * num_frames]) as translucent grey boxes in model space.
	// Uses the current frame only, not the lerped one, exactly like retail.
	if ( !kp_envmap_pass && r_showbbox->value && paliashdr->num_subobjects > 0 && paliashdr->ofs_bbox_frames > 0 )
	{
		int		j;
		float	*b;

		GL_Bind( r_particletexture->texnum );
		qglDisable( GL_BLEND );
		qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		qglEnable( GL_BLEND );
		GL_TexEnv( GL_MODULATE );
		for ( j = 0; j < paliashdr->num_subobjects; j++ )
		{
			b = (float *)( (byte *)paliashdr + paliashdr->ofs_bbox_frames )
				+ 6 * ( currententity->frame + j * paliashdr->num_frames );
			qglTexCoord2f( 0.4f, 0.4f );
			qglColor4f( 0.5f, 0.5f, 0.5f, 0.3f );
			qglBegin( GL_QUADS );
			qglVertex3f( b[0], b[1], b[2] ); qglVertex3f( b[3], b[1], b[2] ); qglVertex3f( b[3], b[1], b[5] ); qglVertex3f( b[0], b[1], b[5] );
			qglVertex3f( b[0], b[4], b[2] ); qglVertex3f( b[0], b[1], b[2] ); qglVertex3f( b[0], b[1], b[5] ); qglVertex3f( b[0], b[4], b[5] );
			qglVertex3f( b[3], b[4], b[2] ); qglVertex3f( b[0], b[4], b[2] ); qglVertex3f( b[0], b[4], b[5] ); qglVertex3f( b[3], b[4], b[5] );
			qglVertex3f( b[3], b[1], b[2] ); qglVertex3f( b[3], b[4], b[2] ); qglVertex3f( b[3], b[4], b[5] ); qglVertex3f( b[3], b[1], b[5] );
			qglVertex3f( b[0], b[1], b[5] ); qglVertex3f( b[3], b[1], b[5] ); qglVertex3f( b[3], b[4], b[5] ); qglVertex3f( b[0], b[4], b[5] );
			qglVertex3f( b[0], b[1], b[2] ); qglVertex3f( b[0], b[4], b[2] ); qglVertex3f( b[3], b[4], b[2] ); qglVertex3f( b[3], b[1], b[2] );
			qglEnd();
		}
		// (retail leaves blending on here; the port restores the usual state)
		qglDisable( GL_BLEND );
		qglColor4f( 1, 1, 1, 1 );
	}
}


#if 1
/*
=============
GL_DrawAliasShadow
=============
*/
extern	vec3_t			lightspot;

void GL_DrawAliasShadow (dmdl_t *paliashdr, int posenum)
{
	dtrivertx_t	*verts;
	int		*order;
	vec3_t	point;
	float	height, lheight;
	int		count;
	daliasframe_t	*frame;

	lheight = currententity->origin[2] - lightspot[2];

	frame = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames 
		+ currententity->frame * paliashdr->framesize);
	verts = frame->verts;

	height = 0;

	order = (int *)((byte *)paliashdr + paliashdr->ofs_glcmds);

	height = -lheight + 0.1;	// PATCH: 0.1 above the floor (retail 1.0)

	while (1)
	{
		// get the vertex count and primitive type
		count = *order++;
		if (!count)
			break;		// done
		if (count < 0)
		{
			count = -count;
			qglBegin (GL_TRIANGLE_FAN);
		}
		else
			qglBegin (GL_TRIANGLE_STRIP);

		do
		{
			// normals and vertexes come from the frame list
/*
			point[0] = verts[order[2]].v[0] * frame->scale[0] + frame->translate[0];
			point[1] = verts[order[2]].v[1] * frame->scale[1] + frame->translate[1];
			point[2] = verts[order[2]].v[2] * frame->scale[2] + frame->translate[2];
*/

			memcpy( point, s_lerped[order[2]], sizeof( point )  );

			point[0] -= shadevector[0]*(point[2]+lheight);
			point[1] -= shadevector[1]*(point[2]+lheight);
			point[2] = height;
//			height -= 0.001;
			// KP-PORT (shadow/floor z-fighting fix): checked
			// against retail's real compiled sub_100092D0 (recon/dump_shadow_mdx.txt)
			// -- confirmed genuinely absent/disabled in retail too, left commented.
			qglVertex3fv (point);

			order += 3;

//			verts++;

		} while (--count);

		qglEnd ();
	}	
}

#endif

/*
=============
GL_DrawAliasShadow_MDX

Kingpin MDX variant of GL_DrawAliasShadow, ported from retail ref_gl.dll's
sub_10009390 @ 0x10009390 (branched to from R_DrawAliasModel @ 0x10009680
on the same is_mdx flag that selects GL_DrawAliasFrameLerp_MDX over
GL_DrawAliasFrameLerp for the model draw just above the shadow call --
recon/dump_shadow_mdx.txt has the full decompile of both shadow functions).

// KP-PORT (shadow/stencil load-crash fix): this
// function did not exist in this port at all -- GL_DrawAliasShadow (the
// stock/non-MDX function above) was called unconditionally for EVERY
// model, including Kingpin's MDX player/NPC models. dmdl_t and mdxheader_t
// (qcommon/qfiles.h vs. ref_gl/gl_model.h) share an identical layout only
// through their first 7 int fields (through num_xyz); from field 7 on they
// diverge -- dmdl_t's ofs_glcmds sits at byte offset 60, but mdxheader_t's
// real ofs_glcmds sits at byte offset 64 (byte 60 is mdxheader_t's
// ofs_frames instead). GL_DrawAliasShadow read paliashdr->ofs_glcmds
// through a dmdl_t*, so for an MDX model it actually fetched mdxheader_t's
// ofs_frames value and walked raw FRAME bytes as if they were a glcmds
// strip/fan command list -- the first bytes of frame data (scale/
// translate floats) decode as a bogus, usually huge triangle-strip vertex
// count, and the loop (order += 3 per vertex, no bounds check) then reads
// arbitrarily far past the model's allocated extradata block until it hits
// unmapped memory -- an out-of-bounds-read access violation. This is a
// latent bug any time an MDX-format entity (player body, an NPC) is drawn
// on screen with gl_shadows->value nonzero (simple OR stencil -- this
// port's single blob-shadow path does not distinguish the two modes, see
// the call-site comment below); it reproduces as a load-game crash because
// a fresh new-game spawn point often has no MDX entity in view yet, while
// a saved game commonly resumes with the player's own body and/or nearby
// NPCs already on screen the instant the level draws.
//
// Fix: use a correctly-typed mdxheader_t* so ofs_glcmds resolves to the
// right member (matches retail's real MDX shadow offset, byte 64, exactly
// as confirmed in recon/dump_shadow_mdx.txt), and handle MDX's glcmds
// format correctly -- each strip/fan record carries one extra "sub-object
// index" dword after the count (same format GL_DrawAliasFrameLerp_MDX
// above already parses), honoring currententity->invisible_objects the
// same way that function does so a shadow is never cast by a hidden/
// blown-off sub-object.
//
// Simplification vs. retail, explicitly flagged: sub_10009390 has a whole
// second code path, gated on a static flag set when r_directional_lighting
// ->value is nonzero and the entity has RF2_DIR_LIGHTS, that instead
// projects onto the nearest of a small set of precomputed "shadow plane"
// candidates with distance-based alpha, sourcing vertex positions from a
// separate lerp buffer this port doesn't have. r_directional_lighting is
// already confirmed dead/unwired in this port, so only sub_10009390's simple,
// always-taken branch is ported here (straight-down projection via the
// existing shadow vector, identical math to the stock GL_DrawAliasShadow
// path above). Porting real directional-lighting-aware shadow-plane
// selection is a distinct, unscoped follow-up, only relevant if
// r_directional_lighting itself is ever implemented.
=============
*/
void GL_DrawAliasShadow_MDX (mdxheader_t *paliashdr, int posenum)
{
	// PATCH (community patch v1.21p12, byte patches in retail sub_10009390 at
	// 0x100093CE/0x1000953B/0x100095F1/0x100095FF/0x10009624): the
	// directional-lighting branch (world-space shadow away from the nearest
	// junior; still in kingpin-src-vanilla) is never taken any more -- the
	// shadow direction comes from KP_SetShadowVector for every model, drawn in
	// model space like MD2 (x/y SUBTRACT shadevector * (z + lheight), retail
	// added), 0.1 above the floor instead of 1.0, plus retail's per-vertex
	// (index % 10) * 0.01 bias.
	int		*order;
	vec3_t	point;
	float	lheight, h;
	int		count, object, idx;
	int		objectmask;

	objectmask = currententity->invisible_objects;
	lheight = currententity->origin[2] - lightspot[2];
	order = (int *)((byte *)paliashdr + paliashdr->ofs_glcmds);

	while (1)
	{
		// get the vertex count and primitive type
		count = *order++;
		if (!count)
			break;		// done

		object = *order++;		// MDX: sub-object index (see GL_DrawAliasFrameLerp_MDX)

		if (objectmask & (1 << object))
		{
			order += 3 * (count < 0 ? -count : count);	// object hidden, skip the strip
			continue;
		}

		if (count < 0)
		{
			count = -count;
			qglBegin (GL_TRIANGLE_FAN);
		}
		else
			qglBegin (GL_TRIANGLE_STRIP);

		do
		{
			idx = order[2];
			memcpy (point, s_lerped[idx], sizeof(point));

			h = point[2] + lheight;
			point[0] -= h * shadevector[0];
			point[1] -= h * shadevector[1];
			point[2] = (float)(idx % 10) * 0.01f + (0.1f - lheight);
			qglVertex3fv (point);

			order += 3;

		} while (--count);

		qglEnd ();
	}
}

/*
=============
KP_ShadowAlpha / KP_SetShadowVector

PATCH (community patch v1.21p12) "Improved shadows":
- P:sub_11007B91 (replaces retail's lightspot test at 0x1000A116): no shadow
  when the floor spot is at or above the eye, for RF2_NOSHADOW, or when the
  model is more than 175 units above the floor; alpha = 0.7 - height*0.004,
  at most 0.5, times the entity alpha for translucent models (which now get
  shadows too).
- P:sub_11007C0D (replaces the shadow GL setup at 0x1000A1E7): the shadow
  points away from the strongest light -- juniors (above the model; more than
  150 units above only counts when there is a single junior) and dlights,
  scored max(colour) * intensity / height -- and is drawn black at that
  alpha, depth writes off, through the stencil so overlapping triangles and
  models do not darken twice.
=============
*/
static float KP_ShadowAlpha (void)
{
	float	a;

	if (lightspot[2] >= r_newrefdef.vieworg[2])
		return 0;
	if (currententity->flags & RF_WEAPONMODEL)
		return 0;
	if (currententity->renderfx & RF2_NOSHADOW)
		return 0;
	a = 0.7f - (currententity->origin[2] - lightspot[2]) * 0.004f;
	if (a <= 0)
		return 0;
	if (a > 0.5f)
		a = 0.5f;
	if (currententity->flags & RF_TRANSLUCENT)
		a *= currententity->alpha;
	return a;
}

static void KP_SetShadowVector (void)
{
	model_lighting_t *ml = &currententity->model_lighting;
	float	best = 2.0f, s, mx, dz, yaw, len;
	float	bx = 0, by = 0;
	vec3_t	d;
	int		i;
	dlight_t *dl;

	for (i = 0; i < ml->num_dir_lights; i++)
	{
		VectorSubtract (ml->light_orgs[i], currententity->origin, d);
		dz = d[2];
		if (dz >= 0.1f)
		{
			if (dz > 150.0f && ml->num_dir_lights > 1)
				continue;
		}
		else if (dz >= -24.0f)
			dz = 0.1f;
		else
			continue;
		VectorNormalize (d);
		mx = ml->light_colors[i][0];
		if (mx < ml->light_colors[i][1]) mx = ml->light_colors[i][1];
		if (mx < ml->light_colors[i][2]) mx = ml->light_colors[i][2];
		s = mx * ml->light_intensities[i] / dz;
		if (s > best)
		{
			best = s;
			bx = d[0];
			by = d[1];
		}
	}

	dl = r_newrefdef.dlights;
	for (i = 0; dl && i < r_newrefdef.num_dlights; i++, dl++)
	{
		VectorSubtract (dl->origin, currententity->origin, d);
		dz = d[2];
		if (dz < 0.1f)
		{
			if (dz < -24.0f)
				continue;
			dz = 0.1f;
		}
		VectorNormalize (d);
		mx = dl->color[0];
		if (mx < dl->color[1]) mx = dl->color[1];
		if (mx < dl->color[2]) mx = dl->color[2];
		s = mx * dl->intensity / dz;
		if (s > best)
		{
			best = s;
			bx = d[0];
			by = d[1];
		}
	}

	// into model space (the caller rotates by yaw only)
	yaw = currententity->angles[YAW] - atan2 (by, bx) * (180.0 / M_PI);
	if (yaw < 0)
		yaw += 360.0f;
	len = sqrt (bx * bx + by * by);
	yaw = -(yaw * (M_PI / 180.0));
	shadevector[0] = cos (yaw) * len;
	shadevector[1] = sin (yaw) * len;
}

/*
** R_CullAliasModel
*/static qboolean R_CullAliasModel( vec3_t bbox[8], entity_t *e )
{
	int i;
	vec3_t		mins, maxs;
	dmdl_t		*paliashdr;
	vec3_t		vectors[3];
	vec3_t		thismins, oldmins, thismaxs, oldmaxs;
	daliasframe_t *pframe, *poldframe;
	vec3_t angles;
	int		num_frames;
	int		ofs_frames;

	paliashdr = (dmdl_t *)currentmodel->extradata;

	// Kingpin: MDX models store num_frames AND ofs_frames at offsets that differ
	// from dmdl_t's. dmdl_t.num_frames is header index [10], which in mdxheader_t
	// is num_sfx_defines; dmdl_t.ofs_frames is header index [14], which in mdxheader_t
	// is ofs_tris -- NOT ofs_frames (index [15]).
	//
	// KP-PORT FIX (MDX part-popping bug): this function
	// previously special-cased num_frames but still read paliashdr->ofs_frames
	// through the dmdl_t pointer, so for every MDX model the frame pointer landed
	// on the TRIANGLE array instead of the frame array. The resulting mins/maxs
	// were garbage (measured on actors/bitch/body.mdx: correct frame-465 bounds
	// are (-3.77,-15.03,-23.70)..(48.64,12.33,43.56); the buggy read produced
	// (2.33e-08,3.40e-19,1.97e-38)..(1.93e+27,3.40e-19,4.93e-33)), which made the
	// frustum test flip with camera angle -- MDX body parts popping in and out.
	//
	// Retail keeps two separate functions for exactly this reason, identical in
	// every other respect: R_CullAliasModel (ref_gl.dll 0x1000A290) reads
	// header[10]/header[14], R_CullAliasModel_MDX (0x1000A5F0) reads
	// header[9]/header[15]. framesize is header[4] in both, so it needs no case.
	if ( ((mdxheader_t *)paliashdr)->ident == MDX_IDENT )
	{
		num_frames = ((mdxheader_t *)paliashdr)->num_frames;
		ofs_frames = ((mdxheader_t *)paliashdr)->ofs_frames;
	}
	else
	{
		num_frames = paliashdr->num_frames;
		ofs_frames = paliashdr->ofs_frames;
	}

	// KP-PORT: RF2_MODULUS_FRAME wraps out-of-range frames (retail
	// 0x1000A290 / 0x1000A5F0 / 0x10009680) instead of reporting them
	if ( ( ( e->frame >= num_frames ) || ( e->frame < 0 )
		|| ( e->oldframe >= num_frames ) || ( e->oldframe < 0 ) )
		&& ( e->renderfx & RF2_MODULUS_FRAME ) && num_frames > 0 )
	{
		e->frame %= num_frames;
		e->oldframe %= num_frames;
		if ( e->frame < 0 )
			e->frame = 0;
		if ( e->oldframe < 0 )
			e->oldframe = 0;
	}
	if ( ( e->frame >= num_frames ) || ( e->frame < 0 ) )
	{
		ri.Con_Printf (PRINT_ALL, "R_CullAliasModel %s: no such frame %d\n",
			currentmodel->name, e->frame);
		e->frame = 0;
	}
	if ( ( e->oldframe >= num_frames ) || ( e->oldframe < 0 ) )
	{
		ri.Con_Printf (PRINT_ALL, "R_CullAliasModel %s: no such oldframe %d\n",
			currentmodel->name, e->oldframe);
		e->oldframe = 0;
	}

	pframe = ( daliasframe_t * ) ( ( byte * ) paliashdr + 
		                              ofs_frames +
									  e->frame * paliashdr->framesize);

	poldframe = ( daliasframe_t * ) ( ( byte * ) paliashdr + 
		                              ofs_frames +
									  e->oldframe * paliashdr->framesize);

	/*
	** compute axially aligned mins and maxs
	*/
	if ( pframe == poldframe )
	{
		for ( i = 0; i < 3; i++ )
		{
			mins[i] = pframe->translate[i];
			maxs[i] = mins[i] + pframe->scale[i]*255;
		}
	}
	else
	{
		for ( i = 0; i < 3; i++ )
		{
			thismins[i] = pframe->translate[i];
			thismaxs[i] = thismins[i] + pframe->scale[i]*255;

			oldmins[i]  = poldframe->translate[i];
			oldmaxs[i]  = oldmins[i] + poldframe->scale[i]*255;

			if ( thismins[i] < oldmins[i] )
				mins[i] = thismins[i];
			else
				mins[i] = oldmins[i];

			if ( thismaxs[i] > oldmaxs[i] )
				maxs[i] = thismaxs[i];
			else
				maxs[i] = oldmaxs[i];
		}
	}


	/*
	** compute a full bounding box
	*/
	for ( i = 0; i < 8; i++ )
	{
		vec3_t   tmp;

		if ( i & 1 )
			tmp[0] = mins[0];
		else
			tmp[0] = maxs[0];

		if ( i & 2 )
			tmp[1] = mins[1];
		else
			tmp[1] = maxs[1];

		if ( i & 4 )
			tmp[2] = mins[2];
		else
			tmp[2] = maxs[2];

		VectorCopy( tmp, bbox[i] );
	}

	/*
	** rotate the bounding box
	*/
	VectorCopy( e->angles, angles );
	angles[YAW] = -angles[YAW];
	AngleVectors( angles, vectors[0], vectors[1], vectors[2] );

	for ( i = 0; i < 8; i++ )
	{
		vec3_t tmp;

		VectorCopy( bbox[i], tmp );

		bbox[i][0] = DotProduct( vectors[0], tmp );
		bbox[i][1] = -DotProduct( vectors[1], tmp );
		bbox[i][2] = DotProduct( vectors[2], tmp );

		VectorAdd( e->origin, bbox[i], bbox[i] );
	}

	{
		int p, f, aggregatemask = ~0;

		for ( p = 0; p < 8; p++ )
		{
			int mask = 0;

			for ( f = 0; f < 4; f++ )
			{
				float dp = DotProduct( frustum[f].normal, bbox[p] );

				if ( ( dp - frustum[f].dist ) < 0 )
				{
					mask |= ( 1 << f );
				}
			}

			aggregatemask &= mask;
		}

		if ( aggregatemask )
			return true;

		return false;
	}
}

/*
=================
R_DrawAliasModel

=================
*/
void R_DrawAliasModel (entity_t *e, int texture_map)
{
	int			i;
	dmdl_t		*paliashdr;
	float		an;
	qboolean	blended = false;
	vec3_t		bbox[8];
	image_t		*skin;

	// KP-PORT: retail 0x10009680 starts with
	// RF2_PASSALPHA -> RF_TRANSLUCENT (the alpha comes from cl_ents.c)
	if ( e->renderfx & RF2_PASSALPHA )
		e->flags |= RF_TRANSLUCENT;

	if ( !( e->flags & RF_WEAPONMODEL ) )
	{
		if ( R_CullAliasModel( bbox, e ) )
			return;
	}

	if ( e->flags & RF_WEAPONMODEL )
	{
		if ( r_lefthand->value == 2 )
			return;
	}

	paliashdr = (dmdl_t *)currentmodel->extradata;

	// KP-PORT: retail clears lightspot per entity before lighting, so an
	// entity whose R_LightPoint finds no surface (or that skips it) draws no
	// shadow instead of one at the previous entity's floor height
	VectorClear (lightspot);

	//
	// get lighting information
	//
	// PMM - rewrote, reordered to handle new shells & mixing
	// PMM - 3.20 code .. replaced with original way of doing it to keep mod authors happy
	//
	if ( currententity->flags & ( RF_SHELL_HALF_DAM | RF_SHELL_GREEN | RF_SHELL_RED | RF_SHELL_BLUE | RF_SHELL_DOUBLE ) )
	{
		VectorClear (shadelight);
		if (currententity->flags & RF_SHELL_HALF_DAM)
		{
				shadelight[0] = 0.56;
				shadelight[1] = 0.59;
				shadelight[2] = 0.45;
		}
		if ( currententity->flags & RF_SHELL_DOUBLE )
		{
			shadelight[0] = 0.9;
			shadelight[1] = 0.7;
		}
		if ( currententity->flags & RF_SHELL_RED )
			shadelight[0] = 1.0;
		if ( currententity->flags & RF_SHELL_GREEN )
			shadelight[1] = 1.0;
		if ( currententity->flags & RF_SHELL_BLUE )
			shadelight[2] = 1.0;
	}
/*
		// PMM -special case for godmode
		if ( (currententity->flags & RF_SHELL_RED) &&
			(currententity->flags & RF_SHELL_BLUE) &&
			(currententity->flags & RF_SHELL_GREEN) )
		{
			for (i=0 ; i<3 ; i++)
				shadelight[i] = 1.0;
		}
		else if ( currententity->flags & ( RF_SHELL_RED | RF_SHELL_BLUE | RF_SHELL_DOUBLE ) )
		{
			VectorClear (shadelight);

			if ( currententity->flags & RF_SHELL_RED )
			{
				shadelight[0] = 1.0;
				if (currententity->flags & (RF_SHELL_BLUE|RF_SHELL_DOUBLE) )
					shadelight[2] = 1.0;
			}
			else if ( currententity->flags & RF_SHELL_BLUE )
			{
				if ( currententity->flags & RF_SHELL_DOUBLE )
				{
					shadelight[1] = 1.0;
					shadelight[2] = 1.0;
				}
				else
				{
					shadelight[2] = 1.0;
				}
			}
			else if ( currententity->flags & RF_SHELL_DOUBLE )
			{
				shadelight[0] = 0.9;
				shadelight[1] = 0.7;
			}
		}
		else if ( currententity->flags & ( RF_SHELL_HALF_DAM | RF_SHELL_GREEN ) )
		{
			VectorClear (shadelight);
			// PMM - new colors
			if ( currententity->flags & RF_SHELL_HALF_DAM )
			{
				shadelight[0] = 0.56;
				shadelight[1] = 0.59;
				shadelight[2] = 0.45;
			}
			if ( currententity->flags & RF_SHELL_GREEN )
			{
				shadelight[1] = 1.0;
			}
		}
	}
			//PMM - ok, now flatten these down to range from 0 to 1.0.
	//		max_shell_val = max(shadelight[0], max(shadelight[1], shadelight[2]));
	//		if (max_shell_val > 0)
	//		{
	//			for (i=0; i<3; i++)
	//			{
	//				shadelight[i] = shadelight[i] / max_shell_val;
	//			}
	//		}
	// pmm
*/
	// KP-PORT: retail R_DrawAliasModel 0x10009680 -- the
	// fixed-shade cases (RF_FULLBRIGHT 1.0, RF_DIMLIGHT 0.8, RF2_PASSLIGHT
	// (renderfx & 31)/31) still call R_LightPoint when shadows are on and
	// the entity casts one, so the shadow gets this entity's lightspot and
	// not the previous entity's.
	else if ( currententity->flags & (RF_FULLBRIGHT | RF_DIMLIGHT)
		|| ( currententity->renderfx & RF2_PASSLIGHT ) )
	{
		float	v;

		if ( !( currententity->renderfx & RF2_NOSHADOW ) && gl_shadows->value )
			R_LightPoint (currententity->origin, shadelight);
		if ( currententity->flags & RF_FULLBRIGHT )
			v = 1.0f;
		else if ( currententity->flags & RF_DIMLIGHT )
			v = 0.8f;
		else
			v = (float)( currententity->renderfx & 0x1F ) * ( 1.0f / 31.0f );
		for (i=0 ; i<3 ; i++)
			shadelight[i] = v;
	}
	else
	{
		R_LightPoint (currententity->origin, shadelight);

		// KP-PORT: retail 0x10009680 (0x1000993C) scales the light point by 0.4
		// for models with directional lighting (the frame lerp then replaces it
		// with the per-vertex dir colour; it still feeds the weapon light level)
		if ( r_directional_lighting->value && ( currententity->renderfx & RF2_DIR_LIGHTS ) )
			VectorScale (shadelight, 0.4f, shadelight);

		// player lighting hack for communication back to server
		// big hack!
		if ( currententity->flags & RF_WEAPONMODEL )
		{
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
		
		if ( gl_monolightmap->string[0] != '0' )
		{
			float s = shadelight[0];

			if ( s < shadelight[1] )
				s = shadelight[1];
			if ( s < shadelight[2] )
				s = shadelight[2];

			shadelight[0] = s;
			shadelight[1] = s;
			shadelight[2] = s;
		}
	}

	if ( currententity->flags & RF_MINLIGHT )
	{
		for (i=0 ; i<3 ; i++)
			if (shadelight[i] > 0.1)
				break;
		if (i == 3)
		{
			shadelight[0] = 0.1;
			shadelight[1] = 0.1;
			shadelight[2] = 0.1;
		}
	}

	if ( currententity->flags & RF_GLOW )
	{	// bonus items will pulse with time
		float	scale;
		float	min;

		scale = 0.02 * sin(r_newrefdef.time*7);	// KP-PORT: retail amplitude 0.02 (Q2 0.1)
		for (i=0 ; i<3 ; i++)
		{
			min = shadelight[i] * 0.2;	// KP-PORT: retail floor 0.2 (Q2 0.8)
			shadelight[i] += scale;
			if (shadelight[i] < min)
				shadelight[i] = min;
		}
	}

// =================
// PGM	ir goggles color override
	if ( r_newrefdef.rdflags & RDF_IRGOGGLES && currententity->flags & RF_IR_VISIBLE)
	{
		shadelight[0] = 1.0;
		shadelight[1] = 0.0;
		shadelight[2] = 0.0;
	}
// PGM	
// =================

	shadedots = r_avertexnormal_dots[((int)(currententity->angles[1] * (SHADEDOT_QUANT / 360.0))) & (SHADEDOT_QUANT - 1)];
	
	an = currententity->angles[1]/180*M_PI;
	shadevector[0] = cos(-an);
	shadevector[1] = sin(-an);
	shadevector[2] = 1;
	VectorNormalize (shadevector);

	//
	// locate the proper data
	//

	// KP-PORT: retail counts the MDX header's own num_tris (field 7); the
	// dmdl_t view of an MDX header reads num_glcmds there
	if ( ((mdxheader_t *)paliashdr)->ident == MDX_IDENT )
		c_alias_polys += ((mdxheader_t *)paliashdr)->num_tris;
	else
		c_alias_polys += paliashdr->num_tris;

	//
	// draw all the triangles
	//
	if (currententity->flags & RF_DEPTHHACK) // hack the depth range to prevent view model from poking into walls
		qglDepthRange (gldepthmin, gldepthmin + 0.3*(gldepthmax-gldepthmin));

	if ( currententity->flags & RF_WEAPONMODEL )
		KP_BeginGunProjection ();	// PATCH: gun FOV (was: hand 1 only, scene fov_y)

    qglPushMatrix ();
	e->angles[PITCH] = -e->angles[PITCH];	// sigh.
	R_RotateForEntity (e);
	e->angles[PITCH] = -e->angles[PITCH];	// sigh.

	// select skin
	if (currententity->skin)
		skin = currententity->skin;	// custom player skin
	else
	{
		// KP-PORT: retail indexes all 64 model skin slots (port guard: < 0)
		if (currententity->skinnum >= KP_MAX_MODEL_SKINS || currententity->skinnum < 0)
			skin = currentmodel->skins[0];
		else
		{
			skin = currentmodel->skins[currententity->skinnum];
			if (!skin)
				skin = currentmodel->skins[0];
		}
	}
	// KP-PORT: the RF_REFL_MAP env pass binds
	// textures/reflmap.tga (retail active_effect = tex_reflmap)
	if (texture_map == 1)
		skin = tex_reflmap;
	else if (texture_map == 2)
		skin = tex_specular;	// retail active_effect = tex_specular (gl_test_specpass)
	if (!skin)
		skin = r_notexture;	// fallback...
	GL_Bind(skin->texnum);

	// draw it

	qglShadeModel (GL_SMOOTH);

	// PATCH (P:sub_11007FBB at 0x10009CCA): bright team skins at 150% --
	// texture * colour * 2 through the combiner
	if (currententity->flags & RF_BRIGHTTEAM)
	{
		qglTexEnvf (GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 2);
		GL_TexEnv (GL_COMBINE_ARB);
	}
	else
		GL_TexEnv( GL_MODULATE );
	// KP-PORT: retail blends the skin pass of an RF_REFL_MAP
	// model over its env pass (skin alpha masks the chrome); the env pass
	// itself is never blended, even for translucent entities.
	if ( ( !texture_map && ( currententity->flags & RF_REFL_MAP ) )
		|| ( !texture_map && ( currententity->flags & RF_TRANSLUCENT ) )
		|| texture_map == 2 )	// KP-PORT: retail always blends the specular pass
	{
		blended = true;
		// KP-PORT: retail's decompiled R_DrawAliasModel
		// (ref_gl.dll @ 0x10009680) explicitly sets qglBlendFunc(GL_SRC_ALPHA,
		// GL_ONE_MINUS_SRC_ALPHA) here (after saving off whatever blend func was active
		// before, and restoring it once this draw is done) rather than assuming the
		// blend func left over from an unrelated earlier draw call is already correct.
		// Our port only ever qglEnable(GL_BLEND)'d here with no explicit qglBlendFunc,
		// relying entirely on R_BlendLightmaps's own unconditional restore-to-SRC_ALPHA
		// (gl_rsurf.c) happening earlier the same frame -- which it currently always does,
		// but only because every one of its early-return paths sits before that function
		// touches blend func at all. Setting it explicitly here removes that hidden
		// cross-file dependency for translucent alias/MDX draws.
		qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		qglEnable (GL_BLEND);
	}


	{
		// Kingpin: MDX models store num_frames at a different offset than dmdl_t
		int num_frames = ( ((mdxheader_t *)paliashdr)->ident == MDX_IDENT ) ?
			((mdxheader_t *)paliashdr)->num_frames : paliashdr->num_frames;

		if ( ( currententity->renderfx & RF2_MODULUS_FRAME ) && num_frames > 0 )
		{
			currententity->frame %= num_frames;
			currententity->oldframe %= num_frames;
			if ( currententity->frame < 0 )
				currententity->frame = 0;
			if ( currententity->oldframe < 0 )
				currententity->oldframe = 0;
		}

		if ( (currententity->frame >= num_frames)
			|| (currententity->frame < 0) )
		{
			ri.Con_Printf (PRINT_ALL, "R_DrawAliasModel %s: no such frame %d\n",
				currentmodel->name, currententity->frame);
			currententity->frame = 0;
			currententity->oldframe = 0;
		}

		if ( (currententity->oldframe >= num_frames)
			|| (currententity->oldframe < 0))
		{
			ri.Con_Printf (PRINT_ALL, "R_DrawAliasModel %s: no such oldframe %d\n",
				currentmodel->name, currententity->oldframe);
			currententity->frame = 0;
			currententity->oldframe = 0;
		}
	}

	// KP-PORT: renderfx2 bit 8 (RF2_8, the view weapon on an RDF_NOLERP
	// frame) is handled in the frame-lerp functions (GL_LerpVerts_Single, as
	// retail 0x100078ED / 0x10007D01): new frame's vertices, but `move` and
	// the dir-light normals still blended with backlerp
	if ( !r_lerpmodels->value )
		currententity->backlerp = 0;

	// KP-PORT ("junior" directional-lighting green-tint
	// bug, full accurate port): retail's real activation gate for the
	// per-vertex directional lighting system (R_DrawAliasModel 0x10009680:
	// dword_100FA53C), ported exactly -- see the KP_BuildDirLightMatrix/
	// KP_PrepareDirLighting/KP_VertexDirLight block above GL_DrawAliasFrameLerp
	// for the full citation and scope notes. Placed here (immediately before
	// the mesh-draw dispatch, after the backlerp-zero check) to match
	// retail's own real insertion point exactly.
	kp_dir_lighting_active = (r_directional_lighting->value != 0.0f)
		&& (currententity->renderfx & RF2_DIR_LIGHTS) != 0;
	if (kp_dir_lighting_active)
	{
		vec3_t neg_angles;

		VectorScale (currententity->angles, -1.0f, neg_angles);
		KP_BuildDirLightMatrix (neg_angles);
		KP_PrepareDirLighting (currententity);
	}
	// KP-PORT: entity scale (retail R_DrawAliasModel 0x10009680:
	// glScalef(scale+1) and a scale*24 lift around the mesh draw; s.scale is
	// the game's cast_info.scale - 1, so 0 = normal size). The port copied
	// the value into entity_t but never used it.
	if (currententity->scale != 0)
	{
		float	s = currententity->scale + 1.0f;

		qglPushMatrix ();
		qglScalef (s, s, s);
		qglTranslatef (0, 0, currententity->scale * 24.0f);
	}
	if (texture_map)
	{
		KP_EnvMapSetup ();
		kp_envmap_pass = texture_map;
	}
	if (r_debug_lighting->value)	// KP-PORT: retail draws lighting only
		qglDisable (GL_TEXTURE_2D);
	// Kingpin: MDX models draw through the multi-part path
	if (((mdxheader_t *)paliashdr)->ident == MDX_IDENT)
		GL_DrawAliasFrameLerp_MDX ((mdxheader_t *)paliashdr, currententity->backlerp);
	else
		GL_DrawAliasFrameLerp (paliashdr, currententity->backlerp);
	kp_envmap_pass = 0;
	if (r_debug_lighting->value)
		qglEnable (GL_TEXTURE_2D);
	if (currententity->scale != 0)
		qglPopMatrix ();
	GL_TexEnv( GL_REPLACE );
	qglShadeModel (GL_FLAT);

	qglPopMatrix ();

#if 0
	qglDisable( GL_CULL_FACE );
	qglPolygonMode( GL_FRONT_AND_BACK, GL_LINE );
	qglDisable( GL_TEXTURE_2D );
	qglBegin( GL_TRIANGLE_STRIP );
	for ( i = 0; i < 8; i++ )
	{
		qglVertex3fv( bbox[i] );
	}
	qglEnd();
	qglEnable( GL_TEXTURE_2D );
	qglPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	qglEnable( GL_CULL_FACE );
#endif

	if ( currententity->flags & RF_WEAPONMODEL )
		KP_EndGunProjection ();

	if ( blended )
	{
		qglDisable (GL_BLEND);
	}
	if (currententity->flags & RF_BRIGHTTEAM)
	{
		qglTexEnvf (GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1);
		GL_TexEnv (GL_MODULATE);
	}

	if (currententity->flags & RF_DEPTHHACK)
		qglDepthRange (gldepthmin, gldepthmax);

#if 1
	{
	qboolean shadow_wanted;
	// KP-PORT (Shadows menu real semantics): retail's real gl_shadows
	// values are 0="no"(off)/1="yes"(on)/2="auto" (recon/dump_shadow_menu.txt, VID_MenuInit
	// 0x44AA40's real off_45A708 itemnames array), not this port's former off/simple/stencil
	// guess -- and "auto" is a genuine distinct runtime behavior (gl_shadows_auto_active, see
	// gl_rmain.c's R_UpdateShadowsAutoState), not just a differently-labeled alias for "on".
	// Mirrors retail's exact float-exact gl_shadows->value < 1.0 / == 1.0 / else-is-auto
	// branching from R_DrawAliasModel (0x10009680, decomp/ref_gl/10009680_R_DrawAliasModel.c
	// lines ~377-405).
	if (gl_shadows->value < 1.0f)
		shadow_wanted = false;
	else if (gl_shadows->value == 1.0f)
		shadow_wanted = true;
	else
		shadow_wanted = gl_shadows_auto_active;

	// KP-PORT (static-prop shadow fix -- the
	// ru_testmap.bsp decorative prop (real classname props2_gargoyle, origin "111 22
	// 114" in the map's entity lump) casting a shadow retail does not draw for it):
	// retail's real R_DrawAliasModel (ref_gl.dll 0x10009680, decomp/ref_gl/
	// 10009680_R_DrawAliasModel.c lines ~377-381) gates its actual shadow-draw dispatch
	// (the call to sub_10009390/sub_100092D0 -- this port's GL_DrawAliasShadow_MDX/
	// GL_DrawAliasShadow) on `((_DWORD)::entity[18] & 0x2000) != 0` in addition to the
	// RF_TRANSLUCENT|RF_WEAPONMODEL check already ported below -- entity[18] is byte
	// offset 72, which this port's own entity_t (client/ref.h line 79, commented
	// "@72: entity_state.renderfx2") already identifies as the renderfx2 field, and
	// 0x2000 is RF2_NOSHADOW (game/q_shared.h). This port's gate never checked it.
	// Confirmed server-side against the genuine Kingpin SDK source: kpgame/
	// g_joe_misc.c's SP_props2_gargoyle -- the real spawn function for
	// ru_testmap.bsp's "props2_gargoyle" entity -- explicitly sets
	// `self->s.renderfx2 |= RF2_NOSHADOW;` on spawn (SP_props2_buoy_animate does the
	// same for its own static decorative prop), so this is a genuine, decompile- and
	// SDK-confirmed static-decorative-prop shadow exclusion, not a guess.
	// PATCH (community patch v1.21p12, "Improved shadows"): see KP_ShadowAlpha /
	// KP_SetShadowVector. Translucent models now cast shadows too (retail
	// 0x1000A147 test 0x24 -> 0x4); the model is rotated by yaw only
	// (P:sub_11007F6E instead of R_RotateForEntity); the shadow is blended at
	// the computed alpha, through the stencil when there is one.
	// Kept from the port: no shadow without a lightspot, polygon offset.
	if (shadow_wanted && !texture_map	// KP-PORT: once per entity, not again for the env pass
		&& !VectorCompare (lightspot, vec3_origin))
	{
		float	shadowalpha = KP_ShadowAlpha ();

		if (shadowalpha > 0)
		{
			qglPushMatrix ();
			qglTranslatef (e->origin[0], e->origin[1], e->origin[2]);
			qglRotatef (e->angles[YAW], 0, 0, 1);
			KP_SetShadowVector ();

			qglColor4f (0, 0, 0, shadowalpha);
			qglDisable (GL_TEXTURE_2D);
			qglDepthMask (GL_FALSE);
			qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			qglEnable (GL_BLEND);
			if (gl_state.stencil_bits)
			{
				qglEnable (GL_STENCIL_TEST);
				qglStencilFunc (GL_EQUAL, 0, ~0);
				qglStencilOp (GL_KEEP, GL_KEEP, GL_INCR);
			}
			qglEnable (GL_POLYGON_OFFSET_FILL);
			qglPolygonOffset (-1.0f, -2.0f);

			if (((mdxheader_t *)paliashdr)->ident == MDX_IDENT)
				GL_DrawAliasShadow_MDX ((mdxheader_t *)paliashdr, currententity->frame );
			else
				GL_DrawAliasShadow (paliashdr, currententity->frame );

			qglDisable (GL_POLYGON_OFFSET_FILL);
			if (gl_state.stencil_bits)
				qglDisable (GL_STENCIL_TEST);
			qglDisable (GL_BLEND);
			qglDepthMask (GL_TRUE);
			qglEnable (GL_TEXTURE_2D);
			qglPopMatrix ();
		}
	}
	}
#endif
	qglColor4f (1,1,1,1);
}


