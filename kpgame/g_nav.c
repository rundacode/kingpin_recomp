// ==================================================================
//
//	Character Navigation System (CNS)
//
//	g_nav.c -- node creation, visibility/reachability, route building
//	and route queries.
//
// KP-PORT: this file (and g_nav_cells.c, g_nav_io.c, g_nav_misc.c)
// replaces the binary-only NavLib.lib that shipped with the Kingpin SDK
// (gamesrc\NavLib\NavLib.lib, objects .\Release\g_nav*.obj). It was
// decompiled from those objects (Hex-Rays + the disassembly), with the
// types from G_NAV.H / G_LOCAL.H, and checked against the original
// library with a differential test harness.
// Function names, the per-function static locals and the file split are
// the originals (they survive in the object files' symbol tables);
// local variable names and comments are reconstructed.
//
// ==================================================================

#include "g_local.h"

int		NAV_GetReachableTypeForEntity( edict_t *ent );

// ==================================================================
// Active node data

void NAV_InitActiveNodes( active_node_data_t *active_node_data )
{
	memset( active_node_data, 0, sizeof(active_node_data_t) );

	nav_dynamic		= gi.cvar( "nav_dynamic", "0", 0 );
	nav_debug		= gi.cvar( "nav_debug", "0", 0 );
	nav_optimize	= gi.cvar( "nav_optimize", "1000", 0 );
	nav_aipath		= gi.cvar( "nav_aipath", "0", 0 );
}

void NAV_PurgeActiveNodes( active_node_data_t *active_node_data )
{
	int			i, j;
	cell_node_t	*cell, *next;

	if (!active_node_data)
		return;

	// save the nodes if they've been modified
	if (nav_dynamic && nav_dynamic->value && active_node_data->modified)
		NAV_WriteActiveNodes( active_node_data, level.mapname );

	for (i=0; i<active_node_data->node_count; i++)
		gi.TagFree( active_node_data->nodes[i] );

	for (j=0; j<CELL_AXIS_SUBDIVISION; j++)
	{
		for (i=0; i<CELL_AXIS_SUBDIVISION; i++)
		{
			cell = active_node_data->cells[i][j];

			while (cell)
			{
				next = cell->next;
				gi.TagFree( cell );
				cell = next;
			}
		}
	}

	gi.TagFree( active_node_data );
}

// ==================================================================
// Node creation

node_t *NAV_CreateNode(	edict_t		*ent,
						vec3_t		origin,
						vec3_t		jump_vel,
						short		node_type,
						short		goal_index,
						int			waterlevel )
{
	node_t	*node;
	int		noroute;

	if (ent->active_node_data->node_count >= MAX_NODES)
	{
		NAV_dprintf( "MAX_NODES reached, unable to create node\n" );
		return NULL;
	}

	node = gi.TagMalloc( sizeof(node_t), TAG_GAME );
	memset( node, 0, sizeof(node_t) );

	node->index			= ent->active_node_data->node_count;
	node->timestamp		= level.time;
	VectorCopy( origin, node->origin );
	VectorCopy( jump_vel, node->jump_vel );
	node->node_type		= node_type;
	node->goal_index	= goal_index;
	node->waterlevel	= waterlevel;
	node->yaw			= (short) ent->s.angles[YAW];

	// only count water that we're swimming in, if we're standing on something
	if (node->waterlevel && node->waterlevel < 3 && (!ent || ent->groundentity))
		node->waterlevel = 0;

	// remember which gang's territory the node was dropped in
	if (ent->last_territory_touched && ent->last_territory_touched->cast_group > 1)
		node->cast_group = ent->last_territory_touched->cast_group;
	else
		node->cast_group = 0;

	ent->active_node_data->nodes[ent->active_node_data->node_count++] = node;
	ent->active_node_data->modified = true;

	NAV_CalcNodeSurface( node );
	NAV_AddNodeToCells( ent->active_node_data, node );
	NAV_CalculateVisible( ent->active_node_data, node );
	noroute = NAV_CalculateRoutes( ent->active_node_data, node );

	ent->nav_build_data->current_node = node;

	NAV_FindGoalEnt( node );

	if (node_type & NODE_JUMP)
		NAV_dprintf( "JUMP " );
	else if (node_type & NODE_LANDING)
		NAV_dprintf( "LAND " );
	else if (node_type & NODE_PLAT)
		NAV_dprintf( "PLAT " );
	else if (node_type & NODE_TELEPORT)
		NAV_dprintf( "TELE " );
	else if (node_type & NODE_BUTTON)
		NAV_dprintf( "BUTN " );
	else
		NAV_dprintf( "New  " );

	if (node_type & NODE_DUCKING)
		NAV_dprintf( " (ducking) " );

	NAV_dprintf( "node #%3i: %2i vis, %3i noroute\n", ent->active_node_data->node_count, node->num_visible, noroute );

	if (ent->active_node_data->node_count >= MAX_NODES - 5)
	{
		gi.cvar_set( "nav_dynamic", "0" );
		NAV_dprintf( "MAX_NODES reached, nav_dynamic disabled.\n" );
	}

	return node;
}

