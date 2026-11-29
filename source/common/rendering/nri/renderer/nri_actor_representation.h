#pragma once

#include "../scene/nri_geometry_bridge.h"
#include "../scene/nri_material_bridge.h"
#include "nri_scene_instance_visibility.h"
#include "nri_voxel_publication_order.h"
#include <array>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace nri { struct TopLevelInstance; }

class NRIPersistentVoxelResidency;
struct NRIPersistentVoxelSettings;
struct NRIPersistentVoxelTlasServices;
struct NRIActorOccurrencePolicyContext;
class NRIRenderDevice;
class NRISceneTextureResidency;

struct NRIActorRepresentationStats
{
	uint32_t candidates = 0, voxel = 0, sprite = 0, transient = 0;
	uint32_t suppressed = 0, unavailable = 0, duplicates = 0;
	uint64_t vertexBytes = 0, indexBytes = 0, primitiveBytes = 0;
};

// A frame-local selection, made before material/geometry upload. Sprite
// descriptors are bounded by live engine owners; no per-animation GPU cache.
class NRIActorRepresentations
{
public:
	// Resolve cheap texture dependencies before residency can expire a held voxel.
	void PrepareTextures(uint32_t frameIndex, NRIPersistentVoxelResidency& voxels,
		NRIRenderDevice& device, NRISceneTextureResidency& textures, void* user,
		void (*buildMaterials)(void*, nri_scene::SceneView&, nri_scene::MaterialBridgeData&),
		uint64_t policyRevision = 0);
	bool Build(uint32_t frameIndex, NRIPersistentVoxelResidency& voxels,
		const NRIPersistentVoxelSettings& settings,
		const NRIPersistentVoxelTlasServices& services,
		const NRIActorOccurrencePolicyContext& occurrenceContext,
		const NRISceneInstanceVisibilityContext& visibilityContext,
		const nri_scene::SceneView* dynamicScene, int32_t separateReflectionActor, bool* replacedReflection);
	void FinishGeometry();
	void CreditPublishedExact(uint32_t frameIndex, NRIPersistentVoxelResidency& voxels,
		const std::vector<nri::TopLevelInstance>& instances) const;
	void RecordAssembly(uint32_t frameIndex, const NRIPersistentVoxelResidency& voxels,
		const nri_scene::GeometryData& geometry, const std::vector<nri_scene::MaterialData>& materials,
		const std::vector<std::pair<uint32_t, uint32_t>>& publishedRanges,
		const std::vector<nri::TopLevelInstance>& instances, bool ready) const;
	nri_scene::SceneView& Scene() { return mScene; }
	nri_scene::GeometryData& Geometry() { return mGeometry; }
	nri_scene::MaterialBridgeData& Materials() { return mMaterials; }
	const NRIActorRepresentationStats& Stats() const { return mStats; }
	const std::vector<uint32_t>& PriorityMaterials() const { return mPriorityMaterials; }
	bool HasIndirectSprites(uint32_t frameIndex) const;
private:
	struct SelectedSprite { uint32_t ownerChunk = UINT32_MAX; bool indirectOnly = false; bool primaryHidden = false; };
	struct Decision
	{
		uint64_t identity = 0, world = 0, lifetime = 0, desiredMesh = 0, desiredMaterial = 0;
		uint64_t selectedMesh = 0, selectedMaterial = 0;
		uint32_t waitFrames = 0;
		int32_t actorIndex = -1;
		const char* selection = "unavailable";
		const char* descriptorReason = "not-refreshed";
		int32_t descriptorTexture = -1;
		bool descriptorCurrent = false, captured = false, animationCurrent = false, recipeCertified = false;
		bool voxelReady = false, textureReady = false;
		bool enemy = false, supportedEnemy = false;
	};
	struct SpriteTextureDepKey
	{
		const FGameTexture* texture = nullptr;
		const FGameTexture* emissiveSourceTexture = nullptr;
		int32_t authoredTextureId = -1;
		int32_t palette = 0;
		int32_t shade = 0;
		uint32_t alphaBits = 0;
		uint32_t flags = 0;
		const void* voxelPalettePolicy = nullptr;
		uint64_t voxelPalettePolicyContentKey = 0;

		bool operator==(const SpriteTextureDepKey& other) const
		{
			return texture == other.texture &&
				emissiveSourceTexture == other.emissiveSourceTexture &&
				authoredTextureId == other.authoredTextureId &&
				palette == other.palette &&
				shade == other.shade &&
				alphaBits == other.alphaBits &&
				flags == other.flags &&
				voxelPalettePolicy == other.voxelPalettePolicy &&
				voxelPalettePolicyContentKey == other.voxelPalettePolicyContentKey;
		}
	};
	struct SpriteTextureDepKeyHash
	{
		size_t operator()(const SpriteTextureDepKey& key) const noexcept
		{
			uint64_t h = 14695981039346656037ull;
			const auto mix = [&](uint64_t v)
			{
				h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
			};
			mix(reinterpret_cast<uintptr_t>(key.texture));
			mix(reinterpret_cast<uintptr_t>(key.emissiveSourceTexture));
			mix(uint64_t(uint32_t(key.authoredTextureId)) | (uint64_t(uint32_t(key.palette)) << 32));
			mix(uint64_t(uint32_t(key.shade)) | (uint64_t(key.alphaBits) << 32));
			mix(uint64_t(key.flags));
			mix(reinterpret_cast<uintptr_t>(key.voxelPalettePolicy));
			mix(key.voxelPalettePolicyContentKey);
			return size_t(h);
		}
	};
	struct SpriteTextureDepEntry
	{
		std::array<uint64_t, 6> keys{};
		std::array<uint32_t, 6> mipCounts{};
		std::array<const FTexture*, 6> sourceTextures{};
		uint8_t keyCount = 0;
	};
	uint32_t mFrameIndex = UINT32_MAX;
	mutable uint64_t mAssemblyOrdinal = 0;
	std::vector<Decision> mDecisions;
	std::vector<uint32_t> mExactArrivals;
	std::vector<uint32_t> mPriorityMaterials;
	std::unordered_map<int32_t, SelectedSprite> mSelected;
	nri_scene::SceneView mScene;
	nri_scene::GeometryData mGeometry;
	nri_scene::MaterialBridgeData mMaterials;
	NRIActorRepresentationStats mStats;
	std::unordered_map<SpriteTextureDepKey, SpriteTextureDepEntry, SpriteTextureDepKeyHash> mSpriteTextureDepCache;
	uint32_t mSpriteTextureCacheLastCount = 0;
	uint64_t mSpriteTextureCacheWorldEpoch = 0;
	uint64_t mSpriteTextureCachePolicyRevision = 0;
	std::vector<uint64_t> mPreflightMissIdentities;
	std::vector<uint32_t> mPreflightMissRowForIdentity;
	std::vector<SpriteTextureDepKey> mPreflightMissKeys;
	std::vector<uint32_t> mPreflightMissRows;
	std::unordered_map<SpriteTextureDepKey, uint32_t, SpriteTextureDepKeyHash> mPreflightMissDedup;
	NRIVoxelFrameKeyCounts mActiveOwners;
	NRIVoxelFrameKeyCounts mOwners;
	std::unordered_set<int32_t> mActorIndices;
	std::unordered_set<int32_t> mDynamicSpriteActors;
	std::unordered_set<int32_t> mRemovedDynamicSpriteActors;
	std::vector<size_t> mSelectedCandidateIndices;
	std::unordered_set<uint32_t> mFinishGeometryMaterials;
};
