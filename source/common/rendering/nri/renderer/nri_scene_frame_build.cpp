#include "nri_renderer.h"
#include "nri_perf_audit.h"
#include "nri_cvars.h"
#include "nri_cpu_detail_audit.h"

#include "../framegen/nri_framegen.h"
#include "nri_acceleration.h"
#include "nri_diagnostic_names.h"
#include "nri_enemy_representation_textures.h"
#include "nri_frame_resources.h"
#include "nri_filter_candidate_policy.h"
#include "nri_material_policy.h"
#include "nri_occurrence_workload_mask_policy.h"
#include "nri_pass_dispatch.h"
#include "nri_persistent_voxel_services.h"
#include "nri_ray_scene_builder.h"
#include "nri_render_geometry_helpers.h"
#include "nri_renderer_settings.h"
#include "nri_scene_frame_builder.h"
#include "nri_scene_frame_diagnostics.h"
#include "nri_scene_frame_coordinator_types.h"
#include "nri_scene_frame_mirrors.h"
#include "nri_scene_frame_overlay.h"
#include "nri_scene_frame_selection.h"
#include "nri_scene_frame_state.h"
#include "nri_scene_upload.h"
#include "nri_shader_contracts.h"
#include "nri_static_scene_geometry.h"
#include "nri_static_filter_cache.h"
#include "nri_surface_light_overlay.h"
#include "nri_runtime_mutation_shared.h"
#include "nri_sky_environment.h"
#include "../scene/nri_hash.h"
#include "../scene/nri_scene_stats.h"
#include "../system/nri_renderdevice.h"
#include "../../hwrenderer/data/hw_clock.h"
#include "c_cvars.h"
#include "perf_capture.h"
#include "perf_audit.h"
#include "coreactor.h"
#include "coreplayer.h"
#include "hw_voxels.h"
#include "gamecontrol.h"
#include "gamestate.h"
#include "hw_sections.h"
#include "lightoverlay.h"
#include "mapinfo.h"
#include "printf.h"
#include "gamestruct.h"
#include "hw_portal.h"
#include "texinfo.h"
#include "texturemanager.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_set>


namespace
{
	static bool ApplyFallbackFilterCandidatePolicy(
		const nri_scene::GeometryData& geometry,
		const std::vector<nri_scene::MaterialData>& materials,
		uint32_t primitiveOffset,
		uint32_t primitiveCount,
		nri::TopLevelInstance& instance,
		NRIRenderer::PerfShellTraceStats& stats)
	{
		stats.filterCandidateEnabled = (bool)nri_ptfilterquery;
		stats.filterCandidateOccurrences++;
		if (primitiveCount == 0u)
		{
			stats.filterCandidateRejectEmpty++;
			return false;
		}
		uint32_t policyMask = NRIFilterCandidatePolicy_None;
		if (!GetFilterCandidatePolicyForSpan(geometry, materials, primitiveOffset, primitiveCount,
			(uint32_t)std::max(0, (int)nri_ptfilterpolicymask), policyMask))
		{
			stats.filterCandidateRejectRange++;
			return false;
		}
		if (policyMask == NRIFilterCandidatePolicy_None)
		{
			stats.filterCandidateRejectMixed++;
			return false;
		}

		// Run partitioning is an optimization. If its budget is exceeded, the
		// aggregate BLAS must still let transparent candidates be rejected in
		// the same query, preserving nearby and equal-distance backing geometry.
		stats.filterCandidateCertifiedOccurrences++;
		stats.filterCandidateCertifiedPrimitives += primitiveCount;
		if (!(bool)nri_ptfilterquery)
		{
			return false;
		}
		instance.flags = (nri::TopLevelInstanceBits)(
			(uint32_t)instance.flags |
			(uint32_t)nri::TopLevelInstanceBits::FORCE_NON_OPAQUE);
		return true;
	}

	static bool ApplyFilterCandidatePolicy(
		uint32_t policyMask,
		uint32_t primitiveCount,
		nri::TopLevelInstance& instance,
		NRIRenderer::PerfShellTraceStats& stats)
	{
		stats.filterCandidateEnabled = (bool)nri_ptfilterquery;
		stats.filterCandidateOccurrences++;
		if (policyMask == NRIFilterCandidatePolicy_None || primitiveCount == 0u)
		{
			stats.filterCandidateRejectMixed++;
			return false;
		}

		stats.filterCandidateCertifiedOccurrences++;
		stats.filterCandidateCertifiedPrimitives += primitiveCount;
		if (!(bool)nri_ptfilterquery)
		{
			return false;
		}
		instance.flags = (nri::TopLevelInstanceBits)(
			(uint32_t)instance.flags |
			(uint32_t)nri::TopLevelInstanceBits::FORCE_NON_OPAQUE);
		return true;
	}

	static bool RangeHasTranslucentEffectMaterial(
		const nri_scene::GeometryData& geometry,
		const std::vector<nri_scene::MaterialData>& materials,
		uint32_t primitiveOffset,
		uint32_t primitiveCount)
	{
		if (primitiveCount == 0u ||
			primitiveOffset > geometry.primitives.size() ||
			(uint64_t)primitiveOffset + primitiveCount > geometry.primitives.size())
		{
			return false;
		}
		for (uint32_t i = 0u; i < primitiveCount; ++i)
		{
			const uint32_t materialIndex = geometry.primitives[primitiveOffset + i].materialIndex;
			if (materialIndex < materials.size() &&
				(materials[materialIndex].flags & nri_scene::MaterialFlag_TranslucentEffect) != 0u)
			{
				return true;
			}
		}
		return false;
	}

