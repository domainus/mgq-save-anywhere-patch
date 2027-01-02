/* Build with make display-test. Run the resulting Windows executable under
 * Wine or Windows. It uses a hidden client window and no game files. */
#include "../src/mgq_pad.c"
#include <stdio.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "Failed line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

int main(void) {
    uint32_t scene[GAME_W], row[GAME_W];
    for (int i = 0; i < GAME_W; ++i) scene[i] = row[i] = 0x090a09;
    scene[50] = scene[720] = 0x01040a;
    oled_row(row, scene, 24, FALSE);
    CHECK(row[0] == 0 && row[49] == 0 && row[721] == 0 && row[799] == 0);
    CHECK(row[50] == 0x090a09 && row[400] == 0x090a09 && row[720] == 0x090a09);
    CHECK(!oled_background(0x0d0d0d) && !oled_background(0x02040a));
    for (int y = 0; y < GAME_H; ++y) {
        for (int i = 0; i < GAME_W; ++i) scene[i] = row[i] = 0x080808;
        oled_row(row, scene, y, y < 370);
        CHECK(row[0] == 0 && row[799] == 0);
        for (int x = 25; x < 775; ++x) CHECK(row[x] == (y >= 50 ? 0x080808u : 0u));
    }

    HWND wnd = CreateWindowA("STATIC", "", WS_POPUP, 0, 0, 1280, 720,
                             NULL, NULL, GetModuleHandleA(NULL), NULL);
    CHECK(wnd);
    int x, y, w, h, gx, gy;
    CHECK(get_present_rect(wnd, &x, &y, &w, &h, NULL, NULL));
    CHECK(x == 160 && y == 0 && w == 960 && h == 720);
    CHECK(!client_to_game_xy(wnd, 159, 100, &gx, &gy));
    CHECK(!client_to_game_xy(wnd, 1120, 100, &gx, &gy));
    CHECK(client_to_game_xy(wnd, 640, 360, &gx, &gy) && gx == 400 && gy == 300);
    CHECK(MoveWindow(wnd, 0, 0, 600, 800, FALSE));
    CHECK(!client_to_game_xy(wnd, 300, 174, &gx, &gy));
    CHECK(client_to_game_xy(wnd, 300, 400, &gx, &gy) && gx == 400 && gy == 300);
    g_opt.aspect_mode = 1;
    CHECK(client_to_game_xy(wnd, 0, 0, &gx, &gy) && gx == 0 && gy == 0);
    DestroyWindow(wnd);

    /* Verify unified native Configure header tab and Return button hit geometry */
    CHECK(hit_test_tab(TRUE, 200, 29) == 0);  /* Game tab */
    CHECK(hit_test_tab(TRUE, 300, 29) == 1);  /* Graphics tab */
    CHECK(hit_test_tab(TRUE, 740, 29) == 5);  /* Gameplay tab */
    CHECK(hit_test_tab(TRUE, 80, 29) == -1);  /* Configure title is not a tab */
    CHECK(hit_test_tab(FALSE, 220, 29) == 0); /* Graphics tab in standalone F10 mode */
    CHECK(hit_test_tab(FALSE, 740, 29) == 4); /* Gameplay tab in standalone F10 mode */
    CHECK(is_in_return_btn(60, 570) && !is_in_return_btn(400, 570));
    for (int t = 0; t < OPT_TAB_COUNT; ++t) {
        int ly = 0, rh = 0;
        get_list_geom(t, &ly, &rh);
        CHECK(ly >= 54 && ly + tab_row_count(t) * rh <= 490);
    }

    puts("OLED masks, aspect ratios, click mapping and Configure UI layout passed.");
    return 0;
}
