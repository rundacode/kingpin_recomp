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
// cl_main.c  -- client main loop

#include "client.h"
#include <time.h>	// KP-PORT: CL_Time_f

cvar_t	*freelook;

cvar_t	*adr0;
cvar_t	*adr1;
cvar_t	*adr2;
cvar_t	*adr3;
cvar_t	*adr4;
cvar_t	*adr5;
cvar_t	*adr6;
cvar_t	*adr7;
cvar_t	*adr8;

cvar_t	*cl_stereo_separation;
cvar_t	*cl_stereo;

cvar_t	*rcon_client_password;
cvar_t	*rcon_address;

cvar_t	*cl_noskins;
cvar_t	*cl_autoskins;
cvar_t	*cl_footsteps;
cvar_t	*cl_timeout;
cvar_t	*cl_predict;
//cvar_t	*cl_minfps;
cvar_t	*cl_maxfps;
// PATCH (community patch v1.21p12): asynchronous frame cvars
cvar_t	*cl_async;		// render and tick decoupled (default 1)
cvar_t	*r_maxfps;		// render rate with cl_async, 0 = unlimited (default 120)
cvar_t	*cpusleep;		// sleep between frames (default 0)
cvar_t	*net_noidle;	// no reduced packet rate while idle (default 0)
extern cvar_t	*timescale;
int		cl_nextpacket;	// ms until CL_SendCmd wants to send (0 = none pending)

// PATCH (community patch v1.21p12): kpded2 protocol ("\177p" stufftexts)
int			cl_framemsec = 100;	// server frame interval ("\177p upd"), 100 = 10 Hz
int			cl_serverfps = 10;	// server frame rate ("\177p fps")
int			cl_dlmaxrate = 250;	// server's download rate limit, KB/s ("\177p dlr")
qboolean	cl_dllastchunk;		// "\177p dlr" flag: the last chunk may be asked for early
qboolean	pm_roundsnap;		// "\177p snp": the server rounds origins (pmove.c)
cvar_t		*net_compress;		// accept compressed packets (default 1)
cvar_t		*cl_updaterate;		// updates/sec wanted from a high-tickrate server (0 = all)
cvar_t		*cl_redownload;		// redownload automatically on a version error
cvar_t		*download_main;		// maps, textures, sounds, env download into main
cvar_t		*download_rate;		// download speed limit, KB/s (0 = none)

// PATCH (community patch v1.21p12): demo playback controls (CL_DemoControl)
float		cl_demospeed = 1;	// 0 = paused
qboolean	cl_demostep;		// one message, then pause
int			cl_demopaused;		// > 0: paused and caught up (effects frozen)
qboolean	cl_demorewinding;	// replaying up to the rewind target
int			cl_demomsgs;		// demo messages read since the client went active
int			cl_demowheel;		// WM_MOUSEWHEEL wParam during demo playback
qboolean	cl_demolook;		// left button held: free look in the demo
cvar_t		*cl_demowait;		// pause at the end of a demo (default 1)
static int	cl_demoanchor_msgs;	// the rewind anchor (after "precache")
static long	cl_demoanchor_ofs;
cvar_t	*cl_gun;
cvar_t	*hudtalk, *hudguys;		// KP-PORT: HUD talk/hire icon toggles
cvar_t	*r_lightflares;			// KP-PORT: light flare toggle (retail CL_InitLocal)

cvar_t	*cl_add_particles;
cvar_t	*cl_add_lights;
cvar_t	*cl_add_entities;
cvar_t	*cl_add_blend;

cvar_t	*cl_shownet;
cvar_t	*cl_showmiss;
cvar_t	*cl_showclamp;

cvar_t	*cl_paused;
cvar_t	*cl_loadpaused;		// KP-PORT (Yamagi): pause single player while connecting
qboolean	cl_paused_at_load;
cvar_t	*cl_timedemo;

cvar_t	*lookspring;
cvar_t	*lookstrafe;
cvar_t	*sensitivity;

cvar_t	*m_pitch;
cvar_t	*m_yaw;
cvar_t	*m_forward;
cvar_t	*m_side;

cvar_t	*cl_lightlevel;

//
// userinfo
//
cvar_t	*info_password;
cvar_t	*info_spectator;
cvar_t	*name;
cvar_t	*skin;
cvar_t	*ver;	// KP-PORT: see registration site below
cvar_t	*rate;
cvar_t	*fov;
cvar_t	*msg;
cvar_t	*hand;
cvar_t	*gender;
cvar_t	*gender_auto;

cvar_t	*cl_vwep;
cvar_t	*r_brightteam;			// PATCH: bright team skins (0 off, 1 fullbright, 2 150%)
cvar_t	*cl_gunalpha;			// PATCH: weapon transparency
cvar_t	*cl_dirlighting;		// PATCH: r_directional_lighting, for V_AddEntity
cvar_t	*r_testshell;			// KP-PORT test aid: colour shells (cl_ents.c)
cvar_t	*cl_rainfx;				// KP-PORT: unused retail droplet types (kp_stubs.c)

// Kingpin: parental lock
cvar_t	*cl_parental_lock;
cvar_t	*cl_parental_override;
cvar_t	*parental_password;				// KP-PORT
static char	cl_parental_password[256];	// registry password (retail parental_password_registry)

client_static_t	cls;
client_state_t	cl;

centity_t		cl_entities[MAX_EDICTS];

entity_state_t	cl_parse_entities[MAX_PARSE_ENTITIES];

// Kingpin: model directional light table (CS_JUNIORS configstrings)
model_dlight_t	cl_model_dlights[MAX_JUNIOR_STRINGS];
int				cl_num_model_dlights;

// Kingpin: light flare table (CS_LIGHTFLARES configstrings)
lightflare_t	cl_lightflares[MAX_LIGHTFLARES];
int				cl_num_lightflares;

extern	cvar_t *allow_download;
extern	cvar_t *allow_download_players;
extern	cvar_t *allow_download_models;
extern	cvar_t *allow_download_sounds;
extern	cvar_t *allow_download_maps;

//======================================================================


/*
====================
CL_WriteDemoMessage

Dumps the current net message, prefixed by the length
====================
*/
void CL_WriteDemoMessage (void)
{
	int		len, swlen;

	// the first eight bytes are just packet sequencing stuff
	len = net_message.cursize-8;
	swlen = LittleLong(len);
	fwrite (&swlen, 4, 1, cls.demofile);
	fwrite (net_message.data+8,	len, 1, cls.demofile);
}


/*
====================
CL_Stop_f

stop recording a demo
====================
*/
void CL_Stop_f (void)
{
	int		len;

	if (!cls.demorecording)
	{
		Com_Printf ("Not recording a demo.\n");
		return;
	}

// finish up
	len = -1;
	fwrite (&len, 4, 1, cls.demofile);
	fclose (cls.demofile);
	cls.demofile = NULL;
	cls.demorecording = false;
	Com_Printf ("Stopped demo.\n");
}

/*
====================
CL_Record_f

record <demoname>

Begins recording a demo from the current position
====================
*/
void CL_Record_f (void)
{
	char	name[MAX_OSPATH];
	char	buf_data[MAX_MSGLEN];
	sizebuf_t	buf;
	int		i;
	int		len;
	entity_state_t	*ent;
	entity_state_t	nullstate;

	if (Cmd_Argc() != 2)
	{
		Com_Printf ("record <demoname>\n");
		return;
	}

	if (cls.demorecording)
	{
		Com_Printf ("Already recording.\n");
		return;
	}

	if (cls.state != ca_active)
	{
		Com_Printf ("You must be in a level to record.\n");
		return;
	}

	//
	// open the demo file
	//
	Com_sprintf (name, sizeof(name), "%s/demos/%s.dm2", FS_Gamedir(), Cmd_Argv(1));

	Com_Printf ("recording to %s.\n", name);
	FS_CreatePath (name);
	cls.demofile = Q_fopen (name, "wb");
	if (!cls.demofile)
	{
		Com_Printf ("ERROR: couldn't open.\n");
		return;
	}
	cls.demorecording = true;

	// don't start saving messages until a non-delta compressed message is received
	cls.demowaiting = true;

	//
	// write out messages to hold the startup information
	//
	SZ_Init (&buf, buf_data, sizeof(buf_data));

	// send the serverdata
	MSG_WriteByte (&buf, svc_serverdata);
	MSG_WriteLong (&buf, PROTOCOL_VERSION);
	MSG_WriteLong (&buf, 0x10000 + cl.servercount);
	MSG_WriteByte (&buf, 1);	// demos are always attract loops
	MSG_WriteString (&buf, cl.gamedir);
	MSG_WriteShort (&buf, cl.playernum);

	MSG_WriteString (&buf, cl.configstrings[CS_NAME]);

	// PATCH (community patch v1.21p12, 0x0040CEA4 -> P:sub_11016AF6): a demo of
	// a high-tickrate server records its update rate
	if (cl_framemsec != 100)
	{
		MSG_WriteByte (&buf, svc_print);
		MSG_WriteByte (&buf, PRINT_LOW);
		MSG_WriteString (&buf, va("%d FPS recording\n", 1000 / cl_framemsec));
		MSG_WriteByte (&buf, svc_stufftext);
		MSG_WriteString (&buf, va("\177p upd %d 1\n", 1000 / cl_framemsec));
	}

	// configstrings
	for (i=0 ; i<MAX_CONFIGSTRINGS ; i++)
	{
		if (cl.configstrings[i][0])
		{
			if (buf.cursize + strlen (cl.configstrings[i]) + 32 > buf.maxsize)
			{	// write it out
				len = LittleLong (buf.cursize);
				fwrite (&len, 4, 1, cls.demofile);
				fwrite (buf.data, buf.cursize, 1, cls.demofile);
				buf.cursize = 0;
			}

			MSG_WriteByte (&buf, svc_configstring);
			MSG_WriteShort (&buf, i);
			MSG_WriteString (&buf, cl.configstrings[i]);
		}

	}

	// baselines
	memset (&nullstate, 0, sizeof(nullstate));
	for (i=0; i<MAX_EDICTS ; i++)
	{
		ent = &cl_entities[i].baseline;
		// PATCH (community patch v1.21p12, 0x0040CF5E): write every baseline
		// that has an entity number, not only those with a model, so
		// sound-only entities are in the demo -- "looping sounds are not
		// recorded in demos"
		if (!ent->number)
			continue;

		if (buf.cursize + 64 > buf.maxsize)
		{	// write it out
			len = LittleLong (buf.cursize);
			fwrite (&len, 4, 1, cls.demofile);
			fwrite (buf.data, buf.cursize, 1, cls.demofile);
			buf.cursize = 0;
		}

		MSG_WriteByte (&buf, svc_spawnbaseline);		
		// retail (0x40CD40) writes the baselines as for a version-100 client:
		// num_parts and model_parts in full, never the compact U_PART3MODEL
		MSG_WriteDeltaEntity (&nullstate, &cl_entities[i].baseline, &buf, true, true, false, 100);
	}

	MSG_WriteByte (&buf, svc_stufftext);
	MSG_WriteString (&buf, "precache\n");

	// write it to the demo file

	len = LittleLong (buf.cursize);
	fwrite (&len, 4, 1, cls.demofile);
	fwrite (buf.data, buf.cursize, 1, cls.demofile);

	// the rest of the demo file will be individual frames
}

//======================================================================

/*
===================
Cmd_ForwardToServer

adds the current command line as a clc_stringcmd to the client message.
things like godmode, noclip, etc, are commands directed to the server,
so when they are typed in at the console, they will need to be forwarded.
===================
*/
void Cmd_ForwardToServer (void)
{
	char	*cmd;

	cmd = Cmd_Argv(0);
	if (cls.state <= ca_connected || *cmd == '-' || *cmd == '+')
	{
		Com_Printf ("Unknown command \"%s\"\n", cmd);
		return;
	}

	MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
	SZ_Print (&cls.netchan.message, cmd);
	if (Cmd_Argc() > 1)
	{
		SZ_Print (&cls.netchan.message, " ");
		SZ_Print (&cls.netchan.message, Cmd_Args());
	}
}

