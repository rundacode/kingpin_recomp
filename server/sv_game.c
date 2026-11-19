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
// sv_game.c -- interface to the game dll

#include "server.h"

game_export_t	*ge;


/*
===============
PF_Unicast

Sends the contents of the mutlicast buffer to a single client
===============
*/
void PF_Unicast (edict_t *ent, qboolean reliable)
{
	int		p;
	client_t	*client;

	if (!ent)
		return;

	p = NUM_FOR_EDICT(ent);
	if (p < 1 || p > maxclients->value)
		return;

	client = svs.clients + (p-1);

	// KP-PORT: retail PF_Unicast 0x442038 drops a reliable svc_layout that
	// would leave less than 100 bytes in the client's reliable buffer (a
	// big scoreboard would otherwise overflow it and drop the client)
	if (reliable && sv.multicast.cursize && sv.multicast.data[0] == svc_layout
		&& client->netchan.message.cursize + sv.multicast.cursize > client->netchan.message.maxsize - 100)
	{
		SZ_Clear (&sv.multicast);
		return;
	}

	if (reliable)
		SZ_Write (&client->netchan.message, sv.multicast.data, sv.multicast.cursize);
	else
		SZ_Write (&client->datagram, sv.multicast.data, sv.multicast.cursize);

	SZ_Clear (&sv.multicast);
}


/*
===============
PF_dprintf

Debug print to server console
===============
*/
void PF_dprintf (char *fmt, ...)
{
	char		msg[1024];
	va_list		argptr;
	
	va_start (argptr,fmt);
	Q_vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);

	Com_Printf ("%s", msg);
}


/*
===============
PF_cprintf

Print to a single client
===============
*/
void PF_cprintf (edict_t *ent, int level, char *fmt, ...)
{
	char		msg[1024];
	va_list		argptr;
	int			n = 0;

	if (ent)
	{
		n = NUM_FOR_EDICT(ent);
		if (n < 1 || n > maxclients->value)
			Com_Error (ERR_DROP, "cprintf to a non-client");
	}

	va_start (argptr,fmt);
	Q_vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);

	if (ent)
		SV_ClientPrintf (svs.clients+(n-1), level, "%s", msg);
	else
		Com_Printf ("%s", msg);
}


/*
===============
PF_centerprintf

centerprint to a single client
===============
*/
void PF_centerprintf (edict_t *ent, char *fmt, ...)
{
	char		msg[1024];
	va_list		argptr;
	int			n;
	
	n = NUM_FOR_EDICT(ent);
	if (n < 1 || n > maxclients->value)
		return;	// Com_Error (ERR_DROP, "centerprintf to a non-client");

	va_start (argptr,fmt);
	Q_vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);

	MSG_WriteByte (&sv.multicast,svc_centerprint);
	MSG_WriteString (&sv.multicast,msg);
	PF_Unicast (ent, true);
}


/*
===============
PF_error

Abort the server with a game error
===============
*/
void PF_error (char *fmt, ...)
{
	char		msg[1024];
	va_list		argptr;
	
	va_start (argptr,fmt);
	Q_vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);

	Com_Error (ERR_DROP, "Game Error: %s", msg);
}


/*
=================
PF_setmodel

Also sets mins and maxs for inline bmodels
=================
*/
void PF_setmodel (edict_t *ent, char *name)
{
	int		i;
	cmodel_t	*mod;

	if (!name)
		Com_Error (ERR_DROP, "PF_setmodel: NULL");

	i = SV_ModelIndex (name);
		
//	ent->model = name;
	ent->s.modelindex = i;

// if it is an inline model, get the size information for it
	if (name[0] == '*')
	{
		mod = CM_InlineModel (name);
		VectorCopy (mod->mins, ent->mins);
		VectorCopy (mod->maxs, ent->maxs);
		SV_LinkEdict (ent);
	}

}

/*
===============
PF_Configstring

===============
*/
void PF_Configstring (int index, char *val)
{
	if (index < 0 || index >= MAX_CONFIGSTRINGS)
		Com_Error (ERR_DROP, "configstring: bad index %i\n", index);

	if (!val)
		val = "";

	// change the string in sv
	Q_strlcpy (sv.configstrings[index], val, CS_SPACE(sv.configstrings, index));

	
	if (sv.state != ss_loading)
	{	// send the update to everyone
		SZ_Clear (&sv.multicast);
		MSG_WriteChar (&sv.multicast, svc_configstring);
		MSG_WriteShort (&sv.multicast, index);
		MSG_WriteString (&sv.multicast, val);

		SV_Multicast (vec3_origin, MULTICAST_ALL_R);
	}
}



