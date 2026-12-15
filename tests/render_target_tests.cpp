#include "presentation/render_target.h"
#include "presentation/view_state.h"
#include "world/map_state.h"
#include "world/world_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "sessions/layer_state.h"
#include "test_check.h"
#include <map>
#include <string>

namespace shared_engine {
bool InstanceVivante(void* object, void*) { return object != nullptr; }
void Log(const char*) {}
}

namespace {
using namespace shared_engine;

struct Camera {
    std::map<std::string, int> values;
    void* target = nullptr;
    int events = -1;
};

struct Panel {
    void* target = nullptr;
    bool clear = true;
    bool depth = false;
};

struct Texture {
    int width = 0;
    int height = 0;
    int depth = 0;
    bool available = false;
};

std::map<std::string, std::string> fields;

bool IsFlag(const std::string& name) {
    return name != "m_VolumeLayerMask" && name != "m_RequiresDepthTextureOption"
        && name != "m_RequiresOpaqueTextureOption" && name != "m_CameraType"
        && name != "m_RendererIndex" && name != "m_VolumeFrameworkUpdateModeOption"
        && name != "m_Antialiasing" && name != "m_AntialiasingQuality";
}

void InstallGraphicsApi() {
    vueApi.construitTexture = [](void* object, int width, int height, int depth, const void*) {
        auto& texture = *static_cast<Texture*>(object);
        texture.width = width;
        texture.height = height;
        texture.depth = depth;
    };
    vueApi.creeTexture = [](void* object, const void*) { return static_cast<Texture*>(object)->available; };
    vueApi.ciblePanneau = [](void* p, void* t, const void*) { static_cast<Panel*>(p)->target = t; };
    vueApi.regleEffacement = [](void* p, bool value, const void*) { static_cast<Panel*>(p)->clear = value; };
    vueApi.regleEffacementProfondeur = [](void* p, bool value, const void*) { static_cast<Panel*>(p)->depth = value; };
    vueApi.cibleCamera = [](void* camera, void* t, const void*) { static_cast<Camera*>(camera)->target = t; };
    vueApi.isAlive = [](void* item, const void*) { return item != nullptr; };
    apiCarte.copieCamera = [](void* dst, void* src, const void*) {
        static_cast<Camera*>(dst)->target = static_cast<Camera*>(src)->target;
    };
    apiCarte.masqueEvenements = [](void* dst, int mask, const void*) { static_cast<Camera*>(dst)->events = mask; };
    apiMonde.objetComposant = [](void* item, const void*) { return item; };
    apiAmorcage.litComposant = [](void* item, void*, const void*) { return item; };
    api.fieldGetValue = [](void* obj, void* field, void* out) {
        const auto& name = *static_cast<std::string*>(field);
        const int value = static_cast<Camera*>(obj)->values.at(name);
        if (IsFlag(name)) *static_cast<std::uint8_t*>(out) = static_cast<std::uint8_t>(value);
        else *static_cast<std::int32_t*>(out) = value;
    };
    apiAmorcage.ecritChamp = [](void* obj, void* field, void* value) {
        const auto& name = *static_cast<std::string*>(field);
        static_cast<Camera*>(obj)->values[name] = IsFlag(name)
            ? *static_cast<std::uint8_t*>(value) : *static_cast<std::int32_t*>(value);
    };
    apiCarte.typeUrpCameraData = &fields;
    apiCartePrete = apiMondePrete = apiAmorcagePrete = true;
}

struct Pose { int position, rotation; };
int getPosition, setPosition, getRotation, setRotation;
bool failPosition;

void VerifyPose() {
    apiCarte.litPositionTransform = &getPosition;
    apiCarte.ecritPositionTransform = &setPosition;
    apiCarte.litRotationTransform = &getRotation;
    apiCarte.ecritRotationTransform = &setRotation;
    apiInstancesVues.transformObjet = [](void* item, const void*) { return item; };
    apiFabriqueEntites.deballe = [](void* value) { return value; };
    pointeurApi.appelle = [](const void* op, void* item, void** args, void** error) -> void* {
        auto& pose = *static_cast<Pose*>(item);
        CHECK(!*error);
        if (op == &getPosition) {
            if (failPosition) *error = &getPosition;
            return &pose.position;
        }
        if (op == &getRotation) return &pose.rotation;
        CHECK(op == &setPosition || op == &setRotation);
        (op == &setPosition ? pose.position : pose.rotation) = *static_cast<int*>(args[0]);
        return nullptr;
    };
    Pose source{3, 5}, target{1, 2};
    apiInstancesVuesPrete = false;
    CopyCameraPose(&source, &target);
    CHECK(target.position == 1 && target.rotation == 2);
    apiInstancesVuesPrete = true;
    CopyCameraPose(nullptr, &target);
    CHECK(target.position == 1 && target.rotation == 2);
    failPosition = true;
    CopyCameraPose(&source, &target);
    CHECK(target.position == 1 && target.rotation == 5);
    failPosition = false;
    source.rotation = 7;
    CopyCameraPose(&source, &target);
    CHECK(target.position == 3 && target.rotation == 7);
    apiFabriqueEntites.deballe = [](void*) -> void* { return nullptr; };
    target = {10, 11};
    CopyCameraPose(&target, &source);
    CHECK(source.position == 3 && source.rotation == 7);
}

void VerifyFieldInventory() {
    CHECK(!UrpCameraFields{}.Complete());
    apiCarte.urp = UrpCameraFields::Read([](const char* name) {
        return &fields.emplace(name, name).first->second;
    });
    CHECK(fields.size() == 18 && apiCarte.urp.Complete());
    for (const auto& entry : fields) {
        const auto partial = UrpCameraFields::Read([&](const char* name) {
            return entry.first == name ? nullptr : &fields.at(name);
        });
        CHECK(!partial.Complete());
    }
}
} // namespace

