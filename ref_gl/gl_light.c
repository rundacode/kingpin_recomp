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
// r_light.c

#include "gl_local.h"

int	r_dlightframecount;

#define	DLIGHT_CUTOFF	64

/*
=============================================================================

DYNAMIC LIGHTS BLEND RENDERING

=============================================================================
*/

void R_RenderDlight (dlight_t *light)
{
	int		i, j;
	float	a;
	vec3_t	v;
	float	rad;

	rad = light->intensity * 0.35;

	VectorSubtract (light->origin, r_origin, v);
#if 0
	// FIXME?
	if (VectorLength (v) < rad)
	{	// view is inside the dlight
		V_AddBlend (light->color[0], light->color[1], light->color[2], light->intensity * 0.0003, v_blend);
		return;
	}
#endif

	qglBegin (GL_TRIANGLE_FAN);
	qglColor3f (light->color[0]*0.2, light->color[1]*0.2, light->color[2]*0.2);
	for (i=0 ; i<3 ; i++)
		v[i] = light->origin[i] - vpn[i]*rad;
	qglVertex3fv (v);
	qglColor3f (0,0,0);
	for (i=16 ; i>=0 ; i--)
	{
		a = i/16.0 * M_PI*2;
		for (j=0 ; j<3 ; j++)
			v[j] = light->origin[j] + vright[j]*cos(a)*rad
				+ vup[j]*sin(a)*rad;
		qglVertex3fv (v);
	}
	qglEnd ();
}

/*
=============
R_RenderDlights
=============
*/
void R_RenderDlights (void)
{
	int		i;
	dlight_t	*l;

	if (!gl_flashblend->value)
		return;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
											//  advanced yet for this frame
	qglDepthMask (0);
	qglDisable (GL_TEXTURE_2D);
	qglShadeModel (GL_SMOOTH);
	qglEnable (GL_BLEND);
	qglBlendFunc (GL_ONE, GL_ONE);

	l = r_newrefdef.dlights;
	for (i=0 ; i<r_newrefdef.num_dlights ; i++, l++)
		R_RenderDlight (l);

	qglColor3f (1,1,1);
	qglDisable (GL_BLEND);
	qglEnable (GL_TEXTURE_2D);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglDepthMask (1);
}


/*
=============================================================================

DYNAMIC LIGHTS

=============================================================================
*/

/*
=============
R_MarkLights
=============
*/
// PATCH (community patch v1.21p12, P:sub_1100950A, used for the world and for
// bmodels): "improved dynamic lighting" -- the light is moved into the
// entity's space (translation only), and each surface of a node is marked only
// if it faces the light (translucent ones are lit from both sides) and the
// light's circle on the plane overlaps the surface's texture extents. Retail
// marked every surface of every node in range: dlights showed through thin
// walls and never lit moving bmodels correctly.
static void R_MarkLights_r (dlight_t *light, vec3_t lorg, int bit, mnode_t *node)
{
	cplane_t	*splitplane;
	float		dist, pdist, r, sv, ext;
	msurface_t	*surf;
	mtexinfo_t	*tex;
	int			i, k;

	while (node->contents == -1)
	{
		splitplane = node->plane;
		dist = DotProduct (lorg, splitplane->normal) - splitplane->dist;

		if (dist > light->intensity)
		{
			node = node->children[0];
			continue;
		}
		if (dist < -light->intensity)
		{
			node = node->children[1];
			continue;
		}

		surf = r_worldmodel->surfaces + node->firstsurface;	// inline bmodels share the world's surfaces
		for (i=0 ; i<node->numsurfaces ; i++, surf++)
		{
			tex = surf->texinfo;
			pdist = DotProduct (lorg, surf->plane->normal) - surf->plane->dist;
			if (!(tex->flags & (SURF_TRANS33|SURF_TRANS66)) && pdist != 0
				&& ((pdist < 0) != ((surf->flags & SURF_PLANEBACK) != 0)))
				continue;	// light behind the surface
			r = light->intensity - (float)fabs (pdist);
			if (r <= 0)
				continue;
			for (k = 0; k < 2; k++)
			{
				float	len = (float)sqrt (DotProduct (tex->vecs[k], tex->vecs[k]));

				vec3_t	imp;

				VectorMA (lorg, -pdist, surf->plane->normal, imp);	// the light projected onto the plane
				sv = DotProduct (imp, tex->vecs[k]) + tex->vecs[k][3] - surf->texturemins[k];
				ext = len * r;
				if (sv <= -ext || sv >= surf->extents[k] + ext)
					break;
			}
			if (k < 2)
				continue;
			if (surf->dlightframe != r_dlightframecount)
			{
				surf->dlightbits = 0;
				surf->dlightframe = r_dlightframecount;
			}
			surf->dlightbits |= bit;
		}

		R_MarkLights_r (light, lorg, bit, node->children[0]);
		node = node->children[1];
	}
}