void PF_WriteChar (int c) {MSG_WriteChar (&sv.multicast, c);}
void PF_WriteByte (int c) {MSG_WriteByte (&sv.multicast, c);}
void PF_WriteShort (int c) {MSG_WriteShort (&sv.multicast, c);}
void PF_WriteLong (int c) {MSG_WriteLong (&sv.multicast, c);}
void PF_WriteFloat (float f) {MSG_WriteFloat (&sv.multicast, f);}
void PF_WriteString (char *s) {MSG_WriteString (&sv.multicast, s);}
void PF_WritePos (vec3_t pos) {MSG_WritePos (&sv.multicast, pos);}
void PF_WriteDir (vec3_t dir) {MSG_WriteDir (&sv.multicast, dir);}
void PF_WriteAngle (float f) {MSG_WriteAngle (&sv.multicast, f);}


/*
=================
PF_inPVS

Also checks portalareas so that doors block sight
=================
*/
qboolean PF_inPVS (vec3_t p1, vec3_t p2)
{
	int		leafnum;
	int		cluster;
	int		area1, area2;
	byte	*mask;

	leafnum = CM_PointLeafnum (p1);
	cluster = CM_LeafCluster (leafnum);
	area1 = CM_LeafArea (leafnum);
	mask = CM_ClusterPVS (cluster);

	leafnum = CM_PointLeafnum (p2);
	cluster = CM_LeafCluster (leafnum);
	area2 = CM_LeafArea (leafnum);
	if ( mask && (!(mask[cluster>>3] & (1<<(cluster&7)) ) ) )
		return false;
	if (!CM_AreasConnected (area1, area2))
		return false;		// a door blocks sight
	return true;
}


/*
=================
PF_inPHS

Also checks portalareas so that doors block sound
=================
*/
qboolean PF_inPHS (vec3_t p1, vec3_t p2)
{
	int		leafnum;
	int		cluster;
	int		area1, area2;
	byte	*mask;

	leafnum = CM_PointLeafnum (p1);
	cluster = CM_LeafCluster (leafnum);
	area1 = CM_LeafArea (leafnum);
	mask = CM_ClusterPHS (cluster);

	leafnum = CM_PointLeafnum (p2);
	cluster = CM_LeafCluster (leafnum);
	area2 = CM_LeafArea (leafnum);
	if ( mask && (!(mask[cluster>>3] & (1<<(cluster&7)) ) ) )
		return false;		// more than one bounce away
	if (!CM_AreasConnected (area1, area2))
		return false;		// a door blocks hearing

	return true;
}

void PF_StartSound (edict_t *entity, int channel, int sound_num, float volume,
    float attenuation, float timeofs)
{
	if (!entity)
		return;
	SV_StartSound (NULL, entity, channel, sound_num, volume, attenuation, timeofs);
}

//==============================================
// Kingpin engine-side imports (retail kingpin.exe sv_game layer)

/*
==============
PF_SkinIndex

Kingpin: CS_MODELSKINS[modelindex] holds the concatenated skin names for
that model; registers the name if missing and multicasts the update.
Returns the offset of the skin name within the concatenated string.
Retail @ 0x442AEA.
==============
*/
int PF_SkinIndex (int modelindex, char *skinname)
{
	char	*slot;
	char	check[MAX_QPATH];
	int		i, len, slen;

	// KP-PORT: retail 0x442AEA lower-cases the name first (in place; a
	// copy here, since the game may pass a read-only literal)
	char	lower[MAX_QPATH];

	Q_strncpyz (lower, skinname, sizeof(lower));
	for (i = 0; lower[i]; i++)
		if (lower[i] >= 'A' && lower[i] <= 'Z')
			lower[i] += 'a' - 'A';
	skinname = lower;

	slot = sv.configstrings[CS_MODELSKINS + modelindex];
	slen = strlen (skinname);
	len = strlen (slot);

	for (i = 0; i < len; i += slen)
	{
		memset (check, 0, sizeof(check));
		Q_strncpyz (check, slot + i, slen < (int)sizeof(check) ? slen + 1 : (int)sizeof(check));
		if (!strcmp (check, skinname))
			return i;
	}

	Q_strlcat (slot, skinname, CS_SPACE(sv.configstrings, CS_MODELSKINS + modelindex));	// may run on into the next slots, as before

	if (sv.state != ss_loading)
	{
		SZ_Clear (&sv.multicast);
		MSG_WriteChar (&sv.multicast, svc_configstring);
		MSG_WriteShort (&sv.multicast, CS_MODELSKINS + modelindex);
		MSG_WriteString (&sv.multicast, slot);
		MSG_WriteByte (&sv.multicast, strlen (skinname));
		SV_Multicast (vec3_origin, MULTICAST_ALL_R);
	}

	return i;	// offset of the newly appended skin name
}

