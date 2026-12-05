#ifndef RAZE_NRI_SCENE_SHADOW_CONTRACTS_HLSLI
#define RAZE_NRI_SCENE_SHADOW_CONTRACTS_HLSLI

#define NRI_TLAS_MASK_MAIN 0x01u
#define NRI_TLAS_MASK_SHADOW 0x02u
#define NRI_TLAS_MASK_REFLECTION 0x04u
#define NRI_TLAS_MASK_GI 0x08u
#define NRI_TLAS_MASK_EMISSIVE 0x10u
#define NRI_TLAS_MASK_DEBUG 0x20u
#define NRI_TLAS_MASK_UNGATED_MAIN 0x40u
#define NRI_TLAS_MASK_TRANSLUCENT_EFFECT 0x80u
#define NRI_TLAS_MASK_ALL_WORKLOADS 0x7Fu

#define MATERIAL_FLAG_INDEXED 1
#define MATERIAL_FLAG_FULLBRIGHT 2
#define MATERIAL_FLAG_FLAT 4
#define MATERIAL_FLAG_SPRITE 8
#define MATERIAL_FLAG_MIRROR 16
#define MATERIAL_FLAG_SKY 32
#define MATERIAL_FLAG_PORTAL 64
#define MATERIAL_FLAG_ONE_WAY 128
#define MATERIAL_FLAG_ALPHA_CLIP 256
#define MATERIAL_FLAG_FACING_BILLBOARD 512
#define MATERIAL_FLAG_POINT_SAMPLED 1024
#define MATERIAL_FLAG_PLAIN_MIRROR 2048
#define MATERIAL_FLAG_TINT_EMISSION 4096
#define MATERIAL_FLAG_TRANSLUCENT_EFFECT 8192
#define MATERIAL_FLAG_TRANSLUCENT_VOXEL_PALETTE_ROWS 16384
#define PRIMITIVE_FLAG_REFLECTION_ONLY 65536u
#define PRIMITIVE_FLAG_ACTOR_SPRITE_FALLBACK 131072u
#define PRIMITIVE_FLAG_ACTOR_SPRITE_PRIMARY_HIDDEN 262144u

#define MATERIAL_LIGHTING_FLAG_NO_SHADOW_RECEIVE 32
#define MATERIAL_LIGHTING_FLAG_NO_SHADOW_CAST 64
#define MATERIAL_LIGHTING_FLAG_SMOKE_FOREGROUND 128

struct PrimitiveData
{
	uint3 indices;
	uint materialIndex;
	float2 uv0;
	float2 uv1;
	float2 uv2;
	float3 normal;
	uint flags;
	uint portalIndex;
	uint reserved0;
	uint2 smoothNormals;
	uint2 temporalSurfaceId;
	uint temporalGeneration;
	uint temporalFlags;
};

struct MaterialData
{
	// Candidate-filter hot prefix (bytes 0..23).
	uint flags;
	uint lightingFlags;
	float alpha;
	uint textureIndex;
	uint paletteIndex;
	uint sectorIndex;

	// Surface shading and material response fields (bytes 24..91).
	uint materialClass;
	float lightLevel;
	float roughnessHint;
	float metalnessHint;
	uint normalTextureIndex;
	uint metallicTextureIndex;
	uint roughnessTextureIndex;
	uint emissiveTextureIndex;
	float3 emissiveColor;
	float emissiveIntensity;
	float emissiveMaskScale;
	uint emissiveMode;
	float emissiveReserved;
	uint wallIndex;
	uint fluidBindingIndex;
};

#define SCENE_INSTANCE_DATA_SOURCE_MASK 0x0fffffffu
#define SCENE_INSTANCE_FLAG_IDENTITY_CURRENT_TRANSFORM 0x80000000u
#define SCENE_INSTANCE_FLAG_IDENTITY_PREVIOUS_TRANSFORM 0x40000000u

struct SceneInstanceData
{
	uint primitiveBase;
	uint dataSource;
	uint materialBase;
	uint materialCount;
	uint visibilityChunk;
	uint metadata0;
	uint metadata1;
	uint metadata2;
	float4 currentTransformRow0;
	float4 currentTransformRow1;
	float4 currentTransformRow2;
	float4 previousTransformRow0;
	float4 previousTransformRow1;
	float4 previousTransformRow2;
};

uint GetSceneInstanceDataSource(SceneInstanceData instanceData)
{
	return instanceData.dataSource & SCENE_INSTANCE_DATA_SOURCE_MASK;
}

bool HasIdentitySceneInstanceTransform(SceneInstanceData instanceData, bool previous)
{
	return (instanceData.dataSource & (previous
		? SCENE_INSTANCE_FLAG_IDENTITY_PREVIOUS_TRANSFORM
		: SCENE_INSTANCE_FLAG_IDENTITY_CURRENT_TRANSFORM)) != 0u;
}

struct PortalData
{
	uint traversalClass;
	uint kind;
	uint targetLocalSpaceIndex;
	uint flags;
	float3 delta;
	uint reserved0;
};

struct RuntimePointLightData
{
	float3 position;
	float radius;
	float3 color;
	float intensity;
	uint flags;
	float emitterRadius;
	uint stableKeyLo;
	uint stableKeyHi;
};

#define RUNTIME_POINT_LIGHT_FLAG_CASTS_SHADOW 0x1u

struct RuntimeLightTileHeaderData
{
	uint indexOffset;
	uint indexCount;
};

#define RUNTIME_LIGHT_TILE_INDEX_SHADOW_SELECTED 0x80000000u
#define RUNTIME_LIGHT_TILE_INDEX_MASK 0x7fffffffu

uint RuntimeLightTileEntryLightIndex(uint packedEntry)
{
	return packedEntry & RUNTIME_LIGHT_TILE_INDEX_MASK;
}

bool RuntimeLightTileEntryShadowSelected(uint packedEntry)
{
	return (packedEntry & RUNTIME_LIGHT_TILE_INDEX_SHADOW_SELECTED) != 0u;
}

#endif