void R_MarkLights (dlight_t *light, int bit, mnode_t *node)
{
	vec3_t	lorg;

	VectorCopy (light->origin, lorg);
	if (currententity && currententity->model && currententity->model != r_worldmodel)
		VectorSubtract (lorg, currententity->origin, lorg);
	R_MarkLights_r (light, lorg, bit, node);
}

/*
=============
R_PushDlights
=============
*/
void R_PushDlights (void)
{
	int		i;
	dlight_t	*l;

	if (gl_flashblend->value)
		return;

	r_dlightframecount = r_framecount + 1;	// because the count hasn't
											//  advanced yet for this frame
	l = r_newrefdef.dlights;
	currententity = NULL;	// PATCH (P:sub_11009770): world space
	for (i=0 ; i<r_newrefdef.num_dlights ; i++, l++)
		R_MarkLights ( l, 1<<i, r_worldmodel->nodes );
}


/*
=============================================================================

LIGHTMAP BURNS  (KP-PORT, retail ref_gl 0x10006760/0x10006640/0x10006310)

Each refdef burn entry permanently edits the lightmap samples of the world
surfaces near it (all styles): luxels within `radius` (octagonal distance on
the surface, like dlights) get f = (radius-d)/radius*intensity. f <= 0 darkens
(c += c*colour*f), f > 0 adds colour (c += f*colour*255, clamped). Touched
surfaces get SURF_LIGHTMAP_DIRTY so gl_rsurf.c re-uploads their lightmap.
The marks stay until the map is reloaded.

=============================================================================
*/

static void R_BurnSurface (kp_burn_t *b, msurface_t *surf, float pdist)
{
	int			smax, tmax, size, map, s, t, sd, td, d, j;
	float		local_s, local_t, f, v;
	vec3_t		impact;
	byte		*lm, *p;
	mtexinfo_t	*tex;
	float		invS, invT;

	lm = surf->samples;
	if (!lm)
		return;

	tex = surf->texinfo;
	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;
	invS = 1.0f / (float)sqrt (DotProduct (tex->vecs[0], tex->vecs[0]));
	invT = 1.0f / (float)sqrt (DotProduct (tex->vecs[1], tex->vecs[1]));

	for (map = 0; map < MAXLIGHTMAPS && surf->styles[map] != 255; map++, lm += size * 3)
	{
		for (j = 0; j < 3; j++)
			impact[j] = b->origin[j] - pdist * surf->plane->normal[j];

		local_s = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
		local_t = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];

		p = lm;
		for (t = 0; t < tmax; t++)
		{
			td = (int)((float)fabs (local_t - t * 16) * invT);	// PATCH: texture-axis scale (P:0x1100992F)
			for (s = 0; s < smax; s++, p += 3)
			{
				sd = (int)((float)fabs (local_s - s * 16) * invS);	// PATCH: texture-axis scale (P:0x11009939)
				if (sd <= td)
					d = td + (sd >> 1);
				else
					d = sd + (td >> 1);

				if ((float)d >= b->radius)
					continue;

				f = (b->radius - (float)d) / b->radius * b->intensity;
				if (f <= 0)
				{
					for (j = 0; j < 3; j++)
						p[j] = (byte)(p[j] + (int)((float)p[j] * b->color[j] * f));
				}
				else
				{
					for (j = 0; j < 3; j++)
					{
						v = f * b->color[j] * 255.0f + (float)p[j];
						p[j] = (v >= 255.0f) ? 255 : (byte)(int)v;
					}
				}
			}
		}
	}
}

