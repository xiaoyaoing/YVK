#version 460 core

#extension GL_GOOGLE_include_directive : enable
#extension GL_EXT_debug_printf : enable
#extension GL_EXT_nonuniform_qualifier : enable

#include "../perFrame.glsl"
#include "../shadow.glsl"
#include "../brdf.glsl"

precision highp float;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 1, binding = 0) uniform sampler3D radiance_map;

layout(binding = 4, set = 0) uniform LightsInfo
{
    Light lights[MAX_LIGHTS];
} lights_info;

#define DEBUG_DIFFUSE_ONLY 0
#define DEBUG_SPECULAR_ONLY 1
#define DEBUG_NORMAL_ONLY 2
#define DEBUG_MIN_LEVEL_ONLY 3
#define DEBUG_DIRECT_CONTRIBUTION_ONLY 4
#define DEBUG_INDIRECT_DIFFUSE_ONLY 5
#define DEBUG_INDIRECT_SPECULAR_ONLY 6
#define DEBUG_AMBIENT_OCCLUSION_ONLY 7
#define DEBUG_GI_OUTPUT 8

layout(push_constant) uniform PushConstants
{
    vec3  volume_center;
    uint  uRenderingMode;
    float voxel_size;
    float clip_map_resoultion;
    float uTraceStartOffset;
    float uIndirectDiffuseIntensity;
    float uAmbientOcclusionFactor;
    float uMinTraceStepFactor;
    float uIndirectSpecularIntensity;
    float uOcclusionDecay;
    int   uEnable32Cones;
    float uDirectLighting;
    float fopacityScale;
    float fmaxTraceDistance;
    uint  debugMode;
};

#define CLIP_LEVEL_COUNT 6
#define VOXEL_FACE_COUNT 6

const float MIN_SPECULAR_APERTURE = 0.05;
const float MIN_TRACE_STEP_FACTOR = 0.2;

layout(input_attachment_index = 0, binding = 0, set = 2) uniform subpassInput gbuffer_diffuse_roughness;
layout(input_attachment_index = 1, binding = 1, set = 2) uniform subpassInput gbuffer_normal_metalic;
layout(input_attachment_index = 2, binding = 2, set = 2) uniform subpassInput gbuffer_emission;
layout(input_attachment_index = 3, binding = 3, set = 2) uniform subpassInput gbuffer_depth;

const int DIFFUSE_CONE_COUNT_32 = 32;
const float DIFFUSE_CONE_APERTURE_32 = 0.628319;
const vec3 DIFFUSE_CONE_DIRECTIONS_32[32] = {
    vec3(0.898904, 0.435512, 0.0479745),
    vec3(0.898904, -0.435512, -0.0479745),
    vec3(0.898904, 0.0479745, -0.435512),
    vec3(0.898904, -0.0479745, 0.435512),
    vec3(-0.898904, 0.435512, -0.0479745),
    vec3(-0.898904, -0.435512, 0.0479745),
    vec3(-0.898904, 0.0479745, 0.435512),
    vec3(-0.898904, -0.0479745, -0.435512),
    vec3(0.0479745, 0.898904, 0.435512),
    vec3(-0.0479745, 0.898904, -0.435512),
    vec3(-0.435512, 0.898904, 0.0479745),
    vec3(0.435512, 0.898904, -0.0479745),
    vec3(-0.0479745, -0.898904, 0.435512),
    vec3(0.0479745, -0.898904, -0.435512),
    vec3(0.435512, -0.898904, 0.0479745),
    vec3(-0.435512, -0.898904, -0.0479745),
    vec3(0.435512, 0.0479745, 0.898904),
    vec3(-0.435512, -0.0479745, 0.898904),
    vec3(0.0479745, -0.435512, 0.898904),
    vec3(-0.0479745, 0.435512, 0.898904),
    vec3(0.435512, -0.0479745, -0.898904),
    vec3(-0.435512, 0.0479745, -0.898904),
    vec3(0.0479745, 0.435512, -0.898904),
    vec3(-0.0479745, -0.435512, -0.898904),
    vec3(0.57735, 0.57735, 0.57735),
    vec3(0.57735, 0.57735, -0.57735),
    vec3(0.57735, -0.57735, 0.57735),
    vec3(0.57735, -0.57735, -0.57735),
    vec3(-0.57735, 0.57735, 0.57735),
    vec3(-0.57735, 0.57735, -0.57735),
    vec3(-0.57735, -0.57735, 0.57735),
    vec3(-0.57735, -0.57735, -0.57735)
};

