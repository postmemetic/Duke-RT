#include "nri_renderer.h"
#include "nri_cvars.h"
#include "../system/nri_renderdevice.h"
#include "printf.h"

#include <algorithm>
#include <cstring>

void NRIRenderer::ResetPersistentVoxelBlasCompaction()
{
	for (NRIAccelerationStructureResource& destination : mPersistentVoxelBlasCompaction.destinations)
	{
		DestroyAccelerationStructureResource(destination);
	}
	mPersistentVoxelBlasCompaction.destinations.clear();
	mPersistentVoxelBlasCompaction.sourceMeshKeys.clear();
	mPersistentVoxelBlasCompaction.sourceHandles.clear();
	DestroyBufferResource(mPersistentVoxelBlasCompaction.readbackBuffer);
	if (mPersistentVoxelBlasCompaction.queryPool != nullptr)
	{
		mFrameBuffer->mCore.DestroyQueryPool(mPersistentVoxelBlasCompaction.queryPool);
		mPersistentVoxelBlasCompaction.queryPool = nullptr;
	}
	mPersistentVoxelBlasCompaction = {};
}

bool NRIRenderer::PumpPersistentVoxelBlasCompaction(uint64_t buildSerial, bool runtimePass)
{
	PersistentVoxelBlasCompactionState& state = mPersistentVoxelBlasCompaction;
	if (!mFrameBuffer || !mFrameBuffer->mDevice || !mFrameBuffer->HasCurrentCommandBuffer())
	{
		return true;
	}
	if (!(bool)nri_ptvoxelblascompact &&
		state.stage != PersistentVoxelBlasCompactionState::Stage::QueryPending &&
		state.stage != PersistentVoxelBlasCompactionState::Stage::CopyPending)
	{
		return true;
	}
	if (state.buildSerial != 0 && state.buildSerial != buildSerial)
	{
		ResetPersistentVoxelBlasCompaction();
	}
	if (state.stage == PersistentVoxelBlasCompactionState::Stage::Failed)
	{
		return true;
	}
	if (state.stage == PersistentVoxelBlasCompactionState::Stage::Complete)
	{
		if (!runtimePass)
		{
			return true;
		}
		state.stage = PersistentVoxelBlasCompactionState::Stage::Idle;
	}

	auto cleanupBatch = [&]()
	{
		for (NRIAccelerationStructureResource& destination : state.destinations)
		{
			DestroyAccelerationStructureResource(destination);
		}
		state.destinations.clear();
		state.sourceMeshKeys.clear();
		state.sourceHandles.clear();
		DestroyBufferResource(state.readbackBuffer);
		if (state.queryPool != nullptr)
		{
			mFrameBuffer->mCore.DestroyQueryPool(state.queryPool);
			state.queryPool = nullptr;
		}
	};

	auto fail = [&](const char* reason) -> bool
	{
		Printf(TEXTCOLOR_RED "PERF pt voxel blas compaction NRI: stage=failed build_serial=%llu reason=%s original_bytes=%llu compacted_bytes=%llu\n",
			(unsigned long long)buildSerial,
			reason,
			(unsigned long long)state.originalBytes,
			(unsigned long long)state.compactedBytes);
		cleanupBatch();
		state.stage = PersistentVoxelBlasCompactionState::Stage::Failed;
		return true;
	};

	if (state.stage == PersistentVoxelBlasCompactionState::Stage::Idle)
	{
		if (runtimePass && mPersistentVoxels.maintenanceMutationGeneration == state.lastScannedGeneration)
		{
			return true;
		}

		uint32_t batchMaxCount = 8u;
		uint64_t batchMaxOriginalBytes = runtimePass ? (64ull * 1024ull * 1024ull) : (64ull * 1024ull * 1024ull);
		if (runtimePass)
		{
			const auto budget = GetPersistentVoxelBudgetSnapshot(true);
			const uint64_t reserve = uint64_t(std::max(0, (int)nri_ptvoxelallocationreservemb)) * 1024ull * 1024ull;
			if (budget.budgetBytes != 0)
			{
				if (budget.usageBytes + reserve >= budget.budgetBytes)
				{
					return true;
				}
				const uint64_t headroom = budget.budgetBytes - budget.usageBytes - reserve;
				if (headroom < 16ull * 1024ull * 1024ull)
				{
					return true;
				}
				batchMaxOriginalBytes = std::min(batchMaxOriginalBytes, headroom);
			}
		}

		state.buildSerial = buildSerial;
		state.sourceMeshKeys.clear();
		state.sourceHandles.clear();
		mPersistentVoxels.CollectCompactableMeshKeys(state.sourceMeshKeys, batchMaxCount, batchMaxOriginalBytes);
		if (state.sourceMeshKeys.empty())
		{
			state.lastScannedGeneration = mPersistentVoxels.maintenanceMutationGeneration;
			if (!runtimePass)
			{
				state.stage = PersistentVoxelBlasCompactionState::Stage::Complete;
			}
			return true;
		}

		uint64_t batchOriginalBytes = 0;
		state.sourceHandles.reserve(state.sourceMeshKeys.size());
		std::vector<uint64_t> validKeys;
		validKeys.reserve(state.sourceMeshKeys.size());
		for (uint64_t meshKey : state.sourceMeshKeys)
		{
			NRIAccelerationStructureResource* source = mPersistentVoxels.FindResidentAccelerationStructure(meshKey);
			if (source == nullptr || source->accelerationStructure == nullptr || source->compacted ||
				!(((uint32_t)source->buildFlags & (uint32_t)nri::AccelerationStructureBits::ALLOW_COMPACTION) != 0u))
			{
				continue;
			}
			validKeys.push_back(meshKey);
			state.sourceHandles.push_back(source->accelerationStructure);
			batchOriginalBytes += source->memorySize;
		}
		state.sourceMeshKeys = std::move(validKeys);
		if (state.sourceHandles.empty())
		{
			state.lastScannedGeneration = mPersistentVoxels.maintenanceMutationGeneration;
			if (!runtimePass)
			{
				state.stage = PersistentVoxelBlasCompactionState::Stage::Complete;
			}
			return true;
		}

		nri::QueryPoolDesc queryDesc = {};
		queryDesc.queryType = nri::QueryType::ACCELERATION_STRUCTURE_COMPACTED_SIZE;
		queryDesc.capacity = (uint32_t)state.sourceHandles.size();
		if (mFrameBuffer->mCore.CreateQueryPool(*mFrameBuffer->mDevice, queryDesc, state.queryPool) != nri::Result::SUCCESS)
		{
			return fail("query-pool-create");
		}
		const uint32_t querySize = mFrameBuffer->mCore.GetQuerySize(*state.queryPool);
		if (querySize < sizeof(uint64_t) ||
			!CreateBufferWithoutViewAtLocation(
				state.readbackBuffer,
				(uint64_t)querySize * state.sourceHandles.size(),
				querySize,
				nri::BufferUsageBits::NONE,
				nri::MemoryLocation::HOST_READBACK))
		{
			return fail("query-readback-create");
		}

		mFrameBuffer->mCore.ResetQueries(*state.queryPool, 0, (uint32_t)state.sourceHandles.size());
		mFrameBuffer->mRayTracing.CmdWriteAccelerationStructuresSizes(
			*mFrameBuffer->mCommandBuffer,
			state.sourceHandles.data(),
			(uint32_t)state.sourceHandles.size(),
			*state.queryPool,
			0);
		mFrameBuffer->mCore.CmdCopyQueries(
			*mFrameBuffer->mCommandBuffer,
			*state.queryPool,
			0,
			(uint32_t)state.sourceHandles.size(),
			*state.readbackBuffer.buffer,
			0);
		state.queryFence = GetRecordingCommandFenceValue();
		if (state.queryFence == 0)
		{
			return fail("query-fence");
		}
		state.stage = PersistentVoxelBlasCompactionState::Stage::QueryPending;
		if (!runtimePass || (int)nri_ptloadingtrace >= 1)
		{
			Printf("PERF pt voxel blas compaction NRI: stage=query-submit phase=%s build_serial=%llu resources=%u original_bytes=%llu query_bytes=%llu fence=%llu\n",
				runtimePass ? "runtime" : "loading",
				(unsigned long long)buildSerial,
				(uint32_t)state.sourceHandles.size(),
				(unsigned long long)batchOriginalBytes,
				(unsigned long long)state.readbackBuffer.memorySize,
				(unsigned long long)state.queryFence);
		}
		return false;
	}

	if (state.stage == PersistentVoxelBlasCompactionState::Stage::QueryPending)
	{
		if (!IsCommandFenceValueComplete(state.queryFence))
		{
			return false;
		}
		const uint32_t querySize = mFrameBuffer->mCore.GetQuerySize(*state.queryPool);
		const uint64_t readbackBytes = (uint64_t)querySize * state.sourceHandles.size();
		const uint8_t* mapped = static_cast<const uint8_t*>(
			mFrameBuffer->mCore.MapBuffer(*state.readbackBuffer.buffer, 0, readbackBytes));
		if (mapped == nullptr)
		{
			return fail("query-map");
		}
		std::vector<uint64_t> compactedSizes(state.sourceHandles.size());
		for (size_t index = 0; index < state.sourceHandles.size(); ++index)
		{
			std::memcpy(&compactedSizes[index], mapped + index * querySize, sizeof(uint64_t));
		}
		mFrameBuffer->mCore.UnmapBuffer(*state.readbackBuffer.buffer);

		state.destinations.resize(state.sourceHandles.size());
		std::vector<nri::BufferBarrierDesc> barriers;
		barriers.reserve(state.sourceHandles.size());
		uint64_t batchOriginalBytes = 0;
		uint64_t batchCompactedBytes = 0;
		bool destinationAllocFailed = false;
		for (size_t index = 0; index < state.sourceHandles.size(); ++index)
		{
			NRIAccelerationStructureResource* sourcePtr =
				mPersistentVoxels.FindResidentAccelerationStructure(state.sourceMeshKeys[index]);
			if (sourcePtr == nullptr ||
				sourcePtr->accelerationStructure != state.sourceHandles[index] ||
				sourcePtr->compacted)
			{
				continue;
			}
			NRIAccelerationStructureResource& source = *sourcePtr;
			const uint64_t compactedSize = compactedSizes[index];
			if (compactedSize == 0 || compactedSize >= source.memorySize)
			{
				source.compacted = true;
				batchOriginalBytes += source.memorySize;
				batchCompactedBytes += source.memorySize;
				continue;
			}

			nri::Buffer* const liveIndexBuffer =
				mPersistentVoxels.sharedQuadIndexBuffer.buffer != nullptr ?
					mPersistentVoxels.sharedQuadIndexBuffer.buffer :
					mPersistentVoxels.indexBuffer.buffer;
			nri::BottomLevelGeometryDesc geometry = {};
			geometry.flags = nri::BottomLevelGeometryBits::OPAQUE_GEOMETRY;
			geometry.type = nri::BottomLevelGeometryType::TRIANGLES;
			geometry.triangles.vertexBuffer = nullptr;
			geometry.triangles.vertexOffset = 0;
			geometry.triangles.vertexNum = source.buildVertexCount;
			geometry.triangles.vertexStride = sizeof(NRIVoxelComputeSceneVertex);
			geometry.triangles.vertexFormat = nri::Format::RGB32_SFLOAT;
			geometry.triangles.indexBuffer = liveIndexBuffer;
			geometry.triangles.indexOffset = 0;
			geometry.triangles.indexNum = source.buildIndexCount;
			geometry.triangles.indexType = nri::IndexType::UINT32;

			nri::AccelerationStructureDesc desc = {};
			desc.type = nri::AccelerationStructureType::BOTTOM_LEVEL;
			desc.flags = source.buildFlags;
			desc.geometryOrInstanceNum = 1;
			desc.geometries = &geometry;
			desc.optimizedSize = compactedSize;
			NRIAccelerationStructureResource& destination = state.destinations[index];
			if (mFrameBuffer->mRayTracing.CreateCommittedAccelerationStructure(
					*mFrameBuffer->mDevice,
					nri::MemoryLocation::DEVICE,
					0.0f,
					desc,
					destination.accelerationStructure) != nri::Result::SUCCESS)
			{
				// Graceful degradation under VRAM pressure: copy what already fit.
				destinationAllocFailed = true;
				break;
			}
			nri::MemoryDesc memoryDesc = {};
			mFrameBuffer->mRayTracing.GetAccelerationStructureMemoryDesc(
				*destination.accelerationStructure,
				nri::MemoryLocation::DEVICE,
				memoryDesc);
			destination.memorySize = memoryDesc.size;
			destination.memoryLocation = nri::MemoryLocation::DEVICE;
			destination.uncompactedMemorySize = source.memorySize;
			destination.compacted = true;
			destination.buildFlags = source.buildFlags;
			destination.buildType = source.buildType;
			destination.buildTypeValid = source.buildTypeValid;
			destination.buildVertexBuffer = source.buildVertexBuffer;
			destination.buildIndexBuffer = source.buildIndexBuffer;
			destination.buildVertexOffset = source.buildVertexOffset;
			destination.buildVertexCount = source.buildVertexCount;
			destination.buildIndexOffset = source.buildIndexOffset;
			destination.buildIndexCount = source.buildIndexCount;
			destination.buildPrimitiveCount = source.buildPrimitiveCount;
			batchOriginalBytes += source.memorySize;
			batchCompactedBytes += destination.memorySize;
		}

		uint32_t copiedResources = 0;
		for (size_t index = 0; index < state.sourceHandles.size(); ++index)
		{
			NRIAccelerationStructureResource& destination = state.destinations[index];
			if (destination.accelerationStructure == nullptr)
			{
				continue;
			}
			NRIAccelerationStructureResource* sourcePtr =
				mPersistentVoxels.FindResidentAccelerationStructure(state.sourceMeshKeys[index]);
			if (sourcePtr == nullptr || sourcePtr->accelerationStructure != state.sourceHandles[index])
			{
				DestroyAccelerationStructureResource(destination);
				continue;
			}
			mFrameBuffer->mRayTracing.CmdCopyAccelerationStructure(
				*mFrameBuffer->mCommandBuffer,
				*destination.accelerationStructure,
				*sourcePtr->accelerationStructure,
				nri::CopyMode::COMPACT);

			nri::BufferBarrierDesc barrier = {};
			barrier.buffer = mFrameBuffer->mRayTracing.GetAccelerationStructureBuffer(*destination.accelerationStructure);
			barrier.before = NRIResourceAccelerationStructureWriteAccess();
			barrier.after = NRIResourceAccelerationStructureReadAccess();
			barriers.push_back(barrier);
			copiedResources++;
		}
		if (barriers.empty())
		{
			if (destinationAllocFailed)
			{
				return fail("destination-allocation-failed");
			}
			cleanupBatch();
			state.stage = PersistentVoxelBlasCompactionState::Stage::Idle;
			if (!runtimePass)
			{
				std::vector<uint64_t> remaining;
				mPersistentVoxels.CollectCompactableMeshKeys(remaining, 1u, 0u);
				if (remaining.empty())
				{
					state.lastScannedGeneration = mPersistentVoxels.maintenanceMutationGeneration;
					state.stage = PersistentVoxelBlasCompactionState::Stage::Complete;
					return true;
				}
				return false;
			}
			return true;
		}
		nri::BarrierDesc barrierDesc = {};
		barrierDesc.buffers = barriers.data();
		barrierDesc.bufferNum = (uint32_t)barriers.size();
		mFrameBuffer->mCore.CmdBarrier(*mFrameBuffer->mCommandBuffer, barrierDesc);
		state.copyFence = GetRecordingCommandFenceValue();
		if (state.copyFence == 0)
		{
			return fail("copy-fence");
		}
		state.stage = PersistentVoxelBlasCompactionState::Stage::CopyPending;
		if (!runtimePass || (int)nri_ptloadingtrace >= 1)
		{
			Printf("PERF pt voxel blas compaction NRI: stage=copy-submit phase=%s build_serial=%llu resources=%u copied=%u original_bytes=%llu compacted_bytes=%llu fence=%llu\n",
				runtimePass ? "runtime" : "loading",
				(unsigned long long)buildSerial,
				(uint32_t)state.sourceHandles.size(),
				copiedResources,
				(unsigned long long)batchOriginalBytes,
				(unsigned long long)batchCompactedBytes,
				(unsigned long long)state.copyFence);
		}
		return false;
	}

	if (state.stage == PersistentVoxelBlasCompactionState::Stage::CopyPending)
	{
		if (!IsCommandFenceValueComplete(state.copyFence))
		{
			return false;
		}
		uint32_t copiedResources = 0;
		uint64_t batchOriginalBytes = 0;
		uint64_t batchCompactedBytes = 0;
		for (size_t index = 0; index < state.sourceHandles.size(); ++index)
		{
			NRIAccelerationStructureResource& destination = state.destinations[index];
			if (destination.accelerationStructure == nullptr)
			{
				continue;
			}
			NRIAccelerationStructureResource* sourcePtr =
				mPersistentVoxels.FindResidentAccelerationStructure(state.sourceMeshKeys[index]);
			if (sourcePtr != nullptr && sourcePtr->accelerationStructure == state.sourceHandles[index])
			{
				NRIAccelerationStructureResource retired = *sourcePtr;
				batchOriginalBytes += retired.memorySize;
				batchCompactedBytes += destination.memorySize;
				*sourcePtr = destination;
				destination = {};
				RetireResidentAccelerationStructure(retired);
				copiedResources++;
			}
			else
			{
				DestroyAccelerationStructureResource(destination);
			}
		}
		state.originalBytes += batchOriginalBytes;
		state.compactedBytes += batchCompactedBytes;
		if (copiedResources > 0)
		{
			mPersistentVoxels.MarkMaintenanceMutation();
			NoteWorldBlasContentChanged();
		}
		const uint32_t totalChecked = (uint32_t)state.sourceHandles.size();
		cleanupBatch();
		state.stage = PersistentVoxelBlasCompactionState::Stage::Idle;
		if (!runtimePass || (int)nri_ptloadingtrace >= 1)
		{
			Printf("PERF pt voxel blas compaction NRI: stage=batch-complete phase=%s build_serial=%llu resources=%u copied=%u batch_original_bytes=%llu batch_compacted_bytes=%llu total_original_bytes=%llu total_compacted_bytes=%llu total_saved_bytes=%llu\n",
				runtimePass ? "runtime" : "loading",
				(unsigned long long)buildSerial,
				totalChecked,
				copiedResources,
				(unsigned long long)batchOriginalBytes,
				(unsigned long long)batchCompactedBytes,
				(unsigned long long)state.originalBytes,
				(unsigned long long)state.compactedBytes,
				(unsigned long long)(state.originalBytes - std::min(state.originalBytes, state.compactedBytes)));
		}
		if (!runtimePass)
		{
			std::vector<uint64_t> remaining;
			mPersistentVoxels.CollectCompactableMeshKeys(remaining, 1u, 0u);
			if (remaining.empty())
			{
				state.lastScannedGeneration = mPersistentVoxels.maintenanceMutationGeneration;
				state.stage = PersistentVoxelBlasCompactionState::Stage::Complete;
				return true;
			}
			return false;
		}
		return true;
	}
	return true;
}
