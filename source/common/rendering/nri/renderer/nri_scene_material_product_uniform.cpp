#include "nri_scene_material_product.h"
#include "nri_material_uniform_ranges.h"
#include "nri_cpu_detail_audit.h"
#include "c_cvars.h"

#include <algorithm>

CVAR(Bool, nri_ptmaterialsegmentreuse, false, 0)

NRIMaterialProductPatchResult NRISceneMaterialProduct::BuildTransformed(
	const std::vector<nri_scene::MaterialData>& base,
	const std::vector<nri_scene::MaterialRowRange>& uniformRanges,
	std::vector<nri_scene::MaterialData>& output,
	void* context, TransformRow transformRow, TransformReference transformReference,
	bool validate, bool retainOutput,
	size_t staticCount, size_t persistentCount)
{
	const bool detail = PerfAuditCpuDetailActive();
	const bool segmentReuse = (bool)nri_ptmaterialsegmentreuse;
	const bool observeSegments = detail || validate;
	NRIMaterialProductPatchResult result;
	result.valid = true;
	result.changed = true;
	result.fullRebuild = mQuarantined || !NRIValidMaterialUniformRanges(uniformRanges, base.size());
	if (result.fullRebuild)
	{
		if (&output == mTrackedOutputOwner) InvalidateTrackedOutput();
		output = base;
		transformReference(context, output);
		result.evaluatedRows = result.copiedRows = base.size();
		result.persistentChanged = persistentCount != 0;
		return result;
	}
	const size_t oldOutputSize = retainOutput ? output.size() : 0;
	const bool trackRanges = retainOutput && !uniformRanges.empty();
	const bool trackedValid = trackRanges && mTrackedOutputOwner == &output && mTrackedOutputSize == oldOutputSize;
	const size_t persistentEnd = staticCount + persistentCount;
	const auto noteRangeWritten = [&](size_t start, size_t len)
	{
		if (persistentCount != 0 && start < persistentEnd && start + len > staticCount)
			result.persistentChanged = true;
	};
	if (persistentCount != 0 && oldOutputSize < persistentEnd)
		result.persistentChanged = true;
	output.resize(base.size());
	if (trackRanges)
	{
		mNextTrackedUniformRanges.clear();
		mNextTrackedUniformRanges.reserve(uniformRanges.size());
	}
	bool precedingChanged = false;
	size_t rangeIndex = 0;
	size_t trackedIndex = 0;
	for (size_t index = 0; index < base.size();)
	{
		size_t count = 1;
		bool isUniformRange = false;
		if (rangeIndex < uniformRanges.size() && uniformRanges[rangeIndex].first == index)
		{
			count = uniformRanges[rangeIndex++].count;
			result.uniformRows += count;
			isUniformRange = count >= 2;
		}
		auto row = base[index];
		transformRow(context, index, row);
		++result.evaluatedRows;
		if (isUniformRange && trackedValid)
		{
			while (trackedIndex < mTrackedUniformRanges.size() && mTrackedUniformRanges[trackedIndex].first < index)
				++trackedIndex;
			if (trackedIndex < mTrackedUniformRanges.size() &&
				mTrackedUniformRanges[trackedIndex].first == index &&
				mTrackedUniformRanges[trackedIndex].count == count &&
				index + count <= oldOutputSize)
			{
				const bool equal = EqualRows(&row, &mTrackedUniformRanges[trackedIndex].value, 1);
				if (trackRanges)
					mNextTrackedUniformRanges.push_back({ (uint32_t)index, (uint32_t)count, row });
				if (equal)
				{
					precedingChanged = false;
					index += count;
					continue;
				}
				std::fill_n(output.begin() + index, count, row);
				result.copiedRows += count;
				noteRangeWritten(index, count);
				if (!precedingChanged) ++result.dirtyRanges;
				precedingChanged = true;
				index += count;
				continue;
			}
		}
		const bool compareRange = retainOutput && index + count <= oldOutputSize;
		if (segmentReuse && compareRange && count >= NRIMaterialSegmentMinimumRows)
		{
			if (observeSegments) ++result.segments.attempts;
			if (NRIEqualUniformMaterialOutput(row, output.data() + index, count,
				observeSegments ? &result.segments : nullptr))
			{
				if (observeSegments) { ++result.segments.hits; result.segments.reusedRows += count; }
				if (isUniformRange && trackRanges)
					mNextTrackedUniformRanges.push_back({ (uint32_t)index, (uint32_t)count, row });
				precedingChanged = false;
				index += count;
				continue;
			}
			if (observeSegments) result.segments.fallbackRows += count;
		}
		if (!compareRange)
		{
			std::fill_n(output.begin() + index, count, row);
			result.copiedRows += count;
			noteRangeWritten(index, count);
			if (!precedingChanged) ++result.dirtyRanges;
			precedingChanged = true;
		}
		else for (size_t target = index; target < index + count; ++target)
		{
			result.outputComparedRows += detail;
			if (EqualRows(&row, &output[target], 1)) { precedingChanged = false; continue; }
			output[target] = row;
			++result.copiedRows;
			noteRangeWritten(target, 1);
			if (!precedingChanged) ++result.dirtyRanges;
			precedingChanged = true;
		}
		if (isUniformRange && trackRanges)
			mNextTrackedUniformRanges.push_back({ (uint32_t)index, (uint32_t)count, row });
		index += count;
	}
	if (trackRanges)
	{
		mTrackedUniformRanges.swap(mNextTrackedUniformRanges);
		mTrackedOutputOwner = &output;
		mTrackedOutputSize = output.size();
	}
	else if (&output == mTrackedOutputOwner)
	{
		InvalidateTrackedOutput();
	}
	result.changedRows = result.copiedRows;
	result.changed = result.copiedRows != 0;
	if (validate)
	{
		result.validationChecked = true;
		mReference = base;
		transformReference(context, mReference);
		if (!EqualRows(output.data(), mReference.data(), base.size()))
		{
			result.validationMismatch = true;
			result.fullRebuild = true;
			mQuarantined = true;
			if (&output == mTrackedOutputOwner) InvalidateTrackedOutput();
			output = mReference;
			result.copiedRows += base.size();
			result.changedRows = base.size();
			result.changed = true;
			result.persistentChanged = persistentCount != 0;
		}
	}
	return result;
}
