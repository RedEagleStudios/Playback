#pragma once

#include <cstdint>
#include <optional>

namespace playback::replay {

// ActorFlags::Moving: bit 34 of the first actor flags word (ActorDataIDs::Reserved0).
inline constexpr int MovingFlagBit = 34;

// Whether a recorded flags word has the Moving flag the recording player's client raised. That client raises it only
// while the player walks on input, and add-on animations read it through q.is_moving; the replay client would raise
// it for any recorded motion (a dash, a knockback, a slide on ice).
[[nodiscard]] constexpr bool movingFlag(int64_t flags) {
    return ((static_cast<uint64_t>(flags) >> MovingFlagBit) & 1U) != 0;
}

// Whether the replay draws an actor's name tag. The recording player never saw its own, so it is left out unless the
// user asks for it; every other actor keeps its tag, and outside a replay (no recording player) nothing changes.
[[nodiscard]] constexpr bool showsNameTag(int64_t actorId, std::optional<int64_t> recorderId, bool recorderTagShown) {
    return recorderTagShown || !recorderId || *recorderId != actorId;
}

} // namespace playback::replay