void CL_Setenv_f( void )
{
	int argc = Cmd_Argc();

	if ( argc > 2 )
	{
		char buffer[1000];
		int i;

		Q_strlcpy( buffer, Cmd_Argv(1), sizeof(buffer) );
		Q_strlcat( buffer, "=", sizeof(buffer) );

		for ( i = 2; i < argc; i++ )
		{
			Q_strlcat( buffer, Cmd_Argv( i ), sizeof(buffer) );
			Q_strlcat( buffer, " ", sizeof(buffer) );
		}

		Q_putenv( buffer );
	}
	else if ( argc == 2 )
	{
		char env[1024];

		if ( Q_getenv( Cmd_Argv(1), env, sizeof(env) ) )
		{
			Com_Printf( "%s=%s\n", Cmd_Argv(1), env );
		}
		else
		{
			Com_Printf( "%s undefined\n", Cmd_Argv(1), env );
		}
	}
}


/*
==================
CL_ForwardToServer_f
==================
*/
void CL_ForwardToServer_f (void)
{
	if (cls.state != ca_connected && cls.state != ca_active)
		return;		// retail (0x40D230) says nothing
	
	// don't forward the first argument
	if (Cmd_Argc() > 1)
	{
		MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
		SZ_Print (&cls.netchan.message, Cmd_Args());
	}
}


/*
==================
CL_Pause_f
==================
*/
void CL_Pause_f (void)
{
	// never pause in multiplayer
	if (Cvar_VariableValue ("maxclients") > 1 || !Com_ServerState ())
	{
		Cvar_SetValue ("paused", 0);
		return;
	}

	Cvar_SetValue ("paused", !cl_paused->value);
}

/*
==================
CL_Quit_f
==================
*/
void CL_Quit_f (void)
{
	// KP-PORT: a retail listen server drops everyone with "ERROR:
	// NET_GetPacket: WSAECONNRESET" when a packet it sends comes back as
	// "port unreachable", and it keeps sending to a client that has just
	// disconnected until the client_t is freed (zombietime, 2 s). Retail
	// clients quitting do the same to it. So when leaving a remote server,
	// close the window and sound first and keep the socket open a little
	// longer than that before the process exits.
	qboolean	remote = cls.state >= ca_connected && !Com_ServerState ()
					&& cls.netchan.remote_address.type != NA_LOOPBACK;

	CL_Disconnect ();
	if (remote)
	{
		extern void	Sys_SleepMs (int ms);
		int			end;

		CL_Shutdown ();
		end = Sys_Milliseconds () + 2500;
		while (Sys_Milliseconds () < end)
			Sys_SleepMs (50);
	}
	Com_Quit ();
}

/*
================
CL_Drop

Called after an ERR_DROP was thrown
================
*/
void CL_Drop (void)
{
	if (cls.state == ca_uninitialized)
		return;
	if (cls.state == ca_disconnected)
		return;

	CL_Disconnect ();

	// drop loading plaque unless this is the initial game start
	if (cls.disable_servercount != -1)
		SCR_EndLoadingPlaque ();	// get rid of loading plaque
}


/*
=======================
CL_SendConnectPacket

We have gotten a challenge from the server, so try and
connect.
======================
*/
void CL_SendConnectPacket (void)
{
	netadr_t	adr;
	int		port;

	// PATCH (community patch v1.21p12, P:sub_11014778): per-connection reset
	cl_demospeed = 1;
	cl_demostep = false;
	cl_demopaused = 0;
	cl_demomsgs = 0;
	cl_demoanchor_msgs = 0;
	cl_demoanchor_ofs = 0;
	cl_demowheel = 0;
	cl_demolook = false;
	cl_framemsec = 100;
	cl_serverfps = 10;
	cl_dlmaxrate = 250;
	cl_dllastchunk = false;
	pm_roundsnap = Com_ServerState () != 0;
	if (cl_updaterate)
		cl_updaterate->modified = false;

	if (!NET_StringToAdr (cls.servername, &adr))
	{
		Com_Printf ("Bad server address\n");
		cls.connect_time = 0;
		return;
	}
	if (adr.port == 0)
		adr.port = BigShort (PORT_SERVER);

	port = Cvar_VariableValue ("qport");
	userinfo_modified = false;

	// PATCH (community patch v1.21p12, P:sub_11014778): " cmp=1" tells a
	// kpded2 server that compressed packets are welcome
	Netchan_OutOfBandPrint (NS_CLIENT, adr, "connect %i %i %i \"%s\"%s\n",
		PROTOCOL_VERSION, port, cls.challenge, Cvar_Userinfo(),
		net_compress->value ? " cmp=1" : "");
}

/*
=================
CL_CheckForResend

Resend a connect message if the last one has timed out
=================
*/
void CL_CheckForResend (void)
{
	netadr_t	adr;

	// if the local server is running and we aren't
	// then connect
	if (cls.state == ca_disconnected && Com_ServerState() )
	{
		cls.state = ca_connecting;
		Q_strncpyz (cls.servername, "localhost", sizeof(cls.servername));
		// we don't need a challenge on the localhost
		CL_SendConnectPacket ();
		return;
//		cls.connect_time = -99999;	// CL_CheckForResend() will fire immediately
	}

	// resend if we haven't gotten a reply yet
	if (cls.state != ca_connecting)
		return;

	if (cls.realtime - cls.connect_time < 3000)
		return;

	if (!NET_StringToAdr (cls.servername, &adr))
	{
		Com_Printf ("Bad server address\n");
		cls.state = ca_disconnected;
		return;
	}
	if (adr.port == 0)
		adr.port = BigShort (PORT_SERVER);

	cls.connect_time = cls.realtime;	// for retransmit requests

	Com_Printf ("Connecting to %s...\n", cls.servername);

	Netchan_OutOfBandPrint (NS_CLIENT, adr, "getchallenge\n");
}


/*
================
CL_Connect_f

================
*/
void CL_Connect_f (void)
{
	char	*server;

	if (Cmd_Argc() != 2)
	{
		Com_Printf ("usage: connect <server>\n");
		return;	
	}
	
	if (Com_ServerState ())
	{	// if running a local server, kill it and reissue
		SV_Shutdown (va("Server quit\n", msg), false);
	}
	else
	{
		CL_Disconnect ();
	}

	server = Cmd_Argv (1);

	NET_Config (true);		// allow remote

	CL_Disconnect ();

	cls.state = ca_connecting;
	Q_strncpyz (cls.servername, server, sizeof(cls.servername));
	cls.connect_time = -99999;	// CL_CheckForResend() will fire immediately
}


/*
=====================
CL_Rcon_f

  Send the rest of the command line over as
  an unconnected command.
=====================
*/
void CL_Rcon_f (void)
{
	char	message[1024];
	int		i;
	netadr_t	to;

	if (!rcon_client_password->string)
	{
		Com_Printf ("You must set 'rcon_password' before\n"
					"issuing an rcon command.\n");
		return;
	}

	message[0] = (char)255;
	message[1] = (char)255;
	message[2] = (char)255;
	message[3] = (char)255;
	message[4] = 0;

	NET_Config (true);		// allow remote

	Q_strlcat (message, "rcon ", sizeof(message));

	Q_strlcat (message, rcon_client_password->string, sizeof(message));
	Q_strlcat (message, " ", sizeof(message));

	for (i=1 ; i<Cmd_Argc() ; i++)
	{
		Q_strlcat (message, Cmd_Argv(i), sizeof(message));
		Q_strlcat (message, " ", sizeof(message));
	}

	if (cls.state >= ca_connected)
		to = cls.netchan.remote_address;
	else
	{
		if (!strlen(rcon_address->string))
		{
			Com_Printf ("You must either be connected,\n"
						"or set the 'rcon_address' cvar\n"
						"to issue rcon commands\n");

			return;
		}
		NET_StringToAdr (rcon_address->string, &to);
		if (to.port == 0)
			to.port = BigShort (PORT_SERVER);
	}
	
	NET_SendPacket (NS_CLIENT, strlen(message)+1, message, to);
}


/*
=====================
CL_ClearState

=====================
*/
void CL_ClearState (void)
{
	S_StopAllSounds ();
	CL_ClearEffects ();
	CL_ClearTEnts ();

// wipe the entire cl structure
	memset (&cl, 0, sizeof(cl));
	memset (&cl_entities, 0, sizeof(cl_entities));

	CL_ResetActorSkinRegistrations ();	// Kingpin: actor skin table resets with the models

	// KP-PORT: the lightflare and junior (model dlight) tables are
	// filled from CS_LIGHTFLARES / CS_JUNIORS configstrings, but their counts
	// only ever grow. A new map overwrites entries 0..n-1 and leaves everything
	// above n in place, so flares from the previous map kept being drawn at their
	// old coordinates -- glowing blobs hanging in rooms and on walls wherever the
	// two maps' coordinates happened to overlap (reported as "lights blasting
	// through the walls" after a level change; reproduced sr1 -> bar_sr). They
	// belong to the level, so clear them with the rest of the client state.
	memset (cl_lightflares, 0, sizeof(cl_lightflares));
	cl_num_lightflares = 0;
	memset (cl_model_dlights, 0, sizeof(cl_model_dlights));
	cl_num_model_dlights = 0;

	SZ_Clear (&cls.netchan.message);

}

/*
=====================
CL_Disconnect

Goes from a connected state to full screen console state
Sends a disconnect message to the server
This is also called on Com_Error, so it shouldn't cause any errors
=====================
*/
void CL_Disconnect (void)
{
	byte	final[32];

	if (cls.state == ca_disconnected)
		return;

	if (cl_timedemo && cl_timedemo->value)
	{
		int	time;
		
		time = Sys_Milliseconds () - cl.timedemo_start;
		if (time > 0)
			Com_Printf ("%i frames, %3.1f seconds: %3.1f fps\n", cl.timedemo_frames,
			time/1000.0, cl.timedemo_frames*1000.0 / time);
	}

	VectorClear (cl.refdef.blend);
	re.CinematicSetPalette(NULL);

	M_ForceMenuOff ();

	cls.connect_time = 0;

	SCR_StopCinematic ();

	if (cls.demorecording)
		CL_Stop_f ();

	// send a disconnect message to the server
	final[0] = clc_stringcmd;
	Q_strlcpy ((char *)final+1, "disconnect", sizeof(final)-1);
	Netchan_Transmit (&cls.netchan, strlen(final), final);
	Netchan_Transmit (&cls.netchan, strlen(final), final);
	Netchan_Transmit (&cls.netchan, strlen(final), final);

	CL_ClearState ();

	// stop download
	if (cls.download) {
		fclose(cls.download);
		cls.download = NULL;
	}

	cls.state = ca_disconnected;
}

void CL_Disconnect_f (void)
{
	Com_Error (ERR_DROP, "Disconnected from server");
}


/*
====================
CL_Packet_f

packet <destination> <contents>

Contents allows \n escape character
====================
*/
void CL_Packet_f (void)
{
	char	send[2048];
	int		i, l;
	char	*in, *out;
	netadr_t	adr;

	if (Cmd_Argc() != 3)
	{
		Com_Printf ("packet <destination> <contents>\n");
		return;
	}

	NET_Config (true);		// allow remote

	if (!NET_StringToAdr (Cmd_Argv(1), &adr))
	{
		Com_Printf ("Bad address\n");
		return;
	}
	if (!adr.port)
		adr.port = BigShort (PORT_SERVER);

	in = Cmd_Argv(2);
	out = send+4;
	send[0] = send[1] = send[2] = send[3] = (char)0xff;

	l = strlen (in);
	for (i=0 ; i<l ; i++)
	{
		if (in[i] == '\\' && in[i+1] == 'n')
		{
			*out++ = '\n';
			i++;
		}
		else
			*out++ = in[i];
	}
	*out = 0;

	NET_SendPacket (NS_CLIENT, out-send, send, adr);
}

/*
=================
CL_Changing_f

Just sent as a hint to the client that they should
drop to full console
=================
*/
void CL_Changing_f (void)
{
	//ZOID
	//if we are downloading, we don't change!  This so we don't suddenly stop downloading a map
	if (cls.download)
		return;

	SCR_BeginLoadingPlaque ();
	cls.state = ca_connected;	// not active anymore, but not disconnected
	Com_Printf ("\nChanging map...\n");
	// PATCH (community patch v1.21p12, P:sub_1100E1AF): send the keepalive
	// right away instead of up to a second later ("faster map loading")
	cls.netchan.last_sent -= 1001;
}


