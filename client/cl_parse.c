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
// cl_parse.c  -- parse a message received from the server

#include "client.h"

// retail's table (kingpin.exe .rdata): Kingpin's svc numbering, with
// svc_muzzlflash3 and svc_hud, and names for 23 and 24
char *svc_strings[256] =
{
	"svc_bad",

	"svc_muzzleflash",
	"svc_muzzlflash2",
	"svc_muzzlflash3",
	"svc_temp_entity",
	"svc_layout",
	"svc_inventory",
	"svc_hud",

	"svc_nop",
	"svc_disconnect",
	"svc_reconnect",
	"svc_sound",
	"svc_print",
	"svc_stufftext",
	"svc_serverdata",
	"svc_configstring",
	"svc_spawnbaseline",
	"svc_centerprint",
	"svc_download",
	"svc_playerinfo",
	"svc_packetentities",
	"svc_deltapacketentities",
	"svc_frame",
	"svc_configstring_pointer",
	"svc_pushdownload"
};

//=============================================================================

void CL_DownloadFileName(char *dest, int destlen, char *fn)
{
	if (strncmp(fn, "players", 7) == 0)
		Com_sprintf (dest, destlen, "%s/%s", BASEDIRNAME, fn);
	else
		Com_sprintf (dest, destlen, "%s/%s", FS_Gamedir(), fn);
}

/*
===============
CL_CheckOrDownloadFile

Returns true if the file exists, otherwise it attempts
to start a download from the server.
===============
*/
// KP: session missing-file set (files the server doesn't have either,
// so retrying downloads per map is pointless)
char	kp_dl_missing_names[256][MAX_QPATH];
int		kp_dl_missing_count;

extern cvar_t	*allow_download_players;	// cl_main.c

/*
KP-PORT: Kingpin's chunked download (retail 0x40FD70, 0x4103B0,
0x4102B0, 0x410380 and the request pump in CL_SendCmd 0x40C630).
The file is split into 1 KB chunks. The server answers "download5" with the
chunk at the resume offset and then sends whatever chunk the client asks for
with an unreliable "nextdl2 <n>"; several requests are kept in flight
(rate/800) and any request older than 3 s is repeated.
*/
extern cvar_t	*rate;

static byte	*kp_dl_have;		// chunk received
static int	*kp_dl_reqtime;		// cls.realtime of the last request, 0 = never
static byte	*kp_dl_data;		// whole file
static int	kp_dl_numchunks;
static int	kp_dl_received;
static int	kp_dl_written;		// last chunk flushed to disk, contiguous from 0
static int	kp_dl_id = -1;		// request id echoed by the server
static int	kp_dl_resume;		// chunks already on disk when resuming

static void KP_FreeChunks (void)
{
	if (kp_dl_have)
		free (kp_dl_have);
	if (kp_dl_reqtime)
		free (kp_dl_reqtime);
	if (kp_dl_data)
		free (kp_dl_data);
	kp_dl_have = NULL;
	kp_dl_reqtime = NULL;
	kp_dl_data = NULL;
	kp_dl_numchunks = 0;
	kp_dl_received = 0;
}

static qboolean KP_ChunkServer (void)
{
	return cl.configstrings[CS_SERVER_VERSION][0]
		&& atoi (cl.configstrings[CS_SERVER_VERSION]) > 119;
}

qboolean KP_ChunkDownloadActive (void)
{
	return cls.download && kp_dl_have;
}

// console bar: " %dk / %dk"
void KP_ChunkProgress (int *received, int *total)
{
	*received = kp_dl_received;
	*total = kp_dl_numchunks;
}

/*
retail sub_4102B0: the next chunk to ask for, -1 when nothing should be
requested this frame (too many in flight, or only the last chunk is left
while earlier ones are still missing), -2 when everything has been received
*/
int KP_NextChunkRequest (void)
{
	int		i, inflight, earlier;

	if (!kp_dl_have)
		return -2;

	inflight = 0;
	for (i = 0; i < kp_dl_numchunks; i++)
	{
		if (!kp_dl_have[i] && kp_dl_reqtime[i] && kp_dl_reqtime[i] > cls.realtime - 3000)
		{
			if (inflight++ > (int)(rate->value * 0.00125f))
				return -1;
		}
	}

	earlier = 0;
	for (i = 0; i < kp_dl_numchunks; i++)
	{
		if (i == kp_dl_numchunks - 1 && earlier)
			return -1;
		if (!kp_dl_have[i])
		{
			if (i < kp_dl_numchunks - 1)
				earlier = 1;
			if (!kp_dl_reqtime[i] || kp_dl_reqtime[i] <= cls.realtime - 3000)
				return i;
		}
	}
	return earlier ? -1 : -2;
}

void KP_ChunkRequested (int chunk)
{
	if (kp_dl_reqtime && chunk >= 0 && chunk < kp_dl_numchunks)
		kp_dl_reqtime[chunk] = cls.realtime;
}

