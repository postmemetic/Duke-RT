#include "nri_persistent_voxel_services.h"
#include "../scene/nri_cpu_perf_audit.h"
#include "nri_renderer.h"
#include "nri_cvars.h"
#include "nri_render_geometry_helpers.h"
#include "nri_voxel_compute_preload.h"
#include "nri_voxel_compute_allocation.h"
#include "nri_voxel_compute_meshing.h"
#include "../system/nri_gpu_timing.h"
#include "../system/nri_renderdevice.h"
#include "../scene/nri_material_bridge.h"
#include "../scene/nri_hash.h"
#include "../../../engine/perf_capture.h"
#include "hw_voxels.h"
#include "../../hwrenderer/data/hw_clock.h"
#include "mapinfo.h"
#include "texturemanager.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

EXTERN_CVAR(Bool, nri_ptenemystablerepresentation)

namespace
{
	bool PersistentVoxelArenaCopyRequired(
		const NRIBufferResource& resource,
		uint64_t requiredSize,
		uint32_t stride,
		nri::BufferUsageBits usage,
		bool commandBufferAvailable)
	{
		const uint64_t alignedRequiredSize = std::max<uint64_t>(requiredSize, stride);
		const bool alreadyCompatible =
			resource.buffer != nullptr &&
			resource.shaderView != nullptr &&
			resource.memoryLocation == nri::MemoryLocation::DEVICE &&
			resource.stride == stride &&
			NRIResourceUsageIncludes(resource.usage, usage) &&
			resource.size >= alignedRequiredSize;
		return !alreadyCompatible &&
			resource.buffer != nullptr &&
			resource.usedSize != 0 &&
			commandBufferAvailable;
	}

	nri::AccelerationStructureBits GetPersistentVoxelBlasBuildFlags()
	{
		return GetNRIPersistentVoxelAllocationBlasFlags();
	}
	struct PersistentVoxelPalettePayload
	{
		uint32_t width = 0;
		uint32_t height = 0;
		nri_scene::ImmutableBytePayload bytes;
	};

	struct PersistentVoxelMaterialPresentationKey
	{
		uintptr_t texture = 0;
		uintptr_t emissiveTexture = 0;
		uint32_t textureId = UINT32_MAX;
		uint32_t emissiveTextureId = UINT32_MAX;
		int32_t palette = 0;
		int32_t shade = 0;
		uint32_t alphaBits = 0;
		uint32_t materialFlags = 0;
		uint32_t materialRowSpan = 0;
		uint32_t sourceType = 0;
		int32_t sectorIndex = -1;
		int32_t wallIndex = -1;
		int32_t sectionIndex = -1;
		int32_t mapChunkIndex = -1;
		int32_t nextSectorIndex = -1;
		uint32_t drawListType = UINT32_MAX;
		uint32_t cstat = 0;
		uint32_t provenanceMaterialFlags = 0;
		uint32_t overrideBits = 0;
		uint32_t emissiveStableFrames = 0;
		uint32_t resolvedGeneration = 0;
		uint32_t actorOverlayRuleCount = 0;
		uint32_t actorOverlayRuleIds[nri_scene::MaxActorOverlayRuleIdsPerSurface] = {};
		uint32_t fullbrightBoostBits = 0;
		uint32_t voxelEmissionBoostBits = 0;

		bool operator==(const PersistentVoxelMaterialPresentationKey& other) const
		{
			return texture == other.texture &&
				emissiveTexture == other.emissiveTexture &&
				textureId == other.textureId &&
				emissiveTextureId == other.emissiveTextureId &&
				palette == other.palette &&
				shade == other.shade &&
				alphaBits == other.alphaBits &&
				materialFlags == other.materialFlags &&
				materialRowSpan == other.materialRowSpan &&
				sourceType == other.sourceType &&
				sectorIndex == other.sectorIndex &&
				wallIndex == other.wallIndex &&
				sectionIndex == other.sectionIndex &&
				mapChunkIndex == other.mapChunkIndex &&
				nextSectorIndex == other.nextSectorIndex &&
				drawListType == other.drawListType &&
				cstat == other.cstat &&
				provenanceMaterialFlags == other.provenanceMaterialFlags &&
				overrideBits == other.overrideBits &&
				emissiveStableFrames == other.emissiveStableFrames &&
				resolvedGeneration == other.resolvedGeneration &&
				actorOverlayRuleCount == other.actorOverlayRuleCount &&
				std::equal(
					std::begin(actorOverlayRuleIds),
					std::end(actorOverlayRuleIds),
					std::begin(other.actorOverlayRuleIds)) &&
				fullbrightBoostBits == other.fullbrightBoostBits &&
				voxelEmissionBoostBits == other.voxelEmissionBoostBits;
		}
	};

	struct PersistentVoxelMaterialPresentationKeyHash
	{
		size_t operator()(const PersistentVoxelMaterialPresentationKey& key) const
		{
			uint64_t hash = nri_scene::NRIHashFnv1a64OffsetBasis;
			hash = nri_scene::HashCombine64(hash, (uint64_t)key.texture);
			hash = nri_scene::HashCombine64(hash, (uint64_t)key.emissiveTexture);
			hash = nri_scene::HashCombine64(hash, key.textureId);
			hash = nri_scene::HashCombine64(hash, key.emissiveTextureId);
			hash = nri_scene::HashCombine64(hash, (uint32_t)key.palette);
			hash = nri_scene::HashCombine64(hash, (uint32_t)key.shade);
			hash = nri_scene::HashCombine64(hash, key.alphaBits);
			hash = nri_scene::HashCombine64(hash, key.materialFlags);
			hash = nri_scene::HashCombine64(hash, key.materialRowSpan);
			hash = nri_scene::HashCombine64(hash, key.sourceType);
			hash = nri_scene::HashCombine64(hash, (uint32_t)key.sectorIndex);
			hash = nri_scene::HashCombine64(hash, (uint32_t)key.wallIndex);
			hash = nri_scene::HashCombine64(hash, (uint32_t)key.sectionIndex);
			hash = nri_scene::HashCombine64(hash, (uint32_t)key.mapChunkIndex);
			hash = nri_scene::HashCombine64(hash, (uint32_t)key.nextSectorIndex);
			hash = nri_scene::HashCombine64(hash, key.drawListType);
			hash = nri_scene::HashCombine64(hash, key.cstat);
			hash = nri_scene::HashCombine64(hash, key.provenanceMaterialFlags);
			hash = nri_scene::HashCombine64(hash, key.overrideBits);
			hash = nri_scene::HashCombine64(hash, key.emissiveStableFrames);
			hash = nri_scene::HashCombine64(hash, key.resolvedGeneration);
			hash = nri_scene::HashCombine64(hash, key.actorOverlayRuleCount);
			for (uint32_t ruleId : key.actorOverlayRuleIds)
			{
				hash = nri_scene::HashCombine64(hash, ruleId);
			}
			hash = nri_scene::HashCombine64(hash, key.fullbrightBoostBits);
			hash = nri_scene::HashCombine64(hash, key.voxelEmissionBoostBits);
			return (size_t)hash;
		}
	};

	struct PersistentVoxelMaterialEventIdentity
	{
		uint64_t materialKey = 0;
		uint64_t validatedSignature = 0;

		bool operator==(const PersistentVoxelMaterialEventIdentity& other) const
		{
			return materialKey == other.materialKey && validatedSignature == other.validatedSignature;
		}
	};

	struct PersistentVoxelMaterialEventIdentityHash
	{
		size_t operator()(const PersistentVoxelMaterialEventIdentity& identity) const
		{
			return (size_t)nri_scene::HashCombine64(identity.materialKey, identity.validatedSignature);
		}
	};

	struct PersistentVoxelMaterialClosureServiceState
	{
		struct MaterialEvent
		{
			uint64_t eventId = 0;
			uint64_t payloadSignature = 0;
			uint64_t producerFrame = 0;
			uint32_t queuedSlot = UINT32_MAX;
		};

		uint64_t buildSerial = 0;
		NRIPersistentVoxelMaterialClosureRegistry registry;
		NRIPersistentVoxelMaterialClosureTelemetry telemetry = {};
		std::unordered_map<uint64_t, PersistentVoxelPalettePayload> palettes;
		std::unordered_map<PersistentVoxelMaterialEventIdentity, MaterialEvent, PersistentVoxelMaterialEventIdentityHash> materialEvents;
		uint32_t materialPresentationFrame = UINT32_MAX;
		std::unordered_map<
			PersistentVoxelMaterialPresentationKey,
			nri_scene::MaterialBridgeData,
			PersistentVoxelMaterialPresentationKeyHash> materialPresentations;
	};

	std::unordered_map<NRIRenderer*, PersistentVoxelMaterialClosureServiceState> gPersistentVoxelMaterialClosureStates;

	uint64_t HashPersistentVoxelClosureBytes(const void* data, size_t size)
	{
		uint64_t hash = 1469598103934665603ull;
		const uint8_t* bytes = static_cast<const uint8_t*>(data);
		for (size_t index = 0; index < size; ++index)
		{
			hash ^= bytes[index];
			hash *= 1099511628211ull;
		}
		return hash;
	}

	uint32_t PersistentVoxelFloatBits(float value)
	{
		uint32_t bits = 0;
		static_assert(sizeof(bits) == sizeof(value));
		std::memcpy(&bits, &value, sizeof(bits));
		return bits;
	}

	uint32_t PersistentVoxelTextureId(const FGameTexture* texture)
	{
		if (texture == nullptr)
		{
			return UINT32_MAX;
		}
		const FTextureID id = texture->GetID();
		return id.isValid() ? (uint32_t)id.GetIndex() : UINT32_MAX;
	}

	bool IsPersistentVoxelMaterialPresentationTextureStable(FGameTexture* texture)
	{
		return texture != nullptr &&
			texture->isValid() &&
			!texture->isHardwareCanvas() &&
			!texture->isSoftwareCanvas() &&
			texture->isWarped() == 0;
	}

	NRIPersistentVoxelTextureClosureState ConvertPersistentVoxelTextureClosureState(
		NRISceneTextureClosureState state)
	{
		switch (state)
		{
		case NRISceneTextureClosureState::Ready: return NRIPersistentVoxelTextureClosureState::Ready;
		case NRISceneTextureClosureState::NotRequired: return NRIPersistentVoxelTextureClosureState::NotRequired;
		case NRISceneTextureClosureState::Deferred: return NRIPersistentVoxelTextureClosureState::Deferred;
		case NRISceneTextureClosureState::Failed: return NRIPersistentVoxelTextureClosureState::Failed;
		default: return NRIPersistentVoxelTextureClosureState::Pending;
		}
	}

	NRIPersistentVoxelTextureClosureFailure ConvertPersistentVoxelTextureClosureFailure(
		NRISceneTextureClosureFailure failure)
	{
		switch (failure)
		{
		case NRISceneTextureClosureFailure::DynamicTexture: return NRIPersistentVoxelTextureClosureFailure::DynamicTexture;
		case NRISceneTextureClosureFailure::PayloadUnavailable: return NRIPersistentVoxelTextureClosureFailure::PayloadUnavailable;
		case NRISceneTextureClosureFailure::ResourceCreation: return NRIPersistentVoxelTextureClosureFailure::ResourceCreation;
		case NRISceneTextureClosureFailure::DescriptorUnavailable: return NRIPersistentVoxelTextureClosureFailure::DescriptorUnavailable;
		case NRISceneTextureClosureFailure::ResidencyLost: return NRIPersistentVoxelTextureClosureFailure::ResidencyLost;
		default: return NRIPersistentVoxelTextureClosureFailure::None;
		}
	}

	PersistentVoxelMaterialClosureServiceState& GetPersistentVoxelMaterialClosureState(NRIRenderer& renderer)
	{
		return gPersistentVoxelMaterialClosureStates[&renderer];
	}

	uint64_t PersistentVoxelMaterialEventFrame(uint64_t frameIndex)
	{
		return (uint64_t)frameIndex + 1u;
	}

