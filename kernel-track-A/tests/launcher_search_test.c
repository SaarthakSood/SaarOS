#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "launcher_search.h"

static int tests_passed = 0;
#define RUN_TEST(fn) do { fn(); tests_passed++; printf("  ok  %s\n", #fn); } while (0)

/* ---- Grok v3.1 audit tests (adapted to C API) ---- */

static void test_note_recent_noop_when_max_recent_zero(void) {
    const lsearch_app_t apps[] = {
        { "a", "Alpha", NULL, false, 0, 0 }
    };
    lsearch_state_t s;
    lsearch_empty_data_t d;
    lsearch_init(&s, apps, 1);
    lsearch_set_max_recent(&s, 0);
    lsearch_note_recent(&s, "a");
    lsearch_empty_query_data(&s, &d);
    assert(d.recent_count == 0);
}

static void test_set_max_recent_truncates_existing(void) {
    const lsearch_app_t apps[] = {
        { "a", "Alpha", NULL, false, 0, 0 },
        { "b", "Beta",  NULL, false, 0, 1 },
        { "c", "Gamma", NULL, false, 0, 2 }
    };
    lsearch_state_t s;
    lsearch_empty_data_t d;
    lsearch_init(&s, apps, 3);
    lsearch_note_recent(&s, "a");
    lsearch_note_recent(&s, "b");
    lsearch_note_recent(&s, "c");
    lsearch_set_max_recent(&s, 1);
    lsearch_empty_query_data(&s, &d);
    assert(d.recent_count == 1);
    assert(strcmp(d.recent[0]->id, "c") == 0);
}

static void test_normalize_handles_tabs_and_newlines(void) {
    const lsearch_app_t apps[] = {
        { "a", "File Manager", NULL, false, 0, 0 }
    };
    lsearch_state_t s;
    lsearch_init(&s, apps, 1);
    lsearch_set_query(&s, "\tfile\n  manager\xC2\xA0");
    assert(lsearch_result_count(&s) == 1);
    assert(strcmp(lsearch_norm_query(&s), "file manager") == 0);
}

static void test_normalize_empty_and_only_whitespace_queries(void) {
    const lsearch_app_t apps[] = {
        { "a", "Alpha", NULL, false, 0, 0 }
    };
    lsearch_state_t s;
    lsearch_init(&s, apps, 1);

    lsearch_set_query(&s, "");
    assert(lsearch_is_empty_query(&s));
    assert(lsearch_render_state(&s) == LSEARCH_RENDER_EMPTY_QUERY);

    lsearch_set_query(&s, "\t\n ");
    assert(lsearch_is_empty_query(&s));
    assert(lsearch_render_state(&s) == LSEARCH_RENDER_EMPTY_QUERY);

    lsearch_set_query(&s, "\xC2\xA0");
    assert(lsearch_is_empty_query(&s));
    assert(lsearch_render_state(&s) == LSEARCH_RENDER_EMPTY_QUERY);
}

static void test_query_raw_preserved_for_display(void) {
    const lsearch_app_t apps[] = {
        { "a", "Alpha", NULL, false, 0, 0 }
    };
    lsearch_state_t s;
    lsearch_init(&s, apps, 1);
    lsearch_set_query(&s, "  ALP  ");
    assert(strcmp(lsearch_query(&s), "  ALP  ") == 0);
    assert(strcmp(lsearch_norm_query(&s), "alp") == 0);
    assert(lsearch_result_count(&s) == 1);
}

static void test_set_selected_out_of_range_is_noop(void) {
    const lsearch_app_t apps[] = {
        { "a", "Alpha", NULL, false, 0, 0 }
    };
    lsearch_state_t s;
    size_t before;
    lsearch_init(&s, apps, 1);
    lsearch_set_query(&s, "a");
    before = lsearch_selected_index(&s);
    lsearch_set_selected(&s, 999);
    assert(lsearch_selected_index(&s) == before);
}

static void test_empty_apps_list_behaves(void) {
    lsearch_state_t s;
    lsearch_empty_data_t d;
    lsearch_action_t act;
    lsearch_init(&s, NULL, 0);
    assert(lsearch_render_state(&s) == LSEARCH_RENDER_EMPTY_QUERY);

    lsearch_set_query(&s, "anything");
    assert(lsearch_render_state(&s) == LSEARCH_RENDER_NO_RESULTS);
    assert(lsearch_result_count(&s) == 0);

    act = lsearch_handle_nav(&s, LSEARCH_NAV_ENTER);
    assert(act.kind == LSEARCH_ACT_NONE);

    lsearch_empty_query_data(&s, &d);
    assert(d.pinned_count == 0);
    assert(d.recent_count == 0);
}

/* ---- Additional integration & edge-case coverage ---- */

