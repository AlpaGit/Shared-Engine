#pragma once

#include <cstdint>

namespace single_window::core::sessions {

// Matches the persistence scope hierarchy:
// Computer (machine-wide global), Account (per-account), Character (per-character).
enum class OptionScope : std::int32_t {
    Computer = 0,
    Account = 1,
    Character = 2,
};

enum class SharedOptionKind : std::uint8_t {
    Boolean = 0,
    Integer = 1,
    Slider = 2,
};

// Persistence role of a session, independent of host slot layout.
enum class SessionPersistenceRole : std::uint8_t {
    AccountlessShell = 0,
    PlayerSession = 1,
};

// An accountless shell retains startup defaults and must never overwrite
// player-owned preferences on disk.
constexpr bool ShouldAllowOptionSave(SessionPersistenceRole role) noexcept {
    return role == SessionPersistenceRole::PlayerSession;
}

// Synchronous directory backup rotation/copy on options save stalls the shared
// main thread for 500+ ms. Keep normal JSON option saves enabled while deferring
// directory backups whenever sibling player sessions remain active.
constexpr bool ShouldCreateOptionsBackup(
    SessionPersistenceRole role,
    bool requested_backup,
    bool other_player_sessions_active) noexcept {
    return ShouldAllowOptionSave(role) && requested_backup && !other_player_sessions_active;
}

// Only computer-wide (global) allowlisted options from a player session propagate
// live across sibling sessions. Account-scoped and character-scoped options stay
// strictly local to their owning session.
constexpr bool ShouldPropagateOptionChange(
    SessionPersistenceRole source_role,
    OptionScope scope,
    bool sync_in_progress,
    bool is_shared_option) noexcept {
    return source_role == SessionPersistenceRole::PlayerSession &&
           scope == OptionScope::Computer &&
           !sync_in_progress &&
           is_shared_option;
}

// If a session already loaded its character options, the options panel must keep the
// character/game category visible even when a stale flag reported disconnected.
constexpr bool ShouldPromotePlayerConnectedForOptionsTab(
    bool character_options_loaded,
    bool player_connected) noexcept {
    return character_options_loaded && !player_connected;
}

}  // namespace single_window::core::sessions
