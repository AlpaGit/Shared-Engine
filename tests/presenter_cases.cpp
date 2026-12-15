#include "test_check.h"

namespace shared_engine {

void ExpectSwapTarget(int slot, unsigned width, unsigned height) {
    const auto target = presentateursD3D12[slot].tailleCible.Load();
    CHECK(target.width == width && target.height == height);
}

void SetPresenterStatus(bool failed, std::uint64_t frames) {
    auto& presenter = presentateursD3D12[1];
    presenter.actif = true;
    presenter.enEchec = failed;
    presenter.imagesPresentees = frames;
}

void CheckPresenter() {
    CHECK(FormatSrvD3D12(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) == DXGI_FORMAT_R8G8B8A8_UNORM);
    CHECK(FormatSrvD3D12(DXGI_FORMAT_B8G8R8A8_TYPELESS) == DXGI_FORMAT_B8G8R8A8_UNORM);
    CHECK(FormatSrvD3D12(DXGI_FORMAT_R16G16B16A16_TYPELESS) == DXGI_FORMAT_R16G16B16A16_FLOAT);
    CHECK(FormatSrvD3D12(DXGI_FORMAT_R10G10B10A2_UNORM) == DXGI_FORMAT_R10G10B10A2_UNORM);

    auto& d = presentateursD3D12[1];
    d.eventPresent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(d.eventPresent);
    d.actif = true;
    d.imagesPresentees = 31;
    d.presentEnCours = true;
    FermePresentateurD3D12(1);
    ReleaseCompletedPresenters();
    const auto pending = EtatPresentationD3D12(1);
    CHECK(!pending.active && pending.imagesPresented == 31);
    CHECK(d.releasePending && d.eventPresent && SetEvent(d.eventPresent));
    d.presentEnCours = false;
    ReleaseCompletedPresenters();
    CHECK(!d.releasePending && !d.eventPresent);
    CHECK(EtatPresentationD3D12(1).imagesPresented == 0);
}

} // namespace shared_engine
