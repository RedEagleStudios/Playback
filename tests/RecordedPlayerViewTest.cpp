#include "playback/replay/RecordedPlayerView.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>

using playback::replay::movingFlag;
using playback::replay::showsNameTag;

// Flag words as the recorder wrote them for a player on ice: sliding after a dash, then walking on input.
TEST_CASE("recorded player: the Moving flag is bit 34 of the first flags word") {
    int64_t const sliding = (int64_t{1} << 47) | (int64_t{1} << 14); // affected by gravity, can show name
    CHECK_FALSE(movingFlag(sliding));
    CHECK(movingFlag(sliding | (int64_t{1} << 34)));
    CHECK_FALSE(movingFlag(int64_t{1} << 33));
    CHECK_FALSE(movingFlag(int64_t{1} << 35));
    CHECK(movingFlag(-1));
}

TEST_CASE("recorded player: its own name tag is hidden unless shown, others keep theirs") {
    std::optional<int64_t> const recorder = -4294967295;
    CHECK_FALSE(showsNameTag(-4294967295, recorder, false));
    CHECK(showsNameTag(-4294967295, recorder, true));
    CHECK(showsNameTag(-8589934591, recorder, false));
    CHECK(showsNameTag(-4294967295, std::nullopt, false));
}
