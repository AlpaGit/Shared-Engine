#pragma once

#include "windows_api.h"
#include "session_slots.h"
#include <bitset>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE
void AfficheVue(HWND fenetre);
bool AfficheVuesGroupees(const std::bitset<MAX_SESSIONS>& comptes);
#endif

} // namespace shared_engine
