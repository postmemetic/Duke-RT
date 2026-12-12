#ifndef RAZE_NRI_PT_RAYTRACING_SHARED_HLSLI
#define RAZE_NRI_PT_RAYTRACING_SHARED_HLSLI

#ifndef NRI_SHADER_PERF_AUDIT_ONLY
#define NRI_SHADER_PERF_AUDIT_ONLY 0
#endif
#if NRI_SHADER_PERF_AUDIT_ONLY && !NRI_SHADER_DIAGNOSTICS
#error Performance audit shaders must be diagnostic variants
#endif

#include "Shared.hlsli"
#include "MotionContracts.hlsli"
#include "StaticShadingData.hlsli"
#include "RayQueryContinuation.hlsli"
#include "ActorSpriteWorkloads.hlsli"
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_SCENE) || defined(NRI_ENABLE_PERSISTENT_VOXEL_PAGE)
#include "PersistentVoxelPage.hlsli"
#endif

StructuredBuffer<StaticTangentData> gStaticTangents : register(t28, space2);

#ifndef NRI_STATIC_TANGENT_ORACLE_ONLY
#define NRI_STATIC_TANGENT_ORACLE_ONLY 0
#endif
#if NRI_STATIC_TANGENT_ORACLE_ONLY && NRI_SHADER_DIAGNOSTICS
#error Static tangent validation must not enable unrelated broad diagnostics
#endif
#if NRI_STATIC_TANGENT_ORACLE_ONLY && (NRI_SPATIAL_ABSENCE_FORMAT == 2 || NRI_FILTER_COMPARATOR)
#error Static tangent validation cannot select comparison workloads
#endif
#if NRI_STATIC_TANGENT_ORACLE_ONLY
bool StaticTangentOracleStatsEnabled()
{
	return (gTraceConstants.Flags & NRI_FLAG_TRACE_SHADER_STATS) != 0u;
}
void TraceStaticTangentStatAdd(uint index, uint value)
{
	if (StaticTangentOracleStatsEnabled())
		InterlockedAdd(gTraceShaderStats[index], value);
}
#endif

#if NRI_STATIC_TANGENT_ORACLE_ONLY
// Invocation-local budgets: only four pixels, at most eight calls per pixel.
static uint gStaticTangentProbeRemaining = 0u;
static bool gStaticTangentCompared = false;
static bool gStaticTangentCandidateSuccess = false;
static float3 gStaticTangentCandidateT = 0.0;
static float3 gStaticTangentCandidateB = 0.0;
#endif

#ifndef NRI_SPATIAL_ABSENCE_FORMAT
#define NRI_SPATIAL_ABSENCE_FORMAT 0
#endif

#ifndef NRI_FILTER_COMPARATOR
#define NRI_FILTER_COMPARATOR 0
#endif

#if NRI_SPATIAL_ABSENCE_FORMAT < 0 || NRI_SPATIAL_ABSENCE_FORMAT > 2
#error NRI_SPATIAL_ABSENCE_FORMAT must be 0 (raw), 1 (typed), or 2 (compare)
#endif

struct HitData
{
	bool hit;
	uint temporalFlags;
	uint dataSource;
	uint primitiveIndex;
	uint portalIndex;
	uint instanceId;
#if defined(NRI_INDIRECT_RADIANCE_CACHE)
	uint pathFlags;
#endif
	float2 barycentrics;
	float distance;
	float3 position;
	float3 normal;
	float2 uv;
	uint materialIndex;
};

static const uint SCENE_DATA_SOURCE_STATIC = 0u;
static const uint SCENE_DATA_SOURCE_DYNAMIC = 1u;
static const uint SCENE_DATA_SOURCE_PERSISTENT_VOXEL = 2u;
static const uint PORTAL_TRAVERSAL_CLASS_NONE = 0u;
static const uint PORTAL_TRAVERSAL_CLASS_REFLECTIVE = 1u;
static const uint PORTAL_TRAVERSAL_CLASS_SPACE_TRANSFER = 2u;
static const uint PORTAL_TRAVERSAL_CLASS_RUNTIME_BOUND = 3u;
#if defined(NRI_INDIRECT_RADIANCE_CACHE)
static const uint HIT_PATH_FLAG_REFLECTION = 1u;
static const uint HIT_PATH_FLAG_SPACE_TRANSFER = 2u;
#endif
static const float TRACE_MIN_DISTANCE = 1e-4;
static const uint TRACE_FILTER_SKIP_LIMIT = 64u;
static const uint TRACE_STATS_KIND_PRIMARY = 0u;
static const uint TRACE_STATS_KIND_UNGATED = 1u;
static const uint TRACE_STATS_KIND_SUN = 2u;
static const uint TRACE_STATS_KIND_POINT = 3u;
static const uint TRACE_STATS_KIND_EMISSIVE = 4u;
static const uint TRACE_STATS_KIND_FAST_EMISSIVE = 5u;
static const uint TRACE_STATS_KIND_COUNT = 6u;
// Local primary-visibility history signal. It never crosses a CPU/GPU
// structure boundary; TraceOpaque maps it onto motion.w for TAA.
static const uint HIT_TEMPORAL_FLAG_ACTOR_CENSUS_REJECTED = 1u << 0u;
static const uint TRACE_STAT_CALLS = 0u;
static const uint TRACE_STAT_PRIMARY_CALLS = 1u;
static const uint TRACE_STAT_UNGATED_CALLS = 2u;
static const uint TRACE_STAT_SUN_CALLS = 3u;
static const uint TRACE_STAT_POINT_CALLS = 4u;
static const uint TRACE_STAT_EMISSIVE_CALLS = 5u;
static const uint TRACE_STAT_FAST_EMISSIVE_CALLS = 6u;
static const uint TRACE_STAT_COMMITTED = 7u;
static const uint TRACE_STAT_MISS = 8u;
static const uint TRACE_STAT_ACCEPT_STATIC = 9u;
static const uint TRACE_STAT_ACCEPT_DYNAMIC = 10u;
static const uint TRACE_STAT_ACCEPT_VOXEL = 11u;
static const uint TRACE_STAT_FILTER_SKIPS = 12u;
static const uint TRACE_STAT_MAX_SKIP = 13u;
static const uint TRACE_STAT_SKIP_LIMIT = 14u;
static const uint TRACE_STAT_REJECT_REFLECTION = 15u;
static const uint TRACE_STAT_REJECT_VISIBLE = 16u;
static const uint TRACE_STAT_REJECT_HIDDEN_FLAT = 17u;
static const uint TRACE_STAT_REJECT_ONEWAY = 18u;
static const uint TRACE_STAT_REJECT_TRANSPARENT = 19u;
static const uint TRACE_STAT_REJECT_NO_SHADOW = 20u;
static const uint TRACE_STAT_REJECT_STATIC = 21u;
static const uint TRACE_STAT_REJECT_DYNAMIC = 22u;
static const uint TRACE_STAT_REJECT_VOXEL = 23u;
static const uint TRACE_STAT_RUNTIME_CANDIDATES = 24u;
static const uint TRACE_STAT_RUNTIME_DISTANCE = 25u;
static const uint TRACE_STAT_RUNTIME_LAMBERT = 26u;
static const uint TRACE_STAT_RUNTIME_SHADOW_RAYS = 27u;
static const uint TRACE_STAT_EMISSIVE_SAMPLES = 28u;
static const uint TRACE_STAT_EMISSIVE_SHADOW_RAYS = 29u;
static const uint TRACE_STAT_INSTANCE_COMMITTED_OVERFLOW = 30u;
static const uint TRACE_STAT_INSTANCE_ACCEPTED_OVERFLOW = 31u;
static const uint TRACE_STAT_PRIMARY_HIT_PIXELS = 32u;
static const uint TRACE_STAT_PRIMARY_MISS_PIXELS = 33u;
static const uint TRACE_STAT_PRIMARY_HIT_STATIC = 34u;
static const uint TRACE_STAT_PRIMARY_HIT_DYNAMIC = 35u;
static const uint TRACE_STAT_PRIMARY_HIT_VOXEL = 36u;
static const uint TRACE_STAT_MATERIAL_FULLBRIGHT = 37u;
static const uint TRACE_STAT_MATERIAL_EMISSIVE = 38u;
static const uint TRACE_STAT_DIRECTIONAL_SHADOW_TESTS = 39u;
static const uint TRACE_STAT_RUNTIME_TILE_NONEMPTY = 40u;
static const uint TRACE_STAT_RUNTIME_TILE_MAX = 41u;
static const uint TRACE_STAT_RUNTIME_SHADOW_VISIBLE = 42u;
static const uint TRACE_STAT_RUNTIME_SHADOW_OCCLUDED = 43u;
static const uint TRACE_STAT_EMISSIVE_CANDIDATE_NONE = 44u;
static const uint TRACE_STAT_EMISSIVE_LIGHT_ZERO = 45u;
static const uint TRACE_STAT_EMISSIVE_DISTANCE_REJECT = 46u;
static const uint TRACE_STAT_EMISSIVE_RECEIVER_LAMBERT_REJECT = 47u;
static const uint TRACE_STAT_EMISSIVE_EMITTER_LAMBERT_REJECT = 48u;
static const uint TRACE_STAT_EMISSIVE_VISIBILITY_VISIBLE = 49u;
static const uint TRACE_STAT_EMISSIVE_VISIBILITY_OCCLUDED = 50u;
static const uint TRACE_STAT_EMISSIVE_CONTRIBUTED = 51u;
static const uint TRACE_STAT_INDIRECT_DIFFUSE_CALLS = 52u;
static const uint TRACE_STAT_INDIRECT_DIFFUSE_BOUNCES = 53u;
static const uint TRACE_STAT_INDIRECT_SPECULAR_CALLS = 54u;
static const uint TRACE_STAT_INDIRECT_SPECULAR_BOUNCES = 55u;
static const uint TRACE_STAT_INDIRECT_DIFFUSE_MISSES = 56u;
static const uint TRACE_STAT_INDIRECT_SPECULAR_MISSES = 57u;
static const uint TRACE_STAT_FAST_EMISSIVE_SHADOW_CALLS = 58u;
static const uint TRACE_STAT_TRACED_EMISSIVE_SHADOW_CALLS = 59u;
static const uint TRACE_STAT_POINT_SHADOW_CALLS = 60u;
static const uint TRACE_STAT_SUN_SHADOW_CALLS = 61u;
static const uint TRACE_STAT_RUNTIME_SOFT_SHADOW_SAMPLES = 62u;
static const uint TRACE_STAT_RUNTIME_SOFT_TRANSPORT = 63u;
static const uint TRACE_STAT_SPATIAL_REJECT_PRIMARY = 64u;
static const uint TRACE_STAT_SPATIAL_REJECT_UNGATED = 65u;
static const uint TRACE_STAT_SPATIAL_REJECT_SUN = 66u;
static const uint TRACE_STAT_SPATIAL_REJECT_POINT = 67u;
static const uint TRACE_STAT_SPATIAL_REJECT_EMISSIVE = 68u;
static const uint TRACE_STAT_SPATIAL_REJECT_FAST_EMISSIVE = 69u;
static const uint TRACE_STAT_SPATIAL_SNAPSHOT_FAIL_OPEN = 70u;
static const uint TRACE_STAT_SPATIAL_WITNESS_TESTS = 71u;
static const uint TRACE_STAT_SPATIAL_SNAPSHOT_INVALID = 72u;
static const uint TRACE_STAT_SPATIAL_FRAME_MISMATCH = 73u;
static const uint TRACE_STAT_SPATIAL_OUTSIDE_GUARD = 74u;
static const uint TRACE_STAT_SPATIAL_LOOKUP_MISS = 75u;
static const uint TRACE_STAT_SPATIAL_OUTSIDE_UNION = 76u;
static const uint TRACE_STAT_SPATIAL_EXACT_MISS = 77u;
static const uint TRACE_STAT_ACTOR_CENSUS_REJECT = 78u;
static const uint SPATIAL_PROBE_OUTCOME_DISABLED = 0u;
static const uint SPATIAL_PROBE_OUTCOME_SNAPSHOT_INVALID = 1u;
static const uint SPATIAL_PROBE_OUTCOME_FRAME_MISMATCH = 2u;
static const uint SPATIAL_PROBE_OUTCOME_OUTSIDE_GUARD = 3u;
static const uint SPATIAL_PROBE_OUTCOME_LOOKUP_INVALID = 4u;
static const uint SPATIAL_PROBE_OUTCOME_OUTSIDE_UNION = 5u;
static const uint SPATIAL_PROBE_OUTCOME_NEGATIVE_FOOTPRINT_MISS = 6u;
static const uint SPATIAL_PROBE_OUTCOME_PAIR_BOUNDS_MISS = 7u;
static const uint SPATIAL_PROBE_OUTCOME_POSITIVE_FOOTPRINT_MISS = 8u;
static const uint SPATIAL_PROBE_OUTCOME_REJECT = 9u;
static const uint SPATIAL_PROBE_OUTCOME_COUNT = 10u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CALLS = 0u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATES = 1u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_OUTCOME_BASE = 2u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_CLAIM = 12u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_OUTCOME = 13u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_SOURCE = 14u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_INSTANCE = 15u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_PRIMITIVE = 16u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_CHUNK = 17u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_POSITION_X = 18u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_POSITION_Y = 19u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_POSITION_Z = 20u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_MATCHED_POSITIVE_CHUNK = 21u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_STAGE = 22u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_CELL_REFERENCES = 23u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_BEST_MARGIN = 24u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_BEST_TRIANGLE = 25u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_MATERIAL_FLAGS = 26u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_VALID = 27u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_SOURCE = 28u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_INSTANCE = 29u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_PRIMITIVE = 30u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_CHUNK = 31u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_POSITION_X = 32u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_POSITION_Y = 33u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_POSITION_Z = 34u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_STRIDE = 35u;
static const uint TRACE_STAT_SPATIAL_PROBE_RAY_BASE = 79u;
static const uint TRACE_STAT_SPATIAL_PROBE_PIXEL_STRIDE = 8u;
static const uint TRACE_STAT_SPATIAL_PROBE_PIXEL_BASE =
	TRACE_STAT_SPATIAL_PROBE_RAY_BASE + TRACE_STATS_KIND_COUNT * TRACE_STAT_SPATIAL_PROBE_RAY_STRIDE;
static const uint TRACE_STAT_SPATIAL_PROBE_TARGET_PIXEL_BASE = TRACE_STAT_SPATIAL_PROBE_PIXEL_BASE;
static const uint TRACE_STAT_SPATIAL_PROBE_REFERENCE_PIXEL_BASE =
	TRACE_STAT_SPATIAL_PROBE_PIXEL_BASE + TRACE_STAT_SPATIAL_PROBE_PIXEL_STRIDE;
static const uint TRACE_STAT_SPATIAL_COMPARE_BASE =
	TRACE_STAT_SPATIAL_PROBE_PIXEL_BASE + 2u * TRACE_STAT_SPATIAL_PROBE_PIXEL_STRIDE;
static const uint TRACE_STAT_SPATIAL_COMPARE_COUNT = 5u;
static const uint TRACE_STAT_SPATIAL_COMPARE_TOTAL = TRACE_STAT_SPATIAL_COMPARE_BASE + 0u;
static const uint TRACE_STAT_SPATIAL_COMPARE_TYPED_UNAVAILABLE = TRACE_STAT_SPATIAL_COMPARE_BASE + 1u;
static const uint TRACE_STAT_SPATIAL_COMPARE_OUTCOME_MISMATCH = TRACE_STAT_SPATIAL_COMPARE_BASE + 2u;
static const uint TRACE_STAT_SPATIAL_COMPARE_POSITIVE_MISMATCH = TRACE_STAT_SPATIAL_COMPARE_BASE + 3u;
static const uint TRACE_STAT_SPATIAL_COMPARE_PROBE_MISMATCH = TRACE_STAT_SPATIAL_COMPARE_BASE + 4u;
static const uint TRACE_STAT_FILTER_QUERY_BASE = TRACE_STAT_SPATIAL_COMPARE_BASE + TRACE_STAT_SPATIAL_COMPARE_COUNT;
static const uint TRACE_STAT_FILTER_QUERY_COUNT = 16u;
static const uint TRACE_STAT_FILTER_QUERY_INITS = TRACE_STAT_FILTER_QUERY_BASE + 0u;
static const uint TRACE_STAT_FILTER_CANDIDATES = TRACE_STAT_FILTER_QUERY_BASE + 1u;
static const uint TRACE_STAT_FILTER_REFLECTION_IGNORES = TRACE_STAT_FILTER_QUERY_BASE + 2u;
static const uint TRACE_STAT_FILTER_CANDIDATE_COMMITS = TRACE_STAT_FILTER_QUERY_BASE + 3u;
static const uint TRACE_STAT_FILTER_UNEXPECTED_COMMITS = TRACE_STAT_FILTER_QUERY_BASE + 4u;
static const uint TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS = TRACE_STAT_FILTER_QUERY_BASE + 5u;
static const uint TRACE_STAT_FILTER_COMPARE_TOTAL = TRACE_STAT_FILTER_QUERY_BASE + 6u;
static const uint TRACE_STAT_FILTER_COMPARE_EXCLUDED_PROBE = TRACE_STAT_FILTER_QUERY_BASE + 7u;
static const uint TRACE_STAT_FILTER_COMPARE_MATCH = TRACE_STAT_FILTER_QUERY_BASE + 8u;
static const uint TRACE_STAT_FILTER_COMPARE_HIT_MISS = TRACE_STAT_FILTER_QUERY_BASE + 9u;
static const uint TRACE_STAT_FILTER_COMPARE_IDENTITY = TRACE_STAT_FILTER_QUERY_BASE + 10u;
static const uint TRACE_STAT_FILTER_COMPARE_DISTANCE = TRACE_STAT_FILTER_QUERY_BASE + 11u;
static const uint TRACE_STAT_FILTER_COMPARE_SURFACE = TRACE_STAT_FILTER_QUERY_BASE + 12u;
static const uint TRACE_STAT_FILTER_COMPARE_PORTAL = TRACE_STAT_FILTER_QUERY_BASE + 13u;
static const uint TRACE_STAT_FILTER_COMPARE_TEMPORAL = TRACE_STAT_FILTER_QUERY_BASE + 14u;
static const uint TRACE_STAT_FILTER_COMPARE_SKIP_LIMIT = TRACE_STAT_FILTER_QUERY_BASE + 15u;
static const uint TRACE_STAT_SURFACE_PROBE_BASE = TRACE_STAT_FILTER_QUERY_BASE + TRACE_STAT_FILTER_QUERY_COUNT;
static const uint TRACE_STAT_SURFACE_PROBE_COUNT = 11u;
static const uint TRACE_STAT_SURFACE_PROBE_VALID = TRACE_STAT_SURFACE_PROBE_BASE + 0u;
static const uint TRACE_STAT_SURFACE_PROBE_SOURCE = TRACE_STAT_SURFACE_PROBE_BASE + 1u;
static const uint TRACE_STAT_SURFACE_PROBE_INSTANCE = TRACE_STAT_SURFACE_PROBE_BASE + 2u;
static const uint TRACE_STAT_SURFACE_PROBE_PRIMITIVE = TRACE_STAT_SURFACE_PROBE_BASE + 3u;
static const uint TRACE_STAT_SURFACE_PROBE_MATERIAL = TRACE_STAT_SURFACE_PROBE_BASE + 4u;
static const uint TRACE_STAT_SURFACE_PROBE_TEXTURE = TRACE_STAT_SURFACE_PROBE_BASE + 5u;
static const uint TRACE_STAT_SURFACE_PROBE_PALETTE = TRACE_STAT_SURFACE_PROBE_BASE + 6u;
static const uint TRACE_STAT_SURFACE_PROBE_FLAGS = TRACE_STAT_SURFACE_PROBE_BASE + 7u;
static const uint TRACE_STAT_SURFACE_PROBE_LIGHTING_FLAGS = TRACE_STAT_SURFACE_PROBE_BASE + 8u;
static const uint TRACE_STAT_SURFACE_PROBE_FLUID_BINDING = TRACE_STAT_SURFACE_PROBE_BASE + 9u;
static const uint TRACE_STAT_SURFACE_PROBE_FLUID_ACTIVE = TRACE_STAT_SURFACE_PROBE_BASE + 10u;
static const uint TRACE_STAT_MOTION_AUDIT_BASE = TRACE_STAT_SURFACE_PROBE_BASE + TRACE_STAT_SURFACE_PROBE_COUNT;
static const uint TRACE_STAT_MOTION_AUDIT_COUNT = 64u;
static const uint TRACE_STAT_MOTION_AUDIT_VALID = TRACE_STAT_MOTION_AUDIT_BASE + 0u;
static const uint TRACE_STAT_MOTION_SOURCE_COUNTER_BASE = TRACE_STAT_MOTION_AUDIT_BASE + 32u;
static const uint TRACE_STAT_MOTION_REASON_COUNTER_BASE = TRACE_STAT_MOTION_AUDIT_BASE + 40u;
static const uint TRACE_STAT_INSTANCE_BUCKET_COUNT = 1024u;
static const uint TRACE_STAT_INSTANCE_COMMITTED_BASE =
	TRACE_STAT_MOTION_AUDIT_BASE + TRACE_STAT_MOTION_AUDIT_COUNT;
static const uint TRACE_STAT_INSTANCE_ACCEPTED_BASE = TRACE_STAT_INSTANCE_COMMITTED_BASE + TRACE_STAT_INSTANCE_BUCKET_COUNT;
static const uint TRACE_STAT_INSTANCE_KIND_COMMITTED_BASE = TRACE_STAT_INSTANCE_ACCEPTED_BASE + TRACE_STAT_INSTANCE_BUCKET_COUNT;
static const uint TRACE_STAT_PROFILE_BASE =
	TRACE_STAT_INSTANCE_KIND_COMMITTED_BASE + TRACE_STATS_KIND_COUNT * TRACE_STAT_INSTANCE_BUCKET_COUNT;
