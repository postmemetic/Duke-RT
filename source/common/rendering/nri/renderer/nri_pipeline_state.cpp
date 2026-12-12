#include "nri_pipeline_state.h"

#include "nri_renderer.h"
#include "nri_cvars.h"
#include "nri_shader_contracts.h"
#include "nri_startup_pipeline_report.h"
#include "nri_trace_shader_variant.h"
#include "../system/nri_profile_transition.h"
#include "../system/nri_renderdevice.h"
#include "printf.h"

#include <array>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	static nri::StageBits PipelineComputeStage()
	{
		return nri::StageBits::COMPUTE_SHADER;
	}

	static uint32_t BuildSceneTextureRanges(nri::DescriptorRangeDesc (&ranges)[3], bool vulkan)
	{
		ranges[0].descriptorNum = NRI_SCENE_DESCRIPTOR_NUM;
		ranges[0].descriptorType = nri::DescriptorType::TEXTURE;
		ranges[0].shaderStages = PipelineComputeStage();
		ranges[0].flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;
		if (!vulkan)
			return 1;

		// SPIR-V has two scalar textures, one texture array, then two blue-noise textures.
		ranges[1] = ranges[2] = ranges[0];
		ranges[0].descriptorNum = 2;
		ranges[1].baseRegisterIndex = 2;
		ranges[1].descriptorNum = NRI_MAX_SCENE_TEXTURES;
		ranges[1].flags = NRIResourceFlags(ranges[1].flags, nri::DescriptorRangeBits::ARRAY);
		ranges[2].baseRegisterIndex = NRI_BLUE_NOISE_SCRAMBLING_RANKING_SLOT;
		ranges[2].descriptorNum = NRI_SCENE_DESCRIPTOR_NUM - NRI_BLUE_NOISE_SCRAMBLING_RANKING_SLOT;
		return 3;
	}
}

bool NRIPipelineStateManager::CreatePipelineLayout(NRIRenderer& renderer)
{
	nri::DescriptorRangeDesc samplerRange = {};
	samplerRange.baseRegisterIndex = 0;
	samplerRange.descriptorNum = NRI_SAMPLER_DESCRIPTOR_NUM;
	samplerRange.descriptorType = nri::DescriptorType::SAMPLER;
	samplerRange.shaderStages = PipelineComputeStage();

	nri::DescriptorRangeDesc sceneTextureRanges[3] = {};
	const uint32_t sceneTextureRangeCount = BuildSceneTextureRanges(sceneTextureRanges,
		renderer.mFrameBuffer->GetSelectedAPI() == nri::GraphicsAPI::VK);

	nri::DescriptorRangeDesc inputRange = {};
	inputRange.baseRegisterIndex = 0;
	inputRange.descriptorNum = NRI_INPUT_DESCRIPTOR_NUM;
	inputRange.descriptorType = nri::DescriptorType::TEXTURE;
	inputRange.shaderStages = PipelineComputeStage();
	inputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc sceneDataRange = {};
	sceneDataRange.baseRegisterIndex = 0;
	sceneDataRange.descriptorNum = NRI_SCENE_DATA_DESCRIPTOR_NUM;
	sceneDataRange.descriptorType = nri::DescriptorType::STRUCTURED_BUFFER;
	sceneDataRange.shaderStages = PipelineComputeStage();
	sceneDataRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputRange = {};
	outputRange.baseRegisterIndex = 0;
	outputRange.descriptorNum = NRI_OUTPUT_DESCRIPTOR_NUM;
	outputRange.descriptorType = nri::DescriptorType::STORAGE_TEXTURE;
	outputRange.shaderStages = PipelineComputeStage();
	outputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc traceStatsRange = {};
	traceStatsRange.baseRegisterIndex = NRI_OUTPUT_DESCRIPTOR_NUM;
	traceStatsRange.descriptorNum = NRI_TRACE_SHADER_STATS_DESCRIPTOR_NUM;
	traceStatsRange.descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER;
	traceStatsRange.shaderStages = PipelineComputeStage();
	traceStatsRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputRanges[2] = { outputRange, traceStatsRange };

	nri::DescriptorSetDesc descriptorSets[5] = {};
	descriptorSets[0].registerSpace = 0;
	descriptorSets[0].ranges = &samplerRange;
	descriptorSets[0].rangeNum = 1;
	descriptorSets[1].registerSpace = 1;
	descriptorSets[1].ranges = sceneTextureRanges;
	descriptorSets[1].rangeNum = sceneTextureRangeCount;
	descriptorSets[1].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[2].registerSpace = 2;
	descriptorSets[2].ranges = &sceneDataRange;
	descriptorSets[2].rangeNum = 1;
	descriptorSets[2].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[3].registerSpace = 3;
	descriptorSets[3].ranges = &inputRange;
	descriptorSets[3].rangeNum = 1;
	descriptorSets[3].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[4].registerSpace = 4;
	descriptorSets[4].ranges = outputRanges;
	descriptorSets[4].rangeNum = (uint32_t)std::size(outputRanges);
	descriptorSets[4].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;

	nri::RootConstantDesc rootConstant = {};
	rootConstant.registerIndex = 0;
	rootConstant.size = sizeof(NRITraceSceneConstants);
	rootConstant.shaderStages = PipelineComputeStage();

	nri::RootDescriptorDesc rootDescriptors[1] = {};
	rootDescriptors[0].registerIndex = 0;
	rootDescriptors[0].shaderStages = PipelineComputeStage();
	rootDescriptors[0].descriptorType = nri::DescriptorType::ACCELERATION_STRUCTURE;

	nri::PipelineLayoutDesc desc = {};
	desc.rootRegisterSpace = 5;
	desc.rootConstants = &rootConstant;
	desc.rootConstantNum = 1;
	desc.rootDescriptors = rootDescriptors;
	desc.rootDescriptorNum = (uint32_t)std::size(rootDescriptors);
	desc.descriptorSets = descriptorSets;
	desc.descriptorSetNum = (uint32_t)std::size(descriptorSets);
	desc.shaderStages = PipelineComputeStage();

	return renderer.mFrameBuffer->mCore.CreatePipelineLayout(*renderer.mFrameBuffer->mDevice, desc, renderer.mPipelineLayout) == nri::Result::SUCCESS;
}

