#pragma once

#include <cstdint>
#include <optional>

namespace playback::visuals {

// Leaves the recording player's own name tag out of the replay, as the player never saw it in game. Installed with the
// mod; inert while no replay names a recording player.
void hookReplayNameTags(bool enable);

// The recording player's unique ID in the open replay, or none when no replay is open.
void setReplayRecorderNameTagActor(std::optional<int64_t> uniqueId);

// The user's choice; off by default. Other players' name tags are never affected.
void               setRecorderNameTagShown(bool shown);
[[nodiscard]] bool isRecorderNameTagShown();

} // namespace playback::visuals