static void test_ranking_and_keywords(void) {
    const lsearch_app_t apps[] = {
        { "sub",   "MyCalc App",  NULL,           false, 0, 0 },
        { "kw",    "Math Tool",   "calc numbers", false, 0, 1 },
        { "word",  "Super Calc",  NULL,           false, 0, 2 },
        { "pref",  "Calculator",  NULL,           false, 0, 3 },
        { "exact", "Calc",        NULL,           false, 0, 4 }
    };
    lsearch_state_t s;
    lsearch_init(&s, apps, 5);
    lsearch_set_query(&s, "calc");
    assert(lsearch_result_count(&s) == 5);
    assert(strcmp(lsearch_result_at(&s, 0)->id, "exact") == 0);
    assert(strcmp(lsearch_result_at(&s, 1)->id, "pref") == 0);
    assert(strcmp(lsearch_result_at(&s, 2)->id, "word") == 0);
    assert(strcmp(lsearch_result_at(&s, 3)->id, "sub") == 0);
    assert(strcmp(lsearch_result_at(&s, 4)->id, "kw") == 0);
}

static void test_unknown_and_duplicate_ids(void) {
    const lsearch_app_t apps[] = {
        { "dup", "First Dup",  NULL, true,  0, 0 },
        { "dup", "Second Dup", NULL, false, 0, 1 },
        { "ok",  "Okay",       NULL, false, 0, 2 }
    };
    lsearch_state_t s;
    lsearch_empty_data_t d;
    lsearch_init(&s, apps, 3);
    lsearch_note_recent(&s, "does_not_exist");
    lsearch_note_recent(&s, "dup");
    lsearch_note_recent(&s, "ok");
    lsearch_note_recent(&s, "dup"); /* move to front, no duplicate */
    lsearch_empty_query_data(&s, &d);
    assert(d.pinned_count == 1);
    assert(strcmp(d.pinned[0]->name, "First Dup") == 0);
    assert(d.recent_count == 2);
    assert(strcmp(d.recent[0]->id, "dup") == 0);
    assert(strcmp(d.recent[0]->name, "First Dup") == 0);
    assert(strcmp(d.recent[1]->id, "ok") == 0);
}

static void test_keyboard_navigation_all_keys(void) {
    const lsearch_app_t apps[] = {
        { "a", "App Alpha", NULL, false, 0, 0 },
        { "b", "App Beta",  NULL, false, 0, 1 },
        { "c", "App Gamma", NULL, false, 0, 2 }
    };
    lsearch_state_t s;
    lsearch_action_t act;
    lsearch_init(&s, apps, 3);
    lsearch_set_query(&s, "app");
    assert(lsearch_result_count(&s) == 3);
    assert(lsearch_selected_index(&s) == 0);

    lsearch_handle_nav(&s, LSEARCH_NAV_UP);
    assert(lsearch_selected_index(&s) == 0); /* clamped at 0 */

    lsearch_handle_nav(&s, LSEARCH_NAV_END);
    assert(lsearch_selected_index(&s) == 2);

    lsearch_handle_nav(&s, LSEARCH_NAV_DOWN);
    assert(lsearch_selected_index(&s) == 2); /* clamped at len-1 */

    lsearch_handle_nav(&s, LSEARCH_NAV_UP);
    assert(lsearch_selected_index(&s) == 1);

    act = lsearch_handle_nav(&s, LSEARCH_NAV_ENTER);
    assert(act.kind == LSEARCH_ACT_LAUNCH);
    assert(strcmp(act.app_id, "b") == 0);

    lsearch_handle_nav(&s, LSEARCH_NAV_HOME);
    assert(lsearch_selected_index(&s) == 0);

    act = lsearch_handle_nav(&s, LSEARCH_NAV_ESCAPE);
    assert(act.kind == LSEARCH_ACT_CLOSE);
}

static void test_normalize_sharp_s_not_expanded(void) {
    char out[32];
    lsearch_normalize("\xC3\x9F", out, sizeof(out));
    assert(strcmp(out, "ss") != 0);
    assert(strcmp(out, "\xC3\x9F") == 0);
}

int main(void) {
    printf("launcher_search_test:\n");
    RUN_TEST(test_note_recent_noop_when_max_recent_zero);
    RUN_TEST(test_set_max_recent_truncates_existing);
    RUN_TEST(test_normalize_handles_tabs_and_newlines);
    RUN_TEST(test_normalize_empty_and_only_whitespace_queries);
    RUN_TEST(test_query_raw_preserved_for_display);
    RUN_TEST(test_set_selected_out_of_range_is_noop);
    RUN_TEST(test_empty_apps_list_behaves);
    RUN_TEST(test_ranking_and_keywords);
    RUN_TEST(test_unknown_and_duplicate_ids);
    RUN_TEST(test_keyboard_navigation_all_keys);
    RUN_TEST(test_normalize_sharp_s_not_expanded);
    printf("PASS: %d/11 launcher_search tests\n", tests_passed);
    return 0;
}