static void R_MarkBurn (kp_burn_t *b, mnode_t *node, model_t *model)
{
	cplane_t	*plane;
	msurface_t	*surf;
	float		dist;
	int			i, back;

	while (node->contents == -1)
	{
		plane = node->plane;
		dist = DotProduct (b->origin, plane->normal) - plane->dist;

		if (dist > b->radius)
		{
			node = node->children[0];
			continue;
		}
		if (dist < -b->radius)
		{
			node = node->children[1];
			continue;
		}

		surf = model->surfaces + node->firstsurface;
		for (i = 0; i < node->numsurfaces; i++, surf++)
		{
			back = (surf->flags & SURF_PLANEBACK) != 0;
			if ((dist >= 0) == back)
				continue;					// facing away from the burn
			if ((surf->flags | surf->texinfo->flags) & 1)	// SURF_LIGHT emitters untouched
				continue;
			// retail quirk: meeting a sky/warp face abandons this branch
			// PATCH (0x10006703): translucent faces no longer do (they can be
			// charred when they have a lightmap)
			if (surf->texinfo->flags & (SURF_SKY|SURF_WARP))
				return;
			// PATCH (community patch v1.21p12, P:sub_1100994A): "limited
			// charring" -- never darker than 25% of the original lighting, and
			// the lightmap is re-uploaded only when something changed
			if (surf->samples)
			{
				int		n = 3 * ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
				int		k, maps, before = 0, after = 0;
				byte	*orig;

				for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
					;
				n *= maps;
				for (k = 0; k < n; k++)
					before += surf->samples[k];
				R_BurnSurface (b, surf, dist);
				if (model->lightdatasize && surf->samples >= model->lightdata
					&& surf->samples < model->lightdata + model->lightdatasize)
				{
					orig = surf->samples + model->lightdatasize;
					for (k = 0; k < n; k++)
						if (surf->samples[k] < (orig[k] >> 2))
							surf->samples[k] = orig[k] >> 2;
				}
				for (k = 0; k < n; k++)
					after += surf->samples[k];
				if (after != before)
					surf->flags |= SURF_LIGHTMAP_DIRTY;
			}
		}

		R_MarkBurn (b, node->children[0], model);
		node = node->children[1];
	}
}

void R_ApplyBurns (void)
{
	int		i;

	if (!r_worldmodel || (r_newrefdef.rdflags & (RDF_NOWORLDMODEL|RDF_NOWORLDMODELALPHA)) || !r_newrefdef.burns)
		return;
	for (i = 0; i < r_newrefdef.num_burns; i++)
		R_MarkBurn (&r_newrefdef.burns[i], r_worldmodel->nodes, r_worldmodel);
}

/*
=============
R_LoadPaintFile

maps/<name>.pnt: 18-byte records written by the game DLL's LightPaint tool
(vec3 origin, short size, byte r, g, b, byte intensity+127). Retail reads the
radius from the size's LOW BYTE only; kept.
=============
*/
void R_LoadPaintFile (model_t *mod)
{
	char		name[MAX_QPATH];
	char		*ext;
	byte		*buf, *rec;
	int			len, ofs;
	kp_burn_t	b;

	Q_strncpyz (name, mod->name, sizeof(name) - 4);
	ext = strstr (name, ".bsp");
	if (!ext)
		return;
	Q_strlcpy (ext, ".pnt", sizeof(name) - (ext - name));

	len = ri.FS_LoadFile (name, (void **)&buf);
	if (!buf)
		return;

	for (ofs = 0; ofs + 18 <= len; ofs += 18)
	{
		rec = buf + ofs;
		memset (&b, 0, sizeof(b));
		memcpy (b.origin, rec, 12);
		b.radius = (float)rec[12];
		b.color[0] = rec[14] * (1.0f / 255.0f);
		b.color[1] = rec[15] * (1.0f / 255.0f);
		b.color[2] = rec[16] * (1.0f / 255.0f);
		b.intensity = ((float)rec[17] - 127.0f) * (1.0f / 127.0f);
		R_MarkBurn (&b, mod->nodes, mod);
	}
	ri.Con_Printf (PRINT_DEVELOPER, "R_LoadPaintFile: %s, %i marks\n", name, len / 18);
	ri.FS_FreeFile (buf);
}


