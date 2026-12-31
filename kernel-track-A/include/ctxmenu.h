#pragma once
#include <stdint.h>
#include <stdbool.h>

/* Adaptive context-menu core (Workstream A). Declarative action registry + deterministic ranking.
 * The registry (a table of ctx_action_t) lives with the code that owns the callbacks (gui.c); this module only
 * decides WHICH actions apply to a target and in WHAT ORDER. No rendering, no business logic. */
#define CTX_TARGET_DESKTOP    (1u << 0)
#define CTX_TARGET_FILE       (1u << 1)   /* file/folder/app/window/selection/dock targets are defined now so action */
#define CTX_TARGET_FOLDER     (1u << 2)   /* tables can declare them, but nothing offers them until a File Manager */
#define CTX_TARGET_APP        (1u << 3)   /* and a real object model exist. */
#define CTX_TARGET_WINDOW     (1u << 4)
#define CTX_TARGET_SELECTION  (1u << 5)
#define CTX_TARGET_DOCK_ITEM  (1u << 6)
#define CTX_MAX_ITEMS 12

typedef struct {
    const char *id;               /* stable ID, e.g. "desktop.launcher" (usage stats and pins key off it) */
    const char *label;
    uint32_t    targets;          /* CTX_TARGET_* mask this action applies to */
    bool      (*enabled)(void);   /* NULL = always available; false = omitted from the menu */
    void      (*run)(void);
} ctx_action_t;

/* Fill out[] with indices into tbl of the actions to show for `target` (max <= CTX_MAX_ITEMS). Returns the count.
 * Order: pinned first (pin order), then most-used, then most-recently-used, then registry order (deterministic fallback).
 * Ranking only reorders: an applicable, enabled action is never dropped because of it. */
int  ctxmenu_build(const ctx_action_t *tbl, int n, uint32_t target, int *out, int max);
void ctxmenu_record_use(const char *id, uint32_t now_ticks);
bool ctxmenu_pin(const char *id, bool pinned);       /* false if the id is unknown to the stats table and the table is full */
void ctxmenu_reset(void);                            /* forget usage and pins (tests, "reset personalisation") */
