// ==================================================================
//
//	Character Navigation System (CNS)
//
//	g_nav_io.c -- reading/writing the node files (navdata\<map>.nav),
//	route distances, and linking nodes to buttons/platforms
//
// KP-PORT: decompiled from the SDK's NavLib.lib (see g_nav.c).
//
// ==================================================================

#include "g_local.h"

#include <direct.h>		// _mkdir

int		version;			// version of the file being read
int		recursion_count;	// NAV_CalculateRouteDistance() loop guard

// KP-PORT: the original builds the paths in 64-byte buffers, which a long
// basedir would overflow. The contents are the same.
#define	NAV_MAX_PATH	256

// ==================================================================
// Writing

void NAV_WriteNode( FILE *f, active_node_data_t *active_node_data, node_t *node )
{
	int		i, j;
	byte	vis_index;
	byte	out_byte = 0;
	int		high_done = false;

	fwrite( &node->timestamp,	4, 1, f );
	fwrite( node->origin,		12, 1, f );
	fwrite( node->jump_vel,		12, 1, f );
	fwrite( &node->node_type,	2, 1, f );
	fwrite( &node->goal_index,	2, 1, f );
	fwrite( &node->waterlevel,	1, 1, f );
	fwrite( &node->yaw,			2, 1, f );
	fwrite( &node->cast_group,	1, 1, f );
	fwrite( node->visible_nodes, sizeof(short) * MAX_VIS_NODES, 1, f );
	fwrite( &node->num_visible,	2, 1, f );

	// routes are stored as 4-bit indexes into visible_nodes (1 + index,
	// 0 for no route), two per byte, first one in the high nibble
	for (i=0; i<active_node_data->node_count; i++)
	{
		vis_index = 0;

		if ((node->index != i) && (node->routes[i].path > -1))
		{
			for (j=0; j<node->num_visible; j++)
			{
				if (node->visible_nodes[j] == node->routes[i].path)
					break;
			}

			if (j < node->num_visible)
				vis_index = j + 1;

			if (!vis_index)
				gi.dprintf( "NAV_WriteNode: unreachable path index in route (%i - %i)\n", node->index, i );
		}

		if (high_done)
		{
			out_byte += vis_index;
			fwrite( &out_byte, 1, 1, f );
			out_byte = 0;
		}
		else
		{
			out_byte += (vis_index << 4);
		}

		high_done = !high_done;
	}

	if (high_done)
		fwrite( &out_byte, 1, 1, f );
}

void NAV_WriteActiveNodes( active_node_data_t *active_node_data, char *unitname )
{
	cvar_t	*game_dir;
	char	dir[NAV_MAX_PATH], filename[NAV_MAX_PATH];
	FILE	*f;
	int		i;

	game_dir = gi.cvar( "game", "", 0 );

	strcpy( dir, gi.cvar( "basedir", "", 0 )->string );
	strcat( dir, DIR_SLASH );

	if (strlen( game_dir->string ))
		strcat( dir, game_dir->string );
	else
		strcat( dir, "main" );

	strcat( dir, DIR_SLASH );
	strcat( dir, ROUTE_SUBDIR );

	_mkdir( dir );

	strcpy( filename, dir );
	strcat( filename, DIR_SLASH );
	strcat( filename, unitname );
	strcat( filename, "." );
	strcat( filename, ROUTE_EXT );

	f = fopen( filename, "wb" );

	if (!f)
		gi.error( "Couldn't open %s for writing.", filename );

	i = ROUTE_VERSION;
	fwrite( &i, sizeof(int), 1, f );

	fwrite( &active_node_data->node_count, sizeof(short), 1, f );

	for (i=0; i<active_node_data->node_count; i++)
		NAV_WriteNode( f, active_node_data, active_node_data->nodes[i] );

	fclose( f );

	active_node_data->modified = false;

	if (nav_debug->value)
		gi.dprintf( "Saved nodes.\n\n" );
}

// ==================================================================
// Reading

