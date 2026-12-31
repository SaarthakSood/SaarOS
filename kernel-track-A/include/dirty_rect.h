#ifndef SAAROS_DIRTY_RECT_H
#define SAAROS_DIRTY_RECT_H
/* Dirty-rectangle set for a software-rendered screen (drafted by Gemini/Grok, reviewed). Not wired into gui.c / gfx_flip yet. */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define DIRTY_MAX_RECTS 16

typedef struct { int x, y, w, h; } drect_t;
typedef struct { drect_t r[DIRTY_MAX_RECTS]; int n; } dirty_t;

void dirty_clear(dirty_t *d);
void dirty_add(dirty_t *d, int x, int y, int w, int h, int screen_w, int screen_h);
bool dirty_empty(const dirty_t *d);
int dirty_count(const dirty_t *d);
drect_t dirty_get(const dirty_t *d, int i);
#endif
