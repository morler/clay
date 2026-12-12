#include "clay/live_block.h"

#include "clay/color.h"
#include "clay/task.h"
#include "clay/term.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

size_t clay_live_block_capacity(void) {
    int height = clay_term_height();
    return clay_term_is_interactive() && height >= 4 ? (size_t)height - 2 : 0;
}

void clay_live_block_settle(ClayLiveBlock *block) {
    if (!block->drawn) return;
    for (size_t i = 0; i < block->count; i++) free(block->drawn[i]);
    free(block->drawn);
    *block = (ClayLiveBlock){0};
}

void clay_live_block_advance(ClayLiveBlock *block, size_t rows) {
    if (!block->height) return;
    block->distance += rows;
    /* A pinned status row can also scroll the screen by one. */
    if (block->distance >= (size_t)block->height - 1)
        clay_live_block_settle(block);
}

static void write_row(const char *text, int width) {
    int room = width - 1; /* never leave the terminal in wrap-pending mode */
    if (room <= 0) return;
    if (clay_utf8_width(text) > (size_t)room) {
        clay_term_write_clipped(text, room - 1);
        fputs("…", stdout);
    } else {
        fputs(text, stdout);
    }
    fputs(clay_color(CLAY_RESET), stdout);
}

void clay_live_block_draw(ClayLiveBlock *block, const ClayStr *rows, size_t count) {
    if (!count) {
        clay_live_block_settle(block);
        return;
    }
    int width = clay_term_width(), height = clay_term_height();
    int interactive = clay_term_is_interactive();
    int live = interactive && height >= 4 && count <= (size_t)height - 2;
    if (block->count != count || block->width != width ||
        block->height != (live ? height : 0))
        clay_live_block_settle(block);
    int redraw = live && block->count;
    if (!block->count) {
        block->drawn = calloc(count, sizeof(*block->drawn));
        if (block->drawn) {
            block->count = count;
            block->width = width;
            block->height = live ? height : 0;
            block->distance = count;
        }
    }
    if (interactive) clay_task_render_pause();
    int established = 1;
    for (size_t i = 0; i < count; i++) {
        const char *text = rows[i].data ? rows[i].data : "";
        char *shown = block->drawn ? block->drawn[i] : NULL;
        if (shown && strcmp(shown, text) == 0) continue;
        int offset = redraw ? (int)(block->distance - i) : 0;
        if (redraw) {
            clay_term_cursor_up(offset);
            clay_term_clear_line();
        }
        write_row(text, width);
        if (redraw) {
            clay_term_cursor_down(offset);
            fputc('\r', stdout);
        } else if (live) {
            clay_term_row_enter((int)i + 1, &established);
        } else {
            fputc('\n', stdout);
        }
        if (block->drawn) {
            free(shown);
            block->drawn[i] = strdup(text);
        }
    }
    fflush(stdout);
    if (interactive) clay_task_render_resume();
}
