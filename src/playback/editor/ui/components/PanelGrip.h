#pragma once

#include "playback/editor/ui/PanelContext.h"

namespace playback::editor::ui {

// A grip at the cursor that moves `panel`: dragging it hands the panel to the editor, which shows where it would dock
// and docks it where the mouse is let go. A plain click opens the layout menu.
void panelGrip(PanelContext const& ctx, layout::MovablePanel panel, char const* tooltip);

// The layout choices as menu items, for View > Layout and the grips' menu.
void layoutMenuItems(PanelContext const& ctx, bool enabled = true);

} // namespace playback::editor::ui