static const uint TRACE_STAT_PROFILE_INDIRECT_ELIGIBLE_PIXELS = TRACE_STAT_PROFILE_BASE + 0u;
static const uint TRACE_STAT_PROFILE_INDIRECT_SINGLE_LOBE_PIXELS = TRACE_STAT_PROFILE_BASE + 1u;
static const uint TRACE_STAT_PROFILE_INDIRECT_DUAL_LOBE_PIXELS = TRACE_STAT_PROFILE_BASE + 2u;
static const uint TRACE_STAT_PROFILE_INDIRECT_DIFFUSE_SELECTED_PIXELS = TRACE_STAT_PROFILE_BASE + 3u;
static const uint TRACE_STAT_PROFILE_INDIRECT_SPECULAR_SELECTED_PIXELS = TRACE_STAT_PROFILE_BASE + 4u;
static const uint TRACE_STAT_PROFILE_INDIRECT_PLAIN_MIRROR_FORCED_DUAL_PIXELS = TRACE_STAT_PROFILE_BASE + 5u;
static const uint TRACE_STAT_PROFILE_PLAIN_MIRROR_PRIMARY_REPLACEMENTS = TRACE_STAT_PROFILE_BASE + 6u;
static const uint TRACE_STAT_PROFILE_MIRROR_CONTINUATION_BASE = TRACE_STAT_PROFILE_BASE + 7u;
static const uint TRACE_STAT_PROFILE_PORTAL_CONTINUATION_BASE = TRACE_STAT_PROFILE_BASE + 13u;
static const uint TRACE_STAT_PROFILE_CONTINUATION_LIMIT_BASE = TRACE_STAT_PROFILE_BASE + 19u;
static const uint TRACE_STAT_PROFILE_DIFFUSE_BOUNCE_DEPTH_BASE = TRACE_STAT_PROFILE_BASE + 25u;
static const uint TRACE_STAT_PROFILE_SPECULAR_BOUNCE_DEPTH_BASE = TRACE_STAT_PROFILE_BASE + 29u;
static const uint TRACE_STAT_PROFILE_RESTART_HISTOGRAM_BASE = TRACE_STAT_PROFILE_BASE + 33u;
static const uint TRACE_STAT_PROFILE_RESTART_HISTOGRAM_STRIDE = TRACE_FILTER_SKIP_LIMIT + 1u;
static const uint TRACE_STAT_PROFILE_EMISSIVE_RESPONSE_RECORD_COUNT = TRACE_STAT_PROFILE_BASE + 423u;
static const uint TRACE_STAT_PROFILE_EMISSIVE_RESPONSE_SCAN_ITERATIONS = TRACE_STAT_PROFILE_BASE + 424u;
static const uint TRACE_STAT_PROFILE_EMISSIVE_RESPONSE_SCAN_HITS = TRACE_STAT_PROFILE_BASE + 425u;
static const uint TRACE_STAT_PROFILE_EMISSIVE_RESPONSE_SCAN_MISSES = TRACE_STAT_PROFILE_BASE + 426u;
static const uint TRACE_STAT_PROFILE_EMISSIVE_RESPONSE_SCAN_MAX_ITERATIONS = TRACE_STAT_PROFILE_BASE + 427u;
// Keep 428..431 reserved for independent profiler extensions.
static const uint TRACE_STAT_RESPONSE_LOOKUP_BASE = TRACE_STAT_PROFILE_BASE + 432u;
static const uint TRACE_STAT_RESPONSE_LOOKUP_MODE = TRACE_STAT_RESPONSE_LOOKUP_BASE + 0u;
static const uint TRACE_STAT_RESPONSE_LOOKUP_BINARY_CALLS = TRACE_STAT_RESPONSE_LOOKUP_BASE + 1u;
static const uint TRACE_STAT_RESPONSE_LOOKUP_ORACLE_CALLS = TRACE_STAT_RESPONSE_LOOKUP_BASE + 2u;
static const uint TRACE_STAT_RESPONSE_LOOKUP_ORACLE_MISMATCHES = TRACE_STAT_RESPONSE_LOOKUP_BASE + 3u;
static const uint TRACE_STAT_RESPONSE_LOOKUP_ORACLE_ITERATIONS = TRACE_STAT_RESPONSE_LOOKUP_BASE + 4u;
// Additive primary-geometry oracle region; preserve profile/response indices.
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE = TRACE_STAT_PROFILE_BASE + 440u;
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_COMPARISONS = TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE + 0u;
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_MISMATCH_PIXELS = TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE + 1u;
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_CURRENT_POSITION = TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE + 2u;
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_PREVIOUS_POSITION = TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE + 3u;
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_CURRENT_NORMAL = TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE + 4u;
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_PREVIOUS_NORMAL = TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE + 5u;
static const uint TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_IDENTITY = TRACE_STAT_PRIMARY_GEOMETRY_ORACLE_BASE + 6u;

// Additive absence profiling region: absolute indices 9038..9069.
// 20..23 hold the footprint oracle; 24..31 profile DATA2 applicability.
#if NRI_SHADER_DIAGNOSTICS
static const uint TRACE_STAT_ABSENCE_PROFILE_BASE = TRACE_STAT_PROFILE_BASE + 447u;
static const uint TRACE_STAT_ABSENCE_FOOTPRINT_CALLS = TRACE_STAT_ABSENCE_PROFILE_BASE + 0u;
static const uint TRACE_STAT_ABSENCE_FOOTPRINT_ELIGIBLE = TRACE_STAT_ABSENCE_PROFILE_BASE + 1u;
static const uint TRACE_STAT_ABSENCE_FOOTPRINT_PROBE_CALLS = TRACE_STAT_ABSENCE_PROFILE_BASE + 2u;
static const uint TRACE_STAT_ABSENCE_CERTIFICATE_TESTS = TRACE_STAT_ABSENCE_PROFILE_BASE + 3u;
static const uint TRACE_STAT_ABSENCE_CERTIFICATE_HITS = TRACE_STAT_ABSENCE_PROFILE_BASE + 4u;
static const uint TRACE_STAT_ABSENCE_REFERENCE_VISITS = TRACE_STAT_ABSENCE_PROFILE_BASE + 5u;
static const uint TRACE_STAT_ABSENCE_REFERENCE_AFTER_HIT = TRACE_STAT_ABSENCE_PROFILE_BASE + 6u;
static const uint TRACE_STAT_ABSENCE_TRIANGLE_VISITS = TRACE_STAT_ABSENCE_PROFILE_BASE + 7u;
static const uint TRACE_STAT_ABSENCE_TRIANGLE_AFTER_HIT = TRACE_STAT_ABSENCE_PROFILE_BASE + 8u;
static const uint TRACE_STAT_ABSENCE_TRIANGLE_FIRST_HITS = TRACE_STAT_ABSENCE_PROFILE_BASE + 9u;
static const uint TRACE_STAT_ABSENCE_AVOIDABLE_REFERENCES = TRACE_STAT_ABSENCE_PROFILE_BASE + 10u;
static const uint TRACE_STAT_ABSENCE_AVOIDABLE_TRIANGLES = TRACE_STAT_ABSENCE_PROFILE_BASE + 11u;
static const uint TRACE_STAT_ABSENCE_CANDIDATE_EVALUATIONS = TRACE_STAT_ABSENCE_PROFILE_BASE + 12u;
static const uint TRACE_STAT_ABSENCE_CANDIDATE_REJECTS = TRACE_STAT_ABSENCE_PROFILE_BASE + 13u;
static const uint TRACE_STAT_ABSENCE_FALLBACK_EVALUATIONS = TRACE_STAT_ABSENCE_PROFILE_BASE + 14u;
static const uint TRACE_STAT_ABSENCE_STATIC_RESTARTS = TRACE_STAT_ABSENCE_PROFILE_BASE + 15u;
static const uint TRACE_STAT_ABSENCE_ACTOR_RESTARTS = TRACE_STAT_ABSENCE_PROFILE_BASE + 16u;
static const uint TRACE_STAT_ABSENCE_PAIR_VISITS = TRACE_STAT_ABSENCE_PROFILE_BASE + 17u;
static const uint TRACE_STAT_ABSENCE_PAIR_BOUNDS_HITS = TRACE_STAT_ABSENCE_PROFILE_BASE + 18u;
static const uint TRACE_STAT_ABSENCE_POSITIVE_EVALUATIONS = TRACE_STAT_ABSENCE_PROFILE_BASE + 19u;
static const uint TRACE_STAT_ABSENCE_ORACLE_COMPARISONS = TRACE_STAT_ABSENCE_PROFILE_BASE + 20u;
static const uint TRACE_STAT_ABSENCE_ORACLE_INSIDE_MISMATCH = TRACE_STAT_ABSENCE_PROFILE_BASE + 21u;
static const uint TRACE_STAT_ABSENCE_ORACLE_VALIDITY_MISMATCH = TRACE_STAT_ABSENCE_PROFILE_BASE + 22u;
static const uint TRACE_STAT_ABSENCE_ORACLE_PROBE_MISMATCH = TRACE_STAT_ABSENCE_PROFILE_BASE + 23u;
#endif
#if NRI_SHADER_DIAGNOSTICS
static const uint TRACE_STAT_DATA2_STATIC_TANGENT_CALLS = TRACE_STAT_ABSENCE_PROFILE_BASE + 24u;
static const uint TRACE_STAT_DATA2_PRIMARY_LOD_CALLS = TRACE_STAT_ABSENCE_PROFILE_BASE + 25u;
static const uint TRACE_STAT_DATA2_LOD_EXPENSIVE = TRACE_STAT_ABSENCE_PROFILE_BASE + 26u;
static const uint TRACE_STAT_DATA2_LOD_STATIC_IDENTITY = TRACE_STAT_ABSENCE_PROFILE_BASE + 27u;
static const uint TRACE_STAT_DATA2_LOD_SELECTED_POSITIVE = TRACE_STAT_ABSENCE_PROFILE_BASE + 28u;
static const uint TRACE_STAT_DATA2_LOD_STATIC_IDENTITY_SELECTED_POSITIVE = TRACE_STAT_ABSENCE_PROFILE_BASE + 29u;
static const uint TRACE_STAT_DATA2_LOD_GEOMETRY_FALLBACK = TRACE_STAT_ABSENCE_PROFILE_BASE + 30u;
static const uint TRACE_STAT_DATA2_LOD_FOOTPRINT_FALLBACK = TRACE_STAT_ABSENCE_PROFILE_BASE + 31u;
#endif
#if NRI_STATIC_TANGENT_ORACLE_ONLY
static const uint TRACE_STAT_STATIC_TANGENT_BASE = TRACE_STAT_PROFILE_BASE + 479u;
static const uint TRACE_STAT_STATIC_TANGENT_COMPARISONS = TRACE_STAT_STATIC_TANGENT_BASE + 0u;
static const uint TRACE_STAT_STATIC_TANGENT_RAW_MISMATCH = TRACE_STAT_STATIC_TANGENT_BASE + 1u;
static const uint TRACE_STAT_STATIC_TANGENT_SUCCESS_MISMATCH = TRACE_STAT_STATIC_TANGENT_BASE + 2u;
static const uint TRACE_STAT_STATIC_TANGENT_FRAME_MISMATCH = TRACE_STAT_STATIC_TANGENT_BASE + 3u;
static const uint TRACE_STAT_STATIC_TANGENT_MAPPED_MISMATCH = TRACE_STAT_STATIC_TANGENT_BASE + 4u;
static const uint TRACE_STAT_STATIC_TANGENT_VALID = TRACE_STAT_STATIC_TANGENT_BASE + 5u;
static const uint TRACE_STAT_STATIC_TANGENT_DEGENERATE = TRACE_STAT_STATIC_TANGENT_BASE + 6u;
static const uint TRACE_STAT_STATIC_TANGENT_UNSUPPORTED = TRACE_STAT_STATIC_TANGENT_BASE + 7u;
#endif

bool TraceShaderStatsEnabled()
{
#if NRI_SHADER_DIAGNOSTICS && !NRI_SHADER_PERF_AUDIT_ONLY
	return (gTraceConstants.Flags & NRI_FLAG_TRACE_SHADER_STATS) != 0u;
#else
	return false;
#endif
}

// The center-pixel motion audit is a bounded, explicitly requested validation
// path. Keep it available in production shaders without enabling the much
// broader diagnostic counter instrumentation compiled behind
// NRI_SHADER_DIAGNOSTICS.
bool MotionAuditStatsEnabled()
{
	return (gTraceConstants.Flags & NRI_FLAG_TRACE_SHADER_STATS) != 0u;
}

void RecordSurfaceProbePrimaryPixel(
	uint2 pixelPosition,
	HitData hit,
	MaterialData material,
	uint fluidActive)
{
	// The stats UAV is always resident. Publishing these eleven words for the
	// single center pixel is cheap and lets the CPU decide whether to reset,
	// copy, and consume them without widening the full root-constant block or
	// enabling broad diagnostic counters in production shaders.
	if (any(pixelPosition != uint2(gTraceConstants.RenderWidth / 2u, gTraceConstants.RenderHeight / 2u)) ||
		!hit.hit)
	{
		return;
	}

	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_SOURCE] = hit.dataSource;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_INSTANCE] = hit.instanceId;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_PRIMITIVE] = hit.primitiveIndex;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_MATERIAL] = hit.materialIndex;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_TEXTURE] = material.textureIndex;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_PALETTE] = material.paletteIndex;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_FLAGS] = material.flags;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_LIGHTING_FLAGS] = material.lightingFlags;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_FLUID_BINDING] = material.fluidBindingIndex;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_FLUID_ACTIVE] = fluidActive;
	gTraceShaderStats[TRACE_STAT_SURFACE_PROBE_VALID] = 1u;
}

void TraceShaderStatAdd(uint index, uint value)
{
#if NRI_SHADER_DIAGNOSTICS
	// Trace-only bit 1 is separate from the broad stats/probe flag. Limit the
	// audit to existing call/reject/candidate and instance counters; in particular
	// it does not turn on the spatial footprint oracle's second evaluation.
	const bool auditCounter = (gTraceConstants.Flags & 0x2u) != 0u &&
		(index < 79u || (index >= TRACE_STAT_FILTER_QUERY_BASE && index < TRACE_STAT_FILTER_QUERY_BASE + 6u) ||
		(index >= TRACE_STAT_INSTANCE_COMMITTED_BASE && index < TRACE_STAT_PROFILE_BASE));
	if (auditCounter)
	{
		uint previous;
		InterlockedAdd(gTraceShaderStats[index], value, previous);
		if (previous > 0xffffffffu - value) InterlockedOr(gTraceShaderStats[127u], 1u);
	}
	else if (TraceShaderStatsEnabled())
	{
		InterlockedAdd(gTraceShaderStats[index], value);
	}
#endif
}

void TraceShaderStatMax(uint index, uint value)
{
#if NRI_SHADER_DIAGNOSTICS
	if (TraceShaderStatsEnabled() || ((gTraceConstants.Flags & 0x2u) != 0u && index < 79u))
	{
		InterlockedMax(gTraceShaderStats[index], value);
	}
#endif
}

void TraceShaderStatCall(uint kind)
{
	TraceShaderStatAdd(TRACE_STAT_CALLS, 1u);
	TraceShaderStatAdd(TRACE_STAT_PRIMARY_CALLS + min(kind, TRACE_STATS_KIND_FAST_EMISSIVE), 1u);
}

// Audit-only interpretation of the otherwise inactive probe range. Broad
// probes and this mode are mutually exclusive at dispatch. Keeping the range
// in the existing UAV avoids changing production resource layouts/allocation.
void TracePerfAuditRayAdd(uint kind, uint metric)
{
#if NRI_SHADER_DIAGNOSTICS
	if ((gTraceConstants.Flags & 0x2u) != 0u)
	{
		uint previous;
		InterlockedAdd(gTraceShaderStats[79u + min(kind, TRACE_STATS_KIND_FAST_EMISSIVE) * 8u + metric], 1u, previous);
		if (previous == 0xffffffffu) InterlockedOr(gTraceShaderStats[127u], 1u);
	}
#endif
}

void TraceShaderStatSource(uint staticIndex, uint dynamicIndex, uint voxelIndex, uint dataSource)
{
	if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
	{
		TraceShaderStatAdd(dynamicIndex, 1u);
	}
	else if (dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
		TraceShaderStatAdd(voxelIndex, 1u);
	}
	else
	{
		TraceShaderStatAdd(staticIndex, 1u);
	}
}

void TraceShaderStatInstance(uint baseIndex, uint overflowIndex, uint instanceId)
{
	if (instanceId < TRACE_STAT_INSTANCE_BUCKET_COUNT)
	{
		TraceShaderStatAdd(baseIndex + instanceId, 1u);
	}
	else
	{
		TraceShaderStatAdd(overflowIndex, 1u);
	}
}

void TraceShaderStatInstanceKind(uint kind, uint instanceId)
{
	if (instanceId < TRACE_STAT_INSTANCE_BUCKET_COUNT)
	{
		const uint clampedKind = min(kind, TRACE_STATS_KIND_FAST_EMISSIVE);
		TraceShaderStatAdd(TRACE_STAT_INSTANCE_KIND_COMMITTED_BASE + clampedKind * TRACE_STAT_INSTANCE_BUCKET_COUNT + instanceId, 1u);
	}
}

#if NRI_SHADER_DIAGNOSTICS
void TraceShaderProfileRecordRestartDistribution(uint kind, uint restartCount)
{
	const uint clampedKind = min(kind, TRACE_STATS_KIND_FAST_EMISSIVE);
	const uint clampedRestartCount = min(restartCount, TRACE_FILTER_SKIP_LIMIT);
	TraceShaderStatAdd(
		TRACE_STAT_PROFILE_RESTART_HISTOGRAM_BASE +
		clampedKind * TRACE_STAT_PROFILE_RESTART_HISTOGRAM_STRIDE +
		clampedRestartCount,
		1u);
}

void TraceShaderProfileRecordMirrorContinuation(uint kind)
{
	TraceShaderStatAdd(
		TRACE_STAT_PROFILE_MIRROR_CONTINUATION_BASE + min(kind, TRACE_STATS_KIND_FAST_EMISSIVE),
		1u);
}

void TraceShaderProfileRecordPortalContinuation(uint kind)
{
	TraceShaderStatAdd(
		TRACE_STAT_PROFILE_PORTAL_CONTINUATION_BASE + min(kind, TRACE_STATS_KIND_FAST_EMISSIVE),
		1u);
}

void TraceShaderProfileRecordContinuationLimit(uint kind)
{
	TraceShaderStatAdd(
		TRACE_STAT_PROFILE_CONTINUATION_LIMIT_BASE + min(kind, TRACE_STATS_KIND_FAST_EMISSIVE),
		1u);
}
#endif

HitData MakeEmptyHitData()
{
	HitData hitData = (HitData)0;
	hitData.primitiveIndex = 0xffffffffu;
	hitData.materialIndex = 0xffffffffu;
	hitData.portalIndex = 0xffffffffu;
	hitData.instanceId = 0xffffffffu;
	return hitData;
}

SceneInstanceData GetSceneInstanceData(uint instanceId)
{
	return gSceneInstances[min(instanceId, max(gTraceConstants.SceneInstanceCount, 1u) - 1u)];
}

float3 TransformSceneInstancePoint(SceneInstanceData instanceData, float3 localPosition, bool previous)
{
	if (HasIdentitySceneInstanceTransform(instanceData, previous))
	{
		return localPosition;
	}
	const float4 row0 = previous ? instanceData.previousTransformRow0 : instanceData.currentTransformRow0;
	const float4 row1 = previous ? instanceData.previousTransformRow1 : instanceData.currentTransformRow1;
	const float4 row2 = previous ? instanceData.previousTransformRow2 : instanceData.currentTransformRow2;
	const float4 p = float4(localPosition, 1.0);
	return float3(dot(row0, p), dot(row1, p), dot(row2, p));
}

float3 TransformSceneInstanceVector(SceneInstanceData instanceData, float3 localVector, bool previous)
{
	if (HasIdentitySceneInstanceTransform(instanceData, previous))
	{
		return localVector;
	}
	const float4 row0 = previous ? instanceData.previousTransformRow0 : instanceData.currentTransformRow0;
	const float4 row1 = previous ? instanceData.previousTransformRow1 : instanceData.currentTransformRow1;
	const float4 row2 = previous ? instanceData.previousTransformRow2 : instanceData.currentTransformRow2;
	return float3(dot(row0.xyz, localVector), dot(row1.xyz, localVector), dot(row2.xyz, localVector));
}

float3 TransformSceneInstanceNormal(SceneInstanceData instanceData, float3 localNormal, bool previous)
{
	if (HasIdentitySceneInstanceTransform(instanceData, previous))
	{
		return normalize(localNormal);
	}
	const float3 transformed = TransformSceneInstanceVector(instanceData, localNormal, previous);
	return dot(transformed, transformed) > 1e-8 ? normalize(transformed) : normalize(localNormal);
}

uint GetPersistentVoxelPrimitiveCount()
{
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_SCENE)
	uint count = 0u;
	uint stride = 0u;
	gPersistentVoxelPrimitives.GetDimensions(count, stride);
	return count;
#else
	return gTraceConstants.DynamicPrimitiveCount;
#endif
}

uint GetPersistentVoxelVertexCount()
{
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_SCENE)
	uint count = 0u;
	uint stride = 0u;
	gPersistentVoxelVertices.GetDimensions(count, stride);
	return count;
#else
	return gTraceConstants.DynamicVertexCount;
#endif
}

uint GetPersistentVoxelMaterialCount()
{
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_SCENE)
	uint count = 0u;
	uint stride = 0u;
	gPersistentVoxelMaterials.GetDimensions(count, stride);
	return count;
#else
	return gTraceConstants.DynamicMaterialCount;
#endif
}

uint GetPrimitiveCount(uint dataSource)
{
	if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
	{
		return gTraceConstants.DynamicPrimitiveCount;
	}
	if (dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
		return GetPersistentVoxelPrimitiveCount();
	}
	return gTraceConstants.StaticPrimitiveCount;
}

uint GetMaterialCount(uint dataSource)
{
	if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
	{
		return gTraceConstants.DynamicMaterialCount;
	}
	if (dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
		return GetPersistentVoxelMaterialCount();
	}
	return gTraceConstants.StaticMaterialCount;
}

PrimitiveData GetPrimitiveData(uint dataSource, uint primitiveIndex)
{
	if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
	{
		return gDynamicPrimitives[min(primitiveIndex, max(gTraceConstants.DynamicPrimitiveCount, 1u) - 1u)];
	}
	if (dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_SCENE)
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_PAGE)
		if ((primitiveIndex & VOXEL_PAGE_BIT) != 0u)
			return ReadVoxelPagePrimitive(gVoxelPagePrimitives, primitiveIndex);
#endif
		const uint safePrim = min(primitiveIndex, max(GetPersistentVoxelPrimitiveCount(), 1u) - 1u);
		return UnpackVoxelCompactPrimitive(gPersistentVoxelPrimitives[safePrim], safePrim, false);
#else
		return gDynamicPrimitives[min(primitiveIndex, max(gTraceConstants.DynamicPrimitiveCount, 1u) - 1u)];
#endif
	}

	return gStaticPrimitives[min(primitiveIndex, max(gTraceConstants.StaticPrimitiveCount, 1u) - 1u)];
}

#if defined(NRI_TRACE_PAGED_TRIANGLES)
// All three vertices share the primitive bank. Keep their indices physical and
// check each page row against one descriptor length before reading it.
void GetTriangleVertices(uint dataSource, uint primitiveAddress, uint3 indices,
	out SceneVertex v0, out SceneVertex v1, out SceneVertex v2)
{
	if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
	{
		v0 = gDynamicVertices[indices.x];
		v1 = gDynamicVertices[indices.y];
		v2 = gDynamicVertices[indices.z];
		return;
	}
	if (dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
		if ((primitiveAddress & VOXEL_PAGE_BIT) != 0u)
		{
			uint count, stride;
			gVoxelPageVertices.GetDimensions(count, stride);
			v0 = (SceneVertex)0;
			v1 = (SceneVertex)0;
			v2 = (SceneVertex)0;
			if (indices.x < count) v0 = MakeVoxelSceneVertex(gVoxelPageVertices[indices.x]);
			if (indices.y < count) v1 = MakeVoxelSceneVertex(gVoxelPageVertices[indices.y]);
			if (indices.z < count) v2 = MakeVoxelSceneVertex(gVoxelPageVertices[indices.z]);
			return;
		}
		const uint3 rows = min(indices, max(GetPersistentVoxelVertexCount(), 1u) - 1u);
		v0 = MakeVoxelSceneVertex(gPersistentVoxelVertices[rows.x]);
		v1 = MakeVoxelSceneVertex(gPersistentVoxelVertices[rows.y]);
		v2 = MakeVoxelSceneVertex(gPersistentVoxelVertices[rows.z]);
		return;
	}
	v0 = gStaticVertices[indices.x];
	v1 = gStaticVertices[indices.y];
	v2 = gStaticVertices[indices.z];
}
#else
SceneVertex GetVertexData(uint dataSource, uint vertexIndex)
{
	if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
	{
		return gDynamicVertices[vertexIndex];
	}
	if (dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_SCENE)
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_PAGE)
		if ((vertexIndex & VOXEL_PAGE_BIT) != 0u)
			return ReadVoxelPageVertex(gVoxelPageVertices, vertexIndex);
#endif
		return MakeVoxelSceneVertex(gPersistentVoxelVertices[min(vertexIndex, max(GetPersistentVoxelVertexCount(), 1u) - 1u)]);
#else
		return gDynamicVertices[vertexIndex];
#endif
	}

	return gStaticVertices[vertexIndex];
}
#endif