// retail sub_410380: every chunk between the last flushed one and this one
// has arrived
static qboolean KP_ChunkContiguous (int chunk)
{
	int		i;

	if (chunk <= kp_dl_written)
		return false;
	for (i = kp_dl_written + 1; i < chunk; i++)
		if (!kp_dl_have[i])
			return false;
	return true;
}

static void KP_AddMissing (char *name)
{
	int		i;

	for (i = 0; i < kp_dl_missing_count; i++)
		if (!strcmp (kp_dl_missing_names[i], name))
			return;
	if (kp_dl_missing_count < 256)
	{
		strncpy (kp_dl_missing_names[kp_dl_missing_count], name, MAX_QPATH-1);
		kp_dl_missing_names[kp_dl_missing_count][MAX_QPATH-1] = 0;
		kp_dl_missing_count++;
	}
}

qboolean	CL_CheckOrDownloadFile (char *filename)
{
	FILE *fp;
	char	name[MAX_OSPATH];
	char	altname[MAX_QPATH];
	int		i;

	// KP-PORT: retail CL_CheckOrDownloadFile (0x40FD70) opens with
	// `if (Com_ServerState()) return 1;` -- a client talking to its own local
	// server (single player / listen server) never downloads anything, since
	// the server can only offer what is already on disk. The port went on to
	// request every file it could not find, which is the "Downloading ... /
	// Couldn't download ... / Server does not have this file" spam on each
	// level load.
	if (Com_ServerState ())
		return true;

	// retail: player/actor skins are only fetched when allow_download_players
	// is set
	if (!allow_download_players->value
		&& (strstr (filename, "players/") || (strstr (filename, "actors/") && strstr (filename, ".tga"))))
		return true;

	if (strstr (filename, ".."))
	{
		Com_Printf ("Refusing to download a path with ..\n");
		return true;
	}

	if (FS_LoadFile (filename, NULL) != -1)
	{	// it exists, no need to download
		return true;
	}

	// Kingpin: retail ships .tga while BSPs reference .wal/.pcx ???
	// satisfy the check with the .tga variant instead of downloading
	{
		int		len = strlen (filename);

		if (len > 4 && len < sizeof(altname) && (!strcmp (filename + len - 4, ".wal") || !strcmp (filename + len - 4, ".pcx")))
		{
			strcpy (altname, filename);
			strcpy (altname + len - 4, ".tga");
			if (FS_LoadFile (altname, NULL) != -1)
				return true;
		}
	}

	// KP: already failed to download this file this session -- don't
	// retry (and re-spam the log) on every map
	for (i = 0; i < kp_dl_missing_count; i++)
	{
		if (!strcmp (kp_dl_missing_names[i], filename))
			return true;
	}

	strcpy (cls.downloadname, filename);
	KP_FreeChunks ();

	// download to a temp name, and only rename
	// to the real name when done, so if interrupted
	// a runt file wont be left
	// KP-PORT: retail 0x40FD70 -- servers advertising a version above
	// 119 (CS_SERVER_VERSION) get the chunked "download5" request and the
	// temp file is .tm2, older servers get Q2's "download" and .tmp
	COM_StripExtension (cls.downloadname, cls.downloadtempname);
	strcat (cls.downloadtempname, KP_ChunkServer () ? ".tm2" : ".tmp");

//ZOID
	// check to see if we already have a tmp for this file, if so, try to resume
	// open the file if not opened yet
	CL_DownloadFileName(name, sizeof(name), cls.downloadtempname);

	FS_CreatePath (name);

	fp = fopen (name, "r+b");
	if (fp) { // it exists
		int len;
		fseek(fp, 0, SEEK_END);
		len = ftell(fp);

		cls.download = fp;

		// give the server an offset to start the download
		if (KP_ChunkServer ())
		{
			// chunks are 1 KB; drop a trailing partial chunk
			fseek (fp, (len / 1024) * 1024, SEEK_SET);
			kp_dl_id = cls.realtime;
			kp_dl_resume = len / 1024;
			Com_Printf ("Resuming %s at %i\n", cls.downloadname, len / 1024);
			MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
			MSG_WriteString (&cls.netchan.message,
				va("download5 %s %i %i", cls.downloadname, kp_dl_id, len / 1024));
		}
		else
		{
			Com_Printf ("Resuming %s\n", cls.downloadname);
			MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
			MSG_WriteString (&cls.netchan.message,
				va("download %s %i", cls.downloadname, len));
		}
	} else if (KP_ChunkServer ()) {
		kp_dl_id = cls.realtime;
		kp_dl_resume = 0;
		Com_Printf ("Requesting Download: %s\n", cls.downloadname);
		MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
		MSG_WriteString (&cls.netchan.message,
			va("download5 %s %i", cls.downloadname, kp_dl_id));
	} else {
		Com_Printf ("Requesting Download (using old format): %s\n", cls.downloadname);
		MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
		MSG_WriteString (&cls.netchan.message,
			va("download %s", cls.downloadname));
	}

	cls.downloadnumber++;

	return false;
}