const int DIFFUSE_CONE_COUNT_16 = 16;
const float DIFFUSE_CONE_APERTURE_16 = 0.872665;
const vec3 DIFFUSE_CONE_DIRECTIONS_16[16] = {
    vec3(0.57735, 0.57735, 0.57735),
    vec3(0.57735, -0.57735, -0.57735),
    vec3(-0.57735, 0.57735, -0.57735),
    vec3(-0.57735, -0.57735, 0.57735),
    vec3(-0.903007, -0.182696, -0.388844),
    vec3(-0.903007, 0.182696, 0.388844),
    vec3(0.903007, -0.182696, 0.388844),
    vec3(0.903007, 0.182696, -0.388844),
    vec3(-0.388844, -0.903007, -0.182696),
    vec3(0.388844, -0.903007, 0.182696),
    vec3(0.388844, 0.903007, -0.182696),
    vec3(-0.388844, 0.903007, 0.182696),
    vec3(-0.182696, -0.388844, -0.903007),
    vec3(0.182696, 0.388844, -0.903007),
    vec3(-0.182696, 0.388844, 0.903007),
    vec3(0.182696, -0.388844, 0.903007)
};

vec4 traceCone(vec3 startPos, vec3 direction, float aperture, float maxDistance, float startLevel, float stepFactor);
vec4 minLevelToColor(float minLevel);

float getMinLevel(vec3 posW)
{
    float distanceToCenter = length(volume_center - posW);
    float minRadius = voxel_size * clip_map_resoultion * 0.5;
    float minLevel = max(0.0, log2(distanceToCenter / minRadius));

    float radius = minRadius * exp2(ceil(minLevel));
    float f = distanceToCenter / radius;
    float transitionStart = 0.5;
    float c = 1.0 / (1.0 - transitionStart);
    return f > transitionStart ? ceil(minLevel) + (f - transitionStart) * c : ceil(minLevel);
}

vec4 sampleClipmap(sampler3D clipmap, vec3 worldPos, int clipmapLevel, vec3 faceOffset, vec3 weight)
{
    float levelVoxelSize = voxel_size * exp2(clipmapLevel);
    float extent = levelVoxelSize * clip_map_resoultion;
    vec3 samplePos = fract(worldPos / extent);

    samplePos.y = (samplePos.y + clipmapLevel) / float(CLIP_LEVEL_COUNT);
    samplePos.x /= float(VOXEL_FACE_COUNT);

    float texelX = 1.0 / (clip_map_resoultion * float(VOXEL_FACE_COUNT));
    float texelY = 1.0 / (clip_map_resoultion * float(CLIP_LEVEL_COUNT));
    float texelZ = 1.0 / clip_map_resoultion;
    samplePos.x = clamp(samplePos.x, texelX, (1.0 / float(VOXEL_FACE_COUNT)) - texelX);
    samplePos.y = clamp(samplePos.y, texelY, 1.0 - texelY);
    samplePos.z = clamp(samplePos.z, texelZ, 1.0 - texelZ);

    vec4 sampled = texture(clipmap, samplePos + vec3(faceOffset.x, 0.0, 0.0)) * weight.x +
                   texture(clipmap, samplePos + vec3(faceOffset.y, 0.0, 0.0)) * weight.y +
                   texture(clipmap, samplePos + vec3(faceOffset.z, 0.0, 0.0)) * weight.z;
    return clamp(sampled, 0.0, 1.0);
}

vec4 sampleClipmapLinear(sampler3D clipmap, vec3 worldPos, float curLevel, ivec3 faceIndex, vec3 weight)
{
    int lowerLevel = int(floor(curLevel));
    int upperLevel = int(ceil(curLevel));

    vec3 faceOffset = vec3(faceIndex) / float(VOXEL_FACE_COUNT);
    vec4 lowerSample = sampleClipmap(clipmap, worldPos, lowerLevel, faceOffset, weight);
    if (lowerLevel == upperLevel) {
        return lowerSample;
    }

    vec4 upperSample = sampleClipmap(clipmap, worldPos, upperLevel, faceOffset, weight);
    return mix(lowerSample, upperSample, fract(curLevel));
}