bool NRIPipelineStateManager::EnsureIndirectRadianceCachePipeline(NRIRenderer& renderer, bool page)
{
	if (renderer.mFrameBuffer == nullptr || renderer.mFrameBuffer->mDevice == nullptr)
	{
		return false;
	}
	const auto slot = page ? NRIRenderer::PipelineSlot::TraceOpaqueCachePage : NRIRenderer::PipelineSlot::TraceOpaqueCache;
	if (renderer.GetPipeline(slot) != nullptr)
	{
		return true;
	}

	// Keep this layout separate from the ordinary TraceOpaque layout so the
	// default-disabled route retains its existing descriptor contract.
	nri::DescriptorRangeDesc samplerRange = {};
	samplerRange.baseRegisterIndex = 0;
	samplerRange.descriptorNum = NRI_SAMPLER_DESCRIPTOR_NUM;
	samplerRange.descriptorType = nri::DescriptorType::SAMPLER;
	samplerRange.shaderStages = PipelineComputeStage();

	nri::DescriptorRangeDesc sceneTextureRanges[3] = {};
	const uint32_t sceneTextureRangeCount = BuildSceneTextureRanges(sceneTextureRanges,
		renderer.mFrameBuffer->GetSelectedAPI() == nri::GraphicsAPI::VK);

	nri::DescriptorRangeDesc sceneDataRange = {};
	sceneDataRange.baseRegisterIndex = 0;
	sceneDataRange.descriptorNum = NRI_SCENE_DATA_DESCRIPTOR_NUM;
	sceneDataRange.descriptorType = nri::DescriptorType::STRUCTURED_BUFFER;
	sceneDataRange.shaderStages = PipelineComputeStage();
	sceneDataRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc inputRange = {};
	inputRange.baseRegisterIndex = 0;
	inputRange.descriptorNum = NRI_INPUT_DESCRIPTOR_NUM;
	inputRange.descriptorType = nri::DescriptorType::TEXTURE;
	inputRange.shaderStages = PipelineComputeStage();
	inputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputRange = {};
	outputRange.baseRegisterIndex = 0;
	outputRange.descriptorNum = NRI_OUTPUT_DESCRIPTOR_NUM;
	outputRange.descriptorType = nri::DescriptorType::STORAGE_TEXTURE;
	outputRange.shaderStages = PipelineComputeStage();
	outputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc traceStatsRange = {};
	traceStatsRange.baseRegisterIndex = NRI_OUTPUT_DESCRIPTOR_NUM;
	traceStatsRange.descriptorNum = NRI_TRACE_SHADER_STATS_DESCRIPTOR_NUM;
	traceStatsRange.descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER;
	traceStatsRange.shaderStages = PipelineComputeStage();
	traceStatsRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc cacheRange = {};
	cacheRange.baseRegisterIndex = 0;
	cacheRange.descriptorNum = NRI_INDIRECT_RADIANCE_CACHE_DESCRIPTOR_NUM;
	cacheRange.descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER;
	cacheRange.shaderStages = PipelineComputeStage();

	nri::DescriptorRangeDesc outputRanges[2] = { outputRange, traceStatsRange };
	nri::DescriptorSetDesc descriptorSets[6] = {};
	descriptorSets[0].registerSpace = 0;
	descriptorSets[0].ranges = &samplerRange;
	descriptorSets[0].rangeNum = 1;
	descriptorSets[1].registerSpace = 1;
	descriptorSets[1].ranges = sceneTextureRanges;
	descriptorSets[1].rangeNum = sceneTextureRangeCount;
	descriptorSets[1].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[2].registerSpace = 2;
	descriptorSets[2].ranges = &sceneDataRange;
	descriptorSets[2].rangeNum = 1;
	descriptorSets[2].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[3].registerSpace = 3;
	descriptorSets[3].ranges = &inputRange;
	descriptorSets[3].rangeNum = 1;
	descriptorSets[3].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[4].registerSpace = 4;
	descriptorSets[4].ranges = outputRanges;
	descriptorSets[4].rangeNum = (uint32_t)std::size(outputRanges);
	descriptorSets[4].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[NRI_INDIRECT_RADIANCE_CACHE_SET_INDEX].registerSpace = NRI_INDIRECT_RADIANCE_CACHE_REGISTER_SPACE;
	descriptorSets[NRI_INDIRECT_RADIANCE_CACHE_SET_INDEX].ranges = &cacheRange;
	descriptorSets[NRI_INDIRECT_RADIANCE_CACHE_SET_INDEX].rangeNum = 1;

	nri::RootConstantDesc rootConstant = {};
	rootConstant.registerIndex = 0;
	rootConstant.size = sizeof(NRITraceSceneConstants);
	rootConstant.shaderStages = PipelineComputeStage();

	nri::RootDescriptorDesc rootDescriptor = {};
	rootDescriptor.registerIndex = 0;
	rootDescriptor.shaderStages = PipelineComputeStage();
	rootDescriptor.descriptorType = nri::DescriptorType::ACCELERATION_STRUCTURE;

	nri::PipelineLayoutDesc desc = {};
	desc.rootRegisterSpace = 5;
	desc.rootConstants = &rootConstant;
	desc.rootConstantNum = 1;
	desc.rootDescriptors = &rootDescriptor;
	desc.rootDescriptorNum = 1;
	desc.descriptorSets = descriptorSets;
	desc.descriptorSetNum = (uint32_t)std::size(descriptorSets);
	desc.shaderStages = PipelineComputeStage();

	if (renderer.mIndirectRadianceCachePipelineLayout == nullptr &&
		renderer.mFrameBuffer->mCore.CreatePipelineLayout(
			*renderer.mFrameBuffer->mDevice,
			desc,
			renderer.mIndirectRadianceCachePipelineLayout) != nri::Result::SUCCESS)
	{
		return false;
	}

	const auto& device = renderer.mFrameBuffer->mCore.GetDeviceDesc(*renderer.mFrameBuffer->mDevice);
	const auto file = NRITraceShaderFile(NRITraceShaderFamily::Cache, renderer.mSpatialAbsenceFormat, page, device);
	return CreateComputePipeline(renderer, file.c_str(), "Preparing cached ray-traced lighting",
		slot, renderer.mIndirectRadianceCachePipelineLayout, page);
}

