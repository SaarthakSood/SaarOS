/* Host test for src/kbd_layouts.c: gcc -DKBD_LAYOUTS_NO_KERNEL_H -Iinclude -o /tmp/kbdt tests/kbd_layouts_test.c && /tmp/kbdt */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include "../src/kbd_layouts.c"
static const char lo[58] = {0,27,'1','2','3','4','5','6','7','8','9','0','-','=','\b','\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',0,'a','s','d','f','g','h','j','k','l',';','\'','`',0,'\\','z','x','c','v','b','n','m',',','.','/',0,'*',0,' '};
static const char up[58] = {0,27,'!','@','#','$','%','^','&','*','(',')','_','+','\b','\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',0,'A','S','D','F','G','H','J','K','L',':','"','~',0,'|','Z','X','C','V','B','N','M','<','>','?',0,'*',0,' '};
static int bad;
#define CHECK(n, c) do { if (c) printf("PASS %s\n", n); else { printf("FAIL %s\n", n); bad++; } } while (0)
int main(void) {
    int ok = 1; kbd_set_layout(KBD_US);
    for (int s = 0; s < 58; s++) if (kbd_map((uint8_t)s, false) != lo[s] || kbd_map((uint8_t)s, true) != up[s]) ok = 0;
    CHECK("US equals original tables", ok);
    CHECK("scancode >= 58 gives 0", kbd_map(58, false) == 0 && kbd_map(255, true) == 0);
    kbd_set_layout(KBD_UK);
    CHECK("UK shift+2 is \"", kbd_map(0x03, true) == '"');
    CHECK("UK shift+' is @", kbd_map(0x28, true) == '@');
    CHECK("UK key left of Enter is # / ~", kbd_map(0x2B, false) == '#' && kbd_map(0x2B, true) == '~');
    kbd_set_layout(KBD_DVORAK);
    CHECK("Dvorak 0x10 is '", kbd_map(0x10, false) == '\'');
    kbd_set_layout(KBD_COLEMAK);
    CHECK("Colemak 0x12 is f", kbd_map(0x12, false) == 'f');
    CHECK("invalid id rejected, layout kept", !kbd_set_layout(-1) && !kbd_set_layout(KBD_COUNT) && kbd_get_layout() == KBD_COLEMAK);
    CHECK("names", kbd_layout_count() == 4 && kbd_layout_name(KBD_DVORAK)[0] == 'D' && kbd_layout_name(9)[0] == 'I');
    for (int l = 0; l < KBD_COUNT; l++) {
        kbd_set_layout(l); int seen[256] = {0}, n = 0, dup = 0, ul = 1;
        for (int s = 0; s < 58; s++) { char c = kbd_map((uint8_t)s, false); if (c >= 'a' && c <= 'z') { if (seen[(int)c]++) dup = 1; n++; if (kbd_map((uint8_t)s, true) != c - 32) ul = 0; } }
        char nm[40]; snprintf(nm, sizeof nm, "%s: 26 unique letters, shift = upper", kbd_layout_name(l)); CHECK(nm, n == 26 && !dup && ul);
        int keys = 1; for (int s = 0x02; s <= 0x35; s++) if (s != 0x0E && s != 0x0F && s != 0x1C && s != 0x1D && s != 0x2A && kbd_map((uint8_t)s, false) == 0 && s != 0x37 && s != 0x36) keys = 0;
        snprintf(nm, sizeof nm, "%s: every printable key mapped", kbd_layout_name(l)); CHECK(nm, keys);
    }
    printf("kbd layouts test: %d failure(s)\n", bad); return bad ? 1 : 0;
}
