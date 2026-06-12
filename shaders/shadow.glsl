#ifdef ENABLE_INLINE_RT_SHADOW
#extension GL_EXT_ray_query : enable
#endif

#include "lighting.glsl"
#include "perFrameShading.glsl"

#define SHADOW_LIT 1.0
#define SHADOWED 0.0
#define SHADOW_EPSILON 0.000001
#define SHADOW_MODE_SHADOW_MAP 0
#define SHADOW_MODE_SINGLE_SHADOW_MAP 1
#define SHADOW_MODE_VIRTUAL_SHADOW_MAP 2
#define SHADOW_MODE_INLINE_RT 3
#define SHADOW_MODE_DISABLED 4

#ifdef ENABLE_INLINE_RT_SHADOW
layout(set = 3, binding = 0) uniform accelerationStructureEXT tlas;
#endif

const vec2 kPoissonDisk16[16] = vec2[](
    vec2(-0.94201624, -0.39906216),
    vec2( 0.94558609, -0.76890725),
    vec2(-0.09418410, -0.92938870),
    vec2( 0.34495938,  0.29387760),
    vec2(-0.91588581,  0.45771432),
    vec2(-0.81544232, -0.87912464),
    vec2(-0.38277543,  0.27676845),
    vec2( 0.97484398,  0.75648379),
    vec2( 0.44323325, -0.97511554),
    vec2( 0.53742981, -0.47373420),
    vec2(-0.26496911, -0.41893023),
    vec2( 0.79197514,  0.19090188),
    vec2(-0.24188840,  0.99706507),
    vec2(-0.81409955,  0.91437590),
    vec2( 0.19984126,  0.78641367),
    vec2( 0.14383161, -0.14100790)
);

float getShadowBias(vec4 shadowCoord, float texelRadius)
{
    float depthScale = clamp(shadowCoord.z, 0.0, 1.0);
    return max(0.00035, 0.00025 * texelRadius + depthScale * 0.00015);
}

bool isInsideShadowMap(vec3 shadowPos)
{
    return all(greaterThanEqual(shadowPos, vec3(0.0))) && all(lessThanEqual(shadowPos, vec3(1.0)));
}

float sampleShadowCompare(vec4 shadowCoord, vec2 offset, int shadowMapTexture, float bias)
{
    if (!isInsideShadowMap(shadowCoord.xyz)) {
        return SHADOW_LIT;
    }

    float closestDepth = texture(scene_textures[shadowMapTexture], shadowCoord.xy + offset).r;
    return closestDepth + bias < shadowCoord.z ? SHADOWED : SHADOW_LIT;
}

float filterPCF(vec4 shadowCoord, int shadowMapTexture, float radiusTexels)
{
    ivec2 texDim = textureSize(scene_textures[shadowMapTexture], 0);
    vec2 texelSize = 1.0 / vec2(texDim);
    float bias = getShadowBias(shadowCoord, radiusTexels);
    float sum = 0.0;

    for (int i = 0; i < 16; ++i) {
        sum += sampleShadowCompare(shadowCoord, kPoissonDisk16[i] * texelSize * radiusTexels, shadowMapTexture, bias);
    }

    return sum / 16.0;
}

float findAverageBlockerDepth(vec4 shadowCoord, int shadowMapTexture, float searchRadiusTexels, out int blockerCount)
{
    ivec2 texDim = textureSize(scene_textures[shadowMapTexture], 0);
    vec2 texelSize = 1.0 / vec2(texDim);
    float bias = getShadowBias(shadowCoord, searchRadiusTexels);
    float blockerDepthSum = 0.0;
    blockerCount = 0;

    for (int i = 0; i < 16; ++i) {
        float depth = texture(scene_textures[shadowMapTexture], shadowCoord.xy + kPoissonDisk16[i] * texelSize * searchRadiusTexels).r;
        if (depth + bias < shadowCoord.z) {
            blockerDepthSum += depth;
            blockerCount++;
        }
    }

    return blockerCount > 0 ? blockerDepthSum / float(blockerCount) : 0.0;
}

float filterPCSS(vec4 shadowCoord, int shadowMapTexture, float lightSizeTexels)
{
    if (!isInsideShadowMap(shadowCoord.xyz)) {
        return SHADOW_LIT;
    }

    int blockerCount = 0;
    float searchRadius = clamp(lightSizeTexels * (shadowCoord.z - 0.02), 1.5, 24.0);
    float avgBlockerDepth = findAverageBlockerDepth(shadowCoord, shadowMapTexture, searchRadius, blockerCount);
    if (blockerCount == 0) {
        return SHADOW_LIT;
    }

    float receiverDepth = max(shadowCoord.z, SHADOW_EPSILON);
    float penumbra = (receiverDepth - avgBlockerDepth) / max(avgBlockerDepth, SHADOW_EPSILON);
    float filterRadius = clamp(penumbra * lightSizeTexels * 24.0, 1.0, 18.0);
    return filterPCF(shadowCoord, shadowMapTexture, filterRadius);
}

