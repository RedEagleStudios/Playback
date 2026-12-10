#include "playback/runtime/AnimationStateAccess.h"

#include "mc/deps/core/string/HashedString.h"
#include "mc/util/MolangScriptArg.h"
#include "mc/util/MolangVariable.h"
#include "mc/util/MolangVariableIndex.h"
#include "mc/util/MolangVariableMap.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/animation/ActorAnimationController.h"
#include "mc/world/actor/animation/ActorAnimationControllerInfo.h"
#include "mc/world/actor/animation/ActorAnimationControllerPlayer.h"
#include "mc/world/actor/animation/ActorAnimationControllerPtr.h"
#include "mc/world/actor/animation/ActorAnimationControllerState.h"
#include "mc/world/actor/animation/ActorAnimationControllerStatePlayer.h"
#include "mc/world/actor/animation/ActorAnimationPlayer.h"
#include "mc/world/actor/animation/ActorAnimationType.h"
#include "mc/world/actor/animation/ActorSkeletalAnimationPlayer.h"
#include "mc/world/actor/animation/AnimationComponent.h"

#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace playback::runtime {

namespace {

// Nested controllers deeper than this are not walked; add-on rigs nest one or two levels.
constexpr int MaxDepth = 8;

struct NameTable {
    std::shared_mutex        mutex;
    std::vector<std::string> names;
};

NameTable& nameTable() {
    static NameTable table;
    return table;
}

void noteVariableName(MolangVariableIndex index, char const* name) {
    if (!name || !*name || index == MolangVariableIndex::Unknown) return;
    auto const raw   = static_cast<size_t>(index);
    auto&      table = nameTable();
    {
        std::shared_lock lock(table.mutex);
        if (raw < table.names.size() && !table.names[raw].empty()) return;
    }
    std::unique_lock lock(table.mutex);
    if (raw >= table.names.size()) table.names.resize(raw + 1);
    if (table.names[raw].empty()) table.names[raw] = name;
}

LL_TYPE_STATIC_HOOK(
    MolangVariableIndexHook,
    ll::memory::HookPriority::Normal,
    MolangVariable,
    &MolangVariable::_findOrAddVariableIndex,
    MolangVariableIndex,
    uint64      nameHash,
    char const* name,
    bool        allowSpecialCharacters
) {
    auto const index = origin(nameHash, name, allowSpecialCharacters);
    noteVariableName(index, name);
    return index;
}

// A controller player found in a component, with its name and which copy of that name it is.
struct FoundController {
    ActorAnimationControllerPlayer* player{};
    std::string const*              name{};
    int                             occurrence{};
};

ActorAnimationController* controllerDefinition(ActorAnimationControllerPlayer& player) {
    auto const& info = player.mAnimationControllerPtr->mActorAnimationControllerInfoPtr;
    return info ? info->mPtr.get() : nullptr;
}

std::string const* controllerName(ActorAnimationControllerPlayer& player) {
    auto const& info = player.mAnimationControllerPtr->mActorAnimationControllerInfoPtr;
    return info ? &info->mName->getString() : nullptr;
}

// The player of `state`, checked by identity: the client keeps one per state, but not necessarily in state order.
ActorAnimationControllerStatePlayer*
statePlayerOf(ActorAnimationControllerPlayer& player, ActorAnimationControllerState const* state) {
    if (!state) return nullptr;
    for (auto const& statePlayer : *player.mAnimationControllerStatePlayers) {
        if (statePlayer && statePlayer->mControllerState.get() == state) return statePlayer.get();
    }
    return nullptr;
}

ActorAnimationControllerState const* stateAt(ActorAnimationController& definition, int index) {
    auto const& states = *definition.mStates;
    if (index < 0 || static_cast<size_t>(index) >= states.size()) return nullptr;
    return states[static_cast<size_t>(index)].get();
}

void collectControllers(
    ActorAnimationPlayer&                 player,
    std::vector<FoundController>&         out,
    std::unordered_map<std::string, int>& occurrences,
    int                                   depth
) {
    if (depth > MaxDepth || player.getAnimationType() != ActorAnimationType::AnimationController) return;
    auto& controller = static_cast<ActorAnimationControllerPlayer&>(player);
    if (auto const* name = controllerName(controller)) {
        out.push_back({&controller, name, occurrences[*name]++});
    }
    for (auto const& statePlayer : *controller.mAnimationControllerStatePlayers) {
        if (!statePlayer) continue;
        for (auto const& child : *statePlayer->mAnimationPlayers) {
            if (child) collectControllers(*child, out, occurrences, depth + 1);
        }
    }
}

std::vector<FoundController> controllersOf(AnimationComponent& component) {
    std::vector<FoundController>         out;
    std::unordered_map<std::string, int> occurrences;
    for (auto const& player : *component.mComponentAnimationPlayers) {
        if (player) collectControllers(*player, out, occurrences, 0);
    }
    return out;
}

FoundController const* findController(std::vector<FoundController> const& found, animstate::Controller const& wanted) {
    auto const match = std::ranges::find_if(found, [&](FoundController const& each) {
        return *each.name == wanted.name && each.occurrence == wanted.occurrence;
    });
    return match == found.end() ? nullptr : &*match;
}

ActorSkeletalAnimationPlayer* skeletal(ActorAnimationPlayer* player) {
    if (!player || player->getAnimationType() != ActorAnimationType::SkeletalAnimation) return nullptr;
    return static_cast<ActorSkeletalAnimationPlayer*>(player);
}

void captureClips(
    std::vector<std::shared_ptr<ActorAnimationPlayer>> const& players,
    std::vector<animstate::Clip>&                             out
) {
    for (auto const& player : players) {
        if (auto* clip = skeletal(player.get())) out.push_back({clip->getRawName().getString(), clip->mAnimTime});
    }
}

void captureVariables(
    MolangVariableMap const&                    map,
    std::vector<std::pair<std::string, float>>& out,
    runtime::CaptureStats&                      stats
) {
    auto const& offsets   = *map.mMapFromVariableIndexToVariableArrayOffset;
    auto const& variables = *map.mVariables;
    for (size_t index = 0; index < offsets.size(); ++index) {
        auto const offset = offsets[index];
        if (offset < 0 || static_cast<size_t>(offset) >= variables.size() || !variables[offset]) continue;
        auto const& value = variables[offset]->mValue.get();
        if (value.mType != MolangScriptArgType::Float) {
            ++stats.otherVariables;
            continue;
        }
        auto name = molangVariableName(static_cast<uint16_t>(index));
        if (name.empty()) {
            ++stats.unnamedVariables;
            continue;
        }
        out.emplace_back(std::move(name), value.mPOD.mFloat);
    }
    std::ranges::sort(out, {}, &std::pair<std::string, float>::first);
}

animstate::Component
captureComponent(AnimationComponent& component, MolangVariableMap const& variables, CaptureStats& stats) {
    animstate::Component out;
    captureVariables(variables, out.variables, stats);
    for (auto const& found : controllersOf(component)) {
        auto* definition = controllerDefinition(*found.player);
        if (!definition) continue;
        auto const* state = stateAt(*definition, found.player->mCurrStateIndex);
        if (!state) continue;
        animstate::Controller controller{*found.name, found.occurrence, state->mName->getString(), 0.0f, {}};
        if (auto* statePlayer = statePlayerOf(*found.player, state)) {
            controller.stateTime = statePlayer->mStateTime;
            captureClips(*statePlayer->mAnimationPlayers, controller.clips);
        }
        out.controllers.push_back(std::move(controller));
    }
    captureClips(*component.mComponentAnimationPlayers, out.clips);
    return out;
}

void restoreVariables(
    MolangVariableMap&                                map,
    std::vector<std::pair<std::string, float>> const& values,
    RestoreStats&                                     stats
) {
    for (auto const& [name, value] : values) {
        auto const index = MolangVariable::_findOrAddVariableIndex(HashedString::computeHash(name), name.c_str(), true);
        if (index == MolangVariableIndex::Unknown) {
            ++stats.unknownVariables;
            continue;
        }
        map.setMolangVariable(index, MolangScriptArg(value));
        ++stats.variables;
    }
}

void restoreClips(
    std::vector<std::shared_ptr<ActorAnimationPlayer>> const& players,
    std::vector<animstate::Clip> const&                       clips,
    RestoreStats&                                             stats
) {
    for (auto const& wanted : clips) {
        auto const match = std::ranges::find_if(players, [&](auto const& player) {
            auto* clip = skeletal(player.get());
            return clip && clip->getRawName().getString() == wanted.name;
        });
        if (match == players.end()) {
            ++stats.missingClips;
            continue;
        }
        auto* clip          = skeletal(match->get());
        clip->mAnimTime     = wanted.time;
        clip->mLastAnimTime = wanted.time;
        // Recomputed from the time on the clip's next update; left set, it would end the state before that.
        clip->mAnimationFinished = false;
        ++stats.clips;
    }
}

void restoreComponentControllers(
    AnimationComponent&         component,
    animstate::Component const& state,
    RestoreStats&               stats
) {
    auto const found = controllersOf(component);
    for (auto const& wanted : state.controllers) {
        auto const* match = findController(found, wanted);
        if (!match) {
            ++stats.missingControllers;
            continue;
        }
        auto& player     = *match->player;
        auto* definition = controllerDefinition(player);
        if (!definition) {
            ++stats.missingControllers;
            continue;
        }
        auto const& states      = *definition->mStates;
        auto const  target      = std::ranges::find_if(states, [&](auto const& state) {
            return state && state->mName->getString() == wanted.state;
        });
        auto*       statePlayer = target == states.end() ? nullptr : statePlayerOf(player, target->get());
        if (!statePlayer) {
            ++stats.missingStates;
            continue;
        }
        int const index = static_cast<int>(target - states.begin());
        if (player.mCurrStateIndex != index) {
            // Entering the state the client way would run its entry and blend from the current one; the restored
            // state was entered long ago in the recording.
            player.mCurrStateIndex            = index;
            player.mLastStateIndex            = index;
            player.mNextStateIndex            = -1;
            player.mBlendTransitionStateIndex = -1;
            player.mBlendTransitionTime       = 0.0f;
        }
        statePlayer->mStateTime = wanted.stateTime;
        // A transition on q.any_animation_finished reads these before the clips update in the frame.
        statePlayer->mAnimationFinished = false;
        player.mAnimationFinished       = false;
        restoreClips(*statePlayer->mAnimationPlayers, wanted.clips, stats);
        ++stats.controllers;
    }
    restoreClips(*component.mComponentAnimationPlayers, state.clips, stats);
}

// The child at `index` when its controllers match the recorded ones, else the first child that has them all.
AnimationComponent::ChildAnimationComponentInfo*
matchChild(AnimationComponent& component, animstate::Child const& wanted) {
    auto& children = *component.mChildAnimationComponents;
    auto  holds    = [&](AnimationComponent::ChildAnimationComponentInfo& child) {
        auto* childComponent = child.mChildAnimationComponent.get();
        if (!childComponent) return false;
        auto const found = controllersOf(*childComponent);
        return std::ranges::all_of(wanted.component.controllers, [&](animstate::Controller const& controller) {
            return findController(found, controller) != nullptr;
        });
    };
    if (wanted.index >= 0 && static_cast<size_t>(wanted.index) < children.size()
        && holds(children[static_cast<size_t>(wanted.index)])) {
        return &children[static_cast<size_t>(wanted.index)];
    }
    if (wanted.component.controllers.empty()) return nullptr;
    auto const other = std::ranges::find_if(children, holds);
    return other == children.end() ? nullptr : &*other;
}

} // namespace