// ==================================================================
// Visibility

/*
	NAV_CalculateVisible

	Fills node->visible_nodes with (up to MAX_VIS_NODES) nodes in the same
	cell that can be seen and reached from it, and adds this node to their
	lists as well. A jump node always sees its landing node (goal_index)
	first.
*/
void NAV_CalculateVisible( active_node_data_t *active_node_data, node_t *node )
{
	cell_node_t	*cell, *next;
	node_t		*trav;
	short		*vis;
	int			num_visible = 0;
	float		dist;

	memset( node->visible_nodes, -1, sizeof(node->visible_nodes) );

	if (node->goal_index > -1)
	{
		node->visible_nodes[0] = node->goal_index;
		num_visible = 1;
	}

	cell = active_node_data->cells[NAV_GetCellIndexForAxis(node->origin[0])][NAV_GetCellIndexForAxis(node->origin[1])];

	if (cell)
	{
		vis = &node->visible_nodes[num_visible];

		while (1)
		{
			trav = cell->node;
			next = cell->next;

			if (	(trav != node)
				&&	(node->goal_index != trav->index)
				&&	(trav->goal_index != node->index))
			{
				dist = VectorDistance( node->origin, trav->origin );

				if (	(dist <= 512)
					&&	NAV_Visible( node->origin, trav->origin, VIS_PARTIAL, (node->node_type & NODE_DUCKING) ))
				{
					if (	(dist <= 48)
						||	NAV_Reachable( node->origin, trav->origin, node->waterlevel, trav->waterlevel, (node->node_type & NODE_DUCKING), REACHABLE_THOROUGH ))
					{
						*(vis++) = trav->index;
						num_visible++;

						// add this node to the other's list
						if (trav->num_visible < MAX_VIS_NODES)
						{
							trav->visible_nodes[trav->num_visible] = node->index;
							trav->num_visible++;
						}

						if (num_visible == MAX_VIS_NODES)
							break;
					}
				}
			}

			if (!next)
				break;

			cell = next;
		}
	}

	node->num_visible = num_visible;

	if (!num_visible)
		gi.dprintf( "none visible\n" );
}

// ==================================================================
// Routes

/*
	NAV_CalculateRoutes

	Builds this node's route to every other node (the cheapest visible
	node to head for), and each other node's route back to this one.
	Returns the number of nodes that couldn't be routed to.
*/
int NAV_CalculateRoutes( active_node_data_t *active_node_data, node_t *node )
{
	int				i, j;
	int				noroute = 0;
	node_t			*dest, *vis, *best;
	unsigned short	best_dist, this_dist;

	for (i=0; i<active_node_data->node_count; i++)
	{
		dest = active_node_data->nodes[i];

		node->routes[i].path = -1;
		node->routes[i].dist = 0;
		dest->routes[node->index].path = -1;
		dest->routes[node->index].dist = 0;

		if (i == node->index)
			continue;

		if (!node->num_visible)
			continue;

		best = NULL;
		best_dist = 60000;

		for (j=0; j<node->num_visible; j++)
		{
			vis = active_node_data->nodes[node->visible_nodes[j]];

			if (node->visible_nodes[j] == i)
			{	// we can see the destination
				best = vis;
				best_dist = (int) VectorDistance( node->origin, vis->origin );

				// jumping up to a landing node is harder than it looks
				if (	(vis->node_type & NODE_LANDING)
					&&	(node->goal_index == vis->index)
					&&	(vis->origin[2] - 48.0 > node->origin[2]))
				{
					best_dist *= 3;
				}

				if (!best_dist)
					best_dist = 1;

				break;
			}

			if (vis->routes[i].path > -1)
			{
				this_dist = vis->routes[i].dist + (int) VectorDistance( node->origin, vis->origin );

				if (this_dist < best_dist)
				{
					best = vis;
					best_dist = this_dist;
				}
			}
		}

		if (!best)
		{
			noroute++;
			continue;
		}

		node->routes[i].path = best->index;
		node->routes[i].dist = best_dist;

		// now the route from dest back to this node
		if ((best == dest) && best->num_visible)
		{
			for (j=0; j<dest->num_visible; j++)
			{
				if (dest->visible_nodes[j] == node->index)
				{
					dest->routes[node->index].path = node->index;
					dest->routes[node->index].dist = best_dist;
					break;
				}
			}

			if (j < dest->num_visible)
				continue;
		}

		if (dest->routes[best->index].path > -1)
		{
			dest->routes[node->index].path = dest->routes[best->index].path;
			dest->routes[node->index].dist = dest->routes[best->index].dist + (int) VectorDistance( node->origin, best->origin );
		}
	}

	return noroute;
}

