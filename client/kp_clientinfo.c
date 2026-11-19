/*
kp_clientinfo.c -- Kingpin player clientinfo loader.

Ported from retail kingpin.exe:
- CL_LoadClientinfo   @ 0x4115B0
- CL_LoadModelExtras  @ 0x410BA0
- CL_Concat           @ 0x411280
- skin path resolver  @ 0x410F10 (skinfolder.txt)

Kingpin player config format: "name\modeldir/head legs body"
where the last three are skin numbers, e.g. "unnamed\male_thug/018 016 010".
*/

#include "client.h"

kp_clientinfo_t	kp_clientinfos[MAX_CLIENTS];
kp_clientinfo_t	kp_base_clientinfo;

// Kingpin view-weapon model list (declared in client.h), filled by
// CL_PrepRefresh (cl_view.c) as retail 0x41B780 does


/*
================
CL_LoadModelExtras

Loads head/legs/body.mdx plus the extras.txt variant models.
================
*/
static void CL_LoadModelExtras (kp_clientinfo_t *ci, char *modelPath, char *variant)
{
	// KP-PORT: retail CL_LoadModelExtras 0x410BA0. extras.txt lists groups:
	//   1 Hats          <- a digit starts group N (the rest of the word is a label)
	//   +cap            <- '+' adds an entry (up to 8) to the current group
	//   +fedora
	//   2 Mouth
	//   +cigar
	// The variant string (the player's "extras", e.g. "21") picks one entry
	// per group: character i selects entry (c - '1') of group i, '0' none.
	// Each pick registers <modelPath><entry>.mdx into the next extras slot.
	// The file is read character by character as retail's fscanf("%c") loop.
	char	groups[512];		// retail v18: 4 groups x 8 entries x 16 chars
	char	fullname[MAX_OSPATH];
	char	token[64];
	int		i, slot, group = 0, any = 0;

	memset ((void *)ci->part_models, 0, sizeof(ci->part_models) + sizeof(ci->extras));

	ci->part_models[0] = re.RegisterModel (va ("%shead.mdx", modelPath));
	ci->part_models[1] = re.RegisterModel (va ("%slegs.mdx", modelPath));
	ci->part_models[2] = re.RegisterModel (va ("%sbody.mdx", modelPath));

	for (i = 0; i < 4 && variant[i]; i++)
		if (variant[i] > '0')
			any = 1;
	if (!any)
		return;

	// PATCH (community patch v1.21p12, P:sub_1100D42D): read through the
	// filesystem so extras.txt inside a PAK is found too (retail fopen'ed
	// basedir/main/... only)
	memset (groups, 0, sizeof(groups));
	Com_sprintf (fullname, sizeof(fullname), "%sextras.txt", modelPath);
	{
		char	*buf, *p, *end;
		int		len = FS_LoadFile (fullname, (void **)&buf);

		if (len <= 0)
			return;		// retail: no file, no extras

		p = buf;
		end = buf + len;
		while (p < end)
		{
			char	c = *p++;
			int		n = 0;

			if (c >= '1' && c <= '9')
				group = c - '1';
			else if (c != '+')
				continue;

			// fscanf " %s\n": skip blanks, read a word, skip blanks
			while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
				p++;
			while (p < end && !(*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
			{
				if (n < (int)sizeof(token) - 1)
					token[n++] = *p;
				p++;
			}
			token[n] = 0;
			while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
				p++;

			if (c == '+' && group >= 0 && group < 4)
			{
				int		e;

				for (e = 0; e < 8; e++)
					if (!groups[128*group + 16*e])
						break;
				if (e < 8)
					Q_strncpyz (&groups[128*group + 16*e], token, 16);
			}
		}
		FS_FreeFile (buf);
	}

	slot = 0;
	for (i = 0; i < 4 && variant[i]; i++)
	{
		int		index = 128*i + 16*(variant[i] - '1');

		if (variant[i] <= '0')
			continue;
		if (index < 0 || index >= (int)sizeof(groups) || slot >= 8)
			continue;	// retail reads past its table here
		ci->extras[slot++] = re.RegisterModel (va ("%s%s.mdx", modelPath, &groups[index]));
	}
}


/*
================
CL_SkinFolderTokens -- retail sub_410F10 reads up to three tokens. When the
first one holds "body:", "head:" or "legs:" (anywhere in it), each token
holding one of them sets that part's folder to the text after its first five
characters; otherwise the first token is the folder of all three parts.
KP-PORT: a part no token names keeps the model folder (retail leaves it on
the first token's buffer, "body:" text included, which can never load).
================
*/
static void CL_SkinFolderTokens (int n, char dirs[3][64], char **headDir, char **legsDir, char **bodyDir)
{
	int	i;

	if (n < 1 || !dirs[0][0])
		return;
	if (!strstr (dirs[0], "body:") && !strstr (dirs[0], "head:") && !strstr (dirs[0], "legs:"))
	{
		*headDir = *legsDir = *bodyDir = dirs[0];
		return;
	}
	for (i = 0; i < n && i < 3; i++)
	{
		if (strstr (dirs[i], "body:"))
			*bodyDir = dirs[i] + 5;
		else if (strstr (dirs[i], "head:"))
			*headDir = dirs[i] + 5;
		else if (strstr (dirs[i], "legs:"))
			*legsDir = dirs[i] + 5;
	}
}

/*
================
CL_LoadSkinFolder — resolves head/legs/body skin directories
via the model's skinfolder.txt (retail sub_410F10)
================
*/
static void CL_LoadSkinFolder (char *modelPath, char **headDir, char **legsDir, char **bodyDir)
{
	static char	defdir[MAX_QPATH];
	static char	dirs[3][64];
	char		fullname[MAX_OSPATH];
	FILE		*f;

	Com_sprintf (defdir, sizeof(defdir), "%s", modelPath);
	*headDir = defdir;
	*legsDir = defdir;
	*bodyDir = defdir;

	// PATCH (community patch v1.21p12, P:sub_1100D42D): through the filesystem
	// first, so skinfolder.txt in a PAK is found; then retail's cddir fopen
	{
		char	*buf;
		int		len;

		Com_sprintf (fullname, sizeof(fullname), "%sskinfolder.txt", modelPath);
		len = FS_LoadFile (fullname, (void **)&buf);
		if (len > 0)
		{
			char	*text = Z_Malloc (len + 1);

			memcpy (text, buf, len);
			text[len] = 0;
			FS_FreeFile (buf);
			memset (dirs, 0, sizeof(dirs));
			CL_SkinFolderTokens (Q_sscanf (text, "%63s %63s %63s", dirs[0] Q_SCANSIZE(dirs[0]), dirs[1] Q_SCANSIZE(dirs[1]), dirs[2] Q_SCANSIZE(dirs[2])), dirs, headDir, legsDir, bodyDir);
			Z_Free (text);
			return;
		}
	}
	Com_sprintf (fullname, sizeof(fullname), "%s/main/%sskinfolder.txt", Cvar_VariableString ("cddir"), modelPath);
	f = Q_fopen (fullname, "r");
	if (f)
	{
		memset (dirs, 0, sizeof(dirs));
		CL_SkinFolderTokens (Q_fscanf (f, "%63s %63s %63s", dirs[0] Q_SCANSIZE(dirs[0]), dirs[1] Q_SCANSIZE(dirs[1]), dirs[2] Q_SCANSIZE(dirs[2])), dirs, headDir, legsDir, bodyDir);
		fclose (f);
	}
}

// KP-PORT: exported for CL_RequestNextDownload (retail calls sub_410F10
// there too); directories always end in '/'
void KP_SkinFolders (char *modelPath, char **headDir, char **legsDir, char **bodyDir)
{
	static char	out[3][MAX_QPATH];
	char		*d[3];
	int			i, len;

	CL_LoadSkinFolder (modelPath, &d[0], &d[1], &d[2]);
	for (i = 0; i < 3; i++)
	{
		Q_strncpyz (out[i], d[i], sizeof(out[i]) - 1);	// room for the '/'
		len = strlen (out[i]);
		if (len && out[i][len-1] != '/' && out[i][len-1] != '\\')
			Q_strlcat (out[i], "/", sizeof(out[i]));
	}
	*headDir = out[0];
	*legsDir = out[1];
	*bodyDir = out[2];
}


/*
================
CL_ConcatSkinName — joins a skin dir and file name, inserting a '/'
when the dir (e.g. from skinfolder.txt) has no trailing slash
================
*/
static void CL_ConcatSkinName (char *out, int outsize, char *dir, char *name)
{
	int len = strlen (dir);
	if (len && dir[len-1] != '/' && dir[len-1] != '\\')
		Com_sprintf (out, outsize, "%s/%s", dir, name);
	else
		Com_sprintf (out, outsize, "%s%s", dir, name);
}


/*
================
CL_Concat — registers the three part skins ("head_018.tga" style)
================
*/
static void CL_Concat (kp_clientinfo_t *ci, char *skinstr, char *modelPath)
{
	char	*headDir, *legsDir, *bodyDir;
	char	skinname[MAX_QPATH];
	struct image_s *sk;

	// skinstr: "018 016 010" -- head digits, body digits, legs digits
	skinstr[3] = 0;
	skinstr[7] = 0;

	CL_LoadSkinFolder (modelPath, &headDir, &legsDir, &bodyDir);

	CL_ConcatSkinName (skinname, sizeof(skinname), headDir, va("head_%s.tga", skinstr));
	sk = re.RegisterSkin (skinname);
	ci->part_skins[0] = sk;

	// higher head skin numbers select head model variants: 5xx = head1.mdx,
	// 6xx = head2.mdx ... (retail CL_Concat 0x411280: digit - '4'; the port
	// formatted "head%c" with the digit's value, a control character)
	if (sk && skinstr[0] >= '5' && skinstr[0] <= '9')
	{
		Com_sprintf (skinname, sizeof(skinname), "%shead%i.mdx", modelPath, skinstr[0] - '4');
		if (re.RegisterModel (skinname))
			ci->part_models[0] = re.RegisterModel (skinname);
	}

	// KP-PORT (wrong body skin in multiplayer): the
	// skin string is "HEAD BODY LEGS" (Player Setup, kpgame, retail CL_Concat
	// 0x411280: legs from skin+8, body from skin+4); the port had body and
	// legs the other way round
	CL_ConcatSkinName (skinname, sizeof(skinname), legsDir, va("legs_%s.tga", skinstr + 8));
	ci->part_skins[1] = re.RegisterSkin (skinname);

	CL_ConcatSkinName (skinname, sizeof(skinname), bodyDir, va("body_%s.tga", skinstr + 4));
	ci->part_skins[2] = re.RegisterSkin (skinname);

	skinstr[3] = ' ';
	skinstr[7] = ' ';
}


/*
================
CL_LoadClientinfo (retail @ 0x4115B0)
================
*/
void KP_LoadClientinfo (kp_clientinfo_t *ci, char *s)
{
	char	*slash;
	char	modeldir[64];
	char	skinstr[64];
	char	extras[64];
	char	modelPath[MAX_QPATH];
	char	gunPath[MAX_QPATH];
	int		i;

	Q_strncpyz (ci->name, s, sizeof(ci->name));

	slash = strstr (s, "\\");
	if (slash)
	{
		if (slash - s < (int)sizeof(ci->name))
			ci->name[slash - s] = 0;	// KP-PORT: retail 0x4115B0 keeps only the name
		s = slash + 1;
	}

	if (cl_noskins->value || !*s)
	{
		// Kingpin default when skins disabled: thug
		Com_sprintf (modelPath, sizeof(modelPath), "players/male_thug/");
		Com_sprintf (gunPath, sizeof(gunPath), "players/male_thug/gun.mdx");
		Q_strlcpy (skinstr, "018 016 010", sizeof(skinstr));
		CL_LoadModelExtras (ci, modelPath, "0");
		memset (ci->gun_models, 0, sizeof(ci->gun_models));
		ci->gun_models[0] = re.RegisterModel (gunPath);
		CL_Concat (ci, skinstr, modelPath);
		ci->icon = re.RegisterPic (ci->iconname);
		return;
	}

	// parse "modeldir/skin skin skin" (bounded: the skin configstring can be
	// longer than these buffers)
	Q_strncpyz (modeldir, s, sizeof(modeldir));
	slash = strstr (modeldir, "/");
	if (!slash)
		slash = strstr (modeldir, "\\");
	if (!slash)
		slash = modeldir;
	*slash = 0;

	// KP-PORT: retail 0x4115B0 -- "HHH BBB LLL" skins, then (after the 11
	// chars and a space) the player's extras string, which picks the
	// extras.txt models; "0" (none) when there is nothing after the skins
	if (strlen (s) > strlen (modeldir) + 1)
		Q_strncpyz (skinstr, s + strlen (modeldir) + 1, sizeof(skinstr));
	else
		skinstr[0] = 0;
	if (strlen (skinstr) > 11)
	{
		Q_strncpyz (extras, skinstr + 12, sizeof(extras));	// strlen >= 12 here
		skinstr[11] = 0;
	}
	else
		Q_strlcpy (extras, "0", sizeof(extras));

	if (strlen (modeldir) < 4)
	{
		Q_strlcpy (modeldir, "male_thug", sizeof(modeldir));
		Q_strlcpy (skinstr, "018 016 010", sizeof(skinstr));
		Q_strlcpy (extras, "0", sizeof(extras));
	}

	Com_sprintf (modelPath, sizeof(modelPath), "players/%s/", modeldir);
	CL_LoadModelExtras (ci, modelPath, extras);

	// fallbacks if any part model failed
	if (!ci->part_models[0] || !ci->part_models[1] || !ci->part_models[2])
	{
		if (strstr (modeldir, "female"))
		{
			Q_strlcpy (modeldir, "female_chick", sizeof(modeldir));
			Com_sprintf (modelPath, sizeof(modelPath), "players/female_chick/");
		}
		else
		{
			Q_strlcpy (modeldir, "male_thug", sizeof(modeldir));
			Com_sprintf (modelPath, sizeof(modelPath), "players/male_thug/");
		}
		CL_LoadModelExtras (ci, modelPath, "0");
	}

	// part skins
	Q_strlcpy (skinstr, strlen (skinstr) ? skinstr : "018 016 010", sizeof(skinstr));
	CL_Concat (ci, skinstr, modelPath);

	// KP-PORT: retail 0x4115B0 -- a part whose skin did not load gets skin
	// "001" and the skins are registered again (the port retried the same
	// string). Retail writes the digits at 4*slot in part_skins order (head,
	// legs, body), so a missing legs skin resets the body digits and vice
	// versa -- kept as retail.
	{
		int		retry = 0;

		while (strlen (skinstr) < 11)
			Q_strlcat (skinstr, " ", sizeof(skinstr));
		for (i = 0; i < 3; i++)
		{
			if (!ci->part_skins[i])
			{
				skinstr[4*i] = '0';
				skinstr[4*i + 1] = '0';
				skinstr[4*i + 2] = '1';
				retry = 1;
			}
		}
		if (retry)
			CL_Concat (ci, skinstr, modelPath);
	}

	// gun model fallback
	if (!ci->part_skins[0] || !ci->part_skins[1] || !ci->part_skins[2])
	{
		if (strstr (modeldir, "female"))
		{
			Com_sprintf (modelPath, sizeof(modelPath), "players/female_chick/");
			Com_sprintf (gunPath, sizeof(gunPath), "players/female_chick/gun.mdx");
		}
		else
		{
			Com_sprintf (modelPath, sizeof(modelPath), "players/male_thug/");
			Com_sprintf (gunPath, sizeof(gunPath), "players/male_thug/gun.mdx");
		}
		Q_strlcpy (skinstr, "001 001 001", sizeof(skinstr));
		CL_LoadModelExtras (ci, modelPath, "0");
		memset (ci->gun_models, 0, sizeof(ci->gun_models));
		ci->gun_models[0] = re.RegisterModel (gunPath);
		CL_Concat (ci, skinstr, modelPath);
	}

	// deathmatch: load the view-weapon models for this player
	if (deathmatch->value || !Com_ServerState () || Com_ServerState () == 4)
	{
		for (i = 0; i < num_cl_weaponmodels && i < MAX_CLIENTWEAPONMODELS; i++)
		{
			Com_sprintf (gunPath, sizeof(gunPath), "players/%s/%s", modeldir, cl_weaponmodels[i]);
			ci->gun_models[i] = re.RegisterModel (gunPath);
			if (!cl_vwep->value)
				break;
		}
	}
}
