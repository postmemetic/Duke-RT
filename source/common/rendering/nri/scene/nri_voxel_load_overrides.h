#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <rapidjson/fwd.h>

struct FVoxel;

namespace nri_scene
{
struct VoxelLoadEdits
{
	std::array<uint8_t, 768> palette;
	std::vector<std::pair<uint8_t*, uint8_t>> cells;
};

// Plan all writes against the freshly decoded KVX. The caller commits them only after
// the accompanying material policy has also validated against the resulting palette.
bool PrepareVoxelLoadEdits(const rapidjson::Value& overrides, const std::string& sourceHash,
	const FVoxel& voxel, VoxelLoadEdits& edits, std::string& error);
}