ivec3 calculateVoxelFaceIndex(vec3 normal)
{
    return ivec3(
        normal.x > 0.0 ? 0 : 1,
        normal.y > 0.0 ? 2 : 3,
        normal.z > 0.0 ? 4 : 5
    );
}

vec4 traceCone(vec3 startPos, vec3 direction, float aperture, float maxDistance, float startLevel, float stepFactor)
{
    vec4 result = vec4(0.0);
    float coneCoefficient = 2.0 * tan(aperture * 0.5);
    float marchStepFactor = max(stepFactor, MIN_TRACE_STEP_FACTOR);

    float curLevel = startLevel;
    float curVoxelSize = voxel_size * exp2(curLevel);
    startPos += direction * curVoxelSize * 0.5 * uTraceStartOffset;

    float step = 0.0;
    float diameter = max(step * coneCoefficient, voxel_size);
    float occlusion = 0.0;

    ivec3 faceIndex = calculateVoxelFaceIndex(direction);
    vec3 weight = direction * direction;
    float curSegmentLength = curVoxelSize;
    float minRadius = voxel_size * 0.5 * clip_map_resoultion;

    while ((step < maxDistance) && (occlusion < 0.95)) {
        vec3 position = startPos + direction * step;
        float distanceToCenter = length(volume_center - position);
        float minLevel = ceil(log2(distanceToCenter / minRadius));

        curLevel = log2(diameter / voxel_size);
        curLevel = min(max(max(startLevel, curLevel), minLevel), CLIP_LEVEL_COUNT - 1);

        vec4 clipmapSample = sampleClipmapLinear(radiance_map, position, curLevel, faceIndex, weight);
        vec3 radiance = clipmapSample.rgb;
        float opacity = clipmapSample.a * fopacityScale;

        curVoxelSize = voxel_size * exp2(curLevel);
        float correction = curSegmentLength / curVoxelSize;
        radiance *= correction;
        opacity = clamp(1.0 - pow(1.0 - opacity, correction), 0.0, 1.0);

        vec4 src = vec4(radiance, opacity);
        result += clamp(1.0 - result.a, 0.0, 1.0) * src;
        occlusion += (1.0 - occlusion) * opacity / (1.0 + (step + curVoxelSize) * uOcclusionDecay);

        float prevStep = step;
        step += max(diameter, voxel_size) * marchStepFactor;
        curSegmentLength = step - prevStep;
        diameter = step * coneCoefficient;
    }

    return vec4(result.rgb, 1.0 - occlusion);
}

vec4 minLevelToColor(float minLevel)
{
    vec4 colors[] = {
        vec4(1.0, 0.0, 0.0, 1.0),
        vec4(0.0, 1.0, 0.0, 1.0),
        vec4(0.0, 0.0, 1.0, 1.0),
        vec4(1.0, 1.0, 0.0, 1.0),
        vec4(0.0, 1.0, 1.0, 1.0),
        vec4(1.0, 0.0, 1.0, 1.0),
        vec4(1.0, 1.0, 1.0, 1.0)
    };

    int lowerLevel = int(floor(minLevel));
    vec4 color = vec4(mix(colors[lowerLevel], colors[lowerLevel + 1], fract(minLevel)));
    return color * 0.5;
}

