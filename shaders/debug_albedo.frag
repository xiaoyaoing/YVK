#version 460 core

layout(location = 0) out vec4 out_color;

layout(input_attachment_index = 0, binding = 0, set = 2) uniform subpassInput gbuffer_diffuse_roughness;

void main() {
    vec4 diffuse_roughness = subpassLoad(gbuffer_diffuse_roughness);
    out_color = vec4(diffuse_roughness.rgb, 1.0);
}
