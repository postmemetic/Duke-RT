#include "Include/VoxelComputeConstants.hlsli"
#include "Include/VoxelNormals.hlsli"

StructuredBuffer<NRIVoxelComputeJob> VoxelComputeJobs : register(t0, space0);
StructuredBuffer<NRIVoxelComputeQuadRecord> VoxelComputeQuads : register(t1, space0);
RWStructuredBuffer<NRIVoxelComputeResult> VoxelComputeResults : register(u0, space1);
RWStructuredBuffer<NRIVoxelComputeSceneVertex> VoxelComputeVertices : register(u1, space1);
RWStructuredBuffer<uint> VoxelComputeIndices : register(u2, space1);
RWStructuredBuffer<NRIVoxelComputePrimitiveData> VoxelComputePrimitives : register(u3, space1);

float3 TransformVoxelPoint(NRIVoxelComputeJob job, int x, int y, int z)
{
	return float3(float(x) - job.PivotX, -(float(z) - job.PivotZ), -(float(y) - job.PivotY));
}

NRIVoxelComputeSceneVertex MakeVertex(float3 position)
{
	NRIVoxelComputeSceneVertex vertex;
	vertex.Position = position;
	return vertex;
}

uint FindJobIndex(uint globalQuad)
{
	uint lo = 0u;
	uint hi = gVoxelComputeConstants.JobCount;
	while (lo + 1u < hi)
	{
		const uint mid = (lo + hi) >> 1u;
		if (globalQuad < VoxelComputeJobs[mid].ScratchOffset)
		{
			hi = mid;
		}
		else
		{
			lo = mid;
		}
	}
	return lo;
}