/*
	NAV_OptimizeRoutes

	Called each frame while nav_dynamic is set. Works through the node
	pairs (oi, oj) a bit at a time (nav_optimize steps per call), breaking
	looped/broken links and looking for shorter routes through visible
	nodes. Returns the number of routes that were improved.
*/
int NAV_OptimizeRoutes( active_node_data_t *active_node_data )
{
	static short	oi, oj;
	static float	last_break_link;
	int				count = 0;
	int				optimized = 0;
	int				max_count;
	short			k;
	short			path;
	node_t			*node, *vis;
	unsigned short	this_dist;

	max_count = (int) nav_optimize->value;

	for ( ; oi < active_node_data->node_count; oi++, oj=0)
	{
		if (count++ > max_count)
			return optimized;

		node = active_node_data->nodes[oi];

		for ( ; oj < active_node_data->node_count; oj++)
		{
			if (oj == oi)
				continue;

			path = node->routes[oj].path;

			if (path == oj)		// direct
				continue;

			if (path > -1)
			{
				if (active_node_data->nodes[path]->routes[oj].path == oi)
				{	// looped link
					NAV_dprintf( "Breaking looped link (%i - %i)\n", oi, path );

					if (active_node_data->nodes[node->routes[oj].path]->goal_index != oi)
						active_node_data->nodes[node->routes[oj].path]->routes[oj].path = -1;

					if (node->goal_index != node->routes[oj].path)
						node->routes[oj].path = -1;

					last_break_link = level.time;
				}
				else if (active_node_data->nodes[path]->routes[oj].path == -1)
				{	// broken link
					static float	last_fixing_msg;

					if (level.time - 0.5 > last_fixing_msg)
					{
						NAV_dprintf( "Fixing broken route (%i - %i)\n", oi, path );
						last_fixing_msg = level.time;
					}

					node->routes[oj].path = -1;
					last_break_link = level.time;
				}
			}

			if (count++ > max_count)
				return optimized;

			// don't look for shortcuts while links are being broken
			if (level.time - 3.0 <= last_break_link)
				continue;

			if (!node->num_visible)
				continue;

			for (k=0; k<node->num_visible; k++)
			{
				if (count++ > max_count)
					return optimized;

				vis = active_node_data->nodes[node->visible_nodes[k]];

				if (	(	(vis->routes[oj].path != -1)
						 ||	((vis->index == oj) && (node->routes[oj].path != oj)))
					&&	(vis->routes[oj].path != oi))
				{
					this_dist = (int) VectorDistance( node->origin, vis->origin );

					if (node->visible_nodes[k] != oj)
						this_dist += vis->routes[oj].dist;

					if (	(node->routes[oj].path == -1)
						||	(this_dist < node->routes[oj].dist - 16))
					{
						node->routes[oj].path = vis->index;
						node->routes[oj].dist = this_dist;
						active_node_data->modified = true;
						optimized++;
					}
				}
			}
		}
	}

	oi = 0;

	return optimized;
}

// ==================================================================
// Visibility / reachability tests

qboolean NAV_Visible( vec3_t src, vec3_t dest, int vis_type, int ducking )
{
	static vec3_t	vec_min_partial	= {-16, -16, -8};
	static vec3_t	vec_min_full	= {-16, -16, -24};
	static vec3_t	vec_max_ducking	= { 16,  16,  4};
	static vec3_t	vec_max_full	= { 16,  16, 48};
	static int		trace_mask		= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	float			*mins, *maxs;
	trace_t			tr;

	if (vis_type == VIS_LINE)
	{
		mins = maxs = vec3_origin;
	}
	else
	{
		if (vis_type == VIS_PARTIAL)
			mins = vec_min_partial;
		else
			mins = vec_min_full;

		if (ducking)
			maxs = vec_max_ducking;
		else
			maxs = vec_max_full;
	}

	tr = gi.trace( src, mins, maxs, dest, NULL, trace_mask | (nav_dynamic->value ? 0 : MASK_PLAYERSOLID) );

	if (tr.ent)
	{
		if (VectorCompare( tr.ent->s.origin, src ))
		{	// we hit the entity we're checking from, so ignore it
			tr = gi.trace( src, mins, maxs, dest, tr.ent, trace_mask | (nav_dynamic->value ? 0 : MASK_PLAYERSOLID) );
		}

		if (tr.ent && VectorCompare( tr.ent->s.origin, dest ))
			return true;
	}

	return (!tr.startsolid && !tr.allsolid && (tr.fraction == 1));
}

