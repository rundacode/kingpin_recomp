// ==================================================================
//
//	Character Navigation System (CNS)
//
//	g_nav_misc.c -- debugging, and the AI position queries (combat
//	position, hiding position, avoid direction)
//
// KP-PORT: decompiled from the SDK's NavLib.lib (see g_nav.c).
//
// ==================================================================

#include "g_local.h"

// ==================================================================
// Debugging

void NAV_dprintf( char *fmt, ... )
{
	char	string[65536];
	va_list	argptr;

	va_start( argptr, fmt );

	if (nav_debug->value)
	{
		vsprintf( string, fmt, argptr );
		gi.bprintf( PRINT_HIGH, string );
	}

	va_end( argptr );
}

void NAV_DrawLine( vec3_t sorg, vec3_t dorg )
{
	gi.WriteByte( svc_temp_entity );
	gi.WriteByte( TE_BFG_LASER );
	gi.WritePosition( sorg );
	gi.WritePosition( dorg );
	gi.multicast( sorg, MULTICAST_PHS );
}

/*
	NAV_Debug_DrawPath

	Draws the route from src to dest with laser lines, returns the route
	distance (-1 if there's no route).
*/
float NAV_Debug_DrawPath( edict_t *src, edict_t *dest )
{
	route_t	route;
	node_t	*node;
	float	*last_org;
	float	dist;
	int		route_type;
	int		count = 0;

	if (!(route_type = NAV_Route_EntityToEntity( src, NULL, dest, VIS_PARTIAL, false, &route )))
	{
		NAV_dprintf( "NAV_Debug_DrawPath: No path to destination\n" );
		return -1;
	}

	if (src->client)
		gi.cprintf( src, PRINT_HIGH, "Path distance = %i\n", route.dist );

	if (route_type == ROUTE_DIRECT)
		return route.dist;

	node = level.node_data->nodes[route.path];
	dist = VectorDistance( src->s.origin, node->origin ) + route.dist;

	NAV_DrawLine( src->s.origin, node->origin );

	if (NAV_Route_NodeToEntity( node, dest, VIS_PARTIAL, &route ) != ROUTE_DIRECT)
	{
		while (1)
		{
			if (route.path == -1)
			{
				NAV_dprintf( "NAV_Debug_DrawPath: broken link in route\n" );
				return -1;
			}

			last_org = node->origin;
			node = src->active_node_data->nodes[route.path];

			NAV_DrawLine( last_org, node->origin );

			if (	(count++ > 16)
				||	(NAV_Route_NodeToEntity( node, dest, VIS_PARTIAL, &route ) == ROUTE_DIRECT))
			{
				break;
			}
		}
	}

	NAV_DrawLine( node->origin, dest->s.origin );

	return dist;
}

/*
	NAV_RebuildRoutes

	UNDER DEVELOPMENT (never called): resets every route to the direct
	links only.

	KP-PORT: as in the original, the direct route's path is set to the
	position in visible_nodes rather than the node index.
*/
void NAV_RebuildRoutes( active_node_data_t *node_data )
{
	short	i, j;
	node_t	*node;

	for (i=0; i<node_data->node_count; i++)
	{
		node = node_data->nodes[i];

		for (j=0; j<node_data->node_count; j++)
		{
			node->routes[j].path = -1;
			node->routes[j].dist = 0;
		}
	}

	for (i=0; i<node_data->node_count; i++)
	{
		node = node_data->nodes[i];

		for (j=0; j<node->num_visible; j++)
		{
			node->routes[node->visible_nodes[j]].path = j;
			node->routes[node->visible_nodes[j]].dist = (int) VectorDistance( node->origin, node_data->nodes[node->visible_nodes[j]]->origin );
		}
	}
}

// ==================================================================
// AI queries

