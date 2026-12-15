#pragma once

#include "windows_api.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE
LONG HauteurVue(int s);
RECT RectangleImage(int s, const RECT& client);
bool AssureTamponsDib(int s);
void LibereTamponsDib(int s);
void PeintImageVue(int s, HDC dc, const RECT& bounds, bool effaceMarges);
#endif

} // namespace shared_engine
