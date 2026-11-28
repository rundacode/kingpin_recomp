/*
sv_gamespy.c

KP-PORT: retail kingpin.exe's GameSpy query & reporting ("qr") code,
0x427230-0x4281C0 plus the server callbacks 0x445419-0x445690. A public
dedicated server (maxclients > 1, "public" set) opens a UDP query socket on
<port>-10 and a second socket connected to master.gamespy.com:27900. Every
300 s it sends "\heartbeat\<queryport>\gamename\kingpin" there, and it
answers the GameSpy browser queries (basic, info, rules, players, status,
packets, echo, secure/validate) on the query socket each server frame.

Wiring, as retail: SV_InitGame calls SV_GameSpyInit (retail 0x4430E7),
SV_Frame calls SV_SendHeartbeat between SV_RunGameFrame and
SV_SendClientMessages (0x444AAF), SV_Shutdown calls qr_shutdown first
(0x445357).

One deliberate difference: retail kept pumping the query socket when the
master could not be set up (SV_NotifyMasterServer failed after the sockets
were opened) with no callbacks installed, so the first query crashed it.
Here the pump only runs once the setup succeeded. The master host can be
changed with the cvar sv_gamespymaster (default master.gamespy.com, as
retail), since GameSpy's own servers no longer exist.
*/

#include "server.h"
#include <winsock.h>

typedef void (*qr_callback_t) (char *outbuf, int maxlen, void *userdata);

static SOCKET	qr_querysock = INVALID_SOCKET;		// retail s
static SOCKET	qr_hbsock = INVALID_SOCKET;			// retail dword_4532D0
static int		qr_queryport;						// retail dword_4601AC
static char		qr_gamename[24];					// retail byte_460194
static void		*qr_udata;							// retail dword_4602C8
static char		qr_secret_key[8];					// retail byte_69FEA0
static DWORD	qr_lastheartbeat;					// retail LastHeartbeatTime
static int		qr_queryid, qr_packetnum;			// retail dword_4532C8, dword_4602B0
static qboolean	qr_ready;

static qr_callback_t	qr_basic_cb, qr_info_cb, qr_rules_cb, qr_players_cb;	// retail dword_4602B4..C0

static char *qr_queries[] = { "", "basic", "info", "rules", "players", "status", "packets", "echo", "secure" };

#define QR_MAXPACKET	1350	// 0x546

/*
===============
qr_resolve (retail qr_init 0x42751C)
===============
*/
static void qr_resolve (char *host, unsigned short port, struct sockaddr_in *sadr)
{
	struct hostent	*h;

	memset (sadr, 0, sizeof(*sadr));
	sadr->sin_family = AF_INET;
	sadr->sin_port = htons (port);
	sadr->sin_addr.s_addr = host ? inet_addr (host) : 0;
	if (sadr->sin_addr.s_addr == INADDR_NONE && strcmp (host, "255.255.255.255"))
	{
		h = gethostbyname (host);
		if (!h)
			return;
		sadr->sin_addr.s_addr = *(u_long *)h->h_addr_list[0];
	}
}

/*
===============
qr_value_for_key (retail 0x4275B5): value of \key\ in a query, or NULL
===============
*/
static char *qr_value_for_key (char *query, char *key)
{
	static char	value[2][256];
	static int	valueindex;
	char		pattern[256];
	char		*s, *o;

	valueindex ^= 1;
	Com_sprintf (pattern, sizeof(pattern), "\\%s\\", key);
	s = strstr (query, pattern);
	if (!s)
		return NULL;
	s += strlen (pattern);
	o = value[valueindex];
	while (*s && *s != '\\' && o - value[valueindex] < 255)
		*o++ = *s++;
	*o = 0;
	return value[valueindex];
}

/*
===============
GameSpy validate (retail 0x4276C3..0x427862): RC4-like transform of the
challenge with the game's secret key, then base64
===============
*/
static void qr_swapbyte (unsigned char *a, unsigned char *b)
{
	unsigned char	t = *a;

	*a = *b;
	*b = t;
}

static void qr_seckey (unsigned char *key, int keylen, unsigned char *data, int datalen)
{
	unsigned char	state[256], x, y, xi;
	int				i;

	for (i = 0; i < 256; i++)
		state[i] = i;
	x = y = 0;
	for (i = 0; i < 256; i++)
	{
		y += state[i] + key[x];
		x = (x + 1) % keylen;
		qr_swapbyte (&state[i], &state[y]);
	}
	x = y = 0;
	for (i = 0; i < datalen; i++)
	{
		x += data[i] + 1;
		y += state[x];
		qr_swapbyte (&state[x], &state[y]);
		xi = state[x] + state[y];
		data[i] ^= state[xi];
	}
}

