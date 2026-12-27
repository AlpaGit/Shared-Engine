#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Sessions/Dofus/ZaapBootstrap.h"

namespace {

using namespace single_window::adapters::sessions::dofus;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

struct FakeClass {
    const char* name = "";
};

struct FakeField {
    int id = 0;
};

struct FakeObj {
    FakeClass* klass = nullptr;
    std::int32_t port = 0;
    std::int32_t instance_id = 0;
    std::string game{};
    std::string release{};
    std::string hash{};
    void* worker = nullptr;
    bool opened = false;
    bool stopped = false;
};

struct FakeZaapEnv {
    FakeClass link_cls{"ZaapLink"};
    FakeClass params_cls{"ZaapClientParameters"};
    FakeField f_primary_link{1};
    FakeField f_worker{2};
    FakeField f_port{3};
    FakeField f_name{4};
    FakeField f_release{5};
    FakeField f_instance{6};
    FakeField f_hash{7};
    int params_ctor_tag = 10;
    int link_ctor_tag = 11;

    int primary_worker_token = 1;
    int secondary_worker_token = 2;
    int task_source_token = 3;
    FakeObj primary_link{&link_cls, 0, 0, {}, {}, {}, &primary_worker_token, true, false};

    std::vector<FakeObj*> allocs{};
    std::vector<std::string*> strings{};
    std::unordered_map<std::uintptr_t, void*> gc_handles{};
    std::uintptr_t next_handle = static_cast<std::uintptr_t>(0x000001E340000001ULL);
    bool fail_link_ctor = false;

    ~FakeZaapEnv() {
        for (auto* o : allocs) delete o;
        for (auto* s : strings) delete s;
    }
};

FakeZaapEnv* g_env = nullptr;

ZaapBootstrapBindings MakeBindings(FakeZaapEnv& env) {
    g_env = &env;
    ZaapBootstrapBindings b{};
    b.object_new = [](void* klass) -> void* {
        auto* o = new FakeObj{};
        o->klass = static_cast<FakeClass*>(klass);
        g_env->allocs.push_back(o);
        return o;
    };
    b.object_get_class = [](void* obj) -> void* {
        return obj ? static_cast<FakeObj*>(obj)->klass : nullptr;
    };
    b.runtime_invoke = [](const void* method, void* obj, void**, void** exc) -> void* {
        if (exc) *exc = nullptr;
        if (method == &g_env->link_ctor_tag) {
            if (g_env->fail_link_ctor) {
                static int boom = 1;
                if (exc) *exc = &boom;
                return nullptr;
            }
            static_cast<FakeObj*>(obj)->worker = &g_env->secondary_worker_token;
        }
        return nullptr;
    };
    b.string_new = [](const char* s) -> void* {
        auto* str = new std::string(s ? s : "");
        g_env->strings.push_back(str);
        return str;
    };
    b.field_get_value = [](void* obj, void* field, void* out_val) {
        auto* o = static_cast<FakeObj*>(obj);
        if (static_cast<FakeField*>(field)->id == 2) {
            std::memcpy(out_val, &o->worker, sizeof(void*));
        }
    };
    b.field_set_value = [](void* obj, void* field, void* val) {
        auto* o = static_cast<FakeObj*>(obj);
        const int id = static_cast<FakeField*>(field)->id;
        if (id == 3) std::memcpy(&o->port, val, sizeof(std::int32_t));
        if (id == 6) std::memcpy(&o->instance_id, val, sizeof(std::int32_t));
    };
    b.field_set_value_object = [](void* obj, void* field, void* val) {
        auto* o = static_cast<FakeObj*>(obj);
        auto* s = static_cast<std::string*>(val);
        const int id = static_cast<FakeField*>(field)->id;
        if (id == 4) o->game = *s;
        if (id == 5) o->release = *s;
        if (id == 7) o->hash = *s;
    };
    b.field_static_get_value = [](void* field, void* out_val) {
        if (static_cast<FakeField*>(field)->id == 1) {
            void* p = &g_env->primary_link;
            std::memcpy(out_val, &p, sizeof(void*));
        }
    };
    b.gchandle_new = [](void* obj, bool) -> std::uintptr_t {
        const std::uintptr_t h = g_env->next_handle++;
        g_env->gc_handles[h] = obj;
        return h;
    };
    b.gchandle_get_target = [](std::uintptr_t h) -> void* {
        const auto it = g_env->gc_handles.find(h);
        return it != g_env->gc_handles.end() ? it->second : nullptr;
    };
    b.gchandle_free = [](std::uintptr_t h) {
        g_env->gc_handles.erase(h);
    };
    b.link_class = &env.link_cls;
    b.params_class = &env.params_cls;
    b.primary_link_static_field = &env.f_primary_link;
    b.link_worker_field = &env.f_worker;
    b.params_port_field = &env.f_port;
    b.params_name_field = &env.f_name;
    b.params_release_field = &env.f_release;
    b.params_instance_id_field = &env.f_instance;
    b.params_hash_field = &env.f_hash;
    b.params_ctor = &env.params_ctor_tag;
    b.link_ctor = &env.link_ctor_tag;
    b.params_valid = [](void* p, const void*) -> bool {
        const auto* o = static_cast<const FakeObj*>(p);
        return o->port > 0 && o->instance_id > 0 && !o->game.empty() && !o->release.empty() && !o->hash.empty();
    };
    b.link_is_open = [](void* l, const void*) -> bool {
        return static_cast<const FakeObj*>(l)->opened;
    };
    b.link_start = [](ZaapUniTaskBuffer* out_task, void* l, const void*) -> void* {
        out_task->source = &g_env->task_source_token;
        out_task->token = 7;
        static_cast<FakeObj*>(l)->opened = true;
        return out_task;
    };
    b.link_stop = [](void* l, const void*) {
        auto* o = static_cast<FakeObj*>(l);
        o->stopped = true;
        o->opened = false;
    };
    return b;
}

void TestPayloadRoundTripAndValidation() {
    ZaapLaunchParams p{};
    p.port = 26117;
    p.game = "dofus";
    p.release = "dofus3";
    p.instance_id = 42;
    p.hash = "deadbeefcafebabe";
    REQUIRE(p.IsValid());

    const std::string wire = p.FormatPayload();
    const auto parsed = ZaapLaunchParams::ParsePayload(wire);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->port == 26117);
    REQUIRE(parsed->game == "dofus");
    REQUIRE(parsed->release == "dofus3");
    REQUIRE(parsed->instance_id == 42);
    REQUIRE(parsed->hash == "deadbeefcafebabe");

