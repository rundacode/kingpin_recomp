/*
	fog.c

	KP-PORT: fog_brush, finished. Xatrix left this file as an #if 0 draft:
	a trigger that sent TE_FOG_BRUSH with two uninitialised vectors, and a
	matching client handler that calls a renderer slot retail ref_gl never
	filled. The port completes the idea: while a player is inside the
	brush, their fog changes to the brush's; leaving restores the map fog.
	The renderer fades between the two over a second (ref_gl R_FogBrush).

	TE_FOG_BRUSH keeps its two positions (MSG_WritePosition, 1/8 unit):
	  pos1 = fog colour * 255
	  pos2 = { density * 100000, 1 inside / 0 leaving, 0 }
*/

/*QUAKED fog_brush (.5 .5 0) ?
While a player is inside this brush, their fog changes to the brush's.
Leaving it restores the map's fog (worldspawn "fogval"/"fogdensity").
The test is against the brush's bounding box.
"fogval"		fog colour inside, 0-1 per channel (default 0.5 0.5 0.5)
"fogdensity"	fog density inside (default 0.002, at most 0.04)
*/
#include "g_local.h"

static void fog_brush_send (edict_t *self, edict_t *player, qboolean inside)
{
	vec3_t	vars1, vars2;

	VectorClear (vars1);
	VectorClear (vars2);
	if (inside)
	{
		VectorScale (self->pos2, 255, vars1);	// colour
		vars2[0] = self->speed * 100000;		// density
		vars2[1] = 1;
	}

	gi.WriteByte (svc_temp_entity);
	gi.WriteByte (TE_FOG_BRUSH);
	gi.WritePosition (vars1);
	gi.WritePosition (vars2);
	gi.unicast (player, false);
}

// count = bit mask of the players inside (clients 0-31)
static void fog_brush_think (edict_t *self)
{
	int		i;
	edict_t	*player;

	for (i = 0; i < maxclients->value && i < 32; i++)
	{
		int			bit = 1 << i;
		qboolean	inside;

		player = g_edicts + 1 + i;
		if (!player->inuse || !player->client)
		{
			self->count &= ~bit;
			continue;
		}

		inside = player->s.origin[0] >= self->absmin[0] && player->s.origin[0] <= self->absmax[0]
			&& player->s.origin[1] >= self->absmin[1] && player->s.origin[1] <= self->absmax[1]
			&& player->s.origin[2] >= self->absmin[2] && player->s.origin[2] <= self->absmax[2];

		if (inside)
		{
			// entering, and once a second while inside (it also puts the
			// fog back after a savegame is loaded)
			if (!(self->count & bit) || !(level.framenum % 10))
				fog_brush_send (self, player, true);
			self->count |= bit;
		}
		else if (self->count & bit)
		{
			fog_brush_send (self, player, false);
			self->count &= ~bit;
		}
	}

	self->nextthink = level.time + FRAMETIME;
}

void SP_fog_brush (edict_t *ent)
{
	ent->solid = SOLID_NOT;
	ent->movetype = MOVETYPE_NONE;
	ent->svflags |= SVF_NOCLIENT;

	gi.setmodel (ent, ent->model);
	gi.linkentity (ent);

	// colour and density, kept in fields that are saved with the entity
	if (st.fogval[0] || st.fogval[1] || st.fogval[2])
		VectorCopy (st.fogval, ent->pos2);
	else
		VectorSet (ent->pos2, 0.5, 0.5, 0.5);
	ent->speed = st.fogdensity > 0 ? st.fogdensity : 0.002;
	if (ent->speed > 0.04)
		ent->speed = 0.04;

	ent->count = 0;
	ent->think = fog_brush_think;
	ent->nextthink = level.time + FRAMETIME;
}
