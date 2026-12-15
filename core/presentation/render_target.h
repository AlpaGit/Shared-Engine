#pragma once

#include "presentation_extent.h"

namespace shared_engine {

// Texture lifetime remains with the view that allocated it.
bool CreateRenderTarget(void* texture, PresentationExtent extent);
void CopyCameraPose(void* source, void* destination);
void ConfigureViewCamera(int slot, void* source, void* destination, void* texture);
void ConfigureViewPanel(void* panel, void* texture);

} // namespace shared_engine
