/* The touch Scan screen's layout and orientation arithmetic (src/scan-keys.c). */
#include <stdio.h>

#include "scan-keys.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static void test_geometry_column(void)
{
    ScanKeysRect r[SCAN_KEYS_COUNT];
    for (int k = 0; k < SCAN_KEYS_COUNT; k++) {
        CHECK(scan_keys_rect(k, &r[k]));
        CHECK(r[k].x >= 0 && r[k].y >= 0 && r[k].x + r[k].w <= SCAN_KEYS_W &&
              r[k].y + r[k].h <= SCAN_KEYS_H);
        /* Big enough for a thumb (the research: 48-56 px at least). */
        CHECK(r[k].w >= 56 && r[k].h >= 56);
        CHECK(scan_keys_hit(r[k].x + r[k].w / 2, r[k].y + r[k].h / 2) == k);
        CHECK(scan_keys_hit(r[k].x, r[k].y) == k);
        CHECK(scan_keys_hit(r[k].x + r[k].w - 1, r[k].y + r[k].h - 1) == k);
        /* Clear of the viewfinder and the text. */
        CHECK(r[k].x >= SCAN_VIEW_X + SCAN_VIEW_W + 12);
        CHECK(r[k].x >= SCAN_TEXT_X + SCAN_TEXT_W);
    }
    ScanKeysRect none;
    CHECK(!scan_keys_rect(-1, &none) && !scan_keys_rect(SCAN_KEYS_COUNT, &none));
    CHECK(!scan_keys_rect(0, NULL));
    for (int a = 0; a < SCAN_KEYS_COUNT; a++) {
        for (int b = a + 1; b < SCAN_KEYS_COUNT; b++) {
            CHECK(r[a].y + r[a].h + SCAN_KEY_GAP <= r[b].y);   /* apart, a gap between */
        }
    }
    /* Order, top to bottom; BACK last (bottom right, where BACK lives). */
    CHECK(r[SCAN_KEY_ZOOM].y < r[SCAN_KEY_ROTATE].y);
    CHECK(r[SCAN_KEY_ROTATE].y < r[SCAN_KEY_MIRROR].y);
    CHECK(r[SCAN_KEY_MIRROR].y < r[SCAN_KEY_BACK].y);

    /* Gaps go to a neighbour: no dead strip in the column. */
    for (int y = 0; y < SCAN_KEYS_H; y++) CHECK(scan_keys_hit(SCAN_KEY_X + 10, y) >= 0);
    const int gap_y = r[0].y + r[0].h + 1;
    const int g = scan_keys_hit(SCAN_KEY_X + 10, gap_y);
    CHECK(g == 0 || g == 1);

    /* The picture and the text are not keys. */
    CHECK(scan_keys_hit(SCAN_VIEW_X + SCAN_VIEW_W / 2, SCAN_VIEW_Y + SCAN_VIEW_H / 2) == -1);
    CHECK(scan_keys_hit(SCAN_TEXT_X + 10, SCAN_TEXT_Y0 + 10) == -1);
    CHECK(scan_keys_hit(SCAN_KEY_X - 40, 40) == -1);
    CHECK(scan_keys_hit(-1, -1) == -1 && scan_keys_hit(SCAN_KEYS_W, 10) == -1);
    CHECK(scan_keys_hit(SCAN_KEY_X + 10, SCAN_KEYS_H) == -1);

    /* The viewfinder is the 200 x 150 gray image at 3/2, and fits. */
    CHECK(SCAN_VIEW_W == 300 && SCAN_VIEW_H == 225);
    CHECK(SCAN_VIEW_X + SCAN_VIEW_W <= SCAN_KEY_X);
    CHECK(SCAN_TEXT_Y0 + 2 * SCAN_TEXT_PITCH <= SCAN_KEYS_H);
    CHECK(SCAN_TEXT_CHARS >= 18);
}

