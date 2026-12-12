#ifndef CLAY_LIVE_BLOCK_H
#define CLAY_LIVE_BLOCK_H

#include "clay/str.h"

/* Zero-init. Only the transcript owner draws or advances. Report every row
   advanced after the block, or settle before unknown-height output. A settled
   block can also be settled by a worker before a prompt; it is a no-op. */
typedef struct {
    char **drawn;
    size_t count, distance;
    int width, height;
} ClayLiveBlock;

/* Maximum block height, leaving room for the transcript cursor and UI below. */
size_t clay_live_block_capacity(void);
/* At column zero on a transcript boundary, with below rendering disabled.
   First draw reserves the rows; subsequent draws update only changed rows. */
void clay_live_block_draw(ClayLiveBlock *block, const ClayStr *rows, size_t count);
void clay_live_block_advance(ClayLiveBlock *block, size_t rows);
/* Forget the drawing, leaving the screen and cursor untouched. */
void clay_live_block_settle(ClayLiveBlock *block);

#endif