/*
	NAV_Reachable

	Walks a box from src to dest in reachable_type steps, making sure
	there's ground (and no lava/slime) at most 44 units below each step.
*/
qboolean NAV_Reachable(	vec3_t		src,			vec3_t		dest,
						byte		src_waterlevel,	byte		dest_waterlevel,
						int			ducking,		int reachable_type )
{
	static vec3_t	vec_min_reach	= {-16, -16, -8};
	static vec3_t	vec_max_ducking	= { 16,  16,  4};
	static vec3_t	vec_max_full	= { 16,  16, 32};
	static int		trace_mask		= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	float			*maxs;
	vec3_t			vec, start, end;
	float			dist, step, max_step;
	trace_t			tr;

	// only swimming counts as being in water
	if (src_waterlevel < 3)
		src_waterlevel = 0;
	if (dest_waterlevel < 3)
		dest_waterlevel = 0;

	if (src_waterlevel)
	{
		if (dest_waterlevel)
			return true;
	}
	else if (dest_waterlevel && (src[2] + 16.0 > dest[2]))
	{	// dropping into water
		return true;
	}

	if (ducking)
		maxs = vec_max_ducking;
	else
		maxs = vec_max_full;

	VectorSubtract( dest, src, vec );

	// check the midpoint first
	VectorMA( src, 0.5, vec, start );
	VectorCopy( start, end );
	end[2] -= 44;

	tr = gi.trace( start, vec_min_reach, maxs, end, NULL, trace_mask );

	if (tr.startsolid || (tr.fraction == 1) || (tr.contents & (CONTENTS_LAVA|CONTENTS_SLIME)))
		return false;

	dist = VectorLength( vec );
	step = reachable_type;

	if (step > dist)
		return true;

	VectorNormalize( vec );

	max_step = dist - 16;
	dist = 16;

	if (max_step <= 16)
		return true;

	while (1)
	{
		VectorMA( src, dist, vec, start );
		VectorCopy( start, end );
		end[2] -= 44;

		tr = gi.trace( start, vec_min_reach, maxs, end, NULL, trace_mask );

		if (tr.startsolid || (tr.fraction == 1) || (tr.contents & (CONTENTS_LAVA|CONTENTS_SLIME)))
			return false;

		dist += step;

		if (dist >= max_step)
			return true;
	}
}

void NAV_CalcNodeSurface( node_t *node )
{
	static vec3_t	vec_min		= {-16, -16, -24};
	static vec3_t	vec_max		= { 16,  16, 32};
	static int		trace_mask	= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	vec3_t			end;
	trace_t			tr;

	VectorCopy( node->origin, end );
	end[2] -= 8;

	tr = gi.trace( node->origin, vec_min, vec_max, end, NULL, trace_mask );

	node->surface = tr.surface;
}

qboolean NAV_ClearSight( edict_t *self, vec3_t dest, edict_t *dest_ent )
{
	static vec3_t	mins = {-8, -8, 0};
	static vec3_t	maxs = { 8,  8, 2};
	trace_t			tr;

	tr = gi.trace( self->s.origin, mins, maxs, dest, self, MASK_PLAYERSOLID | CONTENTS_MONSTERCLIP );

	return ((tr.ent == dest_ent) || (tr.fraction == 1));
}

int NAV_GetReachableTypeForEntity( edict_t *ent )
{
	if (ent->nav_build_data)
		return REACHABLE_THOROUGH;
	else if (ent->svflags & SVF_MONSTER)
		return REACHABLE_POOR;
	else if (ent->item)
		return REACHABLE_AVERAGE;
	else
		return REACHABLE_THOROUGH;
}

// ==================================================================
// Closest node