bool NRIPipelineStateManager::CreateTaaPipelineLayout(NRIRenderer& renderer)
{
	nri::DescriptorRangeDesc inputRange = {};
	inputRange.baseRegisterIndex = 0;
	inputRange.descriptorNum = NRI_TEMPORAL_INPUT_DESCRIPTOR_NUM;
	inputRange.descriptorType = nri::DescriptorType::TEXTURE;
	inputRange.shaderStages = PipelineComputeStage();
	inputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputRange = {};
	outputRange.baseRegisterIndex = 0;
	outputRange.descriptorNum = 1;
	outputRange.descriptorType = nri::DescriptorType::STORAGE_TEXTURE;
	outputRange.shaderStages = PipelineComputeStage();
	outputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorSetDesc descriptorSets[2] = {};
	descriptorSets[0].registerSpace = 0;
	descriptorSets[0].ranges = &inputRange;
	descriptorSets[0].rangeNum = 1;
	descriptorSets[0].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[1].registerSpace = 1;
	descriptorSets[1].ranges = &outputRange;
	descriptorSets[1].rangeNum = 1;
	descriptorSets[1].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;

	nri::RootConstantDesc rootConstant = {};
	rootConstant.registerIndex = 0;
	rootConstant.size = sizeof(NRITemporalConstants);
	rootConstant.shaderStages = PipelineComputeStage();

	nri::PipelineLayoutDesc desc = {};
	desc.rootRegisterSpace = 2;
	desc.rootConstants = &rootConstant;
	desc.rootConstantNum = 1;
	desc.descriptorSets = descriptorSets;
	desc.descriptorSetNum = (uint32_t)std::size(descriptorSets);
	desc.shaderStages = PipelineComputeStage();

	return renderer.mFrameBuffer->mCore.CreatePipelineLayout(*renderer.mFrameBuffer->mDevice, desc, renderer.mTaaPipelineLayout) == nri::Result::SUCCESS;
}

