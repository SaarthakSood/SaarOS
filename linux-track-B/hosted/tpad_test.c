#include <stdio.h>
#include "tpad.h"
static int fails;
#define CHECK(c, m) do { if (c) printf("PASS %s\n", m); else { printf("FAIL %s\n", m); fails++; } } while (0)
static void mt_down(tpad_t *t, int slot, int x, int y) { tpad_mt_slot(t, slot); tpad_mt_id(t, 1); tpad_mt_xy(t, 0, x); tpad_mt_xy(t, 1, y); }
static void mt_move(tpad_t *t, int slot, int x, int y) { tpad_mt_slot(t, slot); tpad_mt_xy(t, 0, x); tpad_mt_xy(t, 1, y); }
static void mt_up(tpad_t *t, int slot) { tpad_mt_slot(t, slot); tpad_mt_id(t, -1); }
int main(void) {
    long long dx, dy; int sc, ck; tpad_t t;
    /* one finger drags right by 10 % of the pad */
    tpad_init(&t, 1000, 600, 1, 1280); mt_down(&t, 0, 100, 300); tpad_sync(&t, 0);
    for (int i = 1; i <= 10; i++) { mt_move(&t, 0, 100 + i * 10, 300); tpad_sync(&t, i * 10); }
    mt_up(&t, 0); tpad_sync(&t, 400); tpad_take(&t, &dx, &dy, &sc, &ck);
    CHECK(dx > 150 && dx < 230 && dy == 0 && sc == 0 && ck == 0, "one-finger move -> pointer motion only, no click after a drag");
    /* quick tap = left click */
    tpad_init(&t, 1000, 600, 1, 1280); mt_down(&t, 0, 500, 300); tpad_sync(&t, 0); mt_up(&t, 0); tpad_sync(&t, 80); tpad_take(&t, &dx, &dy, &sc, &ck);
    CHECK(ck == 1 && dx == 0, "quick tap -> left click");
    /* slow touch = no click */
    tpad_init(&t, 1000, 600, 1, 1280); mt_down(&t, 0, 500, 300); tpad_sync(&t, 0); mt_up(&t, 0); tpad_sync(&t, 600); tpad_take(&t, &dx, &dy, &sc, &ck);
    CHECK(ck == 0, "long touch without movement -> no click");
    /* two-finger tap = right click */
    tpad_init(&t, 1000, 600, 1, 1280); mt_down(&t, 0, 400, 300); tpad_sync(&t, 0); mt_down(&t, 1, 500, 300); tpad_sync(&t, 10);
    mt_up(&t, 0); tpad_sync(&t, 90); mt_up(&t, 1); tpad_sync(&t, 95); tpad_take(&t, &dx, &dy, &sc, &ck);
    CHECK(ck == 2 && dx == 0 && sc == 0, "two-finger tap -> right click");
    /* two-finger drag down = scroll, pointer does not move */
    tpad_init(&t, 1000, 600, 1, 1280); mt_down(&t, 0, 400, 100); mt_down(&t, 1, 500, 100); tpad_sync(&t, 0);
    for (int i = 1; i <= 10; i++) { mt_move(&t, 0, 400, 100 + i * 30); mt_move(&t, 1, 500, 100 + i * 30); tpad_sync(&t, i * 20); }
    mt_up(&t, 0); mt_up(&t, 1); tpad_sync(&t, 400); tpad_take(&t, &dx, &dy, &sc, &ck);
    CHECK(sc >= 8 && sc <= 10 && dx == 0 && dy == 0 && ck == 0, "two-finger drag down -> scroll steps, no pointer motion, no click");
    /* second finger lands: no pointer jump */
    tpad_init(&t, 1000, 600, 1, 1280); mt_down(&t, 0, 100, 100); tpad_sync(&t, 0); mt_move(&t, 0, 110, 100); tpad_sync(&t, 20); tpad_take(&t, &dx, &dy, &sc, &ck);
    mt_down(&t, 1, 900, 500); tpad_sync(&t, 40); tpad_take(&t, &dx, &dy, &sc, &ck);
    CHECK(dx == 0 && dy == 0, "second finger landing far away does not jump the pointer");
    /* legacy pad (no MT): ABS_X/Y + BTN_TOOL_FINGER */
    tpad_init(&t, 1000, 600, 0, 1280); tpad_tool(&t, 1, 1); tpad_abs_xy(&t, 0, 100); tpad_abs_xy(&t, 1, 100); tpad_sync(&t, 0);
    tpad_abs_xy(&t, 0, 200); tpad_sync(&t, 20); tpad_tool(&t, 1, 0); tpad_sync(&t, 40); tpad_take(&t, &dx, &dy, &sc, &ck);
    CHECK(dx > 100 && ck == 0, "legacy single-touch pad moves the pointer");
    /* clickpad: press in bottom-right corner = right button */
    tpad_init(&t, 1000, 600, 1, 1280); mt_down(&t, 0, 900, 550); tpad_sync(&t, 0);
    CHECK(tpad_press_button(&t) == 2, "clickpad press in bottom-right corner -> right button");
    mt_move(&t, 0, 200, 100); tpad_sync(&t, 5);
    CHECK(tpad_press_button(&t) == 1, "clickpad press elsewhere -> left button");
    printf("tpad test: %d failure(s)\n", fails); return fails != 0;
}