    REQUIRE(!ZaapLaunchParams::ParsePayload("0\ndofus\ndofus3\n1\nabc\n").has_value());
    REQUIRE(!ZaapLaunchParams::ParsePayload("70000\ndofus\ndofus3\n1\nabc\n").has_value());
    REQUIRE(!ZaapLaunchParams::ParsePayload("26117\ndofus\ndofus3\n1\n").has_value());
    REQUIRE(!ZaapLaunchParams::ParsePayload("26117\ndofus\ndofus3\n1\nabc\nextra\n").has_value());

    p.Scrub();
    REQUIRE(!p.IsValid());
    REQUIRE(p.hash.empty());
}

void TestOpenPollAndCleanClose() {
    FakeZaapEnv env{};
    ZaapBootstrapBackend backend(MakeBindings(env));
    REQUIRE(backend.IsResolved());

    ZaapLaunchParams p{};
    p.port = 26117;
    p.game = "dofus";
    p.release = "dofus3";
    p.instance_id = 9;
    p.hash = "0123456789abcdef";

    std::string detail;
    auto link = backend.OpenSecondaryLink(p, &detail);
    REQUIRE(link.has_value());
    REQUIRE(link->link_gchandle > 0xFFFFFFFFULL);
    REQUIRE(link->task_gchandle > 0xFFFFFFFFULL);
    REQUIRE(env.gc_handles.size() == 2u);

    REQUIRE(backend.PollLinkOpened(*link));
    REQUIRE(link->opened);
    REQUIRE(link->distinct_from_primary);

    REQUIRE(backend.CloseSecondaryLink(*link));
    REQUIRE(!link->IsAllocated());
    REQUIRE(env.gc_handles.empty());
    REQUIRE(backend.CloseSecondaryLink(*link));
}

void TestCtorExceptionFreesAllGcHandles() {
    FakeZaapEnv env{};
    env.fail_link_ctor = true;
    ZaapBootstrapBackend backend(MakeBindings(env));

    ZaapLaunchParams p{};
    p.port = 26117;
    p.game = "dofus";
    p.release = "dofus3";
    p.instance_id = 10;
    p.hash = "abcdef0123456789";

    std::string detail;
    const auto link = backend.OpenSecondaryLink(p, &detail);
    REQUIRE(!link.has_value());
    REQUIRE(detail == "zaap_link_ctor_exception");
    REQUIRE(env.gc_handles.empty());
}

}  // namespace

int main() {
    TestPayloadRoundTripAndValidation();
    TestOpenPollAndCleanClose();
    TestCtorExceptionFreesAllGcHandles();
    std::cout << "PASS: adapters_zaap_bootstrap\n";
    return 0;
}