MaterialData GetMaterialData(uint materialIndex, uint dataSource)
{
	if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
	{
		return gDynamicMaterials[min(materialIndex, max(gTraceConstants.DynamicMaterialCount, 1u) - 1u)];
	}
	if (dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
#if defined(NRI_ENABLE_PERSISTENT_VOXEL_SCENE)
		return gPersistentVoxelMaterials[min(materialIndex, max(GetPersistentVoxelMaterialCount(), 1u) - 1u)];
#else
		return gDynamicMaterials[min(materialIndex, max(gTraceConstants.DynamicMaterialCount, 1u) - 1u)];
#endif
	}

	return gStaticMaterials[min(materialIndex, max(gTraceConstants.StaticMaterialCount, 1u) - 1u)];
}

bool MaterialReceivesShadow(MaterialData material)
{
	return (material.lightingFlags & MATERIAL_LIGHTING_FLAG_NO_SHADOW_RECEIVE) == 0u;
}

bool MaterialCastsShadow(MaterialData material)
{
	return (material.lightingFlags & MATERIAL_LIGHTING_FLAG_NO_SHADOW_CAST) == 0u;
}

PortalData GetPortalData(uint portalIndex)
{
	PortalData portal = (PortalData)0;
	portal.targetLocalSpaceIndex = 0xffffffffu;
	if (gTraceConstants.PortalCount == 0u || portalIndex == 0xffffffffu)
	{
		return portal;
	}

	return gScenePortals[min(portalIndex, gTraceConstants.PortalCount - 1u)];
}

bool UseFastEmissiveShadow()
{
	return (gTraceConstants.Flags & NRI_FLAG_FAST_EMISSIVE_SHADOW) != 0;
}

float4 SampleMaterialColorLevel(MaterialData material, uint textureIndex, float2 uv, float lod, bool indexed, bool applyPaletteLookup, bool applyLightLevel);
float4 SampleMaterialColor(MaterialData material, uint textureIndex, float2 uv, bool indexed, bool applyPaletteLookup, bool applyLightLevel);

bool TryResolveHitTangentFrame(uint dataSource, uint primitiveIndex, float3 geometricNormal, out float3 tangent, out float3 bitangent)
{
#if NRI_SHADER_DIAGNOSTICS
	TraceShaderStatAdd(TRACE_STAT_DATA2_STATIC_TANGENT_CALLS, dataSource == SCENE_DATA_SOURCE_STATIC ? 1u : 0u);
#endif
	const PrimitiveData primitive = GetPrimitiveData(dataSource, primitiveIndex);
#if defined(NRI_TRACE_PAGED_TRIANGLES)
	SceneVertex v0, v1, v2;
	GetTriangleVertices(dataSource, primitiveIndex, primitive.indices, v0, v1, v2);
#else
	const SceneVertex v0 = GetVertexData(dataSource, primitive.indices.x);
	const SceneVertex v1 = GetVertexData(dataSource, primitive.indices.y);
	const SceneVertex v2 = GetVertexData(dataSource, primitive.indices.z);
#endif
	const float3 p0 = v0.position;
	const float3 p1 = v1.position;
	const float3 p2 = v2.position;
	const float2 uv0 = primitive.uv0;
	const float2 uv1 = primitive.uv1;
	const float2 uv2 = primitive.uv2;
	const float3 edge1 = p1 - p0;
	const float3 edge2 = p2 - p0;
	const float2 duv1 = uv1 - uv0;
	const float2 duv2 = uv2 - uv0;
	const float determinant = duv1.x * duv2.y - duv1.y * duv2.x;
	if (abs(determinant) <= 1e-6)
	{
		tangent = 0.0;
		bitangent = 0.0;
		return false;
	}

	float3 tangentRaw = (edge1 * duv2.y - edge2 * duv1.y) / determinant;
	float3 bitangentRaw = (edge2 * duv1.x - edge1 * duv2.x) / determinant;
	tangentRaw -= geometricNormal * dot(geometricNormal, tangentRaw);
	const float tangentLengthSq = dot(tangentRaw, tangentRaw);
	const float bitangentLengthSq = dot(bitangentRaw, bitangentRaw);
	if (tangentLengthSq <= 1e-8 || bitangentLengthSq <= 1e-8)
	{
		tangent = 0.0;
		bitangent = 0.0;
		return false;
	}

	tangent = tangentRaw * rsqrt(tangentLengthSq);
	bitangent = normalize(cross(geometricNormal, tangent));
	const float handedness = dot(cross(geometricNormal, tangent), bitangentRaw) < 0.0 ? -1.0 : 1.0;
	// Match the raster normal-map orientation: the PT geometric frame was
	// effectively interpreting tangent-space Y upside-down on wall relief.
	bitangent *= -handedness;
	return true;
}

uint GetStaticTangentMode()
{
	return (gTraceConstants.ReservedTrace1 >> 6u) & 3u;
}

#if NRI_STATIC_TANGENT_ORACLE_ONLY
void InitializeStaticTangentProbe(uint2 pixelPos)
{
	gStaticTangentProbeRemaining = 0u;
	gStaticTangentCompared = false;
	const uint2 center = uint2(gTraceConstants.RenderWidth, gTraceConstants.RenderHeight) / 2u;
	if (GetStaticTangentMode() == 1u && StaticTangentOracleStatsEnabled() &&
		all(pixelPos >= center) && all(pixelPos - center < 2u))
		gStaticTangentProbeRemaining = 8u;
}
#endif

bool TryResolveStaticTangentFrame(uint dataSource, uint primitiveIndex, float3 geometricNormal,
	out float3 tangent, out float3 bitangent)
{
#if NRI_STATIC_TANGENT_ORACLE_ONLY
	gStaticTangentCompared = false;
#endif
	const uint mode = GetStaticTangentMode();
	// Mode0/unsupported never reads t28. The valid typed fallback is not data.
	if ((mode != 1u && mode != 2u) || dataSource != SCENE_DATA_SOURCE_STATIC ||
		primitiveIndex >= gTraceConstants.StaticPrimitiveCount)
		return TryResolveHitTangentFrame(dataSource, primitiveIndex, geometricNormal, tangent, bitangent);
	if (mode == 1u)
	{
#if NRI_STATIC_TANGENT_ORACLE_ONLY
		if (!StaticTangentOracleStatsEnabled() || gStaticTangentProbeRemaining == 0u)
			return TryResolveHitTangentFrame(dataSource, primitiveIndex, geometricNormal, tangent, bitangent);
		--gStaticTangentProbeRemaining;
#else
		return TryResolveHitTangentFrame(dataSource, primitiveIndex, geometricNormal, tangent, bitangent);
#endif
	}
	const StaticTangentData record = gStaticTangents[primitiveIndex];
	float3 candidateT = 0.0, candidateB = 0.0;
	bool candidateSuccess = false;
	if (record.valid > 1u)
	{
#if NRI_STATIC_TANGENT_ORACLE_ONLY
		if (mode == 1u) TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_UNSUPPORTED, 1u);
#endif
		return TryResolveHitTangentFrame(dataSource, primitiveIndex, geometricNormal, tangent, bitangent);
	}
	if (record.valid == 1u)
		candidateSuccess = FinishTriangleTangentFrame(record.tangentRaw, record.bitangentRaw,
			geometricNormal, candidateT, candidateB);
#if NRI_STATIC_TANGENT_ORACLE_ONLY
	if (mode == 1u)
	{
		const bool legacySuccess = TryResolveHitTangentFrame(dataSource, primitiveIndex, geometricNormal, tangent, bitangent);
		const PrimitiveData primitive = GetPrimitiveData(dataSource, primitiveIndex);
		float3 referenceT, referenceB;
#if defined(NRI_TRACE_PAGED_TRIANGLES)
		SceneVertex v0, v1, v2;
		GetTriangleVertices(dataSource, primitiveIndex, primitive.indices, v0, v1, v2);
		const bool referenceValid = ResolveRawTriangleTangents(
			v0.position,
			v1.position,
			v2.position,
#else
		const bool referenceValid = ResolveRawTriangleTangents(
			GetVertexData(dataSource, primitive.indices.x).position,
			GetVertexData(dataSource, primitive.indices.y).position,
			GetVertexData(dataSource, primitive.indices.z).position,
#endif
			primitive.uv0, primitive.uv1, primitive.uv2, referenceT, referenceB);
		TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_COMPARISONS, 1u);
		TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_RAW_MISMATCH,
			record.valid != (referenceValid ? 1u : 0u) ||
			any(asuint(referenceT) != asuint(record.tangentRaw)) || any(asuint(referenceB) != asuint(record.bitangentRaw)) ? 1u : 0u);
		TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_SUCCESS_MISMATCH, legacySuccess != candidateSuccess ? 1u : 0u);
		TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_FRAME_MISMATCH,
			any(asuint(tangent) != asuint(candidateT)) || any(asuint(bitangent) != asuint(candidateB)) ? 1u : 0u);
		TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_VALID, referenceValid ? 1u : 0u);
		TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_DEGENERATE, referenceValid ? 0u : 1u);
		gStaticTangentCompared = true;
		gStaticTangentCandidateSuccess = candidateSuccess;
		gStaticTangentCandidateT = candidateT;
		gStaticTangentCandidateB = candidateB;
		return legacySuccess;
	}
#endif
	tangent = candidateT;
	bitangent = candidateB;
	return candidateSuccess;
}

float3 SampleMaterialNormalMap(MaterialData material, float2 uv, float3 geometricNormal, float3 tangent, float3 bitangent)
{
	if (material.normalTextureIndex == 0xffffffffu)
	{
		return normalize(geometricNormal);
	}

	float3 map = SampleMaterialColor(material, material.normalTextureIndex, uv, false, false, false).xyz;
	map = map * (255.0 / 127.0) - (128.0 / 127.0);
	map.y = -map.y;

	const float3 mappedNormal = normalize(tangent * map.x + bitangent * map.y + geometricNormal * map.z);
	if (dot(mappedNormal, mappedNormal) <= 1e-8 || dot(mappedNormal, geometricNormal) <= 0.0)
	{
		return normalize(geometricNormal);
	}

	return mappedNormal;
}

float3 UnpackVoxelNormal(uint packedNormal)
{
	const float2 oct = float2(packedNormal & 255u, (packedNormal >> 8u) & 255u) * (2.0f / 255.0f) - 1.0f;
	float3 normal = float3(oct, 1.0f - abs(oct.x) - abs(oct.y));
	if (normal.z < 0.0f)
	{
		normal.xy = (1.0f - abs(normal.yx)) * float2(normal.x < 0.0f ? -1.0f : 1.0f, normal.y < 0.0f ? -1.0f : 1.0f);
	}
	return normalize(normal);
}

bool TryResolveSmoothVertexNormal(PrimitiveData primitive, float3 weights, float3 geometricNormal, out float3 smoothNormal)
{
	if ((primitive.smoothNormals.y & 0xc0000000u) != 0x80000000u)
	{
		smoothNormal = geometricNormal;
		return false;
	}

	const float3 interpolated =
		UnpackVoxelNormal(primitive.smoothNormals.x & 0xffffu) * weights.x +
		UnpackVoxelNormal(primitive.smoothNormals.x >> 16u) * weights.y +
		UnpackVoxelNormal(primitive.smoothNormals.y & 0xffffu) * weights.z;
	const float lengthSq = dot(interpolated, interpolated);
	if (lengthSq <= 1.0e-8f)
	{
		smoothNormal = geometricNormal;
		return false;
	}

	smoothNormal = interpolated * rsqrt(lengthSq);
	return dot(smoothNormal, geometricNormal) > 1.0e-4f;
}

float3 ResolveHitNormal(uint materialIndex, uint dataSource, uint primitiveIndex, PrimitiveData primitive, float2 uv, float3 weights)
{
	const MaterialData material = GetMaterialData(materialIndex, dataSource);
	float3 resolvedNormal = normalize(primitive.normal);
	float3 smoothNormal = resolvedNormal;
	const float blend = (float)((gTraceConstants.Flags >> NRI_VOXEL_NORMAL_BLEND_SHIFT) & 0xffu) * (1.0f / 255.0f);
	if (blend > 0.0f && TryResolveSmoothVertexNormal(primitive, weights, resolvedNormal, smoothNormal))
	{
		resolvedNormal = normalize(lerp(resolvedNormal, smoothNormal, blend));
	}
	if (material.normalTextureIndex == 0xffffffffu)
	{
		return resolvedNormal;
	}

	float3 tangent = 0.0;
	float3 bitangent = 0.0;
	const bool tangentSuccess = TryResolveStaticTangentFrame(dataSource, primitiveIndex, resolvedNormal, tangent, bitangent);
	if (!tangentSuccess)
	{
#if NRI_STATIC_TANGENT_ORACLE_ONLY
		if (gStaticTangentCompared)
		{
			float3 candidate = resolvedNormal;
			if (gStaticTangentCandidateSuccess)
				candidate = SampleMaterialNormalMap(material, uv, resolvedNormal, gStaticTangentCandidateT, gStaticTangentCandidateB);
			TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_MAPPED_MISMATCH, any(asuint(resolvedNormal) != asuint(candidate)) ? 1u : 0u);
		}
#endif
		return resolvedNormal;
	}
	const float3 result = SampleMaterialNormalMap(material, uv, resolvedNormal, tangent, bitangent);
#if NRI_STATIC_TANGENT_ORACLE_ONLY
	if (gStaticTangentCompared)
	{
		float3 candidate = resolvedNormal;
		if (gStaticTangentCandidateSuccess)
			candidate = SampleMaterialNormalMap(material, uv, resolvedNormal, gStaticTangentCandidateT, gStaticTangentCandidateB);
		TraceStaticTangentStatAdd(TRACE_STAT_STATIC_TANGENT_MAPPED_MISMATCH, any(asuint(result) != asuint(candidate)) ? 1u : 0u);
	}
#endif
	return result;
}

float3 ResolveHitBarycentricWeights(HitData hit)
{
	return float3(1.0 - hit.barycentrics.x - hit.barycentrics.y, hit.barycentrics.x, hit.barycentrics.y);
}

float3 ResolveHitVertexPosition(HitData hit, bool previous)
{
	const PrimitiveData primitive = GetPrimitiveData(hit.dataSource, hit.primitiveIndex);
#if defined(NRI_TRACE_PAGED_TRIANGLES)
	SceneVertex v0, v1, v2;
	GetTriangleVertices(hit.dataSource, hit.primitiveIndex, primitive.indices, v0, v1, v2);
#else
	const SceneVertex v0 = GetVertexData(hit.dataSource, primitive.indices.x);
	const SceneVertex v1 = GetVertexData(hit.dataSource, primitive.indices.y);
	const SceneVertex v2 = GetVertexData(hit.dataSource, primitive.indices.z);
#endif
	const float3 weights = ResolveHitBarycentricWeights(hit);
	const float3 p0 = previous ? v0.prevPosition : v0.position;
	const float3 p1 = previous ? v1.prevPosition : v1.position;
	const float3 p2 = previous ? v2.prevPosition : v2.position;
	const float3 localPosition = p0 * weights.x + p1 * weights.y + p2 * weights.z;
	if (hit.instanceId == 0xffffffffu)
	{
		return localPosition;
	}
	return TransformSceneInstancePoint(GetSceneInstanceData(hit.instanceId), localPosition, previous);
}

float3 ResolveHitGeometricNormal(HitData hit, bool previous)
{
	const PrimitiveData primitive = GetPrimitiveData(hit.dataSource, hit.primitiveIndex);
#if defined(NRI_TRACE_PAGED_TRIANGLES)
	SceneVertex v0, v1, v2;
	GetTriangleVertices(hit.dataSource, hit.primitiveIndex, primitive.indices, v0, v1, v2);
#else
	const SceneVertex v0 = GetVertexData(hit.dataSource, primitive.indices.x);
	const SceneVertex v1 = GetVertexData(hit.dataSource, primitive.indices.y);
	const SceneVertex v2 = GetVertexData(hit.dataSource, primitive.indices.z);
#endif
	float3 p0 = previous ? v0.prevPosition : v0.position;
	float3 p1 = previous ? v1.prevPosition : v1.position;
	float3 p2 = previous ? v2.prevPosition : v2.position;
	if (hit.instanceId != 0xffffffffu)
	{
		const SceneInstanceData instanceData = GetSceneInstanceData(hit.instanceId);
		p0 = TransformSceneInstancePoint(instanceData, p0, previous);
		p1 = TransformSceneInstancePoint(instanceData, p1, previous);
		p2 = TransformSceneInstancePoint(instanceData, p2, previous);
	}
	const float3 unnormalized = cross(p1 - p0, p2 - p0);
	const float lengthSquared = dot(unnormalized, unnormalized);
	return lengthSquared > 1e-12 ? unnormalized * rsqrt(lengthSquared) : float3(0.0, 0.0, 1.0);
}

float3 GeneratePrimaryRay(uint2 pixelPos)
{
	float2 resolution = float2(gTraceConstants.RenderWidth, gTraceConstants.RenderHeight);
	float2 jitter = GetCurrentTemporalJitter();
	float2 uv = ((float2)pixelPos + 0.5 + jitter) / resolution;
	float2 ndc = uv * 2.0 - 1.0;
	ndc.y = -ndc.y;

	float3 ray =
		gTraceConstants.CameraForward +
		ndc.x * gTraceConstants.TanHalfFovX * gTraceConstants.CameraRight +
		ndc.y * gTraceConstants.TanHalfFovY * gTraceConstants.CameraUp;

	return normalize(ray);
}

float2 ProjectWorldToUvRaw(float3 worldPos, float3 cameraPos, float3 cameraForward, float3 cameraRight, float3 cameraUp, float tanHalfFovX, float tanHalfFovY)
{
	float3 relative = worldPos - cameraPos;
	float viewZ = dot(relative, cameraForward);
	if (viewZ <= 0.001)
	{
		return float2(-1.0, -1.0);
	}

	float ndcX = dot(relative, cameraRight) / max(viewZ * tanHalfFovX, 1e-5);
	float ndcY = dot(relative, cameraUp) / max(viewZ * tanHalfFovY, 1e-5);
	return float2(ndcX * 0.5 + 0.5, 0.5 - ndcY * 0.5);
}