bool NRIPipelineStateManager::CreatePresentPipelineLayout(NRIRenderer& renderer)
{
	nri::DescriptorRangeDesc inputRange = {};
	inputRange.baseRegisterIndex = 0;
	inputRange.descriptorNum = 4;
	inputRange.descriptorType = nri::DescriptorType::TEXTURE;
	inputRange.shaderStages = PipelineComputeStage();
	inputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputRange = {};
	outputRange.baseRegisterIndex = 0;
	outputRange.descriptorNum = 1;
	outputRange.descriptorType = nri::DescriptorType::STORAGE_TEXTURE;
	outputRange.shaderStages = PipelineComputeStage();
	outputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorSetDesc descriptorSets[2] = {};
	descriptorSets[0].registerSpace = 0;
	descriptorSets[0].ranges = &inputRange;
	descriptorSets[0].rangeNum = 1;
	descriptorSets[0].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[1].registerSpace = 1;
	descriptorSets[1].ranges = &outputRange;
	descriptorSets[1].rangeNum = 1;
	descriptorSets[1].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;

	nri::RootConstantDesc rootConstant = {};
	rootConstant.registerIndex = 0;
	rootConstant.size = sizeof(NRIPresentConstants);
	rootConstant.shaderStages = PipelineComputeStage();

	nri::PipelineLayoutDesc desc = {};
	desc.rootRegisterSpace = 2;
	desc.rootConstants = &rootConstant;
	desc.rootConstantNum = 1;
	desc.descriptorSets = descriptorSets;
	desc.descriptorSetNum = (uint32_t)std::size(descriptorSets);
	desc.shaderStages = PipelineComputeStage();

	return renderer.mFrameBuffer->mCore.CreatePipelineLayout(*renderer.mFrameBuffer->mDevice, desc, renderer.mPresentPipelineLayout) == nri::Result::SUCCESS;
}

bool NRIPipelineStateManager::CreateExposurePipelineLayout(NRIRenderer& renderer)
{
	nri::DescriptorRangeDesc inputRange = {};
	inputRange.baseRegisterIndex = 0;
	inputRange.descriptorNum = NRI_EXPOSURE_INPUT_DESCRIPTOR_NUM;
	inputRange.descriptorType = nri::DescriptorType::TEXTURE;
	inputRange.shaderStages = PipelineComputeStage();
	inputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputTextureRange = {};
	outputTextureRange.baseRegisterIndex = NRI_EXPOSURE_OUTPUT_TEXTURE_BASE_REGISTER;
	outputTextureRange.descriptorNum = NRI_EXPOSURE_OUTPUT_TEXTURE_DESCRIPTOR_NUM;
	outputTextureRange.descriptorType = nri::DescriptorType::STORAGE_TEXTURE;
	outputTextureRange.shaderStages = PipelineComputeStage();
	outputTextureRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputBufferRange = {};
	outputBufferRange.baseRegisterIndex = NRI_EXPOSURE_OUTPUT_BUFFER_BASE_REGISTER;
	outputBufferRange.descriptorNum = NRI_EXPOSURE_OUTPUT_BUFFER_DESCRIPTOR_NUM;
	outputBufferRange.descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER;
	outputBufferRange.shaderStages = PipelineComputeStage();
	outputBufferRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputRanges[2] = { outputTextureRange, outputBufferRange };

	nri::DescriptorSetDesc descriptorSets[2] = {};
	descriptorSets[0].registerSpace = NRI_EXPOSURE_SET_INPUTS;
	descriptorSets[0].ranges = &inputRange;
	descriptorSets[0].rangeNum = 1;
	descriptorSets[0].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[1].registerSpace = NRI_EXPOSURE_SET_OUTPUTS;
	descriptorSets[1].ranges = outputRanges;
	descriptorSets[1].rangeNum = (uint32_t)std::size(outputRanges);
	descriptorSets[1].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;

	nri::RootConstantDesc rootConstant = {};
	rootConstant.registerIndex = NRI_EXPOSURE_ROOT_REGISTER;
	rootConstant.size = sizeof(NRIExposureConstants);
	rootConstant.shaderStages = PipelineComputeStage();

	nri::PipelineLayoutDesc desc = {};
	desc.rootRegisterSpace = NRI_EXPOSURE_SET_ROOT;
	desc.rootConstants = &rootConstant;
	desc.rootConstantNum = 1;
	desc.descriptorSets = descriptorSets;
	desc.descriptorSetNum = (uint32_t)std::size(descriptorSets);
	desc.shaderStages = PipelineComputeStage();

	return renderer.mFrameBuffer->mCore.CreatePipelineLayout(*renderer.mFrameBuffer->mDevice, desc, renderer.mExposurePipelineLayout) == nri::Result::SUCCESS;
}