/*
=================
CL_Reconnect_f

The server is changing levels
=================
*/
void CL_Reconnect_f (void)
{
	//ZOID
	//if we are downloading, we don't change!  This so we don't suddenly stop downloading a map
	if (cls.download)
		return;

	S_StopAllSounds ();
	if (cls.state == ca_connected) {
		Com_Printf ("reconnecting...\n");
		cls.state = ca_connected;
		MSG_WriteChar (&cls.netchan.message, clc_stringcmd);
		MSG_WriteString (&cls.netchan.message, "new");		
		return;
	}

	if (*cls.servername) {
		if (cls.state >= ca_connected) {
			CL_Disconnect();
			cls.connect_time = cls.realtime - 1500;
		} else
			cls.connect_time = -99999; // fire immediately

		cls.state = ca_connecting;
		Com_Printf ("reconnecting...\n");
	}
}

/*
=================
CL_ParseStatusMessage

Handle a reply from a ping
=================
*/
void CL_ParseStatusMessage (void)
{
	char	*s;

	s = MSG_ReadString(&net_message);

	Com_Printf ("%s\n", s);
	M_AddToServerList (net_from, s);
}


/*
=================
CL_PingServers_f
=================
*/
void CL_PingServers_f (void)
{
	int			i;
	netadr_t	adr;
	char		name[32];
	char		*adrstring;
	cvar_t		*noudp;
	cvar_t		*noipx;

	M_PingReset ();			// PATCH (community patch v1.21p12, P:sub_11012735)
	NET_Config (true);		// allow remote

	// send a broadcast packet
	Com_Printf ("pinging broadcast...\n");

	noudp = Cvar_Get ("noudp", "0", CVAR_NOSET);
	if (!noudp->value)
	{
		adr.type = NA_BROADCAST;
		adr.port = BigShort(PORT_SERVER);
		Netchan_OutOfBandPrint (NS_CLIENT, adr, va("info %i", PROTOCOL_VERSION));
	}

	noipx = Cvar_Get ("noipx", "0", CVAR_NOSET);
	if (!noipx->value)
	{
		adr.type = NA_BROADCAST_IPX;
		adr.port = BigShort(PORT_SERVER);
		Netchan_OutOfBandPrint (NS_CLIENT, adr, va("info %i", PROTOCOL_VERSION));
	}

	// send a packet to each address book entry
	// PATCH (community patch v1.21p12, 0x0040DBF1): adr16..adr126 hold the
	// master server list
	for (i=0 ; i<127 ; i++)
	{
		Com_sprintf (name, sizeof(name), "adr%i", i);
		adrstring = Cvar_VariableString (name);
		if (!adrstring || !adrstring[0])
			continue;

		Com_Printf ("pinging %s...\n", adrstring);
		if (!NET_StringToAdr (adrstring, &adr))
		{
			Com_Printf ("Bad address: %s\n", adrstring);
			continue;
		}
		if (!adr.port)
			adr.port = BigShort(PORT_SERVER);
		M_PingAddress (adr, va("info %i", PROTOCOL_VERSION));	// PATCH (P:sub_1101274A)
	}
}


/*
=================
CL_Skins_f

Load or download any custom player skins and models
=================
*/
void CL_Skins_f (void)
{
	int		i;

	for (i=0 ; i<MAX_CLIENTS ; i++)
	{
		if (!cl.configstrings[CS_PLAYERSKINS+i][0])
			continue;
		Com_Printf ("client %i: %s\n", i, cl.configstrings[CS_PLAYERSKINS+i]); 
		SCR_UpdateScreen ();
		Sys_SendKeyEvents ();	// pump message loop
		CL_ParseClientinfo (i);
	}
}


/*
=================
CL_ConnectionlessPacket

Responses to broadcasts, etc
=================
*/
void CL_ConnectionlessPacket (void)
{
	char	*s;
	char	*c;
	
	MSG_BeginReading (&net_message);
	MSG_ReadLong (&net_message);	// skip the -1

	s = MSG_ReadStringLine (&net_message);

	Cmd_TokenizeString (s, false);

	c = Cmd_Argv(0);

	Com_Printf ("%s: %s\n", NET_AdrToString (net_from), c);

	// server connection
	if (!strcmp(c, "client_connect"))
	{
		if (cls.state == ca_connected)
		{
			Com_Printf ("Dup connect received.  Ignored.\n");
			return;
		}
		Netchan_Setup (NS_CLIENT, &cls.netchan, net_from, cls.quakePort);

		// KP-PORT (from Yamagi Quake II, cl_loadpaused): a local single player
		// game kept running while the client loaded the level (models,
		// sounds, images), so after loading a savegame or changing level the
		// monsters had a head start. Pause the game until the first frame
		// arrives. If it was already paused (loaded from the console while
		// paused), leave it that way.
		if (Com_ServerState () == 2 && Cvar_VariableValue ("maxclients") <= 1
			&& cl_loadpaused->value && !cl_paused->value)
		{
			cl_paused_at_load = true;
			Cvar_Set ("paused", "1");
		}

		MSG_WriteChar (&cls.netchan.message, clc_stringcmd);
		MSG_WriteString (&cls.netchan.message, "new");	
		cls.state = ca_connected;
		return;
	}

	// server responding to a status broadcast
	if (!strcmp(c, "info"))
	{
		CL_ParseStatusMessage ();
		return;
	}

	// remote command from gui front end
	if (!strcmp(c, "cmd"))
	{
		if (!NET_IsLocalAddress(net_from))
		{
			Com_Printf ("Command packet from remote host.  Ignored.\n");
			return;
		}
		Sys_AppActivate ();
		s = MSG_ReadString (&net_message);
		Cbuf_AddText (s);
		Cbuf_AddText ("\n");
		return;
	}
	// print command from somewhere
	if (!strcmp(c, "print"))
	{
		s = MSG_ReadString (&net_message);
		Com_Printf ("%s", s);
		return;
	}

	// ping from somewhere
	if (!strcmp(c, "ping"))
	{
		Netchan_OutOfBandPrint (NS_CLIENT, net_from, "ack");
		return;
	}

	// challenge from the server we are connecting to
	if (!strcmp(c, "challenge"))
	{
		// PATCH (community patch v1.21p12, P:sub_11015A0E): only while we are
		// actually connecting; a stray challenge must not restart a connection
		if (cls.state != ca_connecting)
			return;
		cls.challenge = atoi(Cmd_Argv(1));
		CL_SendConnectPacket ();
		return;
	}

	// echo request from server
	if (!strcmp(c, "echo"))
	{
		Netchan_OutOfBandPrint (NS_CLIENT, net_from, "%s", Cmd_Argv(1) );
		return;
	}

	Com_Printf ("Unknown command.\n");
}


/*
=================
CL_DumpPackets

A vain attempt to help bad TCP stacks that cause problems
when they overflow
=================
*/
void CL_DumpPackets (void)
{
	while (NET_GetPacket (NS_CLIENT, &net_from, &net_message))
	{
		Com_Printf ("dumnping a packet\n");
	}
}

/*
=================
CL_ReadPackets
=================
*/
void CL_ReadPackets (void)
{
	while (NET_GetPacket (NS_CLIENT, &net_from, &net_message))
	{
//	Com_Printf ("packet\n");
		//
		// remote command packet
		//
		if (*(int *)net_message.data == -1)
		{
			CL_ConnectionlessPacket ();
			continue;
		}

		if (cls.state == ca_disconnected || cls.state == ca_connecting)
			continue;		// dump it if not connected

		if (net_message.cursize < 8)
		{
			Com_Printf ("%s: Runt packet\n",NET_AdrToString(net_from));
			continue;
		}

		//
		// packet from server
		//
		if (!NET_CompareAdr (net_from, cls.netchan.remote_address))
		{
			Com_DPrintf ("%s:sequenced packet without connection\n"
				,NET_AdrToString(net_from));
			continue;
		}
		if (!Netchan_Process(&cls.netchan, &net_message))
			continue;		// wasn't accepted for some reason
		CL_ParseServerMessage ();
	}

	//
	// check timeout
	//
	if (cls.state >= ca_connected
	 && cls.realtime - cls.netchan.last_received > cl_timeout->value*1000)
	{
		if (++cl.timeoutcount > 5)	// timeoutcount saves debugger
		{
			Com_Printf ("\nServer connection timed out.\n");
			CL_Disconnect ();
			return;
		}
	}
	else
		cl.timeoutcount = 0;
	
}


//=============================================================================

/*
==============
CL_FixUpGender_f
==============
*/
void CL_FixUpGender(void)
{
	// KP-PORT: retail CL_SendCmd calls an empty function here
	return;
#if 0
	char *p;
	char sk[80];

	if (gender_auto->value) {

		if (gender->modified) {
			// was set directly, don't override the user
			gender->modified = false;
			return;
		}

		strncpy(sk, skin->string, sizeof(sk) - 1);
		if ((p = strchr(sk, '/')) != NULL)
			*p = 0;
		if (Q_stricmp(sk, "male") == 0 || Q_stricmp(sk, "cyborg") == 0)
			Cvar_Set ("gender", "male");
		else if (Q_stricmp(sk, "female") == 0 || Q_stricmp(sk, "crackhor") == 0)
			Cvar_Set ("gender", "female");
		else
			Cvar_Set ("gender", "none");
		gender->modified = false;
	}
#endif
}

/*
==============
CL_Userinfo_f
==============
*/
void CL_Userinfo_f (void)
{
	Com_Printf ("User info settings:\n");
	Info_Print (Cvar_Userinfo());
}

/*
=================
CL_Snd_Restart_f

Restart the sound subsystem so it can pick up
new parameters and flush all sounds
=================
*/
void CL_Snd_Restart_f (void)
{
	S_Shutdown ();
	S_Init ();
	CL_RegisterSounds ();
}

int precache_check; // for autodownload of precache items
int precache_spawncount;
int precache_tex;
int precache_model_skin;

byte *precache_model; // used for skin checking in alias models

#define PLAYER_MULT 14	// KP-PORT: retail 0x40E130

// ENV_CNT is map load, ENV_CNT+1 is first env map
#define ENV_CNT (CS_PLAYERSKINS + MAX_CLIENTS * PLAYER_MULT)
#define TEXTURE_CNT (ENV_CNT+13)


/*
=================
PATCH (community patch v1.21p12, P:sub_1100D4FC / P:sub_11015296 /
P:sub_1100ED3B): PAK and map (re)downloading. A kpded2 server lists a
mod's PAKs among the image configstrings ("pakN.pak"); missing ones are
downloaded before the map and mounted. When the local map differs from the
server's, or the server rejects the client with a client/version/download
error, "redownload" (automatic with cl_redownload 1) deletes the map or the
server's PAKs that were not just downloaded and reconnects.
=================
*/
static int	cl_redl_flags;		// bits 1-9: PAKs the server offers; 0x8000: a PAK
								// was downloaded; 0x10000: server error; 0x20000: map differs
static int	cl_redl_fresh;		// PAK bits downloaded for cl_redl_game
static char	cl_redl_game[MAX_QPATH];
static char	cl_redl_map[MAX_QPATH];
static int	cl_pakscan;			// image configstring being checked for PAKs

static void CL_StrCopy (char *dst, const char *src, int size)
{
	Q_strncpyz (dst, src, size);
}

qboolean CL_RedownloadPossible (void)
{
	if (!(cl_redl_flags & ~cl_redl_fresh))
		return false;
	cl_redl_flags |= 0x10000;
	return true;
}

void CL_ResetRedownload (void)	// a new serverdata
{
	cl_redl_flags = 0;
	cl_pakscan = 0;
}

static qboolean CL_CheckPaks (void)
{
	char	*game = Cvar_VariableString ("game");

	if (strcmp (cl_redl_game, game))
	{
		CL_StrCopy (cl_redl_game, game, sizeof(cl_redl_game));
		cl_redl_fresh = 0;
	}
	while (cl_pakscan < MAX_IMAGES)
	{
		char	*cs = cl.configstrings[CS_IMAGES + cl_pakscan];
		char	*ext;

		if (!cs[0])
			break;
		cl_pakscan++;
		ext = strrchr (cs, '.');
		if (ext && ext > cs && !Q_stricmp (ext, ".pak") && ext[-1] >= '1' && ext[-1] <= '9')
		{
			int	bit = 1 << (ext[-1] - '0');

			cl_redl_flags |= bit;
			if (!CL_CheckOrDownloadFile (cs))
			{
				cl_redl_fresh |= bit;
				cl_redl_flags |= 0x8000;
				cl_pakscan--;	// look at it again once it has arrived
				return false;
			}
		}
	}
	cl_pakscan = 0;
	if (cl_redl_flags & 0x8000)
	{
		cl_redl_flags &= ~0x8000;
		FS_SetGamedir (game);	// mount the new PAKs
	}
	return true;
}