/*
	NAV_GetCombatPos

	Looks for a nearby node with a clear shot at the enemy (and a
	reasonable route to it, that doesn't run past the enemy). Returns the
	node's origin, or NULL. melee: the node must be within striking
	distance, and the enemy reachable from it.
*/
float *NAV_GetCombatPos( edict_t *ent, edict_t *enemy, qboolean melee )
{
	static float	last_called;
	cell_node_t		*cell, *next;
	node_t			*node, *trav;
	route_t			route, cur;
	vec3_t			start, save_org, last_org;
	vec3_t			vec, vec2, vec3;
	float			*best = NULL;
	float			best_dist, dist, enemy_dist, min_dist, dot;
	int				count, reject;
	trace_t			tr;

	if (!enemy)
		return NULL;

	// only one per frame
	if (last_called == level.time)
		return NULL;

	last_called = level.time;
	ent->last_getcombatpos = level.time;

	if (melee)
	{
		if (VectorDistance( ent->s.origin, enemy->s.origin ) > 256)
			return NULL;

		if (!NAV_Route_EntityToEntity( ent, NULL, enemy, VIS_PARTIAL, false, &route ))
			return NULL;

		if (route.dist > 512)
			return NULL;
	}

	VectorSubtract( enemy->s.origin, ent->s.origin, vec );
	enemy_dist = VectorNormalize( vec );

	VectorCopy( ent->s.origin, start );

	best_dist = 999999;

	cell = ent->active_node_data->cells[NAV_GetCellIndexForAxis(start[0])][NAV_GetCellIndexForAxis(ent->s.origin[1])];

	while (cell)
	{
		node = cell->node;
		next = cell->next;

		if (	(ent->nav_build_data || (node->ignore_time < level.time))
			&&	(!node->cast_group || (node->cast_group == (byte)ent->cast_group) || ((ent->cast_group == 1) && ent->leader)))
		{
			dist = VectorDistance( start, node->origin );

			if (	(dist <= best_dist)
				&&	(!(ent->cast_info.aiflags & AI_GRENADE_GUY) || ((double)node->origin[2] - enemy->s.origin[2] >= -256)))
			{
				// can we attack from there?
				VectorCopy( node->origin, ent->s.origin );

				if (	!AI_ClearSight( ent, enemy, true )
					||	!ValidBoxAtLoc( ent->s.origin, ent->mins, ent->maxs, ent, MASK_PLAYERSOLID | CONTENTS_MONSTERCLIP )
					||	(	melee
						 &&	(	(VectorDistance( ent->s.origin, enemy->s.origin ) > 256)
							 ||	!NAV_Visible( ent->s.origin, enemy->s.origin, VIS_LINE, (node->node_type & NODE_DUCKING) )
							 ||	!NAV_Reachable( ent->s.origin, enemy->s.origin, ent->waterlevel, enemy->waterlevel, (node->node_type & NODE_DUCKING), REACHABLE_POOR ))))
				{
					goto next_node;		// (origin is restored at the end)
				}

				VectorCopy( start, ent->s.origin );

				if (!NAV_Route_EntityToNode( ent, NULL, node, VIS_PARTIAL, false, false, &route ))
					goto next_node;

				if (route.dist > dist)
				{
					dist = route.dist;

					if (dist > best_dist)
						goto next_node;
				}

				if (route.path >= 0)
				{	// walk the route, make sure it doesn't take us towards (or past) the enemy
					VectorCopy( ent->s.origin, save_org );
					VectorCopy( start, last_org );
					reject = false;
					count = 0;
					cur = route;

					trav = level.node_data->nodes[route.path];
					VectorCopy( trav->origin, ent->s.origin );

					while (1)
					{
						VectorSubtract( ent->s.origin, last_org, vec2 );
						VectorNormalize( vec2 );
						dot = DotProduct( vec, vec2 );

						if (	(	(VectorDistance( ent->s.origin, enemy->s.origin ) < 200)
								 ||	(VectorDistance( last_org, enemy->s.origin ) < 200))
							&&	(dot > 0.5))
						{
							reject = true;
							break;
						}

						if (count > 0)
						{
							VectorSubtract( enemy->s.origin, ent->s.origin, vec3 );
							VectorNormalize( vec3 );

							if (DotProduct( vec3, vec ) < -0.5)
							{	// we've gone past the enemy
								reject = true;
								break;
							}
						}

						min_dist = enemy_dist * 0.5;
						if (min_dist < 128)
							min_dist = 128;

						if (VectorDistance( ent->s.origin, enemy->s.origin ) < min_dist)
						{
							reject = true;
							break;
						}

						tr = gi.trace( last_org, NULL, NULL, ent->s.origin, ent, MASK_PLAYERSOLID | CONTENTS_MONSTERCLIP );

						if (tr.startsolid || (tr.fraction < 1))
						{
							reject = true;
							break;
						}

						cur.path = level.node_data->nodes[cur.path]->routes[node->index].path;

						if (cur.path < 0)
							break;

						trav = level.node_data->nodes[cur.path];
						VectorCopy( ent->s.origin, last_org );
						VectorCopy( trav->origin, ent->s.origin );

						// KP-PORT: a looped route made the original spin here forever
						if (++count > level.node_data->node_count)
						{
							reject = true;
							break;
						}
					}

					VectorCopy( save_org, ent->s.origin );

					if (reject)
						goto next_node;
				}

				best_dist = dist;
				best = node->origin;

				if (dist < 256)
					break;
			}
		}

next_node:

		cell = next;
	}

	ent->cover_ent = enemy;
	VectorCopy( start, ent->s.origin );

	return best;
}

