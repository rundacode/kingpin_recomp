// ==================================================================
//
//	Character Navigation System (CNS)
//
//	g_nav_cells.c -- the cell grid, used to find nodes near a position
//
// KP-PORT: decompiled from the SDK's NavLib.lib (see g_nav.c).
//
// ==================================================================

#include "g_local.h"

void NAV_CreateCellNode( node_t *node, cell_node_t **cell );

/*
	NAV_GetCellIndexForAxis

	Returns the cell row/column (0..CELL_AXIS_SUBDIVISION-1) that a
	world coordinate falls into.
*/
int	NAV_GetCellIndexForAxis( float pos )
{
	// written as !(pos >= ...) so a NaN clamps to the low edge like the
	// original's x87 compare does (plain '<' would index cells[] with garbage)
	if (!(pos >= -MAX_MAP_AXIS))
		pos = -MAX_MAP_AXIS + 1;
	else if (pos > MAX_MAP_AXIS)
		pos = MAX_MAP_AXIS - 1;

	// KP-PORT: the original evaluates this on the x87 stack; doing it in
	// double gives the same result with SSE2 code (in float, a node near a
	// cell edge can land in the neighbouring cell)
	return (int) floor( (double)pos * (double)(1.0f / MAX_MAP_AXIS) * (CELL_AXIS_SUBDIVISION / 2) + (CELL_AXIS_SUBDIVISION / 2) + 0.5 );
}

/*
	NAV_CreateCellNode

	Links a new cell_node for this node, at the head of the cell's list.
*/
void NAV_CreateCellNode( node_t *node, cell_node_t **cell )
{
	cell_node_t	*cell_node;

	cell_node = gi.TagMalloc( sizeof(cell_node_t), TAG_GAME );
	cell_node->node = node;
	cell_node->next = *cell;
	*cell = cell_node;
}

/*
	NAV_AddNodeToCells

	Adds the node to its own cell, and to the neighbouring cells it's
	closest to (the node is in up to MAX_CELLS_PER_NODE cells).
*/
void NAV_AddNodeToCells( active_node_data_t *active_node_data, node_t *node )
{
	int		x, y;
	int		dx, dy;

	x = NAV_GetCellIndexForAxis( node->origin[0] );
	y = NAV_GetCellIndexForAxis( node->origin[1] );

	NAV_CreateCellNode( node, &active_node_data->cells[x][y] );

	// which side of the cell centre are we on? (in double, see above)
	if ((double)x < (double)node->origin[0] * (double)(1.0f / MAX_MAP_AXIS) * (CELL_AXIS_SUBDIVISION / 2) + (CELL_AXIS_SUBDIVISION / 2))
		dx = (x + 1 < CELL_AXIS_SUBDIVISION);
	else
		dx = -(x - 1 >= 0);

	if ((double)y < (double)node->origin[1] * (double)(1.0f / MAX_MAP_AXIS) * (CELL_AXIS_SUBDIVISION / 2) + (CELL_AXIS_SUBDIVISION / 2))
		dy = (y + 1 < CELL_AXIS_SUBDIVISION);
	else
		dy = -(y - 1 >= 0);

	if (dx)
		NAV_CreateCellNode( node, &active_node_data->cells[x + dx][y] );

	if (dy)
		NAV_CreateCellNode( node, &active_node_data->cells[x][y + dy] );

	if (dx && dy)
		NAV_CreateCellNode( node, &active_node_data->cells[x + dx][y + dy] );
}