	static bool RangeHasUnreachedActorSpriteFallback(
		const nri_scene::GeometryData& geometry,
		const NRISpatialAbsenceSnapshot& snapshot,
		uint32_t primitiveOffset,
		uint32_t primitiveCount)
	{
		if (primitiveCount == 0u || !snapshot.HasNegativeAuthority() ||
			primitiveOffset > geometry.primitives.size() ||
			(uint64_t)primitiveOffset + primitiveCount > geometry.primitives.size())
		{
			return false;
		}
		const float guardRadiusSq = snapshot.actorGuardRadius * snapshot.actorGuardRadius;
		for (uint32_t i = 0u; i < primitiveCount; ++i)
		{
			const auto& prim = geometry.primitives[primitiveOffset + i];
			if ((prim.flags & nri_scene::PrimitiveFlag_ActorSpriteFallback) == 0u)
			{
				continue;
			}
			const uint32_t ownerChunk = prim.reserved0;
			const uint32_t wordIndex = ownerChunk >> 5u;
			const bool reached = ownerChunk != UINT32_MAX &&
				wordIndex < snapshot.reachedChunkWords.size() &&
				(snapshot.reachedChunkWords[wordIndex] & (1u << (ownerChunk & 31u))) != 0u;
			if (!reached)
			{
				if (prim.indices[0] < geometry.vertices.size() &&
					prim.indices[1] < geometry.vertices.size() &&
					prim.indices[2] < geometry.vertices.size())
				{
					float minPos[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
					float maxPos[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
					for (uint32_t corner = 0u; corner < 3u; ++corner)
					{
						const auto& v = geometry.vertices[prim.indices[corner]];
						for (uint32_t axis = 0u; axis < 3u; ++axis)
						{
							minPos[axis] = std::min(minPos[axis], v.position[axis]);
							maxPos[axis] = std::max(maxPos[axis], v.position[axis]);
						}
					}
					float distSq = 0.0f;
					for (uint32_t axis = 0u; axis < 3u; ++axis)
					{
						const float c = snapshot.center[axis];
						const float d = c < minPos[axis] ? (minPos[axis] - c) :
							(c > maxPos[axis] ? (c - maxPos[axis]) : 0.0f);
						distSq += d * d;
					}
					if (distSq > guardRadiusSq)
					{
						continue;
					}
				}
				return true;
			}
		}
		return false;
	}

	static uint32_t GetBootstrapMode()
	{
		return (uint32_t)std::max(0, std::min((int)nri_ptbootstrapmode, 13));
	}

	static void RecordDynamicOverlayBlasModelStats(
		NRIRenderer::PerfShellTraceStats& stats,
		const std::vector<NRIRenderer::SceneBufferUploadDomainSpan>& uploadSpans)
	{
		const bool filterPartitionEnabled = (bool)nri_ptfilterquery;
		stats.dynamicOverlayBlasBuildEnabled = (bool)nri_ptdynamicoverlayblasbuild || filterPartitionEnabled;
		stats.dynamicOverlayBlasRouteEnabled = (bool)nri_ptdynamicoverlayblasroute || filterPartitionEnabled;
		stats.dynamicOverlayBlasBuildBudget = (uint32_t)std::max(0, (int)nri_ptdynamicoverlayblasbuilds);

		for (const NRIRenderer::SceneBufferUploadDomainSpan& span : uploadSpans)
		{
			if (span.vertexCount == 0 &&
				span.indexCount == 0 &&
				span.primitiveCount == 0 &&
				span.materialCount == 0)
			{
				continue;
			}

			stats.dynamicOverlayBlasDomainCount++;
			stats.dynamicOverlayBlasVertexCount += span.vertexCount;
			stats.dynamicOverlayBlasIndexCount += span.indexCount;
			stats.dynamicOverlayBlasPrimitiveCount += span.primitiveCount;
			stats.dynamicOverlayBlasMaterialCount += span.materialCount;

			if (!stats.dynamicOverlayBlasBuildEnabled && !stats.dynamicOverlayBlasRouteEnabled)
			{
				stats.dynamicOverlayBlasRejectDisabled += span.primitiveCount;
			}

			if (filterPartitionEnabled)
			{
				// Candidate filtering partitions every valid geometry domain,
				// including local-player reflection and surface-light overlays.
				// Actual malformed/run-budget failures retain the fallback totals.
				if (span.primitiveCount != 0u && span.indexCount != 0u && span.vertexCount != 0u)
				{
					stats.dynamicOverlayBlasEligibleDomains++;
					stats.dynamicOverlayBlasEligiblePrimitives += span.primitiveCount;
				}
				continue;
			}
			switch (span.domain)
			{
			case NRIRenderer::SceneBufferUploadDomain::Dynamic:
				stats.dynamicOverlayBlasEligibleDomains++;
				stats.dynamicOverlayBlasEligiblePrimitives += span.primitiveCount;
				if ((stats.dynamicOverlayBlasBuildEnabled || stats.dynamicOverlayBlasRouteEnabled) && span.materialCount == 0)
				{
					stats.dynamicOverlayBlasRejectMaterialBase += span.primitiveCount;
				}
				break;
			case NRIRenderer::SceneBufferUploadDomain::RuntimeSpaceLink:
				stats.dynamicOverlayBlasRejectRuntimeSpaceLink += span.primitiveCount;
				break;
			case NRIRenderer::SceneBufferUploadDomain::RuntimeMutation:
				stats.dynamicOverlayBlasRejectRuntimeMutation += span.primitiveCount;
				break;
			case NRIRenderer::SceneBufferUploadDomain::LocalPlayerReflection:
				stats.dynamicOverlayBlasRejectLocalPlayerReflection += span.primitiveCount;
				break;
			case NRIRenderer::SceneBufferUploadDomain::RuntimeDebugSphere:
				stats.dynamicOverlayBlasRejectRuntimeDebugSphere += span.primitiveCount;
				break;
			case NRIRenderer::SceneBufferUploadDomain::SurfaceLightOverlay:
				stats.dynamicOverlayBlasRejectSurfaceLightOverlay += span.primitiveCount;
				break;
			case NRIRenderer::SceneBufferUploadDomain::StaticOverlay:
			case NRIRenderer::SceneBufferUploadDomain::PersistentVoxelMaterial:
			case NRIRenderer::SceneBufferUploadDomain::Count:
			default:
				stats.dynamicOverlayBlasRejectStaticOverlay += span.primitiveCount;
				break;
			}
		}

		stats.dynamicOverlayBlasFallbackDomains = stats.dynamicOverlayBlasDomainCount;
		stats.dynamicOverlayBlasFallbackPrimitives = stats.dynamicOverlayBlasPrimitiveCount;
		stats.dynamicOverlayBlasMonolithicRefs = stats.dynamicOverlayBlasPrimitiveCount != 0 ? 1u : 0u;
	}

	static const NRIRenderer::SceneBufferUploadDomainSpan* FindUploadDomainSpan(
		const std::vector<NRIRenderer::SceneBufferUploadDomainSpan>& uploadSpans,
		NRIRenderer::SceneBufferUploadDomain domain)
	{
		for (const NRIRenderer::SceneBufferUploadDomainSpan& span : uploadSpans)
		{
			if (span.domain == domain)
			{
				return &span;
			}
		}
		return nullptr;
	}

	static bool TryComputeCapturedSurfaceNormal(const nri_scene::SurfaceRef& surface, float outNormal[3])
	{
		if (surface.vertices.size() < 3)
		{
			return false;
		}

		const nri_scene::CapturedVertex& a = surface.vertices[0];
		const nri_scene::CapturedVertex& b = surface.vertices[1];
		const nri_scene::CapturedVertex& c = surface.vertices[2];
		const float abx = b.position[0] - a.position[0];
		const float aby = b.position[1] - a.position[1];
		const float abz = b.position[2] - a.position[2];
		const float acx = c.position[0] - a.position[0];
		const float acy = c.position[1] - a.position[1];
		const float acz = c.position[2] - a.position[2];
		const float nx = aby * acz - abz * acy;
		const float ny = abz * acx - abx * acz;
		const float nz = abx * acy - aby * acx;
		const float lengthSq = nx * nx + ny * ny + nz * nz;
		if (lengthSq <= 1.0e-8f)
		{
			return false;
		}

		const float invLength = 1.0f / std::sqrt(lengthSq);
		outNormal[0] = nx * invLength;
		outNormal[1] = ny * invLength;
		outNormal[2] = nz * invLength;
		return true;
	}

	static void NudgeBlindSpotReplacementFlats(nri_scene::SceneView& sceneView)
	{
		static constexpr float kBlindSpotFlatDepthNudge = 0.01f;

		for (nri_scene::SurfaceRef& surface : sceneView.opaqueFlats)
		{
			if (surface.provenance.sourceType != nri_scene::SurfaceSourceType::MapFloorSection &&
				surface.provenance.sourceType != nri_scene::SurfaceSourceType::MapCeilingSection)
			{
				continue;
			}

			float normal[3] = {};
			if (!TryComputeCapturedSurfaceNormal(surface, normal))
			{
				continue;
			}

			for (nri_scene::CapturedVertex& vertex : surface.vertices)
			{
				vertex.position[0] += normal[0] * kBlindSpotFlatDepthNudge;
				vertex.position[1] += normal[1] * kBlindSpotFlatDepthNudge;
				vertex.position[2] += normal[2] * kBlindSpotFlatDepthNudge;
				vertex.prevPosition[0] += normal[0] * kBlindSpotFlatDepthNudge;
				vertex.prevPosition[1] += normal[1] * kBlindSpotFlatDepthNudge;
				vertex.prevPosition[2] += normal[2] * kBlindSpotFlatDepthNudge;
			}
		}
	}

	static void NudgeCapturedSurface(nri_scene::SurfaceRef& surface, float depthNudge)
	{
		float normal[3] = {};
		if (!TryComputeCapturedSurfaceNormal(surface, normal))
		{
			return;
		}

		for (nri_scene::CapturedVertex& vertex : surface.vertices)
		{
			vertex.position[0] += normal[0] * depthNudge;
			vertex.position[1] += normal[1] * depthNudge;
			vertex.position[2] += normal[2] * depthNudge;
			vertex.prevPosition[0] += normal[0] * depthNudge;
			vertex.prevPosition[1] += normal[1] * depthNudge;
			vertex.prevPosition[2] += normal[2] * depthNudge;
		}
	}


	static void RebuildSceneViewStats(nri_scene::SceneView& sceneView)
	{
		const nri_scene::SceneDebugStats preservedStats = sceneView.stats;
		nri_scene::SceneDebugStats stats = {};
		stats.wallDrawItems = (uint32_t)sceneView.opaqueWalls.size();
		stats.flatDrawItems = (uint32_t)sceneView.opaqueFlats.size();
		stats.spriteDrawItems = (uint32_t)sceneView.opaqueSprites.size();

		for (const nri_scene::SurfaceRef& wall : sceneView.opaqueWalls)
		{
			stats.triangleEstimate += !wall.indices.empty() ? (uint32_t)(wall.indices.size() / 3u) : (wall.vertices.size() >= 3 ? (uint32_t)wall.vertices.size() - 2u : 0u);
			stats.materialRefs++;
			if (wall.provenance.sourceType == nri_scene::SurfaceSourceType::MirrorWall)
			{
				stats.mirrorSurfaces++;
			}
		}

		for (const nri_scene::SurfaceRef& flat : sceneView.opaqueFlats)
		{
			stats.triangleEstimate += !flat.indices.empty() ? (uint32_t)(flat.indices.size() / 3u) : (uint32_t)(flat.vertices.size() / 3u);
			stats.materialRefs++;
		}

		for (const nri_scene::SurfaceRef& sprite : sceneView.opaqueSprites)
		{
			stats.triangleEstimate += !sprite.indices.empty() ? (uint32_t)(sprite.indices.size() / 3u) : (sprite.vertices.size() >= 3 ? (uint32_t)sprite.vertices.size() - 2u : 0u);
			stats.materialRefs++;
			if (sprite.provenance.sourceType == nri_scene::SurfaceSourceType::VoxelProxySprite)
			{
				stats.modelDrawItems++;
				stats.voxelProxyDrawItems++;
			}
			else
			{
				stats.translucentDrawItems++;
			}
		}

		stats.totalDrawItems = stats.wallDrawItems + stats.flatDrawItems + stats.spriteDrawItems;
		stats.voxelStableCandidates = preservedStats.voxelStableCandidates;
		stats.voxelStableUncacheable = preservedStats.voxelStableUncacheable;
		stats.voxelStableSignatureHits = preservedStats.voxelStableSignatureHits;
		stats.voxelStableSignatureMisses = preservedStats.voxelStableSignatureMisses;
		stats.voxelStableSignatureChanges = preservedStats.voxelStableSignatureChanges;
		stats.voxelStableSplitStable = preservedStats.voxelStableSplitStable;
		stats.voxelStableSplitLive = preservedStats.voxelStableSplitLive;
		stats.voxelCacheEntries = preservedStats.voxelCacheEntries;
		stats.voxelCacheSurfaceHits = preservedStats.voxelCacheSurfaceHits;
		stats.voxelCacheSurfaceStores = preservedStats.voxelCacheSurfaceStores;
		stats.voxelCacheSurfaceRebuilds = preservedStats.voxelCacheSurfaceRebuilds;
		stats.voxelCacheTransformRebakes = preservedStats.voxelCacheTransformRebakes;
		stats.voxelCacheSurfaceRemoves = preservedStats.voxelCacheSurfaceRemoves;
		stats.voxelCacheNotCaptured = preservedStats.voxelCacheNotCaptured;
		stats.voxelCachePrimitives = preservedStats.voxelCachePrimitives;
		sceneView.stats = stats;
	}


	struct MaterialTextureAttributionCounts
	{
		uint32_t materialCount = 0;
		uint32_t actorMaterialCount = 0;
		uint32_t textureCount = 0;
		uint32_t baseTextureCount = 0;
		uint32_t glowTextureCount = 0;
		uint32_t normalTextureCount = 0;
		uint32_t metallicTextureCount = 0;
		uint32_t roughnessTextureCount = 0;
		uint32_t emissiveTextureCount = 0;
	};

	static bool ShouldTraceActorOverflow()
	{
		return (int)perf_looptraceframes > 0;
	}

	static bool ShouldTraceResidentGeometryOrderHash()
	{
		return (int)perf_looptraceframes > 0;
	}

	static bool ShouldTraceSceneBufferDirtyRanges()
	{
		return (int)perf_looptraceframes > 0;
	}


	static constexpr uint32_t NRI_MAX_ACTOR_OVERFLOW_TRACE_LINES = 16;

	static MaterialTextureAttributionCounts GatherMaterialTextureAttribution(
		const std::vector<nri_scene::MaterialData>& materials,
		const std::vector<nri_scene::MaterialLightingMetadata>& lightMetadata,
		size_t textureCount)
	{
		MaterialTextureAttributionCounts counts = {};
		counts.materialCount = (uint32_t)materials.size();
		counts.textureCount = (uint32_t)textureCount;

		std::unordered_set<uint32_t> baseTextures;
		std::unordered_set<uint32_t> glowTextures;
		std::unordered_set<uint32_t> normalTextures;
		std::unordered_set<uint32_t> metallicTextures;
		std::unordered_set<uint32_t> roughnessTextures;
		std::unordered_set<uint32_t> emissiveTextures;
		baseTextures.reserve(materials.size());
		glowTextures.reserve(lightMetadata.size());
		normalTextures.reserve(materials.size());
		metallicTextures.reserve(materials.size());
		roughnessTextures.reserve(materials.size());
		emissiveTextures.reserve(materials.size());

		const auto addTextureIndex = [textureCount](std::unordered_set<uint32_t>& destination, uint32_t textureIndex)
		{
			if (textureIndex != UINT32_MAX && (size_t)textureIndex < textureCount)
			{
				destination.insert(textureIndex);
			}
		};

		for (uint32_t materialIndex = 0; materialIndex < (uint32_t)materials.size(); ++materialIndex)
		{
			const auto& material = materials[materialIndex];
			addTextureIndex(baseTextures, material.textureIndex);
			addTextureIndex(normalTextures, material.normalTextureIndex);
			addTextureIndex(metallicTextures, material.metallicTextureIndex);
			addTextureIndex(roughnessTextures, material.roughnessTextureIndex);
			addTextureIndex(emissiveTextures, material.emissiveTextureIndex);
			if (materialIndex < lightMetadata.size())
			{
				const auto& metadata = lightMetadata[materialIndex];
				addTextureIndex(glowTextures, metadata.glowmapTextureIndex);
				if (metadata.actorIndex >= 0)
				{
					counts.actorMaterialCount++;
				}
			}
		}

		counts.baseTextureCount = (uint32_t)baseTextures.size();
		counts.glowTextureCount = (uint32_t)glowTextures.size();
		counts.normalTextureCount = (uint32_t)normalTextures.size();
		counts.metallicTextureCount = (uint32_t)metallicTextures.size();
		counts.roughnessTextureCount = (uint32_t)roughnessTextures.size();
		counts.emissiveTextureCount = (uint32_t)emissiveTextures.size();
		return counts;
	}

	static void AccumulateMaterialTextureAttribution(NRIRenderer::MaterialBuildTraceEntry& entry, const MaterialTextureAttributionCounts& counts)
	{
		entry.materialCount += counts.materialCount;
		entry.actorMaterialCount += counts.actorMaterialCount;
		entry.textureCount += counts.textureCount;
		entry.baseTextureCount += counts.baseTextureCount;
		entry.glowTextureCount += counts.glowTextureCount;
		entry.normalTextureCount += counts.normalTextureCount;
		entry.metallicTextureCount += counts.metallicTextureCount;
		entry.roughnessTextureCount += counts.roughnessTextureCount;
		entry.emissiveTextureCount += counts.emissiveTextureCount;
	}

static void Copy3(const float* src, float* dst)
{
	std::memcpy(dst, src, sizeof(float) * 3);
}

static void Copy2(const float* src, float* dst)
{
	std::memcpy(dst, src, sizeof(float) * 2);
}

static const char* YesNo(bool value)
{
	return value ? "yes" : "no";
}

static double DurationMs(const std::chrono::steady_clock::time_point& start, const std::chrono::steady_clock::time_point& end)
{
	return std::chrono::duration<double, std::milli>(end - start).count();
}

static bool ShouldTracePtPerf()
{
	return PerfLoopTraceActive() || ShouldEmitRendererTemporalTraceLogs();
}

static bool ShouldCollectPtPerfTiming()
{
	return ShouldTracePtPerf() || (bool)nri_ptslowdowntrace || PerfCompactCaptureTimingActive() || PerfAuditActive();
}

class ScopedPtPerfTimer
{
public:
	explicit ScopedPtPerfTimer(double& targetMs)
		: mTarget(ShouldCollectPtPerfTiming() ? &targetMs : nullptr)
	{
		if (mTarget != nullptr)
		{
			mStart = std::chrono::steady_clock::now();
		}
	}

	~ScopedPtPerfTimer()
	{
		if (mTarget != nullptr)
		{
			*mTarget += DurationMs(mStart, std::chrono::steady_clock::now());
		}
	}

private:
	double* mTarget = nullptr;
	std::chrono::steady_clock::time_point mStart = {};
};

}


bool NRIRenderer::BuildRenderSceneFrame(HWDrawInfo& di, const RenderSceneFrameBuildInputs& inputs, const RenderSceneHistorySnapshot& history, RenderSceneFrameBuildResult& frame)
{
	const uint32_t bootstrapMode = inputs.bootstrapMode;
	const bool bootstrapCapturedView = inputs.bootstrapCapturedView;
	const bool bootstrapCapturedDiagnostics = inputs.bootstrapCapturedDiagnostics;
	const bool bootstrapCapturedFlat = inputs.bootstrapCapturedFlat;
	const bool bootstrapCapturedBaseColor = inputs.bootstrapCapturedBaseColor;
	const bool rawTraceDirectScene = inputs.rawTraceDirectScene;
	const bool preserveHistory = inputs.preserveHistory;
	// Paint is captured from live actors, independently of primary-view sprite
	// visibility, so reflections and reused static scenes see the same marks.
	mWallDecals.Capture(di);
	if (mWallDecals.MaterialChanged()) mSceneTextureFrameCache.Reset();
	if (!preserveHistory)
	{
		mWeaponEventBatch.Capture(*mFrameBuffer, mFrameIndex);
	}
	const NRIPersistentVoxelSettings persistentVoxelSettings = BuildNRIPersistentVoxelSettingsFromCVars();
	mLastPerfShellTraceStats.traceVoxelOccurrenceControl = persistentVoxelSettings.omitTlasOccurrences ? 1u : 0u;
	if (!inputs.preserveHistory)
	{
		NRIVoxelRepresentationFrameInput voxelRepresentationFrame = {};
		voxelRepresentationFrame.mapBuildSerial = mMapWorld.valid ? mMapWorld.buildSerial : 0ull;
		voxelRepresentationFrame.frameIndex = mFrameIndex;
		voxelRepresentationFrame.renderWidth = mRenderWidth;
		voxelRepresentationFrame.renderHeight = mRenderHeight;
		voxelRepresentationFrame.cameraPosition = { mCurrentCameraPos[0], mCurrentCameraPos[1], mCurrentCameraPos[2] };
		voxelRepresentationFrame.cameraForward = { mCurrentCameraForward[0], mCurrentCameraForward[1], mCurrentCameraForward[2] };
		voxelRepresentationFrame.cameraRight = { mCurrentCameraRight[0], mCurrentCameraRight[1], mCurrentCameraRight[2] };
		voxelRepresentationFrame.cameraUp = { mCurrentCameraUp[0], mCurrentCameraUp[1], mCurrentCameraUp[2] };
		voxelRepresentationFrame.tanHalfFovX = mCurrentTanHalfFovX;
		voxelRepresentationFrame.tanHalfFovY = mCurrentTanHalfFovY;
		voxelRepresentationFrame.shadowProxyRouteEnabled = persistentVoxelSettings.shadowProxyRouteEnabled;
		voxelRepresentationFrame.shadowProxyTransitionsPerFrame = persistentVoxelSettings.shadowProxyTransitionsPerFrame;
		mVoxelRepresentationPolicy.BeginFrame(voxelRepresentationFrame);
	}
	const bool allowStaticMapScene = !bootstrapCapturedView && !rawTraceDirectScene && mMapWorld.valid;
	nri_scene::SceneView& capturedSceneView = frame.capturedSceneView;
	nri_scene::SceneView& dynamicSceneView = frame.dynamicSceneView;
	nri_scene::GeometryData& capturedGeometry = frame.capturedGeometry;
	NRIRuntimeMutationFrameOutput& runtimeMutationFrame = frame.runtimeMutationFrame;
	nri_scene::GeometryData& runtimeSpaceLinkGeometry = frame.runtimeSpaceLinkGeometry;
	nri_scene::GeometryData& dynamicGeometry = frame.dynamicGeometry;
	nri_scene::GeometryProductLayout dynamicGeometryLayout;
	auto& dynamicMaterialLayout = frame.dynamicMaterialLayout;
	const bool collectDynamicProductLayout = (bool)nri_ptemissivetailappend;
	nri_scene::GeometryData& mergedDynamicGeometry = frame.mergedDynamicGeometry;
	nri_scene::GeometryData& actorFilteredDynamicGeometry = frame.actorFilteredDynamicGeometry;
	nri_scene::GeometryData& debugSphereGeometry = frame.debugSphereGeometry;
	nri_scene::GeometryData& surfaceLightGeometry = frame.surfaceLightGeometry;
	nri_scene::MaterialBridgeData& materialBridge = frame.materialBridge;
	nri_scene::MaterialBridgeData& runtimeSpaceLinkMaterialBridge = frame.runtimeSpaceLinkMaterialBridge;
	nri_scene::MaterialBridgeData& dynamicMaterialBridge = frame.dynamicMaterialBridge;
	nri_scene::MaterialBridgeData& localPlayerReflectionMaterialBridge = frame.localPlayerReflectionMaterialBridge;
	nri_scene::MaterialBridgeData& sceneLightMergedDynamicMaterialBridge = frame.sceneLightMergedDynamicMaterialBridge;
	nri_scene::MaterialBridgeData& mergedDynamicMaterialBridge = frame.mergedDynamicMaterialBridge;
	nri_scene::MaterialBridgeData& debugSphereMaterialBridge = frame.debugSphereMaterialBridge;
	nri_scene::MaterialBridgeData& surfaceLightMaterialBridge = frame.surfaceLightMaterialBridge;
	nri_scene::GeometryData& overlayGeometry = mSelectOverlayGeometryScratch;
	nri_scene::MaterialBridgeData& overlayMaterialBridge = mSelectOverlayMaterialBridgeScratch;
	const nri_scene::MaterialBridgeData& combinedMaterialBridge = mSceneMaterialFrameCache.Materials();
	auto& capturedGpuMaterials = mSelectCapturedGpuMaterialScratch;
	auto& dynamicGpuMaterials = mSelectDynamicGpuMaterialScratch;
	auto& combinedGpuMaterials = mSelectCombinedGpuMaterialScratch;
	auto& deferredTextureMaterialIndices = mSelectDeferredTextureMaterialIndexScratch;
	capturedGpuMaterials.clear();
	dynamicGpuMaterials.clear();
	// Retain the last output only as a comparison target. The material product
	// recomputes current policy from clean input before any successful selection.
	// Failed/alternate views never make these rows authoritative for the next call.
	if (!(bool)nri_ptmaterialpolicycache)
	{
		combinedGpuMaterials.clear();
		mCombinedMaterialProduct.InvalidateTrackedOutput();
	}
	deferredTextureMaterialIndices.clear();
	nri_scene::ClearGeometryRetainingCapacity(mSelectLocalPlayerReflectionGeometryScratch);
	nri_scene::ClearGeometryRetainingCapacity(actorFilteredDynamicGeometry);
	nri_scene::ClearGeometryRetainingCapacity(mSelectOverlayGeometryScratch);
	nri_scene::ClearMaterialBridgeRetainingCapacity(mSelectOverlayMaterialBridgeScratch);
	mSelectTopLevelInstanceScratch.clear();
	mSelectSceneInstanceScratch.clear();
	mSelectCapturedTopLevelInstanceScratch.clear();
	mSelectCapturedSceneInstanceScratch.clear();
	mSelectedDynamicOverlayBlasOccurrences.clear();
	auto& selectedDynamicOverlayBlasOccurrences = mSelectDynamicOverlayOccurrenceScratch;
	selectedDynamicOverlayBlasOccurrences.clear();
	const nri_scene::SceneView*& activeSceneView = frame.activeSceneView;
	const nri_scene::GeometryData*& activeGeometry = frame.activeGeometry;
	const std::vector<nri_scene::MaterialData>*& activeGpuMaterials = frame.activeGpuMaterials;
	const nri_scene::MaterialBridgeData*& activeMaterialBridge = frame.activeMaterialBridge;
	const nri_scene::SceneView* sceneLightCapturedView = nullptr;
	const nri_scene::MaterialBridgeData* sceneLightCapturedMaterials = nullptr;
	const nri_scene::SceneView* sceneLightDynamicView = nullptr;
	const nri_scene::MaterialBridgeData* sceneLightDynamicMaterials = nullptr;
	nri_scene::SceneView& localPlayerReflectionSceneView = frame.localPlayerReflectionSceneView;
	nri_scene::SceneView& surfaceLightSceneView = frame.surfaceLightSceneView;
	nri_scene::SceneView& sceneLightMergedDynamicSceneView = frame.sceneLightMergedDynamicSceneView;
	nri_scene::SceneView& mergedDynamicSceneView = frame.mergedDynamicSceneView;
	const nri_scene::SceneView*& activeDynamicSceneView = frame.activeDynamicSceneView;
	const nri_scene::GeometryData*& activeDynamicGeometry = frame.activeDynamicGeometry;
	const nri_scene::MaterialBridgeData*& activeDynamicMaterials = frame.activeDynamicMaterials;
	nri_scene::GeometryData& localPlayerReflectionGeometry = mSelectLocalPlayerReflectionGeometryScratch;
	NRILocalPlayerReflectionCaptureStats localPlayerReflectionCaptureStats = {};
	nri_scene::GeometryBuildTraceStats localPlayerReflectionGeometryTraceStats = {};
	auto& sceneUploadDomainSpans = frame.uploadDomainSpans;
	sceneUploadDomainSpans.clear();
	const NRISmokeSettings workloadMaskSmokeSettings = BuildNRISmokeSettingsFromCVars();
	NRIOccurrenceWorkloadMaskFacts workloadMaskFacts = {};
	workloadMaskFacts.enabled = (bool)nri_ptoccurrenceworkloadmasks;
	// Smoke can fall back to force-opaque shadow visibility even with filtered
	// visibility requested: final descriptor readiness is resolved after TLAS
	// assembly. Retain SHADOW until all of its consumers have a current proof.
	workloadMaskFacts.shadowRemovalPermitted = !workloadMaskSmokeSettings.enabled;
	// SmokeTraceIndirectClosest deliberately does not reject ReflectionOnly.
	workloadMaskFacts.giRemovalPermitted = !workloadMaskSmokeSettings.enabled || !workloadMaskSmokeSettings.indirect;
	mLastPerfShellTraceStats.occurrenceWorkloadMasks.facts = workloadMaskFacts;
	uint32_t activeStaticProbePrimitiveCount = 0;
	EmissiveSamplingBuildContext emissiveSamplingContext = {};
	NRIActorOccurrenceFrame actorOccurrenceFrame = {};
	bool actorOccurrenceFrameAvailable = false;
	uint32_t actorDynamicTlasInstanceIndex = UINT32_MAX;
	uint32_t actorDynamicTlasMask = 0u;
	bool sceneLightUsesStaticMapScene = false;
	bool hasSurfaceLightOverlayForFrame = false;
	nri_scene::SceneDebugStats& activeStats = frame.activeStats;
	bool& paletteReady = frame.paletteReady;
	bool& texturesReady = frame.texturesReady;
	bool& buffersReady = frame.buffersReady;
	bool& accelerationReady = frame.accelerationReady;
	uint32_t combinedOverlayMaterialOffset = 0;
	bool& usingPersistentDynamicEmissiveCache = frame.usingPersistentDynamicEmissiveCache;
	bool liveDynamicHasEmissive = false;
	bool hasPersistentVoxelBatch = false;
	bool appendPersistentVoxelSceneLights = false;
	uint32_t selectedStaticSceneInstanceCount = 0;
	uint32_t selectedDynamicSceneInstanceCount = 0;
	uint32_t selectedPersistentVoxelSceneInstanceCount = 0;
	uint32_t selectedSceneInstanceCount = 0;
	uint32_t selectedTlasInstanceCount = 0;
	const auto currentTraceBindingsReady = [&]()
	{
		const NRIWorldTlasFrameSlot& worldTlas = GetCurrentWorldTlasFrameSlot();
		const uint32_t queuedFrameIndex = GetCurrentQueuedFrameIndex();
		return
			worldTlas.publicationValid &&
			worldTlas.accelerationStructure.accelerationStructure != nullptr &&
			worldTlas.accelerationStructure.descriptor != nullptr &&
			worldTlas.publishedMapEpoch == mMapWorld.buildSerial &&
			worldTlas.publishedBuildEpoch == mStaticMapScene.buildSerial &&
			GetCurrentSceneTextureSet() != nullptr &&
			queuedFrameIndex < mSceneTextureSetHashValid.size() &&
			mSceneTextureSetHashValid[queuedFrameIndex] != 0 &&
			GetCurrentSceneDataSet() != nullptr &&
			IsCurrentSceneDataDescriptorsInitialized();
	};
	{
		ScopedPtPerfTimer sceneSelectTimer(mLastPerfShellTraceStats.sceneSelectMs);
		const bool staticMapSceneReady = allowStaticMapScene && [&]()
		{
			ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectStaticMapMs);
			return EnsureStaticMapScene();
		}();
		NRISceneFramePathSelectionInputs pathSelectionInputs = {};
		pathSelectionInputs.allowStaticMapScene = allowStaticMapScene;
		pathSelectionInputs.staticMapSceneReady = staticMapSceneReady;
		const NRISceneFramePathSelectionResult pathSelection = SelectNRISceneFramePath(pathSelectionInputs);
		const bool hasStaticMapScene = pathSelection.hasStaticMapScene;
		if (hasStaticMapScene)
		{
			sceneLightUsesStaticMapScene = true;
			emissiveSamplingContext.staticGeometry = &mStaticMapScene.geometry;
			mUsedStaticMapSceneLastFrame = true;
			activeSceneView = &mStaticMapScene.sceneView;
			activeGeometry = &mStaticMapScene.geometry;
			activeGpuMaterials = &mStaticMapScene.gpuMaterials;
			activeMaterialBridge = &mStaticMapScene.materialBridge;
			activeStaticProbePrimitiveCount = (uint32_t)mStaticMapScene.geometry.primitives.size();
			activeStats = mStaticMapScene.sceneView.stats;

			bool residentStaticWorldGeometryChanged = false;
			NRISceneFrameOverlayDeferralInputs deferralInputs = {};
			deferralInputs.uploadedStaticMapSceneLastFrame = mUploadedStaticMapSceneLastFrame;
			deferralInputs.builtStaticMapSceneASLastFrame = mBuiltStaticMapSceneASLastFrame;
			const NRISceneFrameOverlayDeferralResult deferral = SelectNRISceneFrameOverlayDeferral(deferralInputs);
			const bool deferOverlayThisFrame = deferral.deferOverlayThisFrame;
			const bool hasRuntimeSpaceLinkOverlay = !deferOverlayThisFrame && [&]()
			{
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.runtimeSpaceLinkMs);
				return BuildRuntimeSpaceLinkOverlay(di, runtimeSpaceLinkGeometry, runtimeSpaceLinkMaterialBridge);
			}();
			mLastPerfShellTraceStats.runtimeSpaceLinkPrimitiveCount = (uint32_t)runtimeSpaceLinkGeometry.primitives.size();
			mLastPerfShellTraceStats.runtimeSpaceLinkMaterialCount = (uint32_t)runtimeSpaceLinkMaterialBridge.materials.size();
			const bool hasRuntimeMutationOverlay = [&]()
			{
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.runtimeMutationMs);
				const bool hasOverlay = mRuntimeMutation.BuildFrameOverlay(
					NRIRuntimeMutationSystem::BuildOverlayServices(*this),
					runtimeMutationFrame);
				residentStaticWorldGeometryChanged = runtimeMutationFrame.residentStaticSceneChanged;
				return hasOverlay;
			}();
			// Recovery can defer a static rebuild while it finishes GPU work.
			// The scene selected before mutation is no longer publishable.
			if (!mStaticMapScene.valid)
			{
				if (preserveHistory)
					RestoreRenderSceneHistorySnapshot(history);
				return false;
			}
			mLastPerfShellTraceStats.sceneReusePresentationGeneration = inputs.presentationGeneration;
			mLastPerfShellTraceStats.sceneReuseSimulationGeneration = inputs.simulationGeneration;
			mLastPerfShellTraceStats.sceneReuseEngineGeneration = inputs.engineUpdateGeneration;
			mLastPerfShellTraceStats.sceneReuseMapBuildSerial = mMapWorld.buildSerial;
			mLastPerfShellTraceStats.sceneReuseTicksExecuted = inputs.ticksExecutedThisPresentation;
			mLastPerfShellTraceStats.sceneReuseZeroTickCandidate = inputs.ticksExecutedThisPresentation == 0 ? 1u : 0u;
			const bool hasDynamicScene = !deferOverlayThisFrame && [&]()
			{
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.dynamicCaptureMs);
				(void)nri_scene::ConsumeDynamicCapturePerfStats();
				const bool captured = nri_scene::CaptureDynamicScene(di, dynamicSceneView);
				const nri_scene::DynamicCapturePerfStats captureStats = nri_scene::ConsumeDynamicCapturePerfStats();
				mLastPerfShellTraceStats.dynamicCaptureCalls += captureStats.calls;
				mLastPerfShellTraceStats.dynamicCaptureWallSurfaces += captureStats.wallSurfaces;
				mLastPerfShellTraceStats.dynamicCaptureFlatSurfaces += captureStats.flatSurfaces;
				mLastPerfShellTraceStats.dynamicCaptureSpriteSurfaces += captureStats.spriteSurfaces;
				mLastPerfShellTraceStats.dynamicCaptureVoxelProxySurfaces += captureStats.voxelProxySurfaces;
				mLastPerfShellTraceStats.dynamicCaptureUnsupportedModelSurfaces += captureStats.unsupportedModelSurfaces;
				mLastPerfShellTraceStats.dynamicCaptureVoxelCacheStores += captureStats.voxelCacheStores;
				mLastPerfShellTraceStats.dynamicCaptureVoxelCacheRebuilds += captureStats.voxelCacheRebuilds;
				mLastPerfShellTraceStats.dynamicCaptureVoxelCacheDeferred += captureStats.voxelCacheDeferred;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMeshBuilds += captureStats.voxelMeshCacheBuilds;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMeshDeferred += captureStats.voxelMeshCacheDeferred;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMeshHits += captureStats.voxelMeshCacheHits;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMeshMisses += captureStats.voxelMeshCacheMisses;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMeshInvalid += captureStats.voxelMeshCacheInvalid;
				mLastPerfShellTraceStats.dynamicCaptureVoxelCanonicalSurfaceBuilds += captureStats.voxelCanonicalSurfaceBuilds;
				mLastPerfShellTraceStats.dynamicCaptureVoxelCanonicalSurfaceHits += captureStats.voxelCanonicalSurfaceHits;
				mLastPerfShellTraceStats.dynamicCaptureVoxelCanonicalSurfaceInvalid += captureStats.voxelCanonicalSurfaceInvalid;
				mLastPerfShellTraceStats.dynamicCaptureVoxelDuplicationAuditCalls += captureStats.voxelDuplicationAuditCalls;
				mLastPerfShellTraceStats.dynamicCaptureVoxelDuplicationAuditEntriesScanned += captureStats.voxelDuplicationAuditEntriesScanned;
				mLastPerfShellTraceStats.dynamicCaptureVoxelDuplicationAuditTemporaryContainersBuilt += captureStats.voxelDuplicationAuditTemporaryContainersBuilt;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceCalls += captureStats.voxelMaintenanceCalls;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceSimulationSkips += captureStats.voxelMaintenanceSimulationSkips;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceLegacyReconciles += captureStats.voxelMaintenanceLegacyReconciles;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceDeltaReconciles += captureStats.voxelMaintenanceDeltaReconciles;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceReasonMask |= captureStats.voxelMaintenanceReasonMask;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceLiveActorsEnumerated += captureStats.voxelMaintenanceLiveActorsEnumerated;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceCacheEntriesScanned += captureStats.voxelMaintenanceCacheEntriesScanned;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceRemovals += captureStats.voxelMaintenanceRemovals;
				mLastPerfShellTraceStats.dynamicCaptureVoxelMaintenanceTransformSyncs += captureStats.voxelMaintenanceTransformSyncs;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleEventsApplied += captureStats.voxelLifecycleEventsApplied;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleEventsDiscarded += captureStats.voxelLifecycleEventsDiscarded;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleInsertEvents += captureStats.voxelLifecycleInsertEvents;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleRemoveEvents += captureStats.voxelLifecycleRemoveEvents;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleStatEvents += captureStats.voxelLifecycleStatEvents;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleResetEvents += captureStats.voxelLifecycleResetEvents;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleOverflows += captureStats.voxelLifecycleOverflows;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleRemovalEntriesMarked += captureStats.voxelLifecycleRemovalEntriesMarked;
				mLastPerfShellTraceStats.dynamicCaptureModelActorCandidates += captureStats.modelActorCandidates;
				mLastPerfShellTraceStats.dynamicCaptureModelActorSorted += captureStats.modelActorSorted;
				mLastPerfShellTraceStats.dynamicCaptureModelActorSortSkipped += captureStats.modelActorSortSkipped;
				mLastPerfShellTraceStats.dynamicCaptureModelScratchReuses += captureStats.modelScratchReuses;
				mLastPerfShellTraceStats.dynamicCaptureModelScratchGrows += captureStats.modelScratchGrows;
				mLastPerfShellTraceStats.dynamicCaptureModelScratchFallbacks += captureStats.modelScratchFallbacks;
				mLastPerfShellTraceStats.dynamicCaptureModelBudgetTruncations += captureStats.modelBudgetTruncations;
				mLastPerfShellTraceStats.dynamicCaptureModelSurfaceBuilds += captureStats.modelSurfaceBuilds;
				mLastPerfShellTraceStats.voxelCacheActorEntries = dynamicSceneView.stats.voxelCacheEntries;
				mLastPerfShellTraceStats.voxelCacheActorSurfaces = dynamicSceneView.stats.voxelCacheActorSurfaces;
				mLastPerfShellTraceStats.voxelCacheUniqueMeshKeys = dynamicSceneView.stats.voxelCacheUniqueMeshKeys;
				mLastPerfShellTraceStats.voxelCacheUniqueMaterialKeys = dynamicSceneView.stats.voxelCacheUniqueMaterialKeys;
				mLastPerfShellTraceStats.voxelCacheLocalSpaceSurfaces = dynamicSceneView.stats.voxelCacheLocalSpaceSurfaces;
				mLastPerfShellTraceStats.voxelCacheBakedTransformSurfaces = dynamicSceneView.stats.voxelCacheBakedTransformSurfaces;
				mLastPerfShellTraceStats.voxelCacheUnknownSpaceSurfaces = dynamicSceneView.stats.voxelCacheUnknownSpaceSurfaces;
				mLastPerfShellTraceStats.voxelCacheTransformKeyedSurfaces = dynamicSceneView.stats.voxelCacheTransformKeyedSurfaces;
				mLastPerfShellTraceStats.voxelCacheUniqueTransformBases = dynamicSceneView.stats.voxelCacheUniqueTransformBases;
				mLastPerfShellTraceStats.voxelCacheInvariantWarnings = dynamicSceneView.stats.voxelCacheInvariantWarnings;
				mLastPerfShellTraceStats.voxelCacheActorPrimitives = dynamicSceneView.stats.voxelCachePrimitives;
				mLastPerfShellTraceStats.voxelCacheDuplicatedVertexBytes = dynamicSceneView.stats.voxelCacheDuplicatedVertexBytes;
				mLastPerfShellTraceStats.voxelCacheDuplicatedIndexBytes = dynamicSceneView.stats.voxelCacheDuplicatedIndexBytes;
				mLastPerfShellTraceStats.voxelCacheDuplicatedPrimitiveBytes = dynamicSceneView.stats.voxelCacheDuplicatedPrimitiveBytes;
				mLastPerfShellTraceStats.voxelCacheDuplicatedTotalBytes = dynamicSceneView.stats.voxelCacheDuplicatedTotalBytes;
				mLastPerfShellTraceStats.voxelCacheDuplicateTopCount = dynamicSceneView.stats.voxelCacheDuplicateTopCount;
				mLastPerfShellTraceStats.voxelCacheDuplicateTopEntries = dynamicSceneView.stats.voxelCacheDuplicateTopEntries;
				mLastPerfShellTraceStats.dynamicVoxelEscapeActorCount = dynamicSceneView.stats.dynamicVoxelEscapeActorCount;
				mLastPerfShellTraceStats.dynamicVoxelEscapeEligibleActorCount = dynamicSceneView.stats.dynamicVoxelEscapeEligibleActorCount;
				mLastPerfShellTraceStats.dynamicVoxelEscapeForcedActorCount = dynamicSceneView.stats.dynamicVoxelEscapeForcedActorCount;
				mLastPerfShellTraceStats.dynamicVoxelEscapePrimitiveCount = dynamicSceneView.stats.dynamicVoxelEscapePrimitiveCount;
				mLastPerfShellTraceStats.dynamicVoxelEscapeVertexBytes = dynamicSceneView.stats.dynamicVoxelEscapeVertexBytes;
				mLastPerfShellTraceStats.dynamicVoxelEscapeIndexBytes = dynamicSceneView.stats.dynamicVoxelEscapeIndexBytes;
				mLastPerfShellTraceStats.dynamicVoxelEscapePrimitiveBytes = dynamicSceneView.stats.dynamicVoxelEscapePrimitiveBytes;
				mLastPerfShellTraceStats.dynamicVoxelEscapeMaterialBytes = dynamicSceneView.stats.dynamicVoxelEscapeMaterialBytes;
				mLastPerfShellTraceStats.dynamicVoxelEscapeTotalBytes = dynamicSceneView.stats.dynamicVoxelEscapeTotalBytes;
				mLastPerfShellTraceStats.dynamicVoxelExpectedEscapeActorCount = dynamicSceneView.stats.dynamicVoxelExpectedEscapeActorCount;
				mLastPerfShellTraceStats.dynamicVoxelUnexpectedEscapeActorCount = dynamicSceneView.stats.dynamicVoxelUnexpectedEscapeActorCount;
				mLastPerfShellTraceStats.dynamicVoxelExpectedEscapePrimitiveCount = dynamicSceneView.stats.dynamicVoxelExpectedEscapePrimitiveCount;
				mLastPerfShellTraceStats.dynamicVoxelUnexpectedEscapePrimitiveCount = dynamicSceneView.stats.dynamicVoxelUnexpectedEscapePrimitiveCount;
				mLastPerfShellTraceStats.dynamicVoxelExpectedEscapeTotalBytes = dynamicSceneView.stats.dynamicVoxelExpectedEscapeTotalBytes;
				mLastPerfShellTraceStats.dynamicVoxelUnexpectedEscapeTotalBytes = dynamicSceneView.stats.dynamicVoxelUnexpectedEscapeTotalBytes;
				mLastPerfShellTraceStats.dynamicVoxelEscapeTopCount = dynamicSceneView.stats.dynamicVoxelEscapeTopCount;
				mLastPerfShellTraceStats.dynamicVoxelEscapeTopEntries = dynamicSceneView.stats.dynamicVoxelEscapeTopEntries;
				mLastPerfShellTraceStats.dynamicVoxelUnexpectedEscapeTopCount = dynamicSceneView.stats.dynamicVoxelUnexpectedEscapeTopCount;
				mLastPerfShellTraceStats.dynamicVoxelUnexpectedEscapeTopEntries = dynamicSceneView.stats.dynamicVoxelUnexpectedEscapeTopEntries;
				mLastPerfShellTraceStats.dynamicCaptureCountMs += captureStats.countMs;
				mLastPerfShellTraceStats.dynamicCaptureWallsMs += captureStats.wallsMs;
				mLastPerfShellTraceStats.dynamicCaptureFlatsMs += captureStats.flatsMs;
				mLastPerfShellTraceStats.dynamicCaptureFacingSpritesMs += captureStats.facingSpritesMs;
				mLastPerfShellTraceStats.dynamicCaptureModelSpritesMs += captureStats.modelSpritesMs;
				mLastPerfShellTraceStats.dynamicCaptureModelClassifyMs += captureStats.modelClassifyMs;
				mLastPerfShellTraceStats.dynamicCaptureModelMeshMs += captureStats.modelMeshMs;
				mLastPerfShellTraceStats.dynamicCaptureModelMeshBuildMs += captureStats.modelMeshBuildMs;
				mLastPerfShellTraceStats.dynamicCaptureModelSurfaceMs += captureStats.modelSurfaceMs;
				mLastPerfShellTraceStats.dynamicCaptureModelSortMs += captureStats.modelSortMs;
				mLastPerfShellTraceStats.dynamicCaptureModelStoreMs += captureStats.modelStoreMs;
				mLastPerfShellTraceStats.dynamicCaptureVoxelFrameMs += captureStats.voxelFrameMs;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLifecycleMs += captureStats.voxelLifecycleMs;
				mLastPerfShellTraceStats.dynamicCaptureVoxelLiveEnumerationMs += captureStats.voxelMaintenanceLiveEnumerationMs;
				mLastPerfShellTraceStats.dynamicCaptureVoxelReconcileMs += captureStats.voxelMaintenanceReconcileMs;
				mLastPerfShellTraceStats.dynamicCaptureVoxelDuplicationAuditMs += captureStats.voxelDuplicationAuditMs;
				mLastPerfShellTraceStats.dynamicCaptureStatsMs += captureStats.statsMs;
				return captured;
			}();
		const int32_t localPlayerActorIndex = ResolveNRILocalPlayerActorIndex();
		const int32_t viewpointActorIndex =
			di.Viewpoint.CameraActor != nullptr ? (int32_t)di.Viewpoint.CameraActor->GetIndex() : -1;
		const bool localPlayerPrimaryVisible =
			IsNRILocalPlayerPrimaryVisibleFromViewpoint(viewpointActorIndex, localPlayerActorIndex);
		NRISceneInstanceVisibilityContext sceneInstanceVisibilityContext = {};
		sceneInstanceVisibilityContext.localPlayerActorIndex = localPlayerActorIndex;
		sceneInstanceVisibilityContext.sectorChunkLookup = mMapWorld.sectorChunkLookup.data();
		sceneInstanceVisibilityContext.sectorChunkLookupCount =
			(uint32_t)mMapWorld.sectorChunkLookup.size();
		NRIActorOccurrencePolicyContext actorOccurrencePolicyContext = {};
		NRIPersistentVoxelTlasServices persistentVoxelEligibilityServices = {};
		persistentVoxelEligibilityServices.user = this;
		persistentVoxelEligibilityServices.getAccelerationStructureHandle = [](void* user, const NRIAccelerationStructureResource& resource) -> uint64_t
		{
			NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
			return resource.accelerationStructure != nullptr ?
				renderer->mFrameBuffer->mRayTracing.GetAccelerationStructureHandle(*resource.accelerationStructure) :
				0ull;
		};
		const bool residentLocalPlayerVoxelReady =
			mPersistentVoxels.IsIndirectOnlyActorTlasAppendEligible(
				localPlayerActorIndex,
				(uint32_t)mFrameIndex,
				persistentVoxelSettings,
				persistentVoxelEligibilityServices);
		NRILocalPlayerReflectionCaptureResult localPlayerReflectionResult = {};
		bool hasLocalPlayerReflectionScene = !deferOverlayThisFrame && [&]()
		{
			ScopedPtPerfTimer localPlayerReflectionTimer(mLastPerfShellTraceStats.localPlayerReflectionCaptureMs);
			NRILocalPlayerReflectionCaptureRequest request = {};
			request.drawInfo = &di;
			request.rebuildSceneViewStats = RebuildSceneViewStats;
			request.residentVoxelReady = residentLocalPlayerVoxelReady;
			request.localPlayerPrimaryVisible = localPlayerPrimaryVisible;
			localPlayerReflectionResult =
				CaptureNRILocalPlayerReflectionDynamicScene(request, localPlayerReflectionSceneView);
			localPlayerReflectionCaptureStats = localPlayerReflectionResult.stats;
			return localPlayerReflectionResult.captured;
		}();
		const bool hasResidentLocalPlayerVoxel =
			localPlayerReflectionResult.currentVoxel && residentLocalPlayerVoxelReady;
		// Capture precedes the admission pump. Promote only an instance that was
		// already resident so the focused fallback remains the sole primary owner
		// during the one-frame residency handoff.
		sceneInstanceVisibilityContext.localPlayerPrimaryVisible =
			localPlayerPrimaryVisible && hasResidentLocalPlayerVoxel;
		if ((int)perf_looptraceframes > 0 || (int)nri_pttraceframes > 0)
		{
			Printf("PERF pt local player voxel route NRI: frame=%llu actor=%d view_actor=%d primary_visible=%u current_voxel=%u resident=%u second_scene=%u\n",
				(unsigned long long)mFrameIndex,
				localPlayerActorIndex,
				viewpointActorIndex,
				localPlayerPrimaryVisible ? 1u : 0u,
				localPlayerReflectionResult.currentVoxel ? 1u : 0u,
				hasResidentLocalPlayerVoxel ? 1u : 0u,
				hasLocalPlayerReflectionScene ? 1u : 0u);
			Printf("PERF pt local player voxel author NRI: frame=%llu setup=%.3f animate=%.3f dispatch=%.3f cache=%.3f release=%.3f total=%.3f\n",
				(unsigned long long)mFrameIndex,
				localPlayerReflectionCaptureStats.drawInfoSetupMs,
				localPlayerReflectionCaptureStats.processSpritesMs,
				localPlayerReflectionCaptureStats.dispatchSpritesMs,
				localPlayerReflectionCaptureStats.cacheCaptureMs,
				localPlayerReflectionCaptureStats.drawInfoReleaseMs,
				mLastPerfShellTraceStats.localPlayerReflectionCaptureMs);
		}
		if (hasDynamicScene)
		{
			{
				Clocker clock(NriPTGeometryBuild);
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.geometryBuildDynamicLiveMs);
				nri_scene::BuildGeometry(dynamicSceneView, dynamicGeometry, nullptr, true,
					collectDynamicProductLayout ? &dynamicGeometryLayout : nullptr);
				AssignGeometryPortalIndices(mMapWorld, dynamicGeometry);
			}
			mLastPerfShellTraceStats.geometryBuildDynamicLivePrimitives += (uint32_t)dynamicGeometry.primitives.size();