	void EndPersistentVoxelMaterialEvent(
		PersistentVoxelMaterialClosureServiceState& state,
		uint64_t frameIndex,
		uint64_t materialKey,
		uint64_t validatedSignature,
		PerfCompactFirstUseState resultState)
	{
		const PersistentVoxelMaterialEventIdentity identity = { materialKey, validatedSignature };
		const auto event = state.materialEvents.find(identity);
		if (event == state.materialEvents.end())
		{
			return;
		}
		PerfCompactFirstUseRecord record = {};
		record.eventId = event->second.eventId;
		record.materialKey = materialKey;
		record.validatedSignature = validatedSignature;
		record.rendererFrame = PersistentVoxelMaterialEventFrame(frameIndex);
		record.producerFrame = event->second.producerFrame;
		record.publicationFrame = record.rendererFrame;
		record.queuedSlot = event->second.queuedSlot;
		record.domain = PerfCompactFirstUseDomain::Material;
		record.stage = PerfCompactFirstUseStage::Publication;
		record.state = resultState;
		record.flags = PerfCompactFirstUseEnd;
		PerfCompactCaptureNoteFirstUse(record);
		state.materialEvents.erase(event);
	}

	void FailPersistentVoxelMaterialPayloadEvents(
		PersistentVoxelMaterialClosureServiceState& state,
		uint64_t frameIndex,
		uint64_t payloadSignature)
	{
		std::vector<PersistentVoxelMaterialEventIdentity> failedEvents;
		for (const auto& pair : state.materialEvents)
		{
			if (pair.second.payloadSignature == payloadSignature)
			{
				failedEvents.push_back(pair.first);
			}
		}
		for (const PersistentVoxelMaterialEventIdentity& identity : failedEvents)
		{
			EndPersistentVoxelMaterialEvent(
				state,
				frameIndex,
				identity.materialKey,
				identity.validatedSignature,
				PerfCompactFirstUseState::Failed);
		}
	}

	void CancelPersistentVoxelMaterialEvents(
		PersistentVoxelMaterialClosureServiceState& state,
		uint64_t frameIndex)
	{
		while (!state.materialEvents.empty())
		{
			const PersistentVoxelMaterialEventIdentity identity = state.materialEvents.begin()->first;
			EndPersistentVoxelMaterialEvent(
				state,
				frameIndex,
				identity.materialKey,
				identity.validatedSignature,
				PerfCompactFirstUseState::Cancelled);
		}
	}

	void NotePersistentVoxelMaterialRegistration(
		PersistentVoxelMaterialClosureServiceState& state,
		uint64_t frameIndex,
		uint32_t queuedSlot,
		uint64_t materialKey,
		uint64_t validatedSignature,
		const nri_scene::MaterialBridgeData& materials,
		NRIPersistentVoxelMaterialClosureSource source,
		const NRIPersistentVoxelMaterialClosureResult& result)
	{
		if (source != NRIPersistentVoxelMaterialClosureSource::RuntimeUnknown)
		{
			return;
		}
		const PersistentVoxelMaterialEventIdentity identity = { materialKey, validatedSignature };
		if (!result.reusedSeed && state.materialEvents.find(identity) == state.materialEvents.end())
		{
			PerfCompactFirstUseRecord begin = {};
			begin.materialKey = materialKey;
			begin.validatedSignature = validatedSignature;
			begin.textureKey = !materials.textures.empty() ? materials.textures.front().key : 0;
			begin.rendererFrame = PersistentVoxelMaterialEventFrame(frameIndex);
			begin.producerFrame = begin.rendererFrame;
			begin.bytes = (uint64_t)materials.materials.size() * sizeof(nri_scene::MaterialData);
			begin.cpuMs = materials.buildStats.materialRowsMs;
			begin.queuedSlot = queuedSlot;
			begin.count = (uint32_t)materials.materials.size();
			begin.domain = PerfCompactFirstUseDomain::Material;
			begin.stage = PerfCompactFirstUseStage::MaterialRows;
			begin.state = result.state == NRIPersistentVoxelMaterialClosureState::Pending ?
				PerfCompactFirstUseState::Pending : PerfCompactFirstUseState::Instant;
			begin.flags = PerfCompactFirstUseBegin;
			const uint64_t eventId = PerfCompactCaptureNoteFirstUse(begin);
			if (eventId != 0)
			{
				state.materialEvents.emplace(
					identity,
					PersistentVoxelMaterialClosureServiceState::MaterialEvent{
						eventId, result.payloadSignature, begin.producerFrame, queuedSlot });
				if (materials.buildStats.paletteBuilds != 0)
				{
					PerfCompactFirstUseRecord palette = begin;
					palette.eventId = eventId;
					palette.stage = PerfCompactFirstUseStage::Palette;
					palette.state = PerfCompactFirstUseState::Instant;
					palette.flags = 0;
					palette.cpuMs = materials.buildStats.paletteMs;
					palette.bytes = materials.buildStats.paletteBytesBuilt;
					palette.count = materials.buildStats.paletteBuilds;
					PerfCompactCaptureNoteFirstUse(palette);
				}
			}
		}

		if (result.state == NRIPersistentVoxelMaterialClosureState::Ready)
		{
			EndPersistentVoxelMaterialEvent(
				state, frameIndex, materialKey, validatedSignature, PerfCompactFirstUseState::Ready);
		}
		else if (result.state == NRIPersistentVoxelMaterialClosureState::Failed ||
			result.state == NRIPersistentVoxelMaterialClosureState::Deferred)
		{
			EndPersistentVoxelMaterialEvent(
				state, frameIndex, materialKey, validatedSignature, PerfCompactFirstUseState::Failed);
		}
	}

	void EnsurePersistentVoxelMaterialClosureBuildSerial(
		NRIRenderer& renderer,
		uint64_t buildSerial,
		uint64_t frameIndex)
	{
		PersistentVoxelMaterialClosureServiceState& state = GetPersistentVoxelMaterialClosureState(renderer);
		if (state.buildSerial == buildSerial)
		{
			return;
		}
		CancelPersistentVoxelMaterialEvents(state, frameIndex);
		state = {};
		state.buildSerial = buildSerial;
		state.telemetry.buildSerial = buildSerial;
		state.registry.Reset(buildSerial);
	}

	NRIPersistentVoxelMaterialRowSeed BuildPersistentVoxelMaterialRowSeed(const nri_scene::MaterialData& material)
	{
		NRIPersistentVoxelMaterialRowSeed seed = {};
		seed.textureIndex = material.textureIndex;
		seed.paletteIndex = material.paletteIndex;
		seed.flags = material.flags;
		seed.materialClass = material.materialClass;
		seed.lightingFlags = material.lightingFlags;
		seed.normalTextureIndex = material.normalTextureIndex;
		seed.metallicTextureIndex = material.metallicTextureIndex;
		seed.roughnessTextureIndex = material.roughnessTextureIndex;
		seed.sectorIndex = material.sectorIndex;
		seed.emissiveTextureIndex = material.emissiveTextureIndex;
		seed.lightLevel = material.lightLevel;
		seed.alpha = material.alpha;
		seed.roughnessHint = material.roughnessHint;
		seed.metalnessHint = material.metalnessHint;
		std::copy(std::begin(material.emissiveColor), std::end(material.emissiveColor), std::begin(seed.emissiveColor));
		seed.emissiveIntensity = material.emissiveIntensity;
		seed.emissiveMaskScale = material.emissiveMaskScale;
		seed.emissiveMode = material.emissiveMode;
		seed.emissiveReserved = material.emissiveReserved;
		return seed;
	}

	NRIPersistentVoxelMaterialLightingSeed BuildPersistentVoxelMaterialLightingSeed(
		const nri_scene::MaterialLightingMetadata& metadata)
	{
		NRIPersistentVoxelMaterialLightingSeed seed = {};
		seed.materialKey = metadata.materialKey;
		seed.textureContentKey = metadata.textureContentKey;
		seed.glowmapContentKey = metadata.glowmapContentKey;
		seed.normalContentKey = metadata.normalContentKey;
		seed.metallicContentKey = metadata.metallicContentKey;
		seed.roughnessContentKey = metadata.roughnessContentKey;
		seed.textureId = metadata.textureId;
		seed.baseTextureId = metadata.baseTextureId;
		seed.textureIndex = metadata.textureIndex;
		seed.glowmapTextureIndex = metadata.glowmapTextureIndex;
		seed.normalTextureIndex = metadata.normalTextureIndex;
		seed.metallicTextureIndex = metadata.metallicTextureIndex;
		seed.roughnessTextureIndex = metadata.roughnessTextureIndex;
		seed.emissiveTextureIndex = metadata.emissiveTextureIndex;
		seed.paletteIndex = metadata.paletteIndex;
		seed.materialFlags = metadata.materialFlags;
		seed.lightingFlags = metadata.lightingFlags;
		seed.materialClass = metadata.materialClass;
		seed.emissiveMode = metadata.emissiveMode;
		seed.emissiveStableFrames = metadata.emissiveStableFrames;
		seed.voxelPaletteIndex = metadata.voxelPaletteIndex;
		seed.voxelPalettePolicyFlags = metadata.voxelPalettePolicyFlags;
		seed.voxelPalettePolicyApplied = metadata.voxelPalettePolicyApplied;
		seed.sourceType = (uint32_t)metadata.sourceType;
		seed.sectorIndex = metadata.sectorIndex;
		seed.actorIndex = metadata.actorIndex;
		seed.actorOverlayRuleCount = std::min<uint32_t>(metadata.actorOverlayRuleCount, (uint32_t)std::size(seed.actorOverlayRuleIds));
		std::copy_n(metadata.actorOverlayRuleIds, seed.actorOverlayRuleCount, seed.actorOverlayRuleIds);
		seed.shade = metadata.shade;
		seed.alpha = metadata.alpha;
		seed.lightLevel = metadata.lightLevel;
		std::copy(std::begin(metadata.averageColor), std::end(metadata.averageColor), std::begin(seed.averageColor));
		std::copy(std::begin(metadata.glowColor), std::end(metadata.glowColor), std::begin(seed.glowColor));
		std::copy(std::begin(metadata.emissiveColor), std::end(metadata.emissiveColor), std::begin(seed.emissiveColor));
		seed.emissiveIntensity = metadata.emissiveIntensity;
		seed.emissiveMaskScale = metadata.emissiveMaskScale;
		seed.visibleFullbrightBoost = metadata.visibleFullbrightBoost;
		return seed;
	}

	nri_scene::MaterialData BuildPersistentVoxelMaterialData(const NRIPersistentVoxelMaterialRowSeed& seed)
	{
		nri_scene::MaterialData material = {};
		material.textureIndex = seed.textureIndex;
		material.paletteIndex = seed.paletteIndex;
		material.flags = seed.flags;
		material.materialClass = seed.materialClass;
		material.lightingFlags = seed.lightingFlags;
		material.normalTextureIndex = seed.normalTextureIndex;
		material.metallicTextureIndex = seed.metallicTextureIndex;
		material.roughnessTextureIndex = seed.roughnessTextureIndex;
		material.sectorIndex = seed.sectorIndex;
		material.emissiveTextureIndex = seed.emissiveTextureIndex;
		material.lightLevel = seed.lightLevel;
		material.alpha = seed.alpha;
		material.roughnessHint = seed.roughnessHint;
		material.metalnessHint = seed.metalnessHint;
		std::copy(std::begin(seed.emissiveColor), std::end(seed.emissiveColor), std::begin(material.emissiveColor));
		material.emissiveIntensity = seed.emissiveIntensity;
		material.emissiveMaskScale = seed.emissiveMaskScale;
		material.emissiveMode = seed.emissiveMode;
		material.emissiveReserved = seed.emissiveReserved;
		return material;
	}

