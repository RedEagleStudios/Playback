#include "playback/state/editing/models/OverlayItem.h"

#include <doctest/doctest.h>

namespace model = playback::state::editing::model;

namespace {

model::OverlayItem lightAt(model::Vec3 position) {
    model::OverlayItem item;
    item.kind           = model::OverlayKind::Light;
    item.startTick      = 100;
    item.endTick        = 200;
    item.light.position = position;
    return item;
}

} // namespace

TEST_CASE("light block: an unplaced light or one outside its layer places nothing") {
    auto item = lightAt({0.5f, 64.0f, 0.5f});
    CHECK_FALSE(model::lightBlockAt(item, 99.0).has_value());
    CHECK_FALSE(model::lightBlockAt(item, 200.0).has_value());
    item.light.position.reset();
    CHECK_FALSE(model::lightBlockAt(item, 150.0).has_value());
}

TEST_CASE("light block: the block holding the position, negative coordinates rounding down") {
    auto const block = model::lightBlockAt(lightAt({-0.25f, 64.9f, -3.0f}), 150.0);
    REQUIRE(block.has_value());
    CHECK(*block == model::LightBlockState{-1, 64, -3, 15});
}

TEST_CASE("light block: opacity and fades dim the level, and a level rounding to 0 places nothing") {
    auto item               = lightAt({0.0f, 64.0f, 0.0f});
    item.fadeInTicks        = 10;
    item.transform.opacity  = 0.5f;
    CHECK(model::lightBlockAt(item, 150.0)->level == 8);
    CHECK(model::lightBlockAt(item, 105.0)->level == 4);
    CHECK_FALSE(model::lightBlockAt(item, 100.0).has_value());
}

TEST_CASE("light block: keyed level and position apply, out-of-range levels clamp") {
    auto item = lightAt({0.0f, 64.0f, 0.0f});
    // Key ticks count from the layer's start.
    item.channels["lightLevel"] = {{0, {0.0f, model::KeyEasing::Linear}}, {50, {30.0f, model::KeyEasing::Linear}}};
    item.channels["lightX"]     = {{0, {10.0f, model::KeyEasing::Hold}}};
    CHECK(model::lightBlockAt(item, 120.0)->level == 12);
    CHECK(model::lightBlockAt(item, 180.0)->level == 15);
    CHECK(model::lightBlockAt(item, 180.0)->x == 10);
}
