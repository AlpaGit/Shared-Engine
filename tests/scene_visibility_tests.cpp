#include "presentation/view_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "world/map_state.h"
#include "world/world_state.h"
#include "test_check.h"
#include <limits>
#include <string>

namespace {
using namespace shared_engine;
int camera, frustum, hovered, held, sibling, arrow;
int releases, exits, projections;
bool focused, hasPosition, expired;
Coordonnees3 projected{};

void ResetSelection() {
    frustumSurvoles[1] = &hovered;
    frustumPresses[1] = &held;
    frustumBoutonGauchePrecedent[1] = true;
    releases = exits = projections = 0;
}

void VerifyClear(int expectedProjections) {
    ActualiseFrustum(1);
    CHECK(releases == 2 && exits == (expired ? 0 : 1));
    CHECK(projections == expectedProjections);
    CHECK(!frustumSurvoles[1] && !frustumPresses[1] && !frustumBoutonGauchePrecedent[1]);
    CHECK(frustumSurvoles[2] == &sibling);
    ActualiseFrustum(1);
    CHECK(releases == 2 && exits == (expired ? 0 : 1));
}

struct Shape {
    float center;
    bool active = true;
    int references = 0;
    std::string events{};
};

void VerifyBorderClicks() {
    Shape disabled{0, false}, left{0}, right{1};
    int collider;
    expired = false;
    frustumBSurvolObserve = frustumBClicObserve = true;
    apiCarte.champsFrustumFormes = {nullptr, &disabled, &left, &right};
    apiCarte.champColliderFrustum = &collider;
    api.fieldGetValue = [](void* item, void* field, void* out) {
        if (item == &frustum) *static_cast<void**>(out) = field == &arrow ? nullptr : field;
        else {
            CHECK(field == apiCarte.champColliderFrustum);
            *static_cast<void**>(out) = item;
        }
    };
    vueApi.keepWeak = [](void* item, bool resurrect) {
        CHECK(!resurrect);
        ++static_cast<Shape*>(item)->references;
        return item;
    };
    vueApi.release = [](void* item) { CHECK(--static_cast<Shape*>(item)->references >= 0); };
    apiCarte.comportementActif = [](void* item, const void*) { return static_cast<Shape*>(item)->active; };
    apiCarte.objetActifHierarchie = [](void*, const void*) { return true; };
    apiMonde.objetComposant = [](void* item, const void*) { return item; };
    apiInstancesVues.transformObjet = [](void* item, const void*) { return item; };
    apiCarte.mondeVersLocal = [](void* item, Coordonnees3 point, const void*) {
        point.x -= static_cast<Shape*>(item)->center;
        return point;
    };
    apiCarte.frustumOnMouseEnter = [](void* item, const void*) { static_cast<Shape*>(item)->events += "enter "; };
    apiCarte.frustumOnMouseOver = [](void* item, const void*) { static_cast<Shape*>(item)->events += "over "; };
    apiCarte.frustumOnMouseExit = [](void* item, const void*) { static_cast<Shape*>(item)->events += "exit "; };
    apiCarte.frustumOnMouseDown = [](void* item, const void*) { static_cast<Shape*>(item)->events += "down "; };
    apiCarte.frustumOnMouseUpAsButton = [](void* item, const void*) { static_cast<Shape*>(item)->events += "click "; };
    auto move = [](float x, float y, bool down) {
        projected = {x, y, 0};
        mondes[1].boutons[0].enfonce = down;
        ActualiseFrustum(1);
    };

    move(-0.5f, 0.5f, true);
    move(0, 0, true);
    CHECK(left.references == 2);
    move(0, 0, false);
    CHECK(left.events == "enter over down over over click " && left.references == 1);
    left.events.clear();
    move(0, 0, true);
    move(1, 0, false);
    CHECK(left.events == "over down exit " && left.references == 0);
    CHECK(right.events == "enter over " && right.references == 1);
    move(1, -0.501f, false);
    CHECK(right.events == "enter over exit " && right.references == 0);
    CHECK(disabled.events.empty() && disabled.references == 0);
    CHECK(!frustumSurvoles[1] && !frustumPresses[1] && frustumSurvoles[2] == &sibling);

    // Dragging off a UI overlay onto a map border while holding left-click must not click the border.
    left.events.clear();
    mondes[1].pointeurSurInterface = true;
    move(0, 0, true);
    mondes[1].pointeurSurInterface = false;
    move(0, 0, true);
    move(0, 0, false);
    CHECK(left.events == "enter over over " && left.references == 1);
    move(0, -0.501f, false);
    CHECK(left.references == 0);
}
}

namespace shared_engine {
bool InstanceVivante(void* item, void*) { return item == &camera; }
bool FocusCarteSession(int slot) { CHECK(slot == 1); return focused; }
bool PositionCarteSession(int slot, Coordonnees3& position) {
    CHECK(slot == 1);
    position = {10, 20, 0};
    return hasPosition;
}
void AppliqueCoucheArbre(void*, int, unsigned*, unsigned*, bool) { CHECK(false); }
void Log(const char*) { CHECK(false); }
}

int main() {
    using namespace shared_engine;
    fbeSecondaires[1] = &frustum;
    frustumSurvoles[2] = &sibling;
    amorcages[1].cameraB = &camera;
    mondes[1].cree = mondes[1].affiche = true;
    apiCartePrete = apiInstancesVuesPrete = true;
    apiCarte.champFrustumFleche = &arrow;
    api.fieldGetValue = [](void* item, void* field, void* out) {
        CHECK(item == &frustum && field == &arrow);
        *static_cast<void**>(out) = nullptr;
    };
    vueApi.isAlive = [](void* item, const void*) { return item && !(expired && item == &hovered); };
    vueApi.target = [](void* ref) { return ref; };
    vueApi.release = [](void* ref) { CHECK(ref == &hovered || ref == &held); ++releases; };
    apiCarte.frustumOnMouseExit = [](void* item, const void*) { CHECK(item == &hovered); ++exits; };
    apiInstancesVues.planProche = [](void* item, const void*) { CHECK(item == &camera); return 0.125f; };
    apiCarte.ecranVersMonde = [](void* item, Coordonnees3 point, const void*) {
        CHECK(item == &camera && point.x == 10 && point.y == 20 && point.z == 0.125f);
        ++projections;
        return projected;
    };
    ResetSelection();
    ActualiseFrustum(0);
    ActualiseFrustum(MAX_SESSIONS);
    CHECK(!releases && !exits);
    VerifyClear(0);
    focused = true;
    ResetSelection();
    VerifyClear(0);
    hasPosition = true;
    mondes[1].pointeurSurInterface = true;
    ResetSelection();
    VerifyClear(0);
    mondes[1].pointeurSurInterface = false;
    projected.x = std::numeric_limits<float>::quiet_NaN();
    ResetSelection();
    VerifyClear(1);
    expired = true;
    projected = {0, std::numeric_limits<float>::infinity(), 0};
    ResetSelection();
    VerifyClear(1);
    VerifyBorderClicks();
}
