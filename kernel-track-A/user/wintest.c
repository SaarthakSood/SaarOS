#include "lib.h"
int main(void) {
    if (win_create(100, 80, "wintest") < 0) return 2;
    fill_rect(0, 0, 100, 80, 0x123456);
    draw_text(4, 4, "Hi", 0xFFFFFF, 1);
    event_t e;
    for (int i = 0; i < 5; i++) get_event(&e, 0);     /* each call renders one desktop frame */
    return 5;
}
