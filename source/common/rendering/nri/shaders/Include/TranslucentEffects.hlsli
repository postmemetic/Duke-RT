#ifndef RAZE_NRI_TRANSLUCENT_EFFECTS_HLSLI
#define RAZE_NRI_TRANSLUCENT_EFFECTS_HLSLI

#include "RaytracingShared.hlsli"

// Effect sprites share the live scene's geometry/material uploads, but do not
// own opaque depth, lighting or denoiser guides. Keep their premultiplied
// palette colors separate from scene radiance: exposure and tone mapping
// before the alpha blend would wash out the background behind white effects.
float4 SampleTranslucentEffect(MaterialData material, float2 uv)
{
	if (material.textureIndex >= MAX_SCENE_TEXTURES) return 0.0;
	const bool indexed = (material.flags & MATERIAL_FLAG_INDEXED) != 0u;
	const bool clampUv = (material.flags & MATERIAL_FLAG_SPRITE) != 0u;
	const uint textureIndex = NonUniformResourceIndex(material.textureIndex);
	float4 color = indexed
		? (clampUv
			? gSceneTextures[textureIndex].SampleLevel(gPointClamp, uv, 0.0)
			: gSceneTextures[textureIndex].SampleLevel(gPointWrap, uv, 0.0))
		: (clampUv
			? gSceneTextures[textureIndex].SampleLevel(gLinearClamp, uv, 0.0)
			: gSceneTextures[textureIndex].SampleLevel(gLinearWrap, uv, 0.0));
	float coverage = saturate(color.a);
	if (indexed)
	{
		const uint paletteIndex = (uint)round(saturate(color.r) * 255.0);
		if (paletteIndex == 0u && (material.flags & MATERIAL_FLAG_ALPHA_CLIP) != 0u) return 0.0;
		const float2 paletteUv = float2((paletteIndex + 0.5) / 256.0,
			(min(material.paletteIndex, 255u) + 0.5) / 256.0);
		color = gPaletteLookup.SampleLevel(gPointClamp, paletteUv, 0.0);
		coverage = 1.0;
	}
	return float4(color.rgb * material.lightLevel, coverage * saturate(material.alpha));
}

