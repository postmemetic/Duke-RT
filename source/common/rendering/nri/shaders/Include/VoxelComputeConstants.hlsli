#ifndef RAZE_NRI_VOXEL_COMPUTE_CONSTANTS_HLSLI
#define RAZE_NRI_VOXEL_COMPUTE_CONSTANTS_HLSLI

#include "NRI.hlsl"
#include "MotionContracts.hlsli"

#define NRI_VOXEL_COMPUTE_SET_INPUTS 0
#define NRI_VOXEL_COMPUTE_SET_OUTPUTS 1
#define NRI_VOXEL_COMPUTE_SET_ROOT 2
#define NRI_VOXEL_COMPUTE_ROOT_REGISTER 0
#define NRI_VOXEL_COMPUTE_STATUS_COUNT_OK 1u
#define NRI_VOXEL_COMPUTE_STATUS_COUNT_MISMATCH 2u
#define NRI_VOXEL_COMPUTE_STATUS_EMIT_OK 3u
#define NRI_VOXEL_COMPUTE_STATUS_EMIT_MISMATCH 4u
#define NRI_VOXEL_COMPUTE_STATUS_SCAN_OK 5u
#define NRI_VOXEL_COMPUTE_STATUS_SCAN_MISMATCH 6u
#define NRI_VOXEL_COMPUTE_MISMATCH_OUTPUT_OVERFLOW (1u << 5u)
#define NRI_VOXEL_COMPUTE_MISMATCH_SOURCE_RANGE (1u << 6u)
#define NRI_VOXEL_COMPUTE_MISMATCH_COLOR_RUN_RANGE (1u << 7u)
#define NRI_VOXEL_COMPUTE_MISMATCH_SCRATCH_RANGE (1u << 8u)
#define NRI_VOXEL_COMPUTE_MISMATCH_ARITHMETIC_OVERFLOW (1u << 9u)
#define NRI_VOXEL_COMPUTE_MISMATCH_SLAB_EMIT_COUNT (1u << 10u)
#define NRI_VOXEL_COMPUTE_MISMATCH_ALGORITHM (1u << 11u)
#define NRI_VOXEL_COMPUTE_FLAG_SKIP_INDEX_EMIT (1u << 0u)

struct NRIVoxelComputeConstants
{
	uint JobCount;
	uint SlabRecordCount;
	uint FaceRecordCount;
	uint ColorRunRecordCount;
	uint ScratchRecordCount;
	uint MaxSlabsPerJob;
	uint AlgorithmVersion;
	uint Reserved0;
	uint VertexRecordCount;
	uint IndexRecordCount;
	uint PrimitiveRecordCount;
	uint Reserved1;
};

struct NRIVoxelComputeJob
{
	uint SlabOffset;
	uint SlabCount;
	uint FaceOffset;
	uint ExpectedFaces;
	uint ExpectedIndices;
	uint ExpectedVerticesNoDedupe;
	uint ExpectedVoxels;
	uint JobId;
	uint VertexOffset;
	uint IndexOffset;
	uint PrimitiveOffset;
	float PivotX;
	float PivotY;
	float PivotZ;
	uint MaterialBase;
	uint VertexCapacity;
	uint IndexCapacity;
	uint PrimitiveCapacity;
	uint ScratchOffset;
	uint ScratchCount;
};

struct NRIVoxelComputeSlabRecord
{
	uint PackedXY;
	uint PackedZCullRun;
	uint ColorRunOffset;
};

struct NRIVoxelComputeColorRunRecord
{
	uint Packed;
};

struct NRIVoxelComputeSlab
{
	uint X;
	uint Y;
	uint ZTop;
	uint CullMask;
	uint ZLength;
	uint ColorRunCount;
	uint ColorRunOffset;
};

struct NRIVoxelComputeColorRun
{
	uint ZOffset;
	uint ZLength;
	uint Color;
};

