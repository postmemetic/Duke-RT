#include "hw_wall_sprite_backing.h"

#include "buildtiles.h"
#include "gamefuncs.h"
#include "hw_drawstructs.h"
#include "texinfo.h"
#include "texturemanager.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr double kPlaneTolerance = 1.e-4;
constexpr double kParallelCosine = 0.999961923; // Half a degree, including map angle rounding.
constexpr double kSkewCosine = 0.9659258262890683; // Fifteen degrees for near-wall markings.
constexpr double kAttachmentDistance = 2.0;
constexpr double kSkewEndpointDistance = 3.0;
// Recessed breakable walls can have a blocking mark placed in front of
// the closed sector (up to 4.25 units from the face in the E5L4 pyramid).
constexpr double kRecessedDistance = 5.0;
enum class AttachmentPass { Parallel, Skew, Recessed };

double Dot(const DVector2& a, const DVector2& b)
{
	return a.X * b.X + a.Y * b.Y;
}

bool SamePoint(const DVector2& a, const DVector2& b)
{
	return (a - b).LengthSquared() <= kPlaneTolerance * kPlaneTolerance;
}

bool OverlapsSpan(const walltype& candidate, const DVector2& a, const DVector2& span)
{
	const double t0 = Dot(candidate.pos - a, span);
	const double t1 = Dot(candidate.point2Wall()->pos - a, span);
	return std::max(t0, t1) > 0.0 && std::min(t0, t1) < span.LengthSquared();
}

bool SharesPlane(const walltype& candidate, const walltype& anchor, const DVector2& normal)
{
	const auto delta = candidate.delta();
	return delta.LengthSquared() > 1.e-8 &&
		Dot(delta.Rotated90CCW().Unit(), normal) >= kParallelCosine &&
		std::abs(Dot(candidate.pos - anchor.pos, normal)) <= kPlaneTolerance &&
		std::abs(Dot(candidate.point2Wall()->pos - anchor.pos, normal)) <= kPlaneTolerance;
}

void FindInitialReceivers(const tspritetype& sprite, const DVector2& a, const DVector2& span,
	AttachmentPass pass, std::vector<walltype*>& receivers)
{
	const bool allowSkew = pass != AttachmentPass::Parallel;
	const bool recessed = pass == AttachmentPass::Recessed;
	const double maxDistance = recessed ? kRecessedDistance : kAttachmentDistance;
	const double maxEndpointDistance = recessed ? kRecessedDistance : kSkewEndpointDistance;
	const auto facing = sprite.Angles.Yaw.ToVector();
	const double minAlignment = allowSkew ? kSkewCosine : kParallelCosine;
	double bestDistance = maxDistance;
	for (auto& candidate : sprite.sectp->walls)
	{
		const auto delta = candidate.delta();
		const double lengthSquared = delta.LengthSquared();
		if (!std::isfinite(lengthSquared) || lengthSquared <= 1.e-8) continue;
		const auto normal = delta.Rotated90CCW().Unit();
		const double alignment = Dot(normal, facing);
		if (!std::isfinite(alignment) || std::abs(alignment) < minAlignment ||
			((sprite.cstat & CSTAT_SPRITE_ONE_SIDE) && alignment <= 0.0)) continue;
		const double offset = Dot(sprite.pos.XY() - candidate.pos, normal);
		const double distance = std::abs(offset);
		if (!std::isfinite(distance) || distance > maxDistance ||
			(!allowSkew && distance > bestDistance + kPlaneTolerance) ||
			!OverlapsSpan(candidate, a, span)) continue;
		if (recessed)
		{
			// Do not reach through a wall or project across an open passage.
			auto* back = candidate.nextSector();
			if (offset < 0 || !back || candidate.portalflags != 0 ||
				(candidate.cstat & (CSTAT_WALL_MASKED | CSTAT_WALL_1WAY))) continue;
			double ceiling, floor;
			const auto point = sprite.pos.XY() - normal * offset;
			calcSlope(back, point.X, point.Y, &ceiling, &floor);
			if (!std::isfinite(ceiling) || !std::isfinite(floor) || ceiling < floor) continue;
		}
		if (allowSkew)
		{
			// A nearby center alone can attach a large tilted sprite that extends
			// far from the wall. Keep the entire authored footprint close to it.
			const double startDistance = std::abs(Dot(a - candidate.pos, normal));
			const double endDistance = std::abs(Dot(a + span - candidate.pos, normal));
			if (!std::isfinite(startDistance) || !std::isfinite(endDistance) ||
				startDistance > maxEndpointDistance || endDistance > maxEndpointDistance) continue;
		}
		if (allowSkew)
			bestDistance = std::min(bestDistance, distance);
		else if (distance < bestDistance - kPlaneTolerance)
		{
			receivers.clear();
			bestDistance = distance;
		}
		receivers.push_back(&candidate);
	}
	if (allowSkew && !receivers.empty())
	{
		// Resolve ties against the true minimum, independent of wall order.
		receivers.erase(std::remove_if(receivers.begin(), receivers.end(), [&](const walltype* candidate)
		{
			const auto normal = candidate->delta().Rotated90CCW().Unit();
			return std::abs(Dot(sprite.pos.XY() - candidate->pos, normal)) > bestDistance + kPlaneTolerance;
		}), receivers.end());
		const auto* anchor = receivers.front();
		const auto normal = anchor->delta().Rotated90CCW().Unit();
		for (const auto* receiver : receivers)
		{
			// Coplanar subdivisions are valid, but equally near distinct planes
			// provide no unambiguous support for a tilted marking.
			if (!SharesPlane(*receiver, *anchor, normal))
			{
				receivers.clear();
				return;
			}
		}
	}
}

