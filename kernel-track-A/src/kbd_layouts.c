/* src/kbd_layouts.c - keyboard layouts for PS/2 set-1 scancodes 0..57. */
#ifdef KBD_LAYOUTS_NO_KERNEL_H /* defined only by the host test */
#include <stdint.h>
#include <stdbool.h>
#else
#include "kernel.h"
#endif
#include "kbd_layouts.h"

#define KBD_MAP_SIZE 58u

/*
 * Each layout is described by its key rows. Keys that never move (Esc, \b,
 * \t, \n, space, keypad *) are handled in kbd_map() for every layout.
 *   num  : scancodes 0x02..0x0D (12 keys)
 *   top  : scancodes 0x10..0x1B (12 keys)
 *   home : scancodes 0x1E..0x29 (12 keys)
 *   bot  : scancodes 0x2C..0x35 (10 keys)
 *   bslash : scancode 0x2B (key left of Enter on US boards)
 */
struct kbd_layout {
    const char *name;
    char num_l[13], num_u[13];
    char top_l[13], top_u[13];
    char home_l[13], home_u[13];
    char bot_l[11], bot_u[11];
    char bslash_l, bslash_u;
};

static const struct kbd_layout layouts[KBD_COUNT] = {
    [KBD_US] = {
        .name = "US",
        .num_l = "1234567890-=",  .num_u = "!@#$%^&*()_+",
        .top_l = "qwertyuiop[]",  .top_u = "QWERTYUIOP{}",
        .home_l = "asdfghjkl;'`", .home_u = "ASDFGHJKL:\"~",
        .bot_l = "zxcvbnm,./",    .bot_u = "ZXCVBNM<>?",
        .bslash_l = '\\',         .bslash_u = '|',
    },
    [KBD_UK] = {
        .name = "UK",
        .num_l = "1234567890-=",  .num_u = "!\"#$%^&*()_+",
        .top_l = "qwertyuiop[]",  .top_u = "QWERTYUIOP{}",
        .home_l = "asdfghjkl;'`", .home_u = "ASDFGHJKL:@~",
        .bot_l = "zxcvbnm,./",    .bot_u = "ZXCVBNM<>?",
        .bslash_l = '#',          .bslash_u = '~',
    },
    [KBD_DVORAK] = {
        .name = "Dvorak",
        .num_l = "1234567890[]",  .num_u = "!@#$%^&*(){}",
        .top_l = "',.pyfgcrl/=",  .top_u = "\"<>PYFGCRL?+",
        .home_l = "aoeuidhtns-`", .home_u = "AOEUIDHTNS_~",
        .bot_l = ";qjkxbmwvz",    .bot_u = ":QJKXBMWVZ",
        .bslash_l = '\\',         .bslash_u = '|',
    },
    [KBD_COLEMAK] = {
        .name = "Colemak",
        .num_l = "1234567890-=",  .num_u = "!@#$%^&*()_+",
        .top_l = "qwfpgjluy;[]",  .top_u = "QWFPGJLUY:{}",
        .home_l = "arstdhneio'`", .home_u = "ARSTDHNEIO\"~",
        .bot_l = "zxcvbkm,./",    .bot_u = "ZXCVBKM<>?",
        .bslash_l = '\\',         .bslash_u = '|',
    },
};

static int current_layout = KBD_US;

int kbd_layout_count(void) { return KBD_COUNT; }

const char *kbd_layout_name(int id)
{
    if (id < 0 || id >= KBD_COUNT) return "Invalid";
    return layouts[id].name;
}

int kbd_get_layout(void) { return current_layout; }

bool kbd_set_layout(int id)
{
    if (id < 0 || id >= KBD_COUNT) return false;
    current_layout = id;
    return true;
}

char kbd_map(uint8_t scancode, bool shift)
{
    const struct kbd_layout *l = &layouts[current_layout];
    unsigned sc = scancode;

    if (sc >= KBD_MAP_SIZE) return 0;

    switch (sc) {
    case 0x01: return 27;    /* Esc */
    case 0x0E: return '\b';
    case 0x0F: return '\t';
    case 0x1C: return '\n';
    case 0x37: return '*';   /* keypad * (was in the original US table) */
    case 0x39: return ' ';
    default:   break;
    }

    if (sc >= 0x02 && sc <= 0x0D) return shift ? l->num_u[sc - 0x02] : l->num_l[sc - 0x02];
    if (sc >= 0x10 && sc <= 0x1B) return shift ? l->top_u[sc - 0x10] : l->top_l[sc - 0x10];
    if (sc >= 0x1E && sc <= 0x29) return shift ? l->home_u[sc - 0x1E] : l->home_l[sc - 0x1E];
    if (sc == 0x2B) return shift ? l->bslash_u : l->bslash_l;
    if (sc >= 0x2C && sc <= 0x35) return shift ? l->bot_u[sc - 0x2C] : l->bot_l[sc - 0x2C];

    return 0; /* modifiers and other keys with no character */
}