	nri_scene::MaterialLightingMetadata BuildPersistentVoxelMaterialLightingMetadata(
		const NRIPersistentVoxelMaterialLightingSeed& seed)
	{
		nri_scene::MaterialLightingMetadata metadata = {};
		metadata.texture = TexMan.GameByIndex((int)seed.textureId);
		if (metadata.texture != nullptr && !metadata.texture->isValid())
		{
			metadata.texture = nullptr;
		}
		metadata.materialKey = seed.materialKey;
		metadata.textureContentKey = seed.textureContentKey;
		metadata.glowmapContentKey = seed.glowmapContentKey;
		metadata.normalContentKey = seed.normalContentKey;
		metadata.metallicContentKey = seed.metallicContentKey;
		metadata.roughnessContentKey = seed.roughnessContentKey;
		metadata.textureId = seed.textureId;
		metadata.baseTextureId = seed.baseTextureId;
		metadata.textureIndex = seed.textureIndex;
		metadata.glowmapTextureIndex = seed.glowmapTextureIndex;
		metadata.normalTextureIndex = seed.normalTextureIndex;
		metadata.metallicTextureIndex = seed.metallicTextureIndex;
		metadata.roughnessTextureIndex = seed.roughnessTextureIndex;
		metadata.emissiveTextureIndex = seed.emissiveTextureIndex;
		metadata.paletteIndex = seed.paletteIndex;
		metadata.materialFlags = seed.materialFlags;
		metadata.lightingFlags = seed.lightingFlags;
		metadata.materialClass = seed.materialClass;
		metadata.emissiveMode = seed.emissiveMode;
		metadata.emissiveStableFrames = seed.emissiveStableFrames;
		metadata.voxelPaletteIndex = seed.voxelPaletteIndex;
		metadata.voxelPalettePolicyFlags = seed.voxelPalettePolicyFlags;
		metadata.voxelPalettePolicyApplied = seed.voxelPalettePolicyApplied;
		metadata.sourceType = (nri_scene::SurfaceSourceType)seed.sourceType;
		metadata.sectorIndex = seed.sectorIndex;
		metadata.actorIndex = seed.actorIndex;
		metadata.actorOverlayRuleCount = std::min<uint32_t>(
			seed.actorOverlayRuleCount,
			(uint32_t)std::size(metadata.actorOverlayRuleIds));
		std::copy_n(seed.actorOverlayRuleIds, metadata.actorOverlayRuleCount, metadata.actorOverlayRuleIds);
		metadata.shade = seed.shade;
		metadata.alpha = seed.alpha;
		metadata.lightLevel = seed.lightLevel;
		std::copy(std::begin(seed.averageColor), std::end(seed.averageColor), std::begin(metadata.averageColor));
		std::copy(std::begin(seed.glowColor), std::end(seed.glowColor), std::begin(metadata.glowColor));
		std::copy(std::begin(seed.emissiveColor), std::end(seed.emissiveColor), std::begin(metadata.emissiveColor));
		metadata.emissiveIntensity = seed.emissiveIntensity;
		metadata.emissiveMaskScale = seed.emissiveMaskScale;
		metadata.visibleFullbrightBoost = seed.visibleFullbrightBoost;
		return metadata;
	}
}

class NRIPersistentVoxelServiceFactory
{
public:
	static uint64_t FirstUseFrameIndex(const NRIRenderer& renderer)
	{
		return renderer.mFrameBuffer != nullptr ? renderer.mFrameBuffer->mFrameIndex : renderer.mFrameIndex;
	}

	static void ResetMaterialClosure(NRIRenderer& renderer, uint64_t buildSerial)
	{
		PersistentVoxelMaterialClosureServiceState& state = GetPersistentVoxelMaterialClosureState(renderer);
		CancelPersistentVoxelMaterialEvents(state, FirstUseFrameIndex(renderer));
		state = {};
		state.buildSerial = buildSerial;
		state.telemetry.buildSerial = buildSerial;
		state.registry.Reset(buildSerial);
	}

	static void RecordMaterialBuild(NRIRenderer& renderer)
	{
		EnsurePersistentVoxelMaterialClosureBuildSerial(renderer, renderer.mMapWorld.buildSerial, FirstUseFrameIndex(renderer));
		PersistentVoxelMaterialClosureServiceState& state = GetPersistentVoxelMaterialClosureState(renderer);
		const bool preloadPending =
			renderer.mFrameBuffer != nullptr && renderer.mFrameBuffer->IsPathTracingLevelPreloadPending();
		if (preloadPending)
		{
			state.telemetry.preloadRuleClassifications++;
		}
		else
		{
			state.telemetry.runtimeBroadMaterialBuilds++;
		}
	}

	static void BuildMaterialsTracked(
		NRIRenderer& renderer,
		nri_scene::SceneView& sceneView,
		nri_scene::MaterialBridgeData& materials,
		const char* label,
		bool clockMaterialBuild)
	{
		const bool materialVariant = label != nullptr && std::strcmp(label, "persistent_voxel_material_variant") == 0;
		if (materialVariant)
		{
			EnsurePersistentVoxelMaterialClosureBuildSerial(renderer, renderer.mMapWorld.buildSerial, FirstUseFrameIndex(renderer));
			PersistentVoxelMaterialClosureServiceState& state = GetPersistentVoxelMaterialClosureState(renderer);
			renderer.mLastPerfShellTraceStats.persistentVoxelMaterialPresentationAttempts++;
			state.telemetry.materialPresentationAttempts++;
			const size_t surfaceCount =
				sceneView.opaqueWalls.size() +
				sceneView.opaqueFlats.size() +
				sceneView.opaqueSprites.size();
			const nri_scene::SurfaceRef* surface =
				surfaceCount == 1 && sceneView.opaqueSprites.size() == 1 ? &sceneView.opaqueSprites.front() : nullptr;
			const bool textureStable =
				surface != nullptr &&
				IsPersistentVoxelMaterialPresentationTextureStable(surface->material.texture) &&
				(surface->material.emissiveSourceTexture == nullptr ||
					IsPersistentVoxelMaterialPresentationTextureStable(surface->material.emissiveSourceTexture));
			nri_material_policy::ActorMaterialPresentationPolicy policy = {};
			if (surface == nullptr ||
				surface->materialRowSpan != 1u ||
				surface->material.voxelPalettePolicy != nullptr ||
				surface->material.voxelPalettePolicyContentKey != 0 ||
				!textureStable ||
				!renderer.ResolveActorMaterialPresentationPolicy(*surface, policy))
			{
				renderer.mLastPerfShellTraceStats.persistentVoxelMaterialPresentationFailOpen++;
				state.telemetry.materialPresentationFailOpen++;
			}
			else
			{
				if (state.materialPresentationFrame != renderer.mFrameIndex)
				{
					state.materialPresentationFrame = renderer.mFrameIndex;
					state.materialPresentations.clear();
				}

				PersistentVoxelMaterialPresentationKey key = {};
				key.texture = (uintptr_t)surface->material.texture;
				key.emissiveTexture = (uintptr_t)surface->material.emissiveSourceTexture;
				key.textureId = PersistentVoxelTextureId(surface->material.texture);
				key.emissiveTextureId = PersistentVoxelTextureId(surface->material.emissiveSourceTexture);
				key.palette = surface->material.palette;
				key.shade = surface->material.shade;
				key.alphaBits = PersistentVoxelFloatBits(surface->material.alpha);
				key.materialFlags = surface->material.flags;
				key.materialRowSpan = surface->materialRowSpan;
				key.sourceType = (uint32_t)surface->provenance.sourceType;
				key.sectorIndex = surface->provenance.sectorIndex;
				key.wallIndex = surface->provenance.wallIndex;
				key.sectionIndex = surface->provenance.sectionIndex;
				key.mapChunkIndex = surface->provenance.mapChunkIndex;
				key.nextSectorIndex = surface->provenance.nextSectorIndex;
				key.drawListType = surface->provenance.drawListType;
				key.cstat = surface->provenance.cstat;
				key.provenanceMaterialFlags = surface->provenance.materialFlags;
				key.overrideBits = policy.overrideState.bits;
				key.emissiveStableFrames = policy.overrideState.emissiveStableFrames;
				key.resolvedGeneration = policy.resolvedGeneration;
				key.actorOverlayRuleCount = policy.actorOverlayRuleCount;
				std::copy_n(policy.actorOverlayRuleIds, policy.actorOverlayRuleCount, key.actorOverlayRuleIds);
				key.fullbrightBoostBits = PersistentVoxelFloatBits((float)nri_ptfullbrightboost);
				key.voxelEmissionBoostBits = PersistentVoxelFloatBits((float)nri_voxelemissionboost);

				const auto cached = state.materialPresentations.find(key);
				if (cached != state.materialPresentations.end())
				{
					materials = cached->second;
					materials.buildStats = {};
					for (auto& metadata : materials.lightMetadata)
					{
						metadata.sourceType = surface->provenance.sourceType;
						metadata.sectorIndex = surface->provenance.sectorIndex;
						metadata.actorIndex = surface->provenance.actorIndex;
						metadata.actorOverlayRuleCount = policy.actorOverlayRuleCount;
						std::fill(
							std::begin(metadata.actorOverlayRuleIds),
							std::end(metadata.actorOverlayRuleIds),
							0u);
						std::copy_n(
							policy.actorOverlayRuleIds,
							policy.actorOverlayRuleCount,
							metadata.actorOverlayRuleIds);
					}
					renderer.mLastPerfShellTraceStats.persistentVoxelMaterialPresentationHits++;
					renderer.mLastPerfShellTraceStats.persistentVoxelMaterialPresentationRows += (uint32_t)materials.materials.size();
					state.telemetry.materialPresentationHits++;
					state.telemetry.materialPresentationRows += (uint32_t)materials.materials.size();
					return;
				}

				renderer.mLastPerfShellTraceStats.persistentVoxelMaterialPresentationMisses++;
				state.telemetry.materialPresentationMisses++;
				RecordMaterialBuild(renderer);
				if (clockMaterialBuild)
				{
					Clocker materialClock(NriPTMaterialBuild);
					renderer.BuildMaterialsWithActorOverrides(sceneView, materials, label);
				}
				else
				{
					renderer.BuildMaterialsWithActorOverrides(sceneView, materials, label);
				}
				state.materialPresentations.emplace(std::move(key), materials);
				return;
			}
		}

		RecordMaterialBuild(renderer);
		if (clockMaterialBuild)
		{
			Clocker materialClock(NriPTMaterialBuild);
			renderer.BuildMaterialsWithActorOverrides(sceneView, materials, label);
			return;
		}
		renderer.BuildMaterialsWithActorOverrides(sceneView, materials, label);
	}

	static void RecordTextureClosure(
		NRIRenderer& renderer,
		const NRISceneTextureClosureResult& result)
	{
		EnsurePersistentVoxelMaterialClosureBuildSerial(renderer, renderer.mMapWorld.buildSerial, FirstUseFrameIndex(renderer));
		NRIPersistentVoxelMaterialClosureTelemetry& telemetry =
			GetPersistentVoxelMaterialClosureState(renderer).telemetry;
		telemetry.textureRequests++;
		if (result.realized)
		{
			telemetry.textureRealizations++;
			telemetry.textureRealizedBytes += result.estimatedBytes;
			telemetry.textureRealizeMs += result.realizeMs;
		}
		else if (result.reused)
		{
			telemetry.textureReuses++;
		}
		if (result.state == NRISceneTextureClosureState::Pending ||
			result.state == NRISceneTextureClosureState::Deferred)
		{
			telemetry.textureDeferred++;
		}
		else if (result.state == NRISceneTextureClosureState::Failed)
		{
			telemetry.textureFailures++;
		}
	}

	static bool PrewarmTextureTracked(
		NRIRenderer& renderer,
		const nri_scene::TextureUpload& upload,
		bool runtime,
		double* outRealizeMs = nullptr)
	{
		if (renderer.mFrameBuffer == nullptr)
		{
			return false;
		}
		NRISceneTextureClosureResult result = {};
		const bool ready = runtime ?
			renderer.mSceneTextures.EnsureRuntimeClosure(*renderer.mFrameBuffer, upload, result) :
			renderer.mSceneTextures.EnsurePreloadClosure(*renderer.mFrameBuffer, upload, result);
		RecordTextureClosure(renderer, result);
		if (outRealizeMs != nullptr)
		{
			*outRealizeMs += result.realizeMs;
		}
		return ready && result.IsReady();
	}

