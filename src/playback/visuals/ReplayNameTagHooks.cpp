#include "ReplayNameTagHooks.h"

#include "playback/Playback.h"
#include "playback/replay/RecordedPlayerView.h"

#include "ll/api/memory/Hook.h"
#include "mc/client/renderer/actor/ActorRenderDispatcher.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/minecraft_renderer/objects/NameTagRenderObject.h"
#include "mc/world/actor/Actor.h"

#include <atomic>
#include <limits>
#include <string>
#include <vector>

namespace playback::visuals {

namespace {

constexpr int64_t NoRecorder = std::numeric_limits<int64_t>::min();

std::atomic<int64_t> gRecorder{NoRecorder};
std::atomic<bool>    gRecorderTagShown{false};

// Every actor's name tag goes through here on its way to the renderer.
LL_TYPE_INSTANCE_HOOK(
    RecorderNameTagHook,
    ll::memory::HookPriority::Normal,
    ActorRenderDispatcher,
    &ActorRenderDispatcher::extractRenderTextObjects,
    std::vector<NameTagRenderObject>,
    Font&              font,
    Tessellator&       tessellator,
    Actor&             actor,
    std::string const& str,
    Vec3               camTargetPos,
    float              a,
    mce::Color         color
) {
    auto const recorder = gRecorder.load(std::memory_order_relaxed);
    if (recorder != NoRecorder
        && !replay::showsNameTag(
            actor.getOrCreateUniqueID().rawID,
            recorder,
            gRecorderTagShown.load(std::memory_order_relaxed)
        )) {
        return {};
    }
    return origin(font, tessellator, actor, str, camTargetPos, a, color);
}

} // namespace

void hookReplayNameTags(bool enable) {
    static bool installed = false;
    if (enable == installed) return;
    if (enable) {
        installed = RecorderNameTagHook::hook() == 0;
        if (!installed) {
            Playback::getInstance().getSelf().getLogger().warn(
                "Unable to hook name tags; replays will show the recording player's own name tag"
            );
        }
        return;
    }
    RecorderNameTagHook::unhook();
    installed = false;
    gRecorder.store(NoRecorder, std::memory_order_relaxed);
}

void setReplayRecorderNameTagActor(std::optional<int64_t> uniqueId) {
    gRecorder.store(uniqueId.value_or(NoRecorder), std::memory_order_relaxed);
}

void setRecorderNameTagShown(bool shown) { gRecorderTagShown.store(shown, std::memory_order_relaxed); }

bool isRecorderNameTagShown() { return gRecorderTagShown.load(std::memory_order_relaxed); }

} // namespace playback::visuals