vec4 worldToShadowCoord(mat4 shadowMatrix, vec3 worldPos)
{
    vec4 clipPos = shadowMatrix * vec4(worldPos, 1.0);
    vec3 ndcPos = clipPos.xyz / clipPos.w;
    return vec4(ndcPos.xy * 0.5 + 0.5, ndcPos.z, clipPos.w);
}

int selectCascade(in Light light, vec3 worldPos)
{
    float viewDepth = abs((per_frame.view * vec4(worldPos, 1.0)).z);
    int cascadeCount = clamp(int(light.info.w + 0.5), 1, 4);
    for (int i = 0; i < cascadeCount; ++i) {
        if (viewDepth <= light.csm_desc.cascade_splits[i]) {
            return i;
        }
    }
    return cascadeCount - 1;
}

float sampleDirectionalCSMShadowCascade(in Light light, vec3 worldPos, int cascadeIndex)
{
    int shadowMapIndex = int(light.csm_desc.cascade_shadow_indices[cascadeIndex] + 0.5);
    if (shadowMapIndex < 0) {
        return SHADOW_LIT;
    }

    vec4 shadowCoord = worldToShadowCoord(light.csm_desc.cascade_matrices[cascadeIndex], worldPos);
    float cascadeScale = 1.0 + float(cascadeIndex) * 0.45;
    return filterPCSS(shadowCoord, shadowMapIndex, 3.0 * cascadeScale);
}

float sampleDirectionalCSMShadow(in Light light, vec3 worldPos)
{
    float viewDepth = abs((per_frame.view * vec4(worldPos, 1.0)).z);
    int cascadeCount = clamp(int(light.info.w + 0.5), 1, 4);
    int cascadeIndex = selectCascade(light, worldPos);
    float shadow = sampleDirectionalCSMShadowCascade(light, worldPos, cascadeIndex);

    if (cascadeIndex + 1 < cascadeCount) {
        float splitNear = cascadeIndex == 0 ? 0.0 : light.csm_desc.cascade_splits[cascadeIndex - 1];
        float splitFar = light.csm_desc.cascade_splits[cascadeIndex];
        float transitionWidth = max((splitFar - splitNear) * 0.12, 0.001);
        float blendToNext = smoothstep(splitFar - transitionWidth, splitFar, viewDepth);
        if (blendToNext > 0.0) {
            float nextShadow = sampleDirectionalCSMShadowCascade(light, worldPos, cascadeIndex + 1);
            shadow = mix(shadow, nextShadow, blendToNext);
        }
    }

    return shadow;
}

float sampleVirtualShadowMap2D(vec4 shadowCoord, int shadowMapIndex, float pageTexelCount)
{
    if (!isInsideShadowMap(shadowCoord.xyz)) {
        return SHADOW_LIT;
    }

    ivec2 texDim = textureSize(scene_textures[shadowMapIndex], 0);
    vec2 pageSize = vec2(pageTexelCount) / vec2(texDim);
    vec2 pageCoord = floor(shadowCoord.xy / pageSize);
    vec2 pageMin = pageCoord * pageSize;
    vec2 pageMax = pageMin + pageSize;

    vec2 pageLocal = (shadowCoord.xy - pageMin) / pageSize;
    if (any(lessThan(pageLocal, vec2(0.015))) || any(greaterThan(pageLocal, vec2(0.985)))) {
        return filterPCF(shadowCoord, shadowMapIndex, 1.0);
    }

    float receiverDepth = shadowCoord.z;
    int blockerCount = 0;
    float avgBlockerDepth = findAverageBlockerDepth(shadowCoord, shadowMapIndex, 4.0, blockerCount);
    if (blockerCount == 0) {
        return SHADOW_LIT;
    }

    float penumbra = (receiverDepth - avgBlockerDepth) / max(avgBlockerDepth, SHADOW_EPSILON);
    float radius = clamp(penumbra * 10.0, 0.75, 8.0);
    radius = min(radius, pageTexelCount * 0.20);
    return filterPCF(shadowCoord, shadowMapIndex, radius);
}

float sampleDirectionalVirtualShadowMap(in Light light, vec3 worldPos)
{
    int cascadeIndex = selectCascade(light, worldPos);
    int shadowMapIndex = int(light.csm_desc.cascade_shadow_indices[cascadeIndex] + 0.5);
    if (shadowMapIndex < 0) {
        return SHADOW_LIT;
    }

    vec4 shadowCoord = worldToShadowCoord(light.csm_desc.cascade_matrices[cascadeIndex], worldPos);
    return sampleVirtualShadowMap2D(shadowCoord, shadowMapIndex, 128.0);
}

float sampleSingleShadowMap(in Light light, vec3 worldPos)
{
    int shadowMapIndex = int(light.info.z);
    if (shadowMapIndex < 0) {
        return SHADOW_LIT;
    }

    vec4 shadowCoord = worldToShadowCoord(light.matrix, worldPos);
    return filterPCSS(shadowCoord, shadowMapIndex, 4.0);
}