/*
===============
CL_Download_f

Request a download from the server
===============
*/
void	CL_Download_f (void)
{
	char filename[MAX_OSPATH];

	KP_FreeChunks ();	// KP-PORT: retail 0x4100D0

	if (Cmd_Argc() != 2) {
		Com_Printf("Usage: download <filename>\n");
		return;
	}

	Com_sprintf(filename, sizeof(filename), "%s", Cmd_Argv(1));

	if (strstr (filename, ".."))
	{
		Com_Printf ("Refusing to download a path with ..\n");
		return;
	}

	if (FS_LoadFile (filename, NULL) != -1)
	{	// it exists, no need to download
		Com_Printf("File already exists.\n");
		return;
	}

	strcpy (cls.downloadname, filename);
	Com_Printf ("Requesting Download: %s\n", cls.downloadname);	// retail 0x4100D0

	// download to a temp name, and only rename
	// to the real name when done, so if interrupted
	// a runt file wont be left
	COM_StripExtension (cls.downloadname, cls.downloadtempname);
	strcat (cls.downloadtempname, ".tmp");

	MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
	MSG_WriteString (&cls.netchan.message,
		va("download %s", cls.downloadname));

	cls.downloadnumber++;
}

/*
======================
CL_RegisterSounds
======================
*/
void CL_RegisterSounds (void)
{
	int		i;

	S_BeginRegistration ();
	CL_RegisterTEntSounds ();
	for (i=1 ; i<MAX_SOUNDS ; i++)
	{
		if (!cl.configstrings[CS_SOUNDS+i][0])
			break;
		cl.sound_precache[i] = S_RegisterSound (cl.configstrings[CS_SOUNDS+i]);
		Sys_SendKeyEvents ();	// pump message loop
	}
	S_EndRegistration ();
}


/*
=====================
CL_ParseDownload

A download message has been received from the server
=====================
*/
void CL_ParseDownload (void)
{
	int		size, percent;
	char	name[MAX_OSPATH];
	int		r;

	// read the data
	size = MSG_ReadShort (&net_message);
	percent = MSG_ReadByte (&net_message);
	if (size == -1)
	{
		Com_Printf ("Server does not have this file: %s\n", cls.downloadname);

		// KP: remember it so we don't retry on every map this session
		KP_AddMissing (cls.downloadname);

		if (cls.download)
		{
			// if here, we tried to resume a file but the server said no
			fclose (cls.download);
			cls.download = NULL;
		}
		CL_RequestNextDownload ();
		return;
	}

	// open the file if not opened yet
	if (!cls.download)
	{
		CL_DownloadFileName(name, sizeof(name), cls.downloadtempname);

		FS_CreatePath (name);

		cls.download = fopen (name, "wb");
		if (!cls.download)
		{
			net_message.readcount += size;
			Com_Printf ("Failed to open %s\n", cls.downloadtempname);
			CL_RequestNextDownload ();
			return;
		}
	}

	fwrite (net_message.data + net_message.readcount, 1, size, cls.download);
	net_message.readcount += size;

	if (percent != 100)
	{
		// request next block
// change display routines by zoid
#if 0
		Com_Printf (".");
		if (10*(percent/10) != cls.downloadpercent)
		{
			cls.downloadpercent = 10*(percent/10);
			Com_Printf ("%i%%", cls.downloadpercent);
		}
#endif
		cls.downloadpercent = percent;

		MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
		SZ_Print (&cls.netchan.message, "nextdl");
	}
	else
	{
		char	oldn[MAX_OSPATH];
		char	newn[MAX_OSPATH];

//		Com_Printf ("100%%\n");

		fclose (cls.download);

		// rename the temp file to it's final name
		CL_DownloadFileName(oldn, sizeof(oldn), cls.downloadtempname);
		CL_DownloadFileName(newn, sizeof(newn), cls.downloadname);
		r = rename (oldn, newn);
		if (r)
			Com_Printf ("failed to rename.\n");

		cls.download = NULL;
		cls.downloadpercent = 0;

		// get another file if needed

		CL_RequestNextDownload ();
	}
}


/*
=====================================================================

  SERVER CONNECTING MESSAGES

=====================================================================
*/

/*
==================
CL_ParseServerData
==================
*/
void CL_ParseServerData (void)
{
	extern cvar_t	*fs_gamedirvar;
	char	*str;
	int		i;
	
	Com_DPrintf ("Serverdata packet received.\n");
//
// wipe the client_state_t struct
//
	CL_ClearState ();
	cls.state = ca_connected;

// parse protocol version number
	i = MSG_ReadLong (&net_message);
	cls.serverProtocol = i;

	// KP-PORT: retail CL_ParseServerData 0x410A00 -- the version is only
	// checked against a remote server; a local server or demo may give another
	// (Q2 kept a 3.0x demo hack here that could never be true)
	if (!Com_ServerState() && i != PROTOCOL_VERSION)
		Com_Error (ERR_DROP,"Server returned version %i, not %i", i, PROTOCOL_VERSION);

	cl.servercount = MSG_ReadLong (&net_message);
	cl.attractloop = MSG_ReadByte (&net_message);

	// game directory
	str = MSG_ReadString (&net_message);
	strncpy (cl.gamedir, str, sizeof(cl.gamedir)-1);

	// set gamedir
	if ((*str && (!fs_gamedirvar->string || !*fs_gamedirvar->string || strcmp(fs_gamedirvar->string, str))) || (!*str && (fs_gamedirvar->string || *fs_gamedirvar->string)))
		Cvar_Set("game", str);

	// parse player entity number
	cl.playernum = MSG_ReadShort (&net_message);

	// get the full level name
	str = MSG_ReadString (&net_message);

	if (cl.playernum == -1)
	{	// playing a cinematic or showing a pic, not a level
		SCR_PlayCinematic (str);
	}
	else
	{
		// seperate the printfs so the server message can have a color
		Com_Printf("\n\n\35\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\37\n\n");
		Com_Printf ("%c%s\n", 2, str);

		// need to prep refresh at next oportunity
		cl.refresh_prepped = false;
	}
}