void CL_Redownload_f (void)
{
	extern char	map_name[];
	char		gamedir[MAX_OSPATH];
	char		*path;
	int			bits, i, failed;
	qboolean	ok = true;

	if (cls.state != ca_disconnected || cl_redl_flags <= 0x10000)
	{
		Com_Printf ("Nothing to redownload.\n");
		return;
	}
	bits = cl_redl_flags & ~cl_redl_fresh;
	CL_StrCopy (gamedir, FS_Gamedir (), sizeof(gamedir));
	FS_SetGamedir ("");		// let go of the mod's PAKs

	if (bits == 0x20000)
	{
		// the map (a loose file; one inside a PAK cannot be deleted)
		if (strncmp (cl_redl_map, "maps/", 5) || strstr (cl_redl_map, ".."))
			return;
		path = va("%s/%s", gamedir, cl_redl_map);
		failed = remove (path);
		if (failed && strcmp (gamedir, FS_Gamedir ()))
		{
			path = va("%s/%s", FS_Gamedir (), cl_redl_map);
			failed = remove (path);
		}
		if (!failed)
		{
			Com_Printf ("Deleting %s\n", path);
			map_name[0] = 0;	// load it again
		}
		else
		{
			Com_Printf ("Deleting %s - FAILED\n", path);
			ok = false;
		}
	}
	else
	{
		// KP-PORT: never the PAKs of main (the patch would delete main's
		// pak1-9 if a server listed them there)
		char	*base = strrchr (gamedir, '/');

		if (!base || !Q_stricmp (base + 1, BASEDIRNAME))
		{
			Com_Printf ("Not deleting PAK files in %s\n", gamedir);
			return;
		}
		for (i = 1; i < 10; i++)
		{
			if (!(bits & (1 << i)))
				continue;
			path = va("%s/pak%i.pak", gamedir, i);
			if (remove (path))
			{
				Com_Printf ("Deleting %s - FAILED\n", path);
				ok = false;
			}
			else
				Com_Printf ("Deleting %s\n", path);
		}
	}
	if (ok)
		Cbuf_AddText ("reconnect\n");
}

/*
=================
KP_CheckModelSkins

PATCH (community patch v1.21p12, P:sub_1100D835, "model skin downloading"):
checks (downloads) the skins named in an MD2 or MDX model that live under
models/, players/ or textures/. *next is the 1-based resume position; false
when a download was started (call again with the same model).
=================
*/
static int	kp_stockidx, kp_sexidx, kp_skyidx;	// PATCH: resumable download steps

static qboolean KP_SkinWanted (char *s)
{
	return !strncmp (s, "models/", 7) || !strncmp (s, "players/", 8) || !strncmp (s, "textures/", 9);
}

static qboolean KP_CheckModelSkins (char *model, int *next)
{
	static char	loaded[MAX_QPATH];
	static byte	*buf;
	static int	len;
	int			*h, num, ofs;

	if (strcmp (loaded, model) || !buf)
	{
		if (buf)
			FS_FreeFile (buf);
		buf = NULL;
		CL_StrCopy (loaded, model, sizeof(loaded));
		len = FS_LoadFile (model, (void **)&buf);
		if (!buf)
			return true;
	}

	h = (int *)buf;
	if (len >= 64 && LittleLong (h[0]) == IDALIASHEADER && LittleLong (h[1]) == ALIAS_VERSION)
	{
		num = LittleLong (h[5]);
		ofs = LittleLong (h[11]);
	}
	else if (len >= 64 && LittleLong (h[0]) == (('X'<<24)+('P'<<16)+('D'<<8)+'I'))
	{
		num = LittleLong (h[5]);
		ofs = LittleLong (h[13]);
	}
	else
		num = ofs = 0;

	if (*next < 1)
		*next = 1;
	for ( ; num > 0 && *next - 1 < num && ofs + *next * MAX_SKINNAME <= len; (*next)++)
	{
		char	skin[MAX_SKINNAME + 1];

		memcpy (skin, buf + ofs + (*next - 1) * MAX_SKINNAME, MAX_SKINNAME);
		skin[MAX_SKINNAME] = 0;
		if (KP_SkinWanted (skin) && !CL_CheckOrDownloadFile (skin))
		{
			(*next)++;
			return false;
		}
	}

	FS_FreeFile (buf);
	buf = NULL;
	loaded[0] = 0;
	return true;
}

void CL_RequestNextDownload (void)
{
	unsigned	map_checksum;		// for detecting cheater maps
	char fn[MAX_OSPATH];

	if (cls.state != ca_connected)
		return;

	// KP-PORT: retail (0x40E130) has no client-side allow_download* gates;
	// the server refuses what it does not allow, and CL_CheckOrDownloadFile
	// skips players/ and actors/ skins when allow_download_players is 0

//ZOID
	if (precache_check == CS_MODELS) { // confirm map
		// PATCH (community patch v1.21p12, 0x0040E154): a mod's PAKs first
		if (!CL_CheckPaks ())
			return;
		precache_check = CS_MODELS+2; // 0 isn't used
		if (!CL_CheckOrDownloadFile(cl.configstrings[CS_MODELS+1]))
			return; // started a download
	}
	if (precache_check >= CS_MODELS && precache_check < CS_MODELS+MAX_MODELS) {
		{
			while (precache_check < CS_MODELS+MAX_MODELS &&
				cl.configstrings[precache_check][0]) {
				if (cl.configstrings[precache_check][0] == '*' ||
					cl.configstrings[precache_check][0] == '#') {
					precache_check++;
					continue;
				}
				if (precache_model_skin == 0) {
					if (!CL_CheckOrDownloadFile(cl.configstrings[precache_check])) {
						precache_model_skin = 1;
						return; // started a download
					}
					precache_model_skin = 1;
				}

				// checking for skins in the model
				// PATCH (community patch v1.21p12, P:sub_1100D835): MDX
				// models too, and only skins under models/, players/ or
				// textures/
				if (!KP_CheckModelSkins (cl.configstrings[precache_check], &precache_model_skin))
					return; // started a download
				precache_model_skin = 0;
				precache_check++;
			}
		}
		precache_check = CS_SOUNDS;
	}
	if (precache_check >= CS_SOUNDS && precache_check < CS_SOUNDS+MAX_SOUNDS) { 
		{
			// PATCH (community patch v1.21p12, 0x0040E1CE -> P:sub_1100D631):
			// first the stock files every game needs, then the sounds; a
			// player sound ("*name") is fetched for both sexes
			static const char	*kp_stock[] = {
				"pics/armor.tga", "pics/armor_bg.tga", "pics/armor_br.tga", "pics/armor_br2.tga",
				"pics/armor_by.tga", "pics/armor_hg.tga", "pics/armor_hr.tga", "pics/armor_hr2.tga",
				"pics/armor_hv_b.tga", "pics/armor_hv_h.tga", "pics/armor_hv_l.tga", "pics/armor_hy.tga",
				"pics/armor_lg.tga", "pics/armor_lr.tga", "pics/armor_lr2.tga", "pics/armor_lt_b.tga",
				"pics/armor_lt_h.tga", "pics/armor_lt_l.tga", "pics/armor_ly.tga", "pics/h_backpack.tga",
				"pics/h_bazooka.tga", "pics/h_chest_hvy.tga", "pics/h_chest_lt.tga", "pics/h_grenade_l.tga",
				"pics/h_heavymachinegun_cooling.tga", "pics/h_helmet_hvy.tga", "pics/h_helmet_lt.tga",
				"pics/h_hmg.tga", "pics/h_hmg_clip.tga", "pics/h_pants_hvy.tga", "pics/h_pants_lt.tga",
				"pics/net.tga", "pics/note.tga", "pics/team1_icon.tga", "pics/team2_icon.tga",
				"sound/actors/player/bodyfalls/jibs.wav", "sound/actors/player/lava_in.wav",
				"sound/actors/player/male/watr_in.wav", "sound/actors/player/male/watr_out.wav",
				"sound/actors/player/male/watr_un.wav", "sound/actors/player/step water/watr_in.wav",
				"sound/misc/talk.wav", "sound/misc/tele1.wav", "sound/weapons/bullethit_armor1.wav",
				"sound/weapons/bullethit_armor2.wav", "sound/weapons/bullethit_armor3.wav",
				"sound/weapons/bullethit_wood1.wav", "sound/weapons/bullethit_wood2.wav",
				"sound/weapons/bullethit_wood3.wav", "sound/weapons/grenade_launcher/gl_fire.wav",
				"sound/weapons/grenade_launcher/grenade bounce1.wav",
				"sound/weapons/grenade_launcher/grenade bounce2.wav",
				"sound/weapons/grenade_launcher/grenade bounce3.wav",
				"sound/weapons/grenade_launcher/reload.wav", "sound/weapons/hmg/hmg.wav",
				"sound/weapons/hmg/hmgcock.wav", "sound/weapons/hmg/single.wav", "sound/weapons/noammo.wav",
				"sound/weapons/rocket_launcher/reload.wav", "sound/weapons/rocket_launcher/rl_fire.wav",
				"sound/weapons/rocket_launcher/rl_rocket.wav", "sound/weapons/rocket_launcher/rocklf1a.wav",
				"sound/world/explosion2.wav", "sound/world/shock.wav", "models/weapons/grenade/grenade.tga",
				"models/weapons/grenade/tris.md2", "models/weapons/shella/tris.md2",
				"models/weapons/v_grenade_launcher/clip.mdx", "models/weapons/v_grenade_launcher/lhand.mdx",
				"models/weapons/v_hmg/clip.mdx", "models/weapons/v_hmg/lhand.mdx",
				"models/weapons/v_hmgcool/hmgcool.mdx", "models/weapons/v_rocket_launcher/clip.mdx",
				"models/weapons/v_rocket_launcher/hand.mdx", "models/weapons/v_rocket_launcher/shell_a.mdx",
				"models/weapons/v_tomgun/lhand.mdx", "models/weapons/v_tomgun/rhand.mdx"
			};
			if (precache_check == CS_SOUNDS)
			{
				while (kp_stockidx < (int)(sizeof(kp_stock) / sizeof(kp_stock[0])))
				{
					if (!CL_CheckOrDownloadFile ((char *)kp_stock[kp_stockidx++]))
						return; // started a download
				}
				kp_stockidx = 0;
				precache_check++; // zero is blank
			}
			while (precache_check < CS_SOUNDS+MAX_SOUNDS &&
				cl.configstrings[precache_check][0]) {
				if (cl.configstrings[precache_check][0] == '*') {
					while (kp_sexidx < 2)
					{
						Com_sprintf (fn, sizeof(fn), "sound/actors/player/%s/%s",
							kp_sexidx ? "female" : "male", cl.configstrings[precache_check] + 1);
						kp_sexidx++;
						if (!CL_CheckOrDownloadFile (fn))
							return; // started a download
					}
					kp_sexidx = 0;
					precache_check++;
					continue;
				}
				Com_sprintf(fn, sizeof(fn), "sound/%s", cl.configstrings[precache_check++]);
				if (!CL_CheckOrDownloadFile(fn))
					return; // started a download
			}
		}
		precache_check = CS_IMAGES;
	}
	// KP-PORT: retail (0x40E130) starts this loop at the CS_IMAGES+0 slot,
	// which a stock server leaves empty, so images are never requested (with
	// kpded2 the slots from 0 on name its PAKs, already checked above)
	if (precache_check >= CS_IMAGES && precache_check < CS_IMAGES+MAX_IMAGES) {
		while (precache_check < CS_IMAGES+MAX_IMAGES &&
			cl.configstrings[precache_check][0]) {
			if (!CL_CheckOrDownloadFile(cl.configstrings[precache_check++]))
				return; // started a download
		}
		precache_check = CS_PLAYERSKINS;
	}
	// KP-PORT: retail CL_RequestNextDownload 0x40E130 -- a Kingpin player
	// has 14 files to check: the three MDX parts, the eight weapon MDX
	// models and the head/body/legs skins (their folders come from the
	// model's skinfolder.txt)
	if (precache_check >= CS_PLAYERSKINS && precache_check < CS_PLAYERSKINS + MAX_CLIENTS * PLAYER_MULT) {
		{
			static const char *kp_dl_parts[11] = {
				"head.mdx", "legs.mdx", "body.mdx",
				"w_bazooka.mdx", "w_flamethrower.mdx", "w_grenade launcher.mdx",
				"w_heavy machinegun.mdx", "w_pipe.mdx", "w_pistol.mdx",
				"w_shotgun.mdx", "w_tommygun.mdx"
			};
			extern void KP_SkinFolders (char *modelPath, char **headDir, char **legsDir, char **bodyDir);

			while (precache_check < CS_PLAYERSKINS + MAX_CLIENTS * PLAYER_MULT) {
				int i, n;
				char model[MAX_QPATH], skin[MAX_QPATH], *p;
				char path[MAX_QPATH], *hd, *ld, *bd;

				i = (precache_check - CS_PLAYERSKINS)/PLAYER_MULT;
				n = (precache_check - CS_PLAYERSKINS)%PLAYER_MULT;

				if (!cl.configstrings[CS_PLAYERSKINS+i][0]) {
					precache_check = CS_PLAYERSKINS + (i + 1) * PLAYER_MULT;
					continue;
				}

				if ((p = strchr(cl.configstrings[CS_PLAYERSKINS+i], '\\')) != NULL)
					p++;
				else
					p = cl.configstrings[CS_PLAYERSKINS+i];
				Q_strncpyz(model, p, sizeof(model));	// the configstring can run past MAX_QPATH
				p = strchr(model, '/');
				if (!p)
					p = strchr(model, '\\');
				if (p) {
					*p++ = 0;
					Q_strncpyz(skin, p, sizeof(skin));
				} else
					*skin = 0;
				while (strlen(skin) < 11)
					Q_strlcat(skin, " ", sizeof(skin));

				for ( ; n < PLAYER_MULT ; n++)
				{
					if (n < 11)
						Com_sprintf(fn, sizeof(fn), "players/%s/%s", model, kp_dl_parts[n]);
					else
					{
						Com_sprintf(path, sizeof(path), "players/%s/", model);
						KP_SkinFolders (path, &hd, &ld, &bd);
						if (n == 11)
							Com_sprintf(fn, sizeof(fn), "%shead_%c%c%c.tga", hd, skin[0], skin[1], skin[2]);
						else if (n == 12)
							Com_sprintf(fn, sizeof(fn), "%sbody_%c%c%c.tga", bd, skin[4], skin[5], skin[6]);
						else
							Com_sprintf(fn, sizeof(fn), "%slegs_%c%c%c.tga", ld, skin[8], skin[9], skin[10]);
					}
					// PATCH (community patch v1.21p12, 0x0040E42D..): the
					// weapon models' skins too; a started download resumes at
					// the same step (0x0040E737) so the skins follow the model
					if (!CL_CheckOrDownloadFile(fn)) {
						precache_check = CS_PLAYERSKINS + i * PLAYER_MULT + n;
						return; // started a download
					}
					if (n >= 3 && n < 11)
					{
						static int	skinstep;

						if (!KP_CheckModelSkins (fn, &skinstep))
						{
							precache_check = CS_PLAYERSKINS + i * PLAYER_MULT + n;
							return; // started a download
						}
						skinstep = 0;
					}
				}
				// move on to next model
				precache_check = CS_PLAYERSKINS + (i + 1) * PLAYER_MULT;
			}
		}
		// precache phase completed
		precache_check = ENV_CNT;
	}

	if (precache_check == ENV_CNT) {
		precache_check = ENV_CNT + 1;

		CM_LoadMap (cl.configstrings[CS_MODELS+1], true, &map_checksum);

		if (map_checksum != atoi(cl.configstrings[CS_MAPCHECKSUM])) {
			// PATCH (community patch v1.21p12, 0x0040E8FC -> P:sub_11015296):
			// offer (or start) a redownload of the map
			qboolean	again = !strcmp (cl_redl_map, cl.configstrings[CS_MODELS+1]);

			CL_StrCopy (cl_redl_map, cl.configstrings[CS_MODELS+1], sizeof(cl_redl_map));
			cl_redl_flags = 0x20000;
			Com_Printf ("\nERROR: Local version of map (%s) differs from server: %u != %s\n\n",
				cl_redl_map, map_checksum, cl.configstrings[CS_MAPCHECKSUM]);
			if (!cl_redownload->value || again)
				Com_Printf ("You can enter \"redownload\" to reconnect and redownload the map from the server.\n");
			else
				Cbuf_AddText ("redownload\n");
			Com_Error (ERR_DROP, "");
			return;
		}
	}

	// KP-PORT: retail has no env/ (sky) download phase
	if (precache_check > ENV_CNT && precache_check < TEXTURE_CNT)
		precache_check = TEXTURE_CNT;

	if (precache_check == TEXTURE_CNT) {
		precache_check = TEXTURE_CNT+1;
		precache_tex = 0;
	}

	// confirm existance of textures, download any that don't exist
	if (precache_check == TEXTURE_CNT+1) {
		// from qcommon/cmodel.c
		extern int			numtexinfo;
		extern mapsurface_t	map_surfaces[];

		// PATCH (community patch v1.21p12, 0x0040E94A -> P:sub_1100D76A):
		// "sound and sky downloading" -- the sky box first (with the
		// window reflection map of the retail skies)
		if (precache_tex == 0
			&& cl.configstrings[CS_SKY][0] && cl.configstrings[CS_SKY][0] != '.')
		{
			static const char	*sfx[7] = { "rt", "bk", "lf", "ft", "up", "dn", "winrefl" };
			static const char	*refl[7] = { "cp", "hl", "pv", "rc", "sr", "st", "ty" };

			while (kp_skyidx < 7)
			{
				if (kp_skyidx == 6)
				{
					int	j;

					for (j = 0; j < 7; j++)
						if (!Q_stricmp (cl.configstrings[CS_SKY], (char *)refl[j]))
							break;
					if (j == 7)
						break;
				}
				Com_sprintf (fn, sizeof(fn), "env/%s%s.tga", cl.configstrings[CS_SKY], sfx[kp_skyidx]);
				kp_skyidx++;
				if (!CL_CheckOrDownloadFile (fn))
					return; // started a download
			}
			kp_skyidx = 7;
		}

		{
			while (precache_tex < numtexinfo) {
				char fn[MAX_OSPATH];

				Com_sprintf(fn, sizeof(fn), "textures/%s.tga", map_surfaces[precache_tex++].rname);	// KP-PORT: retail CL_RequestNextDownload 0x40E130
				if (!CL_CheckOrDownloadFile(fn))
					return; // started a download
			}
		}
		precache_check = TEXTURE_CNT+999;
	}

//ZOID
	CL_RegisterSounds ();
	CL_PrepRefresh ();

	MSG_WriteByte (&cls.netchan.message, clc_stringcmd);
	MSG_WriteString (&cls.netchan.message, va("begin %i\n", precache_spawncount) );
}

