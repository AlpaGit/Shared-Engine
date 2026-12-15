#include "map_state.h"
#include "sessions/ui_state.h"
#include "presentation/view_state.h"
#include "world_state.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

int CompteDictIl2Cpp(void* dict, void* champCount, void* champFreeCount) {
    if (!dict || !champCount) return -1;
    int count = 0;
    int freeCount = 0;
    api.fieldGetValue(dict, champCount, &count);
    if (champFreeCount) api.fieldGetValue(dict, champFreeCount, &freeCount);
    const int live = count - freeCount;
    return live >= 0 ? live : 0;
}

} // namespace

void FormateDiagnosticMemoireAssets(char* buffer, std::size_t taille) {
    if (!buffer || taille == 0) return;
    buffer[0] = '\0';
    int d0Tot = -1, d0Num = -1, d1Tot = -1, d1Num = -1, d2Tot = -1, d2Num = -1;
    int fhod = -1, fhny = -1;
    if (apiCartePrete && apiMondePrete && pointeurApiPret) {
        if (apiCarte.champDglbUu && apiCarte.champEntriesDglb && apiCarte.champCountDglb
            && apiCarte.champEntriesMapUu && apiCarte.champCountMapUu
            && apiCarte.tailleEntreeDglb > 0 && apiCarte.tailleEntreeMapUu > 0) {
            void* dglb = nullptr;
            pointeurApi.litStatique(apiCarte.champDglbUu, &dglb);
            if (dglb) {
                void* entries = nullptr;
                int count = 0;
                api.fieldGetValue(dglb, apiCarte.champEntriesDglb, &entries);
                api.fieldGetValue(dglb, apiCarte.champCountDglb, &count);
                if (entries && count > 0) {
                    const auto cap = apiMonde.tailleTableau(entries);
                    const auto n = static_cast<std::uint32_t>(count) <= cap ? static_cast<std::uint32_t>(count) : cap;
                    const char* base = static_cast<const char*>(entries) + apiMonde.enteteTableau();
                    const auto stride = static_cast<std::size_t>(apiCarte.tailleEntreeDglb);
                    for (std::uint32_t i = 0; i < n; ++i) {
                        const char* elem = base + i * stride;
                        std::int32_t hashCode = -1;
                        std::int32_t key = -1;
                        void* dictEnsemble = nullptr;
                        std::memcpy(&hashCode, elem + apiCarte.offsetHashDglb, sizeof(hashCode));
                        if (hashCode < 0) continue;
                        std::memcpy(&key, elem + apiCarte.offsetKeyDglb, sizeof(key));
                        if (key < 0 || key > 2) continue;
                        std::memcpy(&dictEnsemble, elem + apiCarte.offsetValueDglb, sizeof(dictEnsemble));
                        if (!dictEnsemble) continue;
                        void* mapEntries = nullptr;
                        int mapCount = 0;
                        api.fieldGetValue(dictEnsemble, apiCarte.champEntriesMapUu, &mapEntries);
                        api.fieldGetValue(dictEnsemble, apiCarte.champCountMapUu, &mapCount);
                        int tot = 0, num = 0;
                        if (mapEntries && mapCount > 0) {
                            const auto mcap = apiMonde.tailleTableau(mapEntries);
                            const auto mn = static_cast<std::uint32_t>(mapCount) <= mcap ? static_cast<std::uint32_t>(mapCount) : mcap;
                            const char* mbase = static_cast<const char*>(mapEntries) + apiMonde.enteteTableau();
                            const auto mstride = static_cast<std::size_t>(apiCarte.tailleEntreeMapUu);
                            for (std::uint32_t j = 0; j < mn; ++j) {
                                const char* melem = mbase + j * mstride;
                                std::int32_t mhash = -1;
                                std::memcpy(&mhash, melem + apiCarte.offsetHashMapUu, sizeof(mhash));
                                if (mhash < 0) continue;
                                ++tot;
                                void* cleChaine = nullptr;
                                std::memcpy(&cleChaine, melem + apiCarte.offsetKeyMapUu, sizeof(cleChaine));
                                std::int64_t mapId = 0;
                                if (ParseMapIdIl2Cpp(cleChaine, mapId)) ++num;
                            }
                        }
                        if (key == 0) { d0Tot = tot; d0Num = num; }
                        else if (key == 1) { d1Tot = tot; d1Num = num; }
                        else if (key == 2) { d2Tot = tot; d2Num = num; }
                    }
                }
            }
        }
        if (apiCarte.champFhodMhy) {
            void* dict = nullptr;
            pointeurApi.litStatique(apiCarte.champFhodMhy, &dict);
            fhod = CompteDictIl2Cpp(dict, apiCarte.champCountFhodMhy, apiCarte.champFreeCountFhodMhy);
        }
        if (apiCarte.champFhnyMhy) {
            void* dict = nullptr;
            pointeurApi.litStatique(apiCarte.champFhnyMhy, &dict);
            fhny = CompteDictIl2Cpp(dict, apiCarte.champCountFhnyMhy, apiCarte.champFreeCountFhnyMhy);
        }
    }
    unsigned totalRoots = 0;
    for (int s = 1; s < MAX_SESSIONS; ++s) {
        if (mondes[s].cree) totalRoots += mondes[s].dernieresRacinesB;
    }
    _snprintf_s(buffer, taille, _TRUNCATE,
        "  MEM_DIAG uu=(d0=%d/%d d1=%d/%d d2=%d/%d def=%zu freed=%u d0freed=%u) mhy=(fhod=%d fhny=%d def=%zu freed=%u excess=%u) "
        "tex=(def=%zu freed=%u) roots=%u",
        d0Tot, d0Num, d1Tot, d1Num, d2Tot, d2Num, cartesUuDifferees.size(), totalUuDifferesLiberes,
        totalUuPreloadD0Liberes,
        fhod, fhny, assetsAnimesDifferees.size(), totalMhyDifferesLiberes, totalMhyExcedentairesLiberes,
        texturesCarteDifferees.size(), totalTexDiffereesLiberees, totalRoots);
}