	static bool RegisterMaterialClosure(
		NRIRenderer& renderer,
		uint64_t buildSerial,
		uint64_t materialKey,
		uint64_t validatedSignature,
		const nri_scene::MaterialBridgeData& materials,
		NRIPersistentVoxelMaterialClosureSource source,
		NRIPersistentVoxelMaterialClosureResult& outResult)
	{
		PerfAuditScope audit(PerfAuditMetric::VoxelMaterialClosureNs);
		EnsurePersistentVoxelMaterialClosureBuildSerial(renderer, buildSerial, FirstUseFrameIndex(renderer));
		PersistentVoxelMaterialClosureServiceState& state = GetPersistentVoxelMaterialClosureState(renderer);
		NRIPersistentVoxelMaterialSeed seed = {};
		seed.materialKey = materialKey;
		seed.validatedSignature = validatedSignature;
		seed.paletteWidth = materials.paletteWidth;
		seed.paletteHeight = materials.paletteHeight;
		seed.paletteSignature = materials.paletteLookup.signature();
		if (seed.paletteSignature == 0)
		{
			seed.paletteSignature = HashPersistentVoxelClosureBytes(
				materials.paletteLookup.empty() ? nullptr : materials.paletteLookup.data(),
				materials.paletteLookup.size());
		}
		seed.materials.reserve(materials.materials.size());
		for (const nri_scene::MaterialData& material : materials.materials)
		{
			seed.materials.push_back(BuildPersistentVoxelMaterialRowSeed(material));
		}
		seed.lighting.reserve(materials.lightMetadata.size());
		for (const nri_scene::MaterialLightingMetadata& metadata : materials.lightMetadata)
		{
			seed.lighting.push_back(BuildPersistentVoxelMaterialLightingSeed(metadata));
			seed.actorSensitive =
				seed.actorSensitive || metadata.actorIndex >= 0 || metadata.actorOverlayRuleCount != 0;
		}

		if (renderer.mFrameBuffer == nullptr)
		{
			outResult = BuildNRIPersistentVoxelMaterialClosureResult(seed);
			outResult.state = NRIPersistentVoxelMaterialClosureState::Failed;
			return false;
		}
		seed.textures.reserve(materials.textures.size());
		for (uint32_t textureIndex = 0; textureIndex < materials.textures.size(); ++textureIndex)
		{
			const nri_scene::TextureUpload& upload = materials.textures[textureIndex];
			NRISceneTextureClosureResult textureResult = {};
			const bool runtimeClosure =
				source == NRIPersistentVoxelMaterialClosureSource::RuntimeUnknown &&
				!renderer.mFrameBuffer->IsPathTracingLevelPreloadPending();
			if (runtimeClosure)
			{
				renderer.mSceneTextures.EnsureRuntimeClosure(*renderer.mFrameBuffer, upload, textureResult);
			}
			else
			{
				renderer.mSceneTextures.EnsurePreloadClosure(*renderer.mFrameBuffer, upload, textureResult);
			}
			RecordTextureClosure(renderer, textureResult);
			NRIPersistentVoxelTextureDependency dependency = {};
			dependency.key = upload.key;
			dependency.estimatedBytes = textureResult.estimatedBytes;
			dependency.materialTextureIndex = textureIndex;
			dependency.residencyIndex = textureResult.residencyIndex;
			dependency.width = upload.width;
			dependency.height = upload.height;
			dependency.state = ConvertPersistentVoxelTextureClosureState(textureResult.state);
			dependency.failure = ConvertPersistentVoxelTextureClosureFailure(textureResult.failure);
			dependency.indexed = upload.indexed;
			dependency.descriptorReady = textureResult.descriptorReady;
			seed.textures.push_back(dependency);
		}

		seed.ruleResultId = HashNRIPersistentVoxelMaterialRuleResult(seed);
		seed.payloadSignature = HashNRIPersistentVoxelMaterialSeed(seed);
		if (!materials.paletteLookup.empty() && seed.paletteSignature != 0 &&
			state.palettes.find(seed.paletteSignature) == state.palettes.end())
		{
			PersistentVoxelPalettePayload& palette = state.palettes[seed.paletteSignature];
			palette.width = materials.paletteWidth;
			palette.height = materials.paletteHeight;
			palette.bytes = materials.paletteLookup;
		}
		const bool ready = state.registry.Register(std::move(seed), outResult);
		NotePersistentVoxelMaterialRegistration(
			state,
			FirstUseFrameIndex(renderer),
			renderer.GetCurrentQueuedFrameIndex(),
			materialKey,
			validatedSignature,
			materials,
			source,
			outResult);
		if (source == NRIPersistentVoxelMaterialClosureSource::PreloadKnown)
		{
			state.telemetry.preloadSeeds++;
			if (outResult.actorSensitive)
			{
				state.telemetry.preloadActorSensitiveSeeds++;
			}
			if (outResult.state == NRIPersistentVoxelMaterialClosureState::Ready)
			{
				state.telemetry.preloadSeedsReady++;
			}
			else if (outResult.state == NRIPersistentVoxelMaterialClosureState::Failed)
			{
				state.telemetry.preloadSeedsFailed++;
			}
			else
			{
				state.telemetry.preloadSeedsDeferred++;
			}
			if (outResult.reusedSeed)
			{
				state.telemetry.preloadSeedReuses++;
			}
		}
		return ready;
	}

	static bool TryReuseMaterialClosure(
		NRIRenderer& renderer,
		uint64_t buildSerial,
		uint64_t materialKey,
		uint64_t validatedSignature,
		NRIPersistentVoxelMaterialClosureSource source,
		nri_scene::MaterialBridgeData& outMaterials,
		NRIPersistentVoxelMaterialClosureResult& outResult)
	{
		PerfAuditScope audit(PerfAuditMetric::VoxelMaterialClosureNs);
		EnsurePersistentVoxelMaterialClosureBuildSerial(renderer, buildSerial, FirstUseFrameIndex(renderer));
		PersistentVoxelMaterialClosureServiceState& state = GetPersistentVoxelMaterialClosureState(renderer);
		const NRIPersistentVoxelMaterialSeed* seed =
			state.registry.Find(buildSerial, materialKey, validatedSignature, outResult);
		if (seed == nullptr)
		{
			return false;
		}
		PerfAuditAdd(PerfAuditMetric::VoxelMaterialClosureCopies);
		PerfAuditAdd(PerfAuditMetric::VoxelMaterialClosureRowsCopied, seed->materials.size());
		PerfAuditAdd(PerfAuditMetric::VoxelMaterialClosureBytesCopied,
			seed->materials.size() * sizeof(NRIPersistentVoxelMaterialRowSeed) +
			seed->lighting.size() * sizeof(NRIPersistentVoxelMaterialLightingSeed) +
			seed->textures.size() * sizeof(NRIPersistentVoxelTextureDependency));
		NRIPersistentVoxelMaterialSeed refreshedSeed = *seed;

		for (size_t textureIndex = 0; textureIndex < refreshedSeed.textures.size(); ++textureIndex)
		{
			NRIPersistentVoxelTextureDependency& dependency = refreshedSeed.textures[textureIndex];
			if (dependency.state == NRIPersistentVoxelTextureClosureState::NotRequired)
			{
				continue;
			}
			NRISceneTextureClosureResult textureResult = {};
			const bool runtimeClosure =
				source == NRIPersistentVoxelMaterialClosureSource::RuntimeUnknown &&
				renderer.mFrameBuffer != nullptr;
			const bool textureReady = runtimeClosure ?
				renderer.mSceneTextures.QueryRuntimeClosure(*renderer.mFrameBuffer, dependency.key, textureResult) :
				renderer.mSceneTextures.QueryPreloadClosure(dependency.key, textureResult);
			dependency.state = ConvertPersistentVoxelTextureClosureState(textureResult.state);
			dependency.failure = ConvertPersistentVoxelTextureClosureFailure(textureResult.failure);
			dependency.residencyIndex = textureResult.residencyIndex;
			dependency.descriptorReady = textureResult.descriptorReady;
			state.telemetry.textureRequests++;
			if (!textureReady)
			{
				if (textureResult.state == NRISceneTextureClosureState::Pending)
				{
					continue;
				}
				outResult = BuildNRIPersistentVoxelMaterialClosureResult(refreshedSeed, true);
				FailPersistentVoxelMaterialPayloadEvents(
					state, FirstUseFrameIndex(renderer), refreshedSeed.payloadSignature);
				state.registry.Invalidate(materialKey, validatedSignature);
				state.telemetry.textureFailures++;
				return false;
			}
			state.telemetry.textureReuses++;
		}
		outResult = BuildNRIPersistentVoxelMaterialClosureResult(refreshedSeed, true);
		if (outResult.state != NRIPersistentVoxelMaterialClosureState::Ready)
		{
			return false;
		}
		NRIPersistentVoxelMaterialClosureResult promotedResult = {};
		if (!state.registry.Register(refreshedSeed, promotedResult))
		{
			outResult = promotedResult;
			return false;
		}
		outResult = promotedResult;
		EndPersistentVoxelMaterialEvent(
			state,
			FirstUseFrameIndex(renderer),
			materialKey,
			validatedSignature,
			PerfCompactFirstUseState::Ready);

		PerfAuditAdd(PerfAuditMetric::VoxelMaterialClosureRowsBuilt, refreshedSeed.materials.size());
		outMaterials = {};
		outMaterials.materials.reserve(refreshedSeed.materials.size());
		for (const NRIPersistentVoxelMaterialRowSeed& material : refreshedSeed.materials)
		{
			outMaterials.materials.push_back(BuildPersistentVoxelMaterialData(material));
		}
		outMaterials.lightMetadata.reserve(refreshedSeed.lighting.size());
		for (const NRIPersistentVoxelMaterialLightingSeed& metadata : refreshedSeed.lighting)
		{
			outMaterials.lightMetadata.push_back(BuildPersistentVoxelMaterialLightingMetadata(metadata));
		}
		outMaterials.textures.resize(refreshedSeed.textures.size());
		for (const NRIPersistentVoxelTextureDependency& dependency : refreshedSeed.textures)
		{
			if (dependency.materialTextureIndex >= outMaterials.textures.size())
			{
				outMaterials.textures.resize((size_t)dependency.materialTextureIndex + 1u);
			}
			nri_scene::TextureUpload& upload = outMaterials.textures[dependency.materialTextureIndex];
			upload.key = dependency.key;
			upload.width = dependency.width;
			upload.height = dependency.height;
			upload.indexed = dependency.indexed;
		}
		const auto palette = state.palettes.find(refreshedSeed.paletteSignature);
		if (palette != state.palettes.end())
		{
			outMaterials.paletteWidth = palette->second.width;
			outMaterials.paletteHeight = palette->second.height;
			outMaterials.paletteLookup = palette->second.bytes;
		}
		else
		{
			outMaterials.paletteWidth = refreshedSeed.paletteWidth;
			outMaterials.paletteHeight = refreshedSeed.paletteHeight;
		}

		if (source == NRIPersistentVoxelMaterialClosureSource::PreloadKnown)
		{
			state.telemetry.preloadSeedReuses++;
		}
		else
		{
			state.telemetry.runtimeSeedReuses++;
		}
		return true;
	}

	static NRIPersistentVoxelMaterialClosureTelemetry GetMaterialClosureTelemetry(NRIRenderer& renderer)
	{
		PersistentVoxelMaterialClosureServiceState& state = GetPersistentVoxelMaterialClosureState(renderer);
		state.telemetry.registry = state.registry.Stats();
		return state.telemetry;
	}

	static NRIPersistentVoxelMaterialClosureServices BuildMaterialClosureServices(NRIRenderer& renderer)
	{
		NRIPersistentVoxelMaterialClosureServices services = {};
		services.user = &renderer;
		services.registerClosure = [](
			void* user,
			uint64_t buildSerial,
			uint64_t materialKey,
			uint64_t validatedSignature,
			const nri_scene::MaterialBridgeData& materials,
			NRIPersistentVoxelMaterialClosureSource source,
			NRIPersistentVoxelMaterialClosureResult& outResult) -> bool
		{
			return RegisterMaterialClosure(
				*static_cast<NRIRenderer*>(user),
				buildSerial,
				materialKey,
				validatedSignature,
				materials,
				source,
				outResult);
		};
		services.tryReuse = [](
			void* user,
			uint64_t buildSerial,
			uint64_t materialKey,
			uint64_t validatedSignature,
			NRIPersistentVoxelMaterialClosureSource source,
			nri_scene::MaterialBridgeData& outMaterials,
			NRIPersistentVoxelMaterialClosureResult& outResult) -> bool
		{
			return TryReuseMaterialClosure(
				*static_cast<NRIRenderer*>(user),
				buildSerial,
				materialKey,
				validatedSignature,
				source,
				outMaterials,
				outResult);
		};
		return services;
	}

