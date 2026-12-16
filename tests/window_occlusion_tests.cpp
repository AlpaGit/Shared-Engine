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
void CumulativeCoverage() {
    using shared_engine::OcclusionCoverage;
    using shared_engine::OcclusionRect;

    // Empty target is trivially covered; empty occluders do nothing.
    CHECK(OcclusionCoverage({10, 10, 10, 20}).Covered());
    {
        OcclusionCoverage cov({0, 0, 1000, 1000});
        CHECK(!cov.Covered());
        CHECK(!cov.AddOccluder({0, 0, 0, 1000}));
        CHECK(!cov.AddOccluder({1000, 0, 1500, 1000}));
        CHECK(cov.AddOccluder({-10, -10, 1010, 1010}));
        CHECK(cov.Covered());
    }

    // Two side-by-side windows covering 100% of a target behind them.
    {
        OcclusionCoverage cov({0, 0, 1920, 1080});
        CHECK(!cov.AddOccluder({0, 0, 960, 1080}));
        CHECK(cov.AddOccluder({960, 0, 1920, 1080}));
        CHECK(cov.Covered());
    }

    // A 1-pixel gap leaves the target visible.
    {
        OcclusionCoverage cov({0, 0, 1920, 1080});
        CHECK(!cov.AddOccluder({0, 0, 959, 1080}));
        CHECK(!cov.AddOccluder({960, 0, 1920, 1080}));
        CHECK(!cov.Covered());
        // A third window closing the 1-pixel seam completes occlusion.
        CHECK(cov.AddOccluder({959, 0, 960, 1080}));
        CHECK(cov.Covered());
    }

    // Four tiled quadrants on a negative-coordinate secondary monitor.
    {
        OcclusionCoverage cov({-1920, 0, 0, 1080});
        CHECK(!cov.AddOccluder({-1920, 0, -960, 540}));
        CHECK(!cov.AddOccluder({-960, 0, 0, 540}));
        CHECK(!cov.AddOccluder({-1920, 540, -960, 1080}));
        CHECK(cov.AddOccluder({-960, 540, 0, 1080}));
        CHECK(cov.Covered());
    }

    // Center punch-out followed by outer frame + overlap.
    {
        OcclusionCoverage cov({0, 0, 100, 100});
        CHECK(!cov.AddOccluder({25, 25, 75, 75}));
        CHECK(!cov.AddOccluder({0, 0, 100, 30}));
        CHECK(!cov.AddOccluder({0, 70, 100, 100}));
        CHECK(!cov.AddOccluder({0, 20, 30, 80}));
        CHECK(cov.AddOccluder({70, 20, 100, 80}));
        CHECK(cov.Covered());
    }

    // Adversarial fragmentation beyond MaxPieces must never drop uncovered pixels.
    {
        OcclusionCoverage cov({0, 0, 1000, 1000});
        for (int y = 10; y < 900; y += 30) {
            for (int x = 10; x < 900; x += 30) {
                CHECK(!cov.AddOccluder({x, y, x + 10, y + 10}));
            }
        }
        CHECK(!cov.Covered());
        // A full-cover window still succeeds afterwards.
        CHECK(cov.AddOccluder({0, 0, 1000, 1000}));
        CHECK(cov.Covered());
    }
}
} // namespace

int main() {
    ExpiryAndFocus();
    ReplacedWindowsAffectTheirNeighbours();
    ClockWrap();
    CumulativeCoverage();
}