/*
=============================================================================

LIGHT SAMPLING

=============================================================================
*/

vec3_t			pointcolor;
cplane_t		*lightplane;		// used as shadow plane
vec3_t			lightspot;

int RecursiveLightPoint (mnode_t *node, vec3_t start, vec3_t end)
{
	float		front, back, frac;
	int			side;
	cplane_t	*plane;
	vec3_t		mid;
	msurface_t	*surf;
	int			s, t, ds, dt;
	int			i;
	mtexinfo_t	*tex;
	byte		*lightmap;
	int			maps;
	int			r;

	if (node->contents != -1)
		return -1;		// didn't hit anything
	
// calculate mid point

// FIXME: optimize for axial
	plane = node->plane;
	front = DotProduct (start, plane->normal) - plane->dist;
	back = DotProduct (end, plane->normal) - plane->dist;
	side = front < 0;
	
	if ( (back < 0) == side)
		return RecursiveLightPoint (node->children[side], start, end);
	
	frac = front / (front-back);
	mid[0] = start[0] + (end[0] - start[0])*frac;
	mid[1] = start[1] + (end[1] - start[1])*frac;
	mid[2] = start[2] + (end[2] - start[2])*frac;
	
// go down front side	
	r = RecursiveLightPoint (node->children[side], start, mid);
	if (r >= 0)
		return r;		// hit something
		
	if ( (back < 0) == side )
		return -1;		// didn't hit anuthing
		
// check for impact on this node
	VectorCopy (mid, lightspot);
	lightplane = plane;

	surf = r_worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		if (surf->flags&(SURF_DRAWTURB|SURF_DRAWSKY)) 
			continue;	// no lightmaps

		tex = surf->texinfo;
		
		s = DotProduct (mid, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct (mid, tex->vecs[1]) + tex->vecs[1][3];;

		if (s < surf->texturemins[0] ||
		t < surf->texturemins[1])
			continue;
		
		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];
		
		if ( ds > surf->extents[0] || dt > surf->extents[1] )
			continue;

		if (!surf->samples)
			return 0;

		ds >>= 4;
		dt >>= 4;

		lightmap = surf->samples;
		// PATCH (community patch v1.21p12, P:sub_11009AC3): "charring no longer
		// affects the lighting of players/NPCs or items except for props" --
		// sample the pristine copy unless the model is a prop
		if (r_worldmodel->lightdatasize
			&& (!currentmodel || strncmp (currentmodel->name, "models/props/", 13)))
			lightmap += r_worldmodel->lightdatasize;
		VectorCopy (vec3_origin, pointcolor);
		if (lightmap)
		{
			vec3_t scale;

			lightmap += 3*(dt * ((surf->extents[0]>>4)+1) + ds);

			for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
					maps++)
			{
				for (i=0 ; i<3 ; i++)
					scale[i] = gl_modulate->value*r_newrefdef.lightstyles[surf->styles[maps]].rgb[i];

				pointcolor[0] += lightmap[0] * scale[0] * (1.0/255);
				pointcolor[1] += lightmap[1] * scale[1] * (1.0/255);
				pointcolor[2] += lightmap[2] * scale[2] * (1.0/255);
				lightmap += 3*((surf->extents[0]>>4)+1) *
						((surf->extents[1]>>4)+1);
			}
		}
		
		return 1;
	}

// go down back side
	return RecursiveLightPoint (node->children[!side], mid, end);
}

