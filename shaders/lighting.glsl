#if !defined(LIGHTING_GLSL)
#define LIGHTING_GLSL

#define MAX_LIGHTS 256
#define Directional_LIGHT_TYPE 1
#define Point_LIGHT_TYPE 2
#define Spot_LIGHT_TYPE 3

struct DirectionalLightShadowDesc {
    mat4 view;        // 16
    mat4 proj;		  // 32
    float zNear;	  // 36
    float zFar;		  // 40
    vec2 padding;	  // 48
};

struct CascadeShadowDesc {
    mat4 cascade_matrices[4];
    vec4 cascade_splits;
    vec4 cascade_shadow_indices;
    vec4 cascade_depth_params;
};

struct PointShadowDesc {
    mat4 face_matrices[6];
    vec4 face_shadow_indices0;
    vec4 face_shadow_indices1;
    vec4 params;
};

struct  Light
{
    vec4 color;// color.w represents light intensity
    vec4 position;// position.w represents type of light
    vec4 direction;// direction.w represents range
    // info.x: light type, info.y: spot inner cone cosine, info.z: shadow texture index,
    // info.w: directional cascade count or spot outer cone cosine.
    vec4 info;
    mat4 matrix;

    DirectionalLightShadowDesc shadow_desc;
    CascadeShadowDesc csm_desc;
    PointShadowDesc point_shadow_desc;
};

vec3 apply_directional_light(Light light, vec3 normal)
{
    vec3 world_to_light = -light.direction.xyz;
    world_to_light      = normalize(world_to_light);
    float ndotl         = clamp(dot(normal, world_to_light), 0.0, 1.0);
    return ndotl * light.color.w * light.color.rgb;
}

vec3 apply_point_light(Light light, vec3 pos, vec3 normal)
{
    vec3  world_to_light = light.position.xyz - pos;
    float dist           = length(world_to_light) * 0.005f;
    float atten          = 1.0 / (dist * dist);
    world_to_light       = normalize(world_to_light);
    float ndotl          = clamp(dot(normal, world_to_light), 0.0, 1.0);
    return ndotl * light.color.w * atten * light.color.rgb;
}

vec3 apply_spot_light(Light light, vec3 pos, vec3 normal)
{
    vec3  world_to_light   = normalize(light.position.xyz - pos);
    vec3  light_to_pixel   = normalize(pos - light.position.xyz);
    float theta            = dot(light_to_pixel, normalize(light.direction.xyz));
    float inner_cone_angle = light.info.y;
    float outer_cone_angle = light.info.w;
    float cone_width       = max(inner_cone_angle - outer_cone_angle, 1e-4);
    float intensity        = (theta - outer_cone_angle) / cone_width;
    float coneAtten        = smoothstep(0.0, 1.0, intensity);
    float ndotl            = clamp(dot(normal, world_to_light), 0.0, 1.0);
    return ndotl * coneAtten * light.color.w * light.color.rgb;
}


vec3 calcuate_light_dir(Light light, vec3 pos)
{
    if (light.info.x == Directional_LIGHT_TYPE)
    {
        return -light.direction.xyz;
    }
    else if (light.info.x == Point_LIGHT_TYPE)
    {
        return normalize(light.position.xyz - pos);
    }
    else if (light.info.x == Spot_LIGHT_TYPE){
        return normalize(light.position.xyz - pos);
    }
    return vec3(0);
}

vec3 calcuate_light_intensity(Light light, vec3 pos)
{
    if (light.info.x == Directional_LIGHT_TYPE)
    {
        return light.color.w * light.color.rgb;
    }
    else if (light.info.x == Point_LIGHT_TYPE)
    {
        vec3  world_to_light = light.position.xyz - pos;
        // float dist           = length(world_to_light) * 0.005f;
        float dist = 1.f;
        float atten          = 1.0 / (dist * dist);
        return atten * light.color.w * light.color.rgb;
    }
    else if (light.info.x == Spot_LIGHT_TYPE){
        return light.color.w * light.color.rgb;
    }
    return vec3(0);
}

vec3 apply_light(Light light, vec3 pos, vec3 normal)
{
    if (light.info.x == Directional_LIGHT_TYPE)
    {
        return apply_directional_light(light, normal);
    }
    else if (light.info.x == Point_LIGHT_TYPE)
    {
        return apply_point_light(light, pos, normal);
    }
    else if (light.info.x == Spot_LIGHT_TYPE){
        return apply_spot_light(light, pos, normal);
    }
    return vec3(0);
}


//float calcute_shadow(in Light light, vec3 world_pos){
//    //todo handle shadow
//    return 1;
//
//}
#endif