/* Portrait: two by two under the picture and the lines, BACK bottom right. */
static void test_geometry_grid(void)
{
    ScanKeysRect r[SCAN_KEYS_COUNT];
    for (int k = 0; k < SCAN_KEYS_COUNT; k++) {
        CHECK(scan_keys_rect(k, &r[k]));
        CHECK(r[k].x >= 4 && r[k].y >= 0 && r[k].x + r[k].w <= SCAN_KEYS_W - 4 &&
              r[k].y + r[k].h <= SCAN_KEYS_H - 4);   /* clear of the rounded corners */
        /* As tall as the seed keyboard's keys, the most this panel allows. */
        CHECK(r[k].w >= 96 && r[k].h >= 32);
        CHECK(scan_keys_hit(r[k].x + r[k].w / 2, r[k].y + r[k].h / 2) == k);
        CHECK(scan_keys_hit(r[k].x, r[k].y) == k);
        CHECK(scan_keys_hit(r[k].x + r[k].w - 1, r[k].y + r[k].h - 1) == k);
        /* Under the viewfinder and the text. */
        CHECK(r[k].y >= SCAN_VIEW_Y + SCAN_VIEW_H);
        CHECK(r[k].y >= SCAN_TEXT_Y0 + 2 * SCAN_TEXT_PITCH);
    }
    ScanKeysRect none;
    CHECK(!scan_keys_rect(-1, &none) && !scan_keys_rect(SCAN_KEYS_COUNT, &none));
    CHECK(!scan_keys_rect(0, NULL));
    for (int a = 0; a < SCAN_KEYS_COUNT; a++)
        for (int b = a + 1; b < SCAN_KEYS_COUNT; b++)
            CHECK(r[a].x + r[a].w <= r[b].x || r[b].x + r[b].w <= r[a].x ||
                  r[a].y + r[a].h <= r[b].y || r[b].y + r[b].h <= r[a].y);   /* no overlap */
    /* ZOOM ROTATE over MIRROR BACK: BACK bottom right. */
    CHECK(r[SCAN_KEY_ZOOM].y == r[SCAN_KEY_ROTATE].y && r[SCAN_KEY_ZOOM].x < r[SCAN_KEY_ROTATE].x);
    CHECK(r[SCAN_KEY_MIRROR].y == r[SCAN_KEY_BACK].y && r[SCAN_KEY_MIRROR].x < r[SCAN_KEY_BACK].x);
    CHECK(r[SCAN_KEY_ZOOM].y < r[SCAN_KEY_MIRROR].y);

    /* Gaps go to a neighbour: no dead strip across the grid. */
    for (int y = SCAN_KEY_Y0; y < SCAN_KEYS_H; y++)
        for (int x = 0; x < SCAN_KEYS_W; x += 7) CHECK(scan_keys_hit(x, y) >= 0);

    /* The picture and the text are not keys. */
    CHECK(scan_keys_hit(SCAN_VIEW_X + SCAN_VIEW_W / 2, SCAN_VIEW_Y + SCAN_VIEW_H / 2) == -1);
    CHECK(scan_keys_hit(SCAN_TEXT_X + 10, SCAN_TEXT_Y0 + 10) == -1);
    CHECK(scan_keys_hit(-1, SCAN_KEY_Y0 + 4) == -1 && scan_keys_hit(SCAN_KEYS_W, SCAN_KEY_Y0 + 4) == -1);
    CHECK(scan_keys_hit(10, SCAN_KEYS_H) == -1);

    /* The viewfinder is the 200 x 150 gray image at 1x, centred, and fits. */
    CHECK(SCAN_VIEW_W == SCAN_VIEW_SRC_W && SCAN_VIEW_H == SCAN_VIEW_SRC_H);
    CHECK(SCAN_VIEW_X >= 0 && SCAN_VIEW_X + SCAN_VIEW_W <= SCAN_KEYS_W);
    CHECK(SCAN_TEXT_CHARS >= 18);
}

static void test_geometry(void)
{
    if (SCAN_KEY_COLS > 1) test_geometry_grid();
    else test_geometry_column();
}