node_t *NAV_GetClosestNode( edict_t *ent, int vis_type, int ignore_cached, qboolean away_from_enemy )
{
	cell_node_t	*cell, *next;
	node_t		*node, *best = NULL;
	vec3_t		vec, enemy_vec;
	float		dist, best_dist, enemy_dist, dot;
	int			reachable_type;

	if (ent->enemy)
	{
		VectorSubtract( ent->enemy->s.origin, ent->s.origin, enemy_vec );
		enemy_dist = VectorNormalize( enemy_vec );
	}

	if (!ignore_cached)
	{
		if (ent->nav_data.flags & ND_STATIC)
		{
			if (ent->nav_data.cache_node)
				return ent->active_node_data->nodes[ent->nav_data.cache_node];

			// failed recently, don't search again yet
			if (ent->nav_data.cache_node_time && (level.time - 3.0 < ent->nav_data.cache_node_time))
				return NULL;
		}
		else if ((ent->nav_data.cache_node > -1) && ent->nav_data.cache_node_time)
		{
			if (level.time - 0.5 < ent->nav_data.cache_node_time)
				return ent->active_node_data->nodes[ent->nav_data.cache_node];

			// is the cached node still good?
			node = ent->active_node_data->nodes[ent->nav_data.cache_node];

			// KP-PORT: the original never sets "vec" on this path, so the
			// away-from-enemy test below read whatever was left in that stack
			// slot (usually the direction to a node from an earlier search).
			// Use the direction to the cached node, which is what it's for.
			VectorSubtract( node->origin, ent->s.origin, vec );
			VectorNormalize( vec );

			if (	(ent->nav_build_data || (node->ignore_time < level.time))
				&&	(VectorDistance( ent->s.origin, node->origin ) <= 128)
				&&	(	!(ent->svflags & SVF_MONSTER)
					 ||	!ent->enemy
					 ||	!away_from_enemy
					 ||	(enemy_dist >= 2048)
					 ||	((dot = DotProduct( vec, enemy_vec )) <= 0))
				&&	NAV_Visible( ent->s.origin, node->origin, VIS_PARTIAL, (ent->maxs[2] < 30) )
				&&	(!(ent->svflags & SVF_MONSTER) || NAV_ClearSight( ent, node->origin, NULL )))
			{
				ent->nav_data.cache_node_time = level.time;
				return node;
			}
		}
		else if (!ent->nav_build_data && (level.time - 0.2 < ent->nav_data.cache_node_time))
		{	// failed recently
			return NULL;
		}
	}

	reachable_type = NAV_GetReachableTypeForEntity( ent );

	best_dist = 999999;

	cell = ent->active_node_data->cells[NAV_GetCellIndexForAxis(ent->s.origin[0])][NAV_GetCellIndexForAxis(ent->s.origin[1])];

	while (cell)
	{
		next = cell->next;

		if (ent->nav_build_data || (cell->node->ignore_time < level.time))
		{
			VectorSubtract( cell->node->origin, ent->s.origin, vec );
			dist = VectorNormalize( vec );

			if ((ent->svflags & SVF_MONSTER) && ent->enemy && away_from_enemy)
			{	// prefer nodes that take us away from the enemy
				VectorSubtract( ent->enemy->s.origin, ent->s.origin, enemy_vec );

				if (VectorNormalize( enemy_vec ) < 2048)
				{
					dot = DotProduct( vec, enemy_vec );

					if (dot > 0)
						dist = (dot * 3.0 + 1.0) * (dist + 256.0);
				}
			}

			if (	(dist <= best_dist)
				&&	NAV_Visible( ent->s.origin, cell->node->origin, vis_type, (cell->node->node_type & NODE_DUCKING) )
				&&	(!(ent->svflags & SVF_MONSTER) || NAV_ClearSight( ent, cell->node->origin, NULL ))
				&&	NAV_Reachable( ent->s.origin, cell->node->origin, ent->waterlevel, cell->node->waterlevel, (cell->node->node_type & NODE_DUCKING), reachable_type ))
			{
				best = cell->node;
				best_dist = dist;

				if (dist < 64)
					break;
			}
		}

		cell = next;
	}

	if (best)
		ent->nav_data.cache_node = best->index;
	else
		ent->nav_data.cache_node = -1;

	ent->nav_data.cache_node_time = level.time;

	return best;
}

// ==================================================================
// Route queries

int NAV_Route_EntityToEntity(	edict_t *src, node_t *current_node,
								edict_t *dest, int vis_type, int check_all_nodes, route_t *route_out )
{
	static vec3_t	vec_min_partial	= {-16, -16, -8};
	static vec3_t	vec_min_full	= {-16, -16, -24};
	static int		trace_mask		= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	node_t			*dest_node, *src_node, *trav;
	float			dist, max_dist;
	short			path;
	int				i;

	if (dest->client)
		max_dist = 1024;
	else
		max_dist = 384;

	dist = VectorDistance( src->s.origin, dest->s.origin );

	// can we go directly there?
	if (	(dist < max_dist)
		&&	(!src->nav_build_data || (dist < 64))
		&&	NAV_Visible( src->s.origin, dest->s.origin, vis_type, (src->maxs[2] < 30) )
		&&	(!(src->svflags & SVF_MONSTER) || NAV_ClearSight( src, dest->s.origin, dest ))
		&&	NAV_Reachable( src->s.origin, dest->s.origin, src->waterlevel, dest->waterlevel, (src->maxs[2] < 30), NAV_GetReachableTypeForEntity( src ) ))
	{
		route_out->dist = (int) dist;
		route_out->path = -1;
		return ROUTE_DIRECT;
	}

	if (!(dest_node = NAV_GetClosestNode( dest, vis_type, false, false )))
	{
		route_out->path = -1;
		return ROUTE_NONE;
	}

	src_node = current_node;

	if (!src_node && !(src_node = NAV_GetClosestNode( src, vis_type, check_all_nodes, false )))
	{
		route_out->path = -1;
		return ROUTE_NONE;
	}

	if (src_node == dest_node)
	{
		route_out->dist = (int) dist;
		route_out->path = -1;
		return ROUTE_DIRECT;
	}

	if (src_node->routes[dest_node->index].path <= -1)
	{
		route_out->path = -1;
		return ROUTE_NONE;
	}

	// already heading for current_node, so aim for the next one
	if (current_node)
		src_node = src->active_node_data->nodes[src_node->routes[dest_node->index].path];

	// look ahead along the route, for a node we can go straight to
	if ((path = src_node->routes[dest_node->index].path) >= 0)
	{
		trav = src->active_node_data->nodes[path];

		for (i=0; (i<2) && trav; i++)
		{
			if (	NAV_Visible( src->s.origin, trav->origin, vis_type, (src->maxs[2] < 30) )
				&&	NAV_Reachable( src->s.origin, trav->origin, src->waterlevel, trav->waterlevel, (src->maxs[2] < 30), NAV_GetReachableTypeForEntity( src ) ))
			{
				src_node = trav;
			}

			if ((path = trav->routes[dest_node->index].path) < 0)
				break;

			trav = src->active_node_data->nodes[path];
		}
	}

	route_out->path = src_node->index;
	route_out->dist = src_node->routes[dest_node->index].dist;

	return ROUTE_INDIRECT;
}

