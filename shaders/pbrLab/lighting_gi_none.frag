#version 460 core

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(input_attachment_index = 0, binding = 0, set = 2) uniform subpassInput gbuffer_diffuse;
layout(input_attachment_index = 1, binding = 1, set = 2) uniform subpassInput gbuffer_normal;
layout(input_attachment_index = 2, binding = 2, set = 2) uniform subpassInput gbuffer_emission;
layout(input_attachment_index = 3, binding = 3, set = 2) uniform subpassInput gbuffer_depth;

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

void main()
{
    float depth = subpassLoad(gbuffer_depth).x;
    if (depth >= 1.0)
    {
        out_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec3 emission = subpassLoad(gbuffer_emission).rgb;
    out_color = vec4(emission, 1.0);
}
