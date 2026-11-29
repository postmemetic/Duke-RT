#include "nri_scene_material_product.h"
#include "nri_material_uniform_ranges.h"
#include "nri_cpu_detail_audit.h"
#include "c_cvars.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

EXTERN_CVAR(Bool, nri_ptmaterialsegmentreuse)

static_assert(std::is_trivially_copyable<nri_scene::MaterialData>::value, "Material row byte comparison requires a plain GPU payload.");
static_assert(sizeof(nri_scene::MaterialData) == 23 * sizeof(uint32_t), "Update exact material comparison when the shader row layout changes.");

bool NRISceneMaterialProduct::EqualRows(const nri_scene::MaterialData* a, const nri_scene::MaterialData* b, size_t count)
{
	return count == 0 || std::memcmp(a, b, count * sizeof(*a)) == 0;
}

NRIMaterialProductPatchResult NRISceneMaterialProduct::Refresh(
	const std::vector<nri_scene::MaterialData>& base,
	size_t staticCount,
	size_t persistentCount,
	const std::vector<uint32_t>& deferredIndices,
	std::vector<nri_scene::MaterialData>& combined,
	std::vector<nri_scene::MaterialData>* persistent,
	std::vector<nri_scene::MaterialData>& dynamic,
	void* context,
	TransformRow transformRow,
	TransformReference transformReference,
	bool enabled,
	bool validate,
	const std::vector<nri_scene::MaterialRowRange>* uniformRanges,
	bool validateEveryUpdate)
{
	const bool detail = PerfAuditCpuDetailActive();
	const bool segmentReuse = (bool)nri_ptmaterialsegmentreuse && deferredIndices.empty();
	NRIMaterialProductPatchResult result;
	if (staticCount > base.size() || persistentCount > base.size() - staticCount)
		return result;
	const size_t dynamicOffset = staticCount + persistentCount;
	const size_t dynamicCount = base.size() - dynamicOffset;
	const bool stableLayout = combined.size() == base.size() &&
		(persistent == nullptr || persistent->size() == persistentCount) && dynamic.size() == dynamicCount;
	const bool patch = enabled && !mQuarantined && stableLayout;
	if (!validate) mValidationCount = 0;
	if (validate && !mValidationWasEnabled) mValidationCount = 0;
	mValidationWasEnabled = validate;
	result.validationChecked = patch && (validateEveryUpdate || (validate && mValidationCount < 64));
	if (result.validationChecked) ++mValidationCount;
	result.fullRebuild = !patch;

	// Reference assembly precedes any edits so pending texture proxies retain
	// their complete published row, including flags, slot indices and emission.
	if (!patch || result.validationChecked)
	{
		mReference = base;
		transformReference(context, mReference);
		const size_t preservedCount = std::min(combined.size(), mReference.size());
		for (const uint32_t index : deferredIndices)
			if (index < preservedCount) mReference[index] = combined[index];
	}

	if (patch)
	{
		const bool useUniformRanges = uniformRanges != nullptr && NRIValidMaterialUniformRanges(*uniformRanges, base.size());
		const bool trackedValid = useUniformRanges && deferredIndices.empty() &&
			mTrackedOutputOwner == &combined && mTrackedOutputSize == base.size();
		if (!deferredIndices.empty() && &combined == mTrackedOutputOwner)
		{
			InvalidateTrackedOutput();
		}
		size_t uniformIndex = 0;
		size_t trackedIndex = 0;
		bool uniformEvaluated = false;
		nri_scene::MaterialData uniformCandidate;
		mDeferredMarks.resize(base.size(), 0);
		if (++mMarkGeneration == 0)
		{
			std::fill(mDeferredMarks.begin(), mDeferredMarks.end(), 0);
			mMarkGeneration = 1;
		}
		for (const uint32_t index : deferredIndices)
		{
			if (index < base.size())
			{
				mDeferredMarks[index] = mMarkGeneration;
				++result.preservedRows;
			}
		}

		bool precedingChanged = false;
		bool untrackedUniformWrite = false;
		for (size_t index = 0; index < base.size(); ++index)
		{
			if (useUniformRanges)
			{
				while (uniformIndex < uniformRanges->size() && index >=
					(size_t)(*uniformRanges)[uniformIndex].first + (*uniformRanges)[uniformIndex].count)
				{
					++uniformIndex;
					uniformEvaluated = false;
				}
			}
			if (mDeferredMarks[index] == mMarkGeneration)
			{
				precedingChanged = false;
				result.deferredRowsSkipped += detail;
				continue;
			}
			nri_scene::MaterialData candidate;
			if (useUniformRanges && uniformIndex < uniformRanges->size() && index >= (*uniformRanges)[uniformIndex].first)
			{
				if (!uniformEvaluated)
				{
					const size_t first = (*uniformRanges)[uniformIndex].first;
					uniformCandidate = base[first];
					transformRow(context, first, uniformCandidate);
					++result.evaluatedRows;
					uniformEvaluated = true;
				}
				candidate = uniformCandidate;
				++result.uniformRows;
				const auto range = (*uniformRanges)[uniformIndex];
				if (trackedValid && index == range.first && range.count >= 2)
				{
					while (trackedIndex < mTrackedUniformRanges.size() && mTrackedUniformRanges[trackedIndex].first < index)
						++trackedIndex;
					if (trackedIndex < mTrackedUniformRanges.size() &&
						mTrackedUniformRanges[trackedIndex].first == index &&
						mTrackedUniformRanges[trackedIndex].count == range.count)
					{
						if (EqualRows(&candidate, &mTrackedUniformRanges[trackedIndex].value, 1))
						{
							result.uniformRows += range.count - 1;
							precedingChanged = false;
							index += range.count - 1;
							continue;
						}
						std::fill_n(combined.begin() + index, range.count, candidate);
						mTrackedUniformRanges[trackedIndex].value = candidate;
						result.changedRows += range.count;
						result.copiedRows += range.count;
						if (!precedingChanged) ++result.dirtyRanges;
						precedingChanged = true;
						const size_t rangeEnd = index + range.count;
						if (rangeEnd > dynamicOffset)
						{
							const size_t dynStart = std::max(index, dynamicOffset);
							const size_t dynLen = rangeEnd - dynStart;
							std::fill_n(dynamic.begin() + (dynStart - dynamicOffset), dynLen, candidate);
							result.dynamicChanged = true;
							result.copiedRows += dynLen;
						}
						if (persistentCount != 0 && index < dynamicOffset && rangeEnd > staticCount)
						{
							const size_t persStart = std::max(index, staticCount);
							const size_t persLen = std::min(rangeEnd, dynamicOffset) - persStart;
							if (persistent != nullptr)
							{
								std::fill_n(persistent->begin() + (persStart - staticCount), persLen, candidate);
								result.copiedRows += persLen;
							}
							result.persistentChanged = true;
						}
						result.uniformRows += range.count - 1;
						index += range.count - 1;
						continue;
					}
				}
				if (segmentReuse && index == range.first && range.count >= NRIMaterialSegmentMinimumRows)
				{
					const bool observeSegments = detail || result.validationChecked;
					if (observeSegments) ++result.segments.attempts;
					if (NRIEqualUniformMaterialOutput(candidate, combined.data() + index, range.count,
						observeSegments ? &result.segments : nullptr))
					{
						if (observeSegments) { ++result.segments.hits; result.segments.reusedRows += range.count; }
						result.uniformRows += range.count - 1;
						precedingChanged = false;
						index += range.count - 1;
						continue;
					}
					if (observeSegments) result.segments.fallbackRows += range.count;
				}
			}
			else
			{
				candidate = base[index];
				transformRow(context, index, candidate);
				++result.evaluatedRows;
			}
			result.outputComparedRows += detail;
			if (EqualRows(&candidate, &combined[index], 1))
			{
				precedingChanged = false;
				continue;
			}
			combined[index] = candidate;
			if (useUniformRanges && uniformIndex < uniformRanges->size() && index >= (*uniformRanges)[uniformIndex].first)
				untrackedUniformWrite = true;
			++result.changedRows;
			++result.copiedRows;
			if (!precedingChanged) ++result.dirtyRanges;
			precedingChanged = true;
			if (index >= dynamicOffset)
			{
				dynamic[index - dynamicOffset] = candidate;
				result.dynamicChanged = true;
				++result.copiedRows;
			}
			else if (index >= staticCount)
			{
				if (persistent != nullptr)
				{
					(*persistent)[index - staticCount] = candidate;
					++result.copiedRows;
				}
				result.persistentChanged = true;
			}
		}
		if (untrackedUniformWrite && &combined == mTrackedOutputOwner)
			InvalidateTrackedOutput();
		result.changed = result.changedRows != 0;
		if (result.validationChecked)
		{
			// Compare the final combined payload AND both upload slices, including
			// IEEE float bits. Legacy float equality does not distinguish +/-0.
			result.validationMismatch =
				!EqualRows(combined.data(), mReference.data(), base.size()) ||
				(persistent != nullptr && persistentCount != 0 && !EqualRows(persistent->data(), mReference.data() + staticCount, persistentCount)) ||
				(dynamicCount != 0 && !EqualRows(dynamic.data(), mReference.data() + dynamicOffset, dynamicCount));
			if (result.validationMismatch)
			{
				mQuarantined = true;
				result.fullRebuild = true;
			}
		}
	}

	if (result.fullRebuild)
	{
		if (&combined == mTrackedOutputOwner) InvalidateTrackedOutput();
		result.changed = !stableLayout || result.validationMismatch ||
			!EqualRows(combined.data(), mReference.data(), base.size());
		if (!patch)
		{
			result.evaluatedRows = base.size();
			for (const uint32_t index : deferredIndices)
				if (index < std::min(combined.size(), base.size())) ++result.preservedRows;
		}
		if (result.changed)
		{
			combined = mReference;
			if (persistent != nullptr)
			{
				persistent->assign(combined.begin() + staticCount, combined.begin() + dynamicOffset);
				result.copiedRows += persistentCount;
			}
			dynamic.assign(combined.begin() + dynamicOffset, combined.end());
			result.changedRows = base.size();
			result.copiedRows += base.size() + dynamicCount;
			result.persistentChanged = persistentCount != 0;
			result.dynamicChanged = true;
			result.dirtyRanges = base.empty() ? 0 : 1;
		}
	}
	result.valid = true;
	return result;
}