/*
==============
MDX bounds cache (retail MDX_ClearObjectBoundsCached @ 0x441D20,
MDX_GetObjectBounds @ 0x441D2F)

Loads per-object bounding boxes from an .mdx file and hands them to the
game dll's object-bounds pool (via the GetNumObjectBounds /
GetObjectBoundsPointer exports).  model_part->object_bounds[i] receives
the 1-based pool index (0 = none).

MDX header fields (23 ints): [9] = bounds boxes per object,
[12] = object count, [20] = file offset of the bounds data.
==============
*/

#define MAX_MDX_MODELS	256
#define MAX_MDX_BOUNDS	2048

#ifndef TAG_LEVEL
#define	TAG_GAME	765		// clear when unloading the dll
#define	TAG_LEVEL	766		// clear when loading a new level
#endif

static char		mdx_bounds_names[MAX_MDX_MODELS][MAX_QPATH];
static int		mdx_bounds_cache[MAX_MDX_MODELS][MAX_MODELPART_OBJECTS];
static int		mdx_models_cnt;

void MDX_ClearObjectBoundsCached (void)
{
	mdx_models_cnt = 0;
}

void MDX_GetObjectBounds (char *mdx_filename, model_part_t *model_part)
{
	int				i;
	byte			*buf;
	int				header[23];
	int				num_objects, bounds_per_object, ofs_bounds;
	object_bounds_t	*ob;
	int				*num_bounds;
	void			**bounds_pool;

	// cache hit?
	// KP-PORT: the loop must stop at mdx_models_cnt, as retail's does
	// (MDX_GetObjectBounds @ 0x441D2F: `for (i = 0; i < CurrentModelsCnt ...`).
	// MDX_ClearObjectBoundsCached only resets that counter, so the name/index
	// arrays still hold the previous level's entries. Scanning the whole array
	// found those stale names and handed back their old pool indexes -- but the
	// game dll clears g_objbnds on every level load and the bounds themselves are
	// TAG_LEVEL allocations, so those slots are NULL. The first shot at an actor
	// whose model had already been loaded in an earlier level then read
	// g_objbnds[idx-1][frame] through a NULL pointer and crashed in MDX_HitCheck.
	for (i = 0; i < mdx_models_cnt; i++)
	{
		if (!strcmp (mdx_filename, mdx_bounds_names[i]))
		{
			memcpy (model_part->object_bounds, mdx_bounds_cache[i], sizeof(model_part->object_bounds));
			model_part->objectbounds_filename = (char *)Z_TagMalloc (strlen (mdx_filename) + 1, TAG_LEVEL);
			Q_strlcpy (model_part->objectbounds_filename, mdx_filename, strlen (mdx_filename) + 1);
			return;
		}
	}

	if (strlen (mdx_filename) >= MAX_QPATH)	// would overrun mdx_bounds_names
	{
		Com_Printf ("MDX_GetObjectBounds: \"%s\" is too long\nUsing simple collision detection.\n\n", mdx_filename);
		return;
	}

	if (mdx_models_cnt >= MAX_MDX_MODELS)
	{
		Com_Printf ("MDX_GetObjectBounds: Reached MAX_MODELS limit, unable to load object-bounds\n\n");
		return;
	}

	if (FS_LoadFile (mdx_filename, (void **)&buf) < 0 || !buf)
	{
		Com_Printf ("MDX_GetObjectBounds: Unable to find MDX file \"%s\"\nUsing simple collision detection.\n\n", mdx_filename);
		return;
	}

	for (i = 0; i < 23; i++)
		header[i] = LittleLong (((int *)buf)[i]);

	num_objects = header[12];
	bounds_per_object = header[9];
	ofs_bounds = header[20];

	num_bounds = ge->GetNumObjectBounds ();
	bounds_pool = (void **)ge->GetObjectBoundsPointer ();

	// retail (0x441D2F) clears the part's bounds before the pool check, so
	// "Out of ObjectBounds items" leaves them zeroed
	for (i = 0; i < MAX_MODELPART_OBJECTS; i++)
		model_part->object_bounds[i] = 0;

	if (*num_bounds > MAX_MDX_BOUNDS)
	{
		Com_Printf ("MDX_GetObjectBounds: Out of ObjectBounds items\n\n");
		FS_FreeFile (buf);
		return;
	}

	Q_strlcpy (mdx_bounds_names[mdx_models_cnt], mdx_filename, sizeof(mdx_bounds_names[mdx_models_cnt]));
	memset (mdx_bounds_cache[mdx_models_cnt], 0, sizeof(mdx_bounds_cache[0]));

	for (i = 0; i < num_objects; i++)
	{
		ob = (object_bounds_t *)Z_TagMalloc (sizeof(object_bounds_t) * bounds_per_object, TAG_LEVEL);
		memcpy (ob, buf + ofs_bounds + i * sizeof(object_bounds_t) * bounds_per_object,
			sizeof(object_bounds_t) * bounds_per_object);
		bounds_pool[*num_bounds] = ob;
		model_part->object_bounds[i] = *num_bounds + 1;
		mdx_bounds_cache[mdx_models_cnt][i] = *num_bounds + 1;
		(*num_bounds)++;
	}

	model_part->objectbounds_filename = (char *)Z_TagMalloc (strlen (mdx_filename) + 1, TAG_LEVEL);
	Q_strlcpy (model_part->objectbounds_filename, mdx_filename, strlen (mdx_filename) + 1);
	mdx_models_cnt++;

	FS_FreeFile (buf);
}