/*
==================
CL_ParseBaseline
==================
*/
void CL_ParseBaseline (void)
{
	entity_state_t	*es;
	int				bits;
	int				newnum;
	entity_state_t	nullstate;

	memset (&nullstate, 0, sizeof(nullstate));

	newnum = CL_ParseEntityBits (&bits);
	es = &cl_entities[newnum].baseline;
	CL_ParseDelta (&nullstate, es, newnum, bits);
}


/*
================
CL_LoadClientinfo

================
*/
void CL_LoadClientinfo (clientinfo_t *ci, char *s)
{
	char		*t;

	strncpy(ci->cinfo, s, sizeof(ci->cinfo));
	ci->cinfo[sizeof(ci->cinfo)-1] = 0;

	// isolate the player's name
	strncpy(ci->name, s, sizeof(ci->name));
	ci->name[sizeof(ci->name)-1] = 0;
	t = strstr (s, "\\");
	if (t)
	{
		ci->name[t-s] = 0;
		s = t+1;
	}

	// Kingpin: retail Pak0.pak ships ZERO "players/*" assets (confirmed by
	// a direct pak directory scan) -- the stock Quake II model/
	// skin/weapon/icon registration this function used to attempt below
	// (players/<name>/tris.md2, players/<name>/<skin>.pcx, players/male/
	// weapon.md2, etc.) can never resolve on Kingpin and only produced
	// FindFile/"Bad pcx file" spam on every clientinfo load (menu open,
	// level load/switch, any player skin configstring change). Real
	// per-player/NPC rendering goes entirely through the Kingpin MDX
	// multi-part system (kp_clientinfos[]/kp_base_clientinfo, populated by
	// KP_LoadClientinfo() in kp_clientinfo.c, called right after this
	// function from CL_ParseClientinfo/cl_view.c). This stock clientinfo_t
	// is only still read for ->name (deathmatch scoreboard, chat) and by
	// the cl_testentities debug path -- both already tolerated model/skin/
	// icon being NULL, since the old code always ended up NULL here anyway
	// once every registration attempt failed.
	ci->model = NULL;
	memset (ci->weaponmodel, 0, sizeof(ci->weaponmodel));
	ci->skin = NULL;
	ci->iconname[0] = 0;
	ci->icon = NULL;
}

/*
================
CL_ParseClientinfo

Load the skin, icon, and model for a client
================
*/
void CL_ParseClientinfo (int player)
{
	char			*s;
	clientinfo_t	*ci;

	s = cl.configstrings[player+CS_PLAYERSKINS];
	if (!s[0])
		return;		// retail (0x411B60): an empty string keeps the old clientinfo

	ci = &cl.clientinfo[player];

	CL_LoadClientinfo (ci, s);

	// Kingpin: populate the 260-byte record used by the MDX renderer
	{
		extern void KP_LoadClientinfo (kp_clientinfo_t *ci, char *s);
		KP_LoadClientinfo (&kp_clientinfos[player], s);
	}
}


// Kingpin: per-model count of CS_MODELSKINS characters already registered
// (the server's skinindex appends skin codes to CS_MODELSKINS; the client
// registers each new code + p1 + p2 pain variants, keeping the model's
// actor_skins[] table in sync with the server's offsets)
static int	cl_modelskins_registered[MAX_MODELS];

void CL_ResetActorSkinRegistrations (void)
{
	memset (cl_modelskins_registered, 0, sizeof(cl_modelskins_registered));
}

/*
================
CL_RegisterActorSkinCode -- one code and its p1/p2 pain variants
================
*/
static void CL_RegisterActorSkinCode (struct model_s *mod, const char *src, int len)
{
	char	code[MAX_QPATH];

	if (len <= 0 || len > MAX_QPATH - 3)
		return;
	memcpy (code, src, len);
	code[len] = 0;
	re.RegisterPainSkins (mod, code);
	strcat (code, "p1");
	re.RegisterPainSkins (mod, code);
	code[len] = 0;
	strcat (code, "p2");
	re.RegisterPainSkins (mod, code);
}

