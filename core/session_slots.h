#pragma once

namespace shared_engine {

constexpr int PREMIERE_SESSION_SECONDAIRE = 1;
constexpr int MAX_SECONDAIRES = 8;
constexpr int MAX_SESSIONS = MAX_SECONDAIRES + 1;
constexpr int SESSION_INDETERMINEE = -1;

constexpr bool EstSessionValide(int s) { return s >= 0 && s < MAX_SESSIONS; }
constexpr bool EstSessionSecondaire(int s) { return s >= PREMIERE_SESSION_SECONDAIRE && s < MAX_SESSIONS; }
constexpr char LettreSession(int s) { return EstSessionValide(s) ? static_cast<char>('A' + s) : '?'; }

} // namespace shared_engine