bool CanCrossSeam(const walltype& seam, const walltype* pair, const DVector2& point,
	const HWWall& quad)
{
	if (pair == nullptr || seam.nextSector() == nullptr || pair->nextWall() != &seam ||
		pair->sector != seam.nextsector || pair->nextsector != seam.sector ||
		seam.portalflags != 0 || pair->portalflags != 0 ||
		((seam.cstat | pair->cstat) & (CSTAT_WALL_MASKED | CSTAT_WALL_1WAY)) != 0 ||
		!SamePoint(seam.pos, pair->point2Wall()->pos) ||
		!SamePoint(seam.point2Wall()->pos, pair->pos))
		return false;

	double ceiling, floor, nextCeiling, nextFloor;
	calcSlope(seam.sectorp(), point.X, point.Y, &ceiling, &floor);
	calcSlope(seam.nextSector(), point.X, point.Y, &nextCeiling, &nextFloor);
	// Records retain the original full-height projector. Only continue when the
	// whole artwork fits the opening at this seam; partial-height continuation
	// would need a separately clipped projector for the new receiver.
	return std::isfinite(ceiling) && std::isfinite(floor) &&
		std::isfinite(nextCeiling) && std::isfinite(nextFloor) &&
		std::max(ceiling, nextCeiling) <= -quad.ztop[0] + kPlaneTolerance &&
		std::min(floor, nextFloor) >= -quad.zbottom[0] - kPlaneTolerance;
}

