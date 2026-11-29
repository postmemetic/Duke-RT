#ifndef NRI_PERSISTENT_VOXEL_PAGE_HLSLI
#define NRI_PERSISTENT_VOXEL_PAGE_HLSLI

#include "SceneShadowContracts.hlsli"
#include "EmissiveLightContracts.hlsli"
#include "MotionContracts.hlsli"

// The BLAS uses physical, page-local vertex/index offsets. Published
// primitive addresses carry this bit. Scalar vertex readers also use
// the tag on returned indices. Grouped triangle readers keep indices page-local.
// Material rows and instance identity are shared with the arena.
static const uint VOXEL_PAGE_BIT = 0x80000000u;

static const float3 kPersistentVoxelFaceNormals[6] = {
	float3(-1.0f,  0.0f,  0.0f),
	float3( 1.0f,  0.0f,  0.0f),
	float3( 0.0f,  0.0f,  1.0f),
	float3( 0.0f,  0.0f, -1.0f),
	float3( 0.0f,  1.0f,  0.0f),
	float3( 0.0f, -1.0f,  0.0f)
};

SceneVertex MakeVoxelSceneVertex(float3 position)
{
	SceneVertex vertex;
	vertex.position = position;
	vertex.prevPosition = position;
	vertex.uv = float2(0.0f, 0.0f);
	return vertex;
}

PrimitiveData UnpackVoxelCompactPrimitive(uint packed, uint primitiveAddress, bool tagPageIndices)
{
	const uint rawPrim = primitiveAddress & ~VOXEL_PAGE_BIT;
	const uint vertexBase = (rawPrim & ~1u) * 2u;
	const uint3 triIndices = (rawPrim & 1u) == 0u
		? uint3(vertexBase + 0u, vertexBase + 1u, vertexBase + 3u)
		: uint3(vertexBase + 1u, vertexBase + 2u, vertexBase + 3u);
	const uint color = packed & 0xffu;
	const uint faceDir = min((packed >> 8u) & 0x7u, 5u);
	const uint sn = packed >> 16u;
	const float2 uv = float2(((color & 15u) + 0.5f) / 16.0f, ((color >> 4u) + 0.5f) / 16.0f);

	PrimitiveData primitive;
	primitive.indices = tagPageIndices ? (triIndices | VOXEL_PAGE_BIT) : triIndices;
	primitive.materialIndex = color;
	primitive.uv0 = uv;
	primitive.uv1 = uv;
	primitive.uv2 = uv;
	primitive.normal = kPersistentVoxelFaceNormals[faceDir];
	primitive.flags = 0u;
	primitive.portalIndex = 0xffffffffu;
	primitive.reserved0 = 0xffffffffu;
	primitive.smoothNormals = uint2(sn | (sn << 16u), sn | 0x80000000u);
	primitive.temporalSurfaceId = uint2(0u, 0u);
	primitive.temporalGeneration = 0u;
	primitive.temporalFlags = TEMPORAL_SURFACE_FLAG_LEGACY_FALLBACK |
		(MOTION_VALIDITY_UNSUPPORTED << TEMPORAL_SURFACE_REASON_SHIFT);
	return primitive;
}

bool VoxelPrimitiveRangeFits(StructuredBuffer<uint> arena, StructuredBuffer<uint> page,
	uint base, uint length)
{
	uint count, stride;
	if ((base & VOXEL_PAGE_BIT) != 0u)
		page.GetDimensions(count, stride);
	else
		arena.GetDimensions(count, stride);
	const uint first = base & ~VOXEL_PAGE_BIT;
	return first < count && length <= count - first;
}

PrimitiveData ReadVoxelPagePrimitive(StructuredBuffer<uint> page, uint address)
{
	uint count, stride;
	page.GetDimensions(count, stride);
	const uint row = address & ~VOXEL_PAGE_BIT;
	if (row >= count)
		return (PrimitiveData)0;
#if !defined(NRI_TRACE_PAGED_TRIANGLES)
	return UnpackVoxelCompactPrimitive(page[row], address, true);
#else
	return UnpackVoxelCompactPrimitive(page[row], address, false);
#endif
}

SceneVertex ReadVoxelPageVertex(StructuredBuffer<float3> page, uint address)
{
	uint count, stride;
	page.GetDimensions(count, stride);
	const uint row = address & ~VOXEL_PAGE_BIT;
	if (row >= count)
		return (SceneVertex)0;
	return MakeVoxelSceneVertex(page[row]);
}

#endif
