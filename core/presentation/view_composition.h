#pragma once

#include "presentation_extent.h"
#include <optional>

namespace shared_engine {

struct AmorcageSecondaire;

struct ViewSource {
    void* camera;
    void* documentType;
    void* document;
    void* panel;
    PresentationExtent extent;
};

std::optional<ViewSource> ReadViewSource();
bool PrepareViewGraphics(int slot, AmorcageSecondaire& view, const ViewSource& source);
void ActivateViewGraphics(const AmorcageSecondaire& view);

} // namespace shared_engine
