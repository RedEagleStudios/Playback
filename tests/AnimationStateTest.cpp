#include "playback/record/AnimationState.h"

#include <doctest/doctest.h>

#include <string>

using namespace playback::animstate;

namespace {

Actor player(float action, std::string state, float stateTime, int32_t age = 900) {
    Actor actor;
    actor.runtimeId     = 1ull << 62;
    actor.tickCount     = age;
    actor.own.variables = {
        {"variable.kronos_action",            action},
        {"variable.kronos_played_generation", 8.0f  },
    };
    actor.own.controllers = {
        {"controller.re_of.kronos.tpp",
         0,                                   std::move(state),
         stateTime,                                                          {{"animation.re_of.player.kronos.body.idle", stateTime}}},
        {"controller.re_of.held_ultimate", 0, "animation.re_of.none", 30.0f, {}                                                      },
    };
    actor.children = {
        {0, {{{"variable.charge", 0.5f}}, {{"controller.re_of.kronos.charge_gather", 0, "idle", 2.0f, {}}}, {}}},
    };
    return actor;
}

} // namespace

TEST_CASE("animation state: a keyframe and its deltas read back as written") {
    Encoder     encoder;
    Decoder     decoder;
    std::string error;

    Record keyframe{RecordKind::Keyframe, {player(0.0f, "animation.re_of.player.kronos.body.idle", 1.5f)}, {}};
    auto   decoded = decoder.decode(encoder.encode(keyframe), error);
    REQUIRE(decoded);
    CHECK(*decoded == keyframe);

    // A delta only names what is new to the table; the rest comes from the keyframe's.
    Actor change;
    change.runtimeId     = 1ull << 62;
    change.own.variables = {
        {"variable.kronos_action",  3.0f},
        {"variable.kronos_glacial", 1.0f}
    };
    Record     delta{RecordKind::Delta, {change}, {42}};
    auto const bytes = encoder.encode(delta);
    CHECK(bytes.find("kronos_action") == std::string::npos);
    CHECK(bytes.find("kronos_glacial") != std::string::npos);
    decoded = decoder.decode(bytes, error);
    REQUIRE(decoded);
    CHECK(*decoded == delta);
}

TEST_CASE("animation state: a reader refuses what it cannot read") {
    Encoder     encoder;
    Decoder     decoder;
    std::string error;
    Record      keyframe{RecordKind::Keyframe, {player(0.0f, "idle", 0.0f)}, {}};
    Record      delta{RecordKind::Delta, {}, {7}};

    SUBCASE("a delta before its keyframe") {
        (void)encoder.encode(keyframe);
        CHECK_FALSE(decoder.decode(encoder.encode(delta), error));
        CHECK(error.find("before any keyframe") != std::string::npos);
    }
    SUBCASE("a delta of another keyframe's name table") {
        REQUIRE(decoder.decode(encoder.encode(keyframe), error));
        (void)encoder.encode(keyframe); // a keyframe this reader skipped, as at a chunk it entered without its snapshot
        CHECK_FALSE(decoder.decode(encoder.encode(delta), error));
        CHECK(error.find("another keyframe") != std::string::npos);
    }
    SUBCASE("a newer format version") {
        auto bytes = encoder.encode(keyframe);
        bytes[0]   = static_cast<char>(FormatVersion + 1);
        CHECK_FALSE(decoder.decode(bytes, error));
        CHECK(error.find("unsupported animation state version") != std::string::npos);
    }
    SUBCASE("a truncated record leaves the table as it was") {
        REQUIRE(decoder.decode(encoder.encode(keyframe), error));
        Actor newName;
        newName.runtimeId     = 5;
        newName.own.variables = {
            {"variable.fresh", 1.0f}
        };
        auto bytes = encoder.encode({RecordKind::Delta, {newName}, {}});
        CHECK_FALSE(decoder.decode(std::string_view(bytes).substr(0, bytes.size() - 2), error));
        auto const again = decoder.decode(bytes, error);
        REQUIRE(again);
        CHECK(again->actors.front().own.variables.front().first == "variable.fresh");
    }
}

