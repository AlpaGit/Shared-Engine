#pragma once

#include "session_slots.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace shared_engine {

constexpr std::size_t NOMBRE_CALQUES = 10;
// TagManager 3.7.14.18 leaves layers 16 through 30 free. The eighth view uses layer 23.
constexpr int CoucheSession(int s) { return EstSessionSecondaire(s) ? (31 - s) : 0; }
constexpr int MasqueCoucheSession(int s) { return EstSessionSecondaire(s) ? (1 << CoucheSession(s)) : 0; }
constexpr int PREMIERE_COUCHE_SECONDAIRE = CoucheSession(MAX_SECONDAIRES);
constexpr int MASQUE_TOUTES_SECONDAIRES = 0x7fffffff & ~((1 << PREMIERE_COUCHE_SECONDAIRE) - 1);
constexpr bool EstCoucheSecondaire(int couche) { return couche >= PREMIERE_COUCHE_SECONDAIRE && couche <= 30; }
constexpr int SessionDeCouche(int couche) noexcept { return EstCoucheSecondaire(couche) ? (31 - couche) : 0; }
constexpr std::uint64_t MasqueCullingScene(int s) { return EstSessionSecondaire(s) ? (1ULL << (s - 1)) : 0ULL; }

struct DispositionInterface {
    std::array<void*, NOMBRE_CALQUES> calques;
    void* liste;
    std::array<void*, NOMBRE_CALQUES> originaux;
};
static_assert(offsetof(DispositionInterface, liste) == 80 && offsetof(DispositionInterface, originaux) == 88);

#ifdef DOFUS_SHARED_ENGINE
bool PrepareCalquesSecondaires(int s);
void LibereCalquesSecondaires(int s);
void BasculeCalquesVisuels(int cible);
int ActiveLayerSlot() noexcept;
#endif

} // namespace shared_engine