void main()
{
    vec4 diffuseRoughness = subpassLoad(gbuffer_diffuse_roughness);
    vec4 normalMetallic = subpassLoad(gbuffer_normal_metalic);
    vec3 normal = normalize(2.0 * normalMetallic.xyz - 1.0);
    float metallic = normalMetallic.w;

    vec3 emission = subpassLoad(gbuffer_emission).rgb;
    float depth = subpassLoad(gbuffer_depth).x;
    if (depth == 1.0) {
        out_color = vec4(0.0);
        return;
    }

    vec3 worldPos = worldPosFromDepth(in_uv, depth);
    float minLevel = getMinLevel(worldPos);
    float levelVoxelSize = voxel_size * exp2(minLevel);
    vec3 startPos = worldPos + normal * levelVoxelSize * uTraceStartOffset;

    vec4 indirectDiffuse = vec4(0.0);
    float diffuseWeightSum = 0.0;

    if (uEnable32Cones > 0) {
        for (int i = 0; i < DIFFUSE_CONE_COUNT_32; ++i) {
            float cosTheta = dot(normal, DIFFUSE_CONE_DIRECTIONS_32[i]);
            if (cosTheta <= 0.0) {
                continue;
            }
            diffuseWeightSum += cosTheta;
            indirectDiffuse += traceCone(startPos, DIFFUSE_CONE_DIRECTIONS_32[i], DIFFUSE_CONE_APERTURE_32,
                                         fmaxTraceDistance, minLevel, uMinTraceStepFactor) * cosTheta;
        }
    } else {
        for (int i = 0; i < DIFFUSE_CONE_COUNT_16; ++i) {
            float cosTheta = dot(normal, DIFFUSE_CONE_DIRECTIONS_16[i]);
            if (cosTheta <= 0.0) {
                continue;
            }
            diffuseWeightSum += cosTheta;
            indirectDiffuse += traceCone(startPos, DIFFUSE_CONE_DIRECTIONS_16[i], DIFFUSE_CONE_APERTURE_16,
                                         fmaxTraceDistance, minLevel, uMinTraceStepFactor) * cosTheta;
        }
    }
    indirectDiffuse /= max(diffuseWeightSum, 1e-4);

    vec3 diffuseColor = diffuseRoughness.xyz;
    float perceptualRoughness = diffuseRoughness.a;
    float roughness = perceptualRoughness;

    vec3 viewDir = per_frame.camera_pos - worldPos;
    vec3 specReflectDir = normalize(reflect(-viewDir, normal));

    vec4 indirectSpecular = traceCone(startPos, specReflectDir, max(roughness, MIN_SPECULAR_APERTURE),
                                      fmaxTraceDistance, minLevel, uMinTraceStepFactor) * uIndirectSpecularIntensity;
    indirectSpecular.rgb *= mix(vec3(0.04), diffuseColor, metallic);

    vec3 direct = vec3(0.0);
    bool hasEmission = any(greaterThan(emission, vec3(1e-6)));
    if (hasEmission) {
        direct += emission;
    } else {
        vec3 viewDirNorm = normalize(per_frame.camera_pos - worldPos);
        PBRInfo pbrInfo = buildPBRInfo(normal, viewDirNorm, diffuseColor, metallic, perceptualRoughness);
        for (uint i = 0U; i < per_frame.light_count; ++i) {
            vec3 lightDir = calcuate_light_dir(lights_info.lights[i], worldPos);
            updatePBRAngles(pbrInfo, normal, viewDirNorm, lightDir);
            vec3 lightContribution = apply_light(lights_info.lights[i], worldPos, normal) *
                                     microfacetBRDF(pbrInfo) *
                                     calcute_shadow(lights_info.lights[i], worldPos);
            direct += lightContribution;
        }
    }

    direct *= uDirectLighting;
    indirectDiffuse.rgb *= uIndirectDiffuseIntensity;
    indirectDiffuse.rgb *= diffuseColor;

    if (debugMode == DEBUG_DIFFUSE_ONLY) {
        out_color = vec4(indirectDiffuse.rgb, 1.0);
    } else if (debugMode == DEBUG_SPECULAR_ONLY) {
        out_color = vec4(direct, 1.0);
    } else if (debugMode == DEBUG_NORMAL_ONLY) {
        out_color = vec4(normal * 0.5 + 0.5, 1.0);
    } else if (debugMode == DEBUG_MIN_LEVEL_ONLY) {
        out_color = minLevelToColor(minLevel);
    } else if (debugMode == DEBUG_DIRECT_CONTRIBUTION_ONLY) {
        out_color = vec4(direct, 1.0);
    } else if (debugMode == DEBUG_INDIRECT_DIFFUSE_ONLY) {
        out_color = vec4(indirectDiffuse.rgb, 1.0);
    } else if (debugMode == DEBUG_INDIRECT_SPECULAR_ONLY) {
        out_color = vec4(indirectSpecular.rgb, 1.0);
    } else if (debugMode == DEBUG_AMBIENT_OCCLUSION_ONLY) {
        out_color = vec4(indirectDiffuse.a);
    } else if (debugMode == DEBUG_GI_OUTPUT) {
        out_color = vec4(direct + indirectDiffuse.rgb + indirectSpecular.rgb, 1.0);
    }
}