static char qr_b64char (unsigned char c)
{
	if (c < 26)
		return c + 'A';
	if (c < 52)
		return c + 'a' - 26;
	if (c < 62)
		return c + '0' - 52;
	if (c == 62)
		return '+';
	if (c == 63)
		return '/';
	return 0;
}

static void qr_b64 (unsigned char *in, int len, char *out)
{
	unsigned char	t[3];
	int				i, n = 0;

	while (n < len)
	{
		for (i = 0; i < 3; i++, n++)
			t[i] = (n < len) ? *in++ : 0;
		*out++ = qr_b64char (t[0] >> 2);
		*out++ = qr_b64char (((t[0] & 3) << 4) + (t[1] >> 4));
		*out++ = qr_b64char (((t[1] & 15) << 2) + (t[2] >> 6));
		*out++ = qr_b64char (t[2] & 63);
	}
	*out = 0;
}

/*
===============
qr_send_reply (retail 0x427ACB)
===============
*/
static void qr_send_reply (struct sockaddr *to, char *outbuf)
{
	char	tail[80];

	if (!outbuf[0])
		return;
	Com_sprintf (tail, sizeof(tail), "\\queryid\\%d.%d", qr_queryid, ++qr_packetnum);
	strcat (outbuf, tail);
	sendto (qr_querysock, outbuf, strlen (outbuf), 0, to, sizeof(struct sockaddr_in));
	outbuf[0] = 0;
}

/*
===============
qr_append (retail 0x427B4F): add to the reply, sending a packet first when
it would get too long; an over-long block is split at a key boundary
===============
*/
static void qr_append (struct sockaddr *to, char *outbuf, char *data)
{
	char	*p, *split;
	int		slashes = 0;

	if (strlen (outbuf) + strlen (data) < QR_MAXPACKET)
	{
		strcat (outbuf, data);
		return;
	}
	if (strlen (data) <= QR_MAXPACKET)
	{
		qr_send_reply (to, outbuf);
		strcpy (outbuf, data);
		return;
	}
	split = data;
	for (p = data; p - data < QR_MAXPACKET; p++)
	{
		if (*p == '\\')
		{
			if (!(slashes % 2))
				split = p;
			slashes++;
		}
	}
	if (split != data)
	{
		*split = 0;
		qr_append (to, outbuf, data);
		*split = '\\';
		qr_append (to, outbuf, split);
	}
}

static void qr_send_callback (struct sockaddr *to, char *outbuf, qr_callback_t cb)
{
	char	data[1400];

	memset (data, 0, sizeof(data));
	cb (data, sizeof(data), qr_udata);
	qr_append (to, outbuf, data);
}

/*
===============
qr_handle_packet (retail 0x427F36)
===============
*/
static void qr_handle_packet (char *query, struct sockaddr *from)
{
	char	outbuf[1400];
	char	challenge[256];
	char	data[1400];
	char	*value;
	int		i;

	outbuf[0] = 0;
	challenge[0] = 0;
	qr_queryid++;
	qr_packetnum = 0;

	for (i = 1; i <= 8; i++)
	{
		value = qr_value_for_key (query, qr_queries[i]);
		if (!value)
			continue;
		switch (i)
		{
		case 1:	// basic
			qr_send_callback (from, outbuf, qr_basic_cb);
			break;
		case 2:	// info
			qr_send_callback (from, outbuf, qr_info_cb);
			break;
		case 3:	// rules
			qr_send_callback (from, outbuf, qr_rules_cb);
			break;
		case 4:	// players
			qr_send_callback (from, outbuf, qr_players_cb);
			break;
		case 5:	// status
			qr_send_callback (from, outbuf, qr_basic_cb);
			qr_send_callback (from, outbuf, qr_info_cb);
			qr_send_callback (from, outbuf, qr_rules_cb);
			qr_send_callback (from, outbuf, qr_players_cb);
			break;
		case 6:	// packets: one reply per callback
			qr_send_callback (from, outbuf, qr_basic_cb);
			qr_send_reply (from, outbuf);
			qr_send_callback (from, outbuf, qr_info_cb);
			qr_send_reply (from, outbuf);
			qr_send_callback (from, outbuf, qr_rules_cb);
			qr_send_reply (from, outbuf);
			qr_send_callback (from, outbuf, qr_players_cb);
			break;
		case 7:	// echo
			if (strlen (value) <= QR_MAXPACKET)
			{
				Com_sprintf (data, sizeof(data), "\\echo\\%s", value);
				qr_append (from, outbuf, data);
			}
			break;
		case 8:	// secure
			strncpy (challenge, value, sizeof(challenge) - 1);
			challenge[sizeof(challenge) - 1] = 0;
			break;
		}
	}

	// retail qr_send_validate 0x427E32: validate the challenge, always end with \final\ and send
	if (challenge[0])
	{
		unsigned char	buf[129];
		char			b64[200];
		int				len = strlen (challenge);

		if (len > 128)
			return;
		memcpy (buf, challenge, len + 1);
		qr_seckey ((unsigned char *)qr_secret_key, strlen (qr_secret_key), buf, len);
		qr_b64 (buf, len, b64);
		Com_sprintf (data, sizeof(data), "\\validate\\%s", b64);
		qr_append (from, outbuf, data);
	}
	qr_append (from, outbuf, "\\final\\");
	qr_send_reply (from, outbuf);
}

