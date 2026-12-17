#pragma once

#include "CameraKeyframe.h"
#include "SubActor.h"
#include "Track.h"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace playback::state::editing::model {

struct SelectedKeyframe {
    std::string trackId;
    int         tick{};
};

struct SelectedClip {
    std::string trackId;
    std::string clipId;
};

struct SelectedMarker {
    std::string markerId;
};

struct SelectedTrack {
    std::string trackId;
};

struct SelectedTransition {
    std::string transitionId;
};

struct SelectedWorldActor {};
struct SelectedWorldActorSegment {
    std::string segmentId;
};
struct SelectedSubActor {
    std::string subActorId;
};
struct SelectedCamera {
    std::string cameraId;
};
struct SelectedPoseKey {
    std::string poseKeyId;
};
// A title, shape or model layer.
struct SelectedOverlay {
    std::string overlayId;
};

using Selection = std::variant<
    SelectedKeyframe,
    SelectedClip,
    SelectedMarker,
    SelectedTrack,
    SelectedTransition,
    SelectedWorldActor,
    SelectedWorldActorSegment,
    SelectedSubActor,
    SelectedCamera,
    SelectedPoseKey,
    SelectedOverlay>;

struct EditorStateExt;

class SelectionModel {
public:
    void                                   select(Selection sel);
    void                                   clear();
    [[nodiscard]] bool                     hasSelection() const;
    [[nodiscard]] const Selection*         getSelection() const;
    [[nodiscard]] std::vector<std::string> selectedIds() const;

    // Drops the selection when the object it points at is gone, e.g. after reloading a project.
    void pruneInvalid(EditorStateExt const& state);

    // Multi-keyframe selection. The primary selection stays a SelectedKeyframe (the most recently
    // picked one) and the set always contains it; selecting anything else empties the set.
    void                                               setKeyframes(std::vector<SelectedKeyframe> keys);
    void                                               toggleKeyframe(SelectedKeyframe key);
    [[nodiscard]] bool                                 isKeyframeSelected(std::string const& trackId, int tick) const;
    [[nodiscard]] std::vector<SelectedKeyframe> const& keyframes() const { return mKeyframes; }
    [[nodiscard]] std::size_t                          keyframeCount() const { return mKeyframes.size(); }
    // Counts the picks (select, setKeyframes, toggleKeyframe), not clears or prunes, so a view can follow each new
    // pick, even of what was already selected.
    [[nodiscard]] std::uint64_t pickCount() const { return mPickCount; }

    template <typename T>
    [[nodiscard]] const T* getAs() const {
        if (!mSelection) return nullptr;
        return std::get_if<T>(&(*mSelection));
    }

private:
    std::optional<Selection>      mSelection;
    std::vector<SelectedKeyframe> mKeyframes;
    std::uint64_t                 mPickCount{};
};

} // namespace playback::state::editing::model
