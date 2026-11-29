#include "Include/VoxelComputeConstants.hlsli"

StructuredBuffer<NRIVoxelComputeJob> VoxelComputeJobs : register(t0, space0);
RWStructuredBuffer<NRIVoxelComputeResult> VoxelComputeResults : register(u0, space1);
RWStructuredBuffer<NRIVoxelComputeSlabScratch> VoxelComputeScratch : register(u4, space1);

#define SCAN_THREADS 256u

groupshared uint gFaceScan[SCAN_THREADS];
groupshared uint gVoxelSum[SCAN_THREADS];
groupshared uint gStatusOr[SCAN_THREADS];
groupshared uint gRunningFaceTotal;
groupshared uint gRunningVoxelTotal;
groupshared uint gRunningMismatch;

[numthreads(SCAN_THREADS, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
	const uint jobIndex = groupId.x;
	const uint tid = groupThreadId.x;
	if (jobIndex >= gVoxelComputeConstants.JobCount)
	{
		return;
	}

	const NRIVoxelComputeJob job = VoxelComputeJobs[jobIndex];
	if (tid == 0u)
	{
		gRunningFaceTotal = 0u;
		gRunningVoxelTotal = 0u;
		gRunningMismatch = gVoxelComputeConstants.AlgorithmVersion == 3u ? 0u : NRI_VOXEL_COMPUTE_MISMATCH_ALGORITHM;
		if (job.ScratchCount != job.SlabCount || job.ScratchOffset > gVoxelComputeConstants.ScratchRecordCount ||
			job.ScratchCount > gVoxelComputeConstants.ScratchRecordCount - job.ScratchOffset)
		{
			gRunningMismatch |= NRI_VOXEL_COMPUTE_MISMATCH_SCRATCH_RANGE;
		}
	}
	GroupMemoryBarrierWithGroupSync();

	const bool rangeOk = (gRunningMismatch & NRI_VOXEL_COMPUTE_MISMATCH_SCRATCH_RANGE) == 0u;
	if (rangeOk)
	{
		for (uint base = 0u; base < job.ScratchCount; base += SCAN_THREADS)
		{
			const uint localSlab = base + tid;
			const bool valid = localSlab < job.ScratchCount;
			NRIVoxelComputeSlabScratch scratch = (NRIVoxelComputeSlabScratch)0;
			if (valid)
			{
				scratch = VoxelComputeScratch[job.ScratchOffset + localSlab];
			}

			const uint elemFaces = valid ? scratch.FaceCount : 0u;
			gFaceScan[tid] = elemFaces;
			gVoxelSum[tid] = valid ? scratch.VoxelCount : 0u;
			gStatusOr[tid] = valid ? scratch.StatusMask : 0u;
			GroupMemoryBarrierWithGroupSync();

			// Inclusive Hillis-Steele scan for faces + parallel reduction for voxels/status.
			[unroll]
			for (uint offset = 1u; offset < SCAN_THREADS; offset <<= 1u)
			{
				const uint addFace = tid >= offset ? gFaceScan[tid - offset] : 0u;
				GroupMemoryBarrierWithGroupSync();
				gFaceScan[tid] += addFace;
				GroupMemoryBarrierWithGroupSync();
			}

			[unroll]
			for (uint stride = SCAN_THREADS >> 1u; stride > 0u; stride >>= 1u)
			{
				if (tid < stride)
				{
					gVoxelSum[tid] += gVoxelSum[tid + stride];
					gStatusOr[tid] |= gStatusOr[tid + stride];
				}
				GroupMemoryBarrierWithGroupSync();
			}

			const uint blockFaceBase = gRunningFaceTotal;
			const uint exclusiveLocal = gFaceScan[tid] - elemFaces;
			if (valid)
			{
				scratch.FaceOffset = blockFaceBase + exclusiveLocal;
				VoxelComputeScratch[job.ScratchOffset + localSlab] = scratch;
			}
			GroupMemoryBarrierWithGroupSync();

			if (tid == 0u)
			{
				const uint blockFaces = gFaceScan[SCAN_THREADS - 1u];
				const uint blockVoxels = gVoxelSum[0];
				gRunningMismatch |= gStatusOr[0];
				if (blockFaces > 0xffffffffu - gRunningFaceTotal || blockVoxels > 0xffffffffu - gRunningVoxelTotal)
				{
					gRunningMismatch |= NRI_VOXEL_COMPUTE_MISMATCH_ARITHMETIC_OVERFLOW;
				}
				else
				{
					gRunningFaceTotal += blockFaces;
					gRunningVoxelTotal += blockVoxels;
				}
			}
			GroupMemoryBarrierWithGroupSync();
		}
	}

	if (tid != 0u)
	{
		return;
	}

	const uint faceCount = gRunningFaceTotal;
	const uint voxelCount = gRunningVoxelTotal;
	uint mismatchMask = gRunningMismatch;

	const bool arithmeticFits = faceCount <= 0xffffffffu / 6u;
	const uint indexCount = arithmeticFits ? faceCount * 6u : 0u;
	const uint vertexCount = faceCount <= 0xffffffffu / 4u ? faceCount * 4u : 0u;
	const uint primitiveCount = faceCount <= 0xffffffffu / 2u ? faceCount * 2u : 0u;
	if (!arithmeticFits || faceCount > 0xffffffffu / 4u || faceCount > 0xffffffffu / 2u)
	{
		mismatchMask |= NRI_VOXEL_COMPUTE_MISMATCH_ARITHMETIC_OVERFLOW;
	}
	const bool skipIndexEmit = (gVoxelComputeConstants.Reserved0 & NRI_VOXEL_COMPUTE_FLAG_SKIP_INDEX_EMIT) != 0u;
	if (faceCount > job.VertexCapacity / 4u || (!skipIndexEmit && faceCount > job.IndexCapacity / 6u) || faceCount > job.PrimitiveCapacity / 2u)
	{
		mismatchMask |= NRI_VOXEL_COMPUTE_MISMATCH_OUTPUT_OVERFLOW;
	}
	if (job.VertexOffset > gVoxelComputeConstants.VertexRecordCount ||
		job.VertexCapacity > gVoxelComputeConstants.VertexRecordCount - job.VertexOffset ||
		(!skipIndexEmit && (job.IndexOffset > gVoxelComputeConstants.IndexRecordCount ||
			job.IndexCapacity > gVoxelComputeConstants.IndexRecordCount - job.IndexOffset)) ||
		job.PrimitiveOffset > gVoxelComputeConstants.PrimitiveRecordCount ||
		job.PrimitiveCapacity > gVoxelComputeConstants.PrimitiveRecordCount - job.PrimitiveOffset)
	{
		mismatchMask |= NRI_VOXEL_COMPUTE_MISMATCH_OUTPUT_OVERFLOW;
	}

	mismatchMask |= faceCount == job.ExpectedFaces ? 0u : 1u;
	mismatchMask |= indexCount == job.ExpectedIndices ? 0u : 2u;
	mismatchMask |= vertexCount == job.ExpectedVerticesNoDedupe ? 0u : 4u;
	mismatchMask |= voxelCount == job.ExpectedVoxels ? 0u : 8u;
	mismatchMask |= primitiveCount == job.ExpectedFaces * 2u ? 0u : 16u;

	NRIVoxelComputeResult result;
	result.FaceCount = faceCount;
	result.IndexCount = indexCount;
	result.VertexCountNoDedupe = vertexCount;
	result.VoxelCount = voxelCount;
	result.SlabCount = job.SlabCount;
	result.PrimitiveCount = primitiveCount;
	result.MismatchMask = mismatchMask;
	result.JobId = job.JobId;
	result.Status = mismatchMask == 0u ? NRI_VOXEL_COMPUTE_STATUS_SCAN_OK : NRI_VOXEL_COMPUTE_STATUS_SCAN_MISMATCH;
	result.VertexHash = 0u;
	result.IndexHash = 0u;
	result.PrimitiveHash = 0u;
	VoxelComputeResults[jobIndex] = result;
}