	static NRIPersistentVoxelResetServices BuildResetServices(NRIRenderer& renderer)
	{
		NRIPersistentVoxelResetServices services = {};
		services.user = &renderer;
		services.retireBuffer = [](void* user, NRIBufferResource& resource)
		{
			static_cast<NRIRenderer*>(user)->RetireResidentBufferResource(resource);
		};
		services.retireAccelerationStructure = [](void* user, NRIAccelerationStructureResource& resource)
		{
			static_cast<NRIRenderer*>(user)->RetireResidentAccelerationStructure(resource);
		};
		services.invalidateSceneDataDescriptors = [](void* user)
		{
			static_cast<NRIRenderer*>(user)->SetCurrentSceneDataDescriptorsInitialized(false);
		};
		services.retireSchedulerReservation = [](void* user, NRIPersistentVoxelSchedulerRetirement ticket)
		{ static_cast<NRIRenderer*>(user)->RetirePersistentVoxelSchedulerReservation(ticket); };
		services.retireGeometryRange = [](void* user, NRIPersistentVoxelGeometryRangeHandle range)
		{ static_cast<NRIRenderer*>(user)->RetirePersistentVoxelGeometryRange(range); };
		services.cacheRetirementAllowed = [](void* user)
		{
			const auto& owner = *static_cast<NRIRenderer*>(user);
			// Private buffer/AS retirement needs the same real fence owner as
			// range retirement. The waited level transition overrides this gate.
			if (!owner.mFrameBuffer || !owner.mFrameBuffer->mCommandBuffer ||
				owner.mResidentUploadScratchFrames.empty()) return false;
			const auto stage = owner.mPersistentVoxelBlasCompaction.stage;
			return stage != NRIRenderer::PersistentVoxelBlasCompactionState::Stage::QueryPending &&
				stage != NRIRenderer::PersistentVoxelBlasCompactionState::Stage::CopyPending;
		};
        services.allocationBudget = [](void* user, uint64_t& usage, uint64_t& budget)
        {
            const auto sample = static_cast<NRIRenderer*>(user)->GetPersistentVoxelBudgetSnapshot(true);
            usage = sample.usageBytes; budget = sample.budgetBytes;
        };
        services.forecastFamilyProvider = [](void* user, FVoxelModel* model, uint64_t& source, uint64_t& workspace, bool queueMissingSource)
        {
            NRIVoxelComputeProviderForecast forecast;
            const auto result = ForecastNRIVoxelComputeProviderAllocations(
                static_cast<NRIRenderer*>(user)->BuildResourceContext(), model, forecast, queueMissingSource);
            source = forecast.reservation.rawSourceBytes;
            workspace = forecast.bytes - source;
            return result == NRIPersistentVoxelAllocationResult::Ready;
        };
		services.retireMaterialRange = [](void* user, NRIPersistentVoxelMaterialRangeHandle range)
		{ static_cast<NRIRenderer*>(user)->RetirePersistentVoxelMaterialRange(range); };
		return services;
	}