/*
===============
qr_send_heartbeat (retail 0x4281C0)
===============
*/
static void qr_send_heartbeat (qboolean statechanged)
{
	char	buf[256];

	Com_sprintf (buf, sizeof(buf), "\\heartbeat\\%d\\gamename\\%s", qr_queryport, qr_gamename);
	if (statechanged)
		strcat (buf, "\\statechanged\\");
	send (qr_hbsock, buf, strlen (buf), 0);
	qr_lastheartbeat = GetTickCount ();
}

/*
===============
qr_send_statechanged (retail 0x4274AE, misnamed __flushall in the idb):
the GameSpy SDK call a server makes when its rules change. Retail has no
caller either; kept for completeness.
===============
*/
void qr_send_statechanged (void)
{
	qr_send_heartbeat (true);
}

/*
===============
SV_NotifyMasterServer (retail 0x427230): 0 on success
===============
*/
static int SV_NotifyMasterServer (int queryport, char *gamename, char *ip, void *udata)
{
	struct sockaddr_in	adr;
	WSADATA				wsadata;

	if (!dedicated->value)
		return 0;

	qr_queryport = queryport;
	strncpy (qr_gamename, gamename, sizeof(qr_gamename) - 1);
	qr_udata = udata;

	WSAStartup (MAKEWORD(1,1), &wsadata);	// retail 0x434DFA (balanced by qr_shutdown)
	qr_querysock = socket (AF_INET, SOCK_DGRAM, 0);
	qr_hbsock = socket (AF_INET, SOCK_DGRAM, 0);
	if (qr_querysock == INVALID_SOCKET || qr_hbsock == INVALID_SOCKET)
		return 1;

	qr_resolve (ip, (unsigned short)queryport, &adr);
	if (adr.sin_addr.s_addr == htonl (INADDR_LOOPBACK))
		adr.sin_addr.s_addr = 0;			// "localhost": all interfaces
	if (bind (qr_querysock, (struct sockaddr *)&adr, sizeof(adr)))
		return 2;

	// sv_gamespymaster: port-only override of the master host (GameSpy's own
	// servers are gone; retail hard-codes master.gamespy.com, the default)
	qr_resolve (Cvar_Get ("sv_gamespymaster", "master.gamespy.com", 0)->string, 27900, &adr);
	if (connect (qr_hbsock, (struct sockaddr *)&adr, sizeof(adr)))
		return 4;
	return 0;
}

/*
===============
qr_shutdown (retail 0x4274BD)
===============
*/
void qr_shutdown (void)
{
	if (!dedicated || !dedicated->value)
		return;
	if (qr_querysock != INVALID_SOCKET)
	{
		closesocket (qr_querysock);
		qr_querysock = INVALID_SOCKET;
	}
	if (qr_hbsock != INVALID_SOCKET)
	{
		closesocket (qr_hbsock);
		qr_hbsock = INVALID_SOCKET;
	}
	qr_ready = false;
	WSACleanup ();
}

