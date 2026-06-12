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

    if (debugMode == 3)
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