/*
================
CL_RegisterActorSkinsForModel -- register any outstanding 3-char skin codes
from CS_MODELSKINS+modelindex into the model's actor_skins[] table
(retail sub_405540, which registers every 3-char code when it first loads
the model)
================
*/
void CL_RegisterActorSkinsForModel (int modelindex)
{
	char	*s;
	int		len, i;

	if (modelindex < 0 || modelindex >= MAX_MODELS)
		return;
	if (!cl.model_draw[modelindex])
		return;

	s = cl.configstrings[CS_MODELSKINS + modelindex];
	len = strlen (s);

	for (i = cl_modelskins_registered[modelindex]; i + 3 <= len; i += 3)
	{
		CL_RegisterActorSkinCode (cl.model_draw[modelindex], s + i, 3);
		cl_modelskins_registered[modelindex] = i + 3;
	}
}

/*
================
CL_ParseConfigString
================
*/
void CL_ParseConfigString (void)
{
	int		i;
	char	*s;
	char	olds[MAX_QPATH];

	i = MSG_ReadShort (&net_message);
	if (i < 0 || i >= MAX_CONFIGSTRINGS)
		Com_Error (ERR_DROP, "configstring > MAX_CONFIGSTRINGS");
	s = MSG_ReadString(&net_message);

	strncpy (olds, cl.configstrings[i], sizeof(olds));
	olds[sizeof(olds) - 1] = 0;

	strcpy (cl.configstrings[i], s);

	CL_ParseConfigString_part0 (cl.configstrings[i], i);
}

/*
=================
CL_ParseConfigString_part0

Per-configstring processing, Kingpin version (retail @ 0x411BA0):
adds modelskins (actor pain skins via the skinindex wire format),
items, playerskins, lightflares and the CS_JUNIORS model dlights.
=================
*/
void CL_ParseConfigString_part0 (char *s, int i)
{
	if (i >= CS_LIGHTS && i < CS_LIGHTS+MAX_LIGHTSTYLES)
	{
		CL_SetLightstyle (i - CS_LIGHTS);
		return;
	}

	if (i == CS_CDTRACK)
	{
		if (cl.refresh_prepped)
			CDAudio_Play (atoi(s), true);
		return;
	}

	if (i >= CS_MODELS && i < CS_MODELS+MAX_MODELS)
	{
		if (cl.refresh_prepped)
		{
			cl.model_draw[i-CS_MODELS] = re.RegisterModel (s);
			if (s[0] == '*')
				cl.model_clip[i-CS_MODELS] = CM_InlineModel (s);
			else
				cl.model_clip[i-CS_MODELS] = NULL;
			CL_RegisterActorSkinsForModel (i-CS_MODELS);	// Kingpin
		}
		return;
	}

	if (i >= CS_SOUNDS && i < CS_SOUNDS+MAX_SOUNDS)
	{
		if (cl.refresh_prepped)
			cl.sound_precache[i-CS_SOUNDS] = S_RegisterSound (s);
		return;
	}

	if (i >= CS_IMAGES && i < CS_IMAGES+MAX_IMAGES)
	{
		if (cl.refresh_prepped)
			cl.image_precache[i-CS_IMAGES] = re.RegisterPic (s);
		return;
	}

	// Kingpin: actor skins. The skinindex multicast appends the length of
	// the new code after the string; retail (0x411BA0) registers the last
	// whole code of that length (+ p1, p2). KP-PORT: codes before it that were
	// never registered are caught up first, 3 chars each as sub_405540 does.
	if (i >= CS_MODELSKINS && i < CS_MODELSKINS+MAX_MODELS)
	{
		if (cl.refresh_prepped)
		{
			int		len = MSG_ReadByte (&net_message);
			int		m = i - CS_MODELSKINS;
			int		slen = strlen (s);
			int		start, k;

			if (len > 0 && slen >= len && cl.model_draw[m])
			{
				start = len * (slen / len - 1);
				for (k = cl_modelskins_registered[m]; k + 3 <= start; k += 3)
					CL_RegisterActorSkinCode (cl.model_draw[m], s + k, 3);
				CL_RegisterActorSkinCode (cl.model_draw[m], s + start, len);
				cl_modelskins_registered[m] = start + len;
			}
		}
		return;
	}

	// Kingpin: item definitions
	if (i >= CS_ITEMS && i < CS_ITEMS+MAX_ITEMS)
	{
		if (cl.refresh_prepped)
			CL_ParseItemDef (i-CS_ITEMS, s);
		return;
	}

	// Kingpin: player skins -> clientinfo
	if (i >= CS_PLAYERSKINS && i < CS_PLAYERSKINS+MAX_CLIENTS)
	{
		if (cl.refresh_prepped)
			CL_ParseClientinfo (i-CS_PLAYERSKINS);
		return;
	}

	// Kingpin: light flares "%i %i %f %f %f %f" (type style x y z ?)
	if (i >= CS_LIGHTFLARES && i < CS_LIGHTFLARES+MAX_LIGHTFLARES)
	{
		CL_ParseLightflare (i-CS_LIGHTFLARES, s);
		return;
	}

	// Kingpin: model directional lights "%f %f %f %f %f %f %i %i". Retail
	// (0x411BA0) appends each one to the next free slot (the count is reset
	// in CL_ClearState) whatever the parse gives; the 7th field is read as an
	// int and stored as a float.
	if (i >= CS_JUNIORS && i < CS_JUNIORS+MAX_JUNIOR_STRINGS)
	{
		model_dlight_t	*md;
		int				intensity = 0, style = 0;	// retail: unparsed fields are stack garbage

		if (cl_num_model_dlights >= MAX_JUNIOR_STRINGS)
			return;
		md = &cl_model_dlights[cl_num_model_dlights++];
		sscanf (s, "%f %f %f %f %f %f %i %i",
			&md->light_vec[0], &md->light_vec[1], &md->light_vec[2],
			&md->light_color[0], &md->light_color[1], &md->light_color[2],
			&intensity, &style);
		md->light_intensity = (float)intensity;
		md->light_style = (byte)style;
		return;
	}
}