/*
=================
CL_Precache_f

The server will send this command right
before allowing the client into the server
=================
*/
void CL_Precache_f (void)
{
	//Yet another hack to let old demos work
	//the old precache sequence
	if (Cmd_Argc() < 2) {
		unsigned	map_checksum;		// for detecting cheater maps

		CM_LoadMap (cl.configstrings[CS_MODELS+1], true, &map_checksum);
		CL_RegisterSounds ();
		CL_PrepRefresh ();
		return;
	}

	precache_check = CS_MODELS;
	precache_spawncount = atoi(Cmd_Argv(1));
	kp_stockidx = kp_sexidx = kp_skyidx = 0;
	CL_ResetRedownload ();
	precache_model = 0;
	precache_model_skin = 0;

	CL_RequestNextDownload();
}


/*
=================
CL_InitLocal
=================
*/
/*
=================
CL_Time_f

KP-PORT: retail 0x40EC00
=================
*/
static void CL_Time_f (void)
{
	char		buf[128];
	time_t		now;
	struct tm	tm;

	_tzset ();
	time (&now);
	if (!Q_localtime (&now, &tm) || !strftime (buf, sizeof(buf), "%H:%M:%S", &tm))	// what _strtime gave
		buf[0] = 0;
	Com_Printf ("The current time is: %s\n", buf);
}

