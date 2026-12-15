#include "presentation/view_composition.h"
#include "presentation/render_target.h"
#include "presentation/view_state.h"
#include "sessions/session_state.h"
#include "world/map_state.h"
#include "world/world_state.h"
#include "test_check.h"
#include <string>
#include <vector>

namespace {
using namespace shared_engine;

int root, document, camera, panel, layout;
int nextDocument, nextCamera, nextPanel, texture;
bool uiActive, cameraActive;
bool panelBound, layoutBound, cameraConfigured, panelConfigured;
bool textureReady, reusePanel;
bool textureConstructed, cameraCopied, urpCopied, eventsDisabled, panelTarget, clearColorDisabled;
int textureAllocations;
std::vector<std::string> messages;
int width = 7680;
void* missing = nullptr;

void InstallApi() {
    apiSession.classeDocument = &document;
    vueApi.cameraClass = &camera;
    vueApi.panelClass = &panel;
    vueApi.isAlive = [](void* item, const void*) { return item && item != missing; };
    apiAmorcage.tagInterfacePrimaire = [](const void*) -> void* { return &root; };
    apiAmorcage.trouveObjet = [](void* tag, const void*) { return tag; };
    apiAmorcage.cameraPrincipale = [](const void*) -> void* { return &camera; };
    apiAmorcage.litComposant = [](void* item, void* type, const void*) -> void* {
        CHECK(item == &root && type == &document);
        return &document;
    };
    apiSession.reglagesDocument = [](void* item, const void*) -> void* {
        CHECK(item == &document);
        return &panel;
    };
    vueApi.largeurCamera = [](void*, const void*) { return width; };
    vueApi.hauteurCamera = [](void*, const void*) { return 4320; };
    vueApi.construitTexture = [](void* item, int w, int h, int depth, const void*) {
        CHECK(item == &texture && w == 3840 && h == 2160 && depth == 24);
        textureConstructed = true;
    };
    vueApi.creeTexture = [](void* item, const void*) {
        CHECK(item == &texture && textureConstructed);
        textureConstructed = false;
        return textureReady;
    };
    apiCarte.copieCamera = [](void* dst, void* src, const void*) {
        CHECK(textureReady && src == &camera && dst == &nextCamera);
        cameraCopied = true;
    };
    apiCarte.masqueEvenements = [](void* item, int mask, const void*) {
        CHECK(item == &nextCamera && mask == 0);
        eventsDisabled = true;
    };
    vueApi.cibleCamera = [](void* item, void* target, const void*) {
        CHECK(cameraCopied && urpCopied && item == &nextCamera && target == &texture);
        cameraConfigured = true;
    };
    vueApi.ciblePanneau = [](void* item, void* target, const void*) {
        CHECK(item == &nextPanel && target == &texture);
        panelTarget = true;
    };
    vueApi.regleEffacement = [](void* item, bool value, const void*) {
        CHECK(item == &nextPanel && !value);
        clearColorDisabled = true;
    };
    vueApi.regleEffacementProfondeur = [](void* item, bool value, const void*) {
        CHECK(item == &nextPanel && value);
        panelConfigured = true;
    };
    apiAmorcage.activeObjet = [](void* item, bool active, const void*) {
        CHECK(item == &uiActive || item == &cameraActive);
        if (active) CHECK(panelBound && layoutBound && cameraConfigured && panelConfigured);
        *static_cast<bool*>(item) = active;
    };
    apiAmorcage.ajouteComposant = [](void* item, void* type, const void*) -> void* {
        CHECK(!uiActive && !cameraActive);
        if (item == &uiActive && type == &document) return &nextDocument;
        CHECK(item == &cameraActive && type == &camera);
        return &nextCamera;
    };
    apiSession.dupliqueObjet = [](void* item, const void*) -> void* {
        CHECK(item == &panel);
        return reusePanel ? &panel : &nextPanel;
    };
    pointeurApi.alloueObjet = [](const void*) -> void* {
        ++textureAllocations;
        return missing == &texture ? nullptr : &texture;
    };
    apiSession.affecteReglages = [](void* item, void* settings, const void*) {
        CHECK(item == &nextDocument && settings == &nextPanel);
        panelBound = true;
    };
    apiAmorcage.litUxml = [](void* item, const void*) -> void* {
        CHECK(item == &document);
        return &layout;
    };
    apiAmorcage.affecteUxml = [](void* item, void* asset, const void*) {
        CHECK(item == &nextDocument && asset == &layout);
        layoutBound = true;
    };
}

void InitView(AmorcageSecondaire& view, const ViewSource& source) {
    uiActive = cameraActive = true;
    view.objetInterface = &uiActive;
    view.objetCameraB = &cameraActive;
    view.documentA = source.document;
}
} // namespace

namespace shared_engine {
void Log(const char* message) { messages.emplace_back(message); }
void* TypeUnity(void* type) { return type; }
bool InstanceVivante(void* item, void*) { return item && item != missing; }
void SynchroniseDonneesCameraUrp(void* source, void* destination, int slot) {
    CHECK(slot == 1 && source == &camera && destination == &nextCamera);
    urpCopied = true;
}
} // namespace shared_engine

int main() {
    InstallApi();
    for (auto* unavailable : {&root, &document, &camera, &panel}) {
        missing = unavailable;
        CHECK(!ReadViewSource());
    }
    missing = nullptr;
    width = 0;
    CHECK(!ReadViewSource());
    width = 7680;
    const auto source = ReadViewSource();
    CHECK(source);
    reusePanel = true;
    AmorcageSecondaire invalid{};
    InitView(invalid, *source);
    CHECK(!PrepareViewGraphics(1, invalid, *source));
    CHECK(!invalid.panneauB && !uiActive && !cameraActive && textureAllocations == 0);
    reusePanel = false;
    for (auto* unavailable : {&nextCamera, &nextDocument, &nextPanel, &texture}) {
        missing = unavailable;
        AmorcageSecondaire partial{};
        InitView(partial, *source);
        CHECK(!PrepareViewGraphics(1, partial, *source));
        CHECK(!partial.texture && !uiActive && !cameraActive);
    }
    missing = nullptr;
    AmorcageSecondaire failed{};
    InitView(failed, *source);
    CHECK(!PrepareViewGraphics(1, failed, *source));
    CHECK(messages.size() == 2);
    CHECK(messages[0] == "view=texture_alloc_failed session=B expected=3840x2160");
    CHECK(messages[1] == "view=texture_create_failed session=B expected=3840x2160");
    CHECK(failed.panneauB == &nextPanel && failed.texture == &texture);
    CHECK(failed.documentB == &nextDocument && failed.cameraB == &nextCamera);
    CHECK(!cameraConfigured && !panelConfigured && !uiActive && !cameraActive);
    CHECK(!cameraCopied && !eventsDisabled && !panelTarget && !clearColorDisabled);
    textureReady = true;
    AmorcageSecondaire view{};
    InitView(view, *source);
    CHECK(PrepareViewGraphics(1, view, *source));
    CHECK(cameraConfigured && panelConfigured && !panelBound && !layoutBound);
    CHECK(cameraCopied && eventsDisabled && panelTarget && clearColorDisabled);
    CHECK(!uiActive && !cameraActive);
    ActivateViewGraphics(view);
    CHECK(uiActive && cameraActive && panelBound && layoutBound);
    CHECK(messages.size() == 2);
}