int NAV_Route_NodeToEntity(	node_t *node,
							edict_t *dest, int vis_type, route_t *route_out )
{
	static vec3_t	vec_min_partial	= {-16, -16, -8};
	static vec3_t	vec_min_full	= {-16, -16, -24};
	static vec3_t	vec_max_ducking	= { 16,  16,  4};
	static vec3_t	vec_max_full	= { 16,  16, 32};
	static int		trace_mask		= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	node_t			*dest_node;
	float			dist;

	dist = VectorDistance( node->origin, dest->s.origin );

	if (	(dist < 400)
		&&	(!dest->nav_build_data || (dist < 64))
		&&	NAV_Visible( node->origin, dest->s.origin, vis_type, (node->node_type == NODE_DUCKING) )
		&&	NAV_Reachable( node->origin, dest->s.origin, node->waterlevel, dest->waterlevel, (node->node_type == NODE_DUCKING), NAV_GetReachableTypeForEntity( dest ) ))
	{
		route_out->dist = (int) dist;
		route_out->path = -1;
		return ROUTE_DIRECT;
	}

	if (!(dest_node = NAV_GetClosestNode( dest, vis_type, (dest->nav_build_data != NULL), false )))
	{
		route_out->path = -1;
		return ROUTE_NONE;
	}

	if (node == dest_node)
	{
		route_out->dist = (int) dist;
		route_out->path = -1;
		return ROUTE_DIRECT;
	}

	if (node->routes[dest_node->index].path <= -1)
	{
		route_out->path = -1;
		return ROUTE_NONE;
	}

	route_out->path = node->routes[dest_node->index].path;
	route_out->dist = node->routes[dest_node->index].dist;

	return ROUTE_INDIRECT;
}

int NAV_Route_EntityToNode(	edict_t *src, node_t *current_node,
							node_t *dest_node, int vis_type, int check_all_nodes, int check_direct, route_t *route_out )
{
	static vec3_t	vec_min_partial	= {-16, -16, -8};
	static vec3_t	vec_min_full	= {-16, -16, -24};
	static int		trace_mask		= MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP;
	node_t			*src_node, *trav;
	float			dist;
	short			path;
	int				i;

	if (	check_direct
		&&	((dist = VectorDistance( src->s.origin, dest_node->origin )) < 400)
		&&	(!src->nav_build_data || (dist < 64))
		&&	NAV_Visible( src->s.origin, dest_node->origin, vis_type, (src->maxs[2] < 30) )
		&&	(!(src->svflags & SVF_MONSTER) || NAV_ClearSight( src, dest_node->origin, NULL ))
		&&	NAV_Reachable( src->s.origin, dest_node->origin, src->waterlevel, dest_node->waterlevel, (src->maxs[2] < 30), NAV_GetReachableTypeForEntity( src ) ))
	{
		route_out->dist = (int) dist;
		route_out->path = -1;
		return ROUTE_DIRECT;
	}

	src_node = current_node;

	if (	(!src_node && !(src_node = NAV_GetClosestNode( src, vis_type, check_all_nodes, false )))
		||	(src_node->routes[dest_node->index].path <= -1))
	{
		route_out->path = -1;
		return ROUTE_NONE;
	}

	// already heading for current_node, so aim for the next one
	if (current_node)
		src_node = src->active_node_data->nodes[src_node->routes[dest_node->index].path];

	// look ahead along the route, for a node we can go straight to
	if ((path = src_node->routes[dest_node->index].path) >= 0)
	{
		trav = src->active_node_data->nodes[path];

		for (i=0; (i<5) && trav; i++)
		{
			if (	NAV_Visible( src->s.origin, trav->origin, vis_type, (src->maxs[2] < 30) )
				&&	NAV_Reachable( src->s.origin, trav->origin, src->waterlevel, trav->waterlevel, (src->maxs[2] < 30), NAV_GetReachableTypeForEntity( src ) ))
			{
				src_node = trav;
			}

			if ((path = trav->routes[dest_node->index].path) < 0)
				break;

			trav = src->active_node_data->nodes[path];
		}
	}

	route_out->path = src_node->index;
	route_out->dist = src_node->routes[dest_node->index].dist;

	return ROUTE_INDIRECT;
}