float2 ResolveProjectedUvRaw(float4 clip)
{
	const float2 ndc = clip.xy / clip.w;
	return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

float4 MultiplyVsMatrixPoint(float4 v, float4 matrixColumns[4])
{
	return float4(
		dot(v, float4(matrixColumns[0].x, matrixColumns[1].x, matrixColumns[2].x, matrixColumns[3].x)),
		dot(v, float4(matrixColumns[0].y, matrixColumns[1].y, matrixColumns[2].y, matrixColumns[3].y)),
		dot(v, float4(matrixColumns[0].z, matrixColumns[1].z, matrixColumns[2].z, matrixColumns[3].z)),
		dot(v, float4(matrixColumns[0].w, matrixColumns[1].w, matrixColumns[2].w, matrixColumns[3].w)));
}

bool ProjectWorldToUvMatrixRaw(float3 worldPos, bool previousFrame, out float2 uv, out uint failureReason)
{
	failureReason = MOTION_VALIDITY_VALID;
	if (!all(isfinite(worldPos)))
	{
		uv = float2(-1.0, -1.0);
		failureReason = previousFrame ? MOTION_VALIDITY_PREVIOUS_NONFINITE : MOTION_VALIDITY_CURRENT_NONFINITE;
		return false;
	}
	const ReprojectionData reprojection = gReprojectionDataBuffer[0];
	const float4 world = float4(worldPos, 1.0);
	const float4 view = previousFrame
		? MultiplyVsMatrixPoint(world, reprojection.previousWorldToViewMatrix)
		: MultiplyVsMatrixPoint(world, reprojection.currentWorldToViewMatrix);
	const float4 clip = previousFrame
		? MultiplyVsMatrixPoint(view, reprojection.previousViewToClipMatrix)
		: MultiplyVsMatrixPoint(view, reprojection.currentViewToClipMatrix);
	if (!all(isfinite(view)) || !all(isfinite(clip)))
	{
		uv = float2(-1.0, -1.0);
		failureReason = previousFrame ? MOTION_VALIDITY_PREVIOUS_NONFINITE : MOTION_VALIDITY_CURRENT_NONFINITE;
		return false;
	}
	if (clip.w <= 1e-5)
	{
		uv = float2(-1.0, -1.0);
		failureReason = previousFrame ? MOTION_VALIDITY_PREVIOUS_BEHIND : MOTION_VALIDITY_CURRENT_BEHIND;
		return false;
	}

	uv = ResolveProjectedUvRaw(clip);
	return true;
}

bool ProjectWorldToUvMatrixRaw(float3 worldPos, bool previousFrame, out float2 uv)
{
	uint failureReason = MOTION_VALIDITY_VALID;
	return ProjectWorldToUvMatrixRaw(worldPos, previousFrame, uv, failureReason);
}

bool IsProjectedUvInViewport(float2 uv)
{
	return all(uv >= 0.0) && all(uv <= 1.0);
}

float4 SampleMaterialColorLevel(MaterialData material, uint textureIndex, float2 uv, float lod, bool indexed, bool applyPaletteLookup, bool applyLightLevel)
{
	if (textureIndex == 0xffffffffu)
	{
		return 0.0;
	}

	const float sampleLod = (material.flags & MATERIAL_FLAG_POINT_SAMPLED) != 0u ?
		0.0 : max(lod, 0.0);
	// Neighboring rays can hit different materials. Bounds clamping does not
	// make their descriptor indices uniform across the wave.
	const uint safeTextureIndex = min(textureIndex, MAX_SCENE_TEXTURES - 1u);
	float4 color = 0.0;
	if (indexed || (material.flags & MATERIAL_FLAG_POINT_SAMPLED) != 0)
	{
		// Indexed texels are palette indices, so both texel and mip selection
		// remain discrete before the palette lookup.
		const float pointLod = indexed ? round(sampleLod) : sampleLod;
		color = gSceneTextures[NonUniformResourceIndex(safeTextureIndex)].SampleLevel(gPointWrap, uv, pointLod);
	}
	else
	{
		color = gSceneTextures[NonUniformResourceIndex(safeTextureIndex)].SampleLevel(gLinearWrap, uv, sampleLod);
	}

	if (indexed && applyPaletteLookup)
	{
		float paletteValue = saturate(color.r) * 255.0;
		float2 paletteUv = float2((paletteValue + 0.5) / 256.0, ((float)material.paletteIndex + 0.5) / 256.0);
		color = gPaletteLookup.SampleLevel(gPointClamp, paletteUv, 0.0);
	}

	if (applyLightLevel)
	{
		color.rgb *= material.lightLevel;
	}
	return color;
}

float4 SampleMaterialColor(MaterialData material, uint textureIndex, float2 uv, bool indexed, bool applyPaletteLookup, bool applyLightLevel)
{
	return SampleMaterialColorLevel(material, textureIndex, uv, 0.0, indexed, applyPaletteLookup, applyLightLevel);
}

float SampleMaterialScalarChannel(MaterialData material, uint textureIndex, float2 uv, float fallback)
{
	if (textureIndex == 0xffffffffu)
	{
		return fallback;
	}

	return SampleMaterialColor(material, textureIndex, uv, false, false, false).r;
}

bool IsPlainMirrorMaterial(MaterialData material)
{
	return (material.flags & MATERIAL_FLAG_PLAIN_MIRROR) != 0u;
}

float4 SampleMaterialBaseColor(uint materialIndex, uint dataSource, float2 uv)
{
	MaterialData material = GetMaterialData(materialIndex, dataSource);
	if (IsPlainMirrorMaterial(material))
	{
		return float4(0.92, 0.92, 0.92, 1.0);
	}

	const bool indexed = (material.flags & MATERIAL_FLAG_INDEXED) != 0;
	return SampleMaterialColor(material, material.textureIndex, uv, indexed, true, true);
}

float4 SampleMaterialBaseColorLevelWithMaterial(MaterialData material, float2 uv, float lod)
{
	if (IsPlainMirrorMaterial(material))
	{
		return float4(0.92, 0.92, 0.92, 1.0);
	}

	const bool indexed = (material.flags & MATERIAL_FLAG_INDEXED) != 0;
	return SampleMaterialColorLevel(material, material.textureIndex, uv, lod, indexed, true, true);
}

float4 SampleMaterialBaseColorLevel(uint materialIndex, uint dataSource, float2 uv, float lod)
{
	return SampleMaterialBaseColorLevelWithMaterial(GetMaterialData(materialIndex, dataSource), uv, lod);
}

float4 SampleMaterialBaseColorRawWithMaterial(MaterialData material, float2 uv)
{
	if (IsPlainMirrorMaterial(material))
	{
		return float4(0.92, 0.92, 0.92, 1.0);
	}

	const bool indexed = (material.flags & MATERIAL_FLAG_INDEXED) != 0;
	return SampleMaterialColor(material, material.textureIndex, uv, indexed, false, false);
}

float4 SampleMaterialBaseColorRaw(uint materialIndex, uint dataSource, float2 uv)
{
	return SampleMaterialBaseColorRawWithMaterial(GetMaterialData(materialIndex, dataSource), uv);
}

float3 SampleMaterialEmissionSource(uint materialIndex, uint dataSource, float2 uv)
{
	const MaterialData material = GetMaterialData(materialIndex, dataSource);
	const float3 emissionTint = (material.flags & MATERIAL_FLAG_TINT_EMISSION) != 0u ? material.emissiveColor : 1.0.xxx;
	if (material.emissiveMode == 1u)
	{
		return SampleMaterialColor(material, material.textureIndex, uv, (material.flags & MATERIAL_FLAG_INDEXED) != 0, true, false).rgb * emissionTint;
	}
	if (material.emissiveMode == 2u)
	{
		return material.emissiveColor;
	}
	if (material.emissiveMode == 3u)
	{
		if (material.emissiveTextureIndex == 0xffffffffu)
		{
			return material.emissiveColor;
		}

		const bool emissiveUsesBaseTexture = material.emissiveTextureIndex == material.textureIndex;
		const bool emissiveIndexed = emissiveUsesBaseTexture && (material.flags & MATERIAL_FLAG_INDEXED) != 0;
		return SampleMaterialColor(material, material.emissiveTextureIndex, uv, emissiveIndexed, emissiveIndexed, false).rgb * emissionTint;
	}

	return 0.0;
}

float SampleMaterialMetalness(MaterialData material, float2 uv)
{
	return saturate(SampleMaterialScalarChannel(material, material.metallicTextureIndex, uv, material.metalnessHint));
}

float SampleMaterialRoughness(MaterialData material, float2 uv)
{
	return clamp(SampleMaterialScalarChannel(material, material.roughnessTextureIndex, uv, material.roughnessHint), 0.02, 1.0);
}

float4 SampleSurfaceColor(uint materialIndex, uint dataSource, float2 uv)
{
	return SampleMaterialBaseColor(materialIndex, dataSource, uv);
}

float4 SampleSurfaceColorRaw(uint materialIndex, uint dataSource, float2 uv)
{
	return SampleMaterialBaseColorRaw(materialIndex, dataSource, uv);
}

bool IsTransparentSurfaceSampleWithMaterial(MaterialData material, float2 uv)
{
	// These layers are resolved by effect composition, never as opaque hits.
	if ((material.flags & MATERIAL_FLAG_TRANSLUCENT_EFFECT) != 0u)
		return true;
	const bool indexed = (material.flags & MATERIAL_FLAG_INDEXED) != 0;
	// Ordinary opaque surfaces (indexed or non-indexed without alpha clip and with
	// full material alpha) cannot be transparent. Reject before fetching a raw texel
	// that cannot affect the result.
	if ((material.flags & MATERIAL_FLAG_ALPHA_CLIP) == 0u && (indexed || material.alpha >= 0.999))
	{
		return false;
	}

	const float4 rawSample = SampleMaterialBaseColorRawWithMaterial(material, uv);
	if (indexed)
	{
		// In the paletted path, only explicitly alpha-clipped carriers treat
		// color index 0 as transparent. Ordinary indexed floors/walls remain opaque.
		const uint paletteIndex = (uint)round(saturate(rawSample.r) * 255.0);
		return paletteIndex == 0u;
	}

	return rawSample.a < 0.5;
}

bool IsTransparentSurfaceSample(uint materialIndex, uint dataSource, float2 uv)
{
	return IsTransparentSurfaceSampleWithMaterial(GetMaterialData(materialIndex, dataSource), uv);
}

uint GetPortalTraversalDepth()
{
	return gTraceConstants.PortalDepth & 0xffu;
}

bool ResolvePortalHit(HitData hit, out PortalData portalData)
{
	portalData = GetPortalData(hit.portalIndex);
	return hit.portalIndex != 0xffffffffu && portalData.traversalClass != PORTAL_TRAVERSAL_CLASS_NONE;
}

bool ShouldGatePrimaryVisibleChunks()
{
	return (gTraceConstants.Flags & NRI_FLAG_GATE_PRIMARY_VISIBLE_CHUNKS) != 0u;
}

static const uint SPATIAL_ABSENCE_FLAG_VALID = 1u << 0u;
static const uint SPATIAL_ABSENCE_FLAG_COMPLETE = 1u << 1u;
static const uint SPATIAL_ABSENCE_FLAG_CERTIFIED = 1u << 2u;
static const uint SPATIAL_ABSENCE_FLAG_FOOTPRINT = 1u << 3u;
static const uint SPATIAL_ABSENCE_FLAG_PAIR = 1u << 4u;
static const uint SPATIAL_ABSENCE_FLAG_GRID = 1u << 5u;
static const uint SPATIAL_ABSENCE_FLAG_GRID_CELL = 1u << 6u;
static const uint SPATIAL_ABSENCE_FLAG_GRID_REFERENCE = 1u << 7u;
static const uint SPATIAL_ABSENCE_FLAG_PROBE = 1u << 8u;
static const uint SPATIAL_ABSENCE_FLAG_GRID_CELL_INTERIOR = 1u << 9u;
static const uint SPATIAL_ABSENCE_FLAG_RAY_QUERY_VALIDATED = 1u << 10u;
static const uint SPATIAL_ABSENCE_FLAG_REACHED = 1u << 11u;
static const uint SPATIAL_ABSENCE_GRID_MAX_DIMENSION = 32u;
static const uint SPATIAL_ABSENCE_RECORD_STRIDE = 80u;
static const float SPATIAL_ABSENCE_MAX_FLOAT_EXACT_INTEGER = 16777216.0;
static const uint SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS =
	SPATIAL_ABSENCE_FLAG_VALID | SPATIAL_ABSENCE_FLAG_COMPLETE;
static const uint SPATIAL_ABSENCE_REQUIRED_CHUNK_FLAGS =
	SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS | SPATIAL_ABSENCE_FLAG_CERTIFIED |
	SPATIAL_ABSENCE_FLAG_FOOTPRINT | SPATIAL_ABSENCE_FLAG_GRID;
static const uint SPATIAL_ABSENCE_REQUIRED_FOOTPRINT_FLAGS =
	SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS | SPATIAL_ABSENCE_FLAG_FOOTPRINT;
static const uint SPATIAL_ABSENCE_REQUIRED_PAIR_FLAGS =
	SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS | SPATIAL_ABSENCE_FLAG_CERTIFIED |
	SPATIAL_ABSENCE_FLAG_PAIR;
static const uint SPATIAL_ABSENCE_REQUIRED_GRID_FLAGS =
	SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS | SPATIAL_ABSENCE_FLAG_GRID;
static const uint SPATIAL_ABSENCE_REQUIRED_GRID_CELL_FLAGS =
	SPATIAL_ABSENCE_REQUIRED_GRID_FLAGS | SPATIAL_ABSENCE_FLAG_GRID_CELL;
static const uint SPATIAL_ABSENCE_REQUIRED_GRID_REFERENCE_FLAGS =
	SPATIAL_ABSENCE_REQUIRED_GRID_FLAGS | SPATIAL_ABSENCE_FLAG_GRID_REFERENCE;
static const float SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON = 1.0e-4;
static const uint SPATIAL_FOOTPRINT_PROBE_NONE = 0u;
static const uint SPATIAL_FOOTPRINT_PROBE_GRID_BOUNDS = 1u;
static const uint SPATIAL_FOOTPRINT_PROBE_EMPTY_CELL = 2u;
static const uint SPATIAL_FOOTPRINT_PROBE_TRIANGLE_MISS = 3u;
static const uint SPATIAL_FOOTPRINT_PROBE_SURFACE_MEMBERSHIP = 4u;

struct SpatialFootprintProbeDetails
{
	uint stage;
	uint cellReferenceCount;
	float bestMargin;
	uint bestTriangle;
};

SpatialFootprintProbeDetails EmptySpatialFootprintProbeDetails()
{
	SpatialFootprintProbeDetails details = (SpatialFootprintProbeDetails)0;
	details.bestMargin = -3.402823466e+38;
	details.bestTriangle = 0xffffffffu;
	return details;
}

bool PointInSpatialTriangle(
	float2 samplePoint,
	float2 first,
	float2 second,
	float2 third,
	out float minimumEdgeMargin)
{
	minimumEdgeMargin = -3.402823466e+38;
	const float area = (second.x - first.x) * (third.y - first.y) -
		(second.y - first.y) * (third.x - first.x);
	if (abs(area) <= 1e-6)
	{
		return false;
	}
	const float orientation = area >= 0.0 ? 1.0 : -1.0;
	const float2 vector0 = second - first;
	const float2 vector1 = third - second;
	const float2 vector2 = first - third;
	const float edge0 = orientation * (vector0.x * (samplePoint.y - first.y) - vector0.y * (samplePoint.x - first.x));
	const float edge1 = orientation * (vector1.x * (samplePoint.y - second.y) - vector1.y * (samplePoint.x - second.x));
	const float edge2 = orientation * (vector2.x * (samplePoint.y - third.y) - vector2.y * (samplePoint.x - third.x));
	minimumEdgeMargin = min(edge0 / length(vector0), min(edge1 / length(vector1), edge2 / length(vector2)));
	return edge0 >= -SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON &&
		edge1 >= -SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON &&
		edge2 >= -SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON;
}

bool PointInSpatialTriangleFast(
	float2 samplePoint,
	float2 first,
	float2 second,
	float2 third)
{
	const float area = (second.x - first.x) * (third.y - first.y) -
		(second.y - first.y) * (third.x - first.x);
	if (abs(area) <= 1e-6)
	{
		return false;
	}
	const float orientation = area >= 0.0 ? 1.0 : -1.0;
	const float2 vector0 = second - first;
	const float2 vector1 = third - second;
	const float2 vector2 = first - third;
	const float edge0 = orientation * (vector0.x * (samplePoint.y - first.y) - vector0.y * (samplePoint.x - first.x));
	const float edge1 = orientation * (vector1.x * (samplePoint.y - second.y) - vector1.y * (samplePoint.x - second.x));
	const float edge2 = orientation * (vector2.x * (samplePoint.y - third.y) - vector2.y * (samplePoint.x - third.x));
	return edge0 >= -SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON &&
		edge1 >= -SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON &&
		edge2 >= -SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON;
}

bool DecodeSpatialExactUint(float value, out uint decoded)
{
	decoded = 0u;
	if (!isfinite(value) || value < 0.0 || value > SPATIAL_ABSENCE_MAX_FLOAT_EXACT_INTEGER)
		return false;
	decoded = (uint)round(value);
	return value == (float)decoded;
}

bool ValidateSpatialFootprintLookup(uint ownerChunk, SpatialAbsenceRecord lookup, uint recordCount)
{
	uint gridHeaderIndex = 0u;
	if ((lookup.Flags & (SPATIAL_ABSENCE_REQUIRED_FOOTPRINT_FLAGS | SPATIAL_ABSENCE_FLAG_GRID)) !=
			(SPATIAL_ABSENCE_REQUIRED_FOOTPRINT_FLAGS | SPATIAL_ABSENCE_FLAG_GRID) ||
		lookup.Data1 == 0u || lookup.Data0 >= recordCount || lookup.Data1 > recordCount - lookup.Data0 ||
		!DecodeSpatialExactUint(lookup.Payload2.y, gridHeaderIndex) || gridHeaderIndex >= recordCount)
		return false;
	const SpatialAbsenceRecord grid = gSpatialAbsenceRecords[gridHeaderIndex];
	uint width = 0u;
	uint height = 0u;
	uint cellCount = 0u;
	uint referenceCount = 0u;
	uint referenceRecordCount = 0u;
	if ((grid.Flags & SPATIAL_ABSENCE_REQUIRED_GRID_FLAGS) != SPATIAL_ABSENCE_REQUIRED_GRID_FLAGS ||
		grid.Data0 != ownerChunk || !all(isfinite(grid.Payload0)) ||
		any(grid.Payload0.xy >= grid.Payload0.zw) ||
		!DecodeSpatialExactUint(grid.Payload1.x, width) ||
		!DecodeSpatialExactUint(grid.Payload1.y, height) ||
		!DecodeSpatialExactUint(grid.Payload1.z, cellCount) ||
		!DecodeSpatialExactUint(grid.Payload1.w, referenceCount) ||
		!DecodeSpatialExactUint(grid.Payload2.x, referenceRecordCount) ||
		width == 0u || height == 0u || width > SPATIAL_ABSENCE_GRID_MAX_DIMENSION ||
		height > SPATIAL_ABSENCE_GRID_MAX_DIMENSION || cellCount != width * height ||
		grid.Data1 != gridHeaderIndex + 1u || grid.Data1 > recordCount ||
		cellCount > recordCount - grid.Data1 || grid.Data2 != grid.Data1 + cellCount ||
		grid.Data2 > recordCount ||
		referenceRecordCount > recordCount - grid.Data2)
		return false;
	return true;
}

#if NRI_SHADER_DIAGNOSTICS
// Keep both oracle evaluations shared in SPIR-V; expanding this body into every
// cache-path caller overflows DXC's compiler stack. DXIL requires it inlined.
#if defined(__spirv__)
[noinline]
#endif
bool PointInSpatialFootprintImpl(
#else
bool PointInSpatialFootprint(
#endif
	uint ownerChunk,
	SpatialAbsenceRecord lookup,
	float2 samplePoint,
	uint recordCount,
	bool lookupPrevalidated,
	bool collectProbeDetails,
	bool structurePrevalidated,
#if NRI_SHADER_DIAGNOSTICS
	bool allowEarlyExit,
	bool recordCounters,
#endif
	out bool recordsValid,
	out SpatialFootprintProbeDetails probeDetails)
{
#if !NRI_SHADER_DIAGNOSTICS
	const bool allowEarlyExit = true;
	const bool recordCounters = true;
#endif
#if NRI_SHADER_DIAGNOSTICS
	if (recordCounters)
		TraceShaderStatAdd(TRACE_STAT_ABSENCE_FOOTPRINT_CALLS, 1u);
	if (recordCounters)
		TraceShaderStatAdd(TRACE_STAT_ABSENCE_FOOTPRINT_ELIGIBLE, structurePrevalidated && !collectProbeDetails ? 1u : 0u);
	if (recordCounters)
		TraceShaderStatAdd(TRACE_STAT_ABSENCE_FOOTPRINT_PROBE_CALLS, collectProbeDetails ? 1u : 0u);
#endif
	probeDetails = EmptySpatialFootprintProbeDetails();
	recordsValid = structurePrevalidated || lookupPrevalidated ||
		ValidateSpatialFootprintLookup(ownerChunk, lookup, recordCount);
	if (!recordsValid)
		return false;
	if (!all(isfinite(samplePoint)))
		return false;
	uint gridHeaderIndex = 0u;
	DecodeSpatialExactUint(lookup.Payload2.y, gridHeaderIndex);
	const SpatialAbsenceRecord grid = gSpatialAbsenceRecords[gridHeaderIndex];
	uint width = 0u;
	uint height = 0u;
	uint cellCount = 0u;
	uint referenceCount = 0u;
	uint referenceRecordCount = 0u;
	DecodeSpatialExactUint(grid.Payload1.x, width);
	DecodeSpatialExactUint(grid.Payload1.y, height);
	DecodeSpatialExactUint(grid.Payload1.z, cellCount);
	DecodeSpatialExactUint(grid.Payload1.w, referenceCount);
	DecodeSpatialExactUint(grid.Payload2.x, referenceRecordCount);
	const float2 boundsMin = grid.Payload0.xy;
	const float2 boundsMax = grid.Payload0.zw;
	const float gridEpsilon = SPATIAL_ABSENCE_FOOTPRINT_PREDICATE_EPSILON;
	if (any(samplePoint < boundsMin - gridEpsilon) || any(samplePoint > boundsMax + gridEpsilon))
	{
		probeDetails.stage = SPATIAL_FOOTPRINT_PROBE_GRID_BOUNDS;
		return false;
	}
	const float2 gridCoordinate = saturate((samplePoint - boundsMin) / (boundsMax - boundsMin));
	const uint cellX = min((uint)floor(gridCoordinate.x * (float)width), width - 1u);
	const uint cellY = min((uint)floor(gridCoordinate.y * (float)height), height - 1u);
	const uint cellOffset = cellY * width + cellX;
	const SpatialAbsenceRecord cell = gSpatialAbsenceRecords[grid.Data1 + cellOffset];
	uint storedCellOffset = cellOffset;
	uint cellReferenceRecordCount = (cell.Data2 + 2u) / 3u;
	bool cellValid = structurePrevalidated;
	if (!structurePrevalidated)
	{
		storedCellOffset = 0u;
		cellReferenceRecordCount = 0u;
		const bool cellReferenceCountValid = cell.Data2 <= referenceCount;
		const uint expectedCellReferenceRecordCount = cellReferenceCountValid
			? (cell.Data2 + 2u) / 3u : 0xffffffffu;
		cellValid =
			(cell.Flags & SPATIAL_ABSENCE_REQUIRED_GRID_CELL_FLAGS) == SPATIAL_ABSENCE_REQUIRED_GRID_CELL_FLAGS &&
			cell.Data0 == ownerChunk && DecodeSpatialExactUint(cell.Payload0.x, storedCellOffset) &&
			DecodeSpatialExactUint(cell.Payload0.y, cellReferenceRecordCount) && storedCellOffset == cellOffset &&
			cellReferenceCountValid && cellReferenceRecordCount == expectedCellReferenceRecordCount && cell.Data1 >= grid.Data2 &&
			cell.Data1 <= grid.Data2 + referenceRecordCount &&
			cellReferenceRecordCount <= grid.Data2 + referenceRecordCount - cell.Data1;
	}
	recordsValid = recordsValid && cellValid;
	if (!cellValid)
		return false;
	probeDetails.cellReferenceCount = cell.Data2;
	bool inside = false;
	if ((cell.Flags & SPATIAL_ABSENCE_FLAG_GRID_CELL_INTERIOR) != 0u)
	{
		uint certifiedTriangleOffset = structurePrevalidated ? (uint)cell.Payload0.z : 0u;
		const bool certificateReferenceValid = structurePrevalidated ||
			(DecodeSpatialExactUint(cell.Payload0.z, certifiedTriangleOffset) &&
				certifiedTriangleOffset < lookup.Data1 &&
				lookup.Data0 + certifiedTriangleOffset < recordCount);
		recordsValid = recordsValid && certificateReferenceValid;
		if (!certificateReferenceValid)
			return false;
		const SpatialAbsenceRecord certifiedTriangle =
			gSpatialAbsenceRecords[lookup.Data0 + certifiedTriangleOffset];
		const bool certificateValid = structurePrevalidated ||
			((certifiedTriangle.Flags & SPATIAL_ABSENCE_REQUIRED_FOOTPRINT_FLAGS) ==
				SPATIAL_ABSENCE_REQUIRED_FOOTPRINT_FLAGS &&
			certifiedTriangle.Data0 == ownerChunk && all(isfinite(certifiedTriangle.Payload0)) &&
			all(isfinite(certifiedTriangle.Payload1.xy)));
		recordsValid = recordsValid && certificateValid;
		if (!certificateValid)
			return false;
#if NRI_SHADER_DIAGNOSTICS
		if (recordCounters)
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_CERTIFICATE_TESTS, 1u);
#endif
		if (recordCounters)
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_WITNESS_TESTS, 1u);
		float certificateMargin = -3.402823466e+38;
		const bool certificateInside = collectProbeDetails ?
			PointInSpatialTriangle(
				samplePoint, certifiedTriangle.Payload0.xy, certifiedTriangle.Payload0.zw,
				certifiedTriangle.Payload1.xy, certificateMargin) :
			PointInSpatialTriangleFast(
				samplePoint, certifiedTriangle.Payload0.xy, certifiedTriangle.Payload0.zw,
				certifiedTriangle.Payload1.xy);
		if (collectProbeDetails)
		{
			probeDetails.bestMargin = certificateMargin;
			probeDetails.bestTriangle = certifiedTriangleOffset;
		}
		inside = certificateInside;
#if NRI_SHADER_DIAGNOSTICS
		if (recordCounters)
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_CERTIFICATE_HITS, certificateInside ? 1u : 0u);
		if (certificateInside && structurePrevalidated && !collectProbeDetails)
		{
			if (recordCounters)
				TraceShaderStatAdd(TRACE_STAT_ABSENCE_AVOIDABLE_REFERENCES, cellReferenceRecordCount);
			if (recordCounters)
				TraceShaderStatAdd(TRACE_STAT_ABSENCE_AVOIDABLE_TRIANGLES, cell.Data2);
		}
#endif
		if (allowEarlyExit && structurePrevalidated && !collectProbeDetails && inside)
			return true;
	}
	if (cell.Data2 == 0u)
	{
		if (!inside)
			probeDetails.stage = SPATIAL_FOOTPRINT_PROBE_EMPTY_CELL;
		return inside;
	}
	[loop]
	for (uint referenceRecordOffset = 0u; referenceRecordOffset < cellReferenceRecordCount &&
		!(allowEarlyExit && structurePrevalidated && !collectProbeDetails && inside); ++referenceRecordOffset)
	{
#if NRI_SHADER_DIAGNOSTICS
		if (recordCounters)
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_REFERENCE_VISITS, 1u);
		if (recordCounters)
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_REFERENCE_AFTER_HIT, inside ? 1u : 0u);
#endif
		const SpatialAbsenceRecord referenceRecord = gSpatialAbsenceRecords[cell.Data1 + referenceRecordOffset];
		uint referenceOwner = 0u;
		uint storedReferenceRecordOffset = 0u;
		const uint tailCount = min(cell.Data2 - referenceRecordOffset * 3u, 3u);
		const bool tailValid = tailCount == 3u ||
			(tailCount == 2u && referenceRecord.Data2 == 0xffffffffu) ||
			(tailCount == 1u && referenceRecord.Data1 == 0xffffffffu && referenceRecord.Data2 == 0xffffffffu);
		const bool referenceValid = structurePrevalidated ||
			((referenceRecord.Flags & SPATIAL_ABSENCE_REQUIRED_GRID_REFERENCE_FLAGS) == SPATIAL_ABSENCE_REQUIRED_GRID_REFERENCE_FLAGS &&
			DecodeSpatialExactUint(referenceRecord.Payload0.x, referenceOwner) && referenceOwner == ownerChunk &&
			DecodeSpatialExactUint(referenceRecord.Payload0.y, storedReferenceRecordOffset) &&
			storedReferenceRecordOffset == referenceRecordOffset && tailValid);
		recordsValid = recordsValid && referenceValid;
		if (!referenceValid)
			continue;
		const uint triangleOffsets[3] = {
			referenceRecord.Data0, referenceRecord.Data1, referenceRecord.Data2
		};
		[unroll]
		for (uint triangleLane = 0u; triangleLane < 3u; ++triangleLane)
		{
			if (triangleLane >= tailCount)
				continue;
			if (allowEarlyExit && structurePrevalidated && !collectProbeDetails && inside)
				continue;
			const uint triangleOffset = triangleOffsets[triangleLane];
			const bool triangleReferenceValid = structurePrevalidated ||
				(triangleOffset < lookup.Data1 && lookup.Data0 + triangleOffset < recordCount);
			recordsValid = recordsValid && triangleReferenceValid;
			if (!triangleReferenceValid)
				continue;
#if NRI_SHADER_DIAGNOSTICS
			if (recordCounters)
				TraceShaderStatAdd(TRACE_STAT_ABSENCE_TRIANGLE_VISITS, 1u);
			if (recordCounters)
				TraceShaderStatAdd(TRACE_STAT_ABSENCE_TRIANGLE_AFTER_HIT, inside ? 1u : 0u);
#endif
			const SpatialAbsenceRecord triangleRecord = gSpatialAbsenceRecords[lookup.Data0 + triangleOffset];
			const bool triangleValid = structurePrevalidated ||
				((triangleRecord.Flags & SPATIAL_ABSENCE_REQUIRED_FOOTPRINT_FLAGS) == SPATIAL_ABSENCE_REQUIRED_FOOTPRINT_FLAGS &&
				triangleRecord.Data0 == ownerChunk && all(isfinite(triangleRecord.Payload0)) && all(isfinite(triangleRecord.Payload1.xy)));
			recordsValid = recordsValid && triangleValid;
			if (triangleValid && !inside)
			{
				if (recordCounters)
					TraceShaderStatAdd(TRACE_STAT_SPATIAL_WITNESS_TESTS, 1u);
				float edgeMargin = -3.402823466e+38;
				const bool triangleInside = collectProbeDetails ?
					PointInSpatialTriangle(
						samplePoint, triangleRecord.Payload0.xy, triangleRecord.Payload0.zw,
						triangleRecord.Payload1.xy, edgeMargin) :
					PointInSpatialTriangleFast(
						samplePoint, triangleRecord.Payload0.xy, triangleRecord.Payload0.zw,
						triangleRecord.Payload1.xy);
				if (collectProbeDetails && edgeMargin > probeDetails.bestMargin)
				{
					probeDetails.bestMargin = edgeMargin;
					probeDetails.bestTriangle = triangleOffset;
				}
#if NRI_SHADER_DIAGNOSTICS
				if (triangleInside)
				{
					if (recordCounters)
						TraceShaderStatAdd(TRACE_STAT_ABSENCE_TRIANGLE_FIRST_HITS, 1u);
					if (structurePrevalidated && !collectProbeDetails)
					{
						if (recordCounters)
							TraceShaderStatAdd(TRACE_STAT_ABSENCE_AVOIDABLE_REFERENCES, cellReferenceRecordCount - referenceRecordOffset - 1u);
						if (recordCounters)
							TraceShaderStatAdd(TRACE_STAT_ABSENCE_AVOIDABLE_TRIANGLES, cell.Data2 - (referenceRecordOffset * 3u + triangleLane + 1u));
					}
				}
#endif
				inside = inside || triangleInside;
			}
		}
	}
	if (recordsValid && !inside)
		probeDetails.stage = SPATIAL_FOOTPRINT_PROBE_TRIANGLE_MISS;
	return recordsValid && inside;
}

