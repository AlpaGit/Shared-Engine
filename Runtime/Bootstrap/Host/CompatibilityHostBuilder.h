#pragma once

#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodBackend.h"
#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"
#include "Runtime/Adapters/Compatibility/Dofus/ProfileLoader.h"
#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"
#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppLifecycleBackend.h"
#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiTargets.h"
#include "Runtime/Adapters/Sessions/Dofus/Il2CppSessionBackend.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionBindings.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"

namespace single_window::bootstrap::host {

// Explicit Bootstrap assembly projecting startup-validated external Dofus
// compatibility outcomes into Lifecycle, Sessions, and Audio adapter configurations.
// Only this Bootstrap translation unit bridges Compatibility/Dofus to the other
// adapters; replacing external profiles with direct C# services only changes this
// wiring and removes Adapters/Compatibility/Dofus.
adapters::lifecycle::dofus::HostBoundaryConfig BuildLifecycleConfig(
    const adapters::compatibility::dofus::ProfileLoadResult& load_result,
    adapters::lifecycle::dofus::DofusLifecycleHooks hooks);

adapters::lifecycle::dofus::HostBoundaryConfig BuildLifecycleConfig(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile,
    adapters::lifecycle::dofus::DofusLifecycleHooks hooks);

adapters::sessions::dofus::SessionEndpointConfig BuildSessionConfig(
    const adapters::compatibility::dofus::ProfileLoadResult& load_result,
    adapters::sessions::dofus::DofusSessionHooks hooks);

adapters::sessions::dofus::SessionEndpointConfig BuildSessionConfig(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile,
    adapters::sessions::dofus::DofusSessionHooks hooks);

// Embedded owner-thread integration only. The observation DLL never supplies
// session authority. The lifecycle provider must outlive the session endpoint.
adapters::sessions::dofus::SessionEndpointConfig BuildControlledSessionConfig(
    const adapters::compatibility::dofus::ProfileLoadResult& load_result,
    const core::diagnostics::IHostLifecycleProvider& lifecycle,
    const adapters::sessions::dofus::SessionObjectBindings* objects,
    adapters::sessions::dofus::DofusSessionHooks operations,
    adapters::sessions::dofus::ResolveOwnedObjects resolve);

// Projects startup-validated semantic symbols into provider-local symbol structs
// without introducing any adapter-to-adapter dependency or exposing SemanticSymbolKey
// to Experiments/.
adapters::lifecycle::dofus::LifecycleTargetSymbols BuildLifecycleTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile);

adapters::sessions::dofus::SessionTargetSymbols BuildSessionTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile);

adapters::sessions::dofus::SecondaryCompositorTargetSymbols BuildSecondaryCompositorTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile);

adapters::audio::fmod::AudioManagerTargets BuildAudioTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile);

adapters::presentation::dofus::DofusAccountsUiTargets BuildAccountsUiTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile);

bool SupportsNeutralSecondaryCompositor(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile);

}  // namespace single_window::bootstrap::host
