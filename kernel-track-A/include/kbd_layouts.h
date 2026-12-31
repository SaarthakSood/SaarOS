#pragma once
/* Keyboard layouts (src/kbd_layouts.c). Scancodes are PS/2 set-1 make codes 0..57 (same numbers as Linux evdev KEY_* for these keys). */
enum { KBD_US, KBD_UK, KBD_DVORAK, KBD_COLEMAK, KBD_COUNT };
int         kbd_layout_count(void);
const char *kbd_layout_name(int id);
int         kbd_get_layout(void);
bool        kbd_set_layout(int id);              /* false = invalid id, layout unchanged */
char        kbd_map(uint8_t scancode, bool shift);   /* 0 = no character */
