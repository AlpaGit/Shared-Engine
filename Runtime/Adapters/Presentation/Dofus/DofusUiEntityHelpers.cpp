#include "Runtime/Adapters/Presentation/Dofus/DofusUiBindings.h"

#include <algorithm>
#include <cstring>

namespace single_window::adapters::presentation::dofus {

namespace {

void* GetManagedTypeObject(const DofusUiBindings& b, void* cls) noexcept {
    if (!cls || !b.class_get_type || !b.type_get_object) return nullptr;
    const void* t = b.class_get_type(cls);
    return t ? b.type_get_object(t) : nullptr;
}

std::string ReadUnityObjectName(const DofusUiBindings& b, void* obj) {
    if (!obj || !b.obj_get_name) return {};
    void* exc = nullptr;
    void* str = b.runtime_invoke(b.obj_get_name, obj, nullptr, &exc);
    return (str && exc == nullptr) ? ReadIl2CppStringAscii(b, str) : std::string{};
}

void EnsureBreedSymbolLoaderResolved(DofusUiBindings& b) noexcept {
    if (b.breed_loader_scanned) return;
    b.breed_loader_scanned = true;
    if (!b.addr_entry_cls || !b.addr_entry_type_cls || !b.addr_entry_ctor_int ||
        !b.image_get_class_count || !b.image_get_class || !b.image_get_name) {
        return;
    }
    void* domain = b.domain_get();
    if (!domain) return;
    std::size_t asm_count = 0;
    const void** asms = b.domain_get_assemblies(domain, &asm_count);
    if (!asms) return;

    constexpr int kFieldAttrStatic = 0x0010;
    for (std::size_t ai = 0;
         ai < asm_count && (!b.breed_symbol_entry_field || !b.breed_icon_entry_field || !b.ve_load_addr_sprite);
         ++ai) {
        const void* img = b.assembly_get_image(asms[ai]);
        if (!img) continue;
        const char* iname = b.image_get_name(img);
        if (!iname) continue;
        if (std::strncmp(iname, "System", 6) == 0 || std::strncmp(iname, "Unity", 5) == 0 ||
            std::strncmp(iname, "mscorlib", 8) == 0 || std::strncmp(iname, "Mono", 4) == 0) {
            continue;
        }
        const std::size_t ccnt = b.image_get_class_count(img);
        for (std::size_t ci = 0;
             ci < ccnt && (!b.breed_symbol_entry_field || !b.breed_icon_entry_field || !b.ve_load_addr_sprite);
             ++ci) {
            void* cls = b.image_get_class(img, ci);
            if (!cls) continue;

            if (!b.breed_symbol_entry_field || !b.breed_icon_entry_field) {
                void* fiter = nullptr;
                while (const void* f = b.class_get_fields(cls, &fiter)) {
                    if ((b.field_get_flags(f) & kFieldAttrStatic) == 0) continue;
                    const void* ft = b.field_get_type(f);
                    if (!ft || b.class_from_type(ft) != b.addr_entry_type_cls) continue;
                    if (b.runtime_class_init) b.runtime_class_init(cls);
                    alignas(8) std::uint8_t buf[64]{};
                    b.field_static_get_value(f, buf);
                    void* prefix_str = nullptr;
                    std::memcpy(&prefix_str, buf, sizeof(void*));
                    if (prefix_str) {
                        const std::string pfx = ReadIl2CppStringAscii(b, prefix_str);
                        if (!b.breed_symbol_entry_field &&
                            pfx.find("classes/symbols/transparent/") != std::string::npos) {
                            b.breed_symbol_entry_field = f;
                            b.breed_symbol_entry_owner_cls = cls;
                        } else if (!b.breed_icon_entry_field &&
                                   pfx.find("classes/symbols/large/") != std::string::npos) {
                            b.breed_icon_entry_field = f;
                            b.breed_icon_entry_owner_cls = cls;
                        }
                        if (b.breed_symbol_entry_field && b.breed_icon_entry_field) break;
                    }
                }
            }

            if (!b.ve_load_addr_sprite) {
                void* miter = nullptr;
                while (const void* m = b.class_get_methods(cls, &miter)) {
                    if (b.method_get_param_count(m) != 7u) continue;
                    void* p0 = b.class_from_type(b.method_get_param(m, 0));
                    void* p1 = b.class_from_type(b.method_get_param(m, 1));
                    void* p5 = b.class_from_type(b.method_get_param(m, 5));
                    void* p6 = b.class_from_type(b.method_get_param(m, 6));
                    const char* n5 = p5 ? b.class_get_name(p5) : "";
                    const char* n6 = p6 ? b.class_get_name(p6) : "";
                    if (p0 == b.ve_cls && p1 == b.addr_entry_cls &&
                        n5 && std::strcmp(n5, "Boolean") == 0 &&
                        n6 && std::strcmp(n6, "Boolean") == 0) {
                        b.ve_load_addr_sprite = m;
                        break;
                    }
                }
            }
        }
    }
}

bool LoadAddressableBreedAsset(
    DofusUiBindings& b, void* target_ve,
    const void* entry_field, void* owner_cls,
    std::int32_t breed_id) noexcept {
    if (!target_ve || !entry_field || breed_id <= 0 || breed_id > 30 ||
        !b.ve_load_addr_sprite || !b.addr_entry_cls || !b.addr_entry_ctor_int) {
        return false;
    }
    if (b.runtime_class_init && owner_cls) {
        b.runtime_class_init(owner_cls);
    }
    alignas(8) std::uint8_t entry_type_buf[64]{};
    b.field_static_get_value(entry_field, entry_type_buf);

    void* boxed_entry = b.object_new(b.addr_entry_cls);
    if (!boxed_entry) return false;
    void* raw_entry = b.object_unbox(boxed_entry);
    if (!raw_entry) return false;

    void* ctor_args[2] = {entry_type_buf, &breed_id};
    void* exc = nullptr;
    b.runtime_invoke(b.addr_entry_ctor_int, raw_entry, ctor_args, &exc);
    if (exc != nullptr) return false;

    alignas(8) std::uint8_t zero_buf[64]{};
    void* p2 = nullptr;
    void* p3 = nullptr;
    void* p4 = nullptr;
    if (void* c2 = b.class_from_type(b.method_get_param(b.ve_load_addr_sprite, 2)); c2 && b.class_is_valuetype(c2)) p2 = zero_buf;
    if (void* c3 = b.class_from_type(b.method_get_param(b.ve_load_addr_sprite, 3)); c3 && b.class_is_valuetype(c3)) p3 = zero_buf;
    if (void* c4 = b.class_from_type(b.method_get_param(b.ve_load_addr_sprite, 4)); c4 && b.class_is_valuetype(c4)) p4 = zero_buf;
    std::uint8_t btrue = 1u;
    void* call_args[7] = {target_ve, raw_entry, p2, p3, p4, &btrue, &btrue};
    exc = nullptr;
    b.runtime_invoke(b.ve_load_addr_sprite, nullptr, call_args, &exc);
    return exc == nullptr;
}

}  // namespace

void* InvokeVirtualMethod(
    const DofusUiBindings& b, void* inst, const void* iface_method, void** params, void** exc) noexcept {
    if (!inst || !iface_method) return nullptr;
    const void* m = b.object_get_virtual_method ? b.object_get_virtual_method(inst, iface_method) : iface_method;
    if (!m) m = iface_method;
    return b.runtime_invoke(m, inst, params, exc);
}

std::vector<void*> CollectRegistryServices(const DofusUiBindings& b, void* registry) {
    std::vector<void*> out;
    if (!registry || !b.object_cls || !b.idict_cls || !b.icoll_cls ||
        !b.idict_get_values || !b.icoll_get_count || !b.icoll_copy_to ||
        !b.array_new || !b.array_length) {
        return out;
    }

    auto collect_from_dict = [&](void* dict) {
        if (!dict) return;
        void* dcls = b.object_get_class(dict);
        if (!dcls || !b.is_assignable(b.idict_cls, dcls)) return;
        void* exc = nullptr;
        void* vals = InvokeVirtualMethod(b, dict, b.idict_get_values, nullptr, &exc);
        if (!vals || exc != nullptr) return;
        void* vcls = b.object_get_class(vals);
        if (!vcls || !b.is_assignable(b.icoll_cls, vcls)) return;

        void* boxed_cnt = InvokeVirtualMethod(b, vals, b.icoll_get_count, nullptr, &exc);
        if (!boxed_cnt || exc != nullptr) return;
        std::int32_t cnt = 0;
        if (void* raw = b.object_unbox(boxed_cnt)) std::memcpy(&cnt, raw, sizeof(cnt));
        if (cnt <= 0 || cnt > 4096) return;

        void* arr = b.array_new(b.object_cls, static_cast<std::uintptr_t>(cnt));
        if (!arr) return;
        std::int32_t start_idx = 0;
        void* cargs[2] = {arr, &start_idx};
        InvokeVirtualMethod(b, vals, b.icoll_copy_to, cargs, &exc);
        if (exc != nullptr) return;

        const std::uint32_t len = b.array_length(arr);
        constexpr std::size_t kArrayHeaderBytes = 32u;
        const auto* base = reinterpret_cast<const std::uint8_t*>(arr) + kArrayHeaderBytes;
        const std::uint32_t limit = std::min<std::uint32_t>(len, static_cast<std::uint32_t>(cnt));
        out.reserve(out.size() + limit);
        for (std::uint32_t i = 0; i < limit; ++i) {
            void* item = nullptr;
            std::memcpy(&item, base + static_cast<std::size_t>(i) * sizeof(void*), sizeof(void*));
            if (item) out.push_back(item);
        }
    };

    void* rcls = b.object_get_class(registry);
    if (rcls && b.is_assignable(b.idict_cls, rcls)) {
        collect_from_dict(registry);
    } else if (rcls) {
        constexpr int kFieldAttrStatic = 0x0010;
        for (void* c = rcls; c != nullptr; c = b.class_get_parent(c)) {
            void* iter = nullptr;
            while (const void* f = b.class_get_fields(c, &iter)) {
                if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
                void* fcls = b.class_from_type(b.field_get_type(f));
                if (!fcls || b.class_is_valuetype(fcls)) continue;
                void* val = nullptr;
                b.field_get_value(registry, f, &val);
                if (!val) continue;
                void* vcls = b.object_get_class(val);
                if (vcls && b.is_assignable(b.idict_cls, vcls)) {
                    collect_from_dict(val);
                }
            }
        }
    }
    return out;
}

void* ResolveObjectByTypeBfs(
    const DofusUiBindings& b, void* target_cls, void* const* roots, std::size_t count, int max_hops) noexcept {
    if (!target_cls) return nullptr;
    constexpr int kFieldAttrStatic = 0x0010;
    std::vector<void*> frontier;
    std::vector<void*> visited;
    frontier.reserve(256u);
    visited.reserve(2048u);

    auto push_unique = [&](void* obj) {
        if (!obj || visited.size() >= 2048u) return;
        for (void* v : visited) if (v == obj) return;
        visited.push_back(obj);
        frontier.push_back(obj);
    };

    for (std::size_t i = 0; i < count; ++i) {
        void* cand = roots[i];
        if (!cand) continue;
        void* ccls = b.object_get_class(cand);
        if (ccls && b.is_assignable(target_cls, ccls)) return cand;
        push_unique(cand);
    }

    for (int depth = 0; depth < max_hops && !frontier.empty(); ++depth) {
        std::vector<void*> next_frontier;
        next_frontier.reserve(128u);
        for (void* obj : frontier) {
            for (void* c = b.object_get_class(obj); c != nullptr; c = b.class_get_parent(c)) {
                void* iter = nullptr;
                while (const void* field = b.class_get_fields(c, &iter)) {
                    if ((b.field_get_flags(field) & kFieldAttrStatic) != 0) continue;
                    const void* ftype = b.field_get_type(field);
                    if (!ftype) continue;
                    void* fcls = b.class_from_type(ftype);
                    if (!fcls || b.class_is_valuetype(fcls)) continue;
                    void* val = nullptr;
                    b.field_get_value(obj, field, &val);
                    if (!val) continue;
                    void* vcls = b.object_get_class(val);
                    if (!vcls) continue;
                    if (b.is_assignable(target_cls, vcls)) return val;
                    const char* ns = b.class_get_namespace ? b.class_get_namespace(vcls) : "";
                    if (ns && (std::strncmp(ns, "System", 6) == 0 ||
                               std::strncmp(ns, "UnityEngine", 11) == 0)) {
                        continue;
                    }
                    if (depth + 1 < max_hops && visited.size() < 2048u) {
                        bool seen = false;
                        for (void* v : visited) if (v == val) { seen = true; break; }
                        if (!seen) {
                            visited.push_back(val);
                            next_frontier.push_back(val);
                        }
                    }
                }
            }
        }
        frontier = std::move(next_frontier);
    }
    return nullptr;
}

bool AttachNativeTooltip(
    const DofusUiBindings& b, void* registry, void* target_ve, const std::string& text) noexcept {
    if (!target_ve || text.empty()) return false;
    if (b.tooltip_manip_cls && b.tooltip_manip_ctor && b.tooltip_svc_cls && b.ve_add_manipulator && registry) {
        const auto svcs = CollectRegistryServices(b, registry);
        if (void* tip_svc = ResolveObjectByTypeBfs(b, b.tooltip_svc_cls, svcs.data(), svcs.size(), 1)) {
            if (void* manip = b.object_new(b.tooltip_manip_cls)) {
                if (void* ts = b.string_new(text.c_str())) {
                    std::int32_t behavior = 1;
                    void* cargs[3] = {tip_svc, ts, &behavior};
                    void* exc = nullptr;
                    b.runtime_invoke(b.tooltip_manip_ctor, manip, cargs, &exc);
                    if (exc == nullptr) {
                        void* aargs[2] = {target_ve, manip};
                        b.runtime_invoke(b.ve_add_manipulator, nullptr, aargs, &exc);
                        if (exc == nullptr) return true;
                    }
                }
            }
        }
    }
    if (b.ve_set_tooltip) {
        if (void* ts = b.string_new(text.c_str())) {
            void* p[1] = {ts};
            void* exc = nullptr;
            b.runtime_invoke(b.ve_set_tooltip, target_ve, p, &exc);
        }
    }
    return false;
}

void* FindLoadedTexture2DByName(
    const DofusUiBindings& b, const char* target_name, const char* full_asset_path) noexcept {
    if (!target_name || !b.tex2d_cls) return nullptr;
    void* tex_type_obj = GetManagedTypeObject(b, b.tex2d_cls);
    if (!tex_type_obj) return nullptr;

    if (b.resources_find_all && b.array_length) {
        void* p[1] = {tex_type_obj};
        void* exc = nullptr;
        void* arr = b.runtime_invoke(b.resources_find_all, nullptr, p, &exc);
        if (arr && exc == nullptr) {
            const std::uint32_t len = b.array_length(arr);
            constexpr std::size_t kArrayHeaderBytes = 32u;
            const auto* base = reinterpret_cast<const std::uint8_t*>(arr) + kArrayHeaderBytes;
            for (std::uint32_t i = 0; i < len && i < 16384u; ++i) {
                void* obj = nullptr;
                std::memcpy(&obj, base + static_cast<std::size_t>(i) * sizeof(void*), sizeof(void*));
                if (obj && ReadUnityObjectName(b, obj) == target_name) {
                    return obj;
                }
            }
        }
    }

    if (b.ab_get_all_loaded && b.ab_load_asset_2) {
        void* exc = nullptr;
        void* enumerable = b.runtime_invoke(b.ab_get_all_loaded, nullptr, nullptr, &exc);
        if (enumerable && exc == nullptr) {
            void* ecls = b.object_get_class(enumerable);
            const void* m_get_enum = FindMethodInHierarchy(b, ecls, "GetEnumerator", 0);
            void* enumerator = m_get_enum ? b.runtime_invoke(m_get_enum, enumerable, nullptr, &exc) : nullptr;
            if (enumerator && exc == nullptr) {
                void* itcls = b.object_get_class(enumerator);
                const void* m_next = FindMethodInHierarchy(b, itcls, "MoveNext", 0);
                const void* m_cur = FindMethodInHierarchy(b, itcls, "get_Current", 0);
                void* full_str = full_asset_path ? b.string_new(full_asset_path) : nullptr;
                void* name_str = b.string_new(target_name);
                if (m_next && m_cur && (full_str || name_str)) {
                    for (int guard = 0; guard < 128; ++guard) {
                        void* has = b.runtime_invoke(m_next, enumerator, nullptr, &exc);
                        if (!has || exc != nullptr) break;
                        const auto* raw = static_cast<const std::uint8_t*>(b.object_unbox(has));
                        if (!raw || *raw == 0u) break;
                        void* ab = b.runtime_invoke(m_cur, enumerator, nullptr, &exc);
                        if (!ab || exc != nullptr) continue;
                        if (full_str) {
                            void* args[2] = {full_str, tex_type_obj};
                            void* loaded = b.runtime_invoke(b.ab_load_asset_2, ab, args, &exc);
                            if (loaded && exc == nullptr && IsUnityObjectAlive(b, loaded)) return loaded;
                        }
                        if (name_str) {
                            void* args[2] = {name_str, tex_type_obj};
                            void* loaded = b.runtime_invoke(b.ab_load_asset_2, ab, args, &exc);
                            if (loaded && exc == nullptr && IsUnityObjectAlive(b, loaded)) return loaded;
                        }
                    }
                }
            }
        }
    }
    return nullptr;
}

bool SetElementBackgroundTexture(
    const DofusUiBindings& b, void* ve, void* tex2d, std::int32_t scale_mode) noexcept {
    if (!ve || !tex2d || !b.style_bg_cls || !b.style_bg_ctor_tex || !b.st_bg_image) return false;
    void* st = GetStyle(b, ve);
    if (!st) return false;
    void* boxed_bg = b.object_new(b.style_bg_cls);
    if (!boxed_bg) return false;
    void* raw_bg = b.object_unbox(boxed_bg);
    if (!raw_bg) return false;
    void* ctor_args[1] = {tex2d};
    void* exc = nullptr;
    b.runtime_invoke(b.style_bg_ctor_tex, raw_bg, ctor_args, &exc);
    if (exc != nullptr) return false;
    void* set_args[1] = {raw_bg};
    b.runtime_invoke(b.st_bg_image, st, set_args, &exc);
    if (exc != nullptr) return false;
    if (b.st_bg_scale_mode) SetSt(b, st, b.st_bg_scale_mode, Enm(scale_mode));
    return true;
}

void* CreateRightFacingIdleOpts(const DofusUiBindings& b, void* look) noexcept {
    if (!b.anim_opts_factory) return nullptr;
    std::int32_t bones_id = 1;
    if (look && b.entity_look_bones_field) {
        void* fcls = b.class_from_type(b.field_get_type(b.entity_look_bones_field));
        const char* tn = fcls ? b.class_get_name(fcls) : "";
        if (tn && std::strcmp(tn, "Int32") == 0) {
            std::int32_t v = 0;
            b.field_get_value(look, b.entity_look_bones_field, &v);
            if (v > 0) bones_id = v;
        } else if (tn && (std::strcmp(tn, "UInt16") == 0 || std::strcmp(tn, "Int16") == 0)) {
            std::uint16_t v = 0;
            b.field_get_value(look, b.entity_look_bones_field, &v);
            if (v > 0) bones_id = static_cast<std::int32_t>(v);
        }
    }
    std::int32_t direction = 1;
    std::uint8_t loop = 1u;
    std::uint8_t p4 = 0u;
    void* args[4] = {&bones_id, &direction, &loop, &p4};
    void* exc = nullptr;
    void* opts = b.runtime_invoke(b.anim_opts_factory, nullptr, args, &exc);
    return (opts && exc == nullptr) ? opts : nullptr;
}

bool LoadBreedSymbolOnElement(DofusUiBindings& b, void* target_ve, std::int32_t breed_id) noexcept {
    EnsureBreedSymbolLoaderResolved(b);
    return LoadAddressableBreedAsset(b, target_ve, b.breed_symbol_entry_field, b.breed_symbol_entry_owner_cls, breed_id);
}

bool LoadBreedIconOnElement(DofusUiBindings& b, void* target_ve, std::int32_t breed_id) noexcept {
    EnsureBreedSymbolLoaderResolved(b);
    const void* field = b.breed_icon_entry_field ? b.breed_icon_entry_field : b.breed_symbol_entry_field;
    void* owner = b.breed_icon_entry_field ? b.breed_icon_entry_owner_cls : b.breed_symbol_entry_owner_cls;
    return LoadAddressableBreedAsset(b, target_ve, field, owner, breed_id);
}

void ExtractInGameBreedAndName(
    const DofusUiBindings& b, const std::vector<void*>& svcs,
    std::int32_t& out_breed_id, std::string& out_name) noexcept {
    if (svcs.empty()) return;
    constexpr int kFieldAttrStatic = 0x0010;
    std::vector<void*> frontier;
    std::vector<void*> visited;
    frontier.reserve(256u);
    visited.reserve(2048u);
    for (void* s : svcs) {
        if (!s || visited.size() >= 2048u) continue;
        visited.push_back(s);
        frontier.push_back(s);
    }

    auto read_int_field = [&](void* obj, const void* f) -> std::int32_t {
        void* fc = b.class_from_type(b.field_get_type(f));
        const char* tn = fc ? b.class_get_name(fc) : "";
        if (!tn) return -1;
        if (std::strcmp(tn, "Int32") == 0) {
            std::int32_t v = 0; b.field_get_value(obj, f, &v); return v;
        }
        if (std::strcmp(tn, "SByte") == 0 || std::strcmp(tn, "Byte") == 0) {
            std::uint8_t v = 0; b.field_get_value(obj, f, &v); return static_cast<std::int32_t>(v);
        }
        if (std::strcmp(tn, "Int16") == 0 || std::strcmp(tn, "UInt16") == 0) {
            std::int16_t v = 0; b.field_get_value(obj, f, &v); return static_cast<std::int32_t>(v);
        }
        return -1;
    };

    for (int depth = 0; depth < 3 && (out_breed_id <= 0 || out_name.empty()) && !frontier.empty(); ++depth) {
        std::vector<void*> next;
        for (void* obj : frontier) {
            void* ocls = b.object_get_class(obj);
            if (!ocls) continue;
            std::int32_t cand_breed = -1;
            std::string cand_name;
            for (void* c = ocls; c != nullptr; c = b.class_get_parent(c)) {
                void* iter = nullptr;
                while (const void* f = b.class_get_fields(c, &iter)) {
                    if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
                    const char* fn = b.field_get_name(f);
                    void* fcls = b.class_from_type(b.field_get_type(f));
                    if (!fcls) continue;
                    if (fn && (std::strcmp(fn, "breedId") == 0 || std::strcmp(fn, "_breedId") == 0 ||
                               std::strcmp(fn, "m_breedId") == 0 || std::strcmp(fn, "<breedId>k__BackingField") == 0 ||
                               std::strcmp(fn, "breed") == 0 || std::strcmp(fn, "<BreedId>k__BackingField") == 0)) {
                        const std::int32_t v = read_int_field(obj, f);
                        if (v >= 1 && v <= 24) cand_breed = v;
                    } else if (fn && (std::strcmp(fn, "name") == 0 || std::strcmp(fn, "_name") == 0 ||
                                      std::strcmp(fn, "m_name") == 0 || std::strcmp(fn, "<name>k__BackingField") == 0 ||
                                      std::strcmp(fn, "<Name>k__BackingField") == 0)) {
                        const char* tn = b.class_get_name(fcls);
                        if (tn && std::strcmp(tn, "String") == 0) {
                            void* s_obj = nullptr;
                            b.field_get_value(obj, f, &s_obj);
                            if (s_obj) {
                                const std::string sv = ReadIl2CppStringUtf8(b, s_obj);
                                if (sv.size() >= 2u && sv.size() <= 32u) cand_name = sv;
                            }
                        }
                    } else if (!b.class_is_valuetype(fcls) && depth + 1 < 3 && visited.size() < 2048u) {
                        void* val = nullptr;
                        b.field_get_value(obj, f, &val);
                        if (!val) continue;
                        void* vcls = b.object_get_class(val);
                        if (!vcls) continue;
                        const char* ns = b.class_get_namespace ? b.class_get_namespace(vcls) : "";
                        if (ns && (std::strncmp(ns, "System", 6) == 0 || std::strncmp(ns, "UnityEngine", 11) == 0)) continue;
                        bool seen = false;
                        for (void* v : visited) if (v == val) { seen = true; break; }
                        if (!seen) { visited.push_back(val); next.push_back(val); }
                    }
                }
            }
            if (cand_breed >= 1 && cand_breed <= 24) {
                if (out_breed_id <= 0) out_breed_id = cand_breed;
                if (out_name.empty() && !cand_name.empty()) out_name = cand_name;
            }
        }
        frontier = std::move(next);
    }
}

std::int32_t TryResolveBreedFromEntityLook(const DofusUiBindings& b, void* look) noexcept {
    if (!look || !b.breed_from_skin) return 0;
    constexpr int kFieldAttrStatic = 0x0010;

    auto try_skin_id = [&](std::int32_t skin_id) -> std::int32_t {
        if (skin_id <= 0 || skin_id > 50000) return 0;
        void* args[1] = {&skin_id};
        void* exc = nullptr;
        void* bd = b.runtime_invoke(b.breed_from_skin, nullptr, args, &exc);
        if (!bd || exc != nullptr) return 0;
        for (void* c = b.object_get_class(bd); c != nullptr; c = b.class_get_parent(c)) {
            void* iter = nullptr;
            while (const void* f = b.class_get_fields(c, &iter)) {
                if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
                const char* fn = b.field_get_name(f);
                void* fcls = b.class_from_type(b.field_get_type(f));
                const char* tn = fcls ? b.class_get_name(fcls) : "";
                if (tn && std::strcmp(tn, "Int32") == 0 && fn &&
                    (std::strcmp(fn, "id") == 0 || std::strcmp(fn, "m_id") == 0 || std::strcmp(fn, "_id") == 0 ||
                     std::strcmp(fn, "<id>k__BackingField") == 0 || std::strcmp(fn, "<Id>k__BackingField") == 0)) {
                    std::int32_t id = 0;
                    b.field_get_value(bd, f, &id);
                    if (id >= 1 && id <= 24) return id;
                }
            }
        }
        return 0;
    };

    for (void* c = b.object_get_class(look); c != nullptr; c = b.class_get_parent(c)) {
        void* iter = nullptr;
        while (const void* f = b.class_get_fields(c, &iter)) {
            if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
            void* fcls = b.class_from_type(b.field_get_type(f));
            if (!fcls || b.class_is_valuetype(fcls)) continue;
            void* val = nullptr;
            b.field_get_value(look, f, &val);
            if (!val) continue;
            void* vcls = b.object_get_class(val);
            if (!vcls) continue;
            const char* vn = b.class_get_name(vcls);
            if (vn && (std::strcmp(vn, "Int32[]") == 0 || std::strcmp(vn, "UInt16[]") == 0 ||
                       std::strcmp(vn, "Int16[]") == 0)) {
                if (b.array_length) {
                    const std::uint32_t len = std::min<std::uint32_t>(b.array_length(val), 8u);
                    constexpr std::size_t kArrayHeaderBytes = 32u;
                    const auto* base = reinterpret_cast<const std::uint8_t*>(val) + kArrayHeaderBytes;
                    for (std::uint32_t i = 0; i < len; ++i) {
                        std::int32_t s = 0;
                        if (std::strcmp(vn, "Int32[]") == 0) {
                            std::memcpy(&s, base + i * 4u, 4u);
                        } else {
                            std::uint16_t s16 = 0;
                            std::memcpy(&s16, base + i * 2u, 2u);
                            s = static_cast<std::int32_t>(s16);
                        }
                        if (const std::int32_t bid = try_skin_id(s); bid > 0) return bid;
                    }
                }
            }
            const void* m_cnt = FindMethodInHierarchy(b, vcls, "get_Count", 0);
            const void* m_item = FindMethodInHierarchy(b, vcls, "get_Item", 1);
            if (m_cnt && m_item) {
                void* exc = nullptr;
                void* bc = b.runtime_invoke(m_cnt, val, nullptr, &exc);
                std::int32_t cnt = 0;
                if (bc && exc == nullptr) {
                    if (void* raw = b.object_unbox(bc)) std::memcpy(&cnt, raw, sizeof(cnt));
                }
                if (cnt > 0 && cnt < 64) {
                    const std::int32_t lim = std::min<std::int32_t>(cnt, 8);
                    for (std::int32_t i = 0; i < lim; ++i) {
                        std::int32_t idx = i;
                        void* ip[1] = {&idx};
                        void* bi = b.runtime_invoke(m_item, val, ip, &exc);
                        if (!bi || exc != nullptr) break;
                        void* icls = b.object_get_class(bi);
                        const char* iname = icls ? b.class_get_name(icls) : "";
                        std::int32_t s = 0;
                        if (iname && std::strcmp(iname, "Int32") == 0) {
                            if (void* raw = b.object_unbox(bi)) std::memcpy(&s, raw, sizeof(s));
                        } else if (iname && std::strcmp(iname, "Int16") == 0) {
                            std::int16_t s16 = 0;
                            if (void* raw = b.object_unbox(bi)) std::memcpy(&s16, raw, sizeof(s16));
                            s = static_cast<std::int32_t>(s16);
                        } else if (iname && std::strcmp(iname, "UInt16") == 0) {
                            std::uint16_t s16 = 0;
                            if (void* raw = b.object_unbox(bi)) std::memcpy(&s16, raw, sizeof(s16));
                            s = static_cast<std::int32_t>(s16);
                        } else {
                            break;
                        }
                        if (const std::int32_t bid = try_skin_id(s); bid > 0) return bid;
                    }
                }
            }
        }
    }
    return 0;
}

bool MirrorMagneticInitFromSibling(const DofusUiBindings& b, void* win, void* sibling_win) noexcept {
    if (!win || !sibling_win || !b.dragger_init || !b.method_get_param || !b.class_from_type) return false;
    const void* opt_type = b.method_get_param(b.dragger_init, 0);
    const void* inp_type = b.method_get_param(b.dragger_init, 1);
    void* opt_cls = opt_type ? b.class_from_type(opt_type) : nullptr;
    void* inp_cls = inp_type ? b.class_from_type(inp_type) : nullptr;
    if (!opt_cls || !inp_cls) return false;

    constexpr int kFieldAttrStatic = 0x0010;
    void* sib_opts = nullptr;
    void* sib_inp = nullptr;

    for (void* c = b.magnetic_window_cls; c != nullptr; c = b.class_get_parent(c)) {
        void* iter = nullptr;
        while (const void* f = b.class_get_fields(c, &iter)) {
            if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
            const void* ft = b.field_get_type(f);
            void* fcls = ft ? b.class_from_type(ft) : nullptr;
            if (!fcls || b.class_is_valuetype(fcls)) continue;
            if (b.is_assignable(opt_cls, fcls)) {
                void* val = nullptr;
                b.field_get_value(sibling_win, f, &val);
                if (val) {
                    sib_opts = val;
                    b.field_set_value_object(win, f, val);
                }
            }
        }
    }

    const void* f_draggers = b.class_get_field(b.magnetic_window_cls, "m_elementDraggers");
    if (!f_draggers) return false;
    void* sib_list = nullptr;
    void* win_list = nullptr;
    b.field_get_value(sibling_win, f_draggers, &sib_list);
    b.field_get_value(win, f_draggers, &win_list);
    if (!sib_list || !win_list) return false;

    void* list_cls = b.object_get_class(sib_list);
    const void* m_count = b.class_get_method(list_cls, "get_Count", 0);
    const void* m_item = b.class_get_method(list_cls, "get_Item", 1);
    if (!m_count || !m_item) return false;

    auto get_list_count = [&](void* lst) -> std::int32_t {
        void* exc = nullptr;
        void* boxed = b.runtime_invoke(m_count, lst, nullptr, &exc);
        std::int32_t n = 0;
        if (boxed && exc == nullptr) {
            if (void* raw = b.object_unbox(boxed)) std::memcpy(&n, raw, sizeof(n));
        }
        return n;
    };
    auto get_list_item = [&](void* lst, std::int32_t i) -> void* {
        void* exc = nullptr;
        void* p[1] = {&i};
        void* item = b.runtime_invoke(m_item, lst, p, &exc);
        return exc == nullptr ? item : nullptr;
    };

    const std::int32_t sib_cnt = get_list_count(sib_list);
    void* sib_root_view = nullptr;
    const void* f_root_view = b.dragger_cls ? b.class_get_field(b.dragger_cls, "m_rootView") : nullptr;
    for (std::int32_t i = 0; i < sib_cnt && (!sib_opts || !sib_inp || !sib_root_view); ++i) {
        void* dr = get_list_item(sib_list, i);
        if (!dr) continue;
        if (f_root_view && !sib_root_view) b.field_get_value(dr, f_root_view, &sib_root_view);
        for (void* c = b.object_get_class(dr); c != nullptr; c = b.class_get_parent(c)) {
            void* iter = nullptr;
            while (const void* f = b.class_get_fields(c, &iter)) {
                if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
                const void* ft = b.field_get_type(f);
                void* fcls = ft ? b.class_from_type(ft) : nullptr;
                if (!fcls || b.class_is_valuetype(fcls)) continue;
                void* val = nullptr;
                b.field_get_value(dr, f, &val);
                if (!val) continue;
                void* vcls = b.object_get_class(val);
                if (!sib_opts && vcls && b.is_assignable(opt_cls, vcls)) sib_opts = val;
                if (!sib_inp && vcls && b.is_assignable(inp_cls, vcls)) sib_inp = val;
            }
        }
    }
    if (!sib_opts || !sib_inp) return false;

    const std::int32_t win_cnt = get_list_count(win_list);
    for (std::int32_t i = 0; i < win_cnt; ++i) {
        if (void* dr = get_list_item(win_list, i)) {
            if (f_root_view && sib_root_view) b.field_set_value_object(dr, f_root_view, sib_root_view);
            void* p[2] = {sib_opts, sib_inp};
            void* exc = nullptr;
            b.runtime_invoke(b.dragger_init, dr, p, &exc);
        }
    }

    void* iter = nullptr;
    while (const void* f = b.class_get_fields(b.magnetic_window_cls, &iter)) {
        if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
        const void* ft = b.field_get_type(f);
        void* fcls = ft ? b.class_from_type(ft) : nullptr;
        if (!fcls) continue;
        const char* fn = b.class_get_name ? b.class_get_name(fcls) : "";
        if (!fn || std::strcmp(fn, "Boolean") != 0) continue;
        std::uint8_t sv = 0u, wv = 0u;
        b.field_get_value(sibling_win, f, &sv);
        b.field_get_value(win, f, &wv);
        if (sv == 1u && wv == 0u) {
            const char* name = b.field_get_name ? b.field_get_name(f) : "";
            if (name && std::strncmp(name, "m_isMagnetic", 12) != 0 &&
                std::strcmp(name, "m_allowSnapPreview") != 0 &&
                std::strcmp(name, "m_hasBackground") != 0 &&
                std::strcmp(name, "m_wasCancelled") != 0) {
                b.field_set_value(win, f, &sv);
            }
        }
    }
    return true;
}

}  // namespace single_window::adapters::presentation::dofus