bool NRIPipelineStateManager::CreateBloomPipelineLayout(NRIRenderer& renderer)
{
	nri::DescriptorRangeDesc inputRange = {};
	inputRange.baseRegisterIndex = 0;
	inputRange.descriptorNum = NRI_BLOOM_INPUT_DESCRIPTOR_NUM;
	inputRange.descriptorType = nri::DescriptorType::TEXTURE;
	inputRange.shaderStages = PipelineComputeStage();
	inputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc outputRange = {};
	outputRange.baseRegisterIndex = 0;
	outputRange.descriptorNum = NRI_BLOOM_OUTPUT_DESCRIPTOR_NUM;
	outputRange.descriptorType = nri::DescriptorType::STORAGE_TEXTURE;
	outputRange.shaderStages = PipelineComputeStage();
	outputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorSetDesc descriptorSets[2] = {};
	descriptorSets[0].registerSpace = NRI_BLOOM_SET_INPUTS;
	descriptorSets[0].ranges = &inputRange;
	descriptorSets[0].rangeNum = 1;
	descriptorSets[0].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[1].registerSpace = NRI_BLOOM_SET_OUTPUTS;
	descriptorSets[1].ranges = &outputRange;
	descriptorSets[1].rangeNum = 1;
	descriptorSets[1].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;

	nri::RootConstantDesc rootConstant = {};
	rootConstant.registerIndex = NRI_BLOOM_ROOT_REGISTER;
	rootConstant.size = sizeof(NRIBloomConstants);
	rootConstant.shaderStages = PipelineComputeStage();

	nri::PipelineLayoutDesc desc = {};
	desc.rootRegisterSpace = NRI_BLOOM_SET_ROOT;
	desc.rootConstants = &rootConstant;
	desc.rootConstantNum = 1;
	desc.descriptorSets = descriptorSets;
	desc.descriptorSetNum = (uint32_t)std::size(descriptorSets);
	desc.shaderStages = PipelineComputeStage();

	return renderer.mFrameBuffer->mCore.CreatePipelineLayout(*renderer.mFrameBuffer->mDevice, desc, renderer.mBloomPipelineLayout) == nri::Result::SUCCESS;
}

bool NRIPipelineStateManager::CreateVoxelComputePipelineLayout(NRIRenderer& renderer)
{
	nri::DescriptorRangeDesc inputRange = {};
	inputRange.baseRegisterIndex = 0;
	inputRange.descriptorNum = NRI_VOXEL_COMPUTE_INPUT_DESCRIPTOR_NUM;
	inputRange.descriptorType = nri::DescriptorType::STRUCTURED_BUFFER;
	inputRange.shaderStages = PipelineComputeStage();
	inputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc faceRange = {};
	faceRange.baseRegisterIndex = 2;
	faceRange.descriptorNum = NRI_VOXEL_COMPUTE_FACE_DESCRIPTOR_NUM;
	faceRange.descriptorType = nri::DescriptorType::STRUCTURED_BUFFER;
	faceRange.shaderStages = PipelineComputeStage();
	faceRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc resultRange = {};
	resultRange.baseRegisterIndex = 0;
	resultRange.descriptorNum = NRI_VOXEL_COMPUTE_RESULT_DESCRIPTOR_NUM;
	resultRange.descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER;
	resultRange.shaderStages = PipelineComputeStage();
	resultRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc emitOutputRange = {};
	emitOutputRange.baseRegisterIndex = 1;
	emitOutputRange.descriptorNum = NRI_VOXEL_COMPUTE_EMIT_OUTPUT_DESCRIPTOR_NUM;
	emitOutputRange.descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER;
	emitOutputRange.shaderStages = PipelineComputeStage();
	emitOutputRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc scratchRange = {};
	scratchRange.baseRegisterIndex = 4;
	scratchRange.descriptorNum = NRI_VOXEL_COMPUTE_SCRATCH_DESCRIPTOR_NUM;
	scratchRange.descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER;
	scratchRange.shaderStages = PipelineComputeStage();
	scratchRange.flags = nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

	nri::DescriptorRangeDesc inputRanges[2] = { inputRange, faceRange };
	nri::DescriptorRangeDesc outputRanges[3] = { resultRange, emitOutputRange, scratchRange };

	nri::DescriptorSetDesc descriptorSets[2] = {};
	descriptorSets[0].registerSpace = NRI_VOXEL_COMPUTE_SET_INPUTS;
	descriptorSets[0].ranges = inputRanges;
	descriptorSets[0].rangeNum = (uint32_t)std::size(inputRanges);
	descriptorSets[0].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;
	descriptorSets[1].registerSpace = NRI_VOXEL_COMPUTE_SET_OUTPUTS;
	descriptorSets[1].ranges = outputRanges;
	descriptorSets[1].rangeNum = (uint32_t)std::size(outputRanges);
	descriptorSets[1].flags = nri::DescriptorSetBits::ALLOW_UPDATE_AFTER_SET;

	nri::RootConstantDesc rootConstant = {};
	rootConstant.registerIndex = NRI_VOXEL_COMPUTE_ROOT_REGISTER;
	rootConstant.size = sizeof(NRIVoxelComputeConstants);
	rootConstant.shaderStages = PipelineComputeStage();

	nri::PipelineLayoutDesc desc = {};
	desc.rootRegisterSpace = NRI_VOXEL_COMPUTE_SET_ROOT;
	desc.rootConstants = &rootConstant;
	desc.rootConstantNum = 1;
	desc.descriptorSets = descriptorSets;
	desc.descriptorSetNum = (uint32_t)std::size(descriptorSets);
	desc.shaderStages = PipelineComputeStage();

	return renderer.mFrameBuffer->mCore.CreatePipelineLayout(*renderer.mFrameBuffer->mDevice, desc, renderer.mVoxelComputePipelineLayout) == nri::Result::SUCCESS;
}