	static NRIPersistentVoxelAdmissionServices BuildAdmissionServices(NRIRenderer& renderer)
	{
		NRIPersistentVoxelAdmissionServices services = {};
		services.user = &renderer;
		services.prepareGeometryAllocation = [](void* user, PersistentVoxelMeshVariantResource& mesh,
			NRIBufferResource* scratch, uint32_t vertices, uint32_t indices, uint32_t primitives, bool privateInputs, const NRIVoxelGeometryAdmissionIntent& intent)
		{ return static_cast<NRIRenderer*>(user)->PreparePersistentVoxelGeometryAllocation(mesh, scratch, vertices, indices, primitives, privateInputs, intent); };
		services.retireSchedulerReservation = [](void* user, NRIPersistentVoxelSchedulerRetirement ticket)
		{ static_cast<NRIRenderer*>(user)->RetirePersistentVoxelSchedulerReservation(ticket); };
		services.retireGeometryRange = [](void* user, NRIPersistentVoxelGeometryRangeHandle range)
		{ static_cast<NRIRenderer*>(user)->RetirePersistentVoxelGeometryRange(range); };
		services.materialClosure = BuildMaterialClosureServices(renderer);
		services.admitVariantResource = [](
			void* user,
			PersistentVoxelAdmissionEntry& entry,
			uint64_t byteBudget,
			uint32_t& blasBudget,
			uint64_t& outUploadBytes,
			bool& outReusedMesh,
			bool& outReusedMaterial,
			bool& outInProgress,
			bool isolateBlasBuild,
			bool runtimePump,
			const char*& outFailureReason,
			PersistentVoxelAdmissionStats* outStats) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			return renderer->mPersistentVoxels.AdmitVariantResource(
				entry,
				byteBudget,
				blasBudget,
				outUploadBytes,
				outReusedMesh,
				outReusedMaterial,
				outInProgress,
				isolateBlasBuild,
				runtimePump,
				outFailureReason,
				outStats,
				renderer->mFrameIndex,
				(int)nri_ptloadingtrace,
				(bool)nri_voxelstats,
				BuildAdmissionServices(*renderer));
		};
		services.submitWaitAndRestart = [](void* user, const char* reason) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			if (renderer->mFrameBuffer == nullptr || !renderer->mFrameBuffer->SubmitWaitAndRestartCommandList(reason))
			{
				return false;
			}
			renderer->ResetResidentUploadScratchFrame(reason);
			return true;
		};
		services.isSubmitBudgetHit = [](void* user) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			return renderer->mFrameBuffer != nullptr && renderer->mFrameBuffer->IsPreloadSubmitBudgetHit();
		};
		services.getRecordingCommandFenceValue = [](void* user) -> uint64_t
		{
			return static_cast<NRIRenderer*>(user)->GetRecordingCommandFenceValue();
		};
		services.isCommandFenceValueComplete = [](void* user, uint64_t fenceValue) -> bool
		{
			return static_cast<NRIRenderer*>(user)->IsCommandFenceValueComplete(fenceValue);
		};
		services.retireBuffer = [](void* user, NRIBufferResource& resource)
		{
			static_cast<NRIRenderer*>(user)->RetireResidentBufferResource(resource);
		};
		services.retireAccelerationStructure = [](void* user, NRIAccelerationStructureResource& resource)
		{
			static_cast<NRIRenderer*>(user)->RetireResidentAccelerationStructure(resource);
		};
		services.buildMaterials = [](void* user, nri_scene::SceneView& sceneView, nri_scene::MaterialBridgeData& materials, const char* label)
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			BuildMaterialsTracked(renderer, sceneView, materials, label, true);
		};
		services.prewarmTexture = [](void* user, const nri_scene::TextureUpload& upload) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			return PrewarmTextureTracked(renderer, upload, !renderer.mPersistentVoxels.loadingWarmupActive);
		};
		services.assignGeometryPortalIndices = [](void* user, nri_scene::GeometryData& geometry)
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			AssignGeometryPortalIndices(renderer->mMapWorld, geometry);
		};
		services.createStructuredBufferNoUpload = [](void* user, NRIBufferResource& resource, uint64_t size, uint32_t stride, nri::BufferUsageBits usage) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			if (renderer->mFrameBuffer == nullptr ||
				!renderer->CreateBufferWithoutViewAtLocation(resource, size, stride, usage, nri::MemoryLocation::DEVICE))
			{
				return false;
			}
			nri::BufferViewDesc viewDesc = {};
			viewDesc.buffer = resource.buffer;
			viewDesc.type = nri::BufferView::STRUCTURED_BUFFER;
			viewDesc.offset = 0;
			viewDesc.size = nri::WHOLE_SIZE;
			viewDesc.structureStride = stride;
			if (renderer->mFrameBuffer->mCore.CreateBufferView(viewDesc, resource.shaderView) != nri::Result::SUCCESS)
			{
				renderer->DestroyBufferResource(resource);
				return false;
			}
			resource.usedSize = size;
			return true;
		};
		services.ensureSharedQuadIndexBuffer = [](void* user, uint32_t requiredIndexCount) -> bool
		{
			return static_cast<NRIRenderer*>(user)->EnsurePersistentVoxelSharedQuadIndexBuffer(requiredIndexCount);
		};
		services.ensureArenaBuffer = [](void* user, NRIBufferResource& resource, uint64_t requiredSize, uint32_t stride, nri::BufferUsageBits usage, nri::AccessStage after) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			const bool recordsCopy = PersistentVoxelArenaCopyRequired(
				resource,
				requiredSize,
				stride,
				usage,
				renderer.mFrameBuffer != nullptr && renderer.mFrameBuffer->HasCurrentCommandBuffer());
			NRIScopedGpuTiming admissionGpuTiming(recordsCopy ? renderer.mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelAdmission);
			NRIScopedGpuTiming arenaCopyGpuTiming(
				recordsCopy ? renderer.mFrameBuffer : nullptr,
				NRIGpuTimingScope::VoxelArenaCopy);
			const uint64_t oldBytes = resource.memorySize;
			const uint64_t oldUsed = resource.usedSize;
			const auto oldBuffer = resource.buffer;
			const bool ready = renderer.EnsureResidentArenaBuffer(resource, requiredSize, stride, usage, after);
			if (ready && resource.buffer != oldBuffer)
			{
				PerfAuditAdd(PerfAuditMetric::VoxelGeometryArenaGrowths);
				PerfAuditAdd(PerfAuditMetric::VoxelGeometryArenaOldBytes, oldBytes);
				PerfAuditAdd(PerfAuditMetric::VoxelGeometryArenaNewBytes, resource.memorySize);
				PerfAuditSet(PerfAuditMetric::VoxelGeometryArenaOverlapBytes, oldBytes + resource.memorySize);
				if (recordsCopy) PerfAuditAdd(PerfAuditMetric::VoxelArenaCopyBytes, std::min(oldUsed, resource.size));
			}
			return ready;
		};
		services.stageBufferCopyRange = [](void* user, NRIBufferResource& resource, uint64_t byteOffset, const void* data, uint64_t size, nri::AccessStage after, int uploadKind) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			const bool recordsUpload = resource.buffer != nullptr && data != nullptr && size != 0;
			NRIScopedGpuTiming admissionGpuTiming(recordsUpload ? renderer.mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelAdmission);
			NRIScopedGpuTiming uploadGpuTiming(recordsUpload ? renderer.mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelUpload);
			return renderer.StageResidentBufferCopyRange(resource, byteOffset, data, size, after, uploadKind);
		};
		services.noteBufferUpload = [](void* user, int uploadKind, uint64_t size, const char* reason)
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			SceneBufferDebugStats* stats =
				uploadKind == ResidentUploadKind_Index ? &renderer->mIndexBufferStats :
				(uploadKind == ResidentUploadKind_Primitive ? &renderer->mPrimitiveBufferStats : &renderer->mVertexBufferStats);
			renderer->NotePerfBufferUpload(stats, size, false, reason, uploadKind);
		};
		services.buildBottomLevel = [](
			void* user,
			const NRIBufferResource& vertexBuffer,
			const NRIBufferResource& indexBuffer,
			uint32_t vertexOffset,
			uint32_t vertexCount,
			uint32_t indexOffset,
			uint32_t indexCount,
			uint32_t primitiveCount,
			NRIAccelerationStructureResource& outAccelerationStructure,
			NRIBufferResource* buildScratchBuffer) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			NRIScopedGpuTiming admissionGpuTiming(renderer->mFrameBuffer, NRIGpuTimingScope::VoxelAdmission);
			NRIScopedGpuTiming blasGpuTiming(renderer->mFrameBuffer, NRIGpuTimingScope::VoxelBlas);
			if (outAccelerationStructure.accelerationStructure && outAccelerationStructure.buildTypeValid &&
				!outAccelerationStructure.buildVertexBuffer && !outAccelerationStructure.buildIndexBuffer)
				return renderer->BuildPreparedPersistentVoxelBottomLevel(vertexBuffer, indexBuffer,
					vertexOffset, vertexCount, indexOffset, indexCount, primitiveCount, outAccelerationStructure, buildScratchBuffer);
			renderer->mFrameBuffer->mCore.CmdBeginAnnotation(
				*renderer->mFrameBuffer->mCommandBuffer,
				"Raze.Voxel.DirectBLAS.Build",
				nri::BGRA_UNUSED);
			const bool result = renderer->BuildBottomLevelAccelerationStructure(
				vertexBuffer,
				indexBuffer,
				vertexOffset,
				vertexCount,
				indexOffset,
				indexCount,
				primitiveCount,
				outAccelerationStructure,
				false,
				buildScratchBuffer,
				GetPersistentVoxelBlasBuildFlags());
			renderer->mFrameBuffer->mCore.CmdEndAnnotation(*renderer->mFrameBuffer->mCommandBuffer);
			return result;
		};
		services.barrierBuildInputs = [](void* user, const NRIBufferResource& vertexBuffer, const NRIBufferResource& indexBuffer) -> bool
		{
			return BarrierBuildInputs(static_cast<NRIRenderer&>(*static_cast<NRIRenderer*>(user)), vertexBuffer, indexBuffer);
		};
		services.barrierComputeToBuildInputs = [](void* user, const NRIBufferResource& vertexBuffer, const NRIBufferResource& indexBuffer) -> bool
		{
			return BarrierComputeToBuildInputs(static_cast<NRIRenderer&>(*static_cast<NRIRenderer*>(user)), vertexBuffer, indexBuffer);
		};
		return services;
	}

	static NRIPersistentVoxelAccelerationServices BuildAccelerationServices(NRIRenderer& renderer)
	{
		NRIPersistentVoxelAccelerationServices services = {};
		services.user = &renderer;
		services.buildBottomLevel = [](
			void* user,
			const NRIBufferResource& vertexBuffer,
			const NRIBufferResource& indexBuffer,
			uint32_t vertexOffset,
			uint32_t vertexCount,
			uint32_t indexOffset,
			uint32_t indexCount,
			uint32_t primitiveCount,
			NRIAccelerationStructureResource& outAccelerationStructure) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			NRIScopedGpuTiming admissionGpuTiming(renderer.mFrameBuffer, NRIGpuTimingScope::VoxelAdmission);
			NRIScopedGpuTiming blasGpuTiming(renderer.mFrameBuffer, NRIGpuTimingScope::VoxelBlas);
			if (outAccelerationStructure.accelerationStructure && outAccelerationStructure.buildTypeValid &&
				!outAccelerationStructure.buildVertexBuffer && !outAccelerationStructure.buildIndexBuffer)
				return renderer.BuildPreparedPersistentVoxelBottomLevel(vertexBuffer, indexBuffer,
					vertexOffset, vertexCount, indexOffset, indexCount, primitiveCount, outAccelerationStructure, nullptr);
			return renderer.BuildBottomLevelAccelerationStructure(
				vertexBuffer,
				indexBuffer,
				vertexOffset,
				vertexCount,
				indexOffset,
				indexCount,
				primitiveCount,
				outAccelerationStructure,
				false,
				nullptr,
				GetPersistentVoxelBlasBuildFlags());
		};
		services.barrierBuildInputs = [](void* user, const NRIBufferResource& vertexBuffer, const NRIBufferResource& indexBuffer) -> bool
		{
			return BarrierBuildInputs(static_cast<NRIRenderer&>(*static_cast<NRIRenderer*>(user)), vertexBuffer, indexBuffer);
		};
		services.ensureStructuredBuffer = [](void* user, NRIBufferResource& resource, const void* data, uint64_t size, uint32_t stride, nri::BufferUsageBits usage, nri::AccessStage after, const char* reason, int uploadKind) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			SceneBufferDebugStats* stats = uploadKind == ResidentUploadKind_Index ?
				&renderer.mIndexBufferStats : &renderer.mVertexBufferStats;
			return renderer.EnsureResidentStructuredBuffer(resource, *stats, data, size, stride, usage, after, reason, uploadKind);
		};
		return services;
	}

	static bool PreloadResources(NRIRenderer& renderer)
	{
		EnsurePersistentVoxelMaterialClosureBuildSerial(renderer, renderer.mMapWorld.buildSerial, FirstUseFrameIndex(renderer));
		std::vector<nri_scene::PrecachedVoxelVariantView> variants;
		std::vector<nri_scene::PrecachedVoxelRawManifestView> rawVariants;
		nri_scene::PrecachedVoxelRawManifestStats rawManifestStats = {};
		std::vector<nri_scene::PersistentVoxelCacheEntryView> cacheEntries;
		const bool gpuLoadingEnabled = (bool)nri_ptloadingvoxelgpu;
		bool hasCacheEntries = false;
		nri_scene::PreloadLiveActorVoxelRawSources();
		const NRIVoxelComputePreloadSettings computePreloadSettings = BuildNRIVoxelComputePreloadSettingsFromCVars();
		const bool computePreloadPlanningEnabled =
			computePreloadSettings.enabled || computePreloadSettings.traceLevel >= 1 || (int)nri_ptloadingtrace >= 1;
		if (computePreloadPlanningEnabled)
		{
			nri_scene::BuildPrecachedVoxelRawManifestViews(rawVariants, &rawManifestStats);
		}
		if (gpuLoadingEnabled)
		{
			nri_scene::BuildPrecachedVoxelVariantViews(variants);
			hasCacheEntries = nri_scene::BuildPersistentVoxelCacheEntries(cacheEntries);
		}
		if ((bool)nri_ptenemystablerepresentation)
		{
			const auto memory = renderer.GetMemoryTelemetry();
			const auto adapter = renderer.mFrameBuffer != nullptr ?
				renderer.mFrameBuffer->GetAdapterMemoryTelemetry() : NRIAdapterMemoryTelemetry{};
			SelectNRIVoxelComputePreloadForBudget(variants, rawVariants, computePreloadSettings,
				renderer.mMapWorld.buildSerial, std::max(memory.totalTrackedBytes, adapter.localUsageBytes), adapter.localBudgetBytes);
		}

		struct ComputePreloadTimeline
		{
			uint64_t buildSerial = 0;
			uint32_t maxRawVariants = 0;
			uint32_t maxLegacyVariants = 0;
		};
		static ComputePreloadTimeline sComputePreloadTimeline = {};
		const bool newTimeline = sComputePreloadTimeline.buildSerial != renderer.mMapWorld.buildSerial;
		if (newTimeline)
		{
			sComputePreloadTimeline = {};
			sComputePreloadTimeline.buildSerial = renderer.mMapWorld.buildSerial;
		}
		const bool improvedTimeline =
			(uint32_t)rawVariants.size() > sComputePreloadTimeline.maxRawVariants ||
			(uint32_t)variants.size() > sComputePreloadTimeline.maxLegacyVariants;
		const bool shouldPlanComputePreload =
			computePreloadPlanningEnabled &&
			(newTimeline || improvedTimeline || computePreloadSettings.traceLevel >= 2);
		NRIVoxelComputePreloadStats computePreloadStats = GetLastNRIVoxelComputePreloadStats();
		if (shouldPlanComputePreload)
		{
			const char* timelineStage = newTimeline ? "first" : (improvedTimeline ? "max" : "progress");
			const NRIRenderer::MemoryTelemetry memoryTelemetry = renderer.GetMemoryTelemetry();
			const NRIAdapterMemoryTelemetry adapterMemory = renderer.mFrameBuffer != nullptr ?
				renderer.mFrameBuffer->GetAdapterMemoryTelemetry() : NRIAdapterMemoryTelemetry{};
			computePreloadStats = PlanNRIVoxelComputePreload(
				variants,
				rawVariants,
				rawManifestStats,
				renderer.mPersistentVoxels,
				computePreloadSettings,
				renderer.mMapWorld.level != nullptr ? renderer.mMapWorld.level->labelName.GetChars() : nullptr,
				renderer.mMapWorld.buildSerial,
				renderer.mFrameIndex,
				timelineStage,
				std::max(memoryTelemetry.totalTrackedBytes, adapterMemory.localUsageBytes),
				adapterMemory.localBudgetBytes);
			sComputePreloadTimeline.maxRawVariants = std::max(sComputePreloadTimeline.maxRawVariants, (uint32_t)rawVariants.size());
			sComputePreloadTimeline.maxLegacyVariants = std::max(sComputePreloadTimeline.maxLegacyVariants, (uint32_t)variants.size());
			if (newTimeline && computePreloadSettings.enabled && !computePreloadSettings.dryRun &&
				!computePreloadStats.memoryGuardHit && !rawVariants.empty())
			{
				// Keep static/world correction and the live-budget selection together.
				// Allocate geometry and resolve its materials on the next loading tick.
				renderer.mPersistentVoxels.preloadPending = true;
				if ((int)nri_ptloadingtrace >= 1)
					Printf("NRI PT loading progress: phase=voxel-plan map_build=%llu bindings=%u\n",
						(unsigned long long)renderer.mMapWorld.buildSerial, (uint32_t)rawVariants.size());
				return false;
			}
		}
		if (computePreloadSettings.enabled && !computePreloadSettings.dryRun && !computePreloadStats.memoryGuardHit)
		{
			if (renderer.mPersistentVoxels.blasPolicyTraceBuildSerial != renderer.mMapWorld.buildSerial &&
				((int)nri_ptloadingtrace >= 1 || (int)nri_ptvoxelcomputetrace > 0))
			{
				renderer.mPersistentVoxels.blasPolicyTraceBuildSerial = renderer.mMapWorld.buildSerial;
				Printf("PERF pt voxel blas policy NRI: build_serial=%llu policy=%d compact=%d strict=%d flags=%u\n",
					(unsigned long long)renderer.mMapWorld.buildSerial,
					std::clamp((int)nri_ptvoxelblaspolicy, 0, 3),
					(bool)nri_ptvoxelblascompact ? 1 : 0,
					computePreloadSettings.strict ? 1 : 0,
					(uint32_t)GetPersistentVoxelBlasBuildFlags());
			}
			std::vector<nri_scene::PrecachedVoxelVariantView> directPreloadVariants;
			BuildNRIVoxelComputePreloadDirectVariants(rawVariants, computePreloadSettings, directPreloadVariants);
			if ((bool)nri_ptvoxelarenapresize)
			{
				renderer.PreSizePersistentVoxelGeometryArenas(computePreloadStats, computePreloadSettings, directPreloadVariants);
			}
			if (!directPreloadVariants.empty())
			{
				if ((int)nri_ptloadingtrace >= 1 || computePreloadSettings.traceLevel >= 1 || (int)nri_ptvoxelcomputetrace >= 1)
				{
					Printf("NRI PT voxel compute preload: event=admit-source level=%s build_serial=%llu frame=%u direct_variants=%u legacy_variants=%u dry_run=0\n",
						renderer.mMapWorld.level != nullptr ? renderer.mMapWorld.level->labelName.GetChars() : "unknown",
						(unsigned long long)renderer.mMapWorld.buildSerial,
						renderer.mFrameIndex,
						(uint32_t)directPreloadVariants.size(),
						(uint32_t)variants.size());
				}
				std::vector<nri_scene::PrecachedVoxelVariantView> mergedVariants;
				mergedVariants.reserve(directPreloadVariants.size() + variants.size());
				mergedVariants.insert(mergedVariants.end(), directPreloadVariants.begin(), directPreloadVariants.end());
				mergedVariants.insert(mergedVariants.end(), variants.begin(), variants.end());
				variants = std::move(mergedVariants);
			}
		}
		else if (computePreloadSettings.enabled && !computePreloadSettings.dryRun && computePreloadStats.memoryGuardHit)
		{
			if ((int)nri_ptloadingtrace >= 1 || computePreloadSettings.traceLevel >= 1)
			{
				Printf("NRI PT voxel compute preload: event=memory-guard result=abort level=%s build_serial=%llu estimated_peak_total_bytes=%llu local_budget_bytes=%llu minimum_reserve_bytes=%llu\n",
					renderer.mMapWorld.level != nullptr ? renderer.mMapWorld.level->labelName.GetChars() : "unknown",
					(unsigned long long)renderer.mMapWorld.buildSerial,
					(unsigned long long)computePreloadStats.estimatedPeakTotalBytes,
					(unsigned long long)computePreloadStats.localMemoryBudgetBytes,
					(unsigned long long)computePreloadStats.minimumLocalMemoryReserveBytes);
			}
			variants.clear();
			cacheEntries.clear();
			hasCacheEntries = false;
		}

		const NRIPersistentVoxelSettings persistentVoxelSettings = BuildNRIPersistentVoxelSettingsFromCVars();
		if (gpuLoadingEnabled)
		{
			renderer.ResetResidentUploadScratchFrame("voxel-preload-start");
		}
		NRIPersistentVoxelPreloadServices preloadServices = {};
		preloadServices.user = &renderer;
		preloadServices.materialClosure = BuildMaterialClosureServices(renderer);
		preloadServices.pumpAdmissionQueue = [](void* user, const char* phase) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			const NRIPersistentVoxelSettings settings = BuildNRIPersistentVoxelSettingsFromCVars();
			const auto residencyBudget = renderer->GetPersistentVoxelBudgetSnapshot();
			return renderer->mPersistentVoxels.PumpAdmissionQueue(
				phase,
				renderer->mMapWorld.buildSerial,
				renderer->mFrameIndex,
				settings,
				residencyBudget.usageBytes,
				residencyBudget.budgetBytes,
				(int)nri_ptloadingtrace,
				(bool)nri_voxelstats,
				BuildResetServices(*renderer),
				BuildAdmissionServices(*renderer));
		};
		preloadServices.pumpComputeJobs = [](void* user, uint32_t frameIndex) -> void
		{
			DispatchNRIVoxelComputeMeshingDiagnostics(*static_cast<NRIRenderer*>(user), frameIndex);
		};
		preloadServices.ensureBatch = [](void* user, NRIPersistentVoxelBatchStats* outStats) -> bool
		{
			return EnsureBatch(static_cast<NRIRenderer&>(*static_cast<NRIRenderer*>(user)), outStats);
		};
		preloadServices.warmSharedBlas = [](void* user, const std::vector<nri_scene::PrecachedVoxelVariantView>& variants, uint32_t frameIndex) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			if (renderer.mPersistentVoxels.HasRenderableOverlay())
			{
				NRIPersistentVoxelAccelerationBuildStats batchAccelerationStats = {};
				if (!renderer.mPersistentVoxels.BuildAccelerationStructures(
						frameIndex,
						BuildNRIPersistentVoxelSettingsFromCVars(),
						(bool)nri_voxelstats,
						BuildResetServices(renderer),
						BuildAccelerationServices(renderer),
						batchAccelerationStats))
				{
					return false;
				}
				if ((int)nri_ptloadingtrace >= 1)
				{
					Printf("NRI PT loading voxel acceleration: event=warmup active_actors=%u calls=%u builds=%u unique_mesh_builds=%u\n",
						batchAccelerationStats.instances,
						batchAccelerationStats.calls,
						batchAccelerationStats.builds,
						batchAccelerationStats.uniqueMeshBuilds);
				}
			}
			return renderer.mPersistentVoxels.WarmSharedBlasForLoading(
				variants,
				frameIndex,
				BuildNRIPersistentVoxelSettingsFromCVars(),
				(int)nri_ptloadingtrace,
				(bool)nri_voxelstats,
				BuildResetServices(renderer),
				BuildAccelerationServices(renderer));
		};
		preloadServices.isSubmitBudgetHit = [](void* user) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			return renderer->mFrameBuffer != nullptr && renderer->mFrameBuffer->IsPreloadSubmitBudgetHit();
		};
		preloadServices.buildMaterials = [](void* user, nri_scene::SceneView& sceneView, nri_scene::MaterialBridgeData& materials, const char* label)
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			BuildMaterialsTracked(renderer, sceneView, materials, label, true);
		};
		preloadServices.prewarmTexture = [](void* user, const nri_scene::TextureUpload& upload) -> bool
		{
			return PrewarmTextureTracked(*static_cast<NRIRenderer*>(user), upload, false);
		};
		const bool preloadReady = renderer.mPersistentVoxels.PreloadResources(
			variants,
			cacheEntries,
			hasCacheEntries,
			gpuLoadingEnabled,
			computePreloadSettings.enabled && !computePreloadSettings.dryRun && computePreloadSettings.preloadMaterials,
			computePreloadSettings.maxMaterialRows,
			renderer.mMapWorld.buildSerial,
			renderer.mMapWorld.level != nullptr ? renderer.mMapWorld.level->labelName.GetChars() : nullptr,
			renderer.mFrameIndex,
			persistentVoxelSettings,
			(int)nri_ptloadingtrace,
			(bool)nri_voxelstats,
			BuildResetServices(renderer),
			preloadServices);
		if ((int)nri_ptloadingtrace >= 1 || (bool)nri_voxelstats || (int)nri_ptvoxelcomputetrace >= 1)
		{
			const NRIPersistentVoxelMaterialClosureTelemetry telemetry = GetMaterialClosureTelemetry(renderer);
			Printf(
				"PERF pt voxel material closure NRI: build_serial=%llu frame=%u preload_classify=%u preload_seeds=%u preload_seed_ready=%u preload_seed_deferred=%u preload_seed_failed=%u preload_actor_scoped=%u preload_seed_reuse=%u runtime_seed_reuse=%u runtime_broad_builds=%u presentation_attempts=%u presentation_hits=%u presentation_misses=%u presentation_fail_open=%u presentation_rows=%u texture_requests=%u texture_realize=%u texture_reuse=%u texture_deferred=%u texture_failed=%u texture_realized_bytes=%llu texture_realize_ms=%.3f registry_ready=%u registry_deferred=%u registry_failed=%u registry_hits=%u registry_misses=%u preload_ready=%u\n",
				(unsigned long long)telemetry.buildSerial,
				renderer.mFrameIndex,
				telemetry.preloadRuleClassifications,
				telemetry.preloadSeeds,
				telemetry.preloadSeedsReady,
				telemetry.preloadSeedsDeferred,
				telemetry.preloadSeedsFailed,
				telemetry.preloadActorSensitiveSeeds,
				telemetry.preloadSeedReuses,
				telemetry.runtimeSeedReuses,
				telemetry.runtimeBroadMaterialBuilds,
				telemetry.materialPresentationAttempts,
				telemetry.materialPresentationHits,
				telemetry.materialPresentationMisses,
				telemetry.materialPresentationFailOpen,
				telemetry.materialPresentationRows,
				telemetry.textureRequests,
				telemetry.textureRealizations,
				telemetry.textureReuses,
				telemetry.textureDeferred,
				telemetry.textureFailures,
				(unsigned long long)telemetry.textureRealizedBytes,
				telemetry.textureRealizeMs,
				telemetry.registry.readySeeds,
				telemetry.registry.deferredSeeds,
				telemetry.registry.failedSeeds,
				telemetry.registry.lookupHits,
				telemetry.registry.lookupMisses,
				preloadReady ? 1u : 0u);
		}
		return preloadReady;
	}

	static bool EnsureBatch(NRIRenderer& renderer, NRIPersistentVoxelBatchStats* outStats = nullptr)
	{
		NRIPersistentVoxelBatchServices batchServices = {};
		batchServices.user = &renderer;
		batchServices.prepareGeometryAllocation = [](void* user, PersistentVoxelMeshVariantResource& mesh,
			NRIBufferResource* scratch, uint32_t vertices, uint32_t indices, uint32_t primitives, bool privateInputs)
		{ return static_cast<NRIRenderer*>(user)->PreparePersistentVoxelGeometryAllocation(mesh, scratch, vertices, indices, primitives, privateInputs); };
		batchServices.materialClosure = BuildMaterialClosureServices(renderer);
		batchServices.buildMaterials = [](void* user, nri_scene::SceneView& sceneView, nri_scene::MaterialBridgeData& materials, const char* label)
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			BuildMaterialsTracked(renderer, sceneView, materials, label, false);
		};
		batchServices.isTextureCached = [](void* user, const nri_scene::TextureUpload& upload) -> bool
		{
			return static_cast<NRIRenderer*>(user)->FindSceneTextureCacheIndex(upload.key) != UINT32_MAX;
		};
		batchServices.prewarmTexture = [](void* user, const nri_scene::TextureUpload& upload, double* outMs) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			const bool runtime = renderer.mFrameBuffer == nullptr || !renderer.mFrameBuffer->IsPathTracingLevelPreloadPending();
			return PrewarmTextureTracked(renderer, upload, runtime, outMs);
		};
		batchServices.assignGeometryPortalIndices = [](void* user, nri_scene::GeometryData& geometry)
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			AssignGeometryPortalIndices(renderer->mMapWorld, geometry);
		};
		batchServices.ensureStructuredBuffer = [](void* user, NRIBufferResource& resource, const void* data, uint64_t size, uint32_t stride, nri::BufferUsageBits usage, nri::AccessStage after, const char* reason, int uploadKind) -> bool
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			const bool recordsUpload = data != nullptr && size != 0;
			NRIScopedGpuTiming admissionGpuTiming(recordsUpload ? renderer->mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelAdmission);
			NRIScopedGpuTiming uploadGpuTiming(recordsUpload ? renderer->mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelUpload);
			SceneBufferDebugStats* stats =
				uploadKind == ResidentUploadKind_Index ? &renderer->mIndexBufferStats :
				(uploadKind == ResidentUploadKind_Primitive ? &renderer->mPrimitiveBufferStats : &renderer->mVertexBufferStats);
			return renderer->EnsureResidentStructuredBuffer(resource, *stats, data, size, stride, usage, after, reason, uploadKind);
		};
		batchServices.ensureSharedQuadIndexBuffer = [](void* user, uint32_t requiredIndexCount) -> bool
		{
			return static_cast<NRIRenderer*>(user)->EnsurePersistentVoxelSharedQuadIndexBuffer(requiredIndexCount);
		};
		batchServices.ensureArenaBuffer = [](void* user, NRIBufferResource& resource, uint64_t requiredSize, uint32_t stride, nri::BufferUsageBits usage, nri::AccessStage after) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			const bool recordsCopy = PersistentVoxelArenaCopyRequired(
				resource,
				requiredSize,
				stride,
				usage,
				renderer.mFrameBuffer != nullptr && renderer.mFrameBuffer->HasCurrentCommandBuffer());
			NRIScopedGpuTiming admissionGpuTiming(recordsCopy ? renderer.mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelAdmission);
			NRIScopedGpuTiming arenaCopyGpuTiming(
				recordsCopy ? renderer.mFrameBuffer : nullptr,
				NRIGpuTimingScope::VoxelArenaCopy);
			const uint64_t oldBytes = resource.memorySize;
			const uint64_t oldUsed = resource.usedSize;
			const auto oldBuffer = resource.buffer;
			const bool ready = renderer.EnsureResidentArenaBuffer(resource, requiredSize, stride, usage, after);
			if (ready && resource.buffer != oldBuffer)
			{
				PerfAuditAdd(PerfAuditMetric::VoxelGeometryArenaGrowths);
				PerfAuditAdd(PerfAuditMetric::VoxelGeometryArenaOldBytes, oldBytes);
				PerfAuditAdd(PerfAuditMetric::VoxelGeometryArenaNewBytes, resource.memorySize);
				PerfAuditSet(PerfAuditMetric::VoxelGeometryArenaOverlapBytes, oldBytes + resource.memorySize);
				if (recordsCopy) PerfAuditAdd(PerfAuditMetric::VoxelArenaCopyBytes, std::min(oldUsed, resource.size));
			}
			return ready;
		};
		batchServices.stageBufferCopyRange = [](void* user, NRIBufferResource& resource, uint64_t byteOffset, const void* data, uint64_t size, nri::AccessStage after, int uploadKind) -> bool
		{
			NRIRenderer& renderer = *static_cast<NRIRenderer*>(user);
			const bool recordsUpload = resource.buffer != nullptr && data != nullptr && size != 0;
			NRIScopedGpuTiming admissionGpuTiming(recordsUpload ? renderer.mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelAdmission);
			NRIScopedGpuTiming uploadGpuTiming(recordsUpload ? renderer.mFrameBuffer : nullptr, NRIGpuTimingScope::VoxelUpload);
			return renderer.StageResidentBufferCopyRange(resource, byteOffset, data, size, after, uploadKind);
		};
		batchServices.noteBufferUpload = [](void* user, int uploadKind, uint64_t size, const char* reason)
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			SceneBufferDebugStats* stats =
				uploadKind == ResidentUploadKind_Index ? &renderer->mIndexBufferStats :
				(uploadKind == ResidentUploadKind_Primitive ? &renderer->mPrimitiveBufferStats : &renderer->mVertexBufferStats);
			renderer->NotePerfBufferUpload(stats, size, false, reason, uploadKind);
		};
		batchServices.retireAccelerationStructure = [](void* user, NRIAccelerationStructureResource& resource)
		{
			static_cast<NRIRenderer*>(user)->RetireResidentAccelerationStructure(resource);
		};
		batchServices.materialWouldEmit = [](void* user, const nri_scene::MaterialLightingMetadata& metadata) -> bool
		{
			return static_cast<NRIRenderer*>(user)->mSceneLights.MaterialWouldEmit(metadata);
		};
		batchServices.buildSurfaceRecord = [](void* user, const nri_scene::SurfaceRef& surface, const nri_scene::MaterialBridgeData& materials, SceneLightRecordSource source, uint32_t materialIndex, uint32_t primitiveIndex) -> SceneLightSystem::SurfaceRecord
		{
			return static_cast<NRIRenderer*>(user)->mSceneLights.BuildSurfaceRecord(surface, materials, source, materialIndex, primitiveIndex);
		};

		NRIPersistentVoxelBatchStats batchStats = {};
		const bool result = renderer.mPersistentVoxels.EnsureBatch(
			renderer.mMapWorld.buildSerial,
			renderer.mFrameIndex,
			BuildNRIPersistentVoxelSettingsFromCVars(),
			(int)nri_ptloadingtrace,
			(bool)nri_voxelstats,
			BuildResetServices(renderer),
			batchServices,
			batchStats);
		if (outStats != nullptr)
		{
			*outStats = batchStats;
		}

		renderer.mLastPerfShellTraceStats.persistentVoxelBatchCacheEntryMs += batchStats.persistentVoxelBatchCacheEntryMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchSortMs += batchStats.persistentVoxelBatchSortMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchInstanceSyncMs += batchStats.persistentVoxelBatchInstanceSyncMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchExistingActorMapMs += batchStats.persistentVoxelBatchExistingActorMapMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchActorLoopMs += batchStats.persistentVoxelBatchActorLoopMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchMaterialVariantMs += batchStats.persistentVoxelBatchMaterialVariantMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchMeshAdmissionMs += batchStats.persistentVoxelBatchMeshAdmissionMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchMaterialBridgeMs += batchStats.persistentVoxelBatchMaterialBridgeMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchStateMs += batchStats.persistentVoxelBatchStateMs;
		renderer.mLastPerfShellTraceStats.geometryBuildPersistentVoxelVariantMs += batchStats.geometryBuildPersistentVoxelVariantMs;
		renderer.mLastPerfShellTraceStats.geometryBuildPersistentVoxelAppendMs += batchStats.geometryBuildPersistentVoxelAppendMs;
		renderer.mLastPerfShellTraceStats.geometryBuildPersistentVoxelRebuildMs += batchStats.geometryBuildPersistentVoxelRebuildMs;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmMs += batchStats.persistentVoxelTexturePrewarmMs;
		renderer.mLastPerfShellTraceStats.geometryBuildPersistentVoxelVariantCalls += batchStats.geometryBuildPersistentVoxelVariantCalls;
		renderer.mLastPerfShellTraceStats.geometryBuildPersistentVoxelVariantPrimitives += batchStats.geometryBuildPersistentVoxelVariantPrimitives;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmHitCount += batchStats.persistentVoxelTexturePrewarmHitCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmQueuedCount += batchStats.persistentVoxelTexturePrewarmQueuedCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmMissCount += batchStats.persistentVoxelTexturePrewarmMissCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmDeferredCount += batchStats.persistentVoxelTexturePrewarmDeferredCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmProcessedCount += batchStats.persistentVoxelTexturePrewarmProcessedCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmByteBudget = batchStats.persistentVoxelTexturePrewarmByteBudget;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmEstimatedBytes += batchStats.persistentVoxelTexturePrewarmEstimatedBytes;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmDeferredBytes += batchStats.persistentVoxelTexturePrewarmDeferredBytes;
		renderer.mLastPerfShellTraceStats.persistentVoxelTexturePrewarmProcessedBytes += batchStats.persistentVoxelTexturePrewarmProcessedBytes;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingCandidateCount += batchStats.persistentVoxelOnboardingCandidateCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingDeferredCount += batchStats.persistentVoxelOnboardingDeferredCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingPrimitiveBudgetHits += batchStats.persistentVoxelOnboardingPrimitiveBudgetHits;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingByteBudgetHits += batchStats.persistentVoxelOnboardingByteBudgetHits;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingActorBudgetHits += batchStats.persistentVoxelOnboardingActorBudgetHits;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingAdmittedCount += batchStats.persistentVoxelOnboardingAdmittedCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingTextureBudgetHits += batchStats.persistentVoxelOnboardingTextureBudgetHits;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingAdmissionPendingCount += batchStats.persistentVoxelOnboardingAdmissionPendingCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingTexturePrewarmDeferredCount += batchStats.persistentVoxelOnboardingTexturePrewarmDeferredCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingMaterialInvalidCount += batchStats.persistentVoxelOnboardingMaterialInvalidCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingBudgetDeferredCount += batchStats.persistentVoxelOnboardingBudgetDeferredCount;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingEstimatedBytes += batchStats.persistentVoxelOnboardingEstimatedBytes;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingDeferredBytes += batchStats.persistentVoxelOnboardingDeferredBytes;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingAdmittedBytes += batchStats.persistentVoxelOnboardingAdmittedBytes;
		renderer.mLastPerfShellTraceStats.persistentVoxelOnboardingByteBudget = batchStats.persistentVoxelOnboardingByteBudget;
		renderer.mLastPerfShellTraceStats.persistentVoxelInstanceTransformUpdates += batchStats.persistentVoxelInstanceTransformUpdates;
		renderer.mLastPerfShellTraceStats.persistentVoxelBatchSerialFastPathCount += batchStats.persistentVoxelBatchSerialFastPathCount;
		return result;
	}