int selectPointShadowFace(vec3 lightToPixel)
{
    vec3 a = abs(lightToPixel);
    if (a.x >= a.y && a.x >= a.z) {
        return lightToPixel.x >= 0.0 ? 0 : 1;
    }
    if (a.y >= a.x && a.y >= a.z) {
        return lightToPixel.y >= 0.0 ? 2 : 3;
    }
    return lightToPixel.z >= 0.0 ? 4 : 5;
}

int getPointShadowFaceTextureIndex(in Light light, int faceIndex)
{
    if (faceIndex < 4) {
        return int(light.point_shadow_desc.face_shadow_indices0[faceIndex] + 0.5);
    }
    return int(light.point_shadow_desc.face_shadow_indices1[faceIndex - 4] + 0.5);
}

float samplePointShadow(in Light light, vec3 worldPos)
{
    vec3 lightToPixel = worldPos - light.position.xyz;
    int faceIndex = selectPointShadowFace(lightToPixel);
    int shadowMapIndex = getPointShadowFaceTextureIndex(light, faceIndex);
    if (shadowMapIndex < 0) {
        return SHADOW_LIT;
    }

    vec4 shadowCoord = worldToShadowCoord(light.point_shadow_desc.face_matrices[faceIndex], worldPos);
    float distanceScale = clamp(length(lightToPixel) / max(light.point_shadow_desc.params.y, 1.0), 0.5, 2.0);
    return filterPCSS(shadowCoord, shadowMapIndex, 3.5 * distanceScale);
}

float samplePointVirtualShadowMap(in Light light, vec3 worldPos)
{
    vec3 lightToPixel = worldPos - light.position.xyz;
    int faceIndex = selectPointShadowFace(lightToPixel);
    int shadowMapIndex = getPointShadowFaceTextureIndex(light, faceIndex);
    if (shadowMapIndex < 0) {
        return SHADOW_LIT;
    }

    vec4 shadowCoord = worldToShadowCoord(light.point_shadow_desc.face_matrices[faceIndex], worldPos);
    return sampleVirtualShadowMap2D(shadowCoord, shadowMapIndex, 128.0);
}

float getInlineRayTracingTMax(in Light light, vec3 worldPos, vec3 rayDir)
{
    if (light.info.x == Directional_LIGHT_TYPE) {
        return 10000.0;
    }
    if (light.info.x == Point_LIGHT_TYPE) {
        return max(length(light.position.xyz - worldPos) - 0.05, 0.0);
    }
    if (light.info.x == Spot_LIGHT_TYPE) {
        return max(length(light.position.xyz - worldPos) - 0.05, 0.0);
    }
    return 10000.0;
}

float sampleInlineRayTracingShadow(in Light light, vec3 worldPos)
{
#ifdef ENABLE_INLINE_RT_SHADOW
    vec3 rayDir = normalize(calcuate_light_dir(light, worldPos));
    float tMin = 0.035;
    float tMax = getInlineRayTracingTMax(light, worldPos, rayDir);
    if (tMax <= tMin) {
        return SHADOW_LIT;
    }

    rayQueryEXT rayQuery;
    uint rayFlags = gl_RayFlagsTerminateOnFirstHitEXT |
                    gl_RayFlagsOpaqueEXT |
                    gl_RayFlagsSkipClosestHitShaderEXT;
    rayQueryInitializeEXT(rayQuery, tlas, rayFlags, 0xff, worldPos + rayDir * tMin, tMin, rayDir, tMax);
    while (rayQueryProceedEXT(rayQuery)) {
    }

    uint hitType = rayQueryGetIntersectionTypeEXT(rayQuery, true);
    return hitType == gl_RayQueryCommittedIntersectionNoneEXT ? SHADOW_LIT : SHADOWED;
#else
    return SHADOW_LIT;
#endif
}

vec3 calcute_shadow(in Light light, vec3 world_pos)
{
    int shadowMode = int(light.shadow_desc.padding.x + 0.5);
    if (shadowMode == SHADOW_MODE_DISABLED) {
        return vec3(SHADOW_LIT);
    }

    int shadowMapIndex = int(light.info.z);
    if (shadowMapIndex < 0) {
        return vec3(SHADOW_LIT);
    }

    if (shadowMode == SHADOW_MODE_INLINE_RT) {
        return vec3(sampleInlineRayTracingShadow(light, world_pos));
    }

    if (shadowMode == SHADOW_MODE_VIRTUAL_SHADOW_MAP) {
        if (light.info.x == Directional_LIGHT_TYPE && light.info.w > 1.5) {
            return vec3(sampleDirectionalVirtualShadowMap(light, world_pos));
        }
        if (light.info.x == Point_LIGHT_TYPE) {
            return vec3(samplePointVirtualShadowMap(light, world_pos));
        }
        return vec3(sampleVirtualShadowMap2D(worldToShadowCoord(light.matrix, world_pos), shadowMapIndex, 128.0));
    }

    if (light.info.x == Directional_LIGHT_TYPE && light.info.w > 1.5) {
        return vec3(sampleDirectionalCSMShadow(light, world_pos));
    }
    if (light.info.x == Point_LIGHT_TYPE) {
        return vec3(samplePointShadow(light, world_pos));
    }

    return vec3(sampleSingleShadowMap(light, world_pos));
}
