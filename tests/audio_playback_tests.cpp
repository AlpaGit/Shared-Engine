#include "audio/audio_bindings.h"
#include "audio/audio_playback.h"
#include "presentation/view_api.h"
#include "sessions/session_state.h"
#include "world/world_state.h"
#include "test_check.h"

namespace {

struct FakeGuid {
    std::uint64_t id;
    unsigned references = 0;
};

struct FakePlayer {
    std::uint64_t current = 0;
    unsigned plays = 0;
};

unsigned stops = 0;

void Play(void* service, void* guid, const void*) {
    auto& player = *static_cast<FakePlayer*>(service);
    ++player.plays;
    player.current = static_cast<FakeGuid*>(guid)->id;
}

} // namespace

namespace shared_engine {
int SessionDuBusVisuel(void*) { return SESSION_INDETERMINEE; }
void Log(const char*) {}
} // namespace shared_engine

int main() {
    using namespace shared_engine;
    using namespace shared_engine::audio;

    FakePlayer player;
    FakeGuid first{1}, second{2}, ambient{3}, equivalent{1};
    apiAmorcagePrete = true;
    apiAmorcage.chainesEgales = [](void* a, void* b, const void*) {
        return static_cast<FakeGuid*>(a)->id == static_cast<FakeGuid*>(b)->id;
    };
    vueApi.keep = [](void* guid, bool) -> void* {
        ++static_cast<FakeGuid*>(guid)->references;
        return guid;
    };
    vueApi.release = [](void* guid) {
        auto& retained = static_cast<FakeGuid*>(guid)->references;
        CHECK(retained == 1);
        --retained;
    };
    vueApi.target = [](void* guid) { return guid; };
    apiAudio.champMusiqueEzn = &player;
    apiAudio.champAmbianceEzn = &player;
    api.fieldGetValue = [](void* service, void*, void* value) {
        *static_cast<std::uint64_t*>(value) = static_cast<FakePlayer*>(service)->current;
    };
    apiAmorcage.ecritChamp = [](void* service, void*, void* value) {
        static_cast<FakePlayer*>(service)->current = *static_cast<std::uint64_t*>(value);
    };
    apiAudio.releaseMusicInstance = [](std::uint64_t id, const void*) {
        CHECK(id != 0);
        ++stops;
    };
    CHECK(!HasTrackPlayer());
    CHECK(!AppliquePisteActiveFmod(&player, &first, false));
    RememberTrackPlayer(false, reinterpret_cast<const void*>(&Play), nullptr);
    RememberTrackPlayer(true, reinterpret_cast<const void*>(&Play), nullptr);
    CHECK(AppliquePisteActiveFmod(&player, &first, false));
    CHECK(MusicPlaying() && !AmbiencePlaying() && ActiveMusicGuid() == &first);
    CHECK(!AppliquePisteActiveFmod(&player, &first, false));
    CHECK(!AppliquePisteActiveFmod(&player, &equivalent, false));
    CHECK(ActiveMusicGuid() == &first && equivalent.references == 0);
    CHECK(player.plays == 1 && first.references == 1 && stops == 0);
    CHECK(AppliquePisteActiveFmod(&player, &ambient, true));
    CHECK(AppliquePisteActiveFmod(&player, &second, false));
    CHECK(first.references == 0 && second.references == 1 && ambient.references == 1);
    CHECK(stops == 1 && MusicPlaying() && AmbiencePlaying());
    StopActiveTracks();
    StopActiveTracks();
    CHECK(!MusicPlaying() && !AmbiencePlaying() && !ActiveMusicGuid());
    CHECK(second.references == 0 && ambient.references == 0 && stops == 3);
    CHECK(AppliquePisteActiveFmod(&player, &first, false));
    CHECK(AppliquePisteActiveFmod(&player, nullptr, false));
    CHECK(!AppliquePisteActiveFmod(&player, nullptr, false));
    CHECK(!MusicPlaying() && !ActiveMusicGuid() && first.references == 0);
    CHECK(player.current == 0 && stops == 4);
}