private:
	static bool BarrierBuildInputs(NRIRenderer& renderer, const NRIBufferResource& vertexBuffer, const NRIBufferResource& indexBuffer)
	{
		if (renderer.mFrameBuffer == nullptr || renderer.mFrameBuffer->mCommandBuffer == nullptr)
		{
			return false;
		}
		nri::BufferBarrierDesc inputBarriers[2] = {};
		uint32_t count = 0;
		inputBarriers[count].buffer = vertexBuffer.buffer;
		inputBarriers[count].before = NRIResourceAccelerationStructureBuildInputAccess();
		inputBarriers[count].after = NRIResourceComputeShaderResourceAccess();
		count++;
		if (indexBuffer.buffer != nullptr &&
			indexBuffer.buffer != vertexBuffer.buffer &&
			indexBuffer.buffer != renderer.mPersistentVoxels.sharedQuadIndexBuffer.buffer)
		{
			inputBarriers[count].buffer = indexBuffer.buffer;
			inputBarriers[count].before = NRIResourceAccelerationStructureBuildInputAccess();
			inputBarriers[count].after = NRIResourceComputeShaderResourceAccess();
			count++;
		}
		nri::BarrierDesc inputBarrierDesc = {};
		inputBarrierDesc.buffers = inputBarriers;
		inputBarrierDesc.bufferNum = count;
		renderer.mFrameBuffer->mCore.CmdBarrier(*renderer.mFrameBuffer->mCommandBuffer, inputBarrierDesc);
		return true;
	}

	static bool BarrierComputeToBuildInputs(NRIRenderer& renderer, const NRIBufferResource& vertexBuffer, const NRIBufferResource& indexBuffer)
	{
		if (renderer.mFrameBuffer == nullptr || renderer.mFrameBuffer->mCommandBuffer == nullptr)
		{
			return false;
		}
		nri::BufferBarrierDesc inputBarriers[2] = {};
		uint32_t count = 0;
		inputBarriers[count].buffer = vertexBuffer.buffer;
		inputBarriers[count].before = NRIResourceComputeShaderResourceAccess();
		inputBarriers[count].after = NRIResourceAccelerationStructureBuildInputAccess();
		count++;
		if (indexBuffer.buffer != nullptr &&
			indexBuffer.buffer != vertexBuffer.buffer &&
			indexBuffer.buffer != renderer.mPersistentVoxels.sharedQuadIndexBuffer.buffer)
		{
			inputBarriers[count].buffer = indexBuffer.buffer;
			inputBarriers[count].before = NRIResourceComputeShaderResourceAccess();
			inputBarriers[count].after = NRIResourceAccelerationStructureBuildInputAccess();
			count++;
		}
		nri::BarrierDesc inputBarrierDesc = {};
		inputBarrierDesc.buffers = inputBarriers;
		inputBarrierDesc.bufferNum = count;
		renderer.mFrameBuffer->mCore.CmdBarrier(*renderer.mFrameBuffer->mCommandBuffer, inputBarrierDesc);
		return true;
	}
};

