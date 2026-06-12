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

const int DEBUG_MODE_DIRECT = 1;
const int DEBUG_MODE_GI = 2;
const int DEBUG_MODE_CSM_CASCADES = 3;

void main()
{
    vec3 directColor = subpassLoad(direct_lighting).rgb;
    vec3 giColor = subpassLoad(gi_lighting).rgb;

    if (debugMode == DEBUG_MODE_DIRECT || debugMode == DEBUG_MODE_CSM_CASCADES)
    {
        out_color = vec4(directColor, 1.0);
        return;
    }
    if (debugMode == DEBUG_MODE_GI)
    {
        out_color = vec4(giColor, 1.0);
        return;
    }

    out_color = vec4(directColor + giColor, 1.0);
}