/*
=================
CL_ParseLightflare -- Kingpin light flare configstring
=================
*/
void CL_ParseLightflare (int num, char *s)
{
	extern int		cl_num_lightflares;
	float			x, y, z;
	int				type, style;
	float			radius;

	if (num < 0 || num >= MAX_LIGHTFLARES)
		return;

	// retail (0x411BA0): the count becomes this index + 1, and whatever
	// parses is stored (fields that do not parse keep the slot's old values)
	style = cl_lightflares[num].lightstyle;
	type = cl_lightflares[num].type;
	x = cl_lightflares[num].pos[0];
	y = cl_lightflares[num].pos[1];
	z = cl_lightflares[num].pos[2];
	radius = cl_lightflares[num].size;
	sscanf (s, "%i %i %f %f %f %f", &style, &type, &x, &y, &z, &radius);
	cl_lightflares[num].lightstyle = (char)style;
	cl_lightflares[num].type = (char)type;
	cl_lightflares[num].pos[0] = x;
	cl_lightflares[num].pos[1] = y;
	cl_lightflares[num].pos[2] = z;
	cl_lightflares[num].size = radius;
	cl_num_lightflares = num + 1;
}

/*
=================
CL_ParseItemDef

Retail CL_ParseConfigString (0x411BA0) does nothing for CS_ITEMS; the item
names are only read by the HUD/inventory code. Kept as an empty hook.
=================
*/
void CL_ParseItemDef (int num, char *s)
{
	(void)num; (void)s;
}


/*
=====================================================================

ACTION MESSAGES

=====================================================================
*/

/*
==================
CL_ParseStartSoundPacket
==================
*/
void CL_ParseStartSoundPacket(void)
{
    vec3_t  pos_v;
	float	*pos;
    int 	channel, ent;
    int 	sound_num;
    float 	volume;
    float 	attenuation;  
	int		flags;
	float	ofs;

	flags = MSG_ReadByte (&net_message);
	sound_num = MSG_ReadByte (&net_message);

    if (flags & SND_VOLUME)
		volume = MSG_ReadByte (&net_message) / 255.0;
	else
		volume = DEFAULT_SOUND_PACKET_VOLUME;
	
    if (flags & SND_ATTENUATION)
		attenuation = MSG_ReadByte (&net_message) / 64.0;
	else
		attenuation = DEFAULT_SOUND_PACKET_ATTENUATION;	

    if (flags & SND_OFFSET)
		ofs = MSG_ReadByte (&net_message) / 1000.0;
	// KP-PORT: retail CL_ParseStartSoundPacket 0x412010.
	// Kingpin servers send flag 0x20 with a pitch byte (pitch*64) for voice
	// sounds of characters with a voice_pitch; it travels to S_StartSound as
	// a NEGATIVE timeofs. The port never read the byte, which desynced the
	// stream against retail/community servers.
	else if (flags & SND_PITCH)
		ofs = MSG_ReadByte (&net_message) / 64.0 * -1.0;
	else
		ofs = 0;

	if (flags & SND_ENT)
	{	// entity reletive
		channel = MSG_ReadShort(&net_message); 
		ent = channel>>3;
		if (ent > MAX_EDICTS)
			Com_Error (ERR_DROP,"CL_ParseStartSoundPacket: ent = %i", ent);

		channel &= 7;
	}
	else
	{
		ent = 0;
		channel = 0;
	}

	if (flags & SND_POS)
	{	// positioned in space
		MSG_ReadPos (&net_message, pos_v);
 
		pos = pos_v;
	}
	else	// use entity number
		pos = NULL;

	if (!cl.sound_precache[sound_num])
		return;

	S_StartSound (pos, ent, channel, cl.sound_precache[sound_num], volume, attenuation, ofs);
}       


