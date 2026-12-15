#include "map_state.h"
#include "world_state.h"
#include "presentation/view_state.h"
#include "sessions/layer_state.h"
#include "sessions/session_state.h"
#include <cmath>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void IsoleVolumeCameraPrincipale(void* cameraA) {
    if (!apiCartePrete || !apiAmorcagePrete || !apiMondePrete || !apiCarte.typeUrpCameraData
        || !InstanceVivante(cameraA, vueApi.cameraClass)) {
        return;
    }
    void* objA = apiMonde.objetComposant(cameraA, nullptr);
    if (!vueApi.isAlive(objA, nullptr)) return;
    void* dataA = apiAmorcage.litComposant(objA, apiCarte.typeUrpCameraData, nullptr);
    if (!vueApi.isAlive(dataA, nullptr)) return;
    std::int32_t volumeMask = 0;
    api.fieldGetValue(dataA, apiCarte.urp.volumeLayerMask, &volumeMask);
    if ((volumeMask & MASQUE_TOUTES_SECONDAIRES) != 0) {
        volumeMask &= ~MASQUE_TOUTES_SECONDAIRES;
        apiAmorcage.ecritChamp(dataA, apiCarte.urp.volumeLayerMask, &volumeMask);
        if (!volumeCameraAIsole) {
            volumeCameraAIsole = true;
            LogVerbose("world=primary_camera_volume_isolated");
        }
    }
}


void SynchroniseDonneesCameraUrp(void* cameraSrc, void* cameraDst, int s) {
    if (!EstSessionSecondaire(s) || !apiCartePrete || !apiAmorcagePrete || !apiMondePrete || !apiCarte.typeUrpCameraData
        || !InstanceVivante(cameraDst, vueApi.cameraClass)) {
        return;
    }
    void* objDst = apiMonde.objetComposant(cameraDst, nullptr);
    if (!vueApi.isAlive(objDst, nullptr)) return;
    void* dstData = apiAmorcage.litComposant(objDst, apiCarte.typeUrpCameraData, nullptr);
    if (!vueApi.isAlive(dstData, nullptr)) {
        dstData = apiAmorcage.ajouteComposant(objDst, apiCarte.typeUrpCameraData, nullptr);
    }
    if (!vueApi.isAlive(dstData, nullptr)) return;

    void* srcData = nullptr;
    if (InstanceVivante(cameraSrc, vueApi.cameraClass)) {
        if (void* objSrc = apiMonde.objetComposant(cameraSrc, nullptr); vueApi.isAlive(objSrc, nullptr)) {
            srcData = apiAmorcage.litComposant(objSrc, apiCarte.typeUrpCameraData, nullptr);
        }
    }
    if (vueApi.isAlive(srcData, nullptr)) {
        auto copyFlag = [&](void* champ) {
            std::uint8_t val = 0;
            api.fieldGetValue(srcData, champ, &val);
            apiAmorcage.ecritChamp(dstData, champ, &val);
        };
        for (void* field : apiCarte.urp.flags) copyFlag(field);
        copyFlag(apiCarte.urp.requiresColorTexture);
        auto copyMode = [&](void* champ) {
            std::int32_t val = 0;
            api.fieldGetValue(srcData, champ, &val);
            apiAmorcage.ecritChamp(dstData, champ, &val);
        };
        copyMode(apiCarte.urp.depthTextureOption);
        copyMode(apiCarte.urp.opaqueTextureOption);
        for (void* field : apiCarte.urp.modes) copyMode(field);
        if (!donneesUrpCameraBCopiees) {
            donneesUrpCameraBCopiees = true;
            LogVerbose("world=urp_camera_data_copied");
        }
    }
    std::int32_t opaqueOn = 1;
    apiAmorcage.ecritChamp(dstData, apiCarte.urp.opaqueTextureOption, &opaqueOn);
    std::uint8_t reqColor = 1;
    apiAmorcage.ecritChamp(dstData, apiCarte.urp.requiresColorTexture, &reqColor);
    std::int32_t volumeMaskS = MasqueCoucheSession(s);
    apiAmorcage.ecritChamp(dstData, apiCarte.urp.volumeLayerMask, &volumeMaskS);
    if (cameraSrc && cameraSrc != cameraDst) {
        IsoleVolumeCameraPrincipale(cameraSrc);
    }
}


