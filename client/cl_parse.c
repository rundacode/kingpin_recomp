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
#include "miniz/miniz_tinfl.h"	// PATCH: raw deflate (cl_inflate.c)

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
	// PATCH (community patch v1.21p12, 0x0040FD1E -> P:sub_1100DD09): player
	// and actor models always go to main; with download_main (default 1)
	// maps, textures, skies and sounds too, so they are shared by all mods.
	// hires/ files follow the file they replace.
	extern cvar_t	*download_main;
	char	*v = fn;
	qboolean	tomain;

	if (!strncmp (v, "hires/", 6))
		v += 6;
	tomain = !strncmp (v, "players/", 8) || !strncmp (v, "models/actors/", 14)
		|| (download_main && download_main->value
			&& (!strncmp (v, "maps/", 5) || !strncmp (v, "textures/", 9)
				|| !strncmp (v, "env/", 4) || !strncmp (v, "sound/", 6)));
	if (tomain)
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
static char	kp_dl_requested[100][MAX_QPATH];	// PATCH: requested this map
static int	kp_dl_requested_count;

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

// PATCH (community patch v1.21p12, svc 26 in P:sub_11015A37): kpded2 block
// download state -- 1366-byte blocks of the (optionally deflated) stream
#define KX_BLOCK	1366
static byte		*kx_have;
static int		*kx_reqtime;
static byte		*kx_data;
static int		kx_num;			// blocks
static int		kx_stream;		// stream bytes
static int		kx_next;		// next block to consume
static int		kx_filesize;	// the file's real size
static int		kx_piece;		// next 1 KB piece handed to KP_HandleChunk
static qboolean	kx_compressed;
static tinfl_decompressor	kx_inf;
static byte		*kx_dict;		// TINFL_LZ_DICT_SIZE ring
static int		kx_dictofs;
static byte		kx_out[1024];
static int		kx_outlen;
static int		kx_rtt;			// request -> block time + 50 ms, the re-request timeout

static void KX_Free (void)
{
	if (kx_have)
		free (kx_have);
	if (kx_reqtime)
		free (kx_reqtime);
	if (kx_data)
		free (kx_data);
	if (kx_dict)
		free (kx_dict);
	kx_have = NULL;
	kx_reqtime = NULL;
	kx_data = NULL;
	kx_dict = NULL;
	kx_num = 0;
}

static void KP_FreeChunks (void)
{
	KX_Free ();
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
	return cls.download && (kp_dl_have || kx_have);
}

