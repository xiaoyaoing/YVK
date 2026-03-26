#include "lighting.glsl"
#include "perFrameShading.glsl"

#define ambient 0

float textureProj(vec4 shadowCoord, vec2 off, int shadowMapTexture)
{
    float shadow = 1.0;
    float dist = texture(scene_textures[shadowMapTexture], shadowCoord.xy + off).r;

    // shadowCoord is in texture space: xy,z in [0,1]
    if (shadowCoord.z >= 0.0 && shadowCoord.z <= 1.0) {
        if ( shadowCoord.w > 0.0 && dist < shadowCoord.z)
        {
            shadow = ambient;
        }
    }
    return shadow;
}

float filterPCF(vec4 sc, int texture_idx)
{
    ivec2 texDim;
    texDim = textureSize(scene_textures[texture_idx], 0);
    
    float scale = 1.5;
    float dx = scale * 1.0 / float(texDim.x);
    float dy = scale * 1.0 / float(texDim.y);

    float shadowFactor = 0.0;
    int count = 0;
    int range = 1;

    for (int x = -range; x <= range; x++)
    {
        for (int y = -range; y <= range; y++)
        {
            shadowFactor += textureProj(sc, vec2(dx*x, dy*y),texture_idx);
            count++;
        }

    }
    return shadowFactor / count;
}

vec3 calcute_shadow(in Light light, vec3 world_pos){
    int shadow_map_index = int(light.info.z);
    
    if (shadow_map_index < 0) {
        return vec3(1.0);
    }

    // Full light clip transform: clip -> NDC -> texture space.
    vec4 clipPos = light.matrix * vec4(world_pos, 1.0);
    vec3 ndcPos  = clipPos.xyz / clipPos.w;
    vec3 shadowPos = vec3(ndcPos.xy * 0.5 + 0.5, ndcPos.z);
    vec4 shadowCoord = vec4(shadowPos, clipPos.w);

    return vec3(filterPCF(shadowCoord, shadow_map_index));
}
