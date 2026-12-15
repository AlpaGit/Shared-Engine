#include "presentation/view_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "world/map_state.h"
#include "world/world_state.h"
#include "test_check.h"

#include <array>
#include <cstring>
#include <string>

namespace shared_engine {
namespace {

struct Entry { int hash; void* key; void* value; };
struct Table {
    std::array<Entry, 72> entries{};
    int count{}, freeCount{};
    void Put(void* key, void* value) {
        CHECK(static_cast<size_t>(count) < entries.size());
        entries[count] = {count, key, value};
        ++count;
    }
};
struct List { std::array<void*, 2> data; };
struct Element {
    void** style;
    List* children;
    List* inlineValues;
    void* image;
};
Table cache, pending, handles;
int entriesField{}, countField{}, freeField{}, childrenField{}, itemsField{}, sizeField{}, inlineField{}, valuesField{};
int imageField{}, removeMethod{}, releaseMethod{}, documentType{}, imageType{}, addressables{}, dictionaryField{};
int sceneSprite{}, background{}, thumbnail{}, badge{}, unused{}, shared{}, loading{};
void* backgroundRef = &background;
void* thumbnailRef = &thumbnail;
List styles{{&badge, nullptr}};
Element child{&thumbnailRef, nullptr, &styles, &sceneSprite};
List children{{&child, nullptr}};
Element root{&backgroundRef, &children, nullptr, nullptr};
std::wstring aliasA = L"first", aliasB = L"second", loadingKey = L"pending", pendingCopy = loadingKey;
std::wstring disposable = L"unused";
bool rejectSecond = true;
std::vector<void*> freed;

void ReadField(void* instance, void* field, void* out) {
    if (field == &countField || field == &freeField) {
        auto& table = *static_cast<Table*>(instance);
        *static_cast<int*>(out) = field == &countField ? table.count : table.freeCount;
    } else if (field == &sizeField) {
        *static_cast<int*>(out) = 2;
    } else {
        void*& value = *static_cast<void**>(out);
        if (field == &entriesField) value = static_cast<Table*>(instance)->entries.data();
        else if (field == &dictionaryField) value = &handles;
        else if (field == &childrenField) value = static_cast<Element*>(instance)->children;
        else if (field == &inlineField) value = static_cast<Element*>(instance)->inlineValues;
        else if (field == &valuesField) value = instance;
        else if (field == &itemsField) value = static_cast<List*>(instance)->data.data();
        else { CHECK(field == &imageField); value = static_cast<Element*>(instance)->image; }
    }
}

void* Invoke(const void* method, void* instance, void** args, void** exception) {
    void* key = nullptr;
    std::memcpy(&key, args[0], sizeof(key));
    if (method == &releaseMethod) {
        CHECK(instance == &addressables);
        freed.push_back(key);
        return nullptr;
    }
    CHECK(instance == &cache && method == &removeMethod);
    CHECK(key == &aliasA || key == &aliasB || key == &disposable || key == &loadingKey);
    if (key == &aliasB && rejectSecond) {
        *exception = &removeMethod;
        return nullptr;
    }
    static std::uint8_t success = 1;
    for (auto& entry : cache.entries) {
        if (entry.hash >= 0 && entry.key == key) {
            entry.hash = -1;
            ++cache.freeCount;
            return &success;
        }
    }
    CHECK(false);
    return nullptr;
}

void InstallCache() {
    apiStatiquesGeneriquesPrete = apiMondePrete = pointeurApiPret = apiFabriqueEntitesPrete = apiCartePrete = true;
    apiStatiquesGeneriques.cacheSpritesPv = {
        &cache, &entriesField, &countField, &freeField, nullptr, sizeof(Entry), sizeof(void*),
        offsetof(Entry, hash), offsetof(Entry, key), offsetof(Entry, value), 0, true, &removeMethod};
    apiStatiquesGeneriques.dictsSpritesEnCoursPv.push_back(
        {&pending, &entriesField, &countField, sizeof(Entry), offsetof(Entry, hash), offsetof(Entry, key)});
    auto& style = apiStatiquesGeneriques.inspecteurSprites;
    style.champVeChildren = &childrenField;
    style.champListeChildrenItems = &itemsField;
    style.champListeChildrenSize = &sizeField;
    style.styleDirectPret = true;
    style.offsetVeVisualDataRef = offsetof(Element, style);
    style.inlineStylePret = true;
    style.champVeInlineStyle = &inlineField;
    style.champInlineValuesManaged = &valuesField;
    style.champListeSvmItems = &itemsField;
    style.champListeSvmSize = &sizeField;
    style.strideSvm = sizeof(void*);
    style.classeImageUi = &imageType;
    style.champImageUiSprite = &imageField;
    apiSession.classeDocument = &documentType;
    api.objectGetClass = [](void* obj) -> void* { return obj == &root ? &documentType : &imageType; };
    api.classGetParent = [](void*) -> void* { return nullptr; };
    apiMonde.racineDocument = [](void* doc, const void*) { return doc; };
    apiMonde.enteteTableau = [] { return 0u; };
    apiMonde.tailleTableau = [](void* arr) { return arr == styles.data.data() || arr == children.data.data() ? 2u : 72u; };
    apiMonde.longueurChaine = [](void* key) { return static_cast<int>(static_cast<std::wstring*>(key)->size()); };
    il2cppStringChars = [](void* key) { return static_cast<std::wstring*>(key)->c_str(); };
    api.fieldGetValue = ReadField;
    apiFabriqueEntites.deballe = [](void* obj) { return obj; };
    pointeurApi.litStatique = [](void* field, void* out) { *static_cast<void**>(out) = field; };
    pointeurApi.appelle = Invoke;
    apiCarte.champAddrInstance = &addressables;
    apiCarte.champAddrRes2Handle = &dictionaryField;
    apiCarte.champAddrRes2HandleEntries = &entriesField;
    apiCarte.champAddrRes2HandleCount = &countField;
    apiCarte.methodeAddrReleaseHandle = &releaseMethod;
    apiCarte.tailleEntreeRes2Handle = sizeof(Entry);
    apiCarte.tailleValueRes2Handle = sizeof(void*);
    apiCarte.offsetHashRes2Handle = offsetof(Entry, hash);
    apiCarte.offsetKeyRes2Handle = offsetof(Entry, key);
    apiCarte.offsetValueRes2Handle = offsetof(Entry, value);
}

} // namespace

void CheckSpriteCache() {
    InstallCache();
    std::array<std::wstring, 64> keys;
    for (size_t i = 0; i < keys.size(); ++i) {
        keys[i] = std::to_wstring(i);
        cache.Put(&keys[i], &background);
    }
    cache.entries[1].value = &thumbnail;
    cache.entries[2].value = &badge;
    cache.entries[3].value = &sceneSprite;
    cache.Put(&aliasA, &shared);
    cache.Put(&aliasB, &shared);
    cache.Put(&loadingKey, &loading);
    cache.Put(&disposable, &unused);
    pending.Put(&pendingCopy, nullptr);
    for (void* sprite : {&shared, &loading, &unused}) handles.Put(sprite, sprite);

    CHECK(PurgeCacheSpritesPvSiPlanifie(1, true) == 0);
    SessionSecondaire session{};
    session.documentA = session.documentB = &root;
    sessionsPubliees[1].store(&session);
    sessionsPubliees[2].store(&session);
    CHECK(PurgeCacheSpritesPvSiPlanifie(2, true) == 0);
    sessionsPubliees[2].store(nullptr);
    CHECK(PurgeCacheSpritesPvSiPlanifie(60'002) == 0);
    CHECK(PurgeCacheSpritesPvSiPlanifie(300'002) == 0);
    CHECK(PurgeCacheSpritesPvSiPlanifie(360'002) == 2);
    CHECK(freed.size() == 1 && freed.front() == &unused);
    CHECK(cache.freeCount == 2 && cache.entries[65].hash >= 0 && cache.entries[66].hash >= 0);

    // One failed removal still owns the shared sprite. A pending load has its own key object.
    rejectSecond = false;
    CHECK(PurgeCacheSpritesPvSiPlanifie(360'003, true) == 1);
    CHECK(freed.size() == 2 && freed.back() == &shared);
    pending.count = 0;
    CHECK(PurgeCacheSpritesPvSiPlanifie(360'004, true) == 1);
    CHECK(freed.size() == 3 && freed.back() == &loading);
    CHECK(PurgeCacheSpritesPvSiPlanifie(360'005, true) == 0);
    CHECK(cache.count - cache.freeCount == 64);
    sessionsPubliees[1].store(nullptr);
}

} // namespace shared_engine