bool NRIPipelineStateManager::CreateComputePipeline(NRIRenderer& renderer, const char* fileName, const char* label,
	NRIRenderer::PipelineSlot slot, nri::PipelineLayout* layout, bool loadingPage)
{
	NRIStartupPipelineReport report(fileName, label, renderer.mFrameBuffer->GetSelectedAPI());
	std::vector<uint8_t> shaderBlob;
	if (!report.Read([&]() { return renderer.mFrameBuffer->LoadShaderBlob(fileName, shaderBlob); }, shaderBlob))
	{
		Printf("NRI PT pipeline create failed: shader=%s reason=load\n", fileName);
		return false;
	}

	nri::ShaderDesc shader = {};
	shader.stage = nri::StageBits::COMPUTE_SHADER;
	shader.bytecode = shaderBlob.data();
	shader.size = shaderBlob.size();
	shader.entryPointName = "main";

	nri::ComputePipelineDesc pipelineDesc = {};
	pipelineDesc.pipelineLayout = layout;
	pipelineDesc.shader = shader;
	if ((int)nri_ptvoxelcomputetrace > 0 && fileName != nullptr && std::strncmp(fileName, "VoxelCompute", 12) == 0)
	{
		Printf("NRI PT voxel pipeline create: shader=%s slot=%u event=begin\n", fileName, (unsigned)slot);
	}
	const nri::Result result = report.Create([&]()
	{
		auto& core = renderer.mFrameBuffer->mCore;
		auto& device = *renderer.mFrameBuffer->mDevice;
		auto& destination = renderer.mPipelines[(size_t)slot];
		if (!loadingPage)
			return core.CreateComputePipeline(device, pipelineDesc, destination);

		const bool trace = (int)nri_ptloadingtrace >= 1;
		const auto start = std::chrono::steady_clock::now();
		if (trace)
			Printf("NRI PT voxel page pipeline: event=begin shader=%s\n", fileName);
		// Keep bytes, descriptors, and device alive until the driver returns.
		// Publish the handle and report errors from the owning thread.
		nri::Pipeline* pipeline = nullptr;
		nri::Result nativeResult = nri::Result::FAILURE;
		const bool ran = nri_profile::TryRunWithLoadingWindow([&] {
			nativeResult = core.CreateComputePipeline(device, pipelineDesc, pipeline);
		});
		destination = pipeline;
		if (trace)
		{
			const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			Printf("NRI PT voxel page pipeline: event=end shader=%s ran=%u result=%d ms=%.3f\n",
				fileName, ran ? 1u : 0u, (int)nativeResult, ms);
		}
		return nativeResult;
	});
	if (result != nri::Result::SUCCESS)
	{
		Printf("NRI PT pipeline create failed: shader=%s slot=%u result=%d\n", fileName, (unsigned)slot, (int)result);
		return false;
	}
	return true;
}