static void test_orientation(void)
{
    for (uint8_t def = 0; def < 4; def++) {
        for (uint8_t o = 0; o < 4; o++) {
            /* Half a turn twice is home; so is mirroring twice. */
            CHECK(scan_keys_rotated(scan_keys_rotated(o)) == o);
            CHECK(scan_keys_mirror(scan_keys_mirror(o)) == o);
            /* A half turn keeps the handedness: what decoded still does. */
            CHECK(scan_keys_mirrored(scan_keys_rotated(o), def) == scan_keys_mirrored(o, def));
            CHECK(scan_keys_upside_down(scan_keys_rotated(o), def) != scan_keys_upside_down(o, def));
            /* A mirror changes it, and nothing else about the turn. */
            CHECK(scan_keys_mirrored(scan_keys_mirror(o), def) != scan_keys_mirrored(o, def));
            CHECK(scan_keys_upside_down(scan_keys_mirror(o), def) == scan_keys_upside_down(o, def));
            CHECK(scan_keys_rotated(o) < 4 && scan_keys_mirror(o) < 4);
        }
        CHECK(!scan_keys_mirrored(def, def) && !scan_keys_upside_down(def, def));
    }
    /* This board's 1 (hmirror) and the S3's 2 (vflip) are a half turn
       apart: the same handedness, both decode. 0 and 3 are mirrored. */
    CHECK(!scan_keys_mirrored(2, 1));
    CHECK(scan_keys_mirrored(0, 1) && scan_keys_mirrored(3, 1));
    CHECK(scan_keys_upside_down(2, 1) && scan_keys_upside_down(3, 1) && !scan_keys_upside_down(0, 1));
    CHECK(!scan_keys_mirrored(scan_keys_rotated(1), 1));
    CHECK(scan_keys_rotated(1) == 2);
    /* Out-of-range bits are ignored. */
    CHECK(scan_keys_rotated(0xFC) == 3 && scan_keys_mirror(0xFE) == 3);
}

/* The preview's quarter turns: clockwise, the whole picture, centred. */
static void test_quarter_turns(void)
{
    int sx, sy;
    CHECK(scan_keys_quarter_next(0) == 1 && scan_keys_quarter_next(3) == 0);
    /* Upright: the view is the picture at 3/2. */
    CHECK(scan_keys_view_source(0, 0, 0, 300, 225, 200, 150, &sx, &sy) && sx == 0 && sy == 0);
    CHECK(scan_keys_view_source(0, 299, 224, 300, 225, 200, 150, &sx, &sy) && sx == 199 &&
          sy == 149);
    /* A quarter clockwise: the picture's top-left corner is now top right;
       its bottom-left is top-left. 168 x 225, bars of 66 each side. */
    CHECK(!scan_keys_view_source(1, 10, 100, 300, 225, 200, 150, &sx, &sy));
    CHECK(!scan_keys_view_source(1, 290, 100, 300, 225, 200, 150, &sx, &sy));
    CHECK(scan_keys_view_source(1, 66 + 167, 0, 300, 225, 200, 150, &sx, &sy) && sx == 0 &&
          sy == 0);
    CHECK(scan_keys_view_source(1, 66, 0, 300, 225, 200, 150, &sx, &sy) && sx == 0 && sy == 149);
    CHECK(scan_keys_view_source(1, 66, 224, 300, 225, 200, 150, &sx, &sy) && sx == 199 &&
          sy == 149);
    /* Half: corners swap. Three quarters: top-left shows the top-right. */
    CHECK(scan_keys_view_source(2, 0, 0, 300, 225, 200, 150, &sx, &sy) && sx == 199 && sy == 149);
    CHECK(scan_keys_view_source(3, 66, 0, 300, 225, 200, 150, &sx, &sy) && sx == 199 && sy == 0);
    /* Every view pixel inside maps inside the picture, every turn. */
    for (int q = 0; q < 4; q++)
        for (int y = 0; y < 225; y += 7)
            for (int x = 0; x < 300; x += 5)
                if (scan_keys_view_source(q, x, y, 300, 225, 200, 150, &sx, &sy))
                    CHECK(sx >= 0 && sx < 200 && sy >= 0 && sy < 150);
}

int main(void)
{
    test_quarter_turns();
    test_geometry();
    test_orientation();
    if (failures) {
        printf("test_scan_keys: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_scan_keys: all passed\n");
    return 0;
}