// ==================================================================
// Dynamic node creation (nav_dynamic 1), called for each client every frame

void NAV_EvaluateMove( edict_t *ent )
{
	nav_build_data_t	*build;
	edict_t				*jump_ent;
	node_t				*land_node, *node;
	route_t				route, route2;
	vec3_t				vec, jump_vel;
	short				node_type = 0;
	int					route_type;
	float				dist;

	if (!(build = ent->nav_build_data))
		return;

	if ((ent->movetype == MOVETYPE_NOCLIP) || (ent->solid != SOLID_BBOX))
	{
		ent->nav_build_data->flags &= ~NBD_JUMPING;
		ent->nav_build_data->current_node = NULL;
		return;
	}

	if (ent->active_node_data->node_count >= MAX_NODES - 5)
	{
		build->flags &= ~NBD_JUMPING;
		return;
	}

	if (ent->waterlevel > 2)
	{
		build->flags &= ~NBD_JUMPING;
		return;
	}

	if (!build->current_node)
	{
		ent->nav_build_data->current_node = NAV_GetClosestNode( ent, VIS_PARTIAL, true, false );

		if (!ent->nav_build_data->current_node)
		{
			NAV_CreateNode( ent, ent->s.origin, vec3_origin, NODE_NORMAL, -1, ent->waterlevel );
			goto done;
		}
	}

	// riding a moving platform
	if (	ent->groundentity
		&&	ent->groundentity->use
		&&	!VectorCompare( ent->groundentity->velocity, vec3_origin ))
	{
		goto done;
	}

	// ducking/standing
	if (ent->maxs[2] != ent->nav_build_data->last_max_z)
	{
		if (ent->maxs[2] < 30)
		{
			VectorCopy( ent->s.origin, ent->nav_build_data->ducking_org );
		}
		else if (ent->nav_build_data->flags & NBD_DUCK_NEWPATH)
		{
			NAV_CreateNode( ent, ent->s.origin, vec3_origin, NODE_DUCKING, -1, ent->waterlevel );
			ent->nav_build_data->flags &= ~NBD_DUCK_NEWPATH;
		}
	}

	if (!ent->groundentity && (ent->waterlevel < 3) && ent->nav_build_data->old_groundentity)
	{	// just left the ground, remember where from
		VectorCopy( ent->nav_build_data->old_org, ent->nav_build_data->jump_ent->s.origin );
		VectorCopy( ent->velocity, ent->nav_build_data->jump_ent->velocity );
		VectorCopy( ent->s.angles, ent->nav_build_data->jump_ent->s.angles );
		ent->nav_build_data->jump_ent->waterlevel = ent->waterlevel;

		ent->nav_build_data->flags |= NBD_JUMPING;
	}
	else if (	!ent->nav_build_data->old_groundentity
			 &&	ent->groundentity
			 &&	(ent->nav_build_data->flags & NBD_JUMPING)
			 &&	(jump_ent = ent->nav_build_data->jump_ent)
			 &&	((double)jump_ent->s.origin[2] - ent->s.origin[2] < 512)
			 &&	(	!NAV_Route_EntityToEntity( jump_ent, NULL, ent, VIS_PARTIAL, true, &route )
				 ||	!NAV_Route_NodeToEntity( ent->nav_build_data->current_node, ent, VIS_PARTIAL, &route2 )
				 ||	(route.dist > (short)(int)(VectorDistance( ent->nav_build_data->jump_ent->s.origin, ent->s.origin ) * 4.0 + 512.0))))
	{	// just landed, and there's no (reasonable) route back, so we need jump nodes

		if (	(jump_ent->s.origin[2] > ent->s.origin[2])
			&&	NAV_Visible( jump_ent->s.origin, ent->s.origin, VIS_PARTIAL, (ent->maxs[2] < 30) )
			&&	NAV_Reachable( jump_ent->s.origin, ent->s.origin, jump_ent->waterlevel, ent->waterlevel, (ent->maxs[2] < 30), REACHABLE_THOROUGH )
			&&	NAV_Reachable( ent->s.origin, jump_ent->s.origin, ent->waterlevel, jump_ent->waterlevel, (ent->maxs[2] < 30), REACHABLE_THOROUGH ))
		{	// it's just a drop we can walk back up, so normal nodes will do
			NAV_CreateNode( ent, jump_ent->s.origin, vec3_origin, (short)(NODE_DUCKING * (ent->maxs[2] < 30)), -1, jump_ent->waterlevel );
			NAV_CreateNode( ent, ent->s.origin, vec3_origin, (short)(NODE_DUCKING * (ent->maxs[2] < 30)), -1, ent->waterlevel );

			ent->nav_build_data->flags &= ~NBD_JUMPING;
		}
		else
		{
			land_node = NAV_CreateNode( ent, ent->s.origin, vec3_origin, (short)((NODE_DUCKING * (ent->maxs[2] < 30)) | NODE_LANDING), -1, ent->waterlevel );
			NAV_CreateNode( ent, jump_ent->s.origin, jump_ent->velocity, (short)((NODE_DUCKING * (ent->maxs[2] < 30)) | NODE_JUMP), land_node->index, jump_ent->waterlevel );

			// can we jump back up again?
			if (ent->s.origin[2] + 32.0 - VectorDistance( ent->nav_build_data->jump_ent->s.origin, ent->s.origin ) * 0.5 > ent->nav_build_data->jump_ent->s.origin[2])
			{
				VectorScale( ent->velocity, -2, jump_vel );

				if (jump_vel[2] > 100)
					jump_vel[2] = 310;
				else if (jump_vel[2] < 80)
					jump_vel[2] = 80;

				// make sure the nodes are created in time-order
				level.time -= 0.01;

				node = NAV_CreateNode( ent, jump_ent->s.origin, vec3_origin, (short)((NODE_DUCKING * (ent->maxs[2] < 30)) | NODE_LANDING), -1, jump_ent->waterlevel );
				NAV_CreateNode( ent, ent->s.origin, jump_vel, (short)((NODE_DUCKING * (ent->maxs[2] < 30)) | NODE_JUMP), node->index, ent->waterlevel );
				NAV_CalculateRoutes( ent->active_node_data, node );

				level.time += 0.01;
			}

			NAV_CalculateRoutes( ent->active_node_data, land_node );

			ent->nav_build_data->flags &= ~NBD_JUMPING;
		}
	}
	else if ((ent->nav_build_data->flags & NBD_JUMPING) && ent->groundentity)
	{
		ent->nav_build_data->flags &= ~NBD_JUMPING;
	}

	// are we still close to the current node?
	VectorSubtract( ent->nav_build_data->current_node->origin, ent->s.origin, vec );

	if (	!ent->groundentity
		||	(	(VectorLength( vec ) <= 128)
			 &&	NAV_Visible( ent->s.origin, ent->nav_build_data->current_node->origin, VIS_FULL, (ent->nav_build_data->current_node->node_type & NODE_DUCKING) )
			 &&	NAV_Reachable( ent->nav_build_data->current_node->origin, ent->s.origin, ent->nav_build_data->current_node->waterlevel, ent->waterlevel, (ent->nav_build_data->current_node->node_type & NODE_DUCKING), REACHABLE_THOROUGH )))
	{
		goto done;
	}

	route_type = NAV_Route_NodeToEntity( ent->nav_build_data->current_node, ent, VIS_PARTIAL, &route );

	if (route_type)
	{
		if (route_type == ROUTE_INDIRECT)
		{
			if (VectorDistance( ent->active_node_data->nodes[ent->nav_data.cache_node]->origin, ent->s.origin ) <= 128)
			{	// switch to the closer node
				dist = VectorDistance( ent->active_node_data->nodes[ent->nav_data.cache_node]->origin, ent->s.origin );

				if (VectorDistance( ent->nav_build_data->current_node->origin, ent->s.origin ) > dist)
					ent->nav_build_data->current_node = ent->active_node_data->nodes[ent->nav_data.cache_node];

				goto done;
			}
		}
		else if ((route_type != ROUTE_DIRECT) || (VectorDistance( ent->nav_build_data->current_node->origin, ent->s.origin ) <= 128))
		{
			goto done;
		}
	}

	// drop a new node where we were last frame
	if (ent->maxs[2] < 30)
	{
		node_type = NODE_DUCKING;

		if (!(ent->nav_build_data->flags & NBD_DUCK_NEWPATH))
		{	// start the ducking path where we started ducking
			NAV_CreateNode( ent, ent->nav_build_data->ducking_org, vec3_origin, NODE_DUCKING, -1, ent->waterlevel );
			ent->nav_build_data->flags |= NBD_DUCK_NEWPATH;
		}
	}

	NAV_CreateNode( ent, ent->nav_build_data->old_org, vec3_origin, node_type, -1, ent->waterlevel );

done:

	ent->nav_build_data->old_groundentity = ent->groundentity;
	ent->nav_build_data->last_max_z = ent->maxs[2];
	VectorCopy( ent->s.origin, ent->nav_build_data->old_org );
}