TEST_CASE("animation state: deltas carry only what strays from what a reader expects") {
    // What a reader of a keyframe at tick 0 expects at tick 1: every time and the age one tick on.
    Model model;
    model.apply({RecordKind::Keyframe, {player(0.0f, "animation.re_of.player.kronos.body.idle", 1.0f, 100)}, {}}, 0);
    auto const expected = model.at(1).front();
    auto       onTime   = [] {
        auto actor                         = player(0.0f, "animation.re_of.player.kronos.body.idle", 1.05f, 101);
        actor.own.controllers[1].stateTime = 30.05f;
        actor.children[0].component.controllers[0].stateTime = 2.05f;
        return actor;
    };

    SUBCASE("nothing but time passing, within a frame of the clock") {
        auto after                         = onTime();
        after.own.controllers[0].stateTime = 1.08f;
        CHECK_FALSE(diffActor(&expected, after));
    }
    SUBCASE("a variable and a state change") {
        auto       after = player(3.0f, "animation.re_of.player.kronos.reap_1", 0.01f, 101);
        auto const diff  = diffActor(&expected, after);
        REQUIRE(diff);
        CHECK_FALSE(diff->tickCount);
        REQUIRE(diff->own.variables.size() == 1);
        CHECK(diff->own.variables[0].first == "variable.kronos_action");
        REQUIRE(diff->own.controllers.size() == 1);
        CHECK(diff->own.controllers[0].state == "animation.re_of.player.kronos.reap_1");
    }
    SUBCASE("a state entered again") {
        auto after                             = onTime();
        after.own.controllers[0].stateTime     = 0.02f;
        after.own.controllers[0].clips[0].time = 0.02f;
        auto const diff                        = diffActor(&expected, after);
        REQUIRE(diff);
        CHECK(diff->own.controllers.size() == 1);
    }
    SUBCASE("a clip that runs on its own clock") {
        // A clip held by a custom anim_time_update still reads 1.0, a reader would have run it on to 1.05 and on.
        auto after                             = onTime();
        after.own.controllers[0].clips[0].time = 0.9f;
        auto const diff                        = diffActor(&expected, after);
        REQUIRE(diff);
        REQUIRE(diff->own.controllers.size() == 1);
        CHECK(diff->own.controllers[0].clips[0].time == 0.9f);
    }
    SUBCASE("an age that jumped (respawn)") {
        auto after      = onTime();
        after.tickCount = 3;
        auto const diff = diffActor(&expected, after);
        REQUIRE(diff);
        CHECK(diff->tickCount == 3);
    }
    SUBCASE("an attachable that changed") {
        auto after                                      = onTime();
        after.children[0].component.variables[0].second = 1.0f;
        auto const diff                                 = diffActor(&expected, after);
        REQUIRE(diff);
        REQUIRE(diff->children.size() == 1);
        CHECK(diff->children[0].component.variables.size() == 1);
        CHECK(diff->own.empty());
    }
}

TEST_CASE("animation state: a clock that drifts is written again once it strays") {
    DeltaWriter writer(1000);
    Model       model;
    auto        held = [](int tick) {
        // A state whose time stands still (its clip on a custom clock) while the ticks run.
        auto actor                         = player(0.0f, "animation.re_of.player.kronos.body.idle", 2.0f, 100 + tick);
        actor.own.controllers[1].stateTime = 30.0f + static_cast<float>(tick) / TicksPerSecond;
        actor.children[0].component.controllers[0].stateTime = 2.0f + static_cast<float>(tick) / TicksPerSecond;
        return actor;
    };
    model.apply(writer.next({held(0)}, 0, true), 0);
    for (int tick = 1; tick <= 20; ++tick) model.apply(writer.next({held(tick)}, tick, false), tick);
    // Without the rewrites a reader would have run the state on to 3.0 s.
    CHECK(model.at(20).front().own.controllers[0].stateTime == doctest::Approx(2.0f).epsilon(0.08));
}