/*
===============
R_LightPoint
===============
*/
void R_LightPoint (vec3_t p, vec3_t color)
{
	vec3_t		end;
	float		r;
	int			lnum;
	dlight_t	*dl;
	float		light;
	vec3_t		dist;
	float		add;
	
	// KP-PORT: HUD/menu refdefs (portraits, pickup models) carry no
	// lightstyles; a lightmap sample there would read through NULL
	if (!r_worldmodel->lightdata || !r_newrefdef.lightstyles)
	{
		color[0] = color[1] = color[2] = 1.0;
		return;
	}
	
	end[0] = p[0];
	end[1] = p[1];
	end[2] = p[2] - 2048;
	
	r = RecursiveLightPoint (r_worldmodel->nodes, p, end);
	
	if (r == -1)
	{
		VectorCopy (vec3_origin, color);
	}
	else
	{
		VectorCopy (pointcolor, color);
	}

	//
	// add dynamic lights
	//
	light = 0;
	dl = r_newrefdef.dlights;
	for (lnum=0 ; lnum<r_newrefdef.num_dlights ; lnum++, dl++)
	{
		VectorSubtract (currententity->origin,
						dl->origin,
						dist);
		add = dl->intensity - VectorLength(dist);
		add *= (1.0/256);
		if (add > 0)
		{
			VectorMA (color, add, dl->color, color);
		}
	}

	VectorScale (color, gl_modulate->value, color);
}


//===================================================================

static float s_blocklights[34*34*3];
/*
===============
R_AddDynamicLights

KP-PORT (dlights look sharp at the
edges, like aliased circles): retail Kingpin replaced Quake 2's falloff
(ref_gl.dll 0x100058A0, ported from the raw disassembly). Stock Q2 skips
everything within DLIGHT_CUTOFF (64) of the radius and adds a LINEAR
(rad - dist) * color inside it -- so the light jumps from 0 to 64*color at its
rim, which is exactly the hard-edged disc that became obvious once muzzle
lights went back to retail's 500-unit radius. Retail instead:
  * uses the whole radius (no cutoff), frad = intensity - |plane distance|;
  * per texel, f = ((frad - dist) / frad)^2 -- a quadratic falloff that
    reaches zero exactly at the rim, so the edge fades out smoothly;
  * adds f * color * 255 to each channel and clamps that channel to 255;
  * "dark" lights (any colour component negative) instead scale the texel
    down: bl -= (int)(-(color * bl * f)) & 0xFF.
Dlights with a non-zero field at +28 take a different marking path in
retail (sub_100052A0); V_AddLight always writes 0 there, and this port's
dlight_t has no such field, so that path is not needed.
===============
*/
void R_AddDynamicLights (msurface_t *surf)
{
	int			lnum;
	int			sd, td;
	float		fdist, frad, f;
	vec3_t		impact, local;
	int			s, t;
	int			i;
	int			smax, tmax;
	mtexinfo_t	*tex;
	dlight_t	*dl;
	float		*pfBL;
	float		fsacc, ftacc, v;
	qboolean	dark;
	vec3_t		dorg;
	float		invS, invT;

	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;
	tex = surf->texinfo;

	// KP-PORT: retail adds no dlights to SURF_SPECULAR
	// (0x400) surfaces while gl_specular is on
	if ( gl_specular->value && ( tex->flags & SURF_SPECULAR ) )
		return;

	for (lnum=0 ; lnum<r_newrefdef.num_dlights ; lnum++)
	{
		if ( !(surf->dlightbits & (1<<lnum) ) )
			continue;		// not lit by this light

		dl = &r_newrefdef.dlights[lnum];
		// PATCH (community patch v1.21p12, P:sub_11009781/sub_110097C5): the
		// light position relative to the entity (bmodels), and texel
		// distances scaled by the texture-axis length -- fix for "the surface
		// area covered by dynamic lights and charring is inconsistent across
		// different texture sizes"
		VectorCopy (dl->origin, dorg);
		if (currententity && currententity->model && currententity->model != r_worldmodel)
			VectorSubtract (dorg, currententity->origin, dorg);
		invS = 1.0f / (float)sqrt (DotProduct (tex->vecs[0], tex->vecs[0]));
		invT = 1.0f / (float)sqrt (DotProduct (tex->vecs[1], tex->vecs[1]));
		fdist = DotProduct (dorg, surf->plane->normal) -
				surf->plane->dist;
		frad = dl->intensity - (float)fabs(fdist);
		if (frad < 0)
			continue;

		dark = (dl->color[0] < 0 || dl->color[1] < 0 || dl->color[2] < 0);

		for (i=0 ; i<3 ; i++)
			impact[i] = dorg[i] - surf->plane->normal[i]*fdist;

		local[0] = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
		local[1] = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];

		pfBL = s_blocklights;
		for (t = 0, ftacc = 0 ; t<tmax ; t++, ftacc += 16)
		{
			{
				float	x = (float)fabs (local[1] - ftacc);

				if (x >= 16 || invT < 1)
					x *= invT;
				td = Q_ftol (x);	// PATCH: P:0x1100988B
			}

			for ( s=0, fsacc = 0 ; s<smax ; s++, fsacc += 16, pfBL += 3)
			{
				{
					float	x = (float)fabs (local[0] - fsacc);

					if (x >= 16 || invS < 1)
						x *= invS;
					sd = Q_ftol (x);	// PATCH: P:0x11009895
				}

				if (sd > td)
					fdist = (float)(sd + (td>>1));
				else
					fdist = (float)(td + (sd>>1));

				if ( fdist >= frad )
					continue;

				f = (frad - fdist) / frad;
				f = f * f;

				if (dark)
				{
					for (i = 0; i < 3; i++)
						pfBL[i] -= (float)((int)(-(dl->color[i] * pfBL[i] * f)) & 0xFF);	// KP-PORT: retail __ftol (truncates)
				}
				else
				{
					for (i = 0; i < 3; i++)
					{
						v = f * dl->color[i] * 255.0f + pfBL[i];
						pfBL[i] = (v >= 255.0f) ? 255.0f : (float)((int)v & 0xFF);	// KP-PORT: retail __ftol (truncates)
					}
				}
			}
		}
	}
}