void NRIPipelineStateManager::PrepareVoxelPageTracePipelines(NRIRenderer& renderer)
{
	using State = NRIPersistentVoxelResidency::PageTraceState;
	auto& state = renderer.mPersistentVoxels.pageTraceState;
	const int mode = nri_ptvoxeloverflowpage;
	if ((mode != 1 && mode != 2) || !renderer.mPipelineLayout ||
		state == State::Ready || state == State::Unavailable) return;

	// Build all selectable families at a loading boundary. A later cache/debug
	// toggle must never have to compile a page shader during traversal.
	const auto& device = renderer.mFrameBuffer->mCore.GetDeviceDesc(*renderer.mFrameBuffer->mDevice);
	const auto format = renderer.mSpatialAbsenceFormat;
	const auto full = NRITraceShaderFile(NRITraceShaderFamily::Full, format, true, device);
	const auto lean = NRITraceShaderFile(NRITraceShaderFamily::Lean, 0, true, device);
	const bool hadCacheLayout = renderer.mIndirectRadianceCachePipelineLayout != nullptr;
	const bool ready = CreateComputePipeline(renderer, full.c_str(), "Preparing paged voxel lighting",
			NRIRenderer::PipelineSlot::TraceOpaquePage, renderer.mPipelineLayout, true) &&
		(format != 0 || CreateComputePipeline(renderer, lean.c_str(), "Preparing paged voxel debug views",
			NRIRenderer::PipelineSlot::TraceOpaqueLeanDebugPage, renderer.mPipelineLayout, true)) &&
		EnsureIndirectRadianceCachePipeline(renderer, true);
	if (!ready)
	{
		for (auto slot : {NRIRenderer::PipelineSlot::TraceOpaquePage, NRIRenderer::PipelineSlot::TraceOpaqueLeanDebugPage,
			NRIRenderer::PipelineSlot::TraceOpaqueCachePage})
		{
			auto& pipeline = renderer.mPipelines[(size_t)slot];
			if (pipeline) renderer.mFrameBuffer->mCore.DestroyPipeline(pipeline);
			pipeline = nullptr;
		}
		if (!hadCacheLayout && renderer.mIndirectRadianceCachePipelineLayout)
		{
			renderer.mFrameBuffer->mCore.DestroyPipelineLayout(renderer.mIndirectRadianceCachePipelineLayout);
			renderer.mIndirectRadianceCachePipelineLayout = nullptr;
		}
	}
	state = ready ? State::Ready : State::Unavailable;
	Printf("NRI PT voxel page pipelines: state=%s full=%s admission=%s\n",
		ready ? "prepared" : "unavailable", full.c_str(), ready ? "page-eligible" : "ordinary");
}