void NAV_ReadNode( FILE *f, active_node_data_t *active_node_data, node_t *node )
{
	int		i;
	byte	in_byte;

	fread( &node->timestamp,	4, 1, f );
	fread( node->origin,		12, 1, f );
	fread( node->jump_vel,		12, 1, f );
	fread( &node->node_type,	2, 1, f );
	fread( &node->goal_index,	2, 1, f );
	fread( &node->waterlevel,	1, 1, f );
	fread( &node->yaw,			2, 1, f );

	if (version >= 4)
		fread( &node->cast_group, 1, 1, f );

	if (version >= 2)
		fread( node->visible_nodes, sizeof(short) * MAX_VIS_NODES, 1, f );
	else	// version 1 had 16 visible nodes (this runs into num_visible, which is read next)
		fread( node->visible_nodes, 16, 2, f );

	fread( &node->num_visible, 2, 1, f );

	if (version >= 2)
	{	// two 4-bit visible_nodes indexes per byte
		for (i=0; i<active_node_data->node_count; i++)
		{
			fread( &in_byte, 1, 1, f );

			if (in_byte >> 4)
				node->routes[i].path = node->visible_nodes[(in_byte >> 4) - 1];
			else
				node->routes[i].path = -1;
			node->routes[i].dist = 0;

			if (++i == active_node_data->node_count)
				break;

			if (in_byte & 15)
				node->routes[i].path = node->visible_nodes[(in_byte & 15) - 1];
			else
				node->routes[i].path = -1;
			node->routes[i].dist = 0;
		}
	}
	else
	{	// one byte per route, 255 for no route
		for (i=0; i<active_node_data->node_count; i++)
		{
			fread( &in_byte, 1, 1, f );

			if (in_byte == 255)
				node->routes[i].path = -1;
			else
				node->routes[i].path = node->visible_nodes[in_byte];
			node->routes[i].dist = 0;
		}
	}

	NAV_FindGoalEnt( node );
}

void NAV_ReadActiveNodes( active_node_data_t *active_node_data, char *unitname )
{
	char	*dirs[] = {"basedir", "cddir", NULL};
	char	game_dir[64];
	char	dir[NAV_MAX_PATH], filename[NAV_MAX_PATH];
	char	*game;
	FILE	*f;
	int		i;
	int		tried_main = false;

	NAV_InitActiveNodes( active_node_data );

	game = gi.cvar( "game", "", 0 )->string;

	if (strlen( game ))
		strcpy( game_dir, game );
	else
		strcpy( game_dir, "main" );

	while (1)
	{
		for (i=0; dirs[i]; i++)
		{
			strcpy( dir, gi.cvar( dirs[i], ".", 0 )->string );
			strcat( dir, DIR_SLASH );
			strcat( dir, game_dir );
			strcat( dir, DIR_SLASH );
			strcat( dir, ROUTE_SUBDIR );

			strcpy( filename, dir );
			strcat( filename, DIR_SLASH );
			strcat( filename, unitname );
			strcat( filename, "." );
			strcat( filename, ROUTE_EXT );

			if ((f = fopen( filename, "rb" )))
				goto found;
		}

		// not in the mod's directory, try main
		if (tried_main || !strcmp( game_dir, "main" ))
			return;

		strcpy( game_dir, "main" );
		tried_main = true;
	}

found:

	fread( &version, sizeof(int), 1, f );

	if (version >= 3)
	{
		fread( &active_node_data->node_count, sizeof(short), 1, f );

		for (i=0; i<active_node_data->node_count; i++)
		{
			active_node_data->nodes[i] = gi.TagMalloc( sizeof(node_t), TAG_GAME );
			memset( active_node_data->nodes[i], 0, sizeof(node_t) );
			active_node_data->nodes[i]->index = i;

			NAV_ReadNode( f, active_node_data, active_node_data->nodes[i] );
			NAV_AddNodeToCells( active_node_data, active_node_data->nodes[i] );
		}
	}

	fclose( f );

	NAV_CalculateDistances( active_node_data );

	active_node_data->modified = false;

	if (nav_debug->value)
		gi.dprintf( "%i nodes loaded, %ik used\n", active_node_data->node_count,
			(active_node_data->node_count * (sizeof(node_t) + sizeof(cell_node_t) * MAX_CELLS_PER_NODE) + sizeof(int)) / 1024 );
}

// ==================================================================
// Goal entities (buttons and platforms)