/*
** R_SetCacheState
*/
void R_SetCacheState( msurface_t *surf )
{
	int maps;

	for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
		 maps++)
	{
		surf->cached_light[maps] = r_newrefdef.lightstyles[surf->styles[maps]].white;
	}
}

/*
===============
R_BuildLightMap

Combine and scale multiple lightmaps into the floating format in blocklights
===============
*/
void R_BuildLightMap (msurface_t *surf, byte *dest, int stride)
{
	int			smax, tmax;
	int			r, g, b, a, max;
	int			i, j, size;
	byte		*lightmap;
	float		scale[4];
	int			nummaps;
	float		*bl;
	lightstyle_t	*style;
	int monolightmap;

	// PATCH (community patch v1.21p12, mask 0x3c -> 0x0c): see-through
	// surfaces have lightmaps now
	if ( surf->texinfo->flags & (SURF_SKY|SURF_WARP) )
		ri.Sys_Error (ERR_DROP, "R_BuildLightMap called for non-lit surface");

	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;
	size = smax*tmax;
	if (size > (sizeof(s_blocklights)>>4) )
		ri.Sys_Error (ERR_DROP, "Bad s_blocklights size");

// set to full bright if no light data
	if (!surf->samples)
	{
		int maps;

		for (i=0 ; i<size*3 ; i++)
			s_blocklights[i] = 255;
		for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
			 maps++)
		{
			style = &r_newrefdef.lightstyles[surf->styles[maps]];
		}
		goto store;
	}

	// count the # of maps
	for ( nummaps = 0 ; nummaps < MAXLIGHTMAPS && surf->styles[nummaps] != 255 ;
		 nummaps++)
		;

	lightmap = surf->samples;

	// add all the lightmaps
	if ( nummaps == 1 )
	{
		int maps;

		for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
			 maps++)
		{
			bl = s_blocklights;

			for (i=0 ; i<3 ; i++)
				scale[i] = gl_modulate->value*r_newrefdef.lightstyles[surf->styles[maps]].rgb[i];

			if ( scale[0] == 1.0F &&
				 scale[1] == 1.0F &&
				 scale[2] == 1.0F )
			{
				for (i=0 ; i<size ; i++, bl+=3)
				{
					bl[0] = lightmap[i*3+0];
					bl[1] = lightmap[i*3+1];
					bl[2] = lightmap[i*3+2];
				}
			}
			else
			{
				for (i=0 ; i<size ; i++, bl+=3)
				{
					bl[0] = lightmap[i*3+0] * scale[0];
					bl[1] = lightmap[i*3+1] * scale[1];
					bl[2] = lightmap[i*3+2] * scale[2];
				}
			}
			lightmap += size*3;		// skip to next lightmap
		}
	}
	else
	{
		int maps;

		memset( s_blocklights, 0, sizeof( s_blocklights[0] ) * size * 3 );

		for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
			 maps++)
		{
			bl = s_blocklights;

			for (i=0 ; i<3 ; i++)
				scale[i] = gl_modulate->value*r_newrefdef.lightstyles[surf->styles[maps]].rgb[i];

			if ( scale[0] == 1.0F &&
				 scale[1] == 1.0F &&
				 scale[2] == 1.0F )
			{
				for (i=0 ; i<size ; i++, bl+=3 )
				{
					bl[0] += lightmap[i*3+0];
					bl[1] += lightmap[i*3+1];
					bl[2] += lightmap[i*3+2];
				}
			}
			else
			{
				for (i=0 ; i<size ; i++, bl+=3)
				{
					bl[0] += lightmap[i*3+0] * scale[0];
					bl[1] += lightmap[i*3+1] * scale[1];
					bl[2] += lightmap[i*3+2] * scale[2];
				}
			}
			lightmap += size*3;		// skip to next lightmap
		}
	}