void CL_InitLocal (void)
{
	cls.state = ca_disconnected;
	cls.realtime = Sys_Milliseconds ();

	CL_InitInput ();

	adr0 = Cvar_Get( "adr0", "", CVAR_ARCHIVE );
	adr1 = Cvar_Get( "adr1", "", CVAR_ARCHIVE );
	adr2 = Cvar_Get( "adr2", "", CVAR_ARCHIVE );
	adr3 = Cvar_Get( "adr3", "", CVAR_ARCHIVE );
	adr4 = Cvar_Get( "adr4", "", CVAR_ARCHIVE );
	adr5 = Cvar_Get( "adr5", "", CVAR_ARCHIVE );
	adr6 = Cvar_Get( "adr6", "", CVAR_ARCHIVE );
	adr7 = Cvar_Get( "adr7", "", CVAR_ARCHIVE );
	adr8 = Cvar_Get( "adr8", "", CVAR_ARCHIVE );

//
// register our variables
//
	cl_stereo_separation = Cvar_Get( "cl_stereo_separation", "0.4", CVAR_ARCHIVE );
	cl_stereo = Cvar_Get( "cl_stereo", "0", 0 );

	cl_add_blend = Cvar_Get ("cl_blend", "1", 0);
	cl_add_lights = Cvar_Get ("cl_lights", "1", 0);
	cl_add_particles = Cvar_Get ("cl_particles", "1", 0);
	cl_add_entities = Cvar_Get ("cl_entities", "1", 0);
	cl_gun = Cvar_Get ("cl_gun", "1", 0);
	cl_footsteps = Cvar_Get ("cl_footsteps", "1", 0);
	cl_noskins = Cvar_Get ("cl_noskins", "0", 0);
	cl_autoskins = Cvar_Get ("cl_autoskins", "0", 0);
	cl_predict = Cvar_Get ("cl_predict", "1", 0);
	{
		extern cvar_t	*cl_predict_fix;	// cl_pred.c, port addition (off = retail)
		cl_predict_fix = Cvar_Get ("cl_predict_fix", "0", CVAR_ARCHIVE);
	}
//	cl_minfps = Cvar_Get ("cl_minfps", "5", 0);
	cl_maxfps = Cvar_Get ("cl_maxfps", "90", 0);
	// PATCH (community patch v1.21p12): asynchronous frames
	cl_async = Cvar_Get ("cl_async", "1", 0);
	r_maxfps = Cvar_Get ("r_maxfps", "120", CVAR_ARCHIVE);
	cpusleep = Cvar_Get ("cpusleep", "0", CVAR_ARCHIVE);
	net_noidle = Cvar_Get ("net_noidle", "0", 0);
	cl_demowait = Cvar_Get ("cl_demowait", "1", 0);
	net_compress = Cvar_Get ("net_compress", "1", 0);
	cl_updaterate = Cvar_Get ("cl_updaterate", "0", 0);
	cl_redownload = Cvar_Get ("cl_redownload", "1", CVAR_ARCHIVE);
	download_main = Cvar_Get ("download_main", "1", 0);
	download_rate = Cvar_Get ("download_rate", "0", 0);

	cl_upspeed = Cvar_Get ("cl_upspeed", "200", 0);
	// KP-PORT: retail CL_InitLocal 0x40EC30 walks at 160 (Q2: 200)
	cl_forwardspeed = Cvar_Get ("cl_forwardspeed", "160", 0);
	cl_sidespeed = Cvar_Get ("cl_sidespeed", "160", 0);
	cl_yawspeed = Cvar_Get ("cl_yawspeed", "140", 0);
	cl_pitchspeed = Cvar_Get ("cl_pitchspeed", "150", 0);
	cl_anglespeedkey = Cvar_Get ("cl_anglespeedkey", "1.5", 0);

	cl_run = Cvar_Get ("cl_run", "0", CVAR_ARCHIVE);
	freelook = Cvar_Get( "freelook", "0", CVAR_ARCHIVE );
	lookspring = Cvar_Get ("lookspring", "0", CVAR_ARCHIVE);
	lookstrafe = Cvar_Get ("lookstrafe", "0", CVAR_ARCHIVE);
	sensitivity = Cvar_Get ("sensitivity", "3", CVAR_ARCHIVE);

	m_pitch = Cvar_Get ("m_pitch", "0.022", CVAR_ARCHIVE);
	m_yaw = Cvar_Get ("m_yaw", "0.022", 0);
	m_forward = Cvar_Get ("m_forward", "1", 0);
	m_side = Cvar_Get ("m_side", "1", 0);

	cl_shownet = Cvar_Get ("cl_shownet", "0", 0);
	cl_showmiss = Cvar_Get ("cl_showmiss", "0", 0);
	cl_showclamp = Cvar_Get ("showclamp", "0", 0);

	// Kingpin: parental lock (password read from registry by
	// CL_ReadParentalLockPassword, retail @ 0x40EA50)
	// KP-PORT: retail 0x40EC30 -- both are NOSET; the lock comes from
	// the registry and parental_password lifts it for the session
	cl_parental_lock = Cvar_Get ("cl_parental_lock", "0", CVAR_NOSET);
	if (Sys_ReadParentalLock (cl_parental_password, sizeof(cl_parental_password)))
		Cvar_ForceSet ("cl_parental_lock", "1");
	parental_password = Cvar_Get ("parental_password", "", 0);
	parental_password->modified = parental_password->string[0] != 0;
	cl_parental_override = Cvar_Get ("cl_parental_override", "0", CVAR_NOSET);
	// KP-PORT: retail registers cl_bloodtime HERE (CL_InitLocal
	// 0x40EC30: Cvar_Get("cl_bloodtime", "1", CVAR_ARCHIVE)). This port only created
	// it lazily in the Options menu, so until that menu was opened the cvar did not
	// exist, Cvar_VariableValue returned 0, and every blood splat / blood pool decal
	// (life = cl_bloodtime * 40) was spawned with life 0 and freed unseen.
	Cvar_Get ("cl_bloodtime", "1", CVAR_ARCHIVE);
	Cvar_Get ("cl_fireworks", "1", CVAR_ARCHIVE);	// KP-PORT: retail CL_InitLocal, scales explosion debris
	// KP-PORT: retail CL_InitLocal registers the Options-menu cvars at
	// startup. The port created them only when the Options menu was opened,
	// so a value set in config.cfg (plain `set`, no ARCHIVE flag yet) was
	// dropped from the next config write unless the menu had been visited.
	hudtalk = Cvar_Get ("hudtalk", "1", CVAR_ARCHIVE);
	hudguys = Cvar_Get ("hudguys", "1", CVAR_ARCHIVE);
	Cvar_Get ("cl_oldchat", "0", CVAR_ARCHIVE);
	Cvar_Get ("cl_captions", "0", CVAR_ARCHIVE);
	// gib bounce sound: 0 = retail (about once per gib), 1 = on each bounce
	// (cl_tent.c; also on the options menu)
	snd_gibsplash = Cvar_Get ("snd_gibsplash", "0", CVAR_ARCHIVE);
	Cvar_Get ("props", "1", CVAR_ARCHIVE);
	Cvar_Get ("r_directional_lighting", "2", CVAR_ARCHIVE);	// PATCH: default 2 (hybrid)
	r_lightflares = Cvar_Get ("r_lightflares", "1", CVAR_ARCHIVE);	// read by V_RenderView
	cl_timeout = Cvar_Get ("cl_timeout", "120", 0);
	cl_paused = Cvar_Get ("paused", "0", 0);
	cl_loadpaused = Cvar_Get ("cl_loadpaused", "1", CVAR_ARCHIVE);	// KP-PORT (Yamagi)
	cl_timedemo = Cvar_Get ("timedemo", "0", 0);

	rcon_client_password = Cvar_Get ("rcon_password", "", 0);
	rcon_address = Cvar_Get ("rcon_address", "", 0);

	cl_lightlevel = Cvar_Get ("r_lightlevel", "0", 0);

	//
	// userinfo
	//
	info_password = Cvar_Get ("password", "", CVAR_USERINFO);
	// KP-PORT: no "spectator" userinfo cvar in retail (spectating is the
	// game's "spectator" command)
	name = Cvar_Get ("name", "unnamed", CVAR_USERINFO | CVAR_ARCHIVE);
	// KP-PORT: retail CL_InitLocal 0x40EC30 registers
	// skin "male_thug/001 001 001" and extras "0", both USERINFO|ARCHIVE.
	// extras carries the Player Setup extras.txt choices; kpgame appends it
	// to CS_PLAYERSKINS and CL_LoadPlayerModels reads it.
	skin = Cvar_Get ("skin", "male_thug/001 001 001", CVAR_USERINFO | CVAR_ARCHIVE);
	Cvar_Get ("extras", "0", CVAR_USERINFO | CVAR_ARCHIVE);
	// PATCH (community patch v1.21p12, 0x0040F218 / 0x0040F236): "connect
	// speed setting obsoleted" (rate 25000) and "reduced userinfo bandwidth"
	// (msg 0); neither is archived
	rate = Cvar_Get ("rate", "25000", CVAR_USERINFO);
	msg = Cvar_Get ("msg", "0", CVAR_USERINFO);
	hand = Cvar_Get ("hand", "0", CVAR_USERINFO | CVAR_ARCHIVE);
	// KP-PORT: the
	// client never registered a "ver" userinfo cvar at all (confirmed via a
	// whole-tree grep, zero hits before this fix). kpgame/P_client.c's
	// genuine-SDK ClientUserinfoChanged reads userinfo key "ver" into
	// ent->client->pers.version, defaulting to 100 ("assume client is old
	// version") whenever the key is missing/empty -- and PutClientInServer
	// centerprints "You are using an old version\nof Kingpin..." to any
	// client whose pers.version < 120, on every spawn. With "ver" never
	// sent, this fired unconditionally for every player, including the
	// local host starting/joining their own DM game (the "Kingpin is
	// outdated" message).
	// qcommon/qcommon.h's VERSION is 1.21 for this tree; kpgame encodes
	// version as an integer (100=1.00, 114=1.14, 120=1.20 threshold), so
	// "121" is the value consistent with that convention and this build.
	ver = Cvar_Get ("ver", "121", CVAR_USERINFO);
	// PATCH (community patch v1.21p12): announce the patch level to kpded2
	// ("121p12"; the game DLL still reads 121), which enables compressed
	// packets (svc 25), block downloads (svc 26) and the "\177p" channel
	Cvar_FullSet ("ver", "121p12", CVAR_USERINFO);
	fov = Cvar_Get ("fov", "90", CVAR_USERINFO | CVAR_ARCHIVE);
	// KP-PORT: Q2's gender / gender_auto userinfo cvars are not in
	// retail (the game takes the gender from the skin)

	cl_vwep = Cvar_Get ("cl_vwep", "1", 0);	// PATCH (0x0040F297): not archived

	// PATCH (community patch v1.21p12, installer P:sub_11016FF7): the patch's
	// cvars that the renderer or sound code registers late, so the menus
	// see their defaults from the start
	Cvar_Get ("screenshot_quality", "95", CVAR_ARCHIVE);
	Cvar_Get ("screenshot_name", "0", CVAR_ARCHIVE);
	Cvar_Get ("s_models", "1", CVAR_ARCHIVE);
	Cvar_Get ("s_reverb", "2", CVAR_ARCHIVE);
	Cvar_Get ("s_focus", "1", CVAR_ARCHIVE);
	Cvar_Get ("cpusleep", "0", CVAR_ARCHIVE);
	Cvar_Get ("cl_redownload", "1", CVAR_ARCHIVE);
	Cvar_Get ("crosshairsize", "1", CVAR_ARCHIVE);
	Cvar_Get ("crosshaircolor", "", CVAR_ARCHIVE);
	Cvar_Get ("crosshairalpha", "1", 0);
	Cvar_Get ("crosshairnames", "2", CVAR_ARCHIVE);
	Cvar_Get ("hudsize", "5", CVAR_ARCHIVE);
	Cvar_Get ("showfps", "0", 0);
	Cvar_Get ("cl_adjustfov", "1", CVAR_ARCHIVE);
	Cvar_Get ("vid_nativefs", "1", CVAR_ARCHIVE);
	Cvar_Get ("r_hires", "1", CVAR_ARCHIVE);
	Cvar_Get ("r_dewobble", "1", CVAR_ARCHIVE);
	Cvar_Get ("gl_anisotropy", "16", CVAR_ARCHIVE);
	Cvar_Get ("gl_multisample", "1", CVAR_ARCHIVE);
	r_brightteam = Cvar_Get ("r_brightteam", "1", CVAR_ARCHIVE);	// PATCH
	cl_gunalpha = Cvar_Get ("cl_gunalpha", "1", 0);				// PATCH
	cl_dirlighting = Cvar_Get ("r_directional_lighting", "2", CVAR_ARCHIVE);	// PATCH: default 2 (hybrid)
	r_testshell = Cvar_Get ("r_testshell", "0", 0);	// KP-PORT test aid, not in retail
	cl_rainfx = Cvar_Get ("cl_rainfx", "0", CVAR_ARCHIVE);	// KP-PORT, not in retail: see kp_stubs.c


	//
	// register our commands
	//
	Cmd_AddCommand ("cmd", CL_ForwardToServer_f);
	Cmd_AddCommand ("pause", CL_Pause_f);
	Cmd_AddCommand ("pingservers", CL_PingServers_f);
	Cmd_AddCommand ("skins", CL_Skins_f);

	Cmd_AddCommand ("userinfo", CL_Userinfo_f);
	Cmd_AddCommand ("time", CL_Time_f);		// KP-PORT: retail CL_InitLocal
	Cmd_AddCommand ("snd_restart", CL_Snd_Restart_f);

	Cmd_AddCommand ("changing", CL_Changing_f);
	Cmd_AddCommand ("disconnect", CL_Disconnect_f);
	Cmd_AddCommand ("record", CL_Record_f);
	Cmd_AddCommand ("stop", CL_Stop_f);

	Cmd_AddCommand ("quit", CL_Quit_f);


	Cmd_AddCommand ("connect", CL_Connect_f);
	Cmd_AddCommand ("reconnect", CL_Reconnect_f);
	Cmd_AddCommand ("redownload", CL_Redownload_f);	// PATCH (community patch v1.21p12)

	Cmd_AddCommand ("rcon", CL_Rcon_f);

// 	Cmd_AddCommand ("packet", CL_Packet_f); // this is dangerous to leave in

	Cmd_AddCommand ("setenv", CL_Setenv_f );

	Cmd_AddCommand ("precache", CL_Precache_f);

	Cmd_AddCommand ("download", CL_Download_f);

	//
	// forward to server commands
	//
	// the only thing this does is allow command completion
	// to work -- all unknown commands are automatically
	// forwarded to the server
	Cmd_AddCommand ("wave", NULL);
	Cmd_AddCommand ("inven", NULL);
	Cmd_AddCommand ("kill", NULL);
	Cmd_AddCommand ("use", NULL);
	Cmd_AddCommand ("drop", NULL);
	Cmd_AddCommand ("say", NULL);
	Cmd_AddCommand ("say_team", NULL);
	Cmd_AddCommand ("info", NULL);
	Cmd_AddCommand ("prog", NULL);
	Cmd_AddCommand ("give", NULL);
	Cmd_AddCommand ("immortal", NULL);	// KP-PORT: retail 0x40EC30 (Kingpin's god mode command)
	Cmd_AddCommand ("notarget", NULL);
	Cmd_AddCommand ("noclip", NULL);
	Cmd_AddCommand ("invuse", NULL);
	Cmd_AddCommand ("invprev", NULL);
	Cmd_AddCommand ("invnext", NULL);
	Cmd_AddCommand ("invdrop", NULL);
	Cmd_AddCommand ("weapnext", NULL);
	Cmd_AddCommand ("weapprev", NULL);
	Cmd_AddCommand ("hud", NULL);		// KP-PORT: retail 0x40EC30 (pointer 0x44F3C4)
	// KP-PORT: retail 0x40EC30 -- activate goes to the server as a command
	Cmd_AddCommand ("+activate", NULL);
	Cmd_AddCommand ("-activate", NULL);
	Cmd_AddCommand ("extracrispy", NULL);
}



