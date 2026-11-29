#pragma once

#include "nri_enemy_representation_policy.h"
#include "../scene/nri_scene_bridge.h"
#include <cstdint>
#include <utility>
#include <vector>

namespace nri_scene { struct ActorSpriteFallbackCandidate; }

struct NRIEnemyFamilyResidency
{
    uint32_t family = 0, poses = 0, ready = 0;
    uint64_t signature = 0, logicalGeometryBytes = 0, physicalBytes = 0;
    uint64_t firstUnavailableMesh = 0;
    int32_t firstUnavailableTexture = -1, firstUnavailableTile = -1;
    const char* firstUnavailableAction = "none";
    bool complete = false, recoveryPricesKnown = false;
    const char* reason = "unknown-family";
    std::vector<uint64_t> meshes;
    uint32_t nextReadyCheckFrame = UINT32_MAX;
    bool cachedTransformKeyed = false;
    bool cachedRecoveryEnabled = false;
    const void* cachedArenaViews[3] = {};
};

struct NRIEnemyFamilyTextureDepCacheEntry
{
    std::vector<nri_scene::MaterialRef> source;
    std::vector<std::pair<uint64_t, uint32_t>> uploadKeys;
};

struct NRIEnemyRepresentationChoice
{
    bool managed = false;
    bool sprite = false;
};
