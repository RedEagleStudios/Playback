#pragma once

#include "imgui.h"

#include <optional>
#include <span>

namespace playback::editor::ui {

struct Rect {
    ImVec2 min;
    ImVec2 max;

    [[nodiscard]] float GetWidth() const { return max.x - min.x; }
    [[nodiscard]] float GetHeight() const { return max.y - min.y; }
};

// A ratio a band drag pulls onto when it comes within a few pixels, named in a tooltip while it holds there.
struct SnapTarget {
    float       ratio{};
    char const* label{};
};

// Each split fills the current window, which must cover exactly the splitter band.
class Splitter {
public:
    struct Drag {
        // `extent` is the length in pixels the ratio is a share of; `growth` is +1 when dragging right (or down) raises
        // the ratio and -1 when dragging left (or up) does.
        float                       extent{};
        float                       growth{1.0f};
        float                       min{};
        float                       max{1.0f};
        std::span<SnapTarget const> targets;
        // Off, or with Alt held, the band follows the mouse alone.
        bool snap{true};
    };

    // `vertical` bands split left from right and drag along X. Returns the new ratio while the band is dragged.
    std::optional<float> draw(char const* id, bool vertical, float ratio, Drag const& drag);

private:
    float mDragStartRatio{};
};

} // namespace playback::editor::ui