// add all the dynamic lights
	if (surf->dlightframe == r_framecount)
		R_AddDynamicLights (surf);

// put into texture format
store:
	stride -= (smax<<2);
	bl = s_blocklights;

	monolightmap = gl_monolightmap->string[0];

	if ( monolightmap == '0' )
	{
		for (i=0 ; i<tmax ; i++, dest += stride)
		{
			for (j=0 ; j<smax ; j++)
			{
				
				r = Q_ftol( bl[0] );
				g = Q_ftol( bl[1] );
				b = Q_ftol( bl[2] );

				// catch negative lights
				if (r < 0)
					r = 0;
				if (g < 0)
					g = 0;
				if (b < 0)
					b = 0;

				/*
				** determine the brightest of the three color components
				*/
				if (r > g)
					max = r;
				else
					max = g;
				if (b > max)
					max = b;

				/*
				** alpha is ONLY used for the mono lightmap case.  For this reason
				** we set it to the brightest of the color components so that 
				** things don't get too dim.
				*/
				a = max;

				/*
				** rescale all the color components if the intensity of the greatest
				** channel exceeds 1.0
				*/
				if (max > 255)
				{
					float t = 255.0F / max;

					r = r*t;
					g = g*t;
					b = b*t;
					a = a*t;
				}

				dest[0] = r;
				dest[1] = g;
				dest[2] = b;
				dest[3] = a;

				bl += 3;
				dest += 4;
			}
		}
	}
	else
	{
		for (i=0 ; i<tmax ; i++, dest += stride)
		{
			for (j=0 ; j<smax ; j++)
			{
				
				r = Q_ftol( bl[0] );
				g = Q_ftol( bl[1] );
				b = Q_ftol( bl[2] );

				// catch negative lights
				if (r < 0)
					r = 0;
				if (g < 0)
					g = 0;
				if (b < 0)
					b = 0;

				/*
				** determine the brightest of the three color components
				*/
				if (r > g)
					max = r;
				else
					max = g;
				if (b > max)
					max = b;

				/*
				** alpha is ONLY used for the mono lightmap case.  For this reason
				** we set it to the brightest of the color components so that 
				** things don't get too dim.
				*/
				a = max;

				/*
				** rescale all the color components if the intensity of the greatest
				** channel exceeds 1.0
				*/
				if (max > 255)
				{
					float t = 255.0F / max;

					r = r*t;
					g = g*t;
					b = b*t;
					a = a*t;
				}

				/*
				** So if we are doing alpha lightmaps we need to set the R, G, and B
				** components to 0 and we need to set alpha to 1-alpha.
				*/
				switch ( monolightmap )
				{
				case 'L':
				case 'I':
					r = a;
					g = b = 0;
					break;
				case 'C':
					// try faking colored lighting
					a = 255 - ((r+g+b)/3);
					r *= a/255.0;
					g *= a/255.0;
					b *= a/255.0;
					break;
				case 'A':
				default:
					r = g = b = 0;
					a = 255 - a;
					break;
				}

				dest[0] = r;
				dest[1] = g;
				dest[2] = b;
				dest[3] = a;

				bl += 3;
				dest += 4;
			}
		}
	}
}