#if NRI_SHADER_DIAGNOSTICS && !defined(__spirv__)
// DXIL noinline interfaces accept scalar parameters; keep aggregate values local.
// This bridge changes call representation only, not either oracle evaluation.
[noinline]
bool PointInSpatialFootprintDxilScalar(
	uint ownerChunk,
	uint lookupFlags, uint lookupData0, uint lookupData1, uint lookupData2,
	float payload0x, float payload0y, float payload0z, float payload0w,
	float payload1x, float payload1y, float payload1z, float payload1w,
	float payload2x, float payload2y, float payload2z, float payload2w,
	float payload3x, float payload3y, float payload3z, float payload3w,
	float sampleX, float sampleY,
	uint recordCount,
	bool lookupPrevalidated, bool collectProbeDetails, bool structurePrevalidated,
	bool allowEarlyExit, bool recordCounters,
	out bool recordsValid,
	out uint probeStage, out uint probeCellReferenceCount,
	out float probeBestMargin, out uint probeBestTriangle)
{
	SpatialAbsenceRecord lookup;
	lookup.Flags = lookupFlags;
	lookup.Data0 = lookupData0;
	lookup.Data1 = lookupData1;
	lookup.Data2 = lookupData2;
	lookup.Payload0 = float4(payload0x, payload0y, payload0z, payload0w);
	lookup.Payload1 = float4(payload1x, payload1y, payload1z, payload1w);
	lookup.Payload2 = float4(payload2x, payload2y, payload2z, payload2w);
	lookup.Payload3 = float4(payload3x, payload3y, payload3z, payload3w);
	SpatialFootprintProbeDetails probeDetails;
	const bool inside = PointInSpatialFootprintImpl(
		ownerChunk, lookup, float2(sampleX, sampleY), recordCount,
		lookupPrevalidated, collectProbeDetails, structurePrevalidated,
		allowEarlyExit, recordCounters, recordsValid, probeDetails);
	probeStage = probeDetails.stage;
	probeCellReferenceCount = probeDetails.cellReferenceCount;
	probeBestMargin = probeDetails.bestMargin;
	probeBestTriangle = probeDetails.bestTriangle;
	return inside;
}
#endif

#if NRI_SHADER_DIAGNOSTICS
// Same-call baseline oracle is diagnostic-only. Production uses the original
// function signature and shared body directly, avoiding a wrapper call.
bool PointInSpatialFootprint(
	uint ownerChunk,
	SpatialAbsenceRecord lookup,
	float2 samplePoint,
	uint recordCount,
	bool lookupPrevalidated,
	bool collectProbeDetails,
	bool structurePrevalidated,
	out bool recordsValid,
	out SpatialFootprintProbeDetails probeDetails)
{
	bool inside = false;
	recordsValid = false;
	probeDetails = EmptySpatialFootprintProbeDetails();
	// One syntactic implementation call keeps the diagnostic SPIR-V graph
	// bounded while evaluating the exact same inputs in optimized/reference modes.
	const uint oraclePassCount = TraceShaderStatsEnabled() ? 2u : 1u;
	[loop]
	for (uint oraclePass = 0u; oraclePass < oraclePassCount; ++oraclePass)
	{
		bool passRecordsValid = false;
		SpatialFootprintProbeDetails passProbeDetails = EmptySpatialFootprintProbeDetails();
		const bool selectedPass = oraclePass == 0u;
#if defined(__spirv__)
		const bool passInside = PointInSpatialFootprintImpl(
			ownerChunk, lookup, samplePoint, recordCount,
			lookupPrevalidated, collectProbeDetails, structurePrevalidated,
			selectedPass, selectedPass, passRecordsValid, passProbeDetails);
#else
		uint passProbeStage, passProbeCellReferenceCount, passProbeBestTriangle;
		float passProbeBestMargin;
		const bool passInside = PointInSpatialFootprintDxilScalar(
			ownerChunk, lookup.Flags, lookup.Data0, lookup.Data1, lookup.Data2,
			lookup.Payload0.x, lookup.Payload0.y, lookup.Payload0.z, lookup.Payload0.w,
			lookup.Payload1.x, lookup.Payload1.y, lookup.Payload1.z, lookup.Payload1.w,
			lookup.Payload2.x, lookup.Payload2.y, lookup.Payload2.z, lookup.Payload2.w,
			lookup.Payload3.x, lookup.Payload3.y, lookup.Payload3.z, lookup.Payload3.w,
			samplePoint.x, samplePoint.y, recordCount,
			lookupPrevalidated, collectProbeDetails, structurePrevalidated,
			selectedPass, selectedPass, passRecordsValid,
			passProbeStage, passProbeCellReferenceCount, passProbeBestMargin, passProbeBestTriangle);
		passProbeDetails.stage = passProbeStage;
		passProbeDetails.cellReferenceCount = passProbeCellReferenceCount;
		passProbeDetails.bestMargin = passProbeBestMargin;
		passProbeDetails.bestTriangle = passProbeBestTriangle;
#endif
		if (selectedPass)
		{
			inside = passInside;
			recordsValid = passRecordsValid;
			probeDetails = passProbeDetails;
		}
		else
		{
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_ORACLE_COMPARISONS, 1u);
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_ORACLE_INSIDE_MISMATCH,
				inside != passInside ? 1u : 0u);
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_ORACLE_VALIDITY_MISMATCH,
				recordsValid != passRecordsValid ? 1u : 0u);
			const bool probeMismatch =
				probeDetails.stage != passProbeDetails.stage ||
				probeDetails.cellReferenceCount != passProbeDetails.cellReferenceCount ||
				probeDetails.bestTriangle != passProbeDetails.bestTriangle ||
				asuint(probeDetails.bestMargin) != asuint(passProbeDetails.bestMargin);
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_ORACLE_PROBE_MISMATCH, probeMismatch ? 1u : 0u);
		}
	}
	return inside;
}

#endif

bool GetSpatialAbsenceProbeConfig(
	out SpatialAbsenceRecord header,
	out uint expectedChunk,
	out float3 origin,
	out float radius)
{
	header = (SpatialAbsenceRecord)0;
	expectedChunk = 0xffffffffu;
	origin = 0.0;
	radius = 0.0;
	uint recordCount = 0u;
	uint recordStride = 0u;
	gSpatialAbsenceRecords.GetDimensions(recordCount, recordStride);
	if (recordCount == 0u || recordStride != SPATIAL_ABSENCE_RECORD_STRIDE)
	{
		return false;
	}
	header = gSpatialAbsenceRecords[0];
	origin = float3(header.Payload2.y, header.Payload2.z, header.Payload2.w);
	radius = header.Payload3.x;
	uint chunkCount = 0u;
	return (header.Flags & SPATIAL_ABSENCE_FLAG_PROBE) != 0u &&
		(header.Flags & SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS) == SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS &&
		header.Data0 == gTraceConstants.FrameIndex &&
		DecodeSpatialExactUint(header.Payload1.x, chunkCount) &&
		DecodeSpatialExactUint(header.Payload3.y, expectedChunk) &&
		expectedChunk < chunkCount && expectedChunk + 1u < recordCount &&
		all(isfinite(origin)) && isfinite(radius) && radius > 0.0;
}

bool IsSpatialAbsenceProbeRay(float3 startOrigin, out uint expectedChunk)
{
	SpatialAbsenceRecord header;
	float3 origin;
	float radius;
	if (!GetSpatialAbsenceProbeConfig(header, expectedChunk, origin, radius))
	{
		return false;
	}
	const float3 delta = startOrigin - origin;
	return dot(delta, delta) <= radius * radius;
}

bool IsSpatialAbsenceProbeTargetPixel(uint2 pixelPosition)
{
	SpatialAbsenceRecord header;
	uint expectedChunk;
	float3 origin;
	float radius;
	if (!GetSpatialAbsenceProbeConfig(header, expectedChunk, origin, radius))
	{
		return false;
	}
	const uint2 targetPixel = uint2(asuint(header.Payload3.z) & 0xffffu, asuint(header.Payload3.z) >> 16u);
	return all(pixelPosition == targetPixel);
}

uint EvaluateRawSpatialAbsence(
	uint chunkIndex,
	float3 worldPosition,
	uint statsKind,
	bool evaluationEnabled,
	bool exactNegativeSurfaceMembership,
	bool collectProbeDetails,
	bool headerPrevalidated,
	bool structurePrevalidated,
	uint prevalidatedRecordCount,
	uint prevalidatedChunkCount,
	SpatialAbsenceRecord prevalidatedHeader,
	out uint matchedPositiveChunk,
	out SpatialFootprintProbeDetails footprintProbeDetails)
{
	matchedPositiveChunk = 0xffffffffu;
	footprintProbeDetails = EmptySpatialFootprintProbeDetails();
	if (!evaluationEnabled || chunkIndex == 0xffffffffu)
	{
		return SPATIAL_PROBE_OUTCOME_DISABLED;
	}

	uint recordCount = prevalidatedRecordCount;
	uint recordStride = 0u;
	uint chunkCount = prevalidatedChunkCount;
	SpatialAbsenceRecord header = prevalidatedHeader;
	if (!headerPrevalidated)
	{
		gSpatialAbsenceRecords.GetDimensions(recordCount, recordStride);
		if (recordCount <= 1u || recordStride != SPATIAL_ABSENCE_RECORD_STRIDE)
		{
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_FAIL_OPEN, 1u);
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_INVALID, 1u);
			return SPATIAL_PROBE_OUTCOME_SNAPSHOT_INVALID;
		}

		header = gSpatialAbsenceRecords[0];
		if (!DecodeSpatialExactUint(header.Payload1.x, chunkCount))
		{
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_FAIL_OPEN, 1u);
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_INVALID, 1u);
			return SPATIAL_PROBE_OUTCOME_SNAPSHOT_INVALID;
		}
		if (header.Data0 != gTraceConstants.FrameIndex)
		{
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_FAIL_OPEN, 1u);
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_FRAME_MISMATCH, 1u);
			return SPATIAL_PROBE_OUTCOME_FRAME_MISMATCH;
		}
		if ((header.Flags & SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS) != SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS ||
			!all(isfinite(header.Payload0)) || header.Payload0.w <= 0.0)
		{
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_FAIL_OPEN, 1u);
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_INVALID, 1u);
			return SPATIAL_PROBE_OUTCOME_SNAPSHOT_INVALID;
		}
	}
	if (chunkIndex >= chunkCount || chunkIndex + 1u >= recordCount)
	{
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_FAIL_OPEN, 1u);
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_SNAPSHOT_INVALID, 1u);
		return SPATIAL_PROBE_OUTCOME_SNAPSHOT_INVALID;
	}

	const float guardRadius = header.Payload0.w;
	const float3 centerDelta = worldPosition - header.Payload0.xyz;
	if (dot(centerDelta, centerDelta) > guardRadius * guardRadius)
	{
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_OUTSIDE_GUARD, 1u);
		return SPATIAL_PROBE_OUTCOME_OUTSIDE_GUARD;
	}

	const SpatialAbsenceRecord chunkRecord = gSpatialAbsenceRecords[chunkIndex + 1u];
	uint pairCount = structurePrevalidated ? (uint)chunkRecord.Payload2.x : 0u;
	const bool pairCountValid = structurePrevalidated ||
		DecodeSpatialExactUint(chunkRecord.Payload2.x, pairCount);
	if ((chunkRecord.Flags & SPATIAL_ABSENCE_REQUIRED_CHUNK_FLAGS) != SPATIAL_ABSENCE_REQUIRED_CHUNK_FLAGS ||
		(!structurePrevalidated &&
			!ValidateSpatialFootprintLookup(chunkIndex, chunkRecord, recordCount)) ||
		(!structurePrevalidated && (!pairCountValid || pairCount == 0u ||
			chunkRecord.Data2 < chunkCount + 1u || chunkRecord.Data2 >= recordCount ||
			pairCount > recordCount - chunkRecord.Data2 ||
			!all(isfinite(chunkRecord.Payload0.xyz)) || !all(isfinite(chunkRecord.Payload1.xyz)))))
	{
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_LOOKUP_MISS, 1u);
		return SPATIAL_PROBE_OUTCOME_LOOKUP_INVALID;
	}
	// This union bounds every authorized pair for this negative chunk. It only
	// avoids exact-membership work; rejection still requires the committed
	// surface or negative footprint to belong to this chunk and exact
	// containment in a census-positive footprint.
	const float3 witnessBoundsMin = chunkRecord.Payload0.xyz;
	const float3 witnessBoundsMax = chunkRecord.Payload1.xyz;
	if (any(witnessBoundsMin > witnessBoundsMax))
	{
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_LOOKUP_MISS, 1u);
		return SPATIAL_PROBE_OUTCOME_LOOKUP_INVALID;
	}
	// Match the CPU bounds tolerance so wall-edge hits accepted by the exact
	// triangle predicate are not lost to float reconstruction at this shortcut.
	const float3 witnessBoundsEpsilon = 1.0e-3;
	if (any(worldPosition < witnessBoundsMin - witnessBoundsEpsilon) ||
		any(worldPosition > witnessBoundsMax + witnessBoundsEpsilon))
	{
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_OUTSIDE_UNION, 1u);
		return SPATIAL_PROBE_OUTCOME_OUTSIDE_UNION;
	}
	// Validate every pair descriptor and referenced positive footprint before
	// allowing any rejection. A malformed factorized payload fails open as a
	// unit instead of using a partial subset.
	[loop]
	for (uint pairOffset = 0u; !structurePrevalidated && pairOffset < pairCount; ++pairOffset)
	{
		const SpatialAbsenceRecord pair = gSpatialAbsenceRecords[chunkRecord.Data2 + pairOffset];
		if ((pair.Flags & SPATIAL_ABSENCE_REQUIRED_PAIR_FLAGS) != SPATIAL_ABSENCE_REQUIRED_PAIR_FLAGS ||
			pair.Data0 != chunkIndex || pair.Data1 >= chunkCount || pair.Data1 + 1u >= recordCount ||
			!all(isfinite(pair.Payload0.xyz)) || !all(isfinite(pair.Payload1.xyz)) ||
			any(pair.Payload0.xyz > pair.Payload1.xyz) ||
			!ValidateSpatialFootprintLookup(
				pair.Data1, gSpatialAbsenceRecords[pair.Data1 + 1u], recordCount))
		{
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_LOOKUP_MISS, 1u);
			return SPATIAL_PROBE_OUTCOME_LOOKUP_INVALID;
		}
	}

	bool negativeRecordsValid = true;
	bool insideNegative = exactNegativeSurfaceMembership;
	if (exactNegativeSurfaceMembership)
	{
		// The committed static wall primitive already carries the exact negative
		// chunk identity.  A floor-only footprint is not a valid membership test
		// for dragged wall bands at sector boundaries.
		footprintProbeDetails.stage = SPATIAL_FOOTPRINT_PROBE_SURFACE_MEMBERSHIP;
	}
	else
	{
		insideNegative = PointInSpatialFootprint(
			chunkIndex, chunkRecord, worldPosition.xz, recordCount,
			true, collectProbeDetails, structurePrevalidated,
			negativeRecordsValid, footprintProbeDetails);
	}
	if (!negativeRecordsValid)
	{
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_LOOKUP_MISS, 1u);
		return SPATIAL_PROBE_OUTCOME_LOOKUP_INVALID;
	}
	if (!insideNegative)
	{
		TraceShaderStatAdd(TRACE_STAT_SPATIAL_EXACT_MISS, 1u);
		return SPATIAL_PROBE_OUTCOME_NEGATIVE_FOOTPRINT_MISS;
	}

	bool pairBoundsMatched = false;
	[loop]
	for (uint pairOffset = 0u; pairOffset < pairCount; ++pairOffset)
	{
		const SpatialAbsenceRecord pair = gSpatialAbsenceRecords[chunkRecord.Data2 + pairOffset];
#if NRI_SHADER_DIAGNOSTICS
		TraceShaderStatAdd(TRACE_STAT_ABSENCE_PAIR_VISITS, 1u);
#endif
		const float2 pairBoundsEpsilon = 1.0e-3;
		if (any(worldPosition.xz < pair.Payload0.xz - pairBoundsEpsilon) ||
			any(worldPosition.xz > pair.Payload1.xz + pairBoundsEpsilon) ||
			worldPosition.y < pair.Payload0.y || worldPosition.y > pair.Payload1.y)
			continue;
#if NRI_SHADER_DIAGNOSTICS
		TraceShaderStatAdd(TRACE_STAT_ABSENCE_PAIR_BOUNDS_HITS, 1u);
		TraceShaderStatAdd(TRACE_STAT_ABSENCE_POSITIVE_EVALUATIONS, 1u);
#endif
		pairBoundsMatched = true;
		matchedPositiveChunk = pair.Data1;
		bool positiveRecordsValid = false;
		SpatialFootprintProbeDetails positiveProbeDetails = EmptySpatialFootprintProbeDetails();
		const bool insidePositive = PointInSpatialFootprint(
			pair.Data1, gSpatialAbsenceRecords[pair.Data1 + 1u], worldPosition.xz,
			recordCount, true, collectProbeDetails, structurePrevalidated,
			positiveRecordsValid, positiveProbeDetails);
		if (!positiveRecordsValid)
		{
			footprintProbeDetails = positiveProbeDetails;
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_LOOKUP_MISS, 1u);
			return SPATIAL_PROBE_OUTCOME_LOOKUP_INVALID;
		}
		if (insidePositive)
		{
			TraceShaderStatAdd(TRACE_STAT_SPATIAL_REJECT_PRIMARY + min(statsKind, TRACE_STATS_KIND_FAST_EMISSIVE), 1u);
			return SPATIAL_PROBE_OUTCOME_REJECT;
		}
		footprintProbeDetails = positiveProbeDetails;
	}
	TraceShaderStatAdd(TRACE_STAT_SPATIAL_EXACT_MISS, 1u);
	return pairBoundsMatched ?
		SPATIAL_PROBE_OUTCOME_POSITIVE_FOOTPRINT_MISS :
		SPATIAL_PROBE_OUTCOME_PAIR_BOUNDS_MISS;
}

#if NRI_SPATIAL_ABSENCE_FORMAT != 0
#include "SpatialAbsenceGpuSnapshot.hlsli"
#endif

uint EvaluateSpatialAbsence(
	uint chunkIndex,
	float3 worldPosition,
	uint statsKind,
	bool evaluationEnabled,
	bool exactNegativeSurfaceMembership,
	bool collectProbeDetails,
	bool headerPrevalidated,
	bool structurePrevalidated,
	uint prevalidatedRecordCount,
	uint prevalidatedChunkCount,
	SpatialAbsenceRecord prevalidatedHeader,
	out uint matchedPositiveChunk,
	out SpatialFootprintProbeDetails footprintProbeDetails)
{
#if NRI_SPATIAL_ABSENCE_FORMAT == 0
	return EvaluateRawSpatialAbsence(
		chunkIndex, worldPosition, statsKind, evaluationEnabled,
		exactNegativeSurfaceMembership, collectProbeDetails,
		headerPrevalidated, structurePrevalidated,
		prevalidatedRecordCount, prevalidatedChunkCount, prevalidatedHeader,
		matchedPositiveChunk, footprintProbeDetails);
#elif NRI_SPATIAL_ABSENCE_FORMAT == 1
	return EvaluateTypedSpatialAbsence(
		chunkIndex, worldPosition, statsKind, evaluationEnabled,
		exactNegativeSurfaceMembership, collectProbeDetails, true,
		matchedPositiveChunk, footprintProbeDetails);
#else
	uint typedPositiveChunk = 0xffffffffu;
	SpatialFootprintProbeDetails typedProbeDetails = EmptySpatialFootprintProbeDetails();
	const uint typedOutcome = EvaluateTypedSpatialAbsence(
		chunkIndex, worldPosition, statsKind, evaluationEnabled,
		exactNegativeSurfaceMembership, collectProbeDetails, false,
		typedPositiveChunk, typedProbeDetails);
	const uint rawOutcome = EvaluateRawSpatialAbsence(
		chunkIndex, worldPosition, statsKind, evaluationEnabled,
		exactNegativeSurfaceMembership, collectProbeDetails,
		headerPrevalidated, structurePrevalidated,
		prevalidatedRecordCount, prevalidatedChunkCount, prevalidatedHeader,
		matchedPositiveChunk, footprintProbeDetails);
	RecordSpatialAbsenceGpuComparison(
		rawOutcome, typedOutcome, matchedPositiveChunk, typedPositiveChunk,
		footprintProbeDetails, typedProbeDetails);
	return rawOutcome;
#endif
}

bool ShouldRejectSpatialAbsence(uint chunkIndex, float3 worldPosition, uint statsKind)
{
	uint matchedPositiveChunk = 0xffffffffu;
	SpatialFootprintProbeDetails footprintProbeDetails = EmptySpatialFootprintProbeDetails();
	return EvaluateSpatialAbsence(
		chunkIndex, worldPosition, statsKind, true, false, false,
		false, false, 0u, 0u, (SpatialAbsenceRecord)0,
		matchedPositiveChunk, footprintProbeDetails) ==
		SPATIAL_PROBE_OUTCOME_REJECT;
}

