#define RAPIDJSON_48BITPOINTER_OPTIMIZATION 0
#include <rapidjson/document.h>
#include "nri_voxel_load_overrides.h"

#include "model_kvx.h"
#include "voxels.h"

#include <algorithm>
#include <string_view>
#include <unordered_set>

namespace
{
// KVX offsets are relative to a mip's slab data. Each slab begins with z, length, and face flags.
uint8_t* FindCell(const FVoxel& voxel, const rapidjson::Value& point)
{
	if (!point.IsArray() || point.Size() != 4)
		return nullptr;
	for (const auto& component : point.GetArray())
		if (!component.IsInt() || component.GetInt() < 0)
			return nullptr;

	const int level = point[0].GetInt(), x = point[1].GetInt(), y = point[2].GetInt(), z = point[3].GetInt();
	if (level >= voxel.NumMips)
		return nullptr;
	const auto& mip = voxel.Mips[level];
	if (x >= mip.SizeX || y >= mip.SizeY || z >= mip.SizeZ || mip.OffsetX == nullptr)
		return nullptr;
	const auto* offsets = mip.OffsetXY + size_t(x) * (size_t(mip.SizeY) + 1);
	const int64_t start = int64_t(mip.OffsetX[x]) + offsets[y];
	const int64_t stop = int64_t(mip.OffsetX[x]) + offsets[y + 1];
	if (start < 0 || stop < start || stop > mip.OffsetX[mip.SizeX])
		return nullptr;
	uint8_t* data = mip.GetSlabData(false);
	for (int64_t pos = start; stop - pos >= 3; )
	{
		const int top = data[pos], length = data[pos + 1];
		if (3 + length > stop - pos)
			return nullptr;
		if (z >= top && z - top < length)
			return data + pos + 3 + (z - top);
		pos += 3 + length;
	}
	return nullptr;
}

bool GetOccupiedSlots(const FVoxel& voxel, std::array<bool, 256>& used)
{
	for (int level = 0; level < voxel.NumMips; ++level)
	{
		const auto& mip = voxel.Mips[level];
		if (!mip.OffsetX)
			continue;
		const uint8_t* data = mip.GetSlabData(false);
		const int size = mip.OffsetX[mip.SizeX];
		for (int pos = 0; pos < size; )
		{
			if (size - pos < 3 || data[pos + 1] > size - pos - 3)
				return false;
			const int length = data[pos + 1];
			for (int i = 0; i < length; ++i)
				used[data[pos + 3 + i]] = true;
			pos += 3 + length;
		}
	}
	return true;
}
}

bool nri_scene::PrepareVoxelLoadEdits(const rapidjson::Value& overrides, const std::string& sourceHash,
	const FVoxel& voxel, VoxelLoadEdits& edits, std::string& error)
{
	if (!overrides.IsObject() || overrides.MemberCount() != 2 || !overrides.HasMember("sourceHash") ||
		!overrides.HasMember("splits") || !overrides["sourceHash"].IsString() || !overrides["splits"].IsArray())
	{
		error = "voxelOverrides requires sourceHash and a splits array.";
		return false;
	}
	const auto& hash = overrides["sourceHash"];
	if (std::string_view(hash.GetString(), hash.GetStringLength()) != sourceHash)
	{
		error = "sourceHash does not match the original KVX.";
		return false;
	}
	const auto& splits = overrides["splits"];
	std::array<bool, 256> used{};
	if (splits.Empty() || splits.Size() > used.size() || !GetOccupiedSlots(voxel, used))
	{
		error = "Invalid split count or KVX slab layout.";
		return false;
	}

	std::copy_n(voxel.Palette.Data(), edits.palette.size(), edits.palette.begin());
	std::array<bool, 256> assigned{};
	std::unordered_set<uint8_t*> selected;
	for (const auto& split : splits.GetArray())
	{
		if (!split.IsObject() || split.MemberCount() != 3 || !split.HasMember("from") ||
			!split.HasMember("to") || !split.HasMember("cells") || !split["from"].IsUint() ||
			!split["to"].IsUint() || !split["cells"].IsArray() || split["cells"].Empty())
		{
			error = "Each split requires from, to, and a nonempty cells array.";
			return false;
		}
		const unsigned from = split["from"].GetUint(), to = split["to"].GetUint();
		if (from >= used.size() || to >= used.size() || used[to] || assigned[to])
		{
			error = "Split slots must be in range and each destination must be unused and unique.";
			return false;
		}
		assigned[to] = true;
		std::copy_n(voxel.Palette.Data() + 3 * from, 3, edits.palette.begin() + 3 * to);
		for (const auto& point : split["cells"].GetArray())
		{
			uint8_t* cell = FindCell(voxel, point);
			if (!cell || *cell != from || !selected.insert(cell).second)
			{
				error = "A split cell is missing, repeated, or has a different original palette index.";
				return false;
			}
			edits.cells.emplace_back(cell, uint8_t(to));
		}
	}
	return true;
}