walltype* FindContinuation(const walltype& receiver, bool atEnd, const walltype& anchor,
	const DVector2& normal, const DVector2& a, const DVector2& span, const HWWall& quad)
{
	const auto point = atEnd ? receiver.point2Wall()->pos : receiver.pos;
	const double along = Dot(point - a, span);
	if (along <= 0.0 || along >= span.LengthSquared()) return nullptr;

	auto* candidate = atEnd ? receiver.point2Wall() : receiver.lastWall();
	std::vector<walltype*> visited;
	while (candidate != nullptr)
	{
		if (!SamePoint(atEnd ? candidate->pos : candidate->point2Wall()->pos, point) ||
			std::find(visited.begin(), visited.end(), candidate) != visited.end())
			return nullptr;
		visited.push_back(candidate);
		if (SharesPlane(*candidate, anchor, normal))
			return OverlapsSpan(*candidate, a, span) ? candidate : nullptr;

		// Walk the sector fan at this endpoint, staying on the visible side of
		// the original backing plane. Never cross the backing wall itself or
		// follow a portal elsewhere in the sector to an unrelated wall.
		const auto otherPoint = atEnd ? candidate->point2Wall()->pos : candidate->pos;
		if (Dot(otherPoint - anchor.pos, normal) <= kPlaneTolerance) return nullptr;
		auto* pair = candidate->nextWall();
		if (!CanCrossSeam(*candidate, pair, point, quad)) return nullptr;
		candidate = atEnd ? pair->point2Wall() : pair->lastWall();
	}
	return nullptr;
}

void CollectConnectedWallSegments(std::vector<walltype*>& receivers, const DVector2& a,
	const DVector2& span, const HWWall& quad)
{
	const size_t seedCount = receivers.size();
	for (size_t seed = 0; seed < seedCount; ++seed)
	{
		const auto* anchor = receivers[seed];
		const auto normal = anchor->delta().Rotated90CCW().Unit();
		std::vector<walltype*> pending = { receivers[seed] };
		for (size_t index = 0; index < pending.size(); ++index)
		{
			for (bool atEnd : { false, true })
			{
				auto* next = FindContinuation(*pending[index], atEnd, *anchor, normal, a, span, quad);
				if (next == nullptr || std::find(receivers.begin(), receivers.end(), next) != receivers.end())
					continue;
				receivers.push_back(next);
				pending.push_back(next);
			}
		}
	}
}

bool BacksSwitchHeight(const walltype& wall, const DVector2 (&ends)[2], const HWWall& quad)
{
	const auto* next = wall.nextSector();
	if (!next) return true;

	// On a two-sided wall, the entire overlapping portion must face solid
	// upper or lower wall, including at both ends of a sloping opening.
	double ceiling[2], floor[2];
	for (int i = 0; i < 2; ++i)
	{
		auto point = NearestPointOnWall(ends[i].X, ends[i].Y, &wall);
		calcSlope(next, point, &ceiling[i], &floor[i]);
	}
	return -quad.zbottom[0] <= std::min(ceiling[0], ceiling[1]) ||
		-quad.ztop[0] >= std::max(floor[0], floor[1]);
}

bool BelowSolidFloor(const tspritetype& sprite, const sectortype& sector, const DVector2 (&ends)[2])
{
	if ((sector.floorstat & (CSTAT_SECTOR_SKY | CSTAT_SECTOR_METHOD)) ||
		sector.portalflags == PORTAL_SECTOR_FLOOR || sector.portalflags == PORTAL_SECTOR_FLOOR_REFLECT ||
		sector.portalflags == PORTAL_SECTOR_GEOMETRY) return false;

	const auto* texture = TexMan.GetGameTexture(sprite.spritetexture());
	if (!texture || !texture->isValid()) return false;
	float top, bottom;
	GetWallSpriteZBounds(sprite, *texture, top, bottom);
	// Build Z increases downward. The whole flat switch must be buried,
	// including its higher edge, across the slope of its owning sector.
	return top >= std::max(getflorzofslopeptr(&sector, ends[0]), getflorzofslopeptr(&sector, ends[1]));
}
}