void RejoueGlobalesShaderSession(void* camera, int s) {
    if (!EstSessionValide(s) || !apiCartePrete || !pointeurApiPret || !apiCarte.methodeAppliqueGlobalesUe
        || !apiCarte.litTailleOrtho || !apiCarte.ecritTailleOrtho
        || !InstanceVivante(camera, vueApi.cameraClass)) {
        return;
    }
    void* ue = rendusSessions[s].proprietaireCarte ? vueApi.target(rendusSessions[s].proprietaireCarte) : nullptr;
    if (!ue) return;

    // Restore ShaderConstants.SynchronisationTime before each camera renders.
    // A map change in another view resets this global and restarts shader animations.
    if (apiCarte.shaderSetGlobalFloat && apiCarte.champIdSyncTimeShader) {
        std::int32_t idSync = 0;
        pointeurApi.litStatique(apiCarte.champIdSyncTimeShader, &idSync);
        if (idSync != 0) {
            void* staging = nullptr;
            api.fieldGetValue(ue, apiCarte.champStagingUe, &staging);
            if (staging && api.objectGetClass(staging) == apiCarte.classeStagingEoz) {
                void* mgr = nullptr;
                api.fieldGetValue(staging, apiCarte.champStagingManagerEoz, &mgr);
                void* freq = nullptr;
                if (mgr) api.fieldGetValue(mgr, apiCarte.champFreqManagerStaging, &freq);
                if (freq) {
                    float syncOffset = 0.0f;
                    api.fieldGetValue(freq, apiCarte.champSyncOffsetFreq, &syncOffset);
                    if (std::isfinite(syncOffset)) {
                        apiCarte.shaderSetGlobalFloat(idSync, syncOffset, nullptr);
                        static bool syncTimeJournalise = false;
                        if (!syncTimeJournalise) {
                            syncTimeJournalise = true;
                            LogVerbose("world=shader_sync_time_per_camera_active");
                        }
                    }
                }
            }
        }
    }

    if (derniereSessionGlobalesShader == s) return;

    auto tuUtilisable = [](void* candidat) -> bool {
        if (!candidat) return false;
        void* dictVent = nullptr;
        void* dictVagues = nullptr;
        void* postProc = nullptr;
        api.fieldGetValue(candidat, apiCarte.champDictVentTu, &dictVent);
        api.fieldGetValue(candidat, apiCarte.champDictVaguesTu, &dictVagues);
        api.fieldGetValue(candidat, apiCarte.champPostProcessTu, &postProc);
        if (!dictVent || !dictVagues || !postProc) return false;
        std::int32_t nbVent = 0, nbVagues = 0;
        api.fieldGetValue(dictVent, apiCarte.champDictTexCompte, &nbVent);
        api.fieldGetValue(dictVagues, apiCarte.champDictTexCompte, &nbVagues);
        return nbVent > 0 && nbVagues > 0;
    };

    void* ancienTu = nullptr;
    api.fieldGetValue(ue, apiCarte.champTuRenduUe, &ancienTu);
    void* cibleTu = tuUtilisable(ancienTu) ? ancienTu : nullptr;
    if (!cibleTu) {
        void* snap = snapshotTuGlobales[s] ? vueApi.target(snapshotTuGlobales[s]) : nullptr;
        if (tuUtilisable(snap)) cibleTu = snap;
    }
    if (!cibleTu) return;

    const float orthoAvant = apiCarte.litTailleOrtho(camera, nullptr);
    const bool remplaceTu = cibleTu != ancienTu;
    if (remplaceTu) apiAmorcage.ecritReference(ue, apiCarte.champTuRenduUe, cibleTu);
    rejeuGlobalesShaderEnCours = true;
    void* exception = nullptr;
    __try {
        pointeurApi.appelle(apiCarte.methodeAppliqueGlobalesUe, ue, nullptr, &exception);
    } __finally {
        rejeuGlobalesShaderEnCours = false;
        if (remplaceTu) apiAmorcage.ecritReference(ue, apiCarte.champTuRenduUe, ancienTu);
        apiCarte.ecritTailleOrtho(camera, orthoAvant, nullptr);
    }
    derniereSessionGlobalesShader = s;
    if (!exception && !globalesShaderIsoleesObservees) {
        globalesShaderIsoleesObservees = true;
        LogVerbose("world=shader_globals_per_camera_active");
    }
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