// Kingpin: game dll freezes the renderer (script cameras / intro)
void PF_StopRender (void)
{
	stopRender = 1;
}

// Kingpin: autosave when traversing levels, so hired guys get restored
// (retail @ 0x43F6D3)
void PF_SaveCurrentGame (void)
{
	SV_WriteLevelFile ();
	SV_WriteServerFile (true);
	SV_CopySaveGame ("current", "save0");
}

//==============================================

/*
===============
SV_ShutdownGameProgs

Called when either the entire server is being killed, or
it is changing to a different game directory.
===============
*/
void SV_ShutdownGameProgs (void)
{
	if (!ge)
		return;
	ge->Shutdown ();
	Sys_UnloadGame ();
	ge = NULL;
}

/*
===============
SV_InitGameProgs

Init the game subsystem for a new map
===============
*/
void SCR_DebugGraph (float value, int color);

void SV_InitGameProgs (void)
{
	game_import_t	import;

	// unload anything we have now
	if (ge)
		SV_ShutdownGameProgs ();


	// load a new game dll
	import.multicast = SV_Multicast;
	import.unicast = PF_Unicast;
	import.bprintf = SV_BroadcastPrintf;
	import.dprintf = PF_dprintf;
	import.cprintf = PF_cprintf;
	import.centerprintf = PF_centerprintf;
	import.error = PF_error;

	import.linkentity = SV_LinkEdict;
	import.unlinkentity = SV_UnlinkEdict;
	import.BoxEdicts = SV_AreaEdicts;
	import.trace = SV_Trace;
	import.pointcontents = SV_PointContents;
	import.setmodel = PF_setmodel;
	import.inPVS = PF_inPVS;
	import.inPHS = PF_inPHS;
	import.Pmove = Pmove;

	import.modelindex = SV_ModelIndex;
	import.soundindex = SV_SoundIndex;
	import.imageindex = SV_ImageIndex;
	import.skinindex = PF_SkinIndex;		// Kingpin

	import.configstring = PF_Configstring;
	import.sound = PF_StartSound;
	import.positioned_sound = SV_StartSound;

	import.WriteChar = PF_WriteChar;
	import.WriteByte = PF_WriteByte;
	import.WriteShort = PF_WriteShort;
	import.WriteLong = PF_WriteLong;
	import.WriteFloat = PF_WriteFloat;
	import.WriteString = PF_WriteString;
	import.WritePosition = PF_WritePos;
	import.WriteDir = PF_WriteDir;
	import.WriteAngle = PF_WriteAngle;

	import.TagMalloc = Z_TagMalloc;
	import.TagFree = Z_Free;
	import.FreeTags = Z_FreeTags;

	import.ClearObjectBoundsCached = MDX_ClearObjectBoundsCached;	// Kingpin
	import.StopRender = PF_StopRender;								// Kingpin

	import.cvar = Cvar_Get;
	import.cvar_set = Cvar_Set;
	import.cvar_forceset = Cvar_ForceSet;

	import.argc = Cmd_Argc;
	import.argv = Cmd_Argv;
	import.args = Cmd_Args;
	import.AddCommandString = Cbuf_AddText;

	import.DebugGraph = SCR_DebugGraph;
	import.SetAreaPortalState = CM_SetAreaPortalState;
	import.AreasConnected = CM_AreasConnected;

	import.GetObjectBounds = MDX_GetObjectBounds;	// Kingpin: MDX collision bounds
	import.SaveCurrentGame = PF_SaveCurrentGame;	// Kingpin: level-transition autosave

	ge = (game_export_t *)Sys_GetGameAPI (&import);

	if (!ge)
		Com_Error (ERR_DROP, "failed to load game DLL");
	if (ge->apiversion != GAME_API_VERSION)
		Com_Error (ERR_DROP, "game is version %i, not %i", ge->apiversion,
		GAME_API_VERSION);

	ge->Init ();
}