/*
	NAV_GetHidePos

	Looks for a nearby node that the enemy can't see, and can't be seen
	from when peeking out a bit, with a route to it that doesn't pass the
	enemy. hidepos_type is one of HIDEPOS_* (further from/any/closer to the
	enemy). Returns the node's origin, or NULL.
*/
float *NAV_GetHidePos( edict_t *ent, edict_t *enemy, int hidepos_type )
{
	static float	last_called;
	cell_node_t		*cell, *next;
	node_t			*node, *trav;
	route_t			route, cur;
	vec3_t			start, save_org, last_org;
	vec3_t			vec, vec2, vec3, right;
	float			*best = NULL;
	float			best_dist, dist, node_enemy_dist, enemy_dist, min_dist, dot;
	float			save_maxs_z, save_viewheight;
	float			side, up;
	int				x, y, r;
	int				count, reject;
	short			path;
	qboolean		can_see;
	trace_t			tr;

	if (!enemy)
		return NULL;

	x = NAV_GetCellIndexForAxis( ent->s.origin[0] );
	y = NAV_GetCellIndexForAxis( ent->s.origin[1] );

	if (level.time - 1.0 < ent->last_gethidepos)
		return NULL;

	// only one per frame
	if (last_called == level.time)
		return NULL;

	last_called = level.time;

	save_maxs_z = ent->maxs[2];
	save_viewheight = ent->viewheight;

	// if we've been looking recently, try a nearby cell instead
	if ((level.time - 3.0 < ent->last_gethidepos) && (random() < 0.3))
	{
		do
		{
			r = rand() % 9 - 4;
		}
		while (!r);

		if (x + r < 0)
			x = (x == 0) ? 1 : 0;
		else if (x + r > CELL_AXIS_SUBDIVISION - 1)
			x = (x == CELL_AXIS_SUBDIVISION - 1) ? CELL_AXIS_SUBDIVISION - 2 : CELL_AXIS_SUBDIVISION - 1;
		else
			x += r;

		do
		{
			r = rand() % 9 - 4;
		}
		while (!r);

		if (y + r < 0)
			y = (y == 0) ? 1 : 0;
		else if (y + r > CELL_AXIS_SUBDIVISION - 1)
			y = (y == CELL_AXIS_SUBDIVISION - 1) ? CELL_AXIS_SUBDIVISION - 2 : CELL_AXIS_SUBDIVISION - 1;
		else
			y += r;

		if (!ent->active_node_data->cells[x][y])
		{
			x = NAV_GetCellIndexForAxis( ent->s.origin[0] );
			y = NAV_GetCellIndexForAxis( ent->s.origin[1] );
		}
	}

	ent->last_getcombatpos = level.time;
	ent->last_gethidepos = level.time;

	VectorCopy( ent->s.origin, start );

	best_dist = 999999;
	cell = ent->active_node_data->cells[x][y];

	if (hidepos_type == HIDEPOS_FURTHER)
		best_dist = 0;

	VectorSubtract( enemy->s.origin, ent->s.origin, vec );
	enemy_dist = VectorNormalize( vec );

	can_see = AI_ClearSight( ent, enemy, false );

	while (cell)
	{
		node = cell->node;
		next = cell->next;

		ent->maxs[2] = save_maxs_z;
		ent->viewheight = (int) save_viewheight;

		if (!ent->nav_build_data && (node->ignore_time >= level.time))
			goto next_node;

		// keep out of other gangs' territory
		if (node->cast_group && (node->cast_group != (byte)ent->cast_group))
		{
			if ((ent->cast_group != 1) || !ent->leader)
				goto next_node;
		}

		if ((ent->cast_group > 1) && ent->time_territory_touched && (node->cast_group != (byte)ent->cast_group))
		{
			if ((ent->current_territory == ent->cast_group) || (level.time - 7.0 < ent->time_territory_touched))
				goto next_node;
		}

		dist = VectorDistance( start, node->origin );

		if ((node_enemy_dist = VectorDistance( node->origin, enemy->s.origin )) < 128)
			goto next_node;

		if (node->node_type & NODE_DUCKING)
			node_enemy_dist += node_enemy_dist;

		if (hidepos_type == HIDEPOS_CLOSER)
		{
			if ((enemy_dist - 48.0 < node_enemy_dist) || (node_enemy_dist > best_dist))
				goto next_node;
		}
		else if (hidepos_type == HIDEPOS_FURTHER)
		{
			if ((enemy_dist + 48.0 > node_enemy_dist) || (node_enemy_dist < best_dist))
				goto next_node;
		}

		// can the enemy see us there? (checked crouching)
		VectorCopy( node->origin, ent->s.origin );
		ent->viewheight = 0;
		ent->maxs[2] = 4;

		if (node->last_sight_check == level.time)
		{
			if (node->last_sight_result)
				goto next_node;
		}
		else
		{
			node->last_sight_check = level.time;
			node->last_sight_result = AI_ClearSight( ent, enemy, false );

			if (node->last_sight_result)
				goto next_node;
		}

		if ((dist < 128) && !ValidBoxAtLoc( ent->s.origin, ent->mins, ent->maxs, ent, MASK_PLAYERSOLID | CONTENTS_MONSTERCLIP ))
			goto next_node;

		// check a few positions around the node as well
		vec2[0] = ent->s.origin[0] - enemy->s.origin[0];
		vec2[1] = ent->s.origin[1] - enemy->s.origin[1];
		vec2[2] = 0;
		VectorNormalize( vec2 );

		right[0] = vec2[1];
		right[1] = vec2[0];
		right[2] = 0;

		for (side = -1; side <= 1.1; side += 2)
		{
			for (up = -1; up <= 0.6; up += 1.5)
			{
				if (rand() % 2)
					continue;

				VectorMA( node->origin, side * 16.0, right, ent->s.origin );
				ent->s.origin[2] += up * 20.0;

				if (AI_ClearSight( ent, enemy, false ))
					goto next_node;
			}
		}

		VectorCopy( start, ent->s.origin );
		ent->viewheight = (int) save_viewheight;

		if (!NAV_Route_EntityToNode( ent, NULL, node, VIS_PARTIAL, false, false, &route ))
			goto next_node;

		path = route.path;
		ent->nav_data.goal_index = path + 1;

		if (route.dist > dist)
			dist = route.dist;

		if ((hidepos_type != HIDEPOS_FURTHER) && (dist > best_dist))
			goto next_node;

		if (path >= 0)
		{	// walk the route, make sure it doesn't run into the enemy's sight or past them
			VectorCopy( ent->s.origin, save_org );
			VectorCopy( start, last_org );
			reject = false;
			count = 0;

			trav = level.node_data->nodes[path];
			VectorCopy( trav->origin, ent->s.origin );

			do
			{
				count++;
				path = level.node_data->nodes[path]->routes[node->index].path;
			}
			while ((path >= 0) && (count <= level.node_data->node_count));	// KP-PORT: the count limit (a looped route hung the original)

			if ((count == 8) || (path >= 0))
				reject = true;

			cur = route;
			count = 0;

			while (!reject)
			{
				if (!can_see)
				{
					if ((trav->last_sight_check == level.time) && trav->last_sight_result)
					{
						reject = true;
						break;
					}

					trav->last_sight_check = level.time;
					trav->last_sight_result = AI_ClearSight( ent, enemy, false );

					if (trav->last_sight_result)
					{
						reject = true;
						break;
					}
				}

				VectorSubtract( ent->s.origin, last_org, vec2 );
				VectorNormalize( vec2 );
				dot = DotProduct( vec, vec2 );

				if ((hidepos_type == HIDEPOS_FURTHER) || can_see)
				{
					if (	(	(VectorDistance( ent->s.origin, enemy->s.origin ) < 200)
							 ||	(VectorDistance( last_org, enemy->s.origin ) < 200))
						&&	(dot > 0.5))
					{
						reject = true;
						break;
					}

					if (count > 0)
					{
						VectorSubtract( enemy->s.origin, ent->s.origin, vec3 );
						VectorNormalize( vec3 );

						if (DotProduct( vec3, vec ) < -0.5)
						{	// we've gone past the enemy
							reject = true;
							break;
						}
					}
				}

				min_dist = enemy_dist * 0.5;
				if (min_dist < 128)
					min_dist = 128;

				if (VectorDistance( ent->s.origin, enemy->s.origin ) < min_dist)
				{
					reject = true;
					break;
				}

				tr = gi.trace( last_org, NULL, NULL, ent->s.origin, ent, MASK_PLAYERSOLID | CONTENTS_MONSTERCLIP );

				if (tr.startsolid || (tr.fraction < 1))
				{
					reject = true;
					break;
				}

				cur.path = level.node_data->nodes[cur.path]->routes[node->index].path;

				if (cur.path < 0)
					break;

				trav = level.node_data->nodes[cur.path];
				VectorCopy( ent->s.origin, last_org );
				VectorCopy( trav->origin, ent->s.origin );

				// KP-PORT: a looped route made the original spin here forever
				if (++count > level.node_data->node_count)
				{
					reject = true;
					break;
				}
			}

			VectorCopy( save_org, ent->s.origin );

			if (reject)
				goto next_node;
		}

		// found one
		best_dist = node_enemy_dist;
		best = node->origin;

		// take the first one we find, unless we're a (healthy) friend
		if ((ent->cast_group != 1) && (ent->health < 150))
			break;

next_node:

		cell = next;
	}

	VectorCopy( start, ent->s.origin );
	ent->maxs[2] = save_maxs_z;
	ent->viewheight = (int) save_viewheight;
	ent->cover_ent = enemy;

	return best;
}

