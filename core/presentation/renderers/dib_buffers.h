#pragma once

#include "windows_api.h"
#include <array>

namespace shared_engine {

struct TamponDib {
    HDC dessin;
    HBITMAP image;
    HGDIOBJ objetInitial;
    void* pixels;
};

using DibBuffers = std::array<TamponDib, 2>;

inline void ReleaseDibBuffers(DibBuffers& buffers) noexcept {
    for (auto& buffer : buffers) {
        if (buffer.objetInitial) SelectObject(buffer.dessin, buffer.objetInitial);
        if (buffer.dessin) DeleteDC(buffer.dessin);
        if (buffer.image) DeleteObject(buffer.image);
        buffer = {};
    }
}

// Keep the pair indivisible. A failed second allocation releases both DCs and
// the first bitmap before the next frame tries again.
template<class CreateBitmapFn>
bool EnsureDibBuffers(DibBuffers& buffers, const BITMAPINFO& bitmap, CreateBitmapFn create) noexcept {
    if (buffers[0].pixels && buffers[1].pixels) return true;
    for (auto& buffer : buffers) {
        if (buffer.pixels) continue;
        buffer.dessin = CreateCompatibleDC(nullptr);
        if (buffer.dessin) buffer.image = create(buffer.dessin, &bitmap, DIB_RGB_COLORS, &buffer.pixels, nullptr, 0);
        if (buffer.image) buffer.objetInitial = SelectObject(buffer.dessin, buffer.image);
        if (!buffer.objetInitial || !buffer.pixels) {
            ReleaseDibBuffers(buffers);
            return false;
        }
    }
    return true;
}

} // namespace shared_engine