/*
===============
KP_ChunkRequests

PATCH (community patch v1.21p12, CL_SendCmd 0x0040C710 -> P:sub_1100DDE8):
"faster downloading". Every 4000/rate ms (rate in KB/s: adaptive, starting
at 100, capped by download_rate and the server's "\177p dlr" limit) up to 4
missing chunks (3 blocks of a kpded2 block download, in one command) are
requested; a request is repeated after the measured round trip (2 s before
the first answer). The rate rises while under 10% of the requests are
repeats and drops otherwise. Returns the length of the message written to
buf (clc_stringcmd "nextdl2 ..."), 0 when nothing is due.
===============
*/
int KP_ChunkRequests (byte *buf, int bufsize)
{
	extern cvar_t	*download_rate;
	extern int		cl_dlmaxrate;
	extern qboolean	cl_dllastchunk;
	static float	dlrate = 100;
	static float	acc;
	static int		lastcall;
	static int		reqs, rereqs, slowstart = -1;
	int				now = cls.realtime;
	float			interval;
	byte			*have;
	int				*reqtime;
	int				n, i, count, scanned, timeout, len, limit;
	qboolean		xmode = kx_have != NULL;

	if (download_rate->value > 0 && dlrate > download_rate->value)
		dlrate = download_rate->value;
	if (cl_dlmaxrate > 0 && dlrate > cl_dlmaxrate)
		dlrate = cl_dlmaxrate;
	if (dlrate < 1)
		dlrate = 1;

	acc += now - lastcall;
	lastcall = now;
	interval = 4000 / dlrate;
	if (acc < interval)
		return 0;
	acc -= interval;
	if (acc >= interval)
		acc = 0;

	if (xmode)
	{
		have = kx_have;
		reqtime = kx_reqtime;
		n = kx_num;
	}
	else
	{
		have = kp_dl_have;
		reqtime = kp_dl_reqtime;
		n = kp_dl_numchunks;
	}
	if (!have)
		return 0;

	timeout = kx_rtt ? kx_rtt : 2000;
	limit = (int)dlrate;
	len = 0;
	count = scanned = 0;
	for (i = 0; i < n; i++)
	{
		if (have[i])
			continue;
		if (!reqtime[i] || now - reqtime[i] >= timeout)
		{
			char	req[32];

			if (i == n - 1 && scanned && !cl_dllastchunk)
				break;	// the short last chunk only when the rest has come
			reqs++;
			if (reqtime[i])
				rereqs++;
			if (xmode && count)
			{
				Com_sprintf (req, sizeof(req), " %i", i);
				if (len + (int)strlen (req) + 1 > bufsize)
					break;
				Q_strlcpy ((char *)buf + len - 1, req, bufsize - len + 1);	// over the terminator
				len += strlen (req);
			}
			else
			{
				Com_sprintf (req, sizeof(req), "nextdl2 %i", i);
				if (len + (int)strlen (req) + 2 > bufsize)
					break;
				buf[len] = clc_stringcmd;
				Q_strlcpy ((char *)buf + len + 1, req, bufsize - len - 1);
				len += strlen (req) + 2;
			}
			reqtime[i] = now;
			if (++count == (xmode ? 3 : 4))
				break;
		}
		if (++scanned > limit)
			break;
	}

	// adapt the rate to the share of repeated requests
	if (reqs > limit || (rereqs >= 20 && rereqs > reqs / 10))
	{
		float	ratio = reqs ? (float)rereqs / reqs : 0;

		if (ratio < 0.1f)
		{
			if (ratio >= 0.05f || (slowstart >= 0 && ++slowstart < 5))
				dlrate = dlrate >= 400 ? dlrate * 1.025f : dlrate + 10;
			else
				dlrate *= 1.5f;
		}
		else
		{
			float	cut = slowstart <= 0 ? 0.2f : 0.1f;

			if (ratio > cut)
				ratio = cut;
			dlrate *= 1 - ratio;
			if (dlrate < 60)
				dlrate = 60;
			slowstart = 0;
		}
		reqs = rereqs = 0;
	}
	return len;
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

static void KP_AbortDownload (qboolean silent);

static void KP_AddMissing (char *name)
{
	int		i;

	for (i = 0; i < kp_dl_missing_count; i++)
		if (!strcmp (kp_dl_missing_names[i], name))
			return;
	if (kp_dl_missing_count < 256)
	{
		Q_strncpyz (kp_dl_missing_names[kp_dl_missing_count], name, sizeof(kp_dl_missing_names[0]));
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

	// PATCH (community patch v1.21p12, P:0x1100DBC8; also Yamagi 8.30): never
	// download program files -- treat .dll/.exe as present
	{
		int		len = strlen (filename);

		if (len > 4 && (!Q_stricmp (filename + len - 4, ".dll") || !Q_stricmp (filename + len - 4, ".exe")))
			return true;
	}

	// PATCH (community patch v1.21p12, P:0x1100DBC8): a file in the root of
	// the game directory (a mod's PAK) counts only when it is in the mod's
	// own directory, and is never fetched for main; hires/ files are
	// skipped with r_hires 0
	if (!strchr (filename, '/'))
	{
		char	*game = Cvar_VariableString ("game");

		if (!game[0])
			return true;
		fp = Q_fopen (va("%s/%s", FS_Gamedir (), filename), "rb");
		if (fp)
		{
			fclose (fp);
			return true;
		}
	}
	else
	{
		if (!strncmp (filename, "hires/", 6) && !Cvar_VariableValue ("r_hires"))
			return true;

		if (FS_LoadFile (filename, NULL) != -1)
		{	// it exists, no need to download
			return true;
		}
	}

	// Kingpin: retail ships .tga while BSPs reference .wal/.pcx ???
	// satisfy the check with the .tga variant instead of downloading
	{
		int		len = strlen (filename);

		if (len > 4 && len < sizeof(altname) && (!strcmp (filename + len - 4, ".wal") || !strcmp (filename + len - 4, ".pcx")))
		{
			Q_strlcpy (altname, filename, sizeof(altname));
			Q_strlcpy (altname + len - 4, ".tga", sizeof(altname) - (len - 4));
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

	// PATCH (community patch v1.21p12, P:0x1100DBC8): fix for "a missing file
	// is requested many times" -- each file at most once per map
	for (i = 0; i < kp_dl_requested_count; i++)
	{
		if (!strcmp (kp_dl_requested[i], filename))
			return true;
	}
	if (kp_dl_requested_count < 100)
	{
		Q_strncpyz (kp_dl_requested[kp_dl_requested_count], filename, sizeof(kp_dl_requested[0]));
		kp_dl_requested_count++;
	}
	kx_rtt = 0;

	Q_strlcpy (cls.downloadname, filename, sizeof(cls.downloadname));
	KP_FreeChunks ();

	// download to a temp name, and only rename
	// to the real name when done, so if interrupted
	// a runt file wont be left
	// KP-PORT: retail 0x40FD70 -- servers advertising a version above
	// 119 (CS_SERVER_VERSION) get the chunked "download5" request and the
	// temp file is .tm2, older servers get Q2's "download" and .tmp
	COM_StripExtension (cls.downloadname, cls.downloadtempname);
	Q_strlcat (cls.downloadtempname, KP_ChunkServer () ? ".tm2" : ".tmp", sizeof(cls.downloadtempname));

//ZOID
	// check to see if we already have a tmp for this file, if so, try to resume
	// open the file if not opened yet
	CL_DownloadFileName(name, sizeof(name), cls.downloadtempname);

	// PATCH (community patch v1.21p12, 0x0040FF22): "no empty directories
	// created" -- the path is created when data arrives (the "wb" opens
	// below), not for every file we merely ask for
	fp = Q_fopen (name, "r+b");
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

	Q_strlcpy (cls.downloadname, filename, sizeof(cls.downloadname));
	Com_Printf ("Requesting Download: %s\n", cls.downloadname);	// retail 0x4100D0

	// download to a temp name, and only rename
	// to the real name when done, so if interrupted
	// a runt file wont be left
	COM_StripExtension (cls.downloadname, cls.downloadtempname);
	Q_strlcat (cls.downloadtempname, ".tmp", sizeof(cls.downloadtempname));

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
	// PATCH (0x00410866 / 0x0041086E): any negative size means "no file"
	// (retail: -1 only); only -1 says so (-2 is a failed kpded2 download)
	if (size < 0)
	{
		KP_AbortDownload (size != -1);
		return;
	}

	// open the file if not opened yet
	if (!cls.download)
	{
		CL_DownloadFileName(name, sizeof(name), cls.downloadtempname);

		FS_CreatePath (name);

		cls.download = Q_fopen (name, "wb");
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
	kp_dl_requested_count = 0;	// PATCH (P:0x11015417): a new map, a new request list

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
	Q_strncpyz (cl.gamedir, str, sizeof(cl.gamedir));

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

	Q_strncpyz (ci->cinfo, s, sizeof(ci->cinfo));

	// isolate the player's name
	Q_strncpyz (ci->name, s, sizeof(ci->name));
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
	Q_strlcat (code, "p1", sizeof(code));
	re.RegisterPainSkins (mod, code);
	code[len] = 0;
	Q_strlcat (code, "p2", sizeof(code));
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

	Q_strncpyz (olds, cl.configstrings[i], sizeof(olds));

	Q_strlcpy (cl.configstrings[i], s, CS_SPACE(cl.configstrings, i));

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
		Q_sscanf (s, "%f %f %f %f %f %f %i %i",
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
	Q_sscanf (s, "%i %i %f %f %f %f", &style, &type, &x, &y, &z, &radius);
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
static void KP_AbortDownload (qboolean silent)
{
	if (!silent)
		Com_Printf ("Server does not have this file: %s\n", cls.downloadname);
	KP_AddMissing (cls.downloadname);
	KP_FreeChunks ();
	if (cls.download)
	{
		fclose (cls.download);
		cls.download = NULL;
	}
	CL_RequestNextDownload ();
}

/*
===============
KP_HandleChunk

One 1 KB chunk of a chunked download (svc_chunkdownload, or a piece of a
kpded2 block download)
===============
*/
static void KP_HandleChunk (int size, int total, int id, int chunk, byte *data)
{
	int		skip, i, len;
	char	name[MAX_OSPATH];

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
		cls.download = Q_fopen (name, "wb");
		if (!cls.download)
		{
			Com_Printf ("Failed to open %s\n", cls.downloadtempname);
			KP_FreeChunks ();
			CL_RequestNextDownload ();
			return;
		}
	}

	// PATCH (community patch v1.21p12, 0x00410634): a chunk that was not
	// (or no longer) requested is kept too ("out-of-order download recovery")
	if (chunk < 0 || chunk >= kp_dl_numchunks)
		Com_DPrintf ("Bad chunk received (%d), ignoring.\n", chunk);
	else if (kp_dl_have[chunk])
		Com_DPrintf ("Duplicate chunk received (%d), ignoring.\n", chunk);
	else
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

void CL_ParseChunkDownload (void)
{
	int		size, total, id, chunk;
	byte	*data;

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
		KP_AbortDownload (false);
		return;
	}

	total = MSG_ReadLong (&net_message);
	id = MSG_ReadLong (&net_message);
	chunk = MSG_ReadLong (&net_message);
	if (size < 0 || size > 1024 || net_message.readcount + size > net_message.cursize)
		Com_Error (ERR_DROP, "CL_ParseChunkDownload: bad chunk size %i", size);
	data = net_message.data + net_message.readcount;
	net_message.readcount += size;

	KP_HandleChunk (size, total, id, chunk, data);
}

/*
===============
KX_Emit / KX_Feed

The consumed stream (inflated if compressed) is cut into the 1 KB chunks of
the ordinary chunked download
===============
*/
static qboolean KX_Emit (byte *data, int len, qboolean last)
{
	while (len > 0 || (last && kx_outlen))
	{
		int	n = 1024 - kx_outlen;

		if (n > len)
			n = len;
		memcpy (kx_out + kx_outlen, data, n);
		kx_outlen += n;
		data += n;
		len -= n;
		if (kx_outlen == 1024 || (last && !len && kx_outlen))
		{
			int	piece = kx_piece++;
			int	outlen = kx_outlen;

			kx_outlen = 0;
			KP_HandleChunk (outlen, kx_filesize, kp_dl_id, piece, kx_out);
			if (!kx_have)
				return false;	// the download ended (done, or failed)
		}
	}
	return true;
}

static qboolean KX_Feed (byte *in, int len, qboolean last)
{
	if (!kx_compressed)
		return KX_Emit (in, len, last);

	while (1)
	{
		size_t			in_bytes = len;
		size_t			out_bytes = TINFL_LZ_DICT_SIZE - kx_dictofs;
		tinfl_status	status;

		status = tinfl_decompress (&kx_inf, in, &in_bytes, kx_dict, kx_dict + kx_dictofs,
			&out_bytes, last ? 0 : TINFL_FLAG_HAS_MORE_INPUT);
		in += in_bytes;
		len -= (int)in_bytes;
		if (status < 0)
		{
			Com_Printf ("Download decompression error (%d)\n", (int)status);
			KP_AbortDownload (true);
			return false;
		}
		if (out_bytes && !KX_Emit (kx_dict + kx_dictofs, (int)out_bytes, false))
			return false;
		kx_dictofs = (kx_dictofs + (int)out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
		if (status == TINFL_STATUS_DONE)
			return KX_Emit (NULL, 0, true);
		if (status == TINFL_STATUS_NEEDS_MORE_INPUT && !len)
		{
			if (last)
			{
				Com_Printf ("Download decompression error (truncated)\n");
				KP_AbortDownload (true);
				return false;
			}
			return true;
		}
	}
}

/*
===============
CL_ParseXDownload

PATCH (community patch v1.21p12, svc 26 in P:sub_11015A37): kpded2's block
download for patched clients. [short] size, [long] id, [long] block; a
block <= 0 is the header, -(resume offset in KB), followed by [long] stream
size and [long] real file size (non-zero: the stream is raw-deflated). The
blocks are 1366 bytes, requested by index with "nextdl2 a b c" and used in
order.
===============
*/
static void CL_ParseXDownload (void)
{
	int		size, id, block, stream = 0, realsize = 0;
	byte	*data;

	size = MSG_ReadShort (&net_message);
	id = MSG_ReadLong (&net_message);
	block = MSG_ReadLong (&net_message);
	if (block <= 0)
	{
		stream = MSG_ReadLong (&net_message);
		realsize = MSG_ReadLong (&net_message);
	}
	if (size < 0 || size > KX_BLOCK || net_message.readcount + size > net_message.cursize)
		Com_Error (ERR_DROP, "CL_ParseXDownload: bad block size %i", size);
	data = net_message.data + net_message.readcount;
	net_message.readcount += size;

	if (id != kp_dl_id || !cls.downloadname[0])
		return;

	if (block <= 0)
	{
		if (!kx_have)
		{
			if (realsize)
			{
				kx_compressed = true;
				kx_filesize = realsize;
			}
			else
			{
				kx_compressed = false;
				kx_filesize = stream;
				stream += block << 10;	// the part after the resume offset
			}
			if (stream <= 0 || kx_filesize <= 0)
				return;
			kx_stream = stream;
			kx_piece = -block;
			kx_num = (stream + KX_BLOCK - 1) / KX_BLOCK;
			kx_have = calloc (kx_num, 1);
			kx_reqtime = calloc (kx_num, sizeof(int));
			kx_data = malloc (kx_num * KX_BLOCK);
			kx_dict = kx_compressed ? malloc (TINFL_LZ_DICT_SIZE) : NULL;
			if (!kx_have || !kx_reqtime || !kx_data || (kx_compressed && !kx_dict))
				Com_Error (ERR_DROP, "CL_ParseXDownload: out of memory");
			if (cl_shownet->value >= 1)
				Com_Printf ("svc_xdownload: %i bytes%s, %i blocks\n", stream,
					kx_compressed ? " compressed" : "", kx_num);
			kx_next = 0;
			kx_outlen = 0;
			kx_dictofs = 0;
			tinfl_init (&kx_inf);
		}
		block = 0;
	}

	if (!kx_have || block >= kx_num || kx_have[block])
		return;
	kx_have[block] = 1;
	if (kx_reqtime[block])
		kx_rtt = cls.realtime - kx_reqtime[block] + 50;
	memcpy (kx_data + block * KX_BLOCK, data, size);

	// use every block that is now in order
	while (kx_have && kx_next < kx_num && kx_have[kx_next])
	{
		int			b = kx_next++;
		qboolean	last = kx_next == kx_num;
		int			len = last ? kx_stream - b * KX_BLOCK : KX_BLOCK;

		if (!KX_Feed (kx_data + b * KX_BLOCK, len, last))
			break;
	}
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
/*
=====================
CL_ParseCompressed

PATCH (community patch v1.21p12, svc 25 in P:sub_11015A37): a kpded2 server
compresses big messages for patched clients -- [short] length, then that
many bytes of raw deflate data holding ordinary server commands, parsed
here as a message of their own
=====================
*/
static int	cl_nestedmsg;

// after an error inside a decompressed message (Com_Error longjmps out of
// CL_ParseCompressed) the real message buffer is put back
void CL_ResetNestedMessage (void)
{
	extern byte	net_message_buffer[];

	if (!cl_nestedmsg)
		return;
	cl_nestedmsg = 0;
	net_message.data = net_message_buffer;
	net_message.maxsize = MAX_MSGLEN;
}

static void CL_ParseCompressed (void)
{
	static byte	out[8192];
	sizebuf_t	saved;
	int			len;
	size_t		outlen;

	len = MSG_ReadShort (&net_message);
	if (len <= 0 || net_message.readcount + len > net_message.cursize)
		Com_Error (ERR_DROP, "CL_ParseCompressed: bad length %i", len);
	if (cl_nestedmsg)
		Com_Error (ERR_DROP, "CL_ParseCompressed: nested compressed packet");

	outlen = tinfl_decompress_mem_to_mem (out, sizeof(out), net_message.data + net_message.readcount, len, 0);
	net_message.readcount += len;
	if (outlen == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED)
	{
		Com_Printf ("Packet decompression error\n");
		return;
	}

	if (cl_shownet->value >= 1)
		Com_Printf ("svc_cpacket: %i -> %i\n", len, (int)outlen);

	saved = net_message;
	net_message.data = out;
	net_message.cursize = (int)outlen;
	net_message.maxsize = sizeof(out);
	net_message.readcount = 0;
	cl_nestedmsg++;
	CL_ParseServerMessage ();
	cl_nestedmsg--;
	net_message = saved;
}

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
			// PATCH (community patch v1.21p12, P:0x11015403): ignored while a
			// demo is being played through the server (ss_demo), so demos that
			// span several maps keep playing
			if (Com_ServerState () == 4)
				break;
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
			// PATCH (community patch v1.21p12, P:sub_110108AB): bits 2+ of the
			// level byte are a print colour from the server (kpded2)
			{
				extern int	con_printclass;

				if ((i >> 2) >= 1 && (i >> 2) <= 7)
					con_printclass = (i >> 2) + 3;
				i &= 3;
			}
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
			{
				extern qboolean CL_DemoFilterStufftext (char *s);

				if (CL_DemoFilterStufftext (s))	// PATCH (community patch v1.21p12)
					Cbuf_AddText (s);
			}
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

		case svc_cpacket:
			CL_ParseCompressed ();
			break;

		case svc_xdownload:
			CL_ParseXDownload ();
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
			Q_strncpyz (cl.layout, s, sizeof(cl.layout));
			break;

		case svc_playerinfo:
		case svc_packetentities:
		case svc_deltapacketentities:
			Com_Error (ERR_DROP, "Out of place frame data");
			break;
		}
	}

	if (cl_nestedmsg)
		return;		// a decompressed part of the message (svc_cpacket)

	CL_AddNetgraph ();

	//
	// we don't know if it is ok to save a demo message until
	// after we have parsed the frame
	//
	// PATCH (community patch v1.21p12, 0x00412460 -> P:sub_11015351):
	// "downloads excluded from demos"
	if (cls.demorecording && !cls.demowaiting
		&& !(net_message.cursize > 8 && (net_message.data[8] == svc_download
			|| net_message.data[8] == svc_chunkdownload || net_message.data[8] == svc_xdownload)))
		CL_WriteDemoMessage ();

}