/*
===============
SV_SendHeartbeat (retail 0x42733F): heartbeat every 300 s, answer queries
===============
*/
void SV_SendHeartbeat (void)
{
	extern cvar_t	*public_server;
	struct sockaddr_in	from;
	int					fromlen, len;
	fd_set				readfds;
	struct timeval		timeout;
	char				buf[256];

	if (!dedicated->value || !public_server || !public_server->value
		|| qr_querysock == INVALID_SOCKET || qr_hbsock == INVALID_SOCKET || !qr_ready)
		return;

	if (GetTickCount () - qr_lastheartbeat > 300000)
		qr_send_heartbeat (false);

	while (1)
	{
		FD_ZERO (&readfds);
		FD_SET (qr_querysock, &readfds);
		timeout.tv_sec = 0;
		timeout.tv_usec = 0;
		if (select (FD_SETSIZE, &readfds, NULL, NULL, &timeout) <= 0)
			break;
		fromlen = sizeof(from);
		len = recvfrom (qr_querysock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fromlen);
		if (len == SOCKET_ERROR)
			continue;
		buf[len] = 0;
		qr_handle_packet (buf, (struct sockaddr *)&from);
	}
}

/*
=============================================================================

Server callbacks (retail 0x445419-0x445690)

=============================================================================
*/

static void sv_gamespy_basic (char *outbuf, int maxlen, void *udata)
{
	cvar_t	*location = Cvar_Get ("location", "0", 0);

	Com_sprintf (outbuf, maxlen, "\\gamename\\%s\\gamever\\%3.2f\\location\\%s", "kingpin", 1.21, location->string);
}

static void sv_gamespy_info (char *outbuf, int maxlen, void *udata)
{
	char	buf[200];
	int		i, players = 0;

	Com_sprintf (buf, sizeof(buf), "\\hostname\\%s", Cvar_Get ("hostname", "0", 0)->string);
	strcat (outbuf, buf);
	Com_sprintf (buf, sizeof(buf), "\\hostport\\%d", atoi (Cvar_Get ("port", "0", 0)->string));
	strcat (outbuf, buf);
	Com_sprintf (buf, sizeof(buf), "\\mapname\\%s", Cvar_Get ("mapname", "0", 0)->string);
	strcat (outbuf, buf);
	Com_sprintf (buf, sizeof(buf), "\\gametype\\%s", Cvar_Get ("gamename", "0", 0)->string);
	strcat (outbuf, buf);
	for (i = 0; i < maxclients->value; i++)
		if (svs.clients[i].state == cs_connected || svs.clients[i].state == cs_spawned)
			players++;
	Com_sprintf (buf, sizeof(buf), "\\numplayers\\%d", players);
	strcat (outbuf, buf);
	Com_sprintf (buf, sizeof(buf), "\\maxplayers\\%d", (int)maxclients->value);
	strcat (outbuf, buf);
	Com_sprintf (buf, sizeof(buf), "\\gamemode\\%s", "openplaying");
	strcat (outbuf, buf);
}

static void sv_gamespy_rules (char *outbuf, int maxlen, void *udata)
{
	strcpy (outbuf, Cvar_Serverinfo ());
}

static void sv_gamespy_players (char *outbuf, int maxlen, void *udata)
{
	char		buf[160];
	client_t	*cl;
	int			i, n = 0;

	for (i = 0; i < maxclients->value; i++)
	{
		cl = &svs.clients[i];
		if (cl->state != cs_connected && cl->state != cs_spawned)
			continue;
		// retail reads the game's stats[14] (frags) and stats[22] ("deaths")
		Com_sprintf (buf, sizeof(buf), "\\player_%d\\%s\\frags_%d\\%d\\ping_%d\\%d\\deaths_%d\\%d",
			n, cl->name, n, cl->edict->client->ps.stats[14], n, cl->ping, n, cl->edict->client->ps.stats[22]);
		strcat (outbuf, buf);
		n++;
	}
}

/*
===============
SV_GameSpyInit (the GameSpy part of retail SV_InitGame 0x4430E7)

Called for maxclients > 1. Returns true when the server reports to GameSpy;
then the master list is master.gamespy.com:27900, as retail.
===============
*/
qboolean SV_GameSpyInit (void)
{
	extern cvar_t	*public_server;
	cvar_t	*ip, *port;

	ip = Cvar_Get ("ip", "localhost", CVAR_NOSET);
	port = Cvar_Get ("port", va("%i", PORT_SERVER), CVAR_NOSET);
	if (!public_server || !public_server->value)
		return false;
	if (SV_NotifyMasterServer ((int)port->value - 10, "kingpin", ip->string, NULL))
		return false;

	qr_basic_cb = sv_gamespy_basic;
	qr_info_cb = sv_gamespy_info;
	qr_rules_cb = sv_gamespy_rules;
	qr_players_cb = sv_gamespy_players;
	strcpy (qr_secret_key, "QFWxY2");
	qr_ready = true;
	return true;
}
