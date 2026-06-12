#version 460 core

#extension GL_GOOGLE_include_directive : enable
#extension GL_EXT_debug_printf : enable
#extension GL_EXT_nonuniform_qualifier : enable

#include "../perFrame.glsl"
#include "../shadow.glsl"
#include "../brdf.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(binding = 4, set = 0) uniform LightsInfo
{
    Light lights[MAX_LIGHTS];
} lights_info;

layout(input_attachment_index = 0, binding = 0, set = 2) uniform subpassInput gbuffer_diffuse_roughness;
layout(input_attachment_index = 1, binding = 1, set = 2) uniform subpassInput gbuffer_normal_metalic;
layout(input_attachment_index = 2, binding = 2, set = 2) uniform subpassInput gbuffer_emission;
layout(input_attachment_index = 3, binding = 3, set = 2) uniform subpassInput gbuffer_depth;

layout(push_constant) uniform Params
{
    int debugMode;
    int padding[3];
};

const int DEBUG_MODE_COMPOSITE = 0;
const int DEBUG_MODE_DIRECT = 1;
const int DEBUG_MODE_GI = 2;
const int DEBUG_MODE_CSM_CASCADES = 3;
const int DEBUG_MODE_CSM_RECEIVER_DEPTH = 4;
const int DEBUG_MODE_CSM_MAP_DEPTH = 5;
const int DEBUG_MODE_CSM_DEPTH_DELTA = 6;
const int DEBUG_MODE_CSM_SHADOW_UV = 7;
const int DEBUG_MODE_CSM_SHADOW_Z_RANGE = 8;

bool isInsideShadowMapXY(vec2 shadowUv)
{
    return all(greaterThanEqual(shadowUv, vec2(0.0))) && all(lessThanEqual(shadowUv, vec2(1.0)));
}

bool getDirectionalCSMDebugDepth(vec3 worldPos, out vec4 shadowCoord, out float shadowMapDepth, out bool insideShadowMapXY)
{
    for (uint i = 0U; i < per_frame.light_count; ++i)
    {
        Light light = lights_info.lights[i];
        if (light.info.x != Directional_LIGHT_TYPE || light.info.w <= 1.5)
        {
            continue;
        }

        int cascadeIndex = selectCascade(light, worldPos);
        int shadowMapIndex = int(light.csm_desc.cascade_shadow_indices[cascadeIndex] + 0.5);
        if (shadowMapIndex < 0)
        {
            continue;
        }

        shadowCoord = worldToShadowCoord(light.csm_desc.cascade_matrices[cascadeIndex], worldPos);
        insideShadowMapXY = isInsideShadowMapXY(shadowCoord.xy);
        if (!insideShadowMapXY)
        {
            shadowMapDepth = -1.0;
            return true;
        }

        shadowMapDepth = texture(scene_textures[shadowMapIndex], shadowCoord.xy).r;
        return true;
    }

    shadowCoord = vec4(0.0);
    shadowMapDepth = 0.0;
    insideShadowMapXY = false;
    return false;
}

void main()
{
    vec4 diffuseRoughness = subpassLoad(gbuffer_diffuse_roughness);
    vec4 normalMetallic = subpassLoad(gbuffer_normal_metalic);
    float depth = subpassLoad(gbuffer_depth).x;

    if (depth >= 1.0)
    {
        out_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 normal = normalize(2.0 * normalMetallic.xyz - 1.0);
    float metallic = normalMetallic.w;
    vec3 worldPos = worldPosFromDepth(in_uv, depth);
    vec3 diffuseColor = diffuseRoughness.xyz;
    float perceptualRoughness = diffuseRoughness.a;
    vec3 viewDir = normalize(per_frame.camera_pos - worldPos);

    if (debugMode == DEBUG_MODE_CSM_CASCADES)
    {
        const vec3 cascadeColors[4] = vec3[](
            vec3(0.95, 0.10, 0.10),
            vec3(0.10, 0.85, 0.20),
            vec3(0.10, 0.35, 1.00),
            vec3(1.00, 0.85, 0.10)
        );

        for (uint i = 0U; i < per_frame.light_count; ++i)
        {
            if (lights_info.lights[i].info.x == Directional_LIGHT_TYPE && lights_info.lights[i].info.w > 1.5)
            {
                int cascadeIndex = selectCascade(lights_info.lights[i], worldPos);
                out_color = vec4(cascadeColors[clamp(cascadeIndex, 0, 3)], 1.0);
                return;
            }
        }

        out_color = vec4(0.05, 0.05, 0.05, 1.0);
        return;
    }

    if (debugMode >= DEBUG_MODE_CSM_RECEIVER_DEPTH && debugMode <= DEBUG_MODE_CSM_SHADOW_Z_RANGE)
    {
        vec4 shadowCoord;
        float shadowMapDepth;
        bool insideShadowMapXY;
        if (!getDirectionalCSMDebugDepth(worldPos, shadowCoord, shadowMapDepth, insideShadowMapXY))
        {
            out_color = vec4(1.0, 0.0, 1.0, 1.0);
            return;
        }

        if (debugMode == DEBUG_MODE_CSM_SHADOW_UV)
        {
            out_color = vec4(fract(shadowCoord.x), fract(shadowCoord.y), insideShadowMapXY ? 0.0 : 1.0, 1.0);
            return;
        }
        if (debugMode == DEBUG_MODE_CSM_SHADOW_Z_RANGE)
        {
            out_color = vec4(shadowCoord.z < 0.0 ? 1.0 : 0.0,
                             shadowCoord.z > 1.0 ? 1.0 : 0.0,
                             clamp(shadowCoord.z, 0.0, 1.0),
                             1.0);
            return;
        }
        if (!insideShadowMapXY)
        {
            out_color = vec4(1.0, 1.0, 0.0, 1.0);
            return;
        }

        float receiverDepth = shadowCoord.z;
        receiverDepth = clamp(receiverDepth, 0.0, 1.0);
        shadowMapDepth = clamp(shadowMapDepth, 0.0, 1.0);
        if (debugMode == DEBUG_MODE_CSM_RECEIVER_DEPTH)
        {
            out_color = vec4(vec3(receiverDepth), 1.0);
            return;
        }
        if (debugMode == DEBUG_MODE_CSM_MAP_DEPTH)
        {
            out_color = vec4(vec3(shadowMapDepth), 1.0);
            return;
        }

        float delta = abs(receiverDepth - shadowMapDepth);
        out_color = vec4(receiverDepth, shadowMapDepth, clamp(delta * 16.0, 0.0, 1.0), 1.0);
        return;
    }

    PBRInfo pbrInfo = buildPBRInfo(normal, viewDir, diffuseColor, metallic, perceptualRoughness);
    vec3 color = vec3(0.0);

    for (uint i = 0U; i < per_frame.light_count; ++i)
    {
        vec3 lightDir = calcuate_light_dir(lights_info.lights[i], worldPos);
        updatePBRAngles(pbrInfo, normal, viewDir, lightDir);
        color += microfacetBRDF(pbrInfo) *
                 apply_light(lights_info.lights[i], worldPos, normal) *
                 calcute_shadow(lights_info.lights[i], worldPos);
    }

    out_color = vec4(color, 1.0);
}