TEST_CASE("animation state: the writer keys every interval and the reader lands between keys") {
    DeltaWriter writer(100);
    Model       model;
    Encoder     encoder;
    Decoder     decoder;
    std::string error;
    auto const  feed = [&](Record const& record, int tick) {
        if (record.empty() && record.kind == RecordKind::Delta) return;
        auto decoded = decoder.decode(encoder.encode(record), error);
        REQUIRE(decoded);
        model.apply(*decoded, tick);
    };

    feed(writer.next({player(0.0f, "animation.re_of.player.kronos.body.idle", 4.0f, 200)}, 0, true), 0);
    auto const quiet = writer.next({player(0.0f, "animation.re_of.player.kronos.body.idle", 4.05f, 201)}, 1, false);
    CHECK(quiet.empty());
    // The combo step starts at tick 30, the other controllers ran on; nothing changes for 20 ticks after.
    auto step                         = player(2.0f, "animation.re_of.player.kronos.reap_1", 0.0f, 230);
    step.own.controllers[1].stateTime = 31.5f;
    step.children[0].component.controllers[0].stateTime = 3.5f;
    feed(writer.next({step}, 30, false), 30);

    auto const landed = model.at(50);
    REQUIRE(landed.size() == 1);
    CHECK(landed[0].tickCount == 250);
    CHECK(landed[0].own.variables[0].second == 2.0f);
    auto const& tpp = landed[0].own.controllers[0];
    CHECK(tpp.state == "animation.re_of.player.kronos.reap_1");
    CHECK(tpp.stateTime == doctest::Approx(1.0f));
    CHECK(tpp.clips[0].time == doctest::Approx(1.0f));
    // A controller that did not change keeps the keyframe's time, moved on from the keyframe's tick.
    CHECK(landed[0].own.controllers[1].stateTime == doctest::Approx(32.5f));
    CHECK(landed[0].children[0].component.controllers[0].stateTime == doctest::Approx(4.5f));

    auto const keyed = writer.next({}, 100, false);
    CHECK(keyed.kind == RecordKind::Keyframe);
    feed(keyed, 100);
    CHECK(model.empty());
}

TEST_CASE("animation state: an actor that leaves is dropped from the reader") {
    DeltaWriter writer;
    Model       model;
    auto        other = player(0.0f, "idle", 0.0f);
    other.runtimeId   = 77;
    model.apply(writer.next({player(0.0f, "idle", 0.0f), other}, 0, true), 0);
    auto const gone = writer.next({player(0.0f, "idle", 0.05f)}, 1, false);
    REQUIRE(gone.removed == std::vector<uint64_t>{77});
    model.apply(gone, 1);
    CHECK(model.at(1).size() == 1);
}

TEST_CASE("animation state: restore waits for the actor, then its controllers, within a budget") {
    // Not spawned yet: nothing to do until it is, and nothing at all once the budget runs out.
    CHECK(planRestore(false, false, false, 0, 3, 0, 60).done == false);
    CHECK(planRestore(false, false, false, 0, 3, 60, 60).done == true);
    CHECK(planRestore(false, false, false, 0, 3, 60, 60).variables == false);

    // Spawned: variables go at once, before its controllers first run; controllers wait for the renderer.
    auto step = planRestore(false, true, false, 0, 3, 0, 60);
    CHECK(step.variables);
    CHECK_FALSE(step.controllers);
    CHECK_FALSE(step.done);

    // Built, but the snapshot's controllers are not all there yet.
    step = planRestore(true, true, true, 2, 3, 5, 60);
    CHECK_FALSE(step.variables);
    CHECK_FALSE(step.controllers);
    CHECK_FALSE(step.done);

    step = planRestore(true, true, true, 3, 3, 6, 60);
    CHECK(step.controllers);
    CHECK(step.done);

    // Out of time: whatever is there is restored.
    step = planRestore(true, true, true, 2, 3, 60, 60);
    CHECK(step.controllers);
    CHECK(step.done);
}