/*
===============
CL_WriteConfiguration

Writes key bindings and archived cvars to config.cfg
===============
*/
/*
===============
PATCH (community patch v1.21p12, P:sub_1100D353 / P:sub_1100D247 / 0x0040F4F0):
"bind reloading". Before a game directory change the configuration is
written; from then on config.cfg is not written again this session (the
options/controls/video/player menus warn about it). After the change the
binds are reloaded from main/config.cfg, sounds are stopped and their data
freed, and the renderer drops every model and image (in place of the old
vid_restart + snd_restart).
===============
*/
qboolean	cl_noconfigwrite;

int CL_ClientState (void)
{
	return cls.state;
}

void CL_BeforeGamedirChange (void)
{
	CL_WriteConfiguration ();
	cl_noconfigwrite = true;
}

void CL_GamedirChanged (void)
{
	FILE		*f;
	char		line[1024];
	qboolean	rebound = false;

	f = Q_fopen (va("%s/%s/config.cfg", Cvar_VariableString ("basedir"), BASEDIRNAME), "r");
	if (f)
	{
		while (fgets (line, sizeof(line) - 1, f))
		{
			if (strncmp (line, "bind ", 5))
				continue;
			// queued, not executed: this runs inside a command (map,
			// game) whose arguments must survive
			if (!rebound)
			{
				Cbuf_AddText ("unbindall\n");
				rebound = true;
			}
			if (!strchr (line, '\n'))
				Q_strlcat (line, "\n", sizeof(line));
			Cbuf_AddText (line);
		}
		fclose (f);
		if (rebound)
			Com_Printf ("Reloaded binds\n");
	}

	if (cls.state == ca_uninitialized)
		return;

	S_FlushSounds ();
	if (re.FlushAll)
		re.FlushAll ();
	cl.refresh_prepped = false;
}

void CL_WriteConfiguration (void)
{
	FILE	*f;
	char	path[MAX_QPATH];

	Key_WriteConsoleHistory ();	// PATCH (community patch v1.21p12, P:sub_1100D398, "console history saving")

	if (cls.state == ca_uninitialized)
		return;
	if (cl_noconfigwrite)
		return;		// PATCH: after a mod was played (see CL_BeforeGamedirChange)

	Com_sprintf (path, sizeof(path),"%s/config.cfg",FS_Gamedir());
	f = Q_fopen (path, "w");
	if (!f)
	{
		Com_Printf ("Couldn't write config.cfg.\n");
		return;
	}

	fprintf (f, "// generated by kingpin, do not modify\n");	// KP-PORT: retail header
	Key_WriteBindings (f);
	fclose (f);

	Cvar_WriteVariables (path);
}


/*
==================
CL_FixCvarCheats

==================
*/

typedef struct
{
	char	*name;
	char	*value;
	cvar_t	*var;
} cheatvar_t;

cheatvar_t	cheatvars[] = {
	{"timescale", "1"},
	{"timedemo", "0"},
	{"r_drawworld", "1"},
	{"cl_testlights", "0"},
	{"r_fullbright", "0"},
	{"r_drawflat", "0"},
	{"paused", "0"},
	{"fixedtime", "0"},
	{"sw_draworder", "0"},
	{"gl_lightmap", "0"},
	{"gl_modulate", "1"},			// KP-PORT: retail table 0x44EB50
	{"gl_saturatelighting", "0"},
	{NULL, NULL}
};

int		numcheatvars;

void CL_FixCvarCheats (void)
{
	int			i;
	cheatvar_t	*var;

	if ( !strcmp(cl.configstrings[CS_MAXCLIENTS], "1") 
		|| !cl.configstrings[CS_MAXCLIENTS][0] )
		return;		// single player can cheat

	// find all the cvars if we haven't done it yet
	if (!numcheatvars)
	{
		while (cheatvars[numcheatvars].name)
		{
			cheatvars[numcheatvars].var = Cvar_Get (cheatvars[numcheatvars].name,
					cheatvars[numcheatvars].value, 0);
			numcheatvars++;
		}
	}

	// make sure they are all set to the proper values
	for (i=0, var = cheatvars ; i<numcheatvars ; i++, var++)
	{
		if ( strcmp (var->var->string, var->value) )
		{
			Cvar_Set (var->name, var->value);
		}
	}
}

//============================================================================

/*
==================
CL_SendCommand

==================
*/
void CL_SendCommand (void)
{
	// get new key events
	Sys_SendKeyEvents ();

	// allow mice or other external controllers to add commands
	IN_Commands ();

	// process console commands
	Cbuf_Execute ();

	// fix any cheating cvars
	CL_FixCvarCheats ();

	// send intentions now
	CL_SendCmd ();

	// resend a connection request if necessary
	CL_CheckForResend ();
}


/*
==================
CL_Frame

==================
*/

/*
==================
CL_DemoFilterStufftext

PATCH (community patch v1.21p12, svc_stufftext 0x00412332 -> P:0x11014F86):
nothing is executed during a rewind replay; "precache" records the rewind
anchor; during demo playback only "precache" and "play ..." pass.
==================
*/
extern FILE *SV_DemoFile (void);

static void CL_PrivateCommand (char *s);
static KP_NORETURN void CL_ServerError (char *s);	// ends in Com_Error

qboolean CL_DemoFilterStufftext (char *s)
{
	FILE	*demo = SV_DemoFile ();

	if (cl_demorewinding)
		return false;
	if (!strncmp (s, "precache", 8))
	{
		if (demo)
		{
			cl_demoanchor_msgs = cl_demomsgs;
			cl_demoanchor_ofs = ftell (demo);
		}
		return true;
	}
	if (demo && strncmp (s, "play ", 5) && strncmp (s, "\177p upd ", 7))
		return false;
	// PATCH (P:0x11014F86): the kpded2 private channel and its error message
	if (!strncmp (s, "\177p ", 3))
	{
		CL_PrivateCommand (s);
		return false;
	}
	if (!strncmp (s, "error ", 6))
	{
		CL_ServerError (s + 6);	// does not return
	}
	return true;
}

/*
==================
CL_PrivateCommand

PATCH (community patch v1.21p12, P:0x11014F86): stufftexts "\177p <cmd>" from
a kpded2 server:
  dlr <KB/s> [flag]  download speed limit (flag 1: the last chunk may be
                     requested before the others)
  cmp                the server compresses packets: answer with net_compress
  snp                the server rounds player origins (pmove)
  fps <n>            the server runs at n frames/sec: answer with the wanted
                     update rate (cl_updaterate, or 10 with a low rate)
  upd <n> [shown]    the server sends n updates/sec
==================
*/
static void CL_PrivateCommand (char *s)
{
	char	*cmd;

	Cmd_TokenizeString (s, false);
	cmd = Cmd_Argv (1);

	if (!strcmp (cmd, "dlr"))
	{
		cl_dlmaxrate = atoi (Cmd_Argv (2));
		cl_dllastchunk = atoi (Cmd_Argv (3)) & 1;
	}
	else if (!strcmp (cmd, "cmp"))
	{
		if ((int)net_compress->value)
			Cbuf_AddText (va("cmd \177p cmp %d\n", (int)net_compress->value));
	}
	else if (!strcmp (cmd, "snp"))
		pm_roundsnap = true;
	else if (!strcmp (cmd, "fps"))
	{
		cl_serverfps = atoi (Cmd_Argv (2));
		if (cl_serverfps < 1)
			cl_serverfps = 10;
		cl_updaterate->modified = false;
		Cbuf_AddText (va("cmd \177p upd %d\n", rate->value < 15000 ? 10 : (int)cl_updaterate->value));
	}
	else if (!strcmp (cmd, "upd"))
	{
		int	n = atoi (Cmd_Argv (2));

		if (n < 1)
			return;
		cl_framemsec = 1000 / n;
		if (atoi (Cmd_Argv (3)))
		{
			if (n < cl_serverfps)
				Com_Printf ("Receiving %d out of %d updates/sec\n", n, cl_serverfps);
			else
				Com_Printf ("Receiving %d updates/sec\n", n);
		}
		else if (n < cl_serverfps)
			Com_DPrintf ("Receiving %d out of %d updates/sec\n", n, cl_serverfps);
		else
			Com_DPrintf ("Receiving %d updates/sec\n", n);
	}
}

/*
==================
CL_ServerError

PATCH (community patch v1.21p12, P:0x11014F86): 'error "<message>"' from a
kpded2 server -- shown, then the client drops without telling the server
(which has already let go). A client/version/download problem offers
"redownload" (automatic with cl_redownload).
==================
*/
extern qboolean CL_RedownloadPossible (void);

static KP_NORETURN void CL_ServerError (char *s)
{
	char	msg[1024];
	char	*q;

	Q_strncpyz (msg, s, sizeof(msg));
	s = msg;
	if (*s == '"')
	{
		s++;
		if ((q = strchr (s, '"')) != NULL)
			*q = 0;
	}
	Com_Printf ("\n%s\n", s);

	if (CL_RedownloadPossible ()
		&& (strstr (s, "client") || strstr (s, "version") || strstr (s, "download")))
	{
		if (cl_redownload->value)
			Cbuf_AddText ("redownload\n");
		else
			Com_Printf ("You can enter \"redownload\" to reconnect and redownload the client files from the server.\n");
	}

	memset (&cls.netchan.remote_address, 0, sizeof(cls.netchan.remote_address));
	Com_Error (ERR_DROP, "");
}

/*
==================
CL_DemoRewind

PATCH (community patch v1.21p12, P:sub_1100E394): back to the anchor after
"precache", then the messages are replayed silently up to the target
==================
*/
extern void SV_SendClientMessages (void);

static void CL_DemoRewind (int target)
{
	FILE	*demo = SV_DemoFile ();

	if (!demo)
		return;
	if (target < cl_demoanchor_msgs + 1)
		target = cl_demoanchor_msgs + 1;
	if (cl_demomsgs <= target)
		return;

	cl_demomsgs = cl_demoanchor_msgs;
	fseek (demo, cl_demoanchor_ofs, SEEK_SET);
	S_StopAllSounds ();
	Com_Printf ("--- rewind ---\n");
	cl_demorewinding = true;
	cl_demopaused = 1;
	while (cl_demomsgs < target)
	{
		int	before = cl_demomsgs;

		SV_SendClientMessages ();
		if (before == cl_demomsgs)
			break;
		CL_ReadPackets ();
	}
	CL_ClearEffects ();
	CL_ClearTEnts ();
	Con_ClearNotify ();
	cl_demorewinding = false;
	cl.time = cl.frame.servertime;
}

/*
==================
CL_DemoControl

PATCH (community patch v1.21p12, P:sub_1100E394, "demo playback speed
control / rewinding / frame stepping"): the mouse wheel during demo
playback -- up doubles the speed (0.5 steps below 1x, up to 16x), down
halves it, pauses, then rewinds a second; Ctrl+wheel steps one frame
forward or back; Shift+wheel down restarts the demo.
==================
*/
static void CL_DemoControl (void)
{
	static int	stamp;
	FILE		*demo = SV_DemoFile ();

	if (cl_demowheel)
	{
		int	dir = ((short)((unsigned)cl_demowheel >> 16) >= 0) ? 1 : -1;

		if (cl_demowheel & 8)		// MK_CONTROL: frame step
		{
			if (dir > 0)
			{
				cl_demostep = true;
				cl_demospeed = 1;
			}
			else
				cl_demospeed = -1;
		}
		else if (cl_demospeed < 1)
			cl_demospeed += dir * 0.5f;
		else
			cl_demospeed = dir > 0 ? cl_demospeed * 2 : cl_demospeed / 2;

		if (cl_demospeed >= 0)
		{
			stamp = curtime;
			cl_demowheel = 0;
		}
		else if (curtime - stamp > 200)
		{
			if (cl_demowheel & 4)	// MK_SHIFT: from the start
			{
				cl_demomsgs = 0;
				if (demo)
					fseek (demo, 0, SEEK_SET);
				cl_demospeed = 1;
				cls.state = ca_connected;
				SV_SendClientMessages ();
				cl_demowheel = 0;
				return;
			}
			CL_DemoRewind (cl_demomsgs - ((cl_demowheel & 8) ? 1 : 10));
			cl_demospeed = 0;
			cl_demowheel = 0;
		}
		else
		{
			cl_demospeed = 0;	// wait for the 200 ms
			cl_demowheel = 0;
		}
	}

	if (cl_demospeed > 0)
	{
		if (cl_demospeed > 16)
			cl_demospeed = 16;
		timescale->value = cl_demostep ? 16 : cl_demospeed;
		cl_demopaused = 0;
	}
	else if (cl.time >= cl.frame.servertime)
		cl_demopaused = cl_demopaused ? 1 : -1;
}