void FindWallDecalReceivers(const tspritetype& sprite, const HWWall& quad,
	std::vector<walltype*>& receivers)
{
	receivers.clear();
	const DVector2 a(quad.glseg.x1, -quad.glseg.y1);
	const DVector2 b(quad.glseg.x2, -quad.glseg.y2);
	const auto span = b - a;
	const double spanSquared = span.LengthSquared();
	if (sprite.sectp == nullptr || !std::isfinite(spanSquared) || spanSquared <= 1.e-8 ||
		!std::isfinite(quad.ztop[0]) || !std::isfinite(quad.zbottom[0]) ||
		quad.ztop[0] <= quad.zbottom[0]) return;
	// Preserve the authored attachment envelope, including cracks moved away
	// from the wall by gameplay initialization. Pick the initial plane locally.
	FindInitialReceivers(sprite, a, span, AttachmentPass::Parallel, receivers);
	// Some authored cracks are slightly tilted relative to their backing wall.
	// Relax only initial attachment; continuation must still share one plane.
	if (receivers.empty()) FindInitialReceivers(sprite, a, span, AttachmentPass::Skew, receivers);
	if (receivers.empty() && (sprite.cstat & CSTAT_SPRITE_ONE_SIDE) && (sprite.cstat & CSTAT_SPRITE_BLOCK))
		FindInitialReceivers(sprite, a, span, AttachmentPass::Recessed, receivers);

	CollectConnectedWallSegments(receivers, a, span, quad);
}

bool SwitchNeedsFlatSprite(tspritetype* sprite, sectortype* sector, float actorAlpha)
{
	if ((sprite->cstat & (CSTAT_SPRITE_ALIGNMENT_MASK | CSTAT_SPRITE_ONE_SIDE)) !=
		(CSTAT_SPRITE_ALIGNMENT_WALL | CSTAT_SPRITE_ONE_SIDE) || !GetExtInfo(sprite->spritetexture()).switchindex)
		return false;

	constexpr double edgeTolerance = 3 * maptoworld;
	// Allow one scaled art texel between the switch and its backing plane.
	const double maxGap = std::max(edgeTolerance, sprite->scale.X);
	const auto switchBack = sprite->Angles.Yaw + DAngle180;
	DVector2 ends[2];
	GetWallSpritePosition(sprite, sprite->pos.XY(), ends, true);
	if (BelowSolidFloor(*sprite, *sector, ends)) return true;
	for (auto& wall : sector->walls)
	{
		auto tangent = wall.delta();
		const double length = tangent.MakeUnit();
		if (length == 0) continue;
		const auto normal = tangent.Rotated90CCW();
		const auto a = ends[0] - wall.pos, b = ends[1] - wall.pos;
		if (std::abs(a.dot(normal)) > maxGap || std::abs(b.dot(normal)) > maxGap) continue;
		const auto [left, right] = std::minmax({ a.dot(tangent), b.dot(tangent) });
		if (right < -edgeTolerance || left > length + edgeTolerance ||
			absangle(wall.normalAngle(), switchBack) > DAngle360 / 1024) continue;
		const bool fits = left >= -edgeTolerance && right <= length + edgeTolerance;
		if (fits && !wall.nextSector()) return true;

		HWWall quad = {};
		if (!quad.PrepareWallSprite(nullptr, sprite, sector, &actorAlpha) || !BacksSwitchHeight(wall, ends, quad)) continue;
		if (fits) return true;

		// A switch can straddle a seam in a continuous backing wall. Follow
		// connected segments only as far as the switch extends along the wall.
		std::vector<walltype*> segments = { &wall };
		CollectConnectedWallSegments(segments, wall.pos + tangent * left, tangent * (right - left), quad);
		double coveredLeft = 0, coveredRight = length;
		for (size_t i = 1; i < segments.size(); ++i)
		{
			const auto& segment = *segments[i];
			if (!BacksSwitchHeight(segment, ends, quad)) break;
			coveredLeft = std::min(coveredLeft, (segment.pos - wall.pos).dot(tangent));
			coveredRight = std::max(coveredRight, (segment.point2Wall()->pos - wall.pos).dot(tangent));
			if (left >= coveredLeft - edgeTolerance && right <= coveredRight + edgeTolerance) return true;
		}
	}
	return false;
}