bool NRIPipelineStateManager::CreatePipelines(NRIRenderer& renderer)
{

	const auto& device = renderer.mFrameBuffer->mCore.GetDeviceDesc(*renderer.mFrameBuffer->mDevice);
	const std::string suffix = device.graphicsAPI == nri::GraphicsAPI::D3D12 ? "dxil" : "spirv";

	const auto trace = NRITraceShaderFile(NRITraceShaderFamily::Full, renderer.mSpatialAbsenceFormat, false, device);
	const auto traceLeanDebug = NRITraceShaderFile(NRITraceShaderFamily::Lean, 0, false, device);
	const std::string composition = "Composition.cs." + suffix;
	const std::string traceTransparent = "TraceTransparent.cs." + suffix;
	const std::string taa = "Taa.cs." + suffix;
	const std::string temporalReactiveCombine = "TemporalReactiveCombine.cs." + suffix;
	const std::string rawPresent = "RawPresent.cs." + suffix;
	const std::string finalPresent = "FinalPresent.cs." + suffix;
	const std::string dlssSrBefore = "DlssSrBefore.cs." + suffix;
	const std::string dlssBefore = "DlssBefore.cs." + suffix;
	const std::string dlssAfter = "DlssAfter.cs." + suffix;
	const std::string final = "Final.cs." + suffix;
	const std::string exposureHistogramClear = "ExposureHistogramClear.cs." + suffix;
	const std::string exposureHistogramBuild = "ExposureHistogramBuild.cs." + suffix;
	const std::string exposureResolve = "ExposureResolve.cs." + suffix;
	const std::string bloomCopy = "BloomCopy.cs." + suffix;
	const std::string voxelComputeCount = "VoxelComputeCount.cs." + suffix;
	const std::string voxelComputeEmit = "VoxelComputeEmit.cs." + suffix;
	const std::string voxelComputeClassify = "VoxelComputeClassify.cs." + suffix;
	const std::string voxelComputeScan = "VoxelComputeScan.cs." + suffix;
	const std::string voxelComputeEmitParallel = "VoxelComputeEmitParallel.cs." + suffix;
	const std::string voxelComputeEmitQuads = "VoxelComputeEmitQuads.cs." + suffix;
	const std::string voxelComputeFinalize = "VoxelComputeFinalize.cs." + suffix;
	const std::string bloomDownsample = "BloomDownsample.cs." + suffix;
	const std::string bloomUpsample = "BloomUpsample.cs." + suffix;
	const std::string bloomComposite = "BloomComposite.cs." + suffix;

	struct PipelineTask
	{
		const char* fileName;
		const char* label;
		NRIRenderer::PipelineSlot slot;
		nri::PipelineLayout* layout;
		bool enabled = true;
	};
	const PipelineTask tasks[] = {
		{ trace.c_str(), "Preparing ray-traced lighting", NRIRenderer::PipelineSlot::TraceOpaque, renderer.mPipelineLayout },
		// The first lean artifact uses the legacy absence layout. Typed/comparison
		// formats deliberately leave this slot empty and retain the full shader.
		{ traceLeanDebug.c_str(), "Preparing ray-traced lighting", NRIRenderer::PipelineSlot::TraceOpaqueLeanDebug, renderer.mPipelineLayout, renderer.mSpatialAbsenceFormat == 0u },
		{ composition.c_str(), "Preparing lighting", NRIRenderer::PipelineSlot::Composition, renderer.mPipelineLayout },
		{ traceTransparent.c_str(), "Preparing transparent surfaces", NRIRenderer::PipelineSlot::TraceTransparent, renderer.mPipelineLayout },
		{ exposureHistogramClear.c_str(), "Preparing exposure", NRIRenderer::PipelineSlot::ExposureHistogramClear, renderer.mExposurePipelineLayout },
		{ exposureHistogramBuild.c_str(), "Preparing exposure", NRIRenderer::PipelineSlot::ExposureHistogramBuild, renderer.mExposurePipelineLayout },
		{ exposureResolve.c_str(), "Preparing exposure", NRIRenderer::PipelineSlot::ExposureResolve, renderer.mExposurePipelineLayout },
		{ taa.c_str(), "Preparing anti-aliasing", NRIRenderer::PipelineSlot::Taa, renderer.mTaaPipelineLayout },
		{ temporalReactiveCombine.c_str(), "Preparing anti-aliasing", NRIRenderer::PipelineSlot::TemporalReactiveCombine, renderer.mTaaPipelineLayout },
		{ rawPresent.c_str(), "Preparing display output", NRIRenderer::PipelineSlot::RawPresent, renderer.mPresentPipelineLayout },
		{ finalPresent.c_str(), "Preparing display output", NRIRenderer::PipelineSlot::FinalPresent, renderer.mPresentPipelineLayout },
		{ dlssSrBefore.c_str(), "Preparing image upscaling", NRIRenderer::PipelineSlot::DlssSrBefore, renderer.mPipelineLayout },
		{ dlssBefore.c_str(), "Preparing image upscaling", NRIRenderer::PipelineSlot::DlssBefore, renderer.mPipelineLayout },
		{ dlssAfter.c_str(), "Preparing image upscaling", NRIRenderer::PipelineSlot::DlssAfter, renderer.mPipelineLayout },
		{ final.c_str(), "Preparing display output", NRIRenderer::PipelineSlot::Final, renderer.mPipelineLayout },
		{ bloomCopy.c_str(), "Preparing glow effects", NRIRenderer::PipelineSlot::BloomCopy, renderer.mBloomPipelineLayout },
		{ voxelComputeCount.c_str(), "Preparing voxel models", NRIRenderer::PipelineSlot::VoxelComputeCount, renderer.mVoxelComputePipelineLayout },
		{ voxelComputeEmit.c_str(), "Preparing voxel models", NRIRenderer::PipelineSlot::VoxelComputeEmit, renderer.mVoxelComputePipelineLayout },
		{ voxelComputeClassify.c_str(), "Preparing voxel models", NRIRenderer::PipelineSlot::VoxelComputeClassify, renderer.mVoxelComputePipelineLayout },
		{ voxelComputeScan.c_str(), "Preparing voxel models", NRIRenderer::PipelineSlot::VoxelComputeScan, renderer.mVoxelComputePipelineLayout },
		{ voxelComputeEmitParallel.c_str(), "Preparing voxel models", NRIRenderer::PipelineSlot::VoxelComputeEmitParallel, renderer.mVoxelComputePipelineLayout },
		{ voxelComputeEmitQuads.c_str(), "Preparing voxel models", NRIRenderer::PipelineSlot::VoxelComputeEmitQuads, renderer.mVoxelComputePipelineLayout },
		{ voxelComputeFinalize.c_str(), "Preparing voxel models", NRIRenderer::PipelineSlot::VoxelComputeFinalize, renderer.mVoxelComputePipelineLayout },
		{ bloomDownsample.c_str(), "Preparing glow effects", NRIRenderer::PipelineSlot::BloomDownsample, renderer.mBloomPipelineLayout },
		{ bloomUpsample.c_str(), "Preparing glow effects", NRIRenderer::PipelineSlot::BloomUpsample, renderer.mBloomPipelineLayout },
		{ bloomComposite.c_str(), "Preparing glow effects", NRIRenderer::PipelineSlot::BloomComposite, renderer.mBloomPipelineLayout }
	};
	uint32_t taskCount = 0;
	for (const PipelineTask& task : tasks)
		taskCount += task.enabled ? 1u : 0u;
	const int pageMode = nri_ptvoxeloverflowpage;
	if (pageMode == 1 || pageMode == 2)
		taskCount += renderer.mSpatialAbsenceFormat == 0 ? 3u : 2u;
	StartupProgress::BeginTasks("Preparing graphics", taskCount);
	for (const PipelineTask& task : tasks)
	{
		if (task.enabled && !CreateComputePipeline(renderer, task.fileName, task.label, task.slot, task.layout))
			return false;
	}
	PrepareVoxelPageTracePipelines(renderer);
	return true;
}
