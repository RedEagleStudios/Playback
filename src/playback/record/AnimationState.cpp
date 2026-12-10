#include "playback/record/AnimationState.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <stdexcept>

namespace playback::animstate {

namespace {

// Seconds a recorded time may stray from the one the reader extrapolates (time recorded plus ticks since) before it is
// written again: frame timing moves a tick's times by a frame or so; a restart or another clock rate moves them more.
constexpr float ClockTolerance = 0.1f;
// Bounds a malformed count before it reserves memory.
constexpr uint64_t MaxCount = 1u << 20;

void putVarUInt(std::string& out, uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<char>((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

void putVarInt(std::string& out, int64_t value) {
    putVarUInt(out, (static_cast<uint64_t>(value) << 1) ^ static_cast<uint64_t>(value >> 63));
}

void putFloat(std::string& out, float value) {
    auto const bits = std::bit_cast<uint32_t>(value);
    for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<char>((bits >> shift) & 0xff));
}

void putString(std::string& out, std::string_view value) {
    putVarUInt(out, value.size());
    out.append(value);
}

class Reader {
public:
    explicit Reader(std::string_view data) : mData(data) {}

    uint8_t byte() {
        if (mPos >= mData.size()) throw std::runtime_error("record ends early");
        return static_cast<uint8_t>(mData[mPos++]);
    }

    uint64_t varUInt() {
        uint64_t value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            auto const next  = byte();
            value           |= static_cast<uint64_t>(next & 0x7f) << shift;
            if (!(next & 0x80)) return value;
        }
        throw std::runtime_error("varint too long");
    }

    int64_t varInt() {
        auto const raw = varUInt();
        return static_cast<int64_t>(raw >> 1) ^ -static_cast<int64_t>(raw & 1);
    }

    uint64_t count() {
        auto const value = varUInt();
        if (value > MaxCount || value > mData.size() - mPos) throw std::runtime_error("count out of range");
        return value;
    }

    float f32() {
        uint32_t bits = 0;
        for (int shift = 0; shift < 32; shift += 8) bits |= static_cast<uint32_t>(byte()) << shift;
        return std::bit_cast<float>(bits);
    }

    std::string string() {
        auto const  size = count();
        std::string value(mData.substr(mPos, size));
        mPos += size;
        return value;
    }

    [[nodiscard]] bool atEnd() const { return mPos == mData.size(); }

private:
    std::string_view mData;
    size_t           mPos{};
};

bool sameBits(float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); }

bool offClock(float expected, float actual) { return std::abs(actual - expected) > ClockTolerance; }

// Whether a clip list moved off the clock the reader runs it on: a clip came or went, restarted, or its time runs at
// another rate (a custom anim_time_update), so extrapolating from the last written time would be wrong.
bool clipsOffClock(std::vector<Clip> const& expected, std::vector<Clip> const& actual) {
    if (expected.size() != actual.size()) return true;
    for (size_t i = 0; i < actual.size(); ++i) {
        if (expected[i].name != actual[i].name || offClock(expected[i].time, actual[i].time)) return true;
    }
    return false;
}

Component diffComponent(Component const& expected, Component const& current) {
    Component out;
    auto      before = expected.variables.begin();
    for (auto const& [name, value] : current.variables) {
        while (before != expected.variables.end() && before->first < name) ++before;
        bool const known = before != expected.variables.end() && before->first == name;
        if (!known || !sameBits(before->second, value)) out.variables.emplace_back(name, value);
    }
    for (auto const& controller : current.controllers) {
        auto const old = std::ranges::find_if(expected.controllers, [&](Controller const& each) {
            return each.name == controller.name && each.occurrence == controller.occurrence;
        });
        if (old == expected.controllers.end() || old->state != controller.state
            || offClock(old->stateTime, controller.stateTime) || clipsOffClock(old->clips, controller.clips)) {
            out.controllers.push_back(controller);
        }
    }
    for (auto const& clip : current.clips) {
        auto const old = std::ranges::find(expected.clips, clip.name, &Clip::name);
        if (old == expected.clips.end() || offClock(old->time, clip.time)) out.clips.push_back(clip);
    }
    return out;
}

template <class Entry, class Key>
Entry& upsert(std::vector<Entry>& entries, Key const& key, auto matches) {
    auto found = std::ranges::find_if(entries, [&](Entry const& each) { return matches(each, key); });
    if (found != entries.end()) return *found;
    return entries.emplace_back();
}

} // namespace

std::string Encoder::encode(Record const& record) {
    if (record.kind == RecordKind::Keyframe) {
        mIds.clear();
        ++mSerial;
    }
    std::vector<std::string_view> added;
    std::string                   body;
    auto const                    name = [&](std::string const& value) {
        auto [found, inserted] = mIds.try_emplace(value, static_cast<uint32_t>(mIds.size()));
        if (inserted) added.push_back(found->first);
        putVarUInt(body, found->second);
    };
    auto const clips = [&](std::vector<Clip> const& values) {
        putVarUInt(body, values.size());
        for (auto const& clip : values) {
            name(clip.name);
            putFloat(body, clip.time);
        }
    };
    auto const component = [&](Component const& value) {
        putVarUInt(body, value.variables.size());
        for (auto const& [variable, number] : value.variables) {
            name(variable);
            putFloat(body, number);
        }
        putVarUInt(body, value.controllers.size());
        for (auto const& controller : value.controllers) {
            name(controller.name);
            putVarUInt(body, static_cast<uint64_t>(controller.occurrence));
            name(controller.state);
            putFloat(body, controller.stateTime);
            clips(controller.clips);
        }
        clips(value.clips);
    };

    putVarUInt(body, record.actors.size());
    for (auto const& actor : record.actors) {
        putVarUInt(body, actor.runtimeId);
        body.push_back(static_cast<char>(actor.tickCount ? 1 : 0));
        if (actor.tickCount) putVarInt(body, *actor.tickCount);
        component(actor.own);
        putVarUInt(body, actor.children.size());
        for (auto const& child : actor.children) {
            putVarUInt(body, static_cast<uint64_t>(child.index));
            component(child.component);
        }
    }
    putVarUInt(body, record.removed.size());
    for (auto const id : record.removed) putVarUInt(body, id);

    std::string out;
    out.push_back(static_cast<char>(FormatVersion));
    out.push_back(static_cast<char>(record.kind));
    putVarUInt(out, mSerial);
    putVarUInt(out, added.size());
    for (auto const value : added) putString(out, value);
    out += body;
    return out;
}

std::optional<Record> Decoder::decode(std::string_view data, std::string& error) {
    try {
        Reader     in(data);
        auto const version = in.byte();
        if (version != FormatVersion) {
            error = std::format("unsupported animation state version {} (this build reads {})", version, FormatVersion);
            return std::nullopt;
        }
        Record     record;
        auto const kind = in.byte();
        if (kind > static_cast<uint8_t>(RecordKind::Delta)) throw std::runtime_error("unknown record kind");
        record.kind         = static_cast<RecordKind>(kind);
        auto const serial   = static_cast<uint32_t>(in.varUInt());
        bool const keyframe = record.kind == RecordKind::Keyframe;
        if (!keyframe && mSerial != serial) {
            error = mSerial ? "a delta of another keyframe" : "a delta before any keyframe";
            return std::nullopt;
        }
        // Read into a copy: a malformed record leaves the table as it was.
        auto names = keyframe ? std::vector<std::string>{} : mNames;
        for (auto added = in.count(); added > 0; --added) names.push_back(in.string());

        auto const name = [&]() -> std::string const& {
            auto const id = in.varUInt();
            if (id >= names.size()) throw std::runtime_error("name out of range");
            return names[id];
        };
        auto const clips = [&](std::vector<Clip>& values) {
            values.resize(in.count());
            for (auto& clip : values) {
                clip.name = name();
                clip.time = in.f32();
            }
        };
        auto const component = [&](Component& value) {
            value.variables.resize(in.count());
            for (auto& [variable, number] : value.variables) {
                variable = name();
                number   = in.f32();
            }
            value.controllers.resize(in.count());
            for (auto& controller : value.controllers) {
                controller.name       = name();
                controller.occurrence = static_cast<int>(in.varUInt());
                controller.state      = name();
                controller.stateTime  = in.f32();
                clips(controller.clips);
            }
            clips(value.clips);
        };

        record.actors.resize(in.count());
        for (auto& actor : record.actors) {
            actor.runtimeId = in.varUInt();
            if (in.byte() & 1) actor.tickCount = static_cast<int32_t>(in.varInt());
            component(actor.own);
            actor.children.resize(in.count());
            for (auto& child : actor.children) {
                child.index = static_cast<int>(in.varUInt());
                component(child.component);
            }
        }
        record.removed.resize(in.count());
        for (auto& id : record.removed) id = in.varUInt();
        if (!in.atEnd()) throw std::runtime_error("trailing bytes");

        mNames  = std::move(names);
        mSerial = serial;
        return record;
    } catch (std::exception const& exception) {
        error = std::format("malformed animation state record: {}", exception.what());
        return std::nullopt;
    }
}

std::optional<Actor> diffActor(Actor const* expected, Actor const& current) {
    if (!expected) return current;
    Actor out;
    out.runtimeId = current.runtimeId;
    bool changed  = false;
    if (current.tickCount && current.tickCount != expected->tickCount) {
        out.tickCount = current.tickCount;
        changed       = true;
    }
    out.own  = diffComponent(expected->own, current.own);
    changed |= !out.own.empty();
    for (auto const& child : current.children) {
        auto const old = std::ranges::find(expected->children, child.index, &Child::index);
        if (old == expected->children.end()) {
            out.children.push_back(child);
            continue;
        }
        auto diff = diffComponent(old->component, child.component);
        if (!diff.empty()) out.children.push_back({child.index, std::move(diff)});
    }
    changed |= !out.children.empty();
    if (!changed) return std::nullopt;
    return out;
}

Record DeltaWriter::next(std::vector<Actor> current, int tick, bool forceKeyframe) {
    std::ranges::sort(current, {}, &Actor::runtimeId);
    Record     record;
    bool const keyframe = forceKeyframe || !mLastKeyframeTick || tick - *mLastKeyframeTick >= mKeyframeTicks;
    if (keyframe) {
        record.kind       = RecordKind::Keyframe;
        record.actors     = std::move(current);
        mLastKeyframeTick = tick;
    } else {
        // Against what a reader of the records so far reads at this tick, so a time that drifts from its extrapolation
        // is written again once it strays, not only when it restarts.
        record.kind         = RecordKind::Delta;
        auto const expected = mWritten.at(tick);
        for (auto const& actor : current) {
            auto const old   = std::ranges::lower_bound(expected, actor.runtimeId, {}, &Actor::runtimeId);
            bool const known = old != expected.end() && old->runtimeId == actor.runtimeId;
            if (auto diff = diffActor(known ? &*old : nullptr, actor)) record.actors.push_back(std::move(*diff));
        }
        for (auto const& actor : expected) {
            if (!std::ranges::binary_search(current, actor.runtimeId, {}, &Actor::runtimeId)) {
                record.removed.push_back(actor.runtimeId);
            }
        }
    }
    mWritten.apply(record, tick);
    return record;
}

void Model::merge(TimedComponent& into, Component const& from, int tick) {
    for (auto const& [name, value] : from.variables) {
        auto found = std::ranges::lower_bound(into.variables, name, {}, &std::pair<std::string, float>::first);
        if (found != into.variables.end() && found->first == name) found->second = value;
        else into.variables.emplace(found, name, value);
    }
    for (auto const& controller : from.controllers) {
        auto& entry = upsert(into.controllers, controller, [](TimedController const& each, Controller const& key) {
            return each.value.name == key.name && each.value.occurrence == key.occurrence;
        });
        entry       = {controller, tick};
    }
    for (auto const& clip : from.clips) {
        auto& entry = upsert(into.clips, clip, [](TimedClip const& each, Clip const& key) {
            return each.value.name == key.name;
        });
        entry       = {clip, tick};
    }
}

Component Model::read(TimedComponent const& from, int tick) {
    Component out;
    out.variables = from.variables;
    for (auto const& [controller, since] : from.controllers) {
        float const elapsed  = static_cast<float>(tick - since) / TicksPerSecond;
        auto&       copy     = out.controllers.emplace_back(controller);
        copy.stateTime      += elapsed;
        for (auto& clip : copy.clips) clip.time += elapsed;
    }
    for (auto const& [clip, since] : from.clips) {
        auto& copy  = out.clips.emplace_back(clip);
        copy.time  += static_cast<float>(tick - since) / TicksPerSecond;
    }
    return out;
}

void Model::apply(Record const& record, int tick) {
    if (record.kind == RecordKind::Keyframe) mActors.clear();
    for (auto const id : record.removed) mActors.erase(id);
    for (auto const& actor : record.actors) {
        auto& entry = mActors[actor.runtimeId];
        if (actor.tickCount) {
            entry.tickCount     = actor.tickCount;
            entry.tickCountTick = tick;
        }
        merge(entry.own, actor.own, tick);
        for (auto const& child : actor.children) {
            auto& slot =
                upsert(entry.children, child.index, [](auto const& each, int index) { return each.first == index; });
            slot.first = child.index;
            merge(slot.second, child.component, tick);
        }
    }
}

std::vector<Actor> Model::at(int tick) const {
    std::vector<Actor> out;
    out.reserve(mActors.size());
    for (auto const& [id, entry] : mActors) {
        auto& actor     = out.emplace_back();
        actor.runtimeId = id;
        if (entry.tickCount) actor.tickCount = *entry.tickCount + (tick - entry.tickCountTick);
        actor.own = read(entry.own, tick);
        for (auto const& [index, component] : entry.children) actor.children.push_back({index, read(component, tick)});
        std::ranges::sort(actor.children, {}, &Child::index);
    }
    std::ranges::sort(out, {}, &Actor::runtimeId);
    return out;
}

std::vector<std::pair<uint64_t, int32_t>> Model::agesAt(int tick) const {
    std::vector<std::pair<uint64_t, int32_t>> out;
    for (auto const& [id, entry] : mActors) {
        if (entry.tickCount) out.emplace_back(id, *entry.tickCount + (tick - entry.tickCountTick));
    }
    return out;
}

RestoreStep planRestore(
    bool variablesApplied,
    bool actorPresent,
    bool animationReady,
    int  controllersPresent,
    int  controllersWanted,
    int  attempts,
    int  maxAttempts
) {
    bool const outOfTime = attempts >= maxAttempts;
    if (!actorPresent) return {false, false, outOfTime};
    RestoreStep step;
    step.variables      = !variablesApplied;
    bool const complete = animationReady && controllersPresent >= controllersWanted;
    step.controllers    = complete || (outOfTime && animationReady);
    step.done           = step.controllers || outOfTime;
    return step;
}

} // namespace playback::animstate
