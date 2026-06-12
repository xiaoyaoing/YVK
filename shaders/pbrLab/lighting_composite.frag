#version 460 core

#extension GL_GOOGLE_include_directive : enable

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(input_attachment_index = 0, binding = 0, set = 2) uniform subpassInput direct_lighting;
layout(input_attachment_index = 1, binding = 1, set = 2) uniform subpassInput gi_lighting;

layout(push_constant) uniform Params
{
    int debugMode;
    int padding[3];
};

void main()
{
    vec3 directColor = subpassLoad(direct_lighting).rgb;
    vec3 giColor = subpassLoad(gi_lighting).rgb;

    if (debugMode == 1 || debugMode == 3)
    {
        out_color = vec4(directColor, 1.0);
        return;
    }
    if (debugMode == 2)
    {
        out_color = vec4(giColor, 1.0);
        return;
    }

    out_color = vec4(directColor + giColor, 1.0);
}
