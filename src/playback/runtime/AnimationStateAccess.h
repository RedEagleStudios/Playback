#pragma once

#include "playback/record/AnimationState.h"

#include <cstdint>
#include <string>

class Actor;

// Reads and writes an actor's client-side animation state (playback/record/AnimationState.h) in the game's structures.
// Every access checks what it reads (indices in range, the state a player plays belonging to its controller) and skips
// what does not hold, so a game update that moves these structures degrades to a partial restore, not a crash.
namespace playback::runtime {

// Molang keeps variables by an index the game assigns per name in load order, so a recording stores names. The game
// has no lookup from index to name; this hook notes each name as the game assigns its index.
bool hookMolangVariableNames(bool enable);
// The name the game gave `index`, empty when it was assigned before the hook or without a name.
[[nodiscard]] std::string molangVariableName(uint16_t index);

struct CaptureStats {
    int unnamedVariables{}; // variables whose name the hook never saw
    int otherVariables{};   // variables holding something other than a number (actor and item references)
};

[[nodiscard]] animstate::Actor captureAnimationState(Actor& actor, uint64_t runtimeId, CaptureStats& stats);

// Whether the renderer has built the actor's animations; controllers, clips and attachables exist only after that.
[[nodiscard]] bool animationStateReady(Actor& actor);
// How many of the state's own controllers the actor has.
[[nodiscard]] int presentControllers(Actor& actor, animstate::Actor const& state);

struct RestoreStats {
    int variables{};
    int unknownVariables{}; // names the game has no index for (no pack uses them in this session)
    int controllers{};
    int missingControllers{};
    int missingStates{};
    int clips{};
    int missingClips{};
    int children{};
    int missingChildren{};
};

// The actor's own variables and its age.
void restoreAnimationVariables(Actor& actor, animstate::Actor const& state, RestoreStats& stats);
// Controller states and times, clip times, and attachables (their variables, controllers and clips).
void restoreAnimationControllers(Actor& actor, animstate::Actor const& state, RestoreStats& stats);

} // namespace playback::runtime
