#include "kernel.h"
#include "port.h"

/* PS/2 set-1 scancodes; the character tables live in kbd_layouts.c (US, UK, Dvorak, Colemak) */

#define BUF 256
static volatile char buf[BUF];
static volatile uint32_t head, tail;
static bool shift, caps, ext, ctrl, alt, super_;

static void push(char c) {
    uint32_t n = (head + 1) % BUF;
    if (n != tail) { buf[head] = c; head = n; }
}

void keyboard_feed(uint8_t sc) {
    if (sc == 0xE0) { ext = true; return; }
    bool e = ext; ext = false;
    bool release = sc & 0x80; uint8_t k = sc & 0x7F;
    if (e) {                                   /* extended keys: right ctrl/alt, Windows keys, arrows */
        if (k == 0x1D) { ctrl = !release; return; }
        if (k == 0x38) { alt = !release; return; }
        if (k == 0x5B || k == 0x5C) { super_ = !release; return; }
        if (release) return;
        if (k == 0x47 && !super_ && !alt && !ctrl) { push((char)KEY_HOME); return; }
        if (k == 0x4F && !super_ && !alt && !ctrl) { push((char)KEY_END); return; }
        unsigned char code = k == 0x4B ? KEY_LEFT : k == 0x4D ? KEY_RIGHT : k == 0x48 ? KEY_UP : k == 0x50 ? KEY_DOWN : 0;
        if (!code) return;
        bool sk = super_ || alt;               /* Super or Alt: Alt is the fallback because hosts often swallow the Windows key */
        if (sk && ctrl && (code == KEY_LEFT || code == KEY_RIGHT)) push(code == KEY_LEFT ? (char)HK_DESK_PREV : (char)HK_DESK_NEXT);
        else if (sk) push(code == KEY_LEFT ? (char)HK_SNAP_LEFT : code == KEY_RIGHT ? (char)HK_SNAP_RIGHT : code == KEY_UP ? (char)HK_SNAP_MAX : (char)HK_SNAP_RESTORE);
        else push((char)code);
        return;
    }
    if (k == 0x1D) { ctrl = !release; return; }
    if (k == 0x38) { alt = !release; return; }
    sc = k;
    if (sc == 0x2A || sc == 0x36) { shift = !release; return; }
    if (release) return;
    if (sc == 0x3A) { caps = !caps; return; }
    if (alt && sc == 0x39) { push((char)HK_LAUNCHER); return; }          /* Alt+Space */
    if (alt && !ctrl && sc == 0x10) { push((char)HK_QUICK); return; }      /* Alt+Q */
    if (alt && !ctrl && sc == 0x31) { push((char)HK_NOTIF); return; }      /* Alt+N */
    if (alt && !ctrl && sc == 0x21) { push((char)HK_FILES); return; }      /* Alt+F */
    if (alt && ctrl && (sc == 0x4B || sc == 0x4D)) { push(sc == 0x4B ? (char)HK_DESK_PREV : (char)HK_DESK_NEXT); return; }   /* numpad arrows without E0 */
    char base = kbd_map((uint8_t)sc, false);
    if (!base) return;
    bool letter = base >= 'a' && base <= 'z';
    bool up = letter ? (shift != caps) : shift;
    push(kbd_map((uint8_t)sc, up));
}

static void on_key(regs_t *r) { (void)r; keyboard_feed(inb(0x60)); }

void keyboard_init(void) { irq_install_handler(1, on_key); }

char keyboard_getchar(void) {
    for (;;) {
        __asm__ volatile("cli");
        if (head != tail) {
            char c = buf[tail]; tail = (tail + 1) % BUF;
            __asm__ volatile("sti");
            return c;
        }
        __asm__ volatile("sti; hlt");
    }
}

bool keyboard_haschar(void) { return head != tail; }