/*
	NAV_GetAvoidDirection

	Picks a direction to a reachable node, to step out of the way of the
	"avoid" entity.
*/
qboolean NAV_GetAvoidDirection( edict_t *ent, edict_t *avoid, vec3_t dir )
{
	static vec3_t	vec_min_partial	= {-16, -16, -8};
	static vec3_t	vec_min_full	= {-16, -16, -24};
	static int		trace_mask		= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	cell_node_t		*cell, *next;
	node_t			*best = NULL;
	vec3_t			vec, avoid_vec, best_vec;
	float			dot, best_dot;

	cell = ent->active_node_data->cells[NAV_GetCellIndexForAxis(ent->s.origin[0])][NAV_GetCellIndexForAxis(ent->s.origin[1])];

	if (!cell)
		return false;

	while (1)
	{
		next = cell->next;

		if (ent->nav_build_data || (cell->node->ignore_time < level.time))
		{
			VectorSubtract( cell->node->origin, ent->s.origin, vec );
			VectorNormalize( vec );

			VectorSubtract( avoid->s.origin, ent->s.origin, avoid_vec );
			VectorNormalize( avoid_vec );

			dot = DotProduct( vec, avoid_vec );

			if (	(dot >= -0.2)
				&&	NAV_Visible( ent->s.origin, cell->node->origin, VIS_PARTIAL, (cell->node->node_type & NODE_DUCKING) )
				&&	(!(ent->svflags & SVF_MONSTER) || NAV_ClearSight( ent, cell->node->origin, NULL ))
				&&	NAV_Reachable( ent->s.origin, cell->node->origin, ent->waterlevel, cell->node->waterlevel, (cell->node->node_type & NODE_DUCKING), REACHABLE_AVERAGE ))
			{
				if (dot > 0.5)
				{
					if (!next)
						break;		// (the original falls back to the best one here)

					VectorCopy( vec, dir );
					return true;
				}

				if (!best || (best_dot < dot))
				{
					best_dot = dot;
					best = cell->node;
					VectorCopy( vec, best_vec );
				}
			}
		}

		if (!next)
			break;

		cell = next;
	}

	if (!best)
		return false;

	VectorCopy( best_vec, dir );
	return true;
}