void NAV_FindGoalEnt( node_t *node )
{
	edict_t	*trav, *best = NULL;
	float	dist, best_dist;
	vec3_t	vec;

	if (node->node_type & NODE_BUTTON)
	{
		best_dist = 99999;

		trav = NULL;
		while ((trav = G_Find( trav, FOFS(classname), "func_button" )))
		{
			if (trav->deadflag)		// already claimed by a node
				continue;

			dist = VectorDistance( node->origin, trav->mins );
			if (dist < best_dist)
			{
				best_dist = dist;
				best = trav;
			}

			dist = VectorDistance( node->origin, trav->maxs );
			if (dist < best_dist)
			{
				best_dist = dist;
				best = trav;
			}
		}

		if (best_dist < 256)
		{
			node->goal_ent = best;

			best->deadflag = 1;
			best->nav_data.cache_node = node->index;
			best->nav_data.flags |= ND_STATIC;
			best->nav_data.cache_node = node->index;
		}
		else if (developer->value)
		{
			gi.dprintf( "NAV: Unable to locate a button to match button node\n" );
		}
	}
	else if (node->node_type & NODE_PLAT)
	{
		best_dist = 99999;

		// mark the path_corner at the top of the plat
		trav = NULL;
		while ((trav = G_Find( trav, FOFS(classname), "path_corner" )))
		{
			if (trav->deadflag)
				continue;

			if (trav->s.origin[2] > node->origin[2])
				continue;

			VectorSubtract( trav->s.origin, node->origin, vec );
			dist = VectorLength( vec );
			if (dist < best_dist)
			{
				best_dist = dist;
				best = trav;
			}
		}

		if (best_dist < 512)
		{
			best->deadflag = 1;
			best->nav_data.cache_node = node->index;
		}
		else
		{
			gi.dprintf( "NAV: Unable to locate a path_corner to mark\n" );
		}

		// now find the platform itself (continuing on from the path_corner distance)
		trav = NULL;
		while ((trav = G_Find( trav, FOFS(classname), "func_train" )))
		{
			if (trav->deadflag)
				continue;

			vec[0] = trav->absmax[0] - node->origin[0];
			vec[1] = trav->absmax[1] - node->origin[1];
			vec[2] = 0;
			dist = VectorLength( vec );
			if (dist < best_dist)
			{
				best_dist = dist;
				best = trav;
			}
		}

		trav = NULL;
		while ((trav = G_Find( trav, FOFS(classname), "func_lift" )))
		{
			if (trav->deadflag)
				continue;

			vec[0] = trav->absmax[0] - node->origin[0];
			vec[1] = trav->absmax[1] - node->origin[1];
			vec[2] = 0;
			dist = VectorLength( vec );
			if (dist < best_dist)
			{
				best_dist = dist;
				best = trav;
			}
		}

		if (best_dist < 512)
		{
			node->goal_ent = best;
			best->nav_data.cache_node = node->index;
		}
		else if (developer->value)
		{
			gi.dprintf( "NAV: Unable to locate a plat to attach to node\n" );
		}
	}
}

// ==================================================================
// Route distances (not stored in the file)

int NAV_CalculateRouteDistance( active_node_data_t *active_node_data, node_t *src, node_t *dest )
{
	int		dist;

	if (src->routes[dest->index].dist)
		return src->routes[dest->index].dist;

	if (src->routes[dest->index].path < 0)
	{
		if (nav_debug->value)
			gi.dprintf( "NAV_CalculateRouteDistance: Route has broken chain.\n" );
		return -1;
	}

	if (recursion_count++ > active_node_data->node_count + 1)
	{
		if (nav_debug->value)
			gi.dprintf( "NAV_CalculateRouteDistance: Recursive link, breaking.\n" );
		src->routes[dest->index].path = -1;
		return -1;
	}

	dist = NAV_CalculateRouteDistance( active_node_data, active_node_data->nodes[src->routes[dest->index].path], dest );

	if (dist < 0)
	{
		src->routes[dest->index].path = -1;
		return -1;
	}

	if (dist >= 60000)
		dist = 60000;

	src->routes[dest->index].dist = dist + src->routes[src->routes[dest->index].path].dist;

	return src->routes[dest->index].dist;
}

void NAV_CalculateDistances( active_node_data_t *active_node_data )
{
	short	i, j;
	node_t	*node;

	if (!active_node_data->node_count)
		return;

	// distances to the visible nodes
	for (i=0; i<active_node_data->node_count; i++)
	{
		node = active_node_data->nodes[i];

		if (!node->num_visible)
			continue;

		for (j=0; j<node->num_visible; j++)
		{
			node->routes[node->visible_nodes[j]].path = node->visible_nodes[j];
			node->routes[node->visible_nodes[j]].dist = (int) VectorDistance( node->origin, active_node_data->nodes[node->visible_nodes[j]]->origin );

			if (!node->routes[node->visible_nodes[j]].dist)
				node->routes[node->visible_nodes[j]].dist = 1;
		}
	}

	// then follow the routes to get the rest
	for (i=0; i<active_node_data->node_count; i++)
	{
		node = active_node_data->nodes[i];

		if (!node->num_visible)
			continue;

		for (j=0; j<active_node_data->node_count; j++)
		{
			if ((i != j) && !node->routes[j].dist && (node->routes[j].path >= 0))
			{
				recursion_count = 0;

				if (NAV_CalculateRouteDistance( active_node_data, node, active_node_data->nodes[j] ) < 0)
				{
					node->routes[j].path = -1;
					node->routes[j].dist = 0;
				}
			}
		}
	}
}