// Frame-uniform validated spatial-absence header hoisted once per pixel in
// TraceOpaque main() so secondary/shadow/GI/reflection rays avoid repeating
// GetDimensions(), header/footer verification, and 7 integer divisions.
struct SpatialAbsenceFastFrameState
{
	bool initialized;
	bool payloadValid;
	uint recordCount;
	uint chunkCount;
	float3 center;
	float radius;
	float actorRadius;
#if NRI_SPATIAL_ABSENCE_FORMAT == 1
	SpatialAbsenceGpuView typedView;
#endif
};

static SpatialAbsenceFastFrameState gSpatialAbsenceFastState = (SpatialAbsenceFastFrameState)0;

void InitSpatialAbsenceFastFrameState()
{
	gSpatialAbsenceFastState = (SpatialAbsenceFastFrameState)0;
	gSpatialAbsenceFastState.initialized = true;
	const uint gateFlags = gTraceConstants.Flags &
		(NRI_FLAG_SPATIAL_ABSENCE_GATE | NRI_FLAG_SPATIAL_ACTOR_OCCURRENCE_GATE);
	if (gateFlags == 0u)
	{
		return;
	}
#if NRI_SPATIAL_ABSENCE_FORMAT == 1
	uint typedFailureOutcome = SPATIAL_PROBE_OUTCOME_SNAPSHOT_INVALID;
	if (LoadSpatialAbsenceGpuView(gSpatialAbsenceFastState.typedView, typedFailureOutcome))
	{
		gSpatialAbsenceFastState.payloadValid = true;
		gSpatialAbsenceFastState.chunkCount = gSpatialAbsenceFastState.typedView.chunkCount;
		gSpatialAbsenceFastState.center = gSpatialAbsenceFastState.typedView.center;
		gSpatialAbsenceFastState.radius = gSpatialAbsenceFastState.typedView.radius;
		gSpatialAbsenceFastState.actorRadius = gSpatialAbsenceFastState.typedView.actorRadius;
	}
#else
	uint recordCount = 0u;
	uint recordStride = 0u;
	gSpatialAbsenceRecords.GetDimensions(recordCount, recordStride);
	if (recordCount > 1u && recordStride == SPATIAL_ABSENCE_RECORD_STRIDE)
	{
		const SpatialAbsenceRecord header = gSpatialAbsenceRecords[0];
		uint chunkCount = 0u;
		if (DecodeSpatialExactUint(header.Payload1.x, chunkCount) &&
			header.Data0 == gTraceConstants.FrameIndex &&
			(header.Flags & SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS) == SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS &&
			(header.Flags & SPATIAL_ABSENCE_FLAG_RAY_QUERY_VALIDATED) != 0u &&
			chunkCount + 1u <= recordCount &&
			all(isfinite(header.Payload0)) &&
			header.Payload0.w > 0.0 &&
			isfinite(header.Payload1.y) &&
			header.Payload1.y > 0.0)
		{
			gSpatialAbsenceFastState.payloadValid = true;
			gSpatialAbsenceFastState.recordCount = recordCount;
			gSpatialAbsenceFastState.chunkCount = chunkCount;
			gSpatialAbsenceFastState.center = header.Payload0.xyz;
			gSpatialAbsenceFastState.radius = header.Payload0.w;
			gSpatialAbsenceFastState.actorRadius = header.Payload1.y;
		}
	}
#endif
}

bool IsVisibleChunk(uint chunkIndex)
{
	if (chunkIndex == 0xffffffffu)
	{
		return true;
	}

	uint visibleChunkWordCount = 0u;
	uint visibleChunkStride = 0u;
	gVisibleChunkWords.GetDimensions(visibleChunkWordCount, visibleChunkStride);
	const uint wordIndex = chunkIndex >> 5u;
	if (wordIndex >= visibleChunkWordCount)
	{
		return false;
	}

	return (gVisibleChunkWords[wordIndex] & (1u << (chunkIndex & 31u))) != 0u;
}

bool IsVisibleFlatPlane(uint sectorIndex, bool ceiling)
{
	if (sectorIndex == 0xffffffffu)
	{
		return true;
	}

	uint visibleFlatPlaneWordCount = 0u;
	uint visibleFlatPlaneStride = 0u;
	gVisibleFlatPlaneWords.GetDimensions(visibleFlatPlaneWordCount, visibleFlatPlaneStride);
	const uint flatPlaneIndex = sectorIndex * 2u + (ceiling ? 1u : 0u);
	const uint wordIndex = flatPlaneIndex >> 5u;
	if (wordIndex >= visibleFlatPlaneWordCount)
	{
		return false;
	}

	return (gVisibleFlatPlaneWords[wordIndex] & (1u << (flatPlaneIndex & 31u))) != 0u;
}

bool ShouldRejectHiddenStaticFlat(uint materialIndex, uint dataSource, PrimitiveData primitive)
{
	if (dataSource != SCENE_DATA_SOURCE_STATIC)
	{
		return false;
	}

	const MaterialData material = GetMaterialData(materialIndex, dataSource);
	const uint flags = material.flags;
	if ((flags & MATERIAL_FLAG_FLAT) == 0 ||
		(flags & (MATERIAL_FLAG_SPRITE | MATERIAL_FLAG_MIRROR | MATERIAL_FLAG_SKY | MATERIAL_FLAG_PORTAL)) != 0)
	{
		return false;
	}

	return !IsVisibleFlatPlane(material.sectorIndex, primitive.normal.y < 0.0);
}

bool ShouldIgnoreOneWayHit(uint materialIndex, uint dataSource, float3 geometricNormal, float3 rayDirection)
{
	if ((GetMaterialData(materialIndex, dataSource).flags & MATERIAL_FLAG_ONE_WAY) == 0)
	{
		return false;
	}

	return dot(normalize(geometricNormal), rayDirection) > 0.0;
}

bool IsReflectionOnlyPrimitive(PrimitiveData primitive)
{
	return (primitive.flags & PRIMITIVE_FLAG_REFLECTION_ONLY) != 0u;
}

uint GetSceneRecordPrimitiveBase(SceneInstanceData instanceData)
{
	return instanceData.primitiveBase;
}

uint ResolveSceneRecordPrimitiveIndex(SceneInstanceData instanceData, uint localPrimitiveIndex)
{
	return GetSceneRecordPrimitiveBase(instanceData) + localPrimitiveIndex;
}

uint GetSceneRecordMaterialBase(SceneInstanceData instanceData)
{
	return instanceData.materialBase;
}

uint GetSceneRecordMaterialCount(SceneInstanceData instanceData)
{
	return instanceData.materialCount;
}

uint ResolvePrimitiveIndex(SceneInstanceData instanceData, uint localPrimitiveIndex)
{
	return ResolveSceneRecordPrimitiveIndex(instanceData, localPrimitiveIndex);
}

uint ResolvePrimitiveMaterialIndex(SceneInstanceData instanceData, PrimitiveData primitive)
{
	uint localMaterialIndex = primitive.materialIndex;
	const uint materialCount = GetSceneRecordMaterialCount(instanceData);
	if (materialCount != 0xffffffffu && materialCount > 0u)
	{
		localMaterialIndex = min(localMaterialIndex, materialCount - 1u);
	}
	return GetSceneRecordMaterialBase(instanceData) + localMaterialIndex;
}

uint ResolveVisibilityChunk(SceneInstanceData instanceData, PrimitiveData primitive)
{
	if (GetSceneInstanceDataSource(instanceData) == SCENE_DATA_SOURCE_PERSISTENT_VOXEL)
	{
		return instanceData.visibilityChunk;
	}

	return instanceData.visibilityChunk != 0xffffffffu ? instanceData.visibilityChunk : primitive.reserved0;
}

uint SpatialAbsenceProbeRayRecordBase(uint statsKind)
{
	return TRACE_STAT_SPATIAL_PROBE_RAY_BASE +
		min(statsKind, TRACE_STATS_KIND_FAST_EMISSIVE) * TRACE_STAT_SPATIAL_PROBE_RAY_STRIDE;
}

void RecordSpatialAbsenceProbeRayCall(uint statsKind)
{
	TraceShaderStatAdd(
		SpatialAbsenceProbeRayRecordBase(statsKind) + TRACE_STAT_SPATIAL_PROBE_RAY_CALLS,
		1u);
}

bool RecordSpatialAbsenceProbeCandidate(
	uint statsKind,
	uint outcome,
	uint dataSource,
	uint instanceId,
	uint primitiveIndex,
	uint chunkIndex,
	float3 worldPosition,
	uint matchedPositiveChunk,
	SpatialFootprintProbeDetails footprintProbeDetails,
	uint materialFlags,
	out uint recordBase)
{
	recordBase = SpatialAbsenceProbeRayRecordBase(statsKind);
	TraceShaderStatAdd(recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATES, 1u);
	TraceShaderStatAdd(
		recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_OUTCOME_BASE + min(outcome, SPATIAL_PROBE_OUTCOME_COUNT - 1u),
		1u);
	if (!TraceShaderStatsEnabled())
	{
		return false;
	}

	uint previousClaim = 0u;
	InterlockedCompareExchange(
		gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_CLAIM],
		0u,
		1u,
		previousClaim);
	if (previousClaim != 0u)
	{
		return false;
	}

	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_OUTCOME] = outcome;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_SOURCE] = dataSource;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_INSTANCE] = instanceId;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_PRIMITIVE] = primitiveIndex;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_CHUNK] = chunkIndex;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_POSITION_X] = asuint(worldPosition.x);
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_POSITION_Y] = asuint(worldPosition.y);
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_POSITION_Z] = asuint(worldPosition.z);
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_MATCHED_POSITIVE_CHUNK] = matchedPositiveChunk;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_STAGE] = footprintProbeDetails.stage;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_CELL_REFERENCES] = footprintProbeDetails.cellReferenceCount;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_BEST_MARGIN] = asuint(footprintProbeDetails.bestMargin);
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FOOTPRINT_BEST_TRIANGLE] = footprintProbeDetails.bestTriangle;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_CANDIDATE_MATERIAL_FLAGS] = materialFlags;
	return true;
}

void RecordSpatialAbsenceProbeFinal(
	uint recordBase,
	uint dataSource,
	uint instanceId,
	uint primitiveIndex,
	uint chunkIndex,
	float3 worldPosition)
{
	if (!TraceShaderStatsEnabled())
	{
		return;
	}
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_SOURCE] = dataSource;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_INSTANCE] = instanceId;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_PRIMITIVE] = primitiveIndex;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_CHUNK] = chunkIndex;
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_POSITION_X] = asuint(worldPosition.x);
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_POSITION_Y] = asuint(worldPosition.y);
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_POSITION_Z] = asuint(worldPosition.z);
	gTraceShaderStats[recordBase + TRACE_STAT_SPATIAL_PROBE_RAY_FINAL_VALID] = 1u;
}

void RecordSpatialAbsenceProbePrimaryPixel(uint2 pixelPosition, HitData hit)
{
	SpatialAbsenceRecord header;
	uint expectedChunk;
	float3 origin;
	float radius;
	if (!TraceShaderStatsEnabled() ||
		!GetSpatialAbsenceProbeConfig(header, expectedChunk, origin, radius))
	{
		return;
	}

	const uint2 targetPixel = uint2(asuint(header.Payload3.z) & 0xffffu, asuint(header.Payload3.z) >> 16u);
	const uint2 referencePixel = uint2(asuint(header.Payload3.w) & 0xffffu, asuint(header.Payload3.w) >> 16u);
	uint recordBase = 0xffffffffu;
	if (all(pixelPosition == targetPixel))
	{
		recordBase = TRACE_STAT_SPATIAL_PROBE_TARGET_PIXEL_BASE;
	}
	else if (all(pixelPosition == referencePixel))
	{
		recordBase = TRACE_STAT_SPATIAL_PROBE_REFERENCE_PIXEL_BASE;
	}
	if (recordBase == 0xffffffffu || !hit.hit ||
		hit.instanceId >= gTraceConstants.SceneInstanceCount)
	{
		return;
	}

	const SceneInstanceData instanceData = gSceneInstances[hit.instanceId];
	const PrimitiveData primitive = GetPrimitiveData(hit.dataSource, hit.primitiveIndex);
	gTraceShaderStats[recordBase + 1u] = hit.dataSource;
	gTraceShaderStats[recordBase + 2u] = hit.instanceId;
	gTraceShaderStats[recordBase + 3u] = hit.primitiveIndex;
	gTraceShaderStats[recordBase + 4u] = ResolveVisibilityChunk(instanceData, primitive);
	gTraceShaderStats[recordBase + 5u] = asuint(hit.position.x);
	gTraceShaderStats[recordBase + 6u] = asuint(hit.position.y);
	gTraceShaderStats[recordBase + 7u] = asuint(hit.position.z);
	gTraceShaderStats[recordBase] = 1u;
}

bool IntersectPrimitiveTriangle(float3 origin, float3 direction, uint primitiveIndex, out float hitT, out float3 barycentrics)
{
	hitT = 0.0;
	barycentrics = 0.0;
	const PrimitiveData primitive = GetPrimitiveData(SCENE_DATA_SOURCE_DYNAMIC, primitiveIndex);
	const SceneVertex v0 = gDynamicVertices[primitive.indices.x];
	const SceneVertex v1 = gDynamicVertices[primitive.indices.y];
	const SceneVertex v2 = gDynamicVertices[primitive.indices.z];
	const float3 edge1 = v1.position - v0.position;
	const float3 edge2 = v2.position - v0.position;
	const float3 p = cross(direction, edge2);
	const float det = dot(edge1, p);
	if (abs(det) < 1e-5)
	{
		return false;
	}

	const float invDet = 1.0 / det;
	const float3 t = origin - v0.position;
	const float u = dot(t, p) * invDet;
	if (u < 0.0 || u > 1.0)
	{
		return false;
	}

	const float3 q = cross(t, edge1);
	const float v = dot(direction, q) * invDet;
	if (v < 0.0 || (u + v) > 1.0)
	{
		return false;
	}

	const float candidateT = dot(edge2, q) * invDet;
	if (candidateT <= TRACE_MIN_DISTANCE)
	{
		return false;
	}

	hitT = candidateT;
	barycentrics = float3(1.0 - u - v, u, v);
	return true;
}

HitData TraceBootstrapGeometry(float3 origin, float3 direction, bool allowReflectionOnlySurfaces)
{
	HitData bestHit = MakeEmptyHitData();
	bestHit.distance = 1e30;

	[loop]
	for (uint primitiveIndex = 0; primitiveIndex < gTraceConstants.DynamicPrimitiveCount; ++primitiveIndex)
	{
		float hitT = 0.0;
		float3 barycentrics = 0.0;
		if (!IntersectPrimitiveTriangle(origin, direction, primitiveIndex, hitT, barycentrics))
		{
			continue;
		}

		if (hitT >= bestHit.distance)
		{
			continue;
		}

		const PrimitiveData primitive = GetPrimitiveData(SCENE_DATA_SOURCE_DYNAMIC, primitiveIndex);
		if (!allowReflectionOnlySurfaces && IsReflectionOnlyPrimitive(primitive))
		{
			continue;
		}

		if (ShouldIgnoreOneWayHit(primitive.materialIndex, SCENE_DATA_SOURCE_DYNAMIC, primitive.normal, direction))
		{
			continue;
		}

		const float2 uv = primitive.uv0 * barycentrics.x + primitive.uv1 * barycentrics.y + primitive.uv2 * barycentrics.z;
		if (IsTransparentSurfaceSample(primitive.materialIndex, SCENE_DATA_SOURCE_DYNAMIC, uv))
		{
			continue;
		}

		bestHit.hit = true;
		bestHit.dataSource = SCENE_DATA_SOURCE_DYNAMIC;
		bestHit.primitiveIndex = primitiveIndex;
		bestHit.portalIndex = primitive.portalIndex;
		bestHit.barycentrics = barycentrics.yz;
		bestHit.distance = hitT;
		bestHit.position = origin + direction * hitT;
		bestHit.uv = uv;
		bestHit.normal = ResolveHitNormal(primitive.materialIndex, SCENE_DATA_SOURCE_DYNAMIC, primitiveIndex, primitive, uv, barycentrics);
		bestHit.materialIndex = primitive.materialIndex;
	}

	return bestHit;
}

HitData TraceBootstrapGeometry(float3 origin, float3 direction)
{
	return TraceBootstrapGeometry(origin, direction, false);
}

