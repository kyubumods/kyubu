// The interface calls' arithmetic (loader/src/game/ui_math.h): window pixels back into a node's units, and the title menu's added
// rows and moved Exit row.
#include "doctest.h"

#include <initializer_list>

#include "ui_math.h"

using namespace kyubu::game::uimath;

TEST_CASE("ui math: a window point comes back into the node's units") {
    // a node scaled by 2, flipped nowhere, at (300, 120)
    const Affine m{2.0f, 0.0f, 0.0f, 2.0f, 300.0f, 120.0f};
    float x = 0, y = 0;
    REQUIRE(to_local(m, 340.0f, 150.0f, x, y));
    CHECK(x == doctest::Approx(20.0f));
    CHECK(y == doctest::Approx(15.0f));
    CHECK(scale_of(m) == doctest::Approx(2.0f));

    // turned a quarter: X = -y + 100, Y = x + 50
    const Affine r{0.0f, 1.0f, -1.0f, 0.0f, 100.0f, 50.0f};
    REQUIRE(to_local(r, 90.0f, 80.0f, x, y));
    CHECK(x == doctest::Approx(30.0f));
    CHECK(y == doctest::Approx(10.0f));
    CHECK(scale_of(r) == doctest::Approx(1.0f));

    // a flattened node has no way back
    CHECK_FALSE(to_local(Affine{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}, 1.0f, 1.0f, x, y));
}

TEST_CASE("ui math: Exit goes below the added rows, or into the corner of a short window") {
    // one row: the row takes the game's Exit place, Exit is 50 below
    ExitRow e = exit_row(1024, 600, 200.0f, 1);
    CHECK_FALSE(e.corner);
    CHECK(item_y(0) == 130.0f);
    CHECK(e.y == 180.0f);
    CHECK(e.x == 100.0f);
    CHECK(e.y0 == 160.0f);
    CHECK(e.y1 == 190.0f);
    // the widget's top is at H / 2 + 50: Exit at 180 fits from a height of 480
    CHECK_FALSE(exit_row(1024, 480, 200.0f, 1).corner);
    CHECK(exit_row(1024, 479, 200.0f, 1).corner);
    // two rows need 580
    CHECK_FALSE(exit_row(1024, 580, 200.0f, 2).corner);
    CHECK(exit_row(1024, 579, 200.0f, 2).corner);

    e = exit_row(800, 400, 200.0f, 1);
    CHECK(e.corner);
    CHECK(e.flags == 0);
    // 10 pixels from the window's left edge, 30 above its bottom, in the widget's frame at ((800 - 200) / 2, 250)
    CHECK(e.x == doctest::Approx(-290.0f));
    CHECK(e.y == doctest::Approx(120.0f));
    CHECK(e.x0 == doctest::Approx(-294.0f));
    CHECK(e.x1 == doctest::Approx(-220.0f));
}

TEST_CASE("ui math: which title row the cursor is over") {
    const ExitRow e = exit_row(1024, 700, 200.0f, 2);
    // the game's Start Game and Options stay its own
    CHECK(title_hover(kHoverStart, 100.0f, 25.0f, 200.0f, 2, e) == kHoverStart);
    CHECK(title_hover(kHoverOptions, 100.0f, 75.0f, 200.0f, 2, e) == kHoverOptions);
    // where the game's draw said Exit, the first added row is
    CHECK(title_hover(kHoverGameExit, 100.0f, 120.0f, 200.0f, 2, e) == kHoverItem);
    CHECK(title_hover(kHoverNone, 100.0f, 170.0f, 200.0f, 2, e) == kHoverItem + 1);
    CHECK(title_hover(kHoverNone, 100.0f, 220.0f, 200.0f, 2, e) == kHoverExit);
    // between rows, beside them and below them there is none
    CHECK(title_hover(kHoverNone, 100.0f, 145.0f, 200.0f, 2, e) == kHoverNone);
    CHECK(title_hover(kHoverNone, 250.0f, 120.0f, 200.0f, 2, e) == kHoverNone);
    CHECK(title_hover(kHoverNone, -1.0f, 220.0f, 200.0f, 2, e) == kHoverNone);
    CHECK(title_hover(kHoverNone, 100.0f, 300.0f, 200.0f, 2, e) == kHoverNone);
    // none of the loader's words is one the game acts on
    for (int h : {kHoverExit, kHoverItem, kHoverItem + 3}) CHECK(h > kHoverGameExit);

    const ExitRow c = exit_row(800, 400, 200.0f, 1);
    CHECK(title_hover(kHoverNone, -280.0f, 115.0f, 200.0f, 1, c) == kHoverExit);
}
