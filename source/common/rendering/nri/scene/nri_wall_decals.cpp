#include "nri_wall_decals.h"

#include "nri_scene_bridge.h"
#include "nri_material_palette.h"
#include "nri_wall_decal_projection.h"
#include "hw_wall_sprite_backing.h"
#include "coreactor.h"
#include "gamecontrol.h"
#include "hw_voxels.h"
#include "texinfo.h"
#include "buildtiles.h"
#include "texturemanager.h"

#include <algorithm>

EXTERN_CVAR(Bool, r_voxels)

namespace nri_scene
{
namespace
{
bool IsCandidate(const spritetypebase& sprite)
{
	return sprite.sectp != nullptr && sprite.scale.X > 0.0 && sprite.scale.Y > 0.0 &&
		(sprite.cstat & CSTAT_SPRITE_INVISIBLE) == 0 &&
		(sprite.cstat & CSTAT_SPRITE_TRANSLUCENT) != 0 &&
		(sprite.cstat & CSTAT_SPRITE_ALIGNMENT_MASK) == CSTAT_SPRITE_ALIGNMENT_WALL;
}

float RelativeDecalLight(float decalLight, const walltype& receiver)
{
	const float wallLight = ComputeBuildLightLevel(receiver.shade, receiver.pal);
	// A bottom-swapped wall can supply two differently shaded bands to one
	// projector. Only use a relative shade when the backing is unambiguous.
	const auto* back = receiver.nextWall();
	if ((receiver.cstat & CSTAT_WALL_BOTTOM_SWAP) && back &&
		ComputeBuildLightLevel(back->shade, back->pal) != wallLight)
		return 1.0f;

	return decalLight == wallLight ? 1.0f : decalLight / std::max(wallLight, 1.0f / 255.0f);
}
}

void CaptureWallDecals(HWDrawInfo& view, std::vector<WallDecalCapture>& decals)
{
	decals.clear();
	if (gi == nullptr) return;
	tspriteArray sprites = {};
	TSpriteIterator<DCoreActor> iterator;
	while (DCoreActor* actor = iterator.Next())
	{
		if (actor->exists() && (actor->ObjectFlags & OF_EuthanizeMe) == 0 && IsCandidate(actor->spr))
			renderAddTsprite(sprites, actor);
	}
	const auto& vp = view.Viewpoint;
	gi->processSprites(sprites, DVector3(vp.Pos.X, -vp.Pos.Y, -vp.Pos.Z), DAngle::fromBam(vp.RotAngle), vp.TicFrac);
	std::vector<walltype*> receivers;
	for (unsigned i = 0; i < sprites.Size(); ++i)
	{
		auto* sprite = sprites.get(i);
		auto* actor = sprite->ownerActor;
		if (actor == nullptr || !IsCandidate(*sprite)) continue;
		auto texid = sprite->spritetexture();
		if (!(sprite->cstat2 & CSTAT2_SPRITE_NOANIMATE))
			tileUpdatePicnum(texid, actor->GetIndex() & 16383);
		sprite->setspritetexture(texid);
		if (!texid.isValid()) continue;
		if (r_voxels && !(actor->sprext.renderflags & SPREXT_NOTMD) &&
			!(sprite->cstat2 & CSTAT2_SPRITE_NOMODEL))
		{
			const auto voxel = GetExtInfo(texid).tiletovox;
			if (voxel >= 0 && voxmodels[voxel] != nullptr) continue;
		}
		if (sprite->cstat2 & CSTAT2_SPRITE_FULLBRIGHT) sprite->shade = -127;
		// Standalone effects already contribute their own translucent geometry.
		if (sprite->shade <= -127 || actor->IsStandaloneTranslucentEffect()) continue;
		if (actor->sprext.renderflags & SPREXT_AWAY1)
			sprite->pos += sprite->Angles.Yaw.ToVector() * 0.125;
		else if (actor->sprext.renderflags & SPREXT_AWAY2)
			sprite->pos -= sprite->Angles.Yaw.ToVector() * 0.125;

		HWWall quad = {};
		if (!quad.PrepareWallSprite(nullptr, sprite, sprite->sectp) ||
			quad.alpha <= 0.0f || quad.alpha >= 0.999f ||
			quad.RenderStyle.BlendOp != STYLEOP_Add || quad.RenderStyle.SrcAlpha != STYLEALPHA_Src ||
			quad.RenderStyle.DestAlpha != STYLEALPHA_InvSrc || quad.RenderStyle.Flags != 0)
			continue;
		FindWallDecalReceivers(*sprite, quad, receivers);
		if (receivers.empty()) continue;

		WallDecalCapture capture = {};
		auto& data = capture.projection;
		if (!BuildWallDecalProjection(quad.glseg.x1, quad.glseg.y1, quad.glseg.x2, quad.glseg.y2,
			quad.zbottom[0], quad.ztop[0], quad.tcs[HWWall::LOLFT].u, quad.tcs[HWWall::LORGT].u,
			quad.tcs[HWWall::LOLFT].v, quad.tcs[HWWall::UPLFT].v, data))
			continue;
		data.actorIndex = actor->GetIndex();
		data.alpha = quad.alpha;
		capture.source.material = MakeMaterialRef(quad.texture, quad.palette, quad.shade, quad.alpha,
			MaterialFlag_Sprite | MaterialFlag_AlphaClip);
		capture.source.provenance.actorIndex = actor->GetIndex();
		capture.source.provenance.sourceType = SurfaceSourceType::DrawListWall;
		// A single mark can span several collinear map walls. Give each exact
		// receiver the same projector, without painting adjacent corners/planes.
		const float decalLight = ComputeBuildLightLevel(quad.shade, quad.palette);
		for (const auto* receiver : receivers)
		{
			// The ray tracer lights both layers together. Preserve the authored
			// contrast between the paint and its backing without baking in room light.
			data.lightLevel = RelativeDecalLight(decalLight, *receiver);
			const auto unitNormal = receiver->delta().Rotated90CCW().Unit();
			data.plane[0] = (float)unitNormal.X;
			data.plane[2] = (float)-unitNormal.Y;
			data.plane[3] = (float)-(receiver->pos.X * unitNormal.X + receiver->pos.Y * unitNormal.Y);
			data.wallIndex = wall.IndexOf(receiver);
			data.sectorIndex = receiver->sector;
			capture.source.provenance.sectorIndex = data.sectorIndex;
			capture.source.provenance.wallIndex = data.wallIndex;
			decals.push_back(capture);
		}
	}
	// Map/actor order is stable across viewpoints, including overlapping marks.
	std::sort(decals.begin(), decals.end(), [](const auto& a, const auto& b)
	{
		if (a.projection.wallIndex != b.projection.wallIndex)
			return a.projection.wallIndex < b.projection.wallIndex;
		return a.projection.actorIndex < b.projection.actorIndex;
	});
}
}