/*
=====================
CL_ParseChunkDownload

KP-PORT: retail 0x4103B0.
  short size
    0  -> long chunk          (server asks for that chunk to be re-requested)
   -1  -> byte                ("Server does not have this file.")
   >0  -> long filesize, long request id, long chunk, then <size> bytes
=====================
*/
void CL_ParseChunkDownload (void)
{
	int		size, total, id, chunk, skip, i, len;
	byte	*data;
	char	name[MAX_OSPATH];

	size = MSG_ReadShort (&net_message);
	if (size == 0)
	{
		chunk = MSG_ReadLong (&net_message);
		if (kp_dl_reqtime && chunk >= 0 && chunk < kp_dl_numchunks)
			kp_dl_reqtime[chunk] = 0;
		return;
	}
	if (size == -1)
	{
		MSG_ReadByte (&net_message);
		Com_Printf ("Server does not have this file: %s\n", cls.downloadname);
		KP_AddMissing (cls.downloadname);
		KP_FreeChunks ();
		if (cls.download)
		{
			fclose (cls.download);
			cls.download = NULL;
		}
		CL_RequestNextDownload ();
		return;
	}

	total = MSG_ReadLong (&net_message);
	id = MSG_ReadLong (&net_message);
	chunk = MSG_ReadLong (&net_message);
	if (size < 0 || size > 1024 || net_message.readcount + size > net_message.cursize)
		Com_Error (ERR_DROP, "CL_ParseChunkDownload: bad chunk size %i", size);
	data = net_message.data + net_message.readcount;
	net_message.readcount += size;

	if (id != kp_dl_id || total <= 0)
		return;		// a stale reply to an earlier request

	if (!kp_dl_have)
	{
		// first chunk of this file
		skip = kp_dl_resume;
		if (chunk == 0)
			skip = 0;	// the server started over
		kp_dl_numchunks = (total + 1023) / 1024;
		if (skip > kp_dl_numchunks)
			skip = 0;
		kp_dl_have = malloc (kp_dl_numchunks);
		kp_dl_reqtime = malloc (kp_dl_numchunks * sizeof(int));
		kp_dl_data = malloc (total);
		if (!kp_dl_have || !kp_dl_reqtime || !kp_dl_data)
			Com_Error (ERR_DROP, "CL_ParseChunkDownload: out of memory for %i bytes", total);
		memset (kp_dl_have, 0, kp_dl_numchunks);
		memset (kp_dl_reqtime, 0, kp_dl_numchunks * sizeof(int));
		memset (kp_dl_data, 0, total);
		kp_dl_received = skip;
		kp_dl_written = skip - 1;
		for (i = 0; i < skip; i++)
			kp_dl_have[i] = 1;
		if (chunk >= 0 && chunk < kp_dl_numchunks)
			kp_dl_reqtime[chunk] = cls.realtime;	// the reply to download5
		if (cls.download && !skip)
			fseek (cls.download, 0, SEEK_SET);
	}

	if (!cls.download)
	{
		CL_DownloadFileName (name, sizeof(name), cls.downloadtempname);
		FS_CreatePath (name);
		cls.download = fopen (name, "wb");
		if (!cls.download)
		{
			Com_Printf ("Failed to open %s\n", cls.downloadtempname);
			KP_FreeChunks ();
			CL_RequestNextDownload ();
			return;
		}
	}

	if (chunk < 0 || chunk >= kp_dl_numchunks)
		Com_DPrintf ("Bad chunk received (%d), ignoring.\n", chunk);
	else if (kp_dl_have[chunk])
		Com_DPrintf ("Duplicate chunk received (%d), ignoring.\n", chunk);
	else if (kp_dl_reqtime[chunk])
	{
		Com_DPrintf ("Chunk received: %d\n", chunk);
		if (chunk * 1024 + size > total)
			size = total - chunk * 1024;
		memcpy (kp_dl_data + chunk * 1024, data, size);
		kp_dl_received++;
		kp_dl_have[chunk] = 1;
		if (KP_ChunkContiguous (chunk))
		{
			fwrite (kp_dl_data + (kp_dl_written + 1) * 1024, 1,
				(chunk - kp_dl_written - 1) * 1024 + size, cls.download);
			kp_dl_written = chunk;
		}
	}
	else
		Com_DPrintf ("Chunk received without a request (%d), ignoring.\n", chunk);

	if (kp_dl_received < kp_dl_numchunks)
	{
		cls.downloadpercent = (int)((float)kp_dl_received / kp_dl_numchunks * 100.0f);
		return;
	}

	// everything is here: flush the rest and rename
	if (kp_dl_written < kp_dl_numchunks - 1)
	{
		len = total - (kp_dl_written + 1) * 1024;
		fwrite (kp_dl_data + (kp_dl_written + 1) * 1024, 1, len, cls.download);
	}
	KP_FreeChunks ();
	fclose (cls.download);
	{
		char	oldn[MAX_OSPATH];
		char	newn[MAX_OSPATH];

		CL_DownloadFileName (oldn, sizeof(oldn), cls.downloadtempname);
		CL_DownloadFileName (newn, sizeof(newn), cls.downloadname);
		if (rename (oldn, newn))
			Com_Printf ("failed to rename.\n");
	}
	cls.download = NULL;
	cls.downloadpercent = 0;
	kp_dl_id = -1;

	CL_RequestNextDownload ();
}


