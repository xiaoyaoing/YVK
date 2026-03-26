#version 460 core

#extension GL_GOOGLE_include_directive : enable 
#extension GL_EXT_debug_printf : enable
#extension GL_EXT_nonuniform_qualifier : enable


#include "perFrame.glsl"
#include "shadow.glsl"
#include "brdf.glsl"

precision highp float;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out vec4 out_color;

layout(binding = 4, set = 0) uniform LightsInfo
{
    Light lights[MAX_LIGHTS];
}lights_info;




layout(input_attachment_index = 0, binding = 0, set=2) uniform subpassInput gbuffer_diffuse_roughness;
//layout(input_attachment_index = 1, binding = 1, set=2) uniform subpassInput gbuffer_specular;
layout(input_attachment_index = 1, binding = 1, set=2) uniform subpassInput gbuffer_normal_metalic;
layout(input_attachment_index = 2, binding = 2, set=2) uniform subpassInput gbuffer_emission;
layout(input_attachment_index = 3, binding = 3, set=2) uniform subpassInput gbuffer_depth;


void main(){
    //  return ;

    vec4  diffuse_roughness  = subpassLoad(gbuffer_diffuse_roughness);
    vec4  normal_metalic    = subpassLoad(gbuffer_normal_metalic);
    vec3 normal      = normalize(2.0 * normal_metalic.xyz - 1.0);
    float metallic    = normal_metalic.w;

    vec3  emission = subpassLoad(gbuffer_emission).rgb;
    float depth    = subpassLoad(gbuffer_depth).x;

    if (depth == 1.0){
        discard;
    }

    vec3 world_pos = worldPosFromDepth(in_uv, depth);
    // return;


    vec3 diffuse_color = diffuse_roughness.xyz;
    float perceptual_roughness = diffuse_roughness.a;

    vec3 view_dir = per_frame.camera_pos - world_pos;


    //calcuate sppecular contribution
    vec3 direct_contribution = vec3(0.0);

    bool has_emission = any(greaterThan(emission, vec3(1e-6)));
    if (has_emission)
    {
        direct_contribution+= emission;
    }
    else
    {
        vec3 view_dir = normalize(per_frame.camera_pos - world_pos);
        PBRInfo pbr_info = buildPBRInfo(normal, view_dir, diffuse_color, metallic, perceptual_roughness);
        

        for (uint i = 0U; i < per_frame.light_count; ++i)
        {
            vec3 light_dir = calcuate_light_dir(lights_info.lights[i], world_pos);

            updatePBRAngles(pbr_info, normal, view_dir, light_dir);

            vec3 light_contribution = microfacetBRDF(pbr_info) * apply_light(lights_info.lights[i], world_pos, normal) * calcute_shadow(lights_info.lights[i], world_pos);
            direct_contribution += light_contribution;
        }
    }
//    direct_contribution = vec3(1,0,0);
    out_color = vec4(direct_contribution, 1);
}
