#version 430

layout(points) in;
layout(triangle_strip, max_vertices = 24) out;

layout(binding = 0, set= 1) uniform sampler3D u_3dTexture;
layout(std140, binding = 0) uniform GlobalParams {
    mat4 u_viewProj;

    ivec3 u_imageMin;
    int u_hasPrevClipmapLevel;

    ivec3 u_regionMin;
    int u_clipmapResolution;

    ivec3 u_prevRegionMin;
    int u_clipmapLevel;

    ivec3 u_prevRegionMax;
    float u_voxelSize;

    int u_hasMultipleFaces;
    int u_numColorComponents;

    vec3  u_prevRegionMinWorld;
    int       u_padding;
    vec3  u_prevRegionMaxWorld;
    int       u_padding2;
};


const float EPSILON = 0.00001;

struct Geometry
{
    vec4 color;
    vec2 uv;
};
layout(location =0) out Geometry  Out;

vec3 toWorld(ivec3 p)
{
    return p * u_voxelSize;
}

void createQuad(vec4 v0, vec4 v1, vec4 v2, vec4 v3, vec4 color)
{
    if (color.a <= EPSILON) {
        return;
    }

    gl_Position = v0;
    Out.color = color;
    Out.uv = vec2(0.0, 0.0);
    EmitVertex();
    gl_Position = v1;
    Out.color = color;

    Out.uv = vec2(0.0, 1.0);
    EmitVertex();
    gl_Position = v3;
    Out.color = color;

    Out.uv = vec2(1.0, 0.0);
    EmitVertex();
    gl_Position = v2;
    Out.color = color;

    Out.uv = vec2(1.0, 1.0);
    EmitVertex();
    EndPrimitive();
}

ivec3 wrapCoords(ivec3 pos)
{
    int r = u_clipmapResolution;
    return (pos + ivec3(r) * (abs(pos / r) + 1)) & (r - 1);
}

ivec3 toAtlasCoords(ivec3 localPos)
{
    ivec3 atlasPos = localPos;
    atlasPos.y += u_clipmapLevel * u_clipmapResolution;
    return atlasPos;
}

vec4 fetchFaceColor(ivec3 atlasPos, int face)
{
    return texelFetch(u_3dTexture, atlasPos + ivec3(face * u_clipmapResolution, 0, 0), 0);
}

float occupancyAt(ivec3 localPos)
{
    ivec3 atlasPos = toAtlasCoords(wrapCoords(localPos));
    if (u_hasMultipleFaces > 0) {
        float occ = 0.0;
        for (int i = 0; i < 6; ++i) {
            occ = max(occ, fetchFaceColor(atlasPos, i).a);
        }
        return occ;
    }
    return texelFetch(u_3dTexture, atlasPos, 0).a;
}

vec4 visualizationColor(ivec3 atlasPos, int face)
{
    vec4 color = (u_hasMultipleFaces > 0) ? fetchFaceColor(atlasPos, face) : texelFetch(u_3dTexture, atlasPos, 0);
    if (u_numColorComponents <= 1) {
        float occ = color.a;
        return vec4(vec3(occ), occ);
    }
    return color;
}

void main()
{
    ivec3 pos = ivec3(gl_in[0].gl_Position.xyz);
    ivec3 posV = pos + u_regionMin;
    ivec3 localPos = wrapCoords(u_imageMin + pos);
    ivec3 atlasPos = toAtlasCoords(localPos);

    float centerOcc = occupancyAt(localPos);
    if (centerOcc <= EPSILON) {
        return;
    }

    vec4 colors[6];
    for (int i = 0; i < 6; ++i) {
        colors[i] = visualizationColor(atlasPos, i);
    }

    vec4 v0 = u_viewProj * vec4(toWorld(posV), 1.0);
    vec4 v1 = u_viewProj * vec4(toWorld(posV + ivec3(1, 0, 0)), 1.0);
    vec4 v2 = u_viewProj * vec4(toWorld(posV + ivec3(0, 1, 0)), 1.0);
    vec4 v3 = u_viewProj * vec4(toWorld(posV + ivec3(1, 1, 0)), 1.0);
    vec4 v4 = u_viewProj * vec4(toWorld(posV + ivec3(0, 0, 1)), 1.0);
    vec4 v5 = u_viewProj * vec4(toWorld(posV + ivec3(1, 0, 1)), 1.0);
    vec4 v6 = u_viewProj * vec4(toWorld(posV + ivec3(0, 1, 1)), 1.0);
    vec4 v7 = u_viewProj * vec4(toWorld(posV + ivec3(1, 1, 1)), 1.0);

    if (occupancyAt(localPos + ivec3(-1, 0, 0)) <= EPSILON)
    {
        createQuad(v0, v2, v6, v4, colors[0]);
    }

    if (occupancyAt(localPos + ivec3(1, 0, 0)) <= EPSILON)
    {
        createQuad(v1, v5, v7, v3, colors[1]);
    }

    if (occupancyAt(localPos + ivec3(0, -1, 0)) <= EPSILON)
    {
        createQuad(v0, v4, v5, v1, colors[2]);
    }

    if (occupancyAt(localPos + ivec3(0, 1, 0)) <= EPSILON)
    {
        createQuad(v2, v3, v7, v6, colors[3]);
    }

    if (occupancyAt(localPos + ivec3(0, 0, -1)) <= EPSILON)
    {
        createQuad(v0, v1, v3, v2, colors[4]);
    }

    if (occupancyAt(localPos + ivec3(0, 0, 1)) <= EPSILON)
    {
        createQuad(v4, v6, v7, v5, colors[5]);
    }
}
