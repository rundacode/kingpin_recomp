/*
kp_fog.c -- Kingpin fog + surface-sprite registration (ref_gl side).

Ported from retail ref_gl.dll:
- RegisterSprites @ 0x10015DC0 (sprite texture table + fog globals)
- fog frame setup          @ 0x1000D110 (GL_EXP fog, clear-to-fog)
*/

#include "gl_local.h"

// fog state (set by R_RegisterSprites from CS_DENSITY/CS_FOGVAL)
float	kp_fog_color[3] = { 0.5f, 0.5f, 0.5f };
float	kp_fog_density = 0;
float	kp_fog_color2[3] = { 0.5f, 0.5f, 0.5f };
float	kp_fog_density2 = 0;

// KP-PORT: fog_brush fade (R_FogBrush). The map fog is kept in
// kp_fog_map_*; kp_fog_color/kp_fog_density are what KP_SetupFog draws.
static float	kp_fog_map_color[3] = { 0.5f, 0.5f, 0.5f };
static float	kp_fog_map_density;
static float	kp_fogfade_from[4], kp_fogfade_to[4];	// r, g, b, density
static float	kp_fogfade_start = -1;					// r_newrefdef.time, -1 = none
#define KP_FOGFADE_TIME	1.0f

cvar_t	*gl_fog;

// fog entry points aren't in Q2's qgl binding set
static void (APIENTRY *kp_glFogf) (GLenum pname, GLfloat param);
static void (APIENTRY *kp_glFogfv) (GLenum pname, const GLfloat *params);
static void (APIENTRY *kp_glFogi) (GLenum pname, GLint param);

static float	kp_fog_cur[4];		// the fog colour KP_SetupFog last set
cvar_t			*gl_fogadditive;	// KP-PORT: see KP_FogAdditive

void KPFog_BindGL (void)
{
	// KP-PORT: retail R_SetupFog 0x1000D110 calls glFog* through the QGL
	// table. wglGetProcAddress is not required to return OpenGL 1.1 core
	// functions (many ICDs return NULL), which silently turned fog off.
	// Use the opengl32 exports QGL_Init already bound; keep the wgl lookup
	// only as a fallback.
	kp_glFogf = qglFogf;
	kp_glFogfv = qglFogfv;
	kp_glFogi = qglFogi;
	if (!kp_glFogf)
		kp_glFogf = (void *) qwglGetProcAddress ("glFogf");
	if (!kp_glFogfv)
		kp_glFogfv = (void *) qwglGetProcAddress ("glFogfv");
	if (!kp_glFogi)
		kp_glFogi = (void *) qwglGetProcAddress ("glFogi");
	gl_fog = ri.Cvar_Get ("gl_fog", "1", CVAR_ARCHIVE);
	gl_fogadditive = ri.Cvar_Get ("gl_fogadditive", "1", CVAR_ARCHIVE);
}

/*
================
KP_FogAdditive

KP-PORT, not in retail: additive passes (render sprites with a GL_ONE blend,
window reflections) are drawn with a black fog colour. With the fog colour
the transparent (black) texels of an additive quad pick up the fog colour
and the whole quad shows -- e.g. the flamethrower's 8-quad fan as a "star"
inside a green fog_brush. Retail draws them with the normal fog colour (its
maps' fog is faint, and it has no fog_brush); gl_fogadditive 0 does that.
================
*/
void KP_FogAdditive (qboolean additive)
{
	static const float	black[4] = { 0, 0, 0, 1 };

	if (!gl_fogadditive || !gl_fogadditive->value || !kp_glFogfv || !qglIsEnabled (GL_FOG))
		return;
	kp_glFogfv (GL_FOG_COLOR, additive ? black : kp_fog_cur);
}

