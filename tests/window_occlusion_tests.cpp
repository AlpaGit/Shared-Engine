#include "presentation/window_occlusion.h"
#include "test_check.h"
#include <limits>

namespace {
using Cache = shared_engine::WindowOcclusion<unsigned, 3>;

void ExpiryAndFocus() {
    Cache cache;
    const Cache::Windows windows{11, 0, 33};
    int probes = 0;
    auto measure = [&](unsigned target, unsigned foreground) {
        CHECK(target != 0);
        ++probes;
        return target != foreground;
    };
    cache.Refresh(0, 0, windows, measure);
    CHECK(probes == 2 && cache.Covered(0) && !cache.Covered(1) && cache.Covered(2));
    CHECK(!cache.Covered(3));
    cache.Refresh(199, 0, windows, measure);
    CHECK(probes == 2);
    cache.Refresh(200, 0, windows, measure);
    CHECK(probes == 4);
    cache.Refresh(201, 11, windows, measure);
    CHECK(probes == 6 && !cache.Covered(0) && cache.Covered(2));
    cache.Invalidate();
    cache.Refresh(201, 11, windows, measure);
    CHECK(probes == 8);
}

void ReplacedWindowsAffectTheirNeighbours() {
    Cache cache;
    Cache independent;
    unsigned top = 1;
    auto measure = [&](unsigned target, unsigned) { return target != top; };
    cache.Refresh(1, 0, {1, 0, 0}, measure);
    CHECK(!cache.Covered(0));
    top = 2;
    cache.Refresh(1, 0, {1, 2, 0}, measure);
    CHECK(cache.Covered(0) && !cache.Covered(1));
    independent.Refresh(1, 0, {1, 2, 0}, measure);
    top = 1;
    cache.Refresh(1, 0, {1, 3, 0}, measure);
    CHECK(!cache.Covered(0) && cache.Covered(1));
    CHECK(independent.Covered(0) && !independent.Covered(1));
    cache.Refresh(1, 0, {1, 0, 0}, measure);
    CHECK(!cache.Covered(1));
}

void ClockWrap() {
    Cache cache;
    unsigned probes = 0;
    auto measure = [&](unsigned, unsigned) { ++probes; return false; };
    cache.Refresh((std::numeric_limits<std::uint64_t>::max)() - 99, 0, {1}, measure);
    cache.Refresh((std::numeric_limits<std::uint64_t>::max)(), 0, {1}, measure);
    CHECK(probes == 1);
    cache.Refresh(99, 0, {1}, measure);
    CHECK(probes == 1);
    cache.Refresh(100, 0, {1}, measure);
    CHECK(probes == 2);
}
} // namespace

int main() {
    ExpiryAndFocus();
    ReplacedWindowsAffectTheirNeighbours();
    ClockWrap();
}
