/* Host test for the notification anti-spam rules in src/notify.c:
 * gcc -Wall -Wextra -DHOSTED -Iinclude -o /tmp/notifyt tests/notify_test.c && /tmp/notifyt   (notify.c is #included, so its statics are visible) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef strstr
#include "../src/notify.c"

static uint32_t fake_ticks;
uint32_t timer_ticks(void) { return fake_ticks; }
uint32_t timer_hz(void) { return 100; }
bool clock_now(clock_t_ *c) { memset(c, 0, sizeof *c); c->y = 2026; return true; }

static int fails;
#define CHECK(name, cond) do { if (cond) printf("[PASS] %s\n", name); else { printf("[FAIL] %s\n", name); fails++; } } while (0)
static void reset(void) { notify_clear(); memset(lim, 0, sizeof lim); dropped = 0; fake_ticks = 100000; limits_on = true; }

int main(void) {
    char t[24];
    reset(); for (int i = 0; i < 50; i++) { snprintf(t, sizeof t, "msg %d", i); notify_post("spam", t, "x"); }
    CHECK("burst of 50 from one app keeps only 3", notify_count() == 3 && notify_dropped() == 47);

    reset(); notify_post("spam", "a", "x"); notify_post("spam", "b", "x"); notify_post("spam", "c", "x"); notify_post("spam", "d", "x");
    fake_ticks += 11 * 100;                                              /* 11 s later the window has passed */
    notify_post("spam", "e", "x");
    CHECK("the app may post again after the window", notify_count() == 4);

    reset(); notify_post("app", "same", "body"); notify_post("app", "same", "body"); notify_post("app", "same", "body");
    CHECK("identical repeats collapse to one", notify_count() == 1);
    fake_ticks += 31 * 100; notify_post("app", "same", "body");
    CHECK("the same text is allowed again after 30 s", notify_count() == 2);

    reset(); for (int i = 0; i < 40; i++) { snprintf(t, sizeof t, "sys %d", i); notify_post("System", t, ""); }
    CHECK("kernel 'System' messages are not rate-limited (only capped per app)", notify_count() == PER_APP_MAX);

    reset(); notify_post("other", "important", "keep me");
    for (int i = 0; i < 100; i++) { fake_ticks += 400; snprintf(t, sizeof t, "n %d", i); notify_post("spam", t, "x"); }
    { int mine = 0, other = 0; for (int i = 0; i < notify_count(); i++) { notif_t nn; notify_get(i, &nn); if (!strcmp(nn.app, "spam")) mine++; if (!strcmp(nn.app, "other")) other++; }
      CHECK("a slow spammer cannot push another app's notification out", other == 1 && mine == PER_APP_MAX); }

    reset(); for (int a = 0; a < 20; a++) { snprintf(t, sizeof t, "app%d", a); for (int i = 0; i < 5; i++) { char m[16]; snprintf(m, sizeof m, "m%d", i); notify_post(t, m, ""); } }
    CHECK("20 different apps: history stays bounded", notify_count() <= NOTIF_MAX);

    reset(); notify_post(NULL, NULL, NULL); notify_post("a", NULL, NULL);
    CHECK("NULL strings do not crash", notify_count() == 2);

    reset(); limits_on = false; for (int i = 0; i < NOTIF_MAX + 5; i++) notify_post("selftest", "flood", "");
    CHECK("limits can be switched off (self-test only), history still bounded", notify_count() == NOTIF_MAX);

    reset(); fake_ticks = 0xFFFFFF00u; for (int i = 0; i < 6; i++) { snprintf(t, sizeof t, "w%d", i); notify_post("wrap", t, ""); fake_ticks += 50; }
    CHECK("tick counter wrap-around does not break the window", notify_count() >= 3 && notify_count() <= 5);

    printf("notify test: %d failure(s)\n", fails); return fails ? 1 : 0;
}