[numthreads(128, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
	const uint totalQuads = gVoxelComputeConstants.ScratchRecordCount;
	const uint globalQuad = dispatchThreadId.x;
	if (gVoxelComputeConstants.JobCount == 0u || globalQuad >= totalQuads)
	{
		return;
	}

	const uint jobIndex = FindJobIndex(globalQuad);
	const NRIVoxelComputeJob job = VoxelComputeJobs[jobIndex];
	if (globalQuad < job.ScratchOffset || globalQuad - job.ScratchOffset >= job.ScratchCount)
	{
		return;
	}

	const uint localQuad = globalQuad - job.ScratchOffset;
	const bool skipIndexEmit = (gVoxelComputeConstants.Reserved0 & NRI_VOXEL_COMPUTE_FLAG_SKIP_INDEX_EMIT) != 0u;
	const uint expectedFaces = job.ExpectedFaces;
	const uint expectedVertices = expectedFaces * 4u;
	const uint expectedIndices = expectedFaces * 6u;
	const uint expectedPrimitives = expectedFaces * 2u;

	uint mismatch = 0u;
	if (job.SlabCount != expectedFaces ||
		job.SlabOffset > gVoxelComputeConstants.SlabRecordCount ||
		expectedFaces > gVoxelComputeConstants.SlabRecordCount - job.SlabOffset)
	{
		mismatch |= NRI_VOXEL_COMPUTE_MISMATCH_SOURCE_RANGE;
	}
	if (expectedVertices > job.VertexCapacity ||
		expectedPrimitives > job.PrimitiveCapacity ||
		(!skipIndexEmit && expectedIndices > job.IndexCapacity))
	{
		mismatch |= NRI_VOXEL_COMPUTE_MISMATCH_OUTPUT_OVERFLOW;
	}
	if (job.VertexOffset > gVoxelComputeConstants.VertexRecordCount ||
		expectedVertices > gVoxelComputeConstants.VertexRecordCount - job.VertexOffset ||
		job.PrimitiveOffset > gVoxelComputeConstants.PrimitiveRecordCount ||
		expectedPrimitives > gVoxelComputeConstants.PrimitiveRecordCount - job.PrimitiveOffset ||
		(!skipIndexEmit && (job.IndexOffset > gVoxelComputeConstants.IndexRecordCount ||
			expectedIndices > gVoxelComputeConstants.IndexRecordCount - job.IndexOffset)))
	{
		mismatch |= NRI_VOXEL_COMPUTE_MISMATCH_OUTPUT_OVERFLOW;
	}

	if (localQuad == 0u)
	{
		NRIVoxelComputeResult result = (NRIVoxelComputeResult)0;
		result.FaceCount = expectedFaces;
		result.IndexCount = expectedIndices;
		result.VertexCountNoDedupe = expectedVertices;
		result.VoxelCount = job.ExpectedVoxels;
		result.SlabCount = job.SlabCount;
		result.PrimitiveCount = expectedPrimitives;
		result.MismatchMask = mismatch;
		result.JobId = job.JobId;
		result.Status = mismatch == 0u ? NRI_VOXEL_COMPUTE_STATUS_EMIT_OK : NRI_VOXEL_COMPUTE_STATUS_EMIT_MISMATCH;
		VoxelComputeResults[jobIndex] = result;
	}

	if (mismatch != 0u)
	{
		return;
	}

	const NRIVoxelComputeQuad q = UnpackVoxelComputeQuad(VoxelComputeQuads[job.SlabOffset + localQuad]);
	const int p = int(q.Plane);
	const int u0 = int(q.U0);
	const int u1 = u0 + int(q.DU);
	const int v0 = int(q.V0);
	const int v1 = v0 + int(q.DV);

	int4 rx = int4(0, 0, 0, 0);
	int4 ry = int4(0, 0, 0, 0);
	int4 rz = int4(0, 0, 0, 0);
	if (q.FaceDir == 0u)
	{
		rx = int4(p, p, p, p);
		ry = int4(u0, u1, u0, u1);
		rz = int4(v0, v0, v1, v1);
	}
	else if (q.FaceDir == 1u)
	{
		rx = int4(p, p, p, p);
		ry = int4(u1, u0, u1, u0);
		rz = int4(v0, v0, v1, v1);
	}
	else if (q.FaceDir == 2u)
	{
		rx = int4(u1, u0, u1, u0);
		ry = int4(p, p, p, p);
		rz = int4(v0, v0, v1, v1);
	}
	else if (q.FaceDir == 3u)
	{
		rx = int4(u0, u1, u0, u1);
		ry = int4(p, p, p, p);
		rz = int4(v0, v0, v1, v1);
	}
	else if (q.FaceDir == 4u)
	{
		rx = int4(u0, u1, u0, u1);
		ry = int4(v0, v0, v1, v1);
		rz = int4(p, p, p, p);
	}
	else
	{
		rx = int4(u1, u0, u1, u0);
		ry = int4(v0, v0, v1, v1);
		rz = int4(p, p, p, p);
	}

	const float3 p0 = TransformVoxelPoint(job, rx.x, ry.x, rz.x);
	const float3 p1 = TransformVoxelPoint(job, rx.y, ry.y, rz.y);
	const float3 p2 = TransformVoxelPoint(job, rx.w, ry.w, rz.w);
	const float3 p3 = TransformVoxelPoint(job, rx.z, ry.z, rz.z);

	const int3 normalVec = int3(
		int(q.NormalKey & 3u) - 1,
		int((q.NormalKey >> 2u) & 3u) - 1,
		int((q.NormalKey >> 4u) & 3u) - 1);
	const uint shadingNormal = PackVoxelNormal(float3(normalVec));

	const uint localVertexBase = localQuad * 4u;
	const uint vertexBase = job.VertexOffset + localVertexBase;
	VoxelComputeVertices[vertexBase + 0u] = MakeVertex(p0);
	VoxelComputeVertices[vertexBase + 1u] = MakeVertex(p1);
	VoxelComputeVertices[vertexBase + 2u] = MakeVertex(p2);
	VoxelComputeVertices[vertexBase + 3u] = MakeVertex(p3);

	if (!skipIndexEmit)
	{
		const uint indexBase = job.IndexOffset + localQuad * 6u;
		VoxelComputeIndices[indexBase + 0u] = localVertexBase + 0u;
		VoxelComputeIndices[indexBase + 1u] = localVertexBase + 1u;
		VoxelComputeIndices[indexBase + 2u] = localVertexBase + 3u;
		VoxelComputeIndices[indexBase + 3u] = localVertexBase + 1u;
		VoxelComputeIndices[indexBase + 4u] = localVertexBase + 2u;
		VoxelComputeIndices[indexBase + 5u] = localVertexBase + 3u;
	}

	const NRIVoxelComputePrimitiveData packedPrimitive = PackVoxelComputePrimitive(q.Color, q.FaceDir, shadingNormal);
	const uint primitiveBase = job.PrimitiveOffset + localQuad * 2u;
	VoxelComputePrimitives[primitiveBase + 0u] = packedPrimitive;
	VoxelComputePrimitives[primitiveBase + 1u] = packedPrimitive;
}