/*
	NAV_GetReachableNodeOutsideBounds

	Returns the origin of a reachable node outside the given box (used to
	get out of the way of things), or NULL.
*/
float *NAV_GetReachableNodeOutsideBounds( edict_t *ent, vec3_t bmins, vec3_t bmaxs )
{
	static vec3_t	vec_min_partial	= {-16, -16, -8};
	static vec3_t	vec_min_full	= {-16, -16, -24};
	static int		trace_mask		= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	cell_node_t		*cell, *this_cell;
	float			*org;

	if ((level.time - 0.5 < ent->nav_data.cache_node_time) && (ent->nav_data.cache_node > -1))
		return level.node_data->nodes[ent->nav_data.cache_node]->origin;

	cell = ent->active_node_data->cells[NAV_GetCellIndexForAxis(ent->s.origin[0])][NAV_GetCellIndexForAxis(ent->s.origin[1])];

	while (cell)
	{
		this_cell = cell;
		cell = cell->next;

		if (ent->nav_build_data || (this_cell->node->ignore_time < level.time))
		{
			org = this_cell->node->origin;

			if (	(	(org[0] <= bmins[0]) || (org[0] >= bmaxs[0])
					 ||	(org[1] <= bmins[1]) || (org[1] >= bmaxs[1])
					 ||	(org[2] <= bmins[2]) || (org[2] >= bmaxs[2]))
				&&	NAV_Visible( ent->s.origin, org, VIS_PARTIAL, (this_cell->node->node_type & NODE_DUCKING) )
				&&	(!(ent->svflags & SVF_MONSTER) || NAV_ClearSight( ent, this_cell->node->origin, NULL ))
				&&	NAV_Reachable( ent->s.origin, this_cell->node->origin, ent->waterlevel, this_cell->node->waterlevel, (this_cell->node->node_type & NODE_DUCKING), REACHABLE_THOROUGH ))
			{
				ent->nav_data.cache_node = this_cell->node->index;
				ent->nav_data.cache_node_time = level.time;
				return org;
			}
		}
	}

	return NULL;
}