/*
==================
CL_Tick

PATCH (community patch v1.21p12, P:sub_1100E244): the physics/network step
of the asynchronous frame -- input, packets, the usercmd (CL_SendCmd merges
them until a packet is due) and prediction. Runs every render frame and,
between render frames, when a packet is due or the attack button was just
pressed ("instant shots").
==================
*/
static void CL_Tick (int ms)
{
	int		seq;

	IN_Frame ();
	cls.frametime = (ms > 100 ? 100 : ms) * 0.001f;
	cl.time += ms;
	cls.realtime = curtime;

	seq = cls.netchan.incoming_sequence;
	{
		extern void CL_ResetNestedMessage (void);
		CL_ResetNestedMessage ();
	}
	CL_ReadPackets ();
	if (cls.state == ca_connected && seq != cls.netchan.incoming_sequence)
		cls.netchan.last_sent -= 1001;	// answer the server at once

	CL_SendCommand ();
	CL_PredictMovement ();
}

/*
==================
CL_WaitMode

PATCH (community patch v1.21p12, _WinMain wait loop P:sub_1100EBEC): how the
main loop waits for the next millisecond -- 1 = Sleep(1) (cpusleep between
frames, or not playing), 2 = no wait (unlimited frame rate), 0 = spin
==================
*/
static qboolean	cl_allowsleep;
extern qboolean	ActiveApp;

int CL_WaitMode (void)
{
	if (cl_allowsleep || !ActiveApp || cls.state != ca_active || cls.key_dest == key_menu)
		return 1;
	if (cl_async->value && !r_maxfps->value && timescale->value >= 1)
		return 2;
	return 0;
}

/*
==================
CL_FrameSchedule

PATCH (community patch v1.21p12, CL_Frame 0x0040FA2B -> P:sub_1100E394):
"asynchronous frame and physics/network updates". Renders at r_maxfps
(default 120, 0 = unlimited) with cl_async 1, at cl_maxfps otherwise;
60 fps at most outside the game or in a menu. Returns true when a frame is
due; between frames it may run extra ticks. In the background and
disconnected for 10 s the client stops entirely ("reduced CPU usage").
==================
*/
static qboolean CL_FrameSchedule (int *extratime)
{
	static float	carry;
	static int		midticked;
	static int		lastactive;
	static qboolean	soundstopped;
	float			fps, exact = 0;
	int				interval, ext = *extratime;
	int				ss = Com_ServerState ();
	extern void		SNDDMA_Pause (qboolean pause);
	extern void		Sys_SleepMs (int ms);

	if (ActiveApp || cls.state >= ca_connecting)
	{
		if (soundstopped)
		{
			SNDDMA_Pause (false);
			soundstopped = false;
		}
		lastactive = curtime;
	}
	else if (curtime - lastactive > 10000)
	{
		if (!soundstopped)
		{
			SNDDMA_Pause (true);
			soundstopped = true;
		}
		*extratime = 0;
		Sys_SleepMs (15);
		return false;
	}

	if (cl_maxfps->value < 10)
		Cvar_SetValue ("cl_maxfps", 10);
	if (r_maxfps->value && r_maxfps->value < 20)
		Cvar_SetValue ("r_maxfps", 20);

	if (cl_timedemo->value)
	{
		CL_Tick (ext);
		midticked = 0;
		return true;
	}

	fps = cl_maxfps->value;
	if (cl_async->value)
		fps = r_maxfps->value ? r_maxfps->value : 1000;
	if (fps > 60 && (cls.state != ca_active || cls.key_dest == key_menu))
		fps = 60;
	if (timescale->value > 0)
		fps /= timescale->value;
	if (fps < 1000 / cl_framemsec)
		fps = 1000 / cl_framemsec;	// at least the server's update rate

	if (ss == 4 /* ss_demo */ && cls.state != ca_active)
		interval = 0;
	else if (!cl_async->value)
		interval = (int)ceil (1000 / fps);
	else if (!r_maxfps->value && fps >= 1000)
		interval = 0;
	else
	{
		exact = 1000 / fps;
		interval = (int)(ceil (exact) - carry);	// the carry keeps the average exact
	}

	if (ext < interval)
	{
		if (cls.state == ca_active && ss != 4 /* ss_demo */)
		{
			extern kbutton_t	in_attack;

			if (cl_async->value && (in_attack.state & 2) && !midticked)
			{
				CL_Tick (ext);		// instant shots
				midticked = ext;
			}
			else if (cl_nextpacket)
			{
				if (ext - midticked >= cl_nextpacket)
				{
					CL_Tick (ext - midticked);
					midticked = ext;
				}
				else if (interval > midticked + cl_nextpacket)
					interval = midticked + cl_nextpacket;
			}
		}
		else if (cls.state == ca_connected)
		{
			// connecting / downloading: tick at every call (the chunk
			// requests pace themselves, KP_ChunkRequests)
			CL_Tick (0);
		}
		cl_allowsleep = cpusleep->value && interval - ext > 1;
		return false;
	}

	// a render frame is due
	if (cl_async->value && interval)
		carry = interval - exact + carry;
	else
		carry = 0;

	if (ss == 4 /* ss_demo */)
		CL_DemoControl ();
	else	// no timescale in multiplayer
		timescale->value = Cvar_VariableValue ("maxclients") > 1 ? 1.0f : atof (timescale->string);

	// no vsync while fast-forwarding a demo
	{
		static cvar_t	*swap;

		if (!swap)
			swap = Cvar_Get ("gl_swapinterval", "0", CVAR_ARCHIVE);
		if (cl_demospeed > 1 && ss == 4)
		{
			if (swap->value)
			{
				swap->value = 0;
				swap->modified = true;
			}
		}
		else if (!swap->value && atof (swap->string))
		{
			swap->value = atof (swap->string);
			swap->modified = true;
		}
	}

	// PATCH (P:sub_1100E394): a changed cl_updaterate goes to a
	// high-tickrate server
	if (cl_updaterate->modified && cls.state == ca_active && cl_serverfps > 10)
	{
		cl_updaterate->modified = false;
		Cbuf_AddText (va("cmd \177p upd %d\n", (int)cl_updaterate->value));
	}

	CL_Tick (ext - midticked);
	midticked = 0;
	cl_allowsleep = false;
	return true;
}

void CL_Frame (int msec)
{
	static int	extratime;
	static int  lasttimecalled;

	if (dedicated->value)
		return;

	extratime += msec;

	// PATCH (community patch v1.21p12, 0x0040F973): the retail throttle
	// (cl_maxfps gate, download and rate limits) is replaced by the
	// scheduler, which also runs input, packets, usercmds and prediction
	// (0x0040FA3B, 0x0040FA5F, 0x0040FAA3)
	if (!CL_FrameSchedule (&extratime))
		return;

	// decide the simulation time
	cls.frametime = extratime/1000.0;
	cls.realtime = curtime;

	extratime = 0;
	if (cls.frametime > (1.0 / 5))
		cls.frametime = (1.0 / 5);

	// if in the debugger last frame, don't timeout
	if (msec > 5000)
		cls.netchan.last_received = Sys_Milliseconds ();

	// KP-PORT (reverb): retail's CL_Frame
	// (kingpin.exe 0x40f940, decomp/engine/client__cl_main.c/0040F940_
	// CL_Frame.c) calls CL_ReverbTest here, gated on s_reverb_test simply
	// being a registered (non-NULL) cvar -- matches retail exactly.
	// CL_ReverbTest itself (cl_view.c) is what actually gates on s_khz.
	// PATCH (community patch v1.21p12, 0x0040FABC): CL_ReverbFrame picks the
	// retail test or the new reverb by s_reverb
	extern void CL_ReverbFrame (void);
	CL_ReverbFrame ();

	// allow rendering DLL change
	VID_CheckChanges ();
	if (!cl.refresh_prepped && cls.state == ca_active)
		CL_PrepRefresh ();

	// update the screen
	if (host_speeds->value)
		time_before_ref = Sys_Milliseconds ();
	SCR_UpdateScreen ();
	if (host_speeds->value)
		time_after_ref = Sys_Milliseconds ();

	// update audio
	S_Update (cl.refdef.vieworg, cl.v_forward, cl.v_right, cl.v_up);
	
	CDAudio_Update();

	// advance local effects for next frame
	CL_RunDLights ();
	CL_RunLightStyles ();
	SCR_RunCinematic ();
	SCR_RunConsole ();

	cls.framecount++;

	if ( log_stats->value )
	{
		if ( cls.state == ca_active )
		{
			if ( !lasttimecalled )
			{
				lasttimecalled = Sys_Milliseconds();
				if ( log_stats_file )
					fprintf( log_stats_file, "0\n" );
			}
			else
			{
				int now = Sys_Milliseconds();

				if ( log_stats_file )
					fprintf( log_stats_file, "%d\n", now - lasttimecalled );
				lasttimecalled = now;
			}
		}
	}

	// KP-PORT: retail CL_Frame 0x40F940
	if (parental_password->modified)
	{
		parental_password->modified = false;
		if (!strcmp (cl_parental_password, parental_password->string))
		{
			Com_Printf ("Password Matched, parental lock TEMPORARILY disabled.\n");
			Cvar_ForceSet ("cl_parental_override", "1");
		}
		else
			Com_Printf ("Password incorrect, parental lock un-changed.\n");
	}
}


//============================================================================

/*
====================
CL_Init
====================
*/
void CL_Init (void)
{
	if (dedicated->value)
		return;		// nothing running on the client

	// all archived variables will now be loaded

	Con_Init ();	

	// KP-PORT: retail Mem_Init 0x40EB20 -- report the RAM in
	// cl_physical_memory and default gl_maxtexsize to 256 (128, forced, under
	// 128 MB) before the renderer loads
	{
		cvar_t	*cl_physical_memory;
		int		mb = Sys_PhysicalMemoryMB ();

		Com_Printf ("\n------- Checking System ------------\n");
		cl_physical_memory = Cvar_Get ("cl_physical_memory", "0", CVAR_NOSET);
		Cvar_ForceSet ("cl_physical_memory", va ("%i", mb));
		// PATCH (community patch v1.21p12, 0x0040EB9C push 1 -> 0, and the
		// installer's own registration): default 4096, not archived
		if (cl_physical_memory->value >= 128)
			Cvar_Get ("gl_maxtexsize", "4096", 0);
		else
		{
			Cvar_Get ("gl_maxtexsize", "128", CVAR_ARCHIVE);
			Cvar_ForceSet ("gl_maxtexsize", "128");
		}
		Com_Printf ("%imb Physical Memory detected.\n", mb);
		Com_Printf ("------------------------------------\n\n");
	}

#if defined __linux__ || defined __sgi
	S_Init ();	
	VID_Init ();
#else
	VID_Init ();
	S_Init ();	// sound must be initialized after window is created
#endif
	
	V_Init ();
	
	net_message.data = net_message_buffer;
	net_message.maxsize = sizeof(net_message_buffer);

	M_Init ();	
	
	SCR_Init ();
	cls.disable_screen = true;	// don't draw yet

	CDAudio_Init ();
	CL_InitLocal ();
	IN_Init ();

//	Cbuf_AddText ("exec autoexec.cfg\n");
	FS_ExecAutoexec ();
	Cbuf_Execute ();

}


/*
===============
CL_Shutdown

FIXME: this is a callback from Sys_Quit and Com_Error.  It would be better
to run quit through here before the final handoff to the sys code.
===============
*/
void CL_Shutdown(void)
{
	static qboolean isdown = false;
	
	if (isdown)
	{
		printf ("recursive shutdown\n");
		return;
	}
	isdown = true;

	CL_WriteConfiguration (); 

	CDAudio_Shutdown ();
	S_Shutdown();
	IN_Shutdown ();
	VID_Shutdown();
}