void SHOWNET(char *s)
{
	if (cl_shownet->value>=2)
		Com_Printf ("%3i:%s\n", net_message.readcount-1, s);
}

/*
=====================
CL_ParseServerMessage
=====================
*/
void CL_ParseServerMessage (void)
{
	int			cmd;
	char		*s;
	int			i;

//
// if recording demos, copy the message out
//
	if (cl_shownet->value == 1)
		Com_Printf ("%i ",net_message.cursize);
	else if (cl_shownet->value >= 2)
		Com_Printf ("------------------\n");


//
// parse the message
//
	while (1)
	{
		if (net_message.readcount > net_message.cursize)
		{
			Com_Error (ERR_DROP,"CL_ParseServerMessage: Bad server message");
			break;
		}

		cmd = MSG_ReadByte (&net_message);

		if (cmd == -1)
		{
			SHOWNET("END OF MESSAGE");
			break;
		}

		if (cl_shownet->value>=2)
		{
			if (!svc_strings[cmd])
				Com_Printf ("%3i:BAD CMD %i\n", net_message.readcount-1,cmd);
			else
				SHOWNET(svc_strings[cmd]);
		}

	
	// other commands
		switch (cmd)
		{
		default:
			Com_Error (ERR_DROP,"CL_ParseServerMessage: Illegible server message\n");
			break;
			
		case svc_nop:
//			Com_Printf ("svc_nop\n");
			break;
			
		case svc_disconnect:
			Com_Error (ERR_DISCONNECT,"Server disconnected\n");
			break;

		case svc_reconnect:
			Com_Printf ("Server disconnected, reconnecting\n");
			if (cls.download) {
				//ZOID, close download
				fclose (cls.download);
				cls.download = NULL;
			}
			cls.state = ca_connecting;
			cls.connect_time = -99999;	// CL_CheckForResend() will fire immediately
			break;

		case svc_print:
			i = MSG_ReadByte (&net_message);
			if (i == PRINT_CHAT)
			{
				S_StartLocalSound ("misc/talk.wav");
				con.ormask = 128;
			}
			Com_Printf ("%s", MSG_ReadString (&net_message));
			con.ormask = 0;
			break;
			
		case svc_centerprint:
			SCR_CenterPrint (MSG_ReadString (&net_message));
			break;
			
		case svc_stufftext:
			s = MSG_ReadString (&net_message);
			Com_DPrintf ("stufftext: %s\n", s);
			Cbuf_AddText (s);
			break;
			
		case svc_serverdata:
			Cbuf_Execute ();		// make sure any stuffed commands are done
			CL_ParseServerData ();
			break;
			
		case svc_configstring:
			CL_ParseConfigString ();
			break;
			
		case svc_sound:
			CL_ParseStartSoundPacket();
			break;
			
		case svc_spawnbaseline:
			CL_ParseBaseline ();
			break;

		case svc_temp_entity:
			CL_ParseTEnt ();
			break;

		case svc_muzzleflash:
			CL_ParseMuzzleFlash ();
			break;

		case svc_muzzleflash2:
			CL_ParseMuzzleFlash2 ();
			break;

		case svc_muzzleflash3:
			CL_ParseMuzzleFlash3 ();	// KP-PORT: retail 0x407F90, ricochet sounds
			break;

		case svc_hud:
			// Kingpin: game toggles the HUD mode (cycles 0-2)
			if (scr_hud)
			{
				Cvar_SetValue ("scr_hud", scr_hud->value + 1);
				if (scr_hud->value > 2)
					Cvar_SetValue ("scr_hud", 0);
			}
			break;

		case svc_sp_configstrings:
			// Kingpin: SP listen server sends the configstrings blob
			// pointer directly (retail sub_411FC0). LOOPBACK ONLY.
			{
				void	*ptr = (void *)MSG_ReadLong (&net_message);
				int		i;

				if (Com_ServerState ())
				{
					memcpy (cl.configstrings, ptr, MAX_CONFIGSTRINGS * MAX_QPATH);
					for (i = 0; i < MAX_CONFIGSTRINGS; i++)
					{
						if (cl.configstrings[i][0])
							CL_ParseConfigString_part0 (cl.configstrings[i], i);
					}
				}
			}
			break;

		case svc_chunkdownload:
			CL_ParseChunkDownload ();
			break;

		case svc_download:
			CL_ParseDownload ();
			break;

		case svc_frame:
			CL_ParseFrame ();
			break;

		case svc_inventory:
			CL_ParseInventory ();
			break;

		case svc_layout:
			s = MSG_ReadString (&net_message);
			strncpy (cl.layout, s, sizeof(cl.layout)-1);
			break;

		case svc_playerinfo:
		case svc_packetentities:
		case svc_deltapacketentities:
			Com_Error (ERR_DROP, "Out of place frame data");
			break;
		}
	}

	CL_AddNetgraph ();

	//
	// we don't know if it is ok to save a demo message until
	// after we have parsed the frame
	//
	if (cls.demorecording && !cls.demowaiting)
		CL_WriteDemoMessage ();

}