// Keep one copy of the traversal loop across primary and secondary rays during
// DXC's SPIR-V lowering so exhaustive inlining does not expand all 19 call sites
// into main() (>1.5 MB SPIR-V / multi-minute Vulkan driver stalls). Build-time
// spirv_clear_dontinline then clears OpFunction DontInline so Vulkan drivers
// can inline selectively without forcing GPU ABI calls and local-memory spills.
// Windows AMD Vulkan uses a second build of this same function. Let DXC
// expand it before the driver sees the module to avoid a pipeline compiler crash.
#if defined(__spirv__) && !defined(NRI_TRACE_GEOMETRY_DEBUG_ONLY) && !defined(NRI_EXPAND_RAY_TRAVERSAL)
[noinline]
#endif
bool TraceClosestSurfaceRoute(float3 startOrigin, float3 direction, float maxDistance, uint traceMask, bool gateVisibleChunks, bool gateSpatialAbsence, bool ignoreNoShadowCast, bool allowReflectionOnlySurfaces, uint statsKind, bool forceSpatialProbeRay, bool forceLegacyTraversal, bool visibilityOnly, inout uint traversalTemporalFlags, out HitData hitData, out bool skipLimitReached)
{
	hitData = MakeEmptyHitData();
	skipLimitReached = false;
	float accumulatedDistance = 0.0;
	TraceShaderStatCall(statsKind);
	const bool spatialAbsenceGateActive = gateSpatialAbsence &&
		(gTraceConstants.Flags & NRI_FLAG_SPATIAL_ABSENCE_GATE) != 0u;
	const bool spatialActorGateActive = gateSpatialAbsence &&
		(gTraceConstants.Flags & NRI_FLAG_SPATIAL_ACTOR_OCCURRENCE_GATE) != 0u;
#if NRI_SHADER_DIAGNOSTICS
	uint probeExpectedChunk = 0xffffffffu;
	SpatialAbsenceRecord probeHeader;
	float3 probeOrigin;
	float probeRadius;
	const bool spatialProbeRay = forceSpatialProbeRay &&
		GetSpatialAbsenceProbeConfig(probeHeader, probeExpectedChunk, probeOrigin, probeRadius);
#else
	const bool spatialProbeRay = false;
#endif
	if ((spatialAbsenceGateActive || spatialActorGateActive) && !spatialProbeRay &&
		!gSpatialAbsenceFastState.initialized)
	{
		InitSpatialAbsenceFastFrameState();
	}
	const bool spatialCandidatePayloadValid =
		(spatialAbsenceGateActive || spatialActorGateActive) && !spatialProbeRay &&
		gSpatialAbsenceFastState.payloadValid;
	const uint spatialCandidateChunkCount = gSpatialAbsenceFastState.chunkCount;
	const float3 spatialCandidateCenter = gSpatialAbsenceFastState.center;
	const float spatialCandidateRadius = gSpatialAbsenceFastState.radius;
	const float spatialActorCandidateRadius = gSpatialAbsenceFastState.actorRadius;
#if NRI_SHADER_DIAGNOSTICS
	bool spatialProbeOwnsRecord = false;
	uint spatialProbeRecordBase = 0u;
	if (spatialProbeRay)
	{
		RecordSpatialAbsenceProbeRayCall(statsKind);
	}
#endif

	const bool filterCandidateQueryEnabled = !forceLegacyTraversal &&
		(gTraceConstants.ReservedTrace1 & NRI_TRACE_AUX_FILTER_QUERY) != 0u;
	bool useAcceptFirstHit = visibilityOnly && filterCandidateQueryEnabled && !spatialProbeRay;

	[loop]
	// Runtime replacement overlays can stack many filtered hits in front of the
	// eventual visible surface. Keep enough budget to walk past hidden chunks,
	// alpha-clipped carriers, and one-way rejects without dropping the ray.
	//
	// Keep the original ray origin across filtered restarts and advance TMin
	// by one representable step. This stays beyond the rejected hit even when a
	// fixed epsilon would round away, while preserving nearby backing surfaces.
	for (uint skipCount = 0u; skipCount < TRACE_FILTER_SKIP_LIMIT; ++skipCount)
	{
		const float traceMinDistance = accumulatedDistance > 0.0 ? NextFilteredRayTMin(accumulatedDistance) : TRACE_MIN_DISTANCE;
		if (traceMinDistance >= maxDistance)
		{
#if NRI_SHADER_DIAGNOSTICS
			TraceShaderProfileRecordRestartDistribution(statsKind, skipCount);
#endif
			return false;
		}

		RayDesc ray = { startOrigin, traceMinDistance, direction, maxDistance };
		bool hasCommittedTriangle = false;
		uint committedInstanceId = 0xffffffffu;
		uint committedPrimitiveQueryIndex = 0xffffffffu;
		float committedDistance = maxDistance;
		float2 committedBarycentrics = 0.0;
		bool committedCandidateFiltered = false;
		bool committedSpatialOutcomeKnown = false;
		uint committedSpatialOutcome = SPATIAL_PROBE_OUTCOME_DISABLED;
		if (!forceLegacyTraversal && !spatialProbeRay &&
			(filterCandidateQueryEnabled ||
				(spatialAbsenceGateActive && spatialCandidatePayloadValid)))
		{
			// CPU policy certificates expose only exact, fail-open non-opaque
			// occurrences. Spatial-negative static instances and whole-BLAS
			// reflection-only dynamic instances share one candidate traversal.
			RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> rayQuery;
			TraceShaderStatAdd(TRACE_STAT_FILTER_QUERY_INITS, 1u);
			const uint candidateRayFlags = RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES |
				(useAcceptFirstHit ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH : 0u);
			rayQuery.TraceRayInline(
				gWorldTlas,
				candidateRayFlags,
				traceMask,
				ray);
			uint lastFilteredCandidateInstanceId = 0xffffffffu;
			uint lastFilteredCandidatePrimitiveQueryIndex = 0xffffffffu;
			uint lastCandidateInstanceId = 0xffffffffu;
			uint lastCandidatePrimitiveQueryIndex = 0xffffffffu;
			uint lastCandidateSpatialOutcome = SPATIAL_PROBE_OUTCOME_DISABLED;
			while (rayQuery.Proceed())
			{
				if (rayQuery.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
				{
					continue;
				}
				TraceShaderStatAdd(TRACE_STAT_FILTER_CANDIDATES, 1u);
				TracePerfAuditRayAdd(statsKind, 0u);

				const uint candidateInstanceId = rayQuery.CandidateInstanceID();
				const SceneInstanceData candidateInstance = GetSceneInstanceData(candidateInstanceId);
				const uint candidateDataSource = GetSceneInstanceDataSource(candidateInstance);
				const uint candidatePrimitiveQueryIndex = rayQuery.CandidatePrimitiveIndex();
				const uint candidatePrimitiveIndex = ResolvePrimitiveIndex(
					candidateInstance,
					candidatePrimitiveQueryIndex);
				const PrimitiveData candidatePrimitive = GetPrimitiveData(
					candidateDataSource,
					candidatePrimitiveIndex);
				// Retain only these candidate-local scalars for the static gate.
				// MaterialData stays confined to the existing filtering scope.
				uint candidateMaterialIndex = 0xffffffffu;
				uint candidateMaterialFlags = 0u;
				const bool candidateMaterialFiltered =
					candidateDataSource == SCENE_DATA_SOURCE_STATIC ||
					candidateDataSource == SCENE_DATA_SOURCE_DYNAMIC ||
					candidateDataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL;
				if (candidateMaterialFiltered)
				{
					candidateMaterialIndex = ResolvePrimitiveMaterialIndex(
						candidateInstance,
						candidatePrimitive);
					const MaterialData candidateMaterial = GetMaterialData(
						candidateMaterialIndex,
						candidateDataSource);
					candidateMaterialFlags = candidateMaterial.flags;
					const bool candidateReflectionOnly = IsReflectionOnlyPrimitive(candidatePrimitive);
					const bool candidateOneWay = (candidateMaterial.flags & MATERIAL_FLAG_ONE_WAY) != 0u;
					const bool candidateNoShadow =
						(candidateMaterial.lightingFlags & MATERIAL_LIGHTING_FLAG_NO_SHADOW_CAST) != 0u;
					const bool candidateAlpha =
						(candidateMaterial.flags & (MATERIAL_FLAG_ALPHA_CLIP | MATERIAL_FLAG_TRANSLUCENT_EFFECT)) != 0u ||
						candidateMaterial.alpha < 0.999;
					if (RejectScenePrimitiveWorkload(candidatePrimitive.flags, traceMask, allowReflectionOnlySurfaces))
					{
						TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
						TraceShaderStatAdd(TRACE_STAT_REJECT_REFLECTION, 1u);
						TracePerfAuditRayAdd(statsKind, 6u);
						TraceShaderStatSource(
							TRACE_STAT_REJECT_STATIC,
							TRACE_STAT_REJECT_DYNAMIC,
							TRACE_STAT_REJECT_VOXEL,
							candidateDataSource);
						TraceShaderStatAdd(TRACE_STAT_FILTER_REFLECTION_IGNORES, 1u);
						continue;
					}
					if (gateVisibleChunks &&
						candidateDataSource != SCENE_DATA_SOURCE_PERSISTENT_VOXEL &&
						(candidatePrimitive.flags & PRIMITIVE_FLAG_ACTOR_SPRITE_FALLBACK) == 0u &&
						!candidateReflectionOnly &&
						!IsVisibleChunk(ResolveVisibilityChunk(candidateInstance, candidatePrimitive)))
					{
						TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
						TraceShaderStatAdd(TRACE_STAT_REJECT_VISIBLE, 1u);
						TracePerfAuditRayAdd(statsKind, 6u);
						TraceShaderStatSource(
							TRACE_STAT_REJECT_STATIC,
							TRACE_STAT_REJECT_DYNAMIC,
							TRACE_STAT_REJECT_VOXEL,
							candidateDataSource);
						continue;
					}

					if (candidateOneWay)
					{
						const float3 candidateGeometricNormal = TransformSceneInstanceNormal(
							candidateInstance,
							candidatePrimitive.normal,
							false);
						if (dot(normalize(candidateGeometricNormal), direction) > 0.0)
						{
							TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
							TraceShaderStatAdd(TRACE_STAT_REJECT_ONEWAY, 1u);
							TracePerfAuditRayAdd(statsKind, 6u);
							TraceShaderStatSource(
								TRACE_STAT_REJECT_STATIC,
								TRACE_STAT_REJECT_DYNAMIC,
								TRACE_STAT_REJECT_VOXEL,
								candidateDataSource);
							continue;
						}
					}

					if (ignoreNoShadowCast && candidateNoShadow)
					{
						TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
						TraceShaderStatAdd(TRACE_STAT_REJECT_NO_SHADOW, 1u);
						TracePerfAuditRayAdd(statsKind, 4u);
						TraceShaderStatSource(
							TRACE_STAT_REJECT_STATIC,
							TRACE_STAT_REJECT_DYNAMIC,
							TRACE_STAT_REJECT_VOXEL,
							candidateDataSource);
						continue;
					}

					if (candidateAlpha)
					{
						const float2 candidateBary = rayQuery.CandidateTriangleBarycentrics();
						const float3 candidateWeights = float3(
							1.0 - candidateBary.x - candidateBary.y,
							candidateBary.x,
							candidateBary.y);
						const float2 candidateUv =
							candidatePrimitive.uv0 * candidateWeights.x +
							candidatePrimitive.uv1 * candidateWeights.y +
							candidatePrimitive.uv2 * candidateWeights.z;
						if (IsTransparentSurfaceSampleWithMaterial(
							candidateMaterial,
							candidateUv))
						{
							TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
							TraceShaderStatAdd(TRACE_STAT_REJECT_TRANSPARENT, 1u);
							TracePerfAuditRayAdd(statsKind, 5u);
							TraceShaderStatSource(
								TRACE_STAT_REJECT_STATIC,
								TRACE_STAT_REJECT_DYNAMIC,
								TRACE_STAT_REJECT_VOXEL,
								candidateDataSource);
							continue;
						}
					}

					if (candidateDataSource != SCENE_DATA_SOURCE_STATIC)
					{
						if (!candidateReflectionOnly && !candidateOneWay && !candidateNoShadow && !candidateAlpha)
						{
							TraceShaderStatAdd(TRACE_STAT_FILTER_UNEXPECTED_COMMITS, 1u);
						}
						rayQuery.CommitNonOpaqueTriangleHit();
						TraceShaderStatAdd(TRACE_STAT_FILTER_CANDIDATE_COMMITS, 1u);
						lastFilteredCandidateInstanceId = candidateInstanceId;
						lastFilteredCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
						continue;
					}
				}
				if (candidateDataSource != SCENE_DATA_SOURCE_STATIC ||
					!spatialAbsenceGateActive || !spatialCandidatePayloadValid)
				{
					rayQuery.CommitNonOpaqueTriangleHit();
					TraceShaderStatAdd(TRACE_STAT_FILTER_CANDIDATE_COMMITS, 1u);
					if (candidateMaterialFiltered)
					{
						lastFilteredCandidateInstanceId = candidateInstanceId;
						lastFilteredCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
					}
					continue;
				}
				const uint candidateVisibilityChunk = ResolveVisibilityChunk(
					candidateInstance,
					candidatePrimitive);
				// FORCE_NON_OPAQUE is instance-wide, while static chunk BLASes can
				// contain primitives attributed to neighboring visibility chunks.
				// Those chunks are fail-open and must not pay the exact footprint
				// predicate. Only certified-negative chunk records can reject.
				if (candidateVisibilityChunk >= spatialCandidateChunkCount)
				{
					rayQuery.CommitNonOpaqueTriangleHit();
					TraceShaderStatAdd(TRACE_STAT_FILTER_CANDIDATE_COMMITS, 1u);
					lastFilteredCandidateInstanceId = candidateInstanceId;
					lastFilteredCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
					lastCandidateInstanceId = candidateInstanceId;
					lastCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
					lastCandidateSpatialOutcome = SPATIAL_PROBE_OUTCOME_DISABLED;
					continue;
				}
				bool candidateChunkCertified = false;
			#if NRI_SPATIAL_ABSENCE_FORMAT == 1
				uint4 candidateTypedChunk = 0u;
				candidateChunkCertified = SpatialAbsenceGpuChunkIsCertified(
					gSpatialAbsenceFastState.typedView,
					candidateVisibilityChunk,
					candidateTypedChunk);
			#else
				const SpatialAbsenceRecord candidateChunkRecord =
					gSpatialAbsenceRecords[candidateVisibilityChunk + 1u];
				candidateChunkCertified =
					(candidateChunkRecord.Flags & SPATIAL_ABSENCE_REQUIRED_CHUNK_FLAGS) ==
						SPATIAL_ABSENCE_REQUIRED_CHUNK_FLAGS;
			#endif
				if (!candidateChunkCertified)
				{
					rayQuery.CommitNonOpaqueTriangleHit();
					TraceShaderStatAdd(TRACE_STAT_FILTER_CANDIDATE_COMMITS, 1u);
					lastFilteredCandidateInstanceId = candidateInstanceId;
					lastFilteredCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
					lastCandidateInstanceId = candidateInstanceId;
					lastCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
					lastCandidateSpatialOutcome = SPATIAL_PROBE_OUTCOME_DISABLED;
					continue;
				}
				const float candidateDistance = rayQuery.CandidateTriangleRayT();
				const float3 candidatePosition = startOrigin + direction * candidateDistance;
				// Static map wall/floor/ceiling primitives already carry the exact
				// owning chunk via ResolveVisibilityChunk, so they can skip the
				// redundant negative-chunk 2D footprint lookup.
				const bool exactNegativeSurfaceMembership =
					(candidateMaterialFlags & MATERIAL_FLAG_SPRITE) == 0u;
				uint candidatePositiveChunk = 0xffffffffu;
				SpatialFootprintProbeDetails candidateFootprint = EmptySpatialFootprintProbeDetails();
#if NRI_SHADER_DIAGNOSTICS
				TraceShaderStatAdd(TRACE_STAT_ABSENCE_CANDIDATE_EVALUATIONS, 1u);
#endif
			#if NRI_SPATIAL_ABSENCE_FORMAT == 1
				const uint candidateSpatialOutcome = EvaluateTypedSpatialAbsenceWithChunk(
					gSpatialAbsenceFastState.typedView,
					candidateVisibilityChunk,
					candidateTypedChunk,
					candidatePosition,
					statsKind,
					true,
					exactNegativeSurfaceMembership,
					false,
					true,
					candidatePositiveChunk,
					candidateFootprint);
			#else
				SpatialAbsenceRecord candidateRawHeader = (SpatialAbsenceRecord)0;
				candidateRawHeader.Payload0 = float4(spatialCandidateCenter, spatialCandidateRadius);
				candidateRawHeader.Payload1.y = spatialActorCandidateRadius;
				const uint candidateSpatialOutcome = EvaluateSpatialAbsence(
					candidateVisibilityChunk,
					candidatePosition,
					statsKind,
					true,
					exactNegativeSurfaceMembership,
					false,
					true,
					true,
					gSpatialAbsenceFastState.recordCount,
					spatialCandidateChunkCount,
					candidateRawHeader,
					candidatePositiveChunk,
					candidateFootprint);
			#endif
				if (candidateSpatialOutcome == SPATIAL_PROBE_OUTCOME_REJECT)
				{
#if NRI_SHADER_DIAGNOSTICS
					TraceShaderStatAdd(TRACE_STAT_ABSENCE_CANDIDATE_REJECTS, 1u);
#endif
					TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
					TraceShaderStatSource(
						TRACE_STAT_REJECT_STATIC,
						TRACE_STAT_REJECT_DYNAMIC,
						TRACE_STAT_REJECT_VOXEL,
						candidateDataSource);
					continue;
				}

				rayQuery.CommitNonOpaqueTriangleHit();
				TraceShaderStatAdd(TRACE_STAT_FILTER_CANDIDATE_COMMITS, 1u);
				lastFilteredCandidateInstanceId = candidateInstanceId;
				lastFilteredCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
				lastCandidateInstanceId = candidateInstanceId;
				lastCandidatePrimitiveQueryIndex = candidatePrimitiveQueryIndex;
				lastCandidateSpatialOutcome = candidateSpatialOutcome;
			}

			if (rayQuery.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
			{
				hasCommittedTriangle = true;
				committedInstanceId = rayQuery.CommittedInstanceID();
				committedPrimitiveQueryIndex = rayQuery.CommittedPrimitiveIndex();
				committedDistance = rayQuery.CommittedRayT();
				committedBarycentrics = rayQuery.CommittedTriangleBarycentrics();
				committedCandidateFiltered =
					committedInstanceId == lastFilteredCandidateInstanceId &&
					committedPrimitiveQueryIndex == lastFilteredCandidatePrimitiveQueryIndex;
				const bool committedCandidateMatches =
					committedInstanceId == lastCandidateInstanceId &&
					committedPrimitiveQueryIndex == lastCandidatePrimitiveQueryIndex;
				// Candidate traversal already evaluated this exact primitive. A
				// fixed-opaque hit is classified cheaply after resolving its
				// primitive visibility chunk; instance metadata alone is not enough
				// because one static occurrence can carry neighboring provenance.
				committedSpatialOutcomeKnown = committedCandidateMatches;
				if (committedCandidateMatches)
				{
					committedSpatialOutcome = lastCandidateSpatialOutcome;
				}
			}
		}
		else
		{
			// Preserve the original fixed-function path for gate-off and targeted
			// probe rays; probe records depend on nearest-hit restart ordering.
			RayQuery<RAY_FLAG_FORCE_OPAQUE> rayQuery;
			rayQuery.TraceRayInline(gWorldTlas, RAY_FLAG_FORCE_OPAQUE, traceMask, ray);
			while (rayQuery.Proceed()) {}
			if (rayQuery.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
			{
				hasCommittedTriangle = true;
				committedInstanceId = rayQuery.CommittedInstanceID();
				committedPrimitiveQueryIndex = rayQuery.CommittedPrimitiveIndex();
				committedDistance = rayQuery.CommittedRayT();
				committedBarycentrics = rayQuery.CommittedTriangleBarycentrics();
			}
		}

		if (!hasCommittedTriangle)
		{
			TraceShaderStatAdd(TRACE_STAT_MISS, 1u);
#if NRI_SHADER_DIAGNOSTICS
			TraceShaderProfileRecordRestartDistribution(statsKind, skipCount);
#endif
			return false;
		}
		TraceShaderStatAdd(TRACE_STAT_COMMITTED, 1u);
		TracePerfAuditRayAdd(statsKind, 1u);

		TraceShaderStatInstance(TRACE_STAT_INSTANCE_COMMITTED_BASE, TRACE_STAT_INSTANCE_COMMITTED_OVERFLOW, committedInstanceId);
		TraceShaderStatInstanceKind(statsKind, committedInstanceId);
		const SceneInstanceData instanceData = GetSceneInstanceData(committedInstanceId);
		const uint instanceDataSource = GetSceneInstanceDataSource(instanceData);
		const uint primitiveIndex = ResolvePrimitiveIndex(instanceData, committedPrimitiveQueryIndex);
		const PrimitiveData primitive = GetPrimitiveData(instanceDataSource, primitiveIndex);
		const uint materialIndex = ResolvePrimitiveMaterialIndex(instanceData, primitive);
		const bool reflectionOnlyPrimitive = IsReflectionOnlyPrimitive(primitive);
		if (!committedCandidateFiltered && RejectScenePrimitiveWorkload(primitive.flags, traceMask, allowReflectionOnlySurfaces))
		{
			TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
			TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
			TraceShaderStatAdd(TRACE_STAT_REJECT_REFLECTION, 1u);
			TracePerfAuditRayAdd(statsKind, 6u);
			TraceShaderStatSource(TRACE_STAT_REJECT_STATIC, TRACE_STAT_REJECT_DYNAMIC, TRACE_STAT_REJECT_VOXEL, instanceDataSource);
			accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
			useAcceptFirstHit = false;
			TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
			TracePerfAuditRayAdd(statsKind, 3u);
			continue;
		}

		// Persistent actors carry their physical owner chunk for the independent
		// 360 actor-occurrence gate below. They remain fail-open for the ordinary
		// per-view visible-chunk gate so off-screen/occluded actor residency and
		// indirect transport retain their original behavior.
		const bool actorSpatialOwner = instanceDataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL ||
			(primitive.flags & PRIMITIVE_FLAG_ACTOR_SPRITE_FALLBACK) != 0u;
		if (!committedCandidateFiltered && gateVisibleChunks && !actorSpatialOwner &&
			!reflectionOnlyPrimitive && !IsVisibleChunk(ResolveVisibilityChunk(instanceData, primitive)))
		{
			TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
			TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
			TraceShaderStatAdd(TRACE_STAT_REJECT_VISIBLE, 1u);
			TracePerfAuditRayAdd(statsKind, 6u);
			TraceShaderStatSource(TRACE_STAT_REJECT_STATIC, TRACE_STAT_REJECT_DYNAMIC, TRACE_STAT_REJECT_VOXEL, instanceDataSource);
			accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
			useAcceptFirstHit = false;
			TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
			TracePerfAuditRayAdd(statsKind, 3u);
			continue;
		}

		const float3 committedPosition = startOrigin + direction * committedDistance;
		const uint visibilityChunk = ResolveVisibilityChunk(instanceData, primitive);
		if (spatialActorGateActive && !spatialProbeRay && spatialCandidatePayloadValid &&
			actorSpatialOwner &&
			visibilityChunk < spatialCandidateChunkCount && all(isfinite(committedPosition)))
		{
			const float3 actorGateOffset = committedPosition - spatialCandidateCenter;
			const float actorGateRadius = spatialActorCandidateRadius;
			if (dot(actorGateOffset, actorGateOffset) <= actorGateRadius * actorGateRadius)
			{
				bool ownerChunkReached = false;
			#if NRI_SPATIAL_ABSENCE_FORMAT == 1
				ownerChunkReached = SpatialAbsenceGpuChunkWasReached(
					gSpatialAbsenceFastState.typedView,
					visibilityChunk);
			#else
				const SpatialAbsenceRecord ownerChunkRecord =
					gSpatialAbsenceRecords[visibilityChunk + 1u];
				const uint requiredReachedFlags = SPATIAL_ABSENCE_REQUIRED_HEADER_FLAGS |
					SPATIAL_ABSENCE_FLAG_REACHED;
				ownerChunkReached =
					(ownerChunkRecord.Flags & requiredReachedFlags) == requiredReachedFlags;
			#endif
				if (!ownerChunkReached)
				{
					TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
					TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
#if NRI_SHADER_DIAGNOSTICS
					TraceShaderStatAdd(TRACE_STAT_ABSENCE_ACTOR_RESTARTS, 1u);
#endif
					TraceShaderStatAdd(TRACE_STAT_ACTOR_CENSUS_REJECT, 1u);
					TraceShaderStatAdd(TRACE_STAT_REJECT_VOXEL, 1u);
					if (statsKind == TRACE_STATS_KIND_PRIMARY)
					{
						traversalTemporalFlags |= HIT_TEMPORAL_FLAG_ACTOR_CENSUS_REJECTED;
					}
					accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
			useAcceptFirstHit = false;
					TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
					TracePerfAuditRayAdd(statsKind, 3u);
					continue;
				}
			}
		}
		#if NRI_SPATIAL_ABSENCE_FORMAT == 1
		uint4 committedTypedChunk = 0u;
		#endif
		if (!committedSpatialOutcomeKnown && spatialAbsenceGateActive && !spatialProbeRay &&
			spatialCandidatePayloadValid && instanceDataSource == SCENE_DATA_SOURCE_STATIC)
		{
			bool certifiedNegativeChunk = false;
			if (visibilityChunk < spatialCandidateChunkCount)
			{
			#if NRI_SPATIAL_ABSENCE_FORMAT == 1
				certifiedNegativeChunk = SpatialAbsenceGpuChunkIsCertified(
					gSpatialAbsenceFastState.typedView,
					visibilityChunk,
					committedTypedChunk);
			#else
				const SpatialAbsenceRecord visibilityChunkRecord =
					gSpatialAbsenceRecords[visibilityChunk + 1u];
				certifiedNegativeChunk =
					(visibilityChunkRecord.Flags & SPATIAL_ABSENCE_REQUIRED_CHUNK_FLAGS) ==
						SPATIAL_ABSENCE_REQUIRED_CHUNK_FLAGS;
			#endif
			}
			// Most fixed-opaque hits are ordinary positive or unrelated chunks.
			// Avoid the full exact predicate for them, but retain a fail-open
			// fallback if primitive provenance exposes a negative chunk missed by
			// instance-wide CPU candidate marking.
			if (!certifiedNegativeChunk)
			{
				committedSpatialOutcomeKnown = true;
				committedSpatialOutcome = SPATIAL_PROBE_OUTCOME_DISABLED;
			}
		}
#if NRI_SHADER_DIAGNOSTICS
		// Target-pixel actor characterization must see the separately instanced
		// persistent voxel before a future locality filter rejects it.  Static
		// candidates retain the exact expected-chunk selector.
		const bool probeCandidate = spatialProbeRay &&
			(visibilityChunk == probeExpectedChunk ||
			 actorSpatialOwner);
#else
		const bool probeCandidate = false;
#endif
		uint spatialOutcome = committedSpatialOutcome;
		uint matchedPositiveChunk = 0xffffffffu;
		uint spatialCandidateMaterialFlags = 0xffffffffu;
		SpatialFootprintProbeDetails footprintProbeDetails = EmptySpatialFootprintProbeDetails();
		if (!committedSpatialOutcomeKnown && instanceDataSource == SCENE_DATA_SOURCE_STATIC &&
			(spatialAbsenceGateActive || probeCandidate))
		{
			spatialCandidateMaterialFlags = GetMaterialData(materialIndex, instanceDataSource).flags;
			const bool exactNegativeSurfaceMembership =
				(spatialCandidateMaterialFlags & (MATERIAL_FLAG_FLAT | MATERIAL_FLAG_SPRITE)) == 0u;
#if NRI_SHADER_DIAGNOSTICS
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_FALLBACK_EVALUATIONS, 1u);
#endif
		#if NRI_SPATIAL_ABSENCE_FORMAT == 1
			if (!probeCandidate && spatialCandidatePayloadValid)
			{
				spatialOutcome = EvaluateTypedSpatialAbsenceWithChunk(
					gSpatialAbsenceFastState.typedView,
					visibilityChunk,
					committedTypedChunk,
					committedPosition,
					statsKind,
					true,
					exactNegativeSurfaceMembership,
					false,
					true,
					matchedPositiveChunk,
					footprintProbeDetails);
			}
			else
		#endif
			{
				spatialOutcome = EvaluateSpatialAbsence(
					visibilityChunk,
					committedPosition,
					statsKind,
					true,
					exactNegativeSurfaceMembership,
					probeCandidate,
					false,
					false,
					0u,
					0u,
					(SpatialAbsenceRecord)0,
					matchedPositiveChunk,
					footprintProbeDetails);
			}
		}
#if NRI_SHADER_DIAGNOSTICS
		if (probeCandidate)
		{
			uint candidateRecordBase = 0u;
			if (RecordSpatialAbsenceProbeCandidate(
				statsKind,
				spatialOutcome,
				instanceDataSource,
				committedInstanceId,
				primitiveIndex,
				visibilityChunk,
				committedPosition,
				matchedPositiveChunk,
				footprintProbeDetails,
				spatialCandidateMaterialFlags,
				candidateRecordBase))
			{
				spatialProbeOwnsRecord = true;
				spatialProbeRecordBase = candidateRecordBase;
			}
		}
#endif
		if (spatialAbsenceGateActive && spatialOutcome == SPATIAL_PROBE_OUTCOME_REJECT)
		{
#if NRI_SHADER_DIAGNOSTICS
			TraceShaderStatAdd(TRACE_STAT_ABSENCE_STATIC_RESTARTS, 1u);
#endif
			TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
			TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
			TraceShaderStatSource(TRACE_STAT_REJECT_STATIC, TRACE_STAT_REJECT_DYNAMIC, TRACE_STAT_REJECT_VOXEL, instanceDataSource);
			accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
			useAcceptFirstHit = false;
			TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
			TracePerfAuditRayAdd(statsKind, 3u);
			continue;
		}

		if (gateVisibleChunks && ShouldRejectHiddenStaticFlat(materialIndex, instanceDataSource, primitive))
		{
			TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
			TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
			TraceShaderStatAdd(TRACE_STAT_REJECT_HIDDEN_FLAT, 1u);
			TracePerfAuditRayAdd(statsKind, 6u);
			TraceShaderStatSource(TRACE_STAT_REJECT_STATIC, TRACE_STAT_REJECT_DYNAMIC, TRACE_STAT_REJECT_VOXEL, instanceDataSource);
			accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
			useAcceptFirstHit = false;
			TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
			TracePerfAuditRayAdd(statsKind, 3u);
			continue;
		}

		if (!committedCandidateFiltered)
		{
			const MaterialData committedMaterial = GetMaterialData(materialIndex, instanceDataSource);
			if ((committedMaterial.flags & MATERIAL_FLAG_ONE_WAY) != 0)
			{
				const float3 geometricNormal = TransformSceneInstanceNormal(instanceData, primitive.normal, false);
				if (dot(normalize(geometricNormal), direction) > 0.0)
				{
					TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
					TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
					TraceShaderStatAdd(TRACE_STAT_REJECT_ONEWAY, 1u);
					TracePerfAuditRayAdd(statsKind, 6u);
					TraceShaderStatSource(TRACE_STAT_REJECT_STATIC, TRACE_STAT_REJECT_DYNAMIC, TRACE_STAT_REJECT_VOXEL, instanceDataSource);
					accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
					useAcceptFirstHit = false;
					TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
					TracePerfAuditRayAdd(statsKind, 3u);
					continue;
				}
			}

			// Shadow visibility only needs to know that this committed material does
			// not block light. Reject it before barycentric/UV and alpha-sample work.
			if (ignoreNoShadowCast && !MaterialCastsShadow(committedMaterial))
			{
				TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
				TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
				TraceShaderStatAdd(TRACE_STAT_REJECT_NO_SHADOW, 1u);
				TracePerfAuditRayAdd(statsKind, 4u);
				TraceShaderStatSource(TRACE_STAT_REJECT_STATIC, TRACE_STAT_REJECT_DYNAMIC, TRACE_STAT_REJECT_VOXEL, instanceDataSource);
				accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
				useAcceptFirstHit = false;
				TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
				TracePerfAuditRayAdd(statsKind, 3u);
				continue;
			}

			const bool committedNeedsAlpha =
				(committedMaterial.flags & (MATERIAL_FLAG_ALPHA_CLIP | MATERIAL_FLAG_TRANSLUCENT_EFFECT)) != 0u ||
				((committedMaterial.flags & MATERIAL_FLAG_INDEXED) == 0u && committedMaterial.alpha < 0.999);
			if (committedNeedsAlpha)
			{
				const float2 alphaBary = committedBarycentrics;
				const float3 alphaWeights = float3(1.0 - alphaBary.x - alphaBary.y, alphaBary.x, alphaBary.y);
				const float2 alphaUv = primitive.uv0 * alphaWeights.x + primitive.uv1 * alphaWeights.y + primitive.uv2 * alphaWeights.z;
				if (IsTransparentSurfaceSampleWithMaterial(committedMaterial, alphaUv))
				{
					TraceShaderStatAdd(TRACE_STAT_FILTER_SKIPS, 1u);
					TraceShaderStatMax(TRACE_STAT_MAX_SKIP, skipCount + 1u);
					TraceShaderStatAdd(TRACE_STAT_REJECT_TRANSPARENT, 1u);
					TracePerfAuditRayAdd(statsKind, 5u);
					TraceShaderStatSource(TRACE_STAT_REJECT_STATIC, TRACE_STAT_REJECT_DYNAMIC, TRACE_STAT_REJECT_VOXEL, instanceDataSource);
					accumulatedDistance = useAcceptFirstHit ? 0.0 : committedDistance;
					useAcceptFirstHit = false;
					TraceShaderStatAdd(TRACE_STAT_FILTER_POSTCOMMIT_RESTARTS, 1u);
					TracePerfAuditRayAdd(statsKind, 3u);
					continue;
				}
			}
		}

		if (visibilityOnly)
		{
			hitData.hit = true;
			TraceShaderStatSource(TRACE_STAT_ACCEPT_STATIC, TRACE_STAT_ACCEPT_DYNAMIC, TRACE_STAT_ACCEPT_VOXEL, instanceDataSource);
			TracePerfAuditRayAdd(statsKind, 2u);
			TraceShaderStatInstance(TRACE_STAT_INSTANCE_ACCEPTED_BASE, TRACE_STAT_INSTANCE_ACCEPTED_OVERFLOW, committedInstanceId);
#if NRI_SHADER_DIAGNOSTICS
			TraceShaderProfileRecordRestartDistribution(statsKind, skipCount);
#endif
			return true;
		}

		const float2 bary = committedBarycentrics;
		const float3 weights = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
		const float2 uv = primitive.uv0 * weights.x + primitive.uv1 * weights.y + primitive.uv2 * weights.z;

		const float hitDistance = committedDistance;
		hitData.hit = true;
		hitData.dataSource = instanceDataSource;
		hitData.primitiveIndex = primitiveIndex;
		hitData.portalIndex = primitive.portalIndex;
		hitData.instanceId = committedInstanceId;
		hitData.barycentrics = bary;
		hitData.distance = hitDistance;
		hitData.position = startOrigin + direction * hitDistance;
		hitData.uv = uv;
		hitData.normal = TransformSceneInstanceNormal(instanceData, ResolveHitNormal(materialIndex, instanceDataSource, primitiveIndex, primitive, uv, weights), false);
		hitData.materialIndex = materialIndex;
#if NRI_SHADER_DIAGNOSTICS
		if (spatialProbeOwnsRecord)
		{
			RecordSpatialAbsenceProbeFinal(
				spatialProbeRecordBase,
				instanceDataSource,
				committedInstanceId,
				primitiveIndex,
				visibilityChunk,
				committedPosition);
		}
#endif
		TraceShaderStatSource(TRACE_STAT_ACCEPT_STATIC, TRACE_STAT_ACCEPT_DYNAMIC, TRACE_STAT_ACCEPT_VOXEL, instanceDataSource);
		TracePerfAuditRayAdd(statsKind, 2u);
		TraceShaderStatInstance(TRACE_STAT_INSTANCE_ACCEPTED_BASE, TRACE_STAT_INSTANCE_ACCEPTED_OVERFLOW, committedInstanceId);
#if NRI_SHADER_DIAGNOSTICS
		TraceShaderProfileRecordRestartDistribution(statsKind, skipCount);
#endif
		return true;
	}

	TraceShaderStatAdd(TRACE_STAT_SKIP_LIMIT, 1u);
#if NRI_SHADER_DIAGNOSTICS
	TraceShaderProfileRecordRestartDistribution(statsKind, TRACE_FILTER_SKIP_LIMIT);
#endif
	skipLimitReached = true;
	return false;
}

bool TraceClosestSurface(float3 startOrigin, float3 direction, float maxDistance, uint traceMask, bool gateVisibleChunks, bool gateSpatialAbsence, bool ignoreNoShadowCast, bool allowReflectionOnlySurfaces, uint statsKind, bool forceSpatialProbeRay, bool visibilityOnly, inout uint traversalTemporalFlags, out HitData hitData)
{
#if NRI_SHADER_DIAGNOSTICS && NRI_FILTER_COMPARATOR
	const bool compareRoutes =
		(gTraceConstants.ReservedTrace1 & NRI_TRACE_AUX_FILTER_COMPARE) != 0u;
	if (compareRoutes && forceSpatialProbeRay)
	{
		TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_EXCLUDED_PROBE, 1u);
	}
	else if (compareRoutes)
	{
		TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_TOTAL, 1u);
		uint legacyTemporalFlags = traversalTemporalFlags;
		uint candidateTemporalFlags = traversalTemporalFlags;
		HitData legacyHit = MakeEmptyHitData();
		HitData candidateHit = MakeEmptyHitData();
		bool legacySkipLimit = false;
		bool candidateSkipLimit = false;
		const bool legacyResult = TraceClosestSurfaceRoute(
			startOrigin, direction, maxDistance, traceMask, gateVisibleChunks,
			gateSpatialAbsence, ignoreNoShadowCast, allowReflectionOnlySurfaces,
			statsKind, false, true, false, legacyTemporalFlags, legacyHit, legacySkipLimit);
		const bool candidateResult = TraceClosestSurfaceRoute(
			startOrigin, direction, maxDistance, traceMask, gateVisibleChunks,
			gateSpatialAbsence, ignoreNoShadowCast, allowReflectionOnlySurfaces,
			statsKind, false, false, false, candidateTemporalFlags, candidateHit, candidateSkipLimit);

		bool mismatch = false;
		if (legacyResult != candidateResult)
		{
			TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_HIT_MISS, 1u);
			mismatch = true;
		}
		if (legacyResult && candidateResult)
		{
			if (legacyHit.dataSource != candidateHit.dataSource ||
				legacyHit.primitiveIndex != candidateHit.primitiveIndex ||
				legacyHit.instanceId != candidateHit.instanceId ||
				legacyHit.materialIndex != candidateHit.materialIndex)
			{
				TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_IDENTITY, 1u);
				mismatch = true;
			}
			if (asuint(legacyHit.distance) != asuint(candidateHit.distance) ||
				any(asuint(legacyHit.barycentrics) != asuint(candidateHit.barycentrics)))
			{
				TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_DISTANCE, 1u);
				mismatch = true;
			}
			if (any(asuint(legacyHit.position) != asuint(candidateHit.position)) ||
				any(asuint(legacyHit.normal) != asuint(candidateHit.normal)) ||
				any(asuint(legacyHit.uv) != asuint(candidateHit.uv)))
			{
				TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_SURFACE, 1u);
				mismatch = true;
			}
			uint legacyPortalClass = PORTAL_TRAVERSAL_CLASS_NONE;
			uint candidatePortalClass = PORTAL_TRAVERSAL_CLASS_NONE;
			if (legacyHit.portalIndex != 0xffffffffu)
			{
				legacyPortalClass = GetPortalData(legacyHit.portalIndex).traversalClass;
			}
			if (candidateHit.portalIndex != 0xffffffffu)
			{
				candidatePortalClass = GetPortalData(candidateHit.portalIndex).traversalClass;
			}
			if (legacyHit.portalIndex != candidateHit.portalIndex ||
				legacyPortalClass != candidatePortalClass)
			{
				TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_PORTAL, 1u);
				mismatch = true;
			}
		}
		if (legacyTemporalFlags != candidateTemporalFlags)
		{
			TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_TEMPORAL, 1u);
			mismatch = true;
		}
		if (legacySkipLimit != candidateSkipLimit)
		{
			TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_SKIP_LIMIT, 1u);
			mismatch = true;
		}
		if (!mismatch)
		{
			TraceShaderStatAdd(TRACE_STAT_FILTER_COMPARE_MATCH, 1u);
		}

		// The diagnostic oracle is deliberately non-invasive: downstream portal
		// continuation and temporal consumers observe the legacy route.
		traversalTemporalFlags = legacyTemporalFlags;
		hitData = legacyHit;
		return legacyResult;
	}