void FormateDiagnosticTasManage(char* buffer, std::size_t taille) {
    if (!buffer || taille == 0) return;
    buffer[0] = '\0';
    int res2h = -1, opCache = -1, instOps = -1, scenes = -1, defCb = -1;
    ManagedTypeHistogram<64, 6> resTypes{};
    if (apiCartePrete && pointeurApiPret && apiCarte.champAddrInstance) {
        void* addrImpl = nullptr;
        pointeurApi.litStatique(apiCarte.champAddrInstance, &addrImpl);
        if (addrImpl) {
            if (apiCarte.champAddrRes2Handle && apiCarte.champAddrRes2HandleCount) {
                void* dict = nullptr;
                api.fieldGetValue(addrImpl, apiCarte.champAddrRes2Handle, &dict);
                res2h = CompteDictIl2Cpp(dict, apiCarte.champAddrRes2HandleCount, apiCarte.champAddrRes2HandleFree);
                if (dict && apiMondePrete && apiCarte.champAddrRes2HandleEntries && apiCarte.tailleEntreeRes2Handle > 0) {
                    void* entries = nullptr;
                    int count = 0;
                    api.fieldGetValue(dict, apiCarte.champAddrRes2HandleEntries, &entries);
                    api.fieldGetValue(dict, apiCarte.champAddrRes2HandleCount, &count);
                    if (entries && count > 0) {
                        const auto cap = apiMonde.tailleTableau(entries);
                        const auto n = (std::min)(static_cast<std::uint32_t>(count), (std::min)(cap, 32768u));
                        const char* base = static_cast<const char*>(entries) + apiMonde.enteteTableau();
                        const auto stride = static_cast<std::size_t>(apiCarte.tailleEntreeRes2Handle);
                        for (std::uint32_t i = 0; i < n; ++i) {
                            const char* elem = base + i * stride;
                            std::int32_t hashCode = -1;
                            std::memcpy(&hashCode, elem + apiCarte.offsetHashRes2Handle, sizeof(hashCode));
                            if (hashCode < 0) continue;
                            void* obj = nullptr;
                            std::memcpy(&obj, elem + apiCarte.offsetKeyRes2Handle, sizeof(obj));
                            if (!obj) continue;
                            void* cls = api.objectGetClass(obj);
                            resTypes.Add(cls ? api.classGetName(cls) : "?");
                        }
                    }
                }
            }
            if (apiCarte.champAddrSceneInst && apiCarte.champAddrSceneInstCount) {
                void* set = nullptr;
                api.fieldGetValue(addrImpl, apiCarte.champAddrSceneInst, &set);
                scenes = CompteDictIl2Cpp(set, apiCarte.champAddrSceneInstCount, nullptr);
            }
            if (apiCarte.champAddrRm) {
                void* rm = nullptr;
                api.fieldGetValue(addrImpl, apiCarte.champAddrRm, &rm);
                if (rm) {
                    if (apiCarte.champRmOpCache && apiCarte.champRmOpCacheCount) {
                        void* dict = nullptr;
                        api.fieldGetValue(rm, apiCarte.champRmOpCache, &dict);
                        opCache = CompteDictIl2Cpp(dict, apiCarte.champRmOpCacheCount, apiCarte.champRmOpCacheFree);
                    }
                    if (apiCarte.champRmInstOps && apiCarte.champRmInstOpsCount) {
                        void* set = nullptr;
                        api.fieldGetValue(rm, apiCarte.champRmInstOps, &set);
                        instOps = CompteDictIl2Cpp(set, apiCarte.champRmInstOpsCount, nullptr);
                    }
                    if (apiCarte.champRmDefCb && apiCarte.champRmDefCbSize) {
                        void* list = nullptr;
                        api.fieldGetValue(rm, apiCarte.champRmDefCb, &list);
                        defCb = CompteDictIl2Cpp(list, apiCarte.champRmDefCbSize, nullptr);
                    }
                }
            }
        }
    }

    TopManagedCollections<6> topStatic{};
    if (apiStatiquesGeneriquesPrete && apiMondePrete && pointeurApiPret) {
        const auto& etat = apiStatiquesGeneriques;
        std::array<void**, MAX_SESSIONS> tableaux{};
        for (int s = 0; s < MAX_SESSIONS; ++s) {
            if (statiquesGeneriquesRefs[s]) {
                if (void* tab = vueApi.target(statiquesGeneriquesRefs[s])) {
                    tableaux[s] = reinterpret_cast<void**>(static_cast<char*>(tab) + apiMonde.enteteTableau());
                }
            }
        }
        for (std::size_t i = 0; i < etat.refs.size(); ++i) {
            const auto& ref = etat.refs[i];
            if (!ref.champCount || ref.label[0] == '\0') continue;
            std::int64_t total = 0;
            std::int64_t maxSingle = 0;
            bool observed = false;
            if (tableaux[0]) {
                for (int s = 0; s < MAX_SESSIONS; ++s) {
                    if (!tableaux[s]) continue;
                    void* col = nullptr;
                    if (s == statiquesGeneriquesActif) {
                        pointeurApi.litStatique(ref.champ, &col);
                    } else {
                        col = tableaux[s][i];
                    }
                    const int n = CompteDictIl2Cpp(col, ref.champCount, ref.champFreeCount);
                    if (n >= 0) {
                        observed = true;
                        total += n;
                        if (n > maxSingle) maxSingle = n;
                    }
                }
            } else {
                void* col = nullptr;
                pointeurApi.litStatique(ref.champ, &col);
                const int n = CompteDictIl2Cpp(col, ref.champCount, ref.champFreeCount);
                if (n >= 0) {
                    observed = true;
                    total = maxSingle = n;
                }
            }
            if (observed) topStatic.Observe(ref.label.data(), total, maxSingle);
        }
        for (const auto& glob : etat.globauxObserves) {
            if (!glob.champ || !glob.champCount || glob.label[0] == '\0') continue;
            void* col = nullptr;
            pointeurApi.litStatique(glob.champ, &col);
            const int n = CompteDictIl2Cpp(col, glob.champCount, glob.champFreeCount);
            if (n >= 0) topStatic.Observe(glob.label.data(), n, n);
        }
    }

    char topBuf[384]{};
    topStatic.FormatTop(topBuf, sizeof(topBuf));
    char typesBuf[256]{};
    resTypes.FormatTop(typesBuf, sizeof(typesBuf));
    _snprintf_s(buffer, taille, _TRUNCATE,
        "  MEM_HEAP addr=(res2h=%d opCache=%d instOps=%d scenes=%d defCb=%d) ent_wait=%zu "
        "static=(n=%zu sum=%lld top=%s) resTypes=%s",
        res2h, opCache, instOps, scenes, defCb, entitesEnAttente.size(),
        topStatic.Tracked(), static_cast<long long>(topStatic.SumAll()), topBuf, typesBuf);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