bool NRIRenderer::PreloadPersistentVoxelResources()
{
	return NRIPersistentVoxelServiceFactory::PreloadResources(*this);
}

bool NRIRenderer::EnsurePersistentVoxelBatch()
{
	return NRIPersistentVoxelServiceFactory::EnsureBatch(*this);
}

NRIPersistentVoxelResetServices BuildNRIPersistentVoxelResetServices(NRIRenderer& renderer)
{
	return NRIPersistentVoxelServiceFactory::BuildResetServices(renderer);
}

NRIPersistentVoxelAdmissionServices BuildNRIPersistentVoxelAdmissionServices(NRIRenderer& renderer)
{
	return NRIPersistentVoxelServiceFactory::BuildAdmissionServices(renderer);
}

NRIPersistentVoxelAccelerationServices BuildNRIPersistentVoxelAccelerationServices(NRIRenderer& renderer)
{
	return NRIPersistentVoxelServiceFactory::BuildAccelerationServices(renderer);
}

void ResetNRIPersistentVoxelMaterialClosure(NRIRenderer& renderer, uint64_t buildSerial)
{
	NRIPersistentVoxelServiceFactory::ResetMaterialClosure(renderer, buildSerial);
}

bool RegisterNRIPersistentVoxelMaterialClosure(
	NRIRenderer& renderer,
	uint64_t buildSerial,
	uint64_t materialKey,
	uint64_t validatedSignature,
	const nri_scene::MaterialBridgeData& materials,
	NRIPersistentVoxelMaterialClosureSource source,
	NRIPersistentVoxelMaterialClosureResult& outResult)
{
	return NRIPersistentVoxelServiceFactory::RegisterMaterialClosure(
		renderer,
		buildSerial,
		materialKey,
		validatedSignature,
		materials,
		source,
		outResult);
}

bool TryReuseNRIPersistentVoxelMaterialClosure(
	NRIRenderer& renderer,
	uint64_t buildSerial,
	uint64_t materialKey,
	uint64_t validatedSignature,
	NRIPersistentVoxelMaterialClosureSource source,
	nri_scene::MaterialBridgeData& outMaterials,
	NRIPersistentVoxelMaterialClosureResult& outResult)
{
	return NRIPersistentVoxelServiceFactory::TryReuseMaterialClosure(
		renderer,
		buildSerial,
		materialKey,
		validatedSignature,
		source,
		outMaterials,
		outResult);
}

NRIPersistentVoxelMaterialClosureTelemetry GetNRIPersistentVoxelMaterialClosureTelemetry(NRIRenderer& renderer)
{
	return NRIPersistentVoxelServiceFactory::GetMaterialClosureTelemetry(renderer);
}
