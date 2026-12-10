#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The client-side animation state of recorded actors: Molang variables by name, every animation controller's state and
// time in it, and the clips playing. Add-ons send their animation controllers once and then drive them through
// variables their stop expressions and transitions set, so a replay that starts or lands after those were built needs
// the state itself, not only the packets. No game types here: the recorder and the replay convert to and from them.
namespace playback::animstate {

inline constexpr int FormatVersion = 1;
// Ticks between full keyframes; the ticks between carry what changed.
inline constexpr int   DefaultKeyframeTicks = 100;
inline constexpr float TicksPerSecond       = 20.0f;

struct Clip {
    std::string name;
    float       time{};

    bool operator==(Clip const&) const = default;
};

struct Controller {
    std::string name;
    // Which copy of a controller with this name, in the order the client walks them (a state can nest a controller).
    int               occurrence{};
    std::string       state;
    float             stateTime{};
    std::vector<Clip> clips;

    bool operator==(Controller const&) const = default;
};

struct Component {
    // Float variables by full name ("variable.kronos_action"), sorted by name.
    std::vector<std::pair<std::string, float>> variables;
    std::vector<Controller>                    controllers;
    // Clips playing outside any controller (the entity's own animate list, single animations).
    std::vector<Clip> clips;

    [[nodiscard]] bool empty() const { return variables.empty() && controllers.empty() && clips.empty(); }
    bool               operator==(Component const&) const = default;
};

// An attachable's state (a held item's), by its position in the actor's child list.
struct Child {
    int       index{};
    Component component;

    bool operator==(Child const&) const = default;
};

struct Actor {
    uint64_t runtimeId{};
    // The client's age of the actor in ticks; q.life_time counts from it, and add-ons store q.life_time in variables.
    std::optional<int32_t> tickCount;
    Component              own;
    std::vector<Child>     children;

    bool operator==(Actor const&) const = default;
};

enum class RecordKind : uint8_t {
    Keyframe = 0, // every tracked actor in full; replaces what the reader had
    Delta    = 1, // what changed since the tick before
};

struct Record {
    RecordKind            kind{RecordKind::Keyframe};
    std::vector<Actor>    actors;
    std::vector<uint64_t> removed; // actors no longer tracked (gone, or out of range)

    [[nodiscard]] bool empty() const { return actors.empty() && removed.empty(); }
    bool               operator==(Record const&) const = default;
};

// Records are versioned (FormatVersion): a reader refuses a version it does not know instead of misreading it.
// Names travel once per keyframe: a keyframe starts a new name table and the deltas after it add to it, so a reader
// has to start at a keyframe (a replay reads a chunk from its snapshot, which holds one, and the first tick of a chunk
// holds another for a reader that crosses into it without the snapshot). Every record carries the serial of the
// keyframe its table started at, so a delta read against another table is refused instead of taking the wrong names.
class Encoder {
public:
    [[nodiscard]] std::string encode(Record const& record);

private:
    std::unordered_map<std::string, uint32_t> mIds;
    uint32_t                                  mSerial{};
};

class Decoder {
public:
    // nullopt with error set on a malformed record, an unknown format version, or a delta of another table.
    [[nodiscard]] std::optional<Record> decode(std::string_view data, std::string& error);
    void                                reset() { mNames.clear(), mSerial.reset(); }

private:
    std::vector<std::string> mNames;
    std::optional<uint32_t>  mSerial;
};

// The replay's view of the recorded state: records applied in order, then read back at any later tick with the
// controller, clip and age times moved on by the ticks since each was recorded.
class Model {
public:
    void reset() { mActors.clear(); }
    void apply(Record const& record, int tick);

    [[nodiscard]] bool empty() const { return mActors.empty(); }
    // Every actor's state at `tick`, ordered by runtime ID.
    [[nodiscard]] std::vector<Actor> at(int tick) const;
    // Each actor's recorded age at `tick`, by runtime ID, for actors whose age was recorded.
    [[nodiscard]] std::vector<std::pair<uint64_t, int32_t>> agesAt(int tick) const;

private:
    struct TimedController {
        Controller value;
        int        tick{};
    };
    struct TimedClip {
        Clip value;
        int  tick{};
    };
    struct TimedComponent {
        std::vector<std::pair<std::string, float>> variables;
        std::vector<TimedController>               controllers;
        std::vector<TimedClip>                     clips;
    };
    struct TimedActor {
        std::optional<int32_t>                      tickCount;
        int                                         tickCountTick{};
        TimedComponent                              own;
        std::vector<std::pair<int, TimedComponent>> children;
    };

    static void      merge(TimedComponent& into, Component const& from, int tick);
    static Component read(TimedComponent const& from, int tick);

    std::unordered_map<uint64_t, TimedActor> mActors;
};

// What `current` has that differs from `expected`, the state a reader of the records so far reads at this tick;
// `expected` null means the actor is new and goes in full. Variables whose value differs, controllers in another state
// or whose state or clip times stray from the expected ones by more than a frame or so (entered again, or a clip with
// its own clock), clip sets that differ, children that appeared or changed, and an age that is not the expected one.
// nullopt when nothing differs.
[[nodiscard]] std::optional<Actor> diffActor(Actor const* expected, Actor const& current);

// Builds one tick's record from the tracked actors against what the records written before read back as.
class DeltaWriter {
public:
    explicit DeltaWriter(int keyframeTicks = DefaultKeyframeTicks) : mKeyframeTicks(keyframeTicks) {}

    // A keyframe when one is due (`forceKeyframe`, the first call, or every keyframeTicks), else the changes since the
    // last call; empty when nothing changed.
    [[nodiscard]] Record next(std::vector<Actor> current, int tick, bool forceKeyframe);
    void                 reset() { mWritten.reset(), mLastKeyframeTick.reset(); }

private:
    int                mKeyframeTicks;
    Model              mWritten; // what the records written so far read back as
    std::optional<int> mLastKeyframeTick;
};

// How far restoring one actor can go this frame. Variables and the age live on the actor and are set as soon as it
// exists, before its controllers first run, so they never see the empty variables of a new actor. Controller states,
// clip times and attachables need the renderer to have built them (`animationReady`), and the controllers the
// snapshot's transitions add (`controllersPresent` of `controllersWanted`); a frame budget bounds the wait, after
// which what is there is restored and the rest is reported missing.
struct RestoreStep {
    bool variables{};
    bool controllers{};
    bool done{};
};
[[nodiscard]] RestoreStep planRestore(
    bool variablesApplied,
    bool actorPresent,
    bool animationReady,
    int  controllersPresent,
    int  controllersWanted,
    int  attempts,
    int  maxAttempts
);

} // namespace playback::animstate
