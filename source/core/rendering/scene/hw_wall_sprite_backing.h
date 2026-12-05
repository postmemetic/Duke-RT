#pragma once

#include <vector>

struct tspritetype;
struct sectortype;
class HWWall;
struct walltype;

// Find the nearest backing walls, including contiguous coplanar receivers
// reached through ordinary sector seams inside the projected artwork.
void FindWallDecalReceivers(const tspritetype& sprite, const HWWall& quad,
	std::vector<walltype*>& receivers);

// Preserve the flat art of one-sided switches embedded in solid map geometry.
bool SwitchNeedsFlatSprite(tspritetype* sprite, sectortype* sector, float actorAlpha);