int main() {
    using namespace shared_engine;
    VerifyFieldInventory();
    InstallGraphicsApi();
    VerifyPose();
    Texture texture;
    CHECK(!CreateRenderTarget(nullptr, {10, 10}));
    CHECK(!CreateRenderTarget(&texture, {0, 10}));
    CHECK(!CreateRenderTarget(&texture, {UINT32_MAX, 10}));
    CHECK(!CreateRenderTarget(&texture, {10, UINT32_MAX}));
    CHECK(texture.width == 0 && texture.height == 0);
    CHECK(!CreateRenderTarget(&texture, {100, 50}));
    texture.available = true;
    CHECK(CreateRenderTarget(&texture, FitViewRenderExtent(7680, 4320)));
    CHECK(texture.width == 3840 && texture.height == 2160 && texture.depth == 24);
    Panel panel;
    ConfigureViewPanel(&panel, &texture);
    CHECK(panel.target == &texture && !panel.clear && panel.depth);
    Camera source, destination;
    source.target = &panel;
    for (int slot = 1; slot < MAX_SESSIONS; ++slot) {
        // Distinct values catch field swaps. Reset the destination so a missed
        // write cannot pass by reusing the result of the previous view.
        int ordinal = 0;
        for (const auto& field : fields) {
            ++ordinal;
            source.values[field.first] = IsFlag(field.first)
                ? (ordinal >> ((slot - 1) % 5)) & 1 : 513 + slot * 32 + ordinal;
        }
        source.values["m_VolumeLayerMask"] = MASQUE_TOUTES_SECONDAIRES | 1;
        source.values["m_RequiresColorTexture"] = 0;
        destination = {};
        auto expected = source.values;
        ConfigureViewCamera(slot, &source, &destination, &texture);
        CHECK(destination.target == &texture && destination.events == 0);
        expected["m_VolumeLayerMask"] = 1;
        CHECK(source.target == &panel && source.values == expected);
        expected["m_VolumeLayerMask"] = MasqueCoucheSession(slot);
        expected["m_RequiresOpaqueTextureOption"] = 1;
        expected["m_RequiresColorTexture"] = 1;
        CHECK(destination.values == expected);
    }
}