/*
================
KP_SetupFog

Called in R_RenderView after R_MarkLeaves (retail R_SetupFog 0x1000D110):
enables GL_EXP fog and sets the clear colour to the fog colour.
================
*/
void KP_SetupFog (void)
{
	float	color[4];
	float	density;

	if (!gl_fog || gl_fog->value == 0.0f
		|| !kp_glFogf || !kp_glFogfv || !kp_glFogi)
	{
		qglDisable (GL_FOG);
		return;
	}

	// KP-PORT: fog_brush fade
	if (kp_fogfade_start >= 0)
	{
		float	t = (r_newrefdef.time - kp_fogfade_start) / KP_FOGFADE_TIME;
		int		i;

		if (t < 0 || t >= 1)	// done (or the clock restarted: new map)
		{
			t = 1;
			kp_fogfade_start = -1;
		}
		for (i = 0; i < 3; i++)
			kp_fog_color[i] = kp_fogfade_from[i] + (kp_fogfade_to[i] - kp_fogfade_from[i]) * t;
		kp_fog_density = kp_fogfade_from[3] + (kp_fogfade_to[3] - kp_fogfade_from[3]) * t;
	}

	density = kp_fog_density;
	color[0] = kp_fog_color[0];
	color[1] = kp_fog_color[1];
	color[2] = kp_fog_color[2];
	color[3] = 1.0f;

	// KP-PORT: retail 0x1000D110 enables fog and sets the clear colour
	// whenever gl_fog is on, also for a map without fog (density 0)
	qglEnable (GL_FOG);
	kp_glFogi (GL_FOG_MODE, GL_EXP);
	kp_glFogfv (GL_FOG_COLOR, color);
	kp_fog_cur[0] = color[0];
	kp_fog_cur[1] = color[1];
	kp_fog_cur[2] = color[2];
	kp_fog_cur[3] = color[3];
	kp_glFogf (GL_FOG_DENSITY, density);
	kp_glFogf (GL_FOG_START, 1.0f);
	kp_glFogf (GL_FOG_END, 5.0f);
	qglHint (GL_FOG_HINT, GL_DONT_CARE);
	qglClearColor (color[0], color[1], color[2], 1.0f);
}

/*
================
R_FogBrush

KP-PORT: retail refexport dword 32 (see ref.h FogBrush), which retail
ref_gl never filled. Sent by kpgame's fog_brush while the player is inside
it: pos = fog colour * 255, pos2[0] = density * 100000, pos2[1] = 1 inside,
0 when leaving (back to the map fog). Fades from the current fog to the new
one over a second.
================
*/
void R_FogBrush (vec3_t pos, vec3_t pos2)
{
	int		i;

	for (i = 0; i < 3; i++)
		kp_fogfade_from[i] = kp_fog_color[i];
	kp_fogfade_from[3] = kp_fog_density;

	if (pos2[1] > 0.5f)
	{
		for (i = 0; i < 3; i++)
			kp_fogfade_to[i] = pos[i] * (1.0f / 255.0f);
		kp_fogfade_to[3] = pos2[0] * 0.00001f;
	}
	else
	{
		for (i = 0; i < 3; i++)
			kp_fogfade_to[i] = kp_fog_map_color[i];
		kp_fogfade_to[3] = kp_fog_map_density;
	}

	// fading into fog from none: start from the target colour
	if (kp_fogfade_from[3] <= 0)
	{
		for (i = 0; i < 3; i++)
			kp_fogfade_from[i] = kp_fogfade_to[i];
	}
	// fading out to none: keep the colour
	if (kp_fogfade_to[3] <= 0)
	{
		for (i = 0; i < 3; i++)
			kp_fogfade_to[i] = kp_fogfade_from[i];
	}

	if (kp_fogfade_from[0] == kp_fogfade_to[0] && kp_fogfade_from[1] == kp_fogfade_to[1]
		&& kp_fogfade_from[2] == kp_fogfade_to[2] && kp_fogfade_from[3] == kp_fogfade_to[3])
		return;		// already there (the once-a-second resend)

	kp_fogfade_start = r_newrefdef.time;
}

// sprite texture table state
image_t	*kp_sprites[256];
image_t	*tex_reflmap;
image_t	*tex_specular;
image_t	*sprite_firescreen;

extern image_t	*r_notexture;