			if (!dynamicGeometry.primitives.empty())
			{
				{
					Clocker clock(NriPTMaterialBuild);
					BuildMaterialsWithActorOverrides(dynamicSceneView, dynamicMaterialBridge, "dynamic_live",
						collectDynamicProductLayout ? &dynamicMaterialLayout : nullptr);
				}
			}

			sceneLightDynamicView = &dynamicSceneView;
			sceneLightDynamicMaterials = &dynamicMaterialBridge;
			activeDynamicSceneView = &dynamicSceneView;
			activeDynamicGeometry = &dynamicGeometry;
			activeDynamicMaterials = &dynamicMaterialBridge;
			liveDynamicHasEmissive = [&]()
			{
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.persistentDynamicMs);
				return mSceneLights.RebuildPersistentDynamicEmissiveCache(
					dynamicSceneView,
					dynamicMaterialBridge,
					BuildPersistentDynamicEmissiveCacheServices());
			}();
		}
		if (hasLocalPlayerReflectionScene)
		{
			{
				Clocker clock(NriPTGeometryBuild);
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.geometryBuildLocalPlayerReflectionMs);
				{
					ScopedPtPerfTimer buildTimer(mLastPerfShellTraceStats.localPlayerReflectionGeometryBuildMs);
					nri_scene::BuildGeometry(localPlayerReflectionSceneView, localPlayerReflectionGeometry, &localPlayerReflectionGeometryTraceStats, true);
				}
				{
					ScopedPtPerfTimer portalTimer(mLastPerfShellTraceStats.localPlayerReflectionPortalAssignMs);
					AssignGeometryPortalIndices(mMapWorld, localPlayerReflectionGeometry);
				}
				mLastPerfShellTraceStats.localPlayerReflectionGeometryBuildWallMs = localPlayerReflectionGeometryTraceStats.wallMs;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryBuildFlatMs = localPlayerReflectionGeometryTraceStats.flatMs;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryBuildSpriteMs = localPlayerReflectionGeometryTraceStats.spriteMs;
				mLastPerfShellTraceStats.localPlayerReflectionCaptureRawFacingSprites = localPlayerReflectionCaptureStats.rawFacingSprites;
				mLastPerfShellTraceStats.localPlayerReflectionCaptureRawVoxelSprites = localPlayerReflectionCaptureStats.rawVoxelSprites;
				mLastPerfShellTraceStats.localPlayerReflectionCaptureSurfaces = localPlayerReflectionCaptureStats.capturedSurfaceCount;
				mLastPerfShellTraceStats.localPlayerReflectionCaptureMatchingActorSurfaces = localPlayerReflectionCaptureStats.capturedMatchingActorSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionCaptureOtherActorSurfaces = localPlayerReflectionCaptureStats.capturedOtherActorSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionCaptureActorlessSurfaces = localPlayerReflectionCaptureStats.capturedActorlessSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionCaptureFilteredSurfaces = localPlayerReflectionCaptureStats.filteredSurfaceCount;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryWallSurfaces = localPlayerReflectionGeometryTraceStats.wallSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryFlatSurfaces = localPlayerReflectionGeometryTraceStats.flatSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionGeometrySpriteSurfaces = localPlayerReflectionGeometryTraceStats.spriteSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryIndexedSurfaces = localPlayerReflectionGeometryTraceStats.indexedSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryTriangleFanSurfaces = localPlayerReflectionGeometryTraceStats.triangleFanSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionGeometrySpriteStripSurfaces = localPlayerReflectionGeometryTraceStats.spriteStripSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionGeometrySkippedSurfaces = localPlayerReflectionGeometryTraceStats.skippedSurfaces;
				mLastPerfShellTraceStats.localPlayerReflectionGeometrySourceVertices = localPlayerReflectionGeometryTraceStats.sourceVertexCount;
				mLastPerfShellTraceStats.localPlayerReflectionGeometrySourceIndices = localPlayerReflectionGeometryTraceStats.sourceIndexCount;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryVertexGrowths = localPlayerReflectionGeometryTraceStats.vertexCapacityGrowths;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryIndexGrowths = localPlayerReflectionGeometryTraceStats.indexCapacityGrowths;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryPrimitiveGrowths = localPlayerReflectionGeometryTraceStats.primitiveCapacityGrowths;
				mLastPerfShellTraceStats.localPlayerReflectionGeometryProvenanceGrowths = localPlayerReflectionGeometryTraceStats.provenanceCapacityGrowths;
			}

			if (!localPlayerReflectionGeometry.primitives.empty())
			{
				Clocker clock(NriPTMaterialBuild);
				ScopedPtPerfTimer materialTimer(mLastPerfShellTraceStats.localPlayerReflectionMaterialBuildMs);
				BuildMaterialsWithActorOverrides(localPlayerReflectionSceneView, localPlayerReflectionMaterialBridge, "local_player_reflection");
			}
		}

		hasPersistentVoxelBatch = !deferOverlayThisFrame && [&]()
		{
			ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectPersistentVoxelBatchMs);
			const auto residencyBudget = GetPersistentVoxelBudgetSnapshot();
			{
				ScopedPtPerfTimer admissionPumpTimer(mLastPerfShellTraceStats.sceneSelectPersistentVoxelAdmissionPumpMs);
				mPersistentVoxels.PumpAdmissionQueue(
					"runtime",
					mMapWorld.buildSerial,
					mFrameIndex,
					persistentVoxelSettings,
					residencyBudget.usageBytes,
					residencyBudget.budgetBytes,
					(int)nri_ptloadingtrace,
					(bool)nri_voxelstats,
					BuildNRIPersistentVoxelResetServices(*this),
					BuildNRIPersistentVoxelAdmissionServices(*this));
				const auto& voxelMaintenance = mPersistentVoxels.GetMaintenanceStats();
				const bool pressureEvaluated = voxelMaintenance.pressureEvaluatedLast;
				const bool pressureSkipped = voxelMaintenance.pressureSkippedLast;
				const uint32_t knownPressureReasonMask = (1u << 7u) - 1u;
				const bool pressureDecisionValid =
					pressureEvaluated != pressureSkipped &&
					(voxelMaintenance.pressureEvaluationReasonMaskLast & ~knownPressureReasonMask) == 0u &&
					((pressureEvaluated && voxelMaintenance.pressureEvaluationReasonMaskLast != 0u) ||
						(pressureSkipped && voxelMaintenance.pressureEvaluationReasonMaskLast == 0u)) &&
					voxelMaintenance.pressureEntriesScannedLast <= voxelMaintenance.registryEntries;
				if (pressureDecisionValid)
				{
					mLastPerfShellTraceStats.persistentVoxelPressureReason =
						voxelMaintenance.pressureEvaluationReasonMaskLast;
					mLastPerfShellTraceStats.persistentVoxelPressureFlags =
						(pressureEvaluated ? 1u : 0u) |
						(pressureSkipped ? 2u : 0u) |
						(voxelMaintenance.pressureProtectionBlockedLast ? 4u : 0u);
					mLastPerfShellTraceStats.persistentVoxelPressureAdmissionRows =
						voxelMaintenance.pressureEntriesScannedLast;
					mLastPerfShellTraceStats.persistentVoxelPressureResourceRows =
						voxelMaintenance.pressureResourceRowsScannedLast;
				}
			}
			mActorRepresentations.PrepareTextures(mFrameIndex, mPersistentVoxels, *mFrameBuffer, mSceneTextures,
				this, [](void* user, nri_scene::SceneView& scene, nri_scene::MaterialBridgeData& materials)
				{
					static_cast<NRIRenderer*>(user)->BuildMaterialsWithActorOverrides(scene, materials, "actor_fallback_preflight");
				}, GetResolvedLightOverlaySet().resolvedGeneration);
			const bool ready = EnsurePersistentVoxelBatch();
			// The current actor batch can publish the family's final missing mesh.
			// Check its texture closure against that same geometry snapshot.
			NRIPrepareEnemyFamilyTextures(mFrameIndex, mPersistentVoxels, persistentVoxelSettings, *mFrameBuffer, mSceneTextures);
			if (ready) PrepareEnemyMaterialBacking(persistentVoxelSettings);
			return ready;
		}();

		const NRISpatialAbsenceSnapshot& actorSpatialSnapshot = mSpatialAbsenceGate.GetSnapshot();
		uint32_t actorContextRisks = NRI_ACTOR_CONTEXT_RISK_NONE;
		if (localPlayerActorIndex < 0 || viewpointActorIndex != localPlayerActorIndex)
		{
			actorContextRisks |= NRI_ACTOR_CONTEXT_RISK_NON_PLAYER_CAMERA;
		}
		if (actorSpatialSnapshot.rootSectorIndices.size() != 1u)
		{
			actorContextRisks |= NRI_ACTOR_CONTEXT_RISK_MULTIPLE_ROOTS;
		}
		if (!mMapWorld.portals.empty())
		{
			actorContextRisks |= NRI_ACTOR_CONTEXT_RISK_PORTAL_GRAPH;
		}
		const bool reachedPlainMirror = std::any_of(
			mMapWorld.mirrorWallIndices.begin(), mMapWorld.mirrorWallIndices.end(),
			[&actorSpatialSnapshot](uint32_t wallIndex)
			{
				return std::binary_search(
					actorSpatialSnapshot.reachedWallIndices.begin(),
					actorSpatialSnapshot.reachedWallIndices.end(),
					wallIndex);
			});
		if (reachedPlainMirror)
		{
			actorContextRisks |= NRI_ACTOR_CONTEXT_RISK_REACHED_MIRROR;
		}
		const bool runtimeLinkRisk =
			hasRuntimeSpaceLinkOverlay ||
			mRuntimeSpaceLinkLastFrame.active ||
			mRuntimeSpaceLinkLastFrame.geoEffectActive ||
			mRuntimeSpaceLinkLastFrame.linkCount != 0u ||
			mRuntimeSpaceLinkLastFrame.translatedChunkCount != 0u ||
			mRuntimeSpaceLinkLastFrame.unresolvedRuntimePortalCount != 0u;
		if (runtimeLinkRisk)
		{
			actorContextRisks |= NRI_ACTOR_CONTEXT_RISK_RUNTIME_LINK;
		}
		actorOccurrencePolicyContext.enabled = persistentVoxelSettings.actorAbsenceGateEnabled;
		actorOccurrencePolicyContext.logicalMainRoot =
			!inputs.preserveHistory && localPlayerActorIndex >= 0 &&
			viewpointActorIndex == localPlayerActorIndex &&
			actorSpatialSnapshot.rootSectorIndices.size() == 1u;
		actorOccurrencePolicyContext.contextRiskFlags = actorContextRisks;
		actorOccurrencePolicyContext.frameIndex = mFrameIndex;
		actorOccurrencePolicyContext.mapWorld = &mMapWorld;
		actorOccurrencePolicyContext.spatialSnapshot = &actorSpatialSnapshot;
		mPersistentVoxels.EvaluateActorOccurrencePolicies(
			mFrameIndex,
			actorOccurrencePolicyContext);

		PersistentDynamicSurfaceStats persistentDynamicStats = {};
		{
			ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectPersistentEmissiveMs);
			mSceneLights.PrunePersistentDynamicEmissiveCacheToLiveActors(BuildPersistentDynamicEmissiveCacheServices());
			NRIAuditEmissiveCensus(mSceneLights);
			persistentDynamicStats = mSceneLights.GatherPersistentDynamicEmissiveSurfaceStats();
			mSceneLights.UpdatePersistentDynamicEmissiveHighWaterStats(persistentDynamicStats);
		}
		mLastPerfShellTraceStats.persistentDynamicActorSurfaceCount = persistentDynamicStats.actorSurfaceCount;
		mLastPerfShellTraceStats.persistentDynamicNonActorSurfaceCount = persistentDynamicStats.nonActorSurfaceCount;
		mLastPerfShellTraceStats.persistentDynamicWallSurfaceCount = persistentDynamicStats.wallSurfaceCount;
		mLastPerfShellTraceStats.persistentDynamicFlatSurfaceCount = persistentDynamicStats.flatSurfaceCount;
		mLastPerfShellTraceStats.persistentDynamicSpriteSurfaceCount = persistentDynamicStats.spriteSurfaceCount;
		const PersistentDynamicEmissiveHighWaterStats& persistentDynamicHighWater = mSceneLights.GetPersistentDynamicEmissiveHighWaterStats();
		mLastPerfShellTraceStats.persistentDynamicHighWaterSurfaceCount = persistentDynamicHighWater.surfaceCount;
		mLastPerfShellTraceStats.persistentDynamicHighWaterPrimitiveCount = persistentDynamicHighWater.primitiveCount;
		mLastPerfShellTraceStats.persistentDynamicHighWaterMaterialCount = persistentDynamicHighWater.materialCount;
		mLastPerfShellTraceStats.persistentDynamicHighWaterActorSurfaceCount = persistentDynamicHighWater.surfaceStats.actorSurfaceCount;
		mLastPerfShellTraceStats.persistentDynamicHighWaterSpriteSurfaceCount = persistentDynamicHighWater.surfaceStats.spriteSurfaceCount;

		const PersistentDynamicEmissiveCache& persistentDynamicCache = mSceneLights.GetPersistentDynamicEmissiveCache();
		const bool shouldUsePersistentDynamicEmissive = persistentDynamicCache.valid;
		if (shouldUsePersistentDynamicEmissive)
		{
			usingPersistentDynamicEmissiveCache = true;
			if (hasDynamicScene)
			{
				if (BuildRetainedDynamicEmissiveProduct(frame, dynamicGeometryLayout, dynamicMaterialLayout, RebuildSceneViewStats))
				{
					activeDynamicSceneView = &mergedDynamicSceneView;
					activeDynamicGeometry = &mergedDynamicGeometry;
					activeDynamicMaterials = &mergedDynamicMaterialBridge;
				}
			}
			else
			{
				activeDynamicSceneView = &persistentDynamicCache.sceneView;
				activeDynamicGeometry = &persistentDynamicCache.geometry;
				activeDynamicMaterials = &persistentDynamicCache.materialBridge;
			}

			if (activeDynamicSceneView != nullptr && activeDynamicMaterials != nullptr)
			{
				sceneLightDynamicView = activeDynamicSceneView;
				sceneLightDynamicMaterials = activeDynamicMaterials;
			}
		}

		// Select the cheap representation before uploading the dynamic scene.
		// It bypasses the retained emissive cache so promotion cannot leave a
		// historical sprite or light behind after the voxel becomes ready.
		NRIPersistentVoxelTlasServices representationServices = {};
		representationServices.user = this;
		representationServices.getAccelerationStructureHandle = [](void* user, const NRIAccelerationStructureResource& resource) -> uint64_t
		{
			auto* renderer = static_cast<NRIRenderer*>(user);
			return resource.accelerationStructure != nullptr ?
				renderer->mFrameBuffer->mRayTracing.GetAccelerationStructureHandle(*resource.accelerationStructure) : 0ull;
		};
		bool replacedReflection = false;
		const bool canReplaceReflection = mPersistentVoxels.arenaUsesRequiredLayout && hasLocalPlayerReflectionScene &&
			hasPersistentVoxelBatch && localPlayerReflectionResult.currentVoxel && !localPlayerPrimaryVisible &&
			localPlayerReflectionCaptureStats.capturedMatchingActorSurfaces &&
			!localPlayerReflectionCaptureStats.capturedOtherActorSurfaces && !localPlayerReflectionCaptureStats.capturedActorlessSurfaces;
		if (!deferOverlayThisFrame && mActorRepresentations.Build(mFrameIndex, mPersistentVoxels,
			persistentVoxelSettings, representationServices, actorOccurrencePolicyContext,
			sceneInstanceVisibilityContext, activeDynamicSceneView,
			hasLocalPlayerReflectionScene ? localPlayerActorIndex : -1, canReplaceReflection ? &replacedReflection : nullptr))
		{
			RebuildSceneViewStats(mActorRepresentations.Scene());
			BuildMaterialsWithActorOverrides(mActorRepresentations.Scene(), mActorRepresentations.Materials(), "actor_fallback");
			mActorRepresentations.FinishGeometry();
			if (!mActorRepresentations.PriorityMaterials().empty())
			{
				NRIActorRepresentationTextureResult fallbackTextures = {};
				mSceneTextures.EnsurePriorityMaterialTextures(*mFrameBuffer, mActorRepresentations.Materials(),
					mActorRepresentations.PriorityMaterials(), fallbackTextures);
			}
			activeDynamicSceneView = &mActorRepresentations.Scene();
			activeDynamicGeometry = &mActorRepresentations.Geometry();
			activeDynamicMaterials = &mActorRepresentations.Materials();
			sceneLightDynamicView = activeDynamicSceneView;
			sceneLightDynamicMaterials = activeDynamicMaterials;
		}

		if (replacedReflection) hasLocalPlayerReflectionScene = false;

		if (hasPersistentVoxelBatch && mPersistentVoxels.HasValidBatch())
		{
			appendPersistentVoxelSceneLights = true;
		}

		const std::unordered_set<int32_t>* suppressedActorIndices =
			mPersistentVoxels.GetSuppressedActorIndices(mFrameIndex);
		if (activeDynamicGeometry != nullptr && suppressedActorIndices != nullptr &&
			!suppressedActorIndices->empty())
		{
			const uint32_t removedActorPrimitives = FilterNRIActorOccurrenceGeometry(
				*activeDynamicGeometry,
				*suppressedActorIndices,
				actorFilteredDynamicGeometry);
			if (removedActorPrimitives != 0u)
			{
				activeDynamicGeometry = &actorFilteredDynamicGeometry;
			}
		}

		const bool runtimeDebugSphereBuilt = !deferOverlayThisFrame && [&]()
		{
			ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.runtimeDebugSphereMs);
			NRIDebugOverlayBuildTelemetry debugOverlayTelemetry = {};
			const bool built = mDebugOverlays.BuildRuntimeDebugSphereOverlay(
				debugSphereGeometry,
				debugSphereMaterialBridge,
				debugOverlayTelemetry,
				ShouldCollectPtPerfTiming());
			mLastPerfShellTraceStats.runtimeDebugSphereViewMs += debugOverlayTelemetry.runtimeDebugSphereViewMs;
			mLastPerfShellTraceStats.runtimeDebugSphereGeoMs += debugOverlayTelemetry.runtimeDebugSphereGeoMs;
			mLastPerfShellTraceStats.runtimeDebugSphereMaterialMs += debugOverlayTelemetry.runtimeDebugSphereMaterialMs;
			mLastPerfShellTraceStats.geometryBuildDebugSphereMs += debugOverlayTelemetry.geometryBuildDebugSphereMs;
			mLastPerfShellTraceStats.runtimeDebugSphereCount = debugOverlayTelemetry.runtimeDebugSphereCount;
			mLastPerfShellTraceStats.runtimeDebugSphereLongitudeSegments = debugOverlayTelemetry.runtimeDebugSphereLongitudeSegments;
			mLastPerfShellTraceStats.runtimeDebugSphereLatitudeSegments = debugOverlayTelemetry.runtimeDebugSphereLatitudeSegments;
			mLastPerfShellTraceStats.runtimeDebugSpherePrimitiveCount = debugOverlayTelemetry.runtimeDebugSpherePrimitiveCount;
			mLastPerfShellTraceStats.runtimeDebugSphereMaterialCount = debugOverlayTelemetry.runtimeDebugSphereMaterialCount;
			return built;
		}();
		const bool surfaceLightBuilt = !deferOverlayThisFrame && [&]()
		{
			ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectSurfaceLightMs);
			return BuildSurfaceLightOverlay(
				surfaceLightSceneView,
				surfaceLightGeometry,
				surfaceLightMaterialBridge,
				(bool)nri_ptzerotickreuse && inputs.ticksExecutedThisPresentation == 0,
				(bool)nri_ptzerotickreusevalidate);
		}();
		NRISceneFrameOverlayEligibilityInputs overlayEligibilityInputs = {};
		overlayEligibilityInputs.deferOverlayThisFrame = deferOverlayThisFrame;
		overlayEligibilityInputs.runtimeSpaceLinkBuilt = hasRuntimeSpaceLinkOverlay;
		overlayEligibilityInputs.runtimeMutationBuilt = hasRuntimeMutationOverlay;
		overlayEligibilityInputs.hasPersistentVoxelBatch = hasPersistentVoxelBatch;
		overlayEligibilityInputs.persistentVoxelRenderable =
			hasPersistentVoxelBatch &&
			mPersistentVoxels.HasOverlayPreparationEligibleActor(persistentVoxelSettings);
		overlayEligibilityInputs.activeDynamicGeometry = activeDynamicGeometry;
		overlayEligibilityInputs.activeDynamicMaterials = activeDynamicMaterials;
		overlayEligibilityInputs.hasLocalPlayerReflectionScene = hasLocalPlayerReflectionScene;
		overlayEligibilityInputs.localPlayerReflectionGeometry = &localPlayerReflectionGeometry;
		overlayEligibilityInputs.localPlayerReflectionMaterials = &localPlayerReflectionMaterialBridge;
		overlayEligibilityInputs.runtimeDebugSphereBuilt = runtimeDebugSphereBuilt;
		overlayEligibilityInputs.surfaceLightBuilt = surfaceLightBuilt;
		const NRISceneFrameOverlayEligibilityResult overlayEligibility =
			SelectNRISceneFrameOverlayEligibility(overlayEligibilityInputs);
		const bool hasRuntimeSpaceLinkOverlayForAssembly = overlayEligibility.hasRuntimeSpaceLinkOverlay;
		const bool hasRuntimeMutationOverlayForAssembly = overlayEligibility.hasRuntimeMutationOverlay;
		const bool hasPersistentVoxelOverlay = overlayEligibility.hasPersistentVoxelOverlay;
		const bool hasActiveDynamicOverlay = overlayEligibility.hasActiveDynamicOverlay;
		const bool hasLocalPlayerReflectionOverlay = overlayEligibility.hasLocalPlayerReflectionOverlay;
		const bool hasRuntimeDebugSphereOverlay = overlayEligibility.hasRuntimeDebugSphereOverlay;
		const bool hasSurfaceLightOverlay = overlayEligibility.hasSurfaceLightOverlay;
		hasSurfaceLightOverlayForFrame = hasSurfaceLightOverlay;

		if (overlayEligibility.hasAnyOverlay)
		{
			NRIPersistentVoxelOverlayStats persistentVoxelOverlayStats = {};
			if (hasPersistentVoxelOverlay)
			{
				persistentVoxelOverlayStats = mPersistentVoxels.BuildOverlayStats();
			}

			NRISceneFrameOverlayBuildInputs overlayInputs = {};
			std::vector<std::pair<uint32_t, uint32_t>> actorRepresentationPublishedRanges;
			overlayInputs.collectTiming = ShouldCollectPtPerfTiming();
			overlayInputs.mapWorldBuildSerial = mMapWorld.buildSerial;
			overlayInputs.frameIndex = mFrameIndex;
			overlayInputs.stats = &mLastPerfShellTraceStats;
			overlayInputs.hasPersistentVoxelOverlay = hasPersistentVoxelOverlay;
			overlayInputs.persistentVoxelOverlayStats = hasPersistentVoxelOverlay ? &persistentVoxelOverlayStats : nullptr;

			overlayInputs.hasRuntimeSpaceLinkOverlay = hasRuntimeSpaceLinkOverlayForAssembly;
			overlayInputs.runtimeSpaceLinkStamp = mSceneUploadProducerGenerations.Publish(
				SceneBufferUploadDomain::RuntimeSpaceLink, 0, 0, true, true);
			overlayInputs.runtimeSpaceLinkGeometry = &runtimeSpaceLinkGeometry;
			overlayInputs.runtimeSpaceLinkMaterials = &runtimeSpaceLinkMaterialBridge;
			overlayInputs.runtimeSpaceLinkTelemetry = {
				&mLastPerfShellTraceStats.overlayRuntimeSpaceLinkMs,
				&mLastPerfShellTraceStats.overlayRuntimeSpaceLinkGeometryMs,
				&mLastPerfShellTraceStats.overlayRuntimeSpaceLinkMaterialMs,
				&mLastPerfShellTraceStats.overlayRuntimeSpaceLinkPrimitiveCount,
				&mLastPerfShellTraceStats.overlayRuntimeSpaceLinkMaterialCount,
				&mLastPerfShellTraceStats.overlayRuntimeSpaceLinkAppend };

			overlayInputs.hasRuntimeMutationOverlay = hasRuntimeMutationOverlayForAssembly;
			overlayInputs.runtimeMutationStamp = mSceneUploadProducerGenerations.Publish(
				SceneBufferUploadDomain::RuntimeMutation, 0, 0, true, true);
			overlayInputs.runtimeMutationGeometry = &runtimeMutationFrame.geometry;
			overlayInputs.runtimeMutationMaterials = &runtimeMutationFrame.materialBridge;
			overlayInputs.runtimeMutationTelemetry = {
				&mLastPerfShellTraceStats.overlayRuntimeMutationMs,
				&mLastPerfShellTraceStats.overlayRuntimeMutationGeometryMs,
				&mLastPerfShellTraceStats.overlayRuntimeMutationMaterialMs,
				&mLastPerfShellTraceStats.overlayRuntimeMutationPrimitiveCount,
				&mLastPerfShellTraceStats.overlayRuntimeMutationMaterialCount,
				&mLastPerfShellTraceStats.overlayRuntimeMutationAppend };

			overlayInputs.hasActiveDynamicOverlay = hasActiveDynamicOverlay;
			const uint64_t activeDynamicLayoutKey = activeDynamicSceneView != nullptr ?
				BuildNRISceneViewUploadLayoutKey(*activeDynamicSceneView, mMapWorld.buildSerial) : 0;
			overlayInputs.activeDynamicStamp = mSceneUploadProducerGenerations.Publish(
				SceneBufferUploadDomain::Dynamic, 0, activeDynamicLayoutKey, true, false);
			overlayInputs.activeDynamicSceneView = activeDynamicSceneView;
			overlayInputs.activeDynamicGeometry = activeDynamicGeometry;
			overlayInputs.activeDynamicMaterials = activeDynamicMaterials;
			overlayInputs.activeDynamicTelemetry = {
				&mLastPerfShellTraceStats.overlayDynamicMs,
				&mLastPerfShellTraceStats.overlayDynamicGeometryMs,
				&mLastPerfShellTraceStats.overlayDynamicMaterialMs,
				&mLastPerfShellTraceStats.overlayDynamicPrimitiveCount,
				&mLastPerfShellTraceStats.overlayDynamicMaterialCount,
				&mLastPerfShellTraceStats.overlayDynamicAppend };

			overlayInputs.hasLocalPlayerReflectionOverlay = hasLocalPlayerReflectionOverlay;
			const uint64_t localPlayerReflectionLayoutKey = hasLocalPlayerReflectionOverlay ?
				BuildNRISceneViewUploadLayoutKey(localPlayerReflectionSceneView, mMapWorld.buildSerial) : 0;
			overlayInputs.localPlayerReflectionStamp = mSceneUploadProducerGenerations.Publish(
				SceneBufferUploadDomain::LocalPlayerReflection, 0, localPlayerReflectionLayoutKey, true, false);
			overlayInputs.localPlayerReflectionGeometry = &localPlayerReflectionGeometry;
			overlayInputs.localPlayerReflectionMaterials = &localPlayerReflectionMaterialBridge;
			overlayInputs.localPlayerReflectionTelemetry = {
				&mLastPerfShellTraceStats.overlayLocalPlayerReflectionMs,
				&mLastPerfShellTraceStats.overlayLocalPlayerReflectionGeometryMs,
				&mLastPerfShellTraceStats.overlayLocalPlayerReflectionMaterialMs,
				&mLastPerfShellTraceStats.overlayLocalPlayerReflectionPrimitiveCount,
				&mLastPerfShellTraceStats.overlayLocalPlayerReflectionMaterialCount,
				&mLastPerfShellTraceStats.overlayLocalPlayerReflectionAppend };

			overlayInputs.hasRuntimeDebugSphereOverlay = hasRuntimeDebugSphereOverlay;
			const uint64_t debugSphereProductKey = nri_scene::HashCombine64(
				mMapWorld.buildSerial,
				mDebugOverlays.ContentGeneration());
			overlayInputs.runtimeDebugSphereStamp = mSceneUploadProducerGenerations.Publish(
				SceneBufferUploadDomain::RuntimeDebugSphere,
				debugSphereProductKey,
				debugSphereProductKey,
				false,
				false);
			overlayInputs.runtimeDebugSphereGeometry = &debugSphereGeometry;
			overlayInputs.runtimeDebugSphereMaterials = &debugSphereMaterialBridge;
			overlayInputs.runtimeDebugSphereTelemetry = {
				&mLastPerfShellTraceStats.overlayDebugSphereMs,
				&mLastPerfShellTraceStats.overlayDebugSphereGeometryMs,
				&mLastPerfShellTraceStats.overlayDebugSphereMaterialMs,
				&mLastPerfShellTraceStats.overlayDebugSpherePrimitiveCount,
				&mLastPerfShellTraceStats.overlayDebugSphereMaterialCount,
				&mLastPerfShellTraceStats.overlayDebugSphereAppend };

			double surfaceLightOverlayMs = 0.0;
			double surfaceLightGeometryMs = 0.0;
			double surfaceLightMaterialMs = 0.0;
			uint32_t surfaceLightPrimitiveCount = 0;
			uint32_t surfaceLightMaterialCount = 0;
			PerfShellTraceStats::OverlayAppendSourceTraceEntry surfaceLightAppend = {};
			overlayInputs.hasSurfaceLightOverlay = hasSurfaceLightOverlay;
			const uint64_t surfaceLightProductKey = nri_scene::HashCombine64(
				mMapWorld.buildSerial,
				mLastPerfShellTraceStats.sceneReuseSurfaceLightKey);
			overlayInputs.surfaceLightStamp = mSceneUploadProducerGenerations.Publish(
				SceneBufferUploadDomain::SurfaceLightOverlay,
				surfaceLightProductKey,
				surfaceLightProductKey,
				false,
				false);
			overlayInputs.surfaceLightGeometry = &surfaceLightGeometry;
			overlayInputs.surfaceLightMaterials = &surfaceLightMaterialBridge;
			overlayInputs.surfaceLightTelemetry = {
				&surfaceLightOverlayMs,
				&surfaceLightGeometryMs,
				&surfaceLightMaterialMs,
				&surfaceLightPrimitiveCount,
				&surfaceLightMaterialCount,
				&surfaceLightAppend };

			NRISceneFrameOverlayBuildOutputs overlayOutputs = {};
			overlayOutputs.overlayGeometry = &overlayGeometry;
			overlayOutputs.overlayMaterialBridge = &overlayMaterialBridge;
			overlayOutputs.uploadSpans = &sceneUploadDomainSpans;
			BuildNRISceneFrameOverlay(overlayInputs, overlayOutputs);

			auto& instances = mSelectTopLevelInstanceScratch;
			auto& sceneInstances = mSelectSceneInstanceScratch;
			instances.clear();
			sceneInstances.clear();
			{
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectStaticInstancesMs);
				BuildStaticMapInstances(instances, sceneInstances);
				mMapMoverRigidRoute.PatchStaticInstances(instances, sceneInstances);
				static std::vector<uint8_t> staticPureChunkProvenance;
				ApplyNRIStaticFilterCandidateFlags(
					mStaticMapScene,
					mStaticSceneResidency.Registry(),
					mCurrentVisibleChunkWords,
					instances,
					sceneInstances,
					{ (uint32_t)std::max(0, (int)nri_ptfilterpolicymask), (bool)nri_ptfilterquery,
						(bool)nri_ptvisiblechunkgate, (bool)nri_ptstaticfiltercache, (bool)nri_ptstaticfiltervalidate },
					&staticPureChunkProvenance);
				const bool spatialCandidateRouteReady = mSpatialAbsenceFormat == 0u ?
					mSpatialAbsenceGate.GetSnapshot().HasNegativeAuthority() :
					mSpatialAbsenceGpuSnapshot.HasNegativeAuthority(mSpatialAbsenceGate.GetSnapshot());
				const bool allowSecondaryStaticMaskCulling =
					!(bool)nri_pt360absenceprobe &&
					actorOccurrencePolicyContext.logicalMainRoot &&
					actorOccurrencePolicyContext.contextRiskFlags == NRI_ACTOR_CONTEXT_RISK_NONE;
				mSpatialAbsenceActorCandidateInstanceCount = 0u;
				mSpatialAbsenceRayQueryCandidateInstanceCount = ApplyNRISpatialAbsenceRayQueryCandidateFlags(
					(bool)nri_pt360absencegate && spatialCandidateRouteReady,
					mSpatialAbsenceGate.GetSnapshot(),
					instances,
					sceneInstances,
					allowSecondaryStaticMaskCulling,
					&staticPureChunkProvenance);
				if ((int)nri_pt360absencetrace > 0)
				{
					Printf("NRI PT 360 candidate instances: frame=%u marked=%u static_instances=%u snapshot_authority=%u shader_authority=%u\n",
						mFrameIndex,
						mSpatialAbsenceRayQueryCandidateInstanceCount,
						(uint32_t)sceneInstances.size(),
						mSpatialAbsenceGate.GetSnapshot().HasNegativeAuthority() ? 1u : 0u,
						mSpatialAbsenceRayQueryCandidateInstanceCount != 0u ? 1u : 0u);
				}
			}
			const uint32_t staticSceneInstanceBaselineCount = (uint32_t)sceneInstances.size();
			selectedStaticSceneInstanceCount = staticSceneInstanceBaselineCount;
			selectedSceneInstanceCount = (uint32_t)sceneInstances.size();
			selectedTlasInstanceCount = (uint32_t)instances.size();
			bool selectedSceneHasDynamicOverlay = false;

			if (overlayGeometry.primitives.empty() && !hasPersistentVoxelOverlay)
			{
				accelerationReady =
					BuildTopLevelAccelerationStructure(instances, SceneDataBufferMask_Static, sceneInstances) &&
					NRISceneUploadManager::UpdateSceneDataSet(*this,
						mStaticVertexBuffer,
						mStaticIndexBuffer,
						mStaticPrimitiveBuffer,
						mStaticMaterialBuffer,
						mStaticVertexBuffer,
						mStaticIndexBuffer,
						mStaticPrimitiveBuffer,
						mStaticMaterialBuffer,
						sceneInstances,
						(uint32_t)mStaticMapScene.geometry.primitives.size(),
						0u,
						(uint32_t)mStaticMapScene.gpuMaterials.size(),
						0u,
						"static_only_scene");
				if (accelerationReady && hasRuntimeMutationOverlay)
				{
					mBuiltStaticMapSceneASLastFrame = false;
				}
			}
			else
			{
				{
					ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectMaterialBridgeMs);
					NRISceneMaterialFrameCacheStats cacheStats = {};
					const nri_scene::MaterialBridgeData* persistentMaterials =
						hasPersistentVoxelOverlay ? &mPersistentVoxels.MaterialBridge() : nullptr;
					mSceneMaterialFrameCache.Build(
						mStaticMapScene.materialBridge,
						mStaticMapScene.buildSerial,
						mStaticMapScene.materialGeneration,
						persistentMaterials,
						hasPersistentVoxelOverlay ? mPersistentVoxels.MaterialPublicationGeneration() : 0,
						overlayMaterialBridge,
						cacheStats,
						hasPersistentVoxelOverlay ? &mPersistentVoxels.MaterialChanges() : nullptr,
						hasPersistentVoxelOverlay ? &mPersistentVoxels.UniformDefaultMaterialRanges() : nullptr,
						(bool)nri_ptmaterialrangesvalidate);
					const uint32_t persistentVoxelMaterialCount =
						hasPersistentVoxelOverlay ? mPersistentVoxels.OverlayMaterialCount() : 0u;
					if (mSceneMaterialFrameCache.PersistentMaterialCount() != persistentVoxelMaterialCount)
					{
						LogFallback("PT persistent voxel material publication count did not match the frame cache.");
						if (preserveHistory)
						{
							RestoreRenderSceneHistorySnapshot(history);
						}
						return false;
					}
					combinedOverlayMaterialOffset =
						(uint32_t)mStaticMapScene.materialBridge.materials.size() +
						mSceneMaterialFrameCache.PersistentMaterialCount();
					mLastPerfShellTraceStats.sceneMaterialResidentRebuilds += cacheStats.residentRebuilds;
					mLastPerfShellTraceStats.sceneMaterialResidentHits += cacheStats.residentHits;
					mLastPerfShellTraceStats.sceneMaterialStaticRowsCopied += cacheStats.staticRowsCopied;
					mLastPerfShellTraceStats.sceneMaterialPersistentRowsAppended += cacheStats.persistentRowsAppended;
					mLastPerfShellTraceStats.sceneMaterialOverlayRowsAppended += cacheStats.overlayRowsAppended;
					mLastPerfShellTraceStats.sceneMaterialResidentRowsReused += cacheStats.residentRowsReused;
				}
				paletteReady = [&]()
				{
					ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectPaletteMs);
					return EnsurePaletteTexture(combinedMaterialBridge);
				}();
				if (ShouldTraceSkyPerf())
				{
					gRendererSkyPerfTraceStats.combinedOverlayTextureBuilds++;
				}
				bool prelightPersistentMaterialsChanged = true;
				texturesReady = paletteReady && [&]()
				{
					ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectTexturesMs);
					NRISceneTextureFrameReuseInputs textureReuseInputs = {};
					textureReuseInputs.engineUpdateGeneration = inputs.engineUpdateGeneration;
					textureReuseInputs.mapBuildSerial = mMapWorld.buildSerial;
					textureReuseInputs.ticksExecutedThisPresentation = inputs.ticksExecutedThisPresentation;
					textureReuseInputs.allowReuse = (bool)nri_ptzerotickreuse;
					textureReuseInputs.validateReuse = (bool)nri_ptzerotickreusevalidate;
					return EnsureSceneTextures(
						mStaticMapScene.sceneView,
						combinedMaterialBridge,
						combinedGpuMaterials,
						false,
						"static_map_overlay_combined",
						&textureReuseInputs,
						NRISceneTextureMissPolicy::RuntimeAsyncDeferOverlay,
						&deferredTextureMaterialIndices,
						false,
						&prelightPersistentMaterialsChanged);
				}();
				dynamicGpuMaterials.clear();
				const nri_scene::MaterialData* persistentVoxelMaterialsPtr = nullptr;
				size_t persistentVoxelMaterialCount = 0;
				if (texturesReady)
				{
					{
						ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectMaterialSplitMs);
						NRICpuDetailAuditScope splitScope(PerfAuditMetric::MaterialPolicySplitNs);
						const size_t staticMaterialCount = mStaticMapScene.gpuMaterials.size();
						persistentVoxelMaterialCount = mSceneMaterialFrameCache.PersistentMaterialCount();
						if (combinedGpuMaterials.size() < staticMaterialCount + persistentVoxelMaterialCount)
						{
							texturesReady = false;
						}
						else
						{
							if (persistentVoxelMaterialCount != 0)
							{
								persistentVoxelMaterialsPtr = combinedGpuMaterials.data() + staticMaterialCount;
							}
							dynamicGpuMaterials.assign(combinedGpuMaterials.begin() + staticMaterialCount + persistentVoxelMaterialCount, combinedGpuMaterials.end());
							if (PerfAuditCpuDetailActive())
								PerfAuditAdd(PerfAuditMetric::MaterialPolicySplitBytes,
									dynamicGpuMaterials.size() * sizeof(nri_scene::MaterialData));
						}
					}
				}
				buffersReady = texturesReady && [&]()
				{
					ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectBufferUploadMs);
					return UploadSceneBuffers(overlayGeometry, dynamicGpuMaterials, &sceneUploadDomainSpans) &&
						(!hasPersistentVoxelOverlay || UploadPersistentVoxelArenaMaterialBuffers(
							persistentVoxelMaterialsPtr, persistentVoxelMaterialCount, prelightPersistentMaterialsChanged));
				}();
				accelerationReady = false;
				const uint32_t liveOverlayPrimitiveCount = (uint32_t)overlayGeometry.primitives.size();
				const uint32_t liveOverlayIndexOffset = 0u;
				const uint32_t liveOverlayIndexCount = (uint32_t)overlayGeometry.indices.size();
				NRIAccelerationStructureResource& dynamicBottomLevelAS = GetCurrentDynamicBottomLevelAS();
				DynamicOverlayBlasRoute dynamicOverlayBlasRoute = {};
				bool useDynamicOverlayBlasRoute = false;
				if (buffersReady)
				{
					RecordDynamicOverlayBlasModelStats(mLastPerfShellTraceStats, sceneUploadDomainSpans);
					const bool dynamicOverlayBlasRouteReady =
						BuildDynamicOverlayBlasRoute(overlayGeometry, dynamicGpuMaterials, sceneUploadDomainSpans, dynamicOverlayBlasRoute);
					bool persistentVoxelAsReady = true;
					bool dynamicAsReady = dynamicOverlayBlasRouteReady;
					if (hasPersistentVoxelOverlay)
					{
						ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.persistentVoxelAsMs);
						NRIPersistentVoxelAccelerationBuildStats persistentVoxelAsStats = {};
						persistentVoxelAsReady = mPersistentVoxels.BuildAccelerationStructures(
							mFrameIndex,
							persistentVoxelSettings,
							(bool)nri_voxelstats,
							BuildNRIPersistentVoxelResetServices(*this),
							BuildNRIPersistentVoxelAccelerationServices(*this),
							persistentVoxelAsStats);
						mLastPerfShellTraceStats.persistentVoxelAsCalls += persistentVoxelAsStats.calls;
						mLastPerfShellTraceStats.persistentVoxelAsBuilds += persistentVoxelAsStats.builds;
						mLastPerfShellTraceStats.persistentVoxelAsUniqueMeshBuilds += persistentVoxelAsStats.uniqueMeshBuilds;
						mLastPerfShellTraceStats.persistentVoxelAsInstances += persistentVoxelAsStats.instances;
					}
					useDynamicOverlayBlasRoute =
						dynamicOverlayBlasRoute.routeAllOverlay &&
						!dynamicOverlayBlasRoute.occurrences.empty() &&
						std::all_of(
							dynamicOverlayBlasRoute.occurrences.begin(),
							dynamicOverlayBlasRoute.occurrences.end(),
							[](const DynamicOverlayBlasRoute::Occurrence& occurrence)
							{
								return occurrence.accelerationStructure != nullptr &&
									occurrence.accelerationStructure->accelerationStructure != nullptr;
							});
					if (liveOverlayPrimitiveCount > 0 && !useDynamicOverlayBlasRoute)
					{
						mLastPerfShellTraceStats.dynamicAsRuntimeSpaceLinkPrimitives = mLastPerfShellTraceStats.overlayRuntimeSpaceLinkAppend.primitiveCount;
						mLastPerfShellTraceStats.dynamicAsRuntimeMutationPrimitives = mLastPerfShellTraceStats.overlayRuntimeMutationAppend.primitiveCount;
						mLastPerfShellTraceStats.dynamicAsDynamicPrimitives = mLastPerfShellTraceStats.overlayDynamicAppend.primitiveCount;
						mLastPerfShellTraceStats.dynamicAsLocalPlayerReflectionPrimitives = mLastPerfShellTraceStats.overlayLocalPlayerReflectionAppend.primitiveCount;
						mLastPerfShellTraceStats.dynamicAsDebugSpherePrimitives = mLastPerfShellTraceStats.overlayDebugSphereAppend.primitiveCount;
						mLastPerfShellTraceStats.dynamicAsRuntimeSpaceLinkBytes = mLastPerfShellTraceStats.overlayRuntimeSpaceLinkAppend.byteCount;
						mLastPerfShellTraceStats.dynamicAsRuntimeMutationBytes = mLastPerfShellTraceStats.overlayRuntimeMutationAppend.byteCount;
						mLastPerfShellTraceStats.dynamicAsDynamicBytes = mLastPerfShellTraceStats.overlayDynamicAppend.byteCount;
						mLastPerfShellTraceStats.dynamicAsLocalPlayerReflectionBytes = mLastPerfShellTraceStats.overlayLocalPlayerReflectionAppend.byteCount;
						mLastPerfShellTraceStats.dynamicAsDebugSphereBytes = mLastPerfShellTraceStats.overlayDebugSphereAppend.byteCount;
						dynamicAsReady =
							BuildDynamicAccelerationStructure(
								overlayGeometry,
								liveOverlayIndexOffset,
								liveOverlayIndexCount,
								liveOverlayPrimitiveCount,
								dynamicBottomLevelAS,
								true) &&
							dynamicBottomLevelAS.accelerationStructure != nullptr;
					}
					else
					{
						mLastPerfShellTraceStats.dynamicAsPrimitiveCount = 0;
						mLastPerfShellTraceStats.dynamicAsVertexCount = 0;
						mLastPerfShellTraceStats.dynamicAsIndexCount = 0;
					}
					accelerationReady = persistentVoxelAsReady && dynamicAsReady;
				}
				emissiveSamplingContext.runtimeMutationGeometry = hasRuntimeMutationOverlay ? &runtimeMutationFrame.geometry : nullptr;
				emissiveSamplingContext.runtimeMutationGeometryIdentity = nri_scene::HashCombine64(
					overlayInputs.runtimeMutationStamp.vertexPayloadStamp, overlayInputs.runtimeMutationStamp.primitivePayloadStamp);
				emissiveSamplingContext.runtimeMutationPrimitiveBaseOffset = (uint32_t)runtimeSpaceLinkGeometry.primitives.size();
				emissiveSamplingContext.dynamicGeometry = hasActiveDynamicOverlay ? activeDynamicGeometry : nullptr;
				emissiveSamplingContext.dynamicGeometryIdentity = nri_scene::HashCombine64(
					overlayInputs.activeDynamicStamp.vertexPayloadStamp, overlayInputs.activeDynamicStamp.primitivePayloadStamp);
				emissiveSamplingContext.dynamicPrimitiveBaseOffset = (uint32_t)(runtimeSpaceLinkGeometry.primitives.size() + runtimeMutationFrame.geometry.primitives.size());
				if (hasSurfaceLightOverlay)
				{
					const SceneBufferUploadDomainSpan* surfaceLightSpan =
						FindUploadDomainSpan(sceneUploadDomainSpans, SceneBufferUploadDomain::SurfaceLightOverlay);
					if (surfaceLightSpan != nullptr)
					{
						emissiveSamplingContext.surfaceLightOverlayGeometry = &surfaceLightGeometry;
						emissiveSamplingContext.surfaceLightOverlayGeometryIdentity = nri_scene::HashCombine64(
							overlayInputs.surfaceLightStamp.vertexPayloadStamp, overlayInputs.surfaceLightStamp.primitivePayloadStamp);
						emissiveSamplingContext.surfaceLightOverlayPrimitiveBaseOffset = surfaceLightSpan->primitiveOffset;
					}
				}
				if (accelerationReady)
				{
					if (hasPersistentVoxelOverlay)
					{
						ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectInstanceHandlesMs);
						ScopedPtPerfTimer persistentVoxelTlasTimer(mLastPerfShellTraceStats.persistentVoxelTlasInstanceMs);
						NRIPersistentVoxelTlasServices persistentVoxelTlasServices = {};
						persistentVoxelTlasServices.user = this;
						persistentVoxelTlasServices.occurrenceTrace.enabled =
							(bool)nri_ptvoxeloccurrencetrace && (int)nri_ptvoxeloccurrenceactor >= 0 &&
							((int)nri_pttraceframes > 0 || (int)perf_looptraceframes > 0);
						persistentVoxelTlasServices.occurrenceTrace.targetActorIndex =
							(int)nri_ptvoxeloccurrenceactor;
						persistentVoxelTlasServices.occurrenceTrace.mapWorld = &mMapWorld;
						persistentVoxelTlasServices.occurrenceTrace.spatialSnapshot =
							&mSpatialAbsenceGate.GetSnapshot();
						persistentVoxelTlasServices.occurrencePolicy = actorOccurrencePolicyContext;
						persistentVoxelTlasServices.gpuMaterials = persistentVoxelMaterialsPtr;
						persistentVoxelTlasServices.gpuMaterialCount = persistentVoxelMaterialCount;
						persistentVoxelTlasServices.hasFinalActorNoShadowCastIntent = [](void* user, int32_t actorIndex) -> bool
						{
							NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
							const nri_material_policy::ActorMaterialOverrideMap& actorOverrides =
								renderer->GetActorMaterialOverrideMapForFrame();
							const auto overrideIt = actorOverrides.find(actorIndex);
							return overrideIt != actorOverrides.end() &&
								(overrideIt->second.bits & nri_material_policy::ActorMaterialOverride_NoShadowCast) != 0u;
						};
						persistentVoxelTlasServices.actorWorkloadMaskDiagnosticsEnabled =
							(bool)nri_voxelstats;
						persistentVoxelTlasServices.actorWorkloadMaskDiagnosticLimit = 32u;
						persistentVoxelTlasServices.getAccelerationStructureHandle = [](void* user, const NRIAccelerationStructureResource& resource) -> uint64_t
						{
							NRIRenderer* renderer = static_cast<NRIRenderer*>(user);
							return resource.accelerationStructure != nullptr ?
								renderer->mFrameBuffer->mRayTracing.GetAccelerationStructureHandle(*resource.accelerationStructure) :
								0ull;
						};
						if (!inputs.preserveHistory)
						{
							persistentVoxelTlasServices.evaluateRepresentation = [](void* user, const NRIVoxelRepresentationFacts& facts) -> NRIVoxelRepresentationDecision
							{
								return static_cast<NRIRenderer*>(user)->mVoxelRepresentationPolicy.EvaluateExact(facts);
							};
						}
						NRIPersistentVoxelTlasBuildStats persistentVoxelTlasStats = {};
						if (!mPersistentVoxels.AppendTlasInstances(
							instances,
							sceneInstances,
							mFrameIndex,
							persistentVoxelSettings,
							sceneInstanceVisibilityContext,
							(bool)nri_voxelstats,
							persistentVoxelTlasServices,
							persistentVoxelTlasStats))
						{
							accelerationReady = false;
						}
						mLastPerfShellTraceStats.persistentVoxelSharedMeshResources = persistentVoxelTlasStats.sharedMeshResourceCount;
						mLastPerfShellTraceStats.persistentVoxelTlasInstances += persistentVoxelTlasStats.instanceCount;
						mLastPerfShellTraceStats.persistentVoxelInstancePrimitiveCount = persistentVoxelTlasStats.instancePrimitiveCount;
						mLastPerfShellTraceStats.persistentVoxelBakedFallbackInstances += persistentVoxelTlasStats.bakedFallbackInstanceCount;
						mSpatialAbsenceActorCandidateInstanceCount += persistentVoxelTlasStats.spatialActorCandidateInstanceCount;
						actorOccurrenceFrame = std::move(persistentVoxelTlasStats.occurrenceFrame);
						actorOccurrenceFrameAvailable = actorOccurrenceFrame.enabled;
					}

					if (useDynamicOverlayBlasRoute)
					{
						ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectInstanceHandlesMs);
						NRIRaySceneBuilder builder(instances, sceneInstances);
						for (const DynamicOverlayBlasRoute::Occurrence& occurrence : dynamicOverlayBlasRoute.occurrences)
						{
							nri::TopLevelInstance dynamicInstance = {};
							dynamicInstance.transform[0][0] = 1.0f;
							dynamicInstance.transform[1][1] = 1.0f;
							dynamicInstance.transform[2][2] = 1.0f;
							dynamicInstance.mask = NRI_TLAS_MASK_ALL_WORKLOADS;
							dynamicInstance.shaderBindingTableLocalOffset = 0;
							dynamicInstance.flags = nri::TopLevelInstanceBits::TRIANGLE_CULL_DISABLE;
							ApplyFilterCandidatePolicy(
								occurrence.filterPolicyMask,
								occurrence.span.primitiveCount,
								dynamicInstance,
								mLastPerfShellTraceStats);
							if (persistentVoxelSettings.actorAbsenceGateEnabled &&
								RangeHasUnreachedActorSpriteFallback(overlayGeometry, actorSpatialSnapshot, occurrence.span.primitiveOffset, occurrence.span.primitiveCount))
							{
								dynamicInstance.flags = (nri::TopLevelInstanceBits)(
									(uint32_t)dynamicInstance.flags |
									(uint32_t)nri::TopLevelInstanceBits::FORCE_NON_OPAQUE);
								mSpatialAbsenceActorCandidateInstanceCount++;
							}
							dynamicInstance.mask = ApplyNRIOccurrenceWorkloadMaskPolicy(
								overlayGeometry, dynamicGpuMaterials, occurrence.span,
								NRIOccurrenceWorkloadMaskScope::UploadSpan, dynamicInstance.mask,
								workloadMaskFacts, mLastPerfShellTraceStats.occurrenceWorkloadMasks);
							if ((dynamicInstance.mask & NRI_TLAS_MASK_MAIN) != 0u &&
								RangeHasTranslucentEffectMaterial(overlayGeometry, dynamicGpuMaterials, occurrence.span.primitiveOffset, occurrence.span.primitiveCount))
							{
								dynamicInstance.mask = (uint8_t)(dynamicInstance.mask | NRI_TLAS_MASK_TRANSLUCENT_EFFECT);
							}
							dynamicInstance.accelerationStructureHandle =
								mFrameBuffer->mRayTracing.GetAccelerationStructureHandle(*occurrence.accelerationStructure->accelerationStructure);
							SceneInstanceData sceneRecord = {};
							sceneRecord.primitiveBase = occurrence.span.primitiveOffset;
							sceneRecord.dataSource = nri_diag::SceneDataSourceDynamic;
							// Overlay primitive records already contain global material
							// indices. Partitioning changes AS ownership, not the GPU
							// primitive/material buffer contract.
							sceneRecord.materialBase = 0u;
							sceneRecord.materialCount = (uint32_t)dynamicGpuMaterials.size();
							sceneRecord.visibilityChunk = UINT32_MAX;
							const uint32_t instanceIndex = builder.AddInstance(dynamicInstance, sceneRecord);
							if (dynamicInstance.mask != 0u) actorRepresentationPublishedRanges.emplace_back(occurrence.span.primitiveOffset, occurrence.span.primitiveCount);
							SelectedDynamicOverlayBlasOccurrence selectedOccurrence = {};
							selectedOccurrence.accelerationStructure = occurrence.accelerationStructure;
							selectedOccurrence.sceneInstanceIndex = instanceIndex;
							selectedOccurrence.primitiveOffset = occurrence.span.primitiveOffset;
							selectedOccurrence.primitiveCount = occurrence.span.primitiveCount;
							selectedDynamicOverlayBlasOccurrences.push_back(selectedOccurrence);
							if (occurrence.span.domain == SceneBufferUploadDomain::Dynamic)
							{
								actorDynamicTlasInstanceIndex = instanceIndex;
								actorDynamicTlasMask = dynamicInstance.mask;
							}
						}
					}
					else if (liveOverlayPrimitiveCount > 0 && dynamicBottomLevelAS.accelerationStructure != nullptr)
					{
						ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectInstanceHandlesMs);
						nri::TopLevelInstance dynamicInstance = {};
						dynamicInstance.transform[0][0] = 1.0f;
						dynamicInstance.transform[1][1] = 1.0f;
						dynamicInstance.transform[2][2] = 1.0f;
						dynamicInstance.mask = NRI_TLAS_MASK_ALL_WORKLOADS;
						dynamicInstance.shaderBindingTableLocalOffset = 0;
						dynamicInstance.flags = nri::TopLevelInstanceBits::TRIANGLE_CULL_DISABLE;
						ApplyFallbackFilterCandidatePolicy(
							overlayGeometry,
							dynamicGpuMaterials,
							0u,
							liveOverlayPrimitiveCount,
							dynamicInstance,
							mLastPerfShellTraceStats);
						if (persistentVoxelSettings.actorAbsenceGateEnabled &&
							RangeHasUnreachedActorSpriteFallback(overlayGeometry, actorSpatialSnapshot, 0u, liveOverlayPrimitiveCount))
						{
							dynamicInstance.flags = (nri::TopLevelInstanceBits)(
								(uint32_t)dynamicInstance.flags |
								(uint32_t)nri::TopLevelInstanceBits::FORCE_NON_OPAQUE);
							mSpatialAbsenceActorCandidateInstanceCount++;
						}
						const SceneBufferUploadDomainSpan* coveringMaskSpan = FindNRIUniqueCoveringWorkloadMaskSpan(
							sceneUploadDomainSpans, 0u, liveOverlayPrimitiveCount, liveOverlayIndexOffset, liveOverlayIndexCount);
						SceneBufferUploadDomainSpan aggregateMaskSpan = {};
						aggregateMaskSpan.primitiveCount = liveOverlayPrimitiveCount;
						dynamicInstance.mask = ApplyNRIOccurrenceWorkloadMaskPolicy(
							overlayGeometry, dynamicGpuMaterials, coveringMaskSpan != nullptr ? *coveringMaskSpan : aggregateMaskSpan,
							coveringMaskSpan != nullptr ? NRIOccurrenceWorkloadMaskScope::UploadSpan : NRIOccurrenceWorkloadMaskScope::AmbiguousAggregate,
							dynamicInstance.mask, workloadMaskFacts, mLastPerfShellTraceStats.occurrenceWorkloadMasks);
						if ((dynamicInstance.mask & NRI_TLAS_MASK_MAIN) != 0u &&
							RangeHasTranslucentEffectMaterial(overlayGeometry, dynamicGpuMaterials, 0u, liveOverlayPrimitiveCount))
						{
							dynamicInstance.mask = (uint8_t)(dynamicInstance.mask | NRI_TLAS_MASK_TRANSLUCENT_EFFECT);
						}
						dynamicInstance.accelerationStructureHandle = mFrameBuffer->mRayTracing.GetAccelerationStructureHandle(*dynamicBottomLevelAS.accelerationStructure);
						NRIRaySceneBuilder builder(instances, sceneInstances);
						SceneInstanceData sceneRecord = {};
						sceneRecord.primitiveBase = 0u;
						sceneRecord.dataSource = nri_diag::SceneDataSourceDynamic;
						sceneRecord.materialBase = 0u;
						sceneRecord.materialCount = activeGpuMaterials != nullptr ? (uint32_t)activeGpuMaterials->size() : UINT32_MAX;
						sceneRecord.visibilityChunk = UINT32_MAX;
						actorDynamicTlasInstanceIndex = builder.AddLegacyInstance(dynamicInstance, sceneRecord);
						if (dynamicInstance.mask != 0u) actorRepresentationPublishedRanges.emplace_back(0u, liveOverlayPrimitiveCount);
						actorDynamicTlasMask = dynamicInstance.mask;
					}

					selectedStaticSceneInstanceCount = 0;
					selectedDynamicSceneInstanceCount = 0;
					selectedPersistentVoxelSceneInstanceCount = 0;
					for (const SceneInstanceData& sceneInstance : sceneInstances)
					{
						if (sceneInstance.dataSource == nri_diag::SceneDataSourceStatic)
						{
							selectedStaticSceneInstanceCount++;
						}
						else if (sceneInstance.dataSource == nri_diag::SceneDataSourceDynamic)
						{
							selectedDynamicSceneInstanceCount++;
						}
						else if (sceneInstance.dataSource == nri_diag::SceneDataSourcePersistentVoxel)
						{
							selectedPersistentVoxelSceneInstanceCount++;
						}
					}
					selectedSceneInstanceCount = (uint32_t)sceneInstances.size();
					selectedTlasInstanceCount = (uint32_t)instances.size();
					const bool hasEffectiveOverlayInstances = sceneInstances.size() > staticSceneInstanceBaselineCount;
					selectedSceneHasDynamicOverlay =
						liveOverlayPrimitiveCount > 0 ||
						selectedDynamicSceneInstanceCount > 0 ||
						selectedPersistentVoxelSceneInstanceCount > 0 ||
						hasEffectiveOverlayInstances;
					if (selectedSceneHasDynamicOverlay)
					{
						accelerationReady =
							BuildTopLevelAccelerationStructure(instances, SceneDataBufferMask_Static | SceneDataBufferMask_Dynamic, sceneInstances) &&
							NRISceneUploadManager::UpdateSceneDataSet(*this,
								mStaticVertexBuffer,
								mStaticIndexBuffer,
								mStaticPrimitiveBuffer,
								mStaticMaterialBuffer,
								GetCurrentDynamicVertexBuffer(),
								GetCurrentDynamicIndexBuffer(),
								GetCurrentDynamicPrimitiveBuffer(),
								GetCurrentDynamicMaterialBuffer(),
								sceneInstances,
								(uint32_t)mStaticMapScene.geometry.primitives.size(),
								(uint32_t)overlayGeometry.primitives.size(),
								(uint32_t)mStaticMapScene.gpuMaterials.size(),
								(uint32_t)dynamicGpuMaterials.size(),
								"static_plus_overlay_scene");
					}
					else
					{
						accelerationReady =
							BuildTopLevelAccelerationStructure(instances, SceneDataBufferMask_Static, sceneInstances) &&
							NRISceneUploadManager::UpdateSceneDataSet(*this,
								mStaticVertexBuffer,
								mStaticIndexBuffer,
								mStaticPrimitiveBuffer,
								mStaticMaterialBuffer,
								mStaticVertexBuffer,
								mStaticIndexBuffer,
								mStaticPrimitiveBuffer,
								mStaticMaterialBuffer,
								sceneInstances,
								(uint32_t)mStaticMapScene.geometry.primitives.size(),
								0u,
								(uint32_t)mStaticMapScene.gpuMaterials.size(),
								0u,
								"static_only_effective_scene");
					}
				}
			}

			const bool sceneAssemblyReady = paletteReady && texturesReady && buffersReady && accelerationReady;
			if (!preserveHistory && sceneAssemblyReady)
				mActorRepresentations.CreditPublishedExact(mFrameIndex, mPersistentVoxels, instances);
			mActorRepresentations.RecordAssembly(mFrameIndex, mPersistentVoxels, overlayGeometry, dynamicGpuMaterials,
				actorRepresentationPublishedRanges, instances, sceneAssemblyReady);
			if (actorOccurrenceFrameAvailable)
			{
				AppendNRIActorDynamicOccurrences(
					actorOccurrenceFrame,
					hasActiveDynamicOverlay ? activeDynamicGeometry : nullptr,
					actorDynamicTlasInstanceIndex,
					actorDynamicTlasMask);
				FinalizeNRIActorOccurrenceFrame(
					actorOccurrenceFrame,
					paletteReady && texturesReady && buffersReady && accelerationReady);
				TraceNRIActorOccurrenceFrame(actorOccurrenceFrame);
			}

			if (paletteReady && texturesReady && buffersReady && accelerationReady)
			{
				ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.sceneSelectStateCommitMs);
				if (selectedPersistentVoxelSceneInstanceCount != 0)
				{
					mPersistentVoxels.CommitWorldTlasFrame(mFrameIndex);
				}
				{
					ScopedPtPerfTimer stateFlagsTimer(mLastPerfShellTraceStats.sceneSelectStateCommitFlagsMs);
					mUsedDynamicSceneLastFrame = selectedSceneHasDynamicOverlay;
					mGpuSceneHasDynamicOverlay = selectedSceneHasDynamicOverlay;
					mLastPerfShellTraceStats.sceneSelectStateCommitSelectedDynamic = selectedSceneHasDynamicOverlay ? 1u : 0u;
				}
				{
					NRISceneFrameDynamicStateBuildRequest dynamicStateRequest = {};
					dynamicStateRequest.activeDynamicSceneView = activeDynamicSceneView;
					dynamicStateRequest.activeDynamicGeometry = activeDynamicGeometry;
					dynamicStateRequest.activeDynamicMaterials = activeDynamicMaterials;
					dynamicStateRequest.hasLocalPlayerReflectionScene = hasLocalPlayerReflectionScene;
					dynamicStateRequest.localPlayerReflectionSceneView = &localPlayerReflectionSceneView;
					dynamicStateRequest.localPlayerReflectionGeometry = &localPlayerReflectionGeometry;
					dynamicStateRequest.localPlayerReflectionMaterials = &localPlayerReflectionMaterialBridge;
					dynamicStateRequest.totalMs = &mLastPerfShellTraceStats.sceneSelectStateCommitDynamicStateMs;
					dynamicStateRequest.dynamicCoreMs = &mLastPerfShellTraceStats.sceneSelectStateCommitDynamicCoreMs;
					dynamicStateRequest.localPlayerReflectionMs = &mLastPerfShellTraceStats.sceneSelectStateCommitDynamicLocalPlayerReflectionMs;
					const NRISceneFrameDynamicStateInputs dynamicStateInputs =
						MakeNRISceneFrameDynamicStateInputs(dynamicStateRequest);
					mDynamicSceneLastFrame = BuildNRISceneFrameDynamicState(dynamicStateInputs, mDynamicSceneLastFrame, mLastPerfShellTraceStats);
				}
				{
					NRISceneFrameGeometrySelectionInputs geometrySelectionInputs = {};
					geometrySelectionInputs.staticBuildSerial = mStaticMapScene.buildSerial;
					geometrySelectionInputs.staticGeometry = &mStaticMapScene.geometry;
					geometrySelectionInputs.staticMaterialBridge = &mStaticMapScene.materialBridge;
					geometrySelectionInputs.staticGpuMaterials = &mStaticMapScene.gpuMaterials;
					geometrySelectionInputs.overlayGeometry = &overlayGeometry;
					geometrySelectionInputs.overlayMaterialOffset = combinedOverlayMaterialOffset;
					geometrySelectionInputs.combinedMaterialBridge = &combinedMaterialBridge;
					geometrySelectionInputs.combinedGpuMaterials = &combinedGpuMaterials;
					geometrySelectionInputs.buildCombinedGeometryForProbe = (int)nri_ptsurfaceprobe > 0;
					geometrySelectionInputs.totalMs = &mLastPerfShellTraceStats.sceneSelectStateCommitGeometryStateMs;
					geometrySelectionInputs.staticCopyMs = &mLastPerfShellTraceStats.sceneSelectStateCommitGeometryStaticCopyMs;
					geometrySelectionInputs.overlayAppendMs = &mLastPerfShellTraceStats.sceneSelectStateCommitGeometryAppendMs;
					geometrySelectionInputs.selectMs = &mLastPerfShellTraceStats.sceneSelectStateCommitGeometrySelectMs;
					const NRISceneFrameGeometrySelection geometrySelection = mSceneFrameGeometry.SelectActiveGeometry(geometrySelectionInputs);
					if (geometrySelection.usedCombinedGeometry)
					{
						mLastPerfShellTraceStats.sceneSelectStateCommitGeometryCombined = 1;
					}
					if (geometrySelection.usedStaticOnlyGeometry)
					{
						mLastPerfShellTraceStats.sceneSelectStateCommitGeometryStaticOnly = 1;
					}
					activeStaticProbePrimitiveCount = geometrySelection.staticProbePrimitiveCount;
					activeGeometry = geometrySelection.geometry;
					activeGpuMaterials = geometrySelection.gpuMaterials;
					activeMaterialBridge = geometrySelection.materialBridge;
					mLastPerfShellTraceStats.sceneSelectStateCommitCombinedPrimitiveCount = geometrySelection.combinedPrimitiveCount;
					mLastPerfShellTraceStats.sceneSelectStateCommitCombinedMaterialCount = geometrySelection.combinedMaterialCount;
				}

				{
					ScopedPtPerfTimer statsTimer(mLastPerfShellTraceStats.sceneSelectStateCommitStatsMs);
					nri_scene::SceneDebugStats persistentVoxelOverlayStats;
					if (hasPersistentVoxelOverlay)
					{
						ScopedPtPerfTimer persistentVoxelStatsTimer(mLastPerfShellTraceStats.sceneSelectStateCommitStatsPersistentVoxelMs);
						persistentVoxelOverlayStats = mPersistentVoxels.BuildOverlayDebugStats();
					}
					NRISceneFrameDebugStatsBuildRequest debugStatsRequest = {};
					debugStatsRequest.staticMapStats = &mStaticMapScene.sceneView.stats;
					debugStatsRequest.deferOverlayThisFrame = deferOverlayThisFrame;
					debugStatsRequest.deferredDynamicSceneView = &dynamicSceneView;
					debugStatsRequest.activeDynamicSceneView = activeDynamicSceneView;
					debugStatsRequest.persistentVoxelStats = hasPersistentVoxelOverlay ? &persistentVoxelOverlayStats : nullptr;
					debugStatsRequest.hasLocalPlayerReflectionScene = hasLocalPlayerReflectionScene;
					debugStatsRequest.localPlayerReflectionSceneView = &localPlayerReflectionSceneView;
					debugStatsRequest.baseMs = &mLastPerfShellTraceStats.sceneSelectStateCommitStatsBaseMs;
					debugStatsRequest.persistentVoxelMs = &mLastPerfShellTraceStats.sceneSelectStateCommitStatsPersistentVoxelMs;
					debugStatsRequest.localPlayerReflectionMs = &mLastPerfShellTraceStats.sceneSelectStateCommitStatsLocalPlayerReflectionMs;
					debugStatsRequest.mergeMs = &mLastPerfShellTraceStats.sceneSelectStateCommitStatsMergeMs;
					const NRISceneFrameDebugStatsInputs debugStatsInputs =
						MakeNRISceneFrameDebugStatsInputs(debugStatsRequest);
					activeStats = BuildNRISceneFrameDebugStats(debugStatsInputs, mLastPerfShellTraceStats);
				}

				{
					NRISceneFrameGenerationBuildRequest generationRequest = {};
					generationRequest.staticMapBuildSerial = mStaticMapScene.buildSerial;
					generationRequest.runtimeMutationGeneration = mRuntimeMutation.BuildFrameGenerationHash(hasRuntimeMutationOverlay);
					generationRequest.persistentVoxelGeneration = hasPersistentVoxelOverlay ? mPersistentVoxels.BuildSceneGenerationHash() : 0ull;
					generationRequest.frameIndex = mFrameIndex;
					generationRequest.staticAccelerationBuildSerial = mStaticAccelerationBuildSerial;
					generationRequest.renderWidth = mRenderWidth;
					generationRequest.renderHeight = mRenderHeight;
					generationRequest.currentCameraPos = mCurrentCameraPos;
					generationRequest.currentCameraForward = mCurrentCameraForward;
					generationRequest.currentCameraRight = mCurrentCameraRight;
					generationRequest.currentCameraUp = mCurrentCameraUp;
					generationRequest.currentTanHalfFovX = mCurrentTanHalfFovX;
					generationRequest.currentTanHalfFovY = mCurrentTanHalfFovY;
					generationRequest.selectedSceneHasDynamicOverlay = selectedSceneHasDynamicOverlay;
					generationRequest.activeDynamicSceneView = activeDynamicSceneView;
					generationRequest.activeDynamicGeometry = activeDynamicGeometry;
					generationRequest.activeDynamicMaterials = activeDynamicMaterials;
					generationRequest.hasLocalPlayerReflectionScene = hasLocalPlayerReflectionScene;
					generationRequest.localPlayerReflectionGeometry = &localPlayerReflectionGeometry;
					generationRequest.localPlayerReflectionMaterials = &localPlayerReflectionMaterialBridge;
					generationRequest.activeMaterialBridge = activeMaterialBridge;
					generationRequest.activeGpuMaterials = activeGpuMaterials;
					generationRequest.sceneTextureCacheCount = mSceneTextures.CacheCount();
					generationRequest.selectedTlasInstanceCount = selectedTlasInstanceCount;
					generationRequest.selectedSceneInstanceCount = selectedSceneInstanceCount;
					generationRequest.selectedStaticSceneInstanceCount = selectedStaticSceneInstanceCount;
					generationRequest.selectedDynamicSceneInstanceCount = selectedDynamicSceneInstanceCount;
					generationRequest.selectedPersistentVoxelSceneInstanceCount = selectedPersistentVoxelSceneInstanceCount;
					const NRISceneFrameGenerationInputs generationInputs =
						MakeNRISceneFrameGenerationInputs(generationRequest);
					const NRISceneFrameGenerationResult generationResult =
						BuildNRISceneFrameGenerationResult(generationInputs, mLastStateCommitDomainGenerations, mHasLastStateCommitDomainGenerations);
					WriteNRISceneFrameGenerationTraceStats(generationResult, mLastPerfShellTraceStats);
					mLastStateCommitDomainGenerations = generationResult.current;
					mHasLastStateCommitDomainGenerations = true;
				}
				mSelectedDynamicOverlayBlasOccurrences.swap(selectedDynamicOverlayBlasOccurrences);
			}
			else
			{
				LogFallback("PT runtime/dynamic overlay update failed; tracing the resident static world only.");
				if (nri_ptdebug > 0)
				{
					Printf("NRI PT overlay fallback detail: frame=%u palette=%u textures=%u buffers=%u acceleration=%u primitives=%u persistent=%u\n",
						mFrameIndex,
						paletteReady ? 1u : 0u,
						texturesReady ? 1u : 0u,
						buffersReady ? 1u : 0u,
						accelerationReady ? 1u : 0u,
						(uint32_t)overlayGeometry.primitives.size(),
						hasPersistentVoxelOverlay ? 1u : 0u);
				}
				const bool staticTextureStateRestored =
					EnsurePaletteTexture(mStaticMapScene.materialBridge) &&
					EnsureSceneTextures(
						mStaticMapScene.sceneView,
						mStaticMapScene.materialBridge,
						capturedGpuMaterials,
						false,
						"static_map_scene");
				const bool staticSceneRestored =
					staticTextureStateRestored && RestoreStaticTopLevelScene();
				if (!staticSceneRestored)
				{
					LogFallback("PT resident static scene restore failed after runtime/dynamic overlay update failure.");
					if (preserveHistory)
					{
						RestoreRenderSceneHistorySnapshot(history);
					}
					return false;
				}
				mGpuSceneHasDynamicOverlay = false;
				mUsedDynamicSceneLastFrame = false;
				mUsedStaticMapSceneLastFrame = true;
				paletteReady = true;
				texturesReady = true;
				buffersReady = true;
				accelerationReady = true;
			}
		}
		else if (mGpuSceneHasDynamicOverlay || residentStaticWorldGeometryChanged)
		{
			if (!RestoreStaticTopLevelScene())
			{
				LogFallback("PT static scene restore failed after dynamic overlay or resident chunk rebuild.");
				if (preserveHistory)
				{
					RestoreRenderSceneHistorySnapshot(history);
				}
				return false;
			}

			mGpuSceneHasDynamicOverlay = false;
			mUsedStaticMapSceneLastFrame = true;
			activeSceneView = &mStaticMapScene.sceneView;
			activeGeometry = &mStaticMapScene.geometry;
			activeGpuMaterials = &mStaticMapScene.gpuMaterials;
			activeMaterialBridge = &mStaticMapScene.materialBridge;
			activeStats = mStaticMapScene.sceneView.stats;
		}
		else if (deferOverlayThisFrame)
		{
			Printf("NRI PT dynamic scene deferred: skipping non-map dynamic overlay on the same frame that rebuilt resident static map assets.\n");
		}
		else
		{
			mGpuSceneHasDynamicOverlay = false;
		}
	}
	else
	{
		ResetPersistentDynamicEmissiveCache();
		Clocker clock(NriPTSceneCapture);
		if (!nri_scene::CaptureScene(di, capturedSceneView))
		{
			LogFallback("PT scene capture failed.");
			if (preserveHistory)
			{
				RestoreRenderSceneHistorySnapshot(history);
			}
			return false;
		}

		activeSceneView = &capturedSceneView;
		activeMaterialBridge = &materialBridge;
		sceneLightCapturedView = &capturedSceneView;
		activeStats = capturedSceneView.stats;

		{
			Clocker clock(NriPTGeometryBuild);
			ScopedPtPerfTimer perfTimer(mLastPerfShellTraceStats.geometryBuildCapturedMs);
			nri_scene::BuildGeometry(capturedSceneView, capturedGeometry, nullptr, true);
			AssignGeometryPortalIndices(mMapWorld, capturedGeometry);
		}

		{
			Clocker clock(NriPTMaterialBuild);
			BuildMaterialsWithActorOverrides(capturedSceneView, materialBridge, "captured_scene");
		}
		sceneLightCapturedMaterials = &materialBridge;

		const bool needsFallbackMaterials = bootstrapCapturedDiagnostics || bootstrapCapturedFlat;
		const bool needsRealTextures = !nri_ptbootstrap || bootstrapCapturedBaseColor || bootstrapMode >= 13u;
		paletteReady = needsRealTextures ? EnsurePaletteTexture(materialBridge) : true;
		texturesReady = needsFallbackMaterials ? UseFallbackSceneTextures(preserveHistory, "captured_scene_fallback") : (needsRealTextures ? (paletteReady && EnsureSceneTextures(capturedSceneView, materialBridge, capturedGpuMaterials, preserveHistory, "captured_scene")) : EnsureSkyTexture(capturedSceneView, preserveHistory));
		if (needsFallbackMaterials)
		{
			capturedGpuMaterials = materialBridge.materials;
			for (auto& material : capturedGpuMaterials)
			{
				material.textureIndex = 0;
				material.paletteIndex = 0;
				material.flags = 0;
				material.normalTextureIndex = UINT32_MAX;
				material.metallicTextureIndex = UINT32_MAX;
				material.roughnessTextureIndex = UINT32_MAX;
				material.emissiveTextureIndex = UINT32_MAX;
				material.lightLevel = 1.0f;
				material.alpha = 1.0f;
			}
		}
		else if (!needsRealTextures)
		{
			capturedGpuMaterials = materialBridge.materials;
		}

		buffersReady = texturesReady && UploadSceneBuffers(capturedGeometry, capturedGpuMaterials);
		auto& sceneInstances = mSelectCapturedSceneInstanceScratch;
		sceneInstances.clear();
		if (buffersReady)
		{
			SceneInstanceData sceneRecord = {};
			sceneRecord.primitiveBase = 0u;
			sceneRecord.dataSource = nri_diag::SceneDataSourceDynamic;
			sceneRecord.materialBase = 0u;
			sceneRecord.materialCount = (uint32_t)capturedGpuMaterials.size();
			sceneRecord.visibilityChunk = UINT32_MAX;
			sceneInstances.push_back(sceneRecord);
			buffersReady = NRISceneUploadManager::UpdateSceneDataSet(*this,
				GetCurrentDynamicVertexBuffer(),
				GetCurrentDynamicIndexBuffer(),
				GetCurrentDynamicPrimitiveBuffer(),
				GetCurrentDynamicMaterialBuffer(),
				GetCurrentDynamicVertexBuffer(),
				GetCurrentDynamicIndexBuffer(),
				GetCurrentDynamicPrimitiveBuffer(),
				GetCurrentDynamicMaterialBuffer(),
				sceneInstances,
				0u,
				(uint32_t)capturedGeometry.primitives.size(),
				0u,
				(uint32_t)capturedGpuMaterials.size(),
				"captured_scene");
		}
		if (texturesReady)
		{
			PrepareSceneTextureInputsForCompute();
		}
		if (bootstrapCapturedView || rawTraceDirectScene)
		{
			accelerationReady = true;
		}
		else if (buffersReady)
		{
			NRIAccelerationStructureResource& dynamicBottomLevelAS = GetCurrentDynamicBottomLevelAS();
			accelerationReady =
				BuildDynamicAccelerationStructure(capturedGeometry) &&
				dynamicBottomLevelAS.accelerationStructure != nullptr;
			if (accelerationReady)
			{
				nri::TopLevelInstance instance = {};
				instance.transform[0][0] = 1.0f;
				instance.transform[1][1] = 1.0f;
				instance.transform[2][2] = 1.0f;
				instance.instanceId = 0;
				instance.mask = NRI_TLAS_MASK_ALL_WORKLOADS;
				instance.shaderBindingTableLocalOffset = 0;
				instance.flags = nri::TopLevelInstanceBits::TRIANGLE_CULL_DISABLE;
				ApplyFallbackFilterCandidatePolicy(
					capturedGeometry,
					capturedGpuMaterials,
					0u,
					(uint32_t)capturedGeometry.primitives.size(),
					instance,
					mLastPerfShellTraceStats);
				SceneBufferUploadDomainSpan capturedMaskSpan = {};
				capturedMaskSpan.primitiveCount = (uint32_t)capturedGeometry.primitives.size();
				instance.mask = ApplyNRIOccurrenceWorkloadMaskPolicy(
					capturedGeometry, capturedGpuMaterials, capturedMaskSpan, NRIOccurrenceWorkloadMaskScope::CapturedGeometry,
					instance.mask, workloadMaskFacts, mLastPerfShellTraceStats.occurrenceWorkloadMasks);
				if ((instance.mask & NRI_TLAS_MASK_MAIN) != 0u &&
					RangeHasTranslucentEffectMaterial(capturedGeometry, capturedGpuMaterials, 0u, (uint32_t)capturedGeometry.primitives.size()))
				{
					instance.mask = (uint8_t)(instance.mask | NRI_TLAS_MASK_TRANSLUCENT_EFFECT);
				}
				instance.accelerationStructureHandle = mFrameBuffer->mRayTracing.GetAccelerationStructureHandle(*dynamicBottomLevelAS.accelerationStructure);

				auto& instances = mSelectCapturedTopLevelInstanceScratch;
				instances.clear();
				instances.push_back(instance);
				accelerationReady = BuildTopLevelAccelerationStructure(instances, SceneDataBufferMask_Dynamic, sceneInstances);
			}
		}
		else
		{
			accelerationReady = false;
		}
		activeGeometry = &capturedGeometry;
		activeGpuMaterials = &capturedGpuMaterials;
		emissiveSamplingContext.capturedGeometry = &capturedGeometry;
		}
	}

	if (activeSceneView == nullptr || activeGeometry == nullptr || activeGpuMaterials == nullptr || activeMaterialBridge == nullptr)
	{
		LogFallback("PT scene selection failed.");
		if (preserveHistory)
		{
			RestoreRenderSceneHistorySnapshot(history);
		}
		return false;
	}

	selectedSceneInstanceCount = (uint32_t)mBoundSceneInstances.size();
	if (!mGpuSceneHasDynamicOverlay)
	{
		selectedStaticSceneInstanceCount = sceneLightUsesStaticMapScene ? selectedSceneInstanceCount : 0u;
		selectedDynamicSceneInstanceCount = sceneLightUsesStaticMapScene ? 0u : selectedSceneInstanceCount;
		selectedPersistentVoxelSceneInstanceCount = 0u;
	}
	mLastPerfShellTraceStats.sceneInstanceCount = selectedSceneInstanceCount;
	mLastPerfShellTraceStats.sceneInstanceStaticCount = selectedStaticSceneInstanceCount;
	mLastPerfShellTraceStats.sceneInstanceDynamicCount = selectedDynamicSceneInstanceCount;
	mLastPerfShellTraceStats.sceneInstancePersistentVoxelCount = selectedPersistentVoxelSceneInstanceCount;

	RefreshSceneLightSystem(
		sceneLightUsesStaticMapScene,
		sceneLightCapturedView,
		sceneLightCapturedMaterials,
		sceneLightDynamicView,
		sceneLightDynamicMaterials,
		hasSurfaceLightOverlayForFrame ? &surfaceLightSceneView : nullptr,
		hasSurfaceLightOverlayForFrame ? &surfaceLightMaterialBridge : nullptr,
		appendPersistentVoxelSceneLights,
		preserveHistory ? nullptr : &mWeaponEventBatch.Events());

	bool refreshedSceneDataAfterLightRebuild = false;
	if (mGpuSceneHasDynamicOverlay &&
		activeMaterialBridge == &combinedMaterialBridge &&
		!overlayGeometry.primitives.empty())
	{
		const auto materialPatch = [&]()
		{
			ScopedPtPerfTimer shellTimer(mLastPerfShellTraceStats.postLightMaterialMs);
			PerfAuditScope auditTimer(PerfAuditMetric::MaterialPostLightRefreshNs);
			const nri_scene::MaterialBridgeData& refreshedMaterialSource =
				mSceneTextureStableSlotsActive ?
				mSceneMaterialFrameCache.ResolveTextureSlots(mSceneTextures.SlotTable()) :
				combinedMaterialBridge;
			return RefreshCombinedMaterialProduct(
				refreshedMaterialSource,
				mStaticMapScene.gpuMaterials.size(),
				mSceneMaterialFrameCache.PersistentMaterialCount(),
				deferredTextureMaterialIndices,
				combinedGpuMaterials, nullptr, dynamicGpuMaterials,
				&mSceneMaterialFrameCache.UniformDefaultRanges());
		}();
		if (!materialPatch.valid)
		{
			LogFallback("PT runtime overlay material refresh produced an invalid material slice.");
			if (preserveHistory) RestoreRenderSceneHistorySnapshot(history);
			return false;
		}
		const uint32_t preservedPendingTextureMaterialCount = (uint32_t)materialPatch.preservedRows;
		if (preservedPendingTextureMaterialCount > 0 && nri_ptscenestats)
		{
			Printf(
				"NRI PT scene textures: event=runtime_pending_preserve deferred_materials=%u preserved_materials=%u action=preserve-transparent-material-proxy\n",
				(uint32_t)deferredTextureMaterialIndices.size(),
				preservedPendingTextureMaterialCount);
		}
		if (materialPatch.changed)
		{
			const size_t postLightStaticCount = mStaticMapScene.gpuMaterials.size();
			const size_t postLightPersistentCount = mSceneMaterialFrameCache.PersistentMaterialCount();
			const nri_scene::MaterialData* postLightPersistentPtr =
				postLightPersistentCount != 0 && postLightStaticCount + postLightPersistentCount <= combinedGpuMaterials.size()
					? combinedGpuMaterials.data() + postLightStaticCount
					: nullptr;
			if ((materialPatch.dynamicChanged && !UploadSceneBuffers(overlayGeometry, dynamicGpuMaterials)) ||
				(materialPatch.persistentChanged && !UploadPersistentVoxelArenaMaterialBuffers(postLightPersistentPtr, postLightPersistentCount, true)) ||
				!NRISceneUploadManager::UpdateSceneDataSet(*this,
					mStaticVertexBuffer,
					mStaticIndexBuffer,
					mStaticPrimitiveBuffer,
					mStaticMaterialBuffer,
					GetCurrentDynamicVertexBuffer(),
					GetCurrentDynamicIndexBuffer(),
					GetCurrentDynamicPrimitiveBuffer(),
					GetCurrentDynamicMaterialBuffer(),
					mBoundSceneInstances,
					(uint32_t)mStaticMapScene.geometry.primitives.size(),
					(uint32_t)overlayGeometry.primitives.size(),
					(uint32_t)mStaticMapScene.gpuMaterials.size(),
					(uint32_t)dynamicGpuMaterials.size(),
					"resident_overlay_material_refresh"))
			{
				LogFallback("PT runtime overlay material refresh failed after scene-light rebuild.");
				if (preserveHistory)
				{
					RestoreRenderSceneHistorySnapshot(history);
				}
				return false;
			}

			activeGpuMaterials = &combinedGpuMaterials;
			refreshedSceneDataAfterLightRebuild = true;
		}
	}

	if (mRuntimeLightSceneDataDirty && !refreshedSceneDataAfterLightRebuild)
	{
		if (mGpuSceneHasDynamicOverlay)
		{
			if (!NRISceneUploadManager::UpdateRuntimeLightAndSectorSceneData(*this, "runtime_overlay_light_refresh") &&
				!NRISceneUploadManager::UpdateSceneDataSet(*this,
				mStaticVertexBuffer,
				mStaticIndexBuffer,
				mStaticPrimitiveBuffer,
				mStaticMaterialBuffer,
				GetCurrentDynamicVertexBuffer(),
				GetCurrentDynamicIndexBuffer(),
				GetCurrentDynamicPrimitiveBuffer(),
				GetCurrentDynamicMaterialBuffer(),
				mBoundSceneInstances,
				(uint32_t)mStaticMapScene.geometry.primitives.size(),
				(uint32_t)overlayGeometry.primitives.size(),
				(uint32_t)mStaticMapScene.gpuMaterials.size(),
				(uint32_t)dynamicGpuMaterials.size(),
				"runtime_overlay_light_refresh"))
			{
				LogFallback("PT runtime overlay light refresh failed after scene-light rebuild.");
				if (preserveHistory)
				{
					RestoreRenderSceneHistorySnapshot(history);
				}
				return false;
			}
		}
		else if (!sceneLightUsesStaticMapScene)
		{
			if (!NRISceneUploadManager::UpdateRuntimeLightAndSectorSceneData(*this, "captured_scene_light_refresh") &&
				!NRISceneUploadManager::UpdateSceneDataSet(*this,
				GetCurrentDynamicVertexBuffer(),
				GetCurrentDynamicIndexBuffer(),
				GetCurrentDynamicPrimitiveBuffer(),
				GetCurrentDynamicMaterialBuffer(),
				GetCurrentDynamicVertexBuffer(),
				GetCurrentDynamicIndexBuffer(),
				GetCurrentDynamicPrimitiveBuffer(),
				GetCurrentDynamicMaterialBuffer(),
				mBoundSceneInstances,
				0u,
				(uint32_t)capturedGeometry.primitives.size(),
				0u,
				(uint32_t)capturedGpuMaterials.size(),
				"captured_scene_light_refresh"))
			{
				LogFallback("PT captured scene light refresh failed after scene-light rebuild.");
				if (preserveHistory)
				{
					RestoreRenderSceneHistorySnapshot(history);
				}
				return false;
			}
		}
	}

	if (sceneLightUsesStaticMapScene && !mGpuSceneHasDynamicOverlay)
	{
		const bool needsResidentStaticLightRefresh =
			!IsCurrentSceneDataDescriptorsInitialized() ||
			mRuntimeLightSceneDataDirty ||
			!mSceneLights.GetAnalyticLights().activeLights.empty() ||
			mBoundRuntimeLightCount != 0 ||
			mSceneLights.GetSectorLighting().activeSectorCount > 0 ||
			mBoundSectorLightActiveCount != 0;
		if (needsResidentStaticLightRefresh)
		{
			if (!RefreshResidentStaticSceneDataSet())
			{
				LogFallback("PT static scene light refresh failed.");
				if (preserveHistory)
				{
					RestoreRenderSceneHistorySnapshot(history);
				}
				return false;
			}
		}
	}

	if (emissiveSamplingContext.staticGeometry != nullptr)
	{
		emissiveSamplingContext.staticGeometryIdentity = nri_scene::HashCombine64(
			mStaticMapScene.contentBuildSerial, mStaticMapScene.geometryGeneration);
	}
	if (emissiveSamplingContext.capturedGeometry != nullptr)
		emissiveSamplingContext.capturedGeometryIdentity = NRIEmissiveGeometryCache::PublishTransientIdentity();
	if (!UpdateEmissiveSamplingBuffers(emissiveSamplingContext, nullptr, true))
	{
		LogFallback("PT emissive primitive update failed.");
		if (preserveHistory)
		{
			RestoreRenderSceneHistorySnapshot(history);
		}
		return false;
	}
	if (!BuildEmissiveTopLevelAccelerationStructure())
	{
		LogFallback("PT emissive TLAS update failed.");
		if (preserveHistory)
		{
			RestoreRenderSceneHistorySnapshot(history);
		}
		return false;
	}

	// Static-only reuse may skip the ordinary texture and scene-data refreshes.
	// Still reconcile changed/deleted decals before publishing this frame.
	if (mWallDecals.NeedsTextureResolve())
	{
		std::vector<nri_scene::MaterialData> decalTextureMaterialScratch;
		if (!EnsureSceneTextures(*activeSceneView, *activeMaterialBridge, decalTextureMaterialScratch,
			preserveHistory, "wall_decal_refresh", nullptr, NRISceneTextureMissPolicy::Synchronous, nullptr, true))
		{
			LogFallback("PT wall decal texture refresh failed.");
			if (preserveHistory) RestoreRenderSceneHistorySnapshot(history);
			return false;
		}
	}
	bool decalWaitedForWrites = false;
	if (!NRISceneUploadManager::UpdateWallDecalBuffers(*this, &decalWaitedForWrites, true))
	{
		LogFallback("PT wall decal upload failed.");
		if (preserveHistory) RestoreRenderSceneHistorySnapshot(history);
		return false;
	}

	if (!currentTraceBindingsReady())
	{
		LogFallback("PT current queued-frame scene bindings became incomplete after scene construction; skipping TraceOpaque.");
		if (preserveHistory)
		{
			RestoreRenderSceneHistorySnapshot(history);
		}
		return false;
	}

	TraceRuntimeLinkEvents(di);
	if ((int)nri_ptmutationcausetrace > 0 && (bool)nri_ptmutationworklistobserve &&
		(int)nri_ptmutationworklistvalidate == 0 && !preserveHistory)
	{
		NRIRuntimeMutationPublicationTrace::Context context;
		context.epoch = mRuntimeMutation.causeTrace.Epoch();
		context.build = mMapWorld.buildSerial;
		context.frame = mFrameIndex;
		context.tick = (uint64_t)PlayClock;
		context.simulation = inputs.simulationGeneration;
		context.presentation = inputs.presentationGeneration;
		context.focusChunk = (int)nri_ptmutationcausechunk;
		context.focusList = (const char*)nri_ptmutationcausechunks;
		context.frameSlot = GetCurrentQueuedFrameIndex();
		context.selectedStatic = mUsedStaticMapSceneLastFrame;
		context.visibleWords = &mCurrentVisibleChunkWords;
		context.vertexBufferHash = mStaticVertexBuffer.payloadHash;
		context.primitiveBufferHash = mStaticPrimitiveBuffer.payloadHash;
		context.materialBufferHash = mStaticMaterialBuffer.payloadHash;
		mRuntimeMutation.publicationTrace.TraceSelected(context, mMapWorld, mStaticMapScene, mStaticMapChunkAtlas,
			mStaticSceneResidency.Registry(), mBoundSceneInstances, GetCurrentWorldTlasFrameSlot(),
			runtimeSpaceLinkGeometry, runtimeMutationFrame.geometry, activeDynamicGeometry,
			[&](uint32_t index)
			{
				NRIRuntimeMutationPublicationTrace::Replacement result;
				if (const auto* replacement = mRuntimeMutation.FindReplacement(index))
				{
					result.baseline = replacement->baselineSignature;
					result.preparedBaseline = replacement->replacementBaseline.signature;
					result.revision = replacement->registryInputRevision;
					result.source = mRuntimeMutation.GetWorklistCandidateSourceMask(index);
					result.reason = replacement->reasonMask;
					result.active = replacement->active;
					result.valid = replacement->valid;
					result.authoritative = replacement->residentAuthoritative;
					result.materialDeferred = replacement->deferredMaterialRefresh;
					result.structuralDeferred = replacement->deferredStructuralRebuild;
					result.materialDeferredFrame = replacement->deferredMaterialFrame;
					result.structuralDeferredFrame = replacement->deferredStructuralFrame;
				}
				return result;
			});
	}
	else if ((int)nri_ptmutationcausetrace <= 0)
		mRuntimeMutation.publicationTrace.Reset();
	LogBridgeStats(activeStats);
	if (activeStats.unsupportedModelDrawItems > 0)
	{
		LogFallback("generic GLDL_MODELS content is unsupported in the PT bridge; rendering the supported PT scene without those model draws.");
	}

	Copy3(activeSceneView->skyColor, mSkyColor);
	Copy3(activeSceneView->groundColor, mGroundColor);
	if (!preserveHistory)
	{
		NRISceneSurfaceProbeFrameBuildRequest surfaceProbeFrameRequest = {};
		surfaceProbeFrameRequest.usesStaticMapScene = mUsedStaticMapSceneLastFrame;
		surfaceProbeFrameRequest.activeStaticProbePrimitiveCount = activeStaticProbePrimitiveCount;
		surfaceProbeFrameRequest.runtimeSpaceLinkGeometry = &runtimeSpaceLinkGeometry;
		surfaceProbeFrameRequest.runtimeMutationGeometry = &runtimeMutationFrame.geometry;
		surfaceProbeFrameRequest.overlayGeometry = &overlayGeometry;
		surfaceProbeFrameRequest.activeDynamicGeometry = activeDynamicGeometry;
		const NRISceneSurfaceProbeFrameInputs surfaceProbeFrameInputs =
			MakeNRISceneSurfaceProbeFrameInputs(surfaceProbeFrameRequest);
		mSurfaceProbeFrame = BuildNRISceneSurfaceProbeFrameState(surfaceProbeFrameInputs);
		mSurfaceProbeFrame.overlayMaterialOffset = mUsedStaticMapSceneLastFrame ? combinedOverlayMaterialOffset : 0u;

		if ((int)nri_ptsurfaceprobe > 0 || !mUsedStaticMapSceneLastFrame)
		{
			UpdateSurfaceProbe(*activeGeometry, activeMaterialBridge, activeGpuMaterials, true);
		}
		else if (mSurfaceProbe.Last().valid)
		{
			mSurfaceProbe.Reset();
		}
	}
	if (activeGeometry->primitives.empty())
	{
		LogFallback("PT scene path produced no supported opaque geometry.");
		if (preserveHistory)
		{
			RestoreRenderSceneHistorySnapshot(history);
		}
		return false;
	}

	if (mUsedStaticMapSceneLastFrame)
	{
		PrepareSceneTextureInputsForCompute();
	}


	return true;
}