bool hookMolangVariableNames(bool enable) {
    if (enable) return MolangVariableIndexHook::hook() == 0;
    return MolangVariableIndexHook::unhook();
}

std::string molangVariableName(uint16_t index) {
    auto&            table = nameTable();
    std::shared_lock lock(table.mutex);
    return index < table.names.size() ? table.names[index] : std::string{};
}

animstate::Actor captureAnimationState(Actor& actor, uint64_t runtimeId, CaptureStats& stats) {
    animstate::Actor out;
    out.runtimeId   = runtimeId;
    out.tickCount   = actor.mTickCount;
    auto& component = actor.getAnimationComponent();
    out.own         = captureComponent(component, *actor.mMolangVariables, stats);
    auto& children  = *component.mChildAnimationComponents;
    for (size_t index = 0; index < children.size(); ++index) {
        auto& child          = children[index];
        auto* childComponent = child.mChildAnimationComponent.get();
        if (!childComponent) continue;
        auto state = captureComponent(*childComponent, *child.mMolangVariableMap, stats);
        if (!state.empty()) out.children.push_back({static_cast<int>(index), std::move(state)});
    }
    return out;
}

bool animationStateReady(Actor& actor) {
    auto const* component = actor.mAnimationComponent.get();
    return component && component->mAnimationComponentInitialized;
}

int presentControllers(Actor& actor, animstate::Actor const& state) {
    auto const found = controllersOf(actor.getAnimationComponent());
    return static_cast<int>(std::ranges::count_if(state.own.controllers, [&](animstate::Controller const& wanted) {
        return findController(found, wanted) != nullptr;
    }));
}

void restoreAnimationVariables(Actor& actor, animstate::Actor const& state, RestoreStats& stats) {
    restoreVariables(*actor.mMolangVariables, state.own.variables, stats);
    if (state.tickCount) actor.mTickCount = *state.tickCount;
}

void restoreAnimationControllers(Actor& actor, animstate::Actor const& state, RestoreStats& stats) {
    auto& component = actor.getAnimationComponent();
    restoreComponentControllers(component, state.own, stats);
    for (auto const& wanted : state.children) {
        auto* child = matchChild(component, wanted);
        if (!child) {
            ++stats.missingChildren;
            continue;
        }
        restoreVariables(*child->mMolangVariableMap, wanted.component.variables, stats);
        restoreComponentControllers(*child->mChildAnimationComponent.get(), wanted.component, stats);
        ++stats.children;
    }
}

} // namespace playback::runtime