/*
================
R_RegisterSprites

Retail ref_gl @ 0x10015DC0.  Receives fog values (from the engine's
CS_DENSITY/CS_FOGVAL configstrings) and loads the surface-sprite
texture table.
================
*/
void R_RegisterSprites (float density, vec3_t fogcolor, float density2, vec3_t fogcolor2)
{
	int		i;
	char	name[64];

	kp_fog_density2 = density2;
	VectorCopy (fogcolor2, kp_fog_color2);
	// KP-PORT: retail uses the second fog set on Voodoo /
	// Voodoo2 renderers (gl_config.renderer & 3)
	if (gl_config.renderer & 3)
	{
		kp_fog_density = density2;
		VectorCopy (fogcolor2, kp_fog_color);
	}
	else
	{
		kp_fog_density = density;
		VectorCopy (fogcolor, kp_fog_color);
	}
	// KP-PORT: a new map drops any fog_brush fog
	VectorCopy (kp_fog_color, kp_fog_map_color);
	kp_fog_map_density = kp_fog_density;
	kp_fogfade_start = -1;

	// KP-PORT (RefAPI sprite/decal spawner wiring): retail's
	// real RegisterSprites (decomp/ref_gl/10015DC0_RegisterSprites.c) frees every
	// existing dword_1006BD00[i] persistent sprite/decal list, per type, before
	// rebuilding the sprites[] texture table below -- ported here for the same reason
	// (stale nodes must not survive a registration change that can move/free the
	// kp_sprites[] images they reference by type index). See gl_rmain.c's
	// R_FreeAllRenderSprites/R_SpawnSprite/GL_DrawRenderSprites for the full system.
	R_FreeAllRenderSprites ();

	tex_reflmap = GL_FindImage ("textures/reflmap.tga", it_skin);	// retail type 0
	tex_specular = GL_FindImage ("textures/specular.tga", it_skin);
	sprite_firescreen = GL_FindImage ("sprites/firescreen.tga", it_sky);	// retail type 4: no mipmaps, no intensity

	for (i = 0; i < 256; i++)
	{
		char	*file = NULL;

		switch (i)
		{
		case 0:		file = "sprites/blood1.tga"; break;
		case 1:		file = "sprites/bullet1.tga"; break;
		case 2:
		case 25:	file = "sprites/ripple.tga"; break;
		case 5:		file = "sprites/bld_pl.tga"; break;
		case 6:		file = "sprites/bld_spt.tga"; break;
		case 7:		file = "sprites/bld_dr.tga"; break;
		case 8:		file = "sprites/smoke_sm.tga"; break;
		case 9:
		case 16:	file = "sprites/fire.tga"; break;
		case 10:	file = "sprites/corona.tga"; break;
		case 17:	file = "sprites/corona_a.tga"; break;
		case 18:	file = "sprites/corona_r.tga"; break;
		case 19:	file = "sprites/corona_g.tga"; break;
		case 20:	file = "sprites/corona_b.tga"; break;
		case 21:	file = "sprites/rain.tga"; break;
		case 22:	file = "sprites/smoke_sm_r.tga"; break;
		case 23:	file = "sprites/sniper1c.tga"; break;
		case 24:	file = "sprites/sniper2.tga"; break;
		case 71:	file = "sprites/blood/blood1.tga"; break;
		case 72:	file = "sprites/blood/blood1b.tga"; break;
		case 73:	file = "sprites/blood/blood1c.tga"; break;
		case 74:	file = "sprites/blood/blood1d.tga"; break;
		case 75:	file = "sprites/blood/blood1e.tga"; break;
		case 76:	file = "sprites/blood/blood1f.tga"; break;
		case 77:	file = "sprites/blood/blood1g.tga"; break;
		case 78:	file = "sprites/blood/blood1h.tga"; break;
		case 79:	file = "sprites/blood/blood1i.tga"; break;
		case 80:
		case 103:	file = "sprites/muzz3.tga"; break;
		case 100:	file = "sprites/muzzhmg.tga"; break;
		case 101:	file = "sprites/muzz1.tga"; break;
		case 102:	file = "sprites/muzz2.tga"; break;
		case 104:	file = "sprites/muzz4.tga"; break;
		case 106:	file = "sprites/muzz1a.tga"; break;
		case 107:	file = "sprites/muzz2a.tga"; break;
		case 108:	file = "sprites/muzz2b.tga"; break;
		case 110:	file = "sprites/explode/explode1.tga"; break;
		case 111:	file = "sprites/explode/explode2.tga"; break;
		case 116:	file = "sprites/smoke/smokeanim1.tga"; break;
		case 120:	file = "sprites/fthrow1.tga"; break;
		case 122:	file = "sprites/fthrow_blue4.tga"; break;
		case 124:	file = "sprites/splash1.tga"; break;
		case 125:	file = "sprites/splash2.tga"; break;
		case 126:	file = "sprites/splash3.tga"; break;
		case 127:	file = "sprites/splash4.tga"; break;
		case 128:	file = "sprites/firewall.tga"; break;
		default:	break;
		}

		// KP-PORT: retail loads the explosion / smoke
		// animation atlases (110, 111, 116) as type 4 (no mipmaps, so the
		// frames don't bleed into each other) and points every slot without a
		// file at r_notexture
		if (file)
		{
			Com_sprintf (name, sizeof(name), "%s", file);
			kp_sprites[i] = GL_FindImage (name,
				(i == 110 || i == 111 || i == 116) ? it_sky : it_sprite);
		}
		else
			kp_sprites[i] = NULL;
		if (!kp_sprites[i])
			kp_sprites[i] = r_notexture;
	}
}