#endif
	bool skipLimitReached = false;
	return TraceClosestSurfaceRoute(
		startOrigin, direction, maxDistance, traceMask, gateVisibleChunks,
		gateSpatialAbsence, ignoreNoShadowCast, allowReflectionOnlySurfaces,
		statsKind, forceSpatialProbeRay, false, visibilityOnly, traversalTemporalFlags, hitData,
		skipLimitReached);
}

bool TraceClosestSurface(float3 startOrigin, float3 direction, float maxDistance, uint traceMask, bool gateVisibleChunks, bool gateSpatialAbsence, bool ignoreNoShadowCast, bool allowReflectionOnlySurfaces, uint statsKind, bool forceSpatialProbeRay, inout uint traversalTemporalFlags, out HitData hitData)
{
	return TraceClosestSurface(
		startOrigin, direction, maxDistance, traceMask, gateVisibleChunks,
		gateSpatialAbsence, ignoreNoShadowCast, allowReflectionOnlySurfaces,
		statsKind, forceSpatialProbeRay, false, traversalTemporalFlags, hitData);
}

bool TraceScenePath(float3 startOrigin, float3 startDirection, float maxDistance, uint traceMask, uint mirrorBudget, uint portalBudget, bool gateVisibleChunks, bool gateSpatialAbsence, bool ignoreNoShadowCast, bool allowReflectionOnlySurfaces, uint statsKind, bool forceSpatialProbeRay, bool visibilityOnly, out HitData hitData, out float3 exitDirection)
{
	hitData = MakeEmptyHitData();
	exitDirection = startDirection;
	float3 origin = startOrigin;
	float3 direction = startDirection;
	float remainingDistance = maxDistance;
	uint traversalTemporalFlags = 0u;
#if defined(NRI_INDIRECT_RADIANCE_CACHE)
	uint pathFlags = 0u;
#endif
	const bool directVisibilityOnly = visibilityOnly && mirrorBudget == 0u &&
		(gTraceConstants.PortalCount == 0u || portalBudget == 0u);

	[loop]
	for (uint continuationStep = 0u; continuationStep < 32u; ++continuationStep)
	{
		if (!TraceClosestSurface(origin, direction, remainingDistance, traceMask, gateVisibleChunks, gateSpatialAbsence, ignoreNoShadowCast, allowReflectionOnlySurfaces, statsKind, forceSpatialProbeRay, directVisibilityOnly, traversalTemporalFlags, hitData))
		{
			hitData.temporalFlags = traversalTemporalFlags;
			exitDirection = direction;
			return false;
		}
		if (directVisibilityOnly)
		{
			hitData.temporalFlags = traversalTemporalFlags;
			exitDirection = direction;
			return true;
		}

		PortalData portalData = (PortalData)0;
		const bool hasPortalData = ResolvePortalHit(hitData, portalData);
		const bool reflectivePortal = hasPortalData && portalData.traversalClass == PORTAL_TRAVERSAL_CLASS_REFLECTIVE;
		const bool transferPortal = hasPortalData && portalData.traversalClass == PORTAL_TRAVERSAL_CLASS_SPACE_TRANSFER;

		if (reflectivePortal && mirrorBudget > 0u)
		{
#if NRI_SHADER_DIAGNOSTICS
			TraceShaderProfileRecordMirrorContinuation(statsKind);
#endif
#if defined(NRI_INDIRECT_RADIANCE_CACHE)
			pathFlags |= HIT_PATH_FLAG_REFLECTION;
#endif
			remainingDistance = max(remainingDistance - hitData.distance, 0.0);
			origin = hitData.position + hitData.normal * 0.05;
			direction = reflect(direction, hitData.normal);
			exitDirection = direction;
			allowReflectionOnlySurfaces = true;
			traceMask = NRI_TLAS_MASK_REFLECTION;
			gateVisibleChunks = false;
			gateSpatialAbsence = false;
			mirrorBudget--;
			continue;
		}

		if (transferPortal && portalBudget > 0u)
		{
#if NRI_SHADER_DIAGNOSTICS
			TraceShaderProfileRecordPortalContinuation(statsKind);
#endif
#if defined(NRI_INDIRECT_RADIANCE_CACHE)
			pathFlags |= HIT_PATH_FLAG_SPACE_TRANSFER;
#endif
			remainingDistance = max(remainingDistance - hitData.distance, 0.0);
			origin = hitData.position + direction * 0.05 + portalData.delta;
			exitDirection = direction;
			if ((traceMask & NRI_TLAS_MASK_MAIN) != 0u)
			{
				traceMask = NRI_TLAS_MASK_UNGATED_MAIN;
			}
			gateVisibleChunks = false;
			gateSpatialAbsence = false;
			portalBudget--;
			continue;
		}

#if defined(NRI_INDIRECT_RADIANCE_CACHE)
		hitData.pathFlags = pathFlags;
#endif
		hitData.temporalFlags = traversalTemporalFlags;
		exitDirection = direction;
		return true;
	}

	exitDirection = direction;
	hitData.temporalFlags = traversalTemporalFlags;
#if NRI_SHADER_DIAGNOSTICS
	TraceShaderProfileRecordContinuationLimit(statsKind);
#endif
	return false;
}

bool TraceScenePath(float3 startOrigin, float3 startDirection, float maxDistance, uint traceMask, uint mirrorBudget, uint portalBudget, bool gateVisibleChunks, bool gateSpatialAbsence, bool ignoreNoShadowCast, bool allowReflectionOnlySurfaces, uint statsKind, bool forceSpatialProbeRay, out HitData hitData, out float3 exitDirection)
{
	return TraceScenePath(startOrigin, startDirection, maxDistance, traceMask, mirrorBudget, portalBudget, gateVisibleChunks, gateSpatialAbsence, ignoreNoShadowCast, allowReflectionOnlySurfaces, statsKind, forceSpatialProbeRay, false, hitData, exitDirection);
}

bool TraceScenePath(float3 startOrigin, float3 startDirection, float maxDistance, uint mirrorBudget, uint portalBudget, out HitData hitData, out float3 exitDirection)
{
	return TraceScenePath(startOrigin, startDirection, maxDistance, NRI_TLAS_MASK_UNGATED_MAIN, mirrorBudget, portalBudget, false, true, false, false, TRACE_STATS_KIND_UNGATED, false, hitData, exitDirection);
}

HitData TracePrimary(float3 origin, float3 direction, bool gateVisibleChunks, bool forceSpatialProbeRay, out float3 exitDirection)
{
	HitData hitData = MakeEmptyHitData();
	const uint mirrorBudget = max(1u, (gTraceConstants.BounceCounts >> 4u) & 0xfu);
	const uint primaryTraceMask = gateVisibleChunks ? NRI_TLAS_MASK_MAIN : NRI_TLAS_MASK_UNGATED_MAIN;
	TraceScenePath(origin, direction, 100000.0, primaryTraceMask, mirrorBudget, GetPortalTraversalDepth(), gateVisibleChunks, true, false, false, TRACE_STATS_KIND_PRIMARY, forceSpatialProbeRay, hitData, exitDirection);
	return hitData;
}

HitData TracePrimary(float3 origin, float3 direction, bool gateVisibleChunks, out float3 exitDirection)
{
	return TracePrimary(origin, direction, gateVisibleChunks, false, exitDirection);
}

HitData TracePrimary(float3 origin, float3 direction, out float3 exitDirection)
{
	return TracePrimary(origin, direction, ShouldGatePrimaryVisibleChunks(), false, exitDirection);
}

HitData TracePlainMirrorReplacement(float3 origin, float3 direction, out float3 exitDirection)
{
	HitData hitData = MakeEmptyHitData();
	const uint mirrorBudget = max(1u, (gTraceConstants.BounceCounts >> 4u) & 0xfu);
	TraceScenePath(origin, direction, 100000.0, NRI_TLAS_MASK_REFLECTION, mirrorBudget, GetPortalTraversalDepth(), false, false, false, true, TRACE_STATS_KIND_UNGATED, false, hitData, exitDirection);
	return hitData;
}

HitData TraceIndirectUngated(float3 origin, float3 direction, out float3 exitDirection)
{
	HitData hitData = MakeEmptyHitData();
	const uint mirrorBudget = max(1u, (gTraceConstants.BounceCounts >> 4u) & 0xfu);
	TraceScenePath(origin, direction, 100000.0, NRI_TLAS_MASK_GI, mirrorBudget, GetPortalTraversalDepth(), false, true, false, false, TRACE_STATS_KIND_UNGATED, false, hitData, exitDirection);
	return hitData;
}

HitData TraceReflectionUngated(float3 origin, float3 direction, out float3 exitDirection)
{
	HitData hitData = MakeEmptyHitData();
	const uint mirrorBudget = max(1u, (gTraceConstants.BounceCounts >> 4u) & 0xfu);
	TraceScenePath(origin, direction, 100000.0, NRI_TLAS_MASK_REFLECTION, mirrorBudget, GetPortalTraversalDepth(), false, true, false, true, TRACE_STATS_KIND_UNGATED, false, hitData, exitDirection);
	return hitData;
}

HitData TracePrimary(float3 origin, float3 direction)
{
	float3 exitDirection = direction;
	return TracePrimary(origin, direction, exitDirection);
}

float ComputeSunShadow(float3 position, float3 normal, float3 lightDirection, out float shadowHitDistance, bool forceSpatialProbeRay)
{
	TraceShaderStatAdd(TRACE_STAT_SUN_SHADOW_CALLS, 1u);
	HitData shadowHit = MakeEmptyHitData();
	float3 ignoredDirection = lightDirection;
	const bool blocked = TraceScenePath(position + normal * 0.05, lightDirection, 100000.0, NRI_TLAS_MASK_SHADOW, 0u, GetPortalTraversalDepth(), false, true, true, false, TRACE_STATS_KIND_SUN, forceSpatialProbeRay, shadowHit, ignoredDirection);
	shadowHitDistance = blocked ? shadowHit.distance : NRD_FP16_MAX;
	return blocked ? 0.0 : 1.0;
}

float ComputeSunShadow(float3 position, float3 normal, float3 lightDirection, out float shadowHitDistance)
{
	return ComputeSunShadow(position, normal, lightDirection, shadowHitDistance, false);
}

float ComputeSunShadow(float3 position, float3 normal, float3 lightDirection)
{
	TraceShaderStatAdd(TRACE_STAT_SUN_SHADOW_CALLS, 1u);
	HitData shadowHit = MakeEmptyHitData();
	float3 ignoredDirection = lightDirection;
	const bool blocked = TraceScenePath(position + normal * 0.05, lightDirection, 100000.0, NRI_TLAS_MASK_SHADOW, 0u, GetPortalTraversalDepth(), false, true, true, false, TRACE_STATS_KIND_SUN, false, true, shadowHit, ignoredDirection);
	return blocked ? 0.0 : 1.0;
}

float ComputePointLightShadowTagged(float3 position, float3 normal, float3 lightDirection, float lightDistance, uint statsKind, bool forceSpatialProbeRay)
{
	if (lightDistance <= 0.051)
	{
		return 1.0;
	}

	TraceShaderStatAdd(TRACE_STAT_POINT_SHADOW_CALLS, 1u);
	HitData shadowHit = MakeEmptyHitData();
	float3 ignoredDirection = lightDirection;
	const float maxDistance = max(lightDistance - 0.05, 0.001);
	const bool blocked = TraceScenePath(position + normal * 0.05, lightDirection, maxDistance, NRI_TLAS_MASK_SHADOW, 0u, GetPortalTraversalDepth(), false, true, true, false, statsKind, forceSpatialProbeRay, true, shadowHit, ignoredDirection);
	return blocked ? 0.0 : 1.0;
}

float ComputePointLightShadow(float3 position, float3 normal, float3 lightDirection, float lightDistance)
{
	return ComputePointLightShadowTagged(position, normal, lightDirection, lightDistance, TRACE_STATS_KIND_POINT, false);
}

float ComputePointLightShadow(float3 position, float3 normal, float3 lightDirection, float lightDistance, bool forceSpatialProbeRay)
{
	return ComputePointLightShadowTagged(position, normal, lightDirection, lightDistance, TRACE_STATS_KIND_POINT, forceSpatialProbeRay);
}

bool TraceClosestSurface(float3 startOrigin, float3 direction, float maxDistance, out HitData hitData)
{
	uint traversalTemporalFlags = 0u;
	return TraceClosestSurface(startOrigin, direction, maxDistance, NRI_TLAS_MASK_UNGATED_MAIN, false, true, false, false, TRACE_STATS_KIND_UNGATED, false, traversalTemporalFlags, hitData);
}

float ComputeFastPointLightShadow(float3 position, float3 normal, float3 lightDirection, float lightDistance, bool forceSpatialProbeRay)
{
	if (lightDistance <= 0.051)
	{
		return 1.0;
	}

	TraceShaderStatAdd(TRACE_STAT_FAST_EMISSIVE_SHADOW_CALLS, 1u);
	HitData shadowHit = MakeEmptyHitData();
	uint traversalTemporalFlags = 0u;
	const float maxDistance = max(lightDistance - 0.05, 0.001);
	const bool blocked = TraceClosestSurface(position + normal * 0.05, lightDirection, maxDistance, NRI_TLAS_MASK_SHADOW, false, true, true, false, TRACE_STATS_KIND_FAST_EMISSIVE, forceSpatialProbeRay, true, traversalTemporalFlags, shadowHit);
	return blocked ? 0.0 : 1.0;
}

float ComputeFastPointLightShadow(float3 position, float3 normal, float3 lightDirection, float lightDistance)
{
	return ComputeFastPointLightShadow(position, normal, lightDirection, lightDistance, false);
}

float3 GetMissColor(float3 direction)
{
	return gSkyTexture.SampleLevel(gLinearClamp, normalize(direction), 0.0).rgb;
}

#endif