float4 ResolveTranslucentEffects(uint2 pixelPos)
{
	// Composition publishes scene counts only when this frame has effects.
	if (gTraceConstants.SceneInstanceCount == 0u) return 0.0;
	const float2 resolution = float2(gTraceConstants.RenderWidth, gTraceConstants.RenderHeight);
	const float2 jitter = gReprojectionDataBuffer[0].currentJitter;
	float2 ndc = ((float2(pixelPos) + 0.5 + jitter) / resolution) * 2.0 - 1.0;
	ndc.y = -ndc.y;
	const float3 direction = normalize(gTraceConstants.CameraForward +
		ndc.x * gTraceConstants.TanHalfFovX * gTraceConstants.CameraRight +
		ndc.y * gTraceConstants.TanHalfFovY * gTraceConstants.CameraUp);
	// ViewZ is half-precision axial depth. A store can round down by almost
	// a full representable step, clipping alternating rows of floor artwork.
	// Extend the query for flat sprites only. Other effects keep the original
	// half-step allowance plus the wall attachment nudge.
	const float viewZ = abs(gViewZInput.Load(int3(pixelPos, 0)).x);
	const float depthStep = exp2(floor(log2(max(viewZ, 1.0))) - 10.0);
	const float depthAllowance = 0.5 * depthStep + 0.02;
	const float axialScale = max(dot(direction, gTraceConstants.CameraForward), 1e-4);
	const float effectDistance = (viewZ + depthAllowance) / axialScale;
	const float maxDistance = (viewZ + max(depthStep, depthAllowance)) / axialScale;
	// BuildGeometry assigns a separate material row to each captured surface.
	// Remember occurrences rather than advancing ray depth: separate impact
	// rings can occupy exactly the same plane, while their two triangles must
	// still blend only once at a shared edge.
	uint2 blendedSurfaces[32];
	float transmittance = 1.0;
	float3 premultipliedColor = 0.0;
	[loop]
	for (uint layer = 0u; layer < 32u && transmittance > 1.0 / 255.0 && 1e-4 < maxDistance; ++layer)
	{
		RayDesc ray = { gTraceConstants.CameraPos, 1e-4, direction, maxDistance };
		RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
		query.TraceRayInline(gWorldTlas, RAY_FLAG_NONE, NRI_TLAS_MASK_TRANSLUCENT_EFFECT, ray);
		float4 nearestColor = 0.0;
		uint2 nearestSurface = 0u;
		float nearestDistance = maxDistance;
		while (query.Proceed())
		{
			if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
			const uint instanceId = query.CandidateInstanceID();
			if (instanceId >= gTraceConstants.SceneInstanceCount) continue;
			const SceneInstanceData instance = gSceneInstances[instanceId];
			const uint dataSource = GetSceneInstanceDataSource(instance);
			const bool voxel = dataSource == SCENE_DATA_SOURCE_PERSISTENT_VOXEL;
			const uint primitiveIndex = ResolvePrimitiveIndex(instance, query.CandidatePrimitiveIndex());
			if (voxel)
			{
				if (!VoxelPrimitiveRangeFits(gPersistentVoxelPrimitives, gVoxelPagePrimitives, primitiveIndex, 1u)) continue;
			}
			else if (dataSource == SCENE_DATA_SOURCE_STATIC)
			{
				if (primitiveIndex >= gTraceConstants.StaticPrimitiveCount) continue;
			}
			else if (dataSource == SCENE_DATA_SOURCE_DYNAMIC)
			{
				if (primitiveIndex >= gTraceConstants.DynamicPrimitiveCount) continue;
			}
			else continue;
			const PrimitiveData primitive = GetPrimitiveData(dataSource, primitiveIndex);
			if (RejectScenePrimitiveWorkload(primitive.flags, NRI_TLAS_MASK_MAIN, false)) continue;
			if (ShouldGatePrimaryVisibleChunks() &&
				dataSource == SCENE_DATA_SOURCE_STATIC &&
				!IsVisibleChunk(ResolveVisibilityChunk(instance, primitive))) continue;
			const uint materialIndex = ResolvePrimitiveMaterialIndex(instance, primitive);
			if (materialIndex >= GetMaterialCount(dataSource)) continue;
			const MaterialData material = GetMaterialData(materialIndex, dataSource);
			if ((material.flags & MATERIAL_FLAG_TRANSLUCENT_EFFECT) == 0u) continue;
			if ((material.flags & MATERIAL_FLAG_ONE_WAY) != 0u)
			{
				const float3 geometricNormal = TransformSceneInstanceNormal(instance, primitive.normal, false);
				if (dot(normalize(geometricNormal), direction) > 0.0) continue;
			}
			// A voxel's palette can span many material rows. Blend its nearest
			// visible face once, just as the sprite contributes one layer.
			uint surfaceMaterial = materialIndex;
			if (voxel) surfaceMaterial = instance.materialBase;
			else if ((material.flags & MATERIAL_FLAG_TRANSLUCENT_VOXEL_PALETTE_ROWS) != 0u)
			{
				const uint2 texel = uint2(primitive.uv0 * 16.0);
				surfaceMaterial -= texel.y * 16u + texel.x;
			}
			const uint2 surface = uint2(instanceId, surfaceMaterial);
			bool alreadyBlended = false;
			[loop]
			for (uint previous = 0u; previous < layer; ++previous)
				alreadyBlended = alreadyBlended || all(blendedSurfaces[previous] == surface);
			if (alreadyBlended) continue;
			const float distance = query.CandidateTriangleRayT();
			if (distance > nearestDistance) continue;
			const uint flatSprite = MATERIAL_FLAG_FLAT | MATERIAL_FLAG_SPRITE;
			if (distance > effectDistance && (material.flags & flatSprite) != flatSprite) continue;
			// Select in software so committing a hit cannot prune equal-depth
			// candidates before the stable surface-key tie-break sees them.
			if (nearestColor.a > 0.0 && distance == nearestDistance &&
				(surface.x > nearestSurface.x || (surface.x == nearestSurface.x && surface.y >= nearestSurface.y))) continue;
			const float2 bary = query.CandidateTriangleBarycentrics();
			const float2 uv = primitive.uv0 * (1.0 - bary.x - bary.y) + primitive.uv1 * bary.x + primitive.uv2 * bary.y;
			const float4 color = SampleTranslucentEffect(material, uv);
			if (color.a <= 0.0) continue;
			nearestColor = color;
			nearestSurface = surface;
			nearestDistance = distance;
		}
		if (nearestColor.a <= 0.0) break;
		premultipliedColor += transmittance * nearestColor.a * nearestColor.rgb;
		transmittance *= 1.0 - nearestColor.a;
		blendedSurfaces[layer] = nearestSurface;
	}
	return float4(premultipliedColor, 1.0 - transmittance);
}

#endif
