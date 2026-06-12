#version 460 core

#extension GL_GOOGLE_include_directive : enable

#include "../perFrame.glsl"
#include "../brdf.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(input_attachment_index = 0, binding = 0, set = 2) uniform subpassInput gbuffer_diffuse_roughness;
layout(input_attachment_index = 1, binding = 1, set = 2) uniform subpassInput gbuffer_normal_metalic;
layout(input_attachment_index = 2, binding = 2, set = 2) uniform subpassInput gbuffer_emission;
layout(input_attachment_index = 3, binding = 3, set = 2) uniform subpassInput gbuffer_depth;

layout(binding = 2, set = 1) uniform sampler2D brdf_lut;
layout(binding = 0, set = 1) uniform samplerCube irradiance_map;
layout(binding = 1, set = 1) uniform samplerCube prefilter_map;
layout(binding = 3, set = 1) uniform samplerCube skybox_map;

layout(push_constant) uniform Params
{
    float exposure;
    float gamma;
    float scaleIBLAmbient;
    float prefilteredCubeMipLevels;
    int debugMode;
    int padding[3];
    mat4 iblRotation;
};

vec3 Uncharted2Tonemap(vec3 color)
{
    float A = 0.15;
    float B = 0.50;
    float C = 0.10;
    float D = 0.20;
    float E = 0.02;
    float F = 0.30;
    return ((color * (A * color + C * B) + D * E) / (color * (A * color + B) + D * F)) - E / F;
}

vec4 tonemap(vec4 color)
{
    vec3 outColor = Uncharted2Tonemap(color.rgb * exposure);
    outColor = outColor * (1.0 / Uncharted2Tonemap(vec3(11.2)));
    return vec4(pow(outColor, vec3(1.0 / gamma)), color.a);
}

vec4 SRGBtoLINEAR(vec4 srgbIn)
{
    vec3 bLess = step(vec3(0.04045), srgbIn.xyz);
    vec3 linOut = mix(srgbIn.xyz / vec3(12.92), pow((srgbIn.xyz + vec3(0.055)) / vec3(1.055), vec3(2.4)), bLess);
    return vec4(linOut, srgbIn.w);
}

vec3 getBackgroundDirection(vec2 uv)
{
    vec4 clipPos = vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec4 viewPos = per_frame.inv_proj * clipPos;
    vec3 viewDir = normalize(viewPos.xyz / viewPos.w);
    vec3 worldDir = normalize((per_frame.inv_view * vec4(viewDir, 0.0)).xyz);
    worldDir.y = -worldDir.y;
    return normalize((iblRotation * vec4(worldDir, 0.0)).xyz);
}

vec3 sampleSkyboxBackground(vec2 uv)
{
    return SRGBtoLINEAR(tonemap(textureLod(skybox_map, getBackgroundDirection(uv), 1.5))).rgb;
}

vec3 sampleIBL(PBRInfo pbrInfo, vec3 normal, vec3 reflection)
{
    vec3 rotatedNormal = normalize((iblRotation * vec4(normal, 0.0)).xyz);
    vec3 rotatedReflection = normalize((iblRotation * vec4(reflection, 0.0)).xyz);
    float lod = pbrInfo.perceptualRoughness * prefilteredCubeMipLevels;
    vec3 brdf = texture(brdf_lut, vec2(pbrInfo.NdotV, pbrInfo.perceptualRoughness)).rgb;
    vec3 diffuseLight = SRGBtoLINEAR(tonemap(texture(irradiance_map, rotatedNormal))).rgb;
    vec3 specularLight = SRGBtoLINEAR(tonemap(textureLod(prefilter_map, rotatedReflection, lod))).rgb;
    vec3 diffuse = diffuseLight * pbrInfo.diffuseColor;
    vec3 specular = specularLight * (pbrInfo.F0 * brdf.x + brdf.y);
    return (diffuse + specular) * scaleIBLAmbient;
}

void main()
{
    vec4 diffuseRoughness = subpassLoad(gbuffer_diffuse_roughness);
    vec4 normalMetallic = subpassLoad(gbuffer_normal_metalic);
    vec3 emission = subpassLoad(gbuffer_emission).rgb;
    float depth = subpassLoad(gbuffer_depth).x;

    if (depth >= 1.0)
    {
        out_color = vec4(sampleSkyboxBackground(in_uv), 1.0);
        return;
    }

    vec3 normal = normalize(2.0 * normalMetallic.xyz - 1.0);
    float metallic = normalMetallic.w;
    vec3 worldPos = worldPosFromDepth(in_uv, depth);
    vec3 viewDir = normalize(per_frame.camera_pos - worldPos);
    vec3 reflection = normalize(reflect(-viewDir, normal));
    reflection.y = -reflection.y;

    PBRInfo pbrInfo = buildPBRInfo(normal, viewDir, diffuseRoughness.rgb, metallic, diffuseRoughness.a);
    vec3 color = emission + sampleIBL(pbrInfo, normal, reflection);
    out_color = vec4(color, 1.0);
}