/*
================
R_RegisterPainSkins — retail @ 0x1000CBD0.

Appends one actor skin to the model's actor_skins[] table.  "part" is the
3-character skin code from the CS_MODELSKINS configstring; the client also
passes "NNNp1" / "NNNp2" for the pain variants.  The skin path is derived
from the model name with Kingpin's actor-type remaps (punks use thug skins,
whores use bitch skins, shorty legs use thug legs, etc).

r_painskins 0: ignore pain variants (register the base skin instead)
r_painskins 1: use the p2 variant for p1
================
*/
void R_RegisterPainSkins (struct model_s *mod, char *part)
{
	char	Str[64];
	char	basename[64];
	char	code[64];
	char	*p;
	int		i, slot;

	if (!mod)
		return;

	// retail edits the caller's string in place (p1 -> p2, pN stripped); the
	// only caller (cl_parse.c) rebuilds it before every call, so a copy is
	// equivalent
	Q_strlcpy (code, part, sizeof(code));

	if (r_painskins->value == 0.0)
	{
		// strip pain suffixes, always use the base skin
		i = strlen (code);
		if (i >= 2 && (!strcmp (code + i - 2, "p1") || !strcmp (code + i - 2, "p2")))
			code[i - 2] = 0;
	}
	else if (r_painskins->value < 2.0)
	{
		i = strlen (code);
		if (i >= 2 && !strcmp (code + i - 2, "p1"))
			code[i - 1] = '2';
	}

	// strip the ".mdx" extension
	Q_strlcpy (Str, mod->name, sizeof(Str));
	i = strlen (Str);
	if (i > 4)
		Str[i - 4] = 0;

	// basename after the last '/'
	p = strrchr (Str, '/');
	Q_strlcpy (basename, p ? p + 1 : Str, sizeof(basename));

	// actor-type remaps
	if ((p = strstr (Str, "/punk/")) != NULL
		|| (p = strstr (Str, "/thug_sit/")) != NULL
		|| (p = strstr (Str, "/bum_sit/")) != NULL)
	{
		*p = 0;
		Q_strlcat (Str, "/thug/", sizeof(Str));
		Q_strlcat (Str, basename, sizeof(Str));
	}
	else if ((p = strstr (Str, "/bitch_sit/")) != NULL
		|| (p = strstr (Str, "/whore/")) != NULL)
	{
		*p = 0;
		Q_strlcat (Str, "/bitch/", sizeof(Str));
		Q_strlcat (Str, basename, sizeof(Str));
	}
	else if ((p = strstr (Str, "/shorty/")) != NULL && strstr (Str, "/legs"))
	{
		*p = 0;
		Q_strlcat (Str, "/thug/", sizeof(Str));
		Q_strlcat (Str, basename, sizeof(Str));
	}
	else if ((p = strstr (Str, "/shorty/")) != NULL)
	{
		*p = 0;
		Q_strlcat (Str, "/runt/", sizeof(Str));
		Q_strlcat (Str, basename, sizeof(Str));
	}
	else if ((p = strstr (Str, "/runt/")) != NULL && strstr (Str, "/legs"))
	{
		*p = 0;
		Q_strlcat (Str, "/thug/", sizeof(Str));
		Q_strlcat (Str, basename, sizeof(Str));
	}

	// alternate heads (bald/ski/weld/pony) share the base head skins
	if ((p = strstr (Str, "/bald_")) != NULL
		|| (p = strstr (Str, "/ski_")) != NULL
		|| (p = strstr (Str, "/weld_")) != NULL
		|| (p = strstr (Str, "/pony_")) != NULL)
	{
		*p = 0;
		Q_strlcat (Str, "/head", sizeof(Str));
	}

	Q_strlcat (Str, "_", sizeof(Str));
	Q_strlcat (Str, code, sizeof(Str));
	Q_strlcat (Str, ".tga", sizeof(Str));

	// KP-PORT: retail 0x1000CBD0 stores the image in the FIRST EMPTY slot of
	// the model's 64-entry skin table (model+240), so a skin that failed to
	// load leaves its slot to the next call and later indices shift; the
	// port appended at num_actor_skins even after a failed load.
	for (slot = 0; slot < 64 && mod->actor_skins[slot]; slot++)
		;
	if (slot >= 64)
		return;

	mod->actor_skins[slot] = GL_FindImage (Str, it_mdxskin);	// retail type 6
	// PATCH (community patch v1.21p12, P:sub_11007030): fix for "cast set to a
	// custom skin may not have the correct skin with pain skins on" -- when a
	// "..._NNNp1.tga"/"p2" pain skin does not exist, fall back to the base
	// "..._NNN.tga" skin instead of leaving the slot empty.
	if (!mod->actor_skins[slot])
	{
		i = strlen (Str);
		if (i > 6 && Str[i-6] == 'p' && (Str[i-5] == '1' || Str[i-5] == '2'))
		{
			Q_strlcpy (Str + i - 6, ".tga", sizeof(Str) - (i - 6));
			mod->actor_skins[slot] = GL_FindImage (Str, it_mdxskin);
		}
	}
	if (mod->actor_skins[slot] && slot >= mod->num_actor_skins)
		mod->num_actor_skins = slot + 1;
}
