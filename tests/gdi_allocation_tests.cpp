#include "presentation/renderers/gdi_presenter.h"
#include "presentation/view_state.h"
#include "test_check.h"

int main() {
    using namespace shared_engine;
    constexpr int slot = PREMIERE_SESSION_SECONDAIRE;
    const HANDLE process = GetCurrentProcess();
    const auto baseline = GetGuiResources(process, GR_GDIOBJECTS);
    // An empty BITMAPINFOHEADER exercises failure after the DC is created.
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        CHECK(!AssureTamponsDib(slot));
    }
    CHECK(GetGuiResources(process, GR_GDIOBJECTS) == baseline);

    auto& bitmap = vues[slot].bitmap.bmiHeader;
    bitmap.biSize = sizeof(bitmap);
    bitmap.biWidth = 2;
    bitmap.biHeight = -2;
    bitmap.biPlanes = 1;
    bitmap.biBitCount = 32;
    bitmap.biCompression = BI_RGB;
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        int allocations = 0;
        auto failSecond = [&](HDC dc, const BITMAPINFO* info, UINT usage, void** pixels,
                              HANDLE section, DWORD offset) -> HBITMAP {
            if (++allocations == 2) return nullptr;
            return CreateDIBSection(dc, info, usage, pixels, section, offset);
        };
        CHECK(!EnsureDibBuffers(vues[slot].tampons, vues[slot].bitmap, failSecond));
        CHECK(allocations == 2);
        for (const auto& buffer : vues[slot].tampons) {
            CHECK(!buffer.dessin && !buffer.image && !buffer.objetInitial && !buffer.pixels);
        }
        CHECK(GetGuiResources(process, GR_GDIOBJECTS) == baseline);
    }
    CHECK(AssureTamponsDib(slot));
    for (const auto& buffer : vues[slot].tampons) CHECK(buffer.pixels);
    const auto allocated = GetGuiResources(process, GR_GDIOBJECTS);
    CHECK(allocated > baseline);
    CHECK(AssureTamponsDib(slot));
    CHECK(GetGuiResources(process, GR_GDIOBJECTS) == allocated);
    LibereTamponsDib(slot);
    LibereTamponsDib(slot);
    CHECK(GetGuiResources(process, GR_GDIOBJECTS) == baseline);
}