NRIVoxelComputeSlab UnpackVoxelComputeSlab(NRIVoxelComputeSlabRecord record)
{
	NRIVoxelComputeSlab slab;
	slab.X = record.PackedXY & 0xffffu;
	slab.Y = record.PackedXY >> 16u;
	slab.ZTop = record.PackedZCullRun & 0xffu;
	slab.ZLength = (record.PackedZCullRun >> 8u) & 0xffu;
	slab.CullMask = (record.PackedZCullRun >> 16u) & 0xffu;
	slab.ColorRunCount = record.PackedZCullRun >> 24u;
	slab.ColorRunOffset = record.ColorRunOffset;
	return slab;
}

NRIVoxelComputeColorRun UnpackVoxelComputeColorRun(NRIVoxelComputeColorRunRecord record)
{
	NRIVoxelComputeColorRun run;
	run.ZOffset = record.Packed & 0xffu;
	run.ZLength = (record.Packed >> 8u) & 0xffu;
	run.Color = (record.Packed >> 16u) & 0xffu;
	return run;
}

struct NRIVoxelComputeQuadRecord
{
	uint Packed0;
	uint Packed1;
};

struct NRIVoxelComputeQuad
{
	uint Plane;
	uint U0;
	uint V0;
	uint FaceDir;
	uint DU;
	uint DV;
	uint Color;
	uint NormalKey;
};

NRIVoxelComputeQuad UnpackVoxelComputeQuad(NRIVoxelComputeQuadRecord record)
{
	NRIVoxelComputeQuad quad;
	quad.Plane = record.Packed0 & 0x1ffu;
	quad.U0 = (record.Packed0 >> 9u) & 0x1ffu;
	quad.V0 = (record.Packed0 >> 18u) & 0x1ffu;
	quad.FaceDir = (record.Packed0 >> 27u) & 0x7u;
	quad.DU = (record.Packed1 & 0x1ffu) + 1u;
	quad.DV = ((record.Packed1 >> 9u) & 0x1ffu) + 1u;
	quad.Color = (record.Packed1 >> 18u) & 0xffu;
	quad.NormalKey = (record.Packed1 >> 26u) & 0x3fu;
	return quad;
}

struct NRIVoxelComputeResult
{
	uint FaceCount;
	uint IndexCount;
	uint VertexCountNoDedupe;
	uint VoxelCount;
	uint SlabCount;
	uint PrimitiveCount;
	uint MismatchMask;
	uint JobId;
	uint Status;
	uint VertexHash;
	uint IndexHash;
	uint PrimitiveHash;
};

struct NRIVoxelComputeSlabScratch
{
	uint FaceCount;
	uint FaceOffset;
	uint VoxelCount;
	uint StatusMask;
};

struct NRIVoxelComputeFaceRecord
{
	int X[4];
	int Y[4];
	int Z[4];
	uint Color;
	uint MaterialIndex;
};

struct NRIVoxelComputeSceneVertex
{
	float3 Position;
};

struct NRIVoxelComputePrimitiveData
{
	uint Packed;
};

uint VoxelFaceDirectionFromCullBit(uint faceCullBit)
{
	if (faceCullBit == 1u) return 0u;
	if (faceCullBit == 2u) return 1u;
	if (faceCullBit == 4u) return 2u;
	if (faceCullBit == 8u) return 3u;
	if (faceCullBit == 16u) return 4u;
	return 5u;
}

uint VoxelFaceDirectionFromNormal(float3 normal)
{
	const float3 a = abs(normal);
	if (a.x >= a.y && a.x >= a.z) return normal.x < 0.0f ? 0u : 1u;
	if (a.z >= a.y) return normal.z >= 0.0f ? 2u : 3u;
	return normal.y >= 0.0f ? 4u : 5u;
}

NRIVoxelComputePrimitiveData PackVoxelComputePrimitive(uint color, uint faceDir, uint shadingNormal)
{
	NRIVoxelComputePrimitiveData primitive;
	primitive.Packed = (color & 0xffu) | ((faceDir & 0x7u) << 8u) | ((shadingNormal & 0xffffu) << 16u);
	return primitive;
}

NRI_ROOT_CONSTANTS(NRIVoxelComputeConstants, gVoxelComputeConstants, NRI_VOXEL_COMPUTE_ROOT_REGISTER, NRI_VOXEL_COMPUTE_SET_ROOT);

#endif
