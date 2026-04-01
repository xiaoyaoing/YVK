#include "di_commons.h"

uvec4 seed;

layout(buffer_reference, std430, buffer_reference_align = 4) buffer RestirReservoir_ { RestirReservoir r[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) buffer GBuffer_ { GBuffer r[]; };

RestirReservoir_ temporal_reservoirs = RestirReservoir_(scene_desc.restir_temporal_reservoir_addr);
RestirReservoir_ spatial_reservoirs  = RestirReservoir_(scene_desc.restir_spatial_reservoir_addr);
RestirReservoir_ pass_reservoir      = RestirReservoir_(scene_desc.restir_pass_reservoir_addr);
GBuffer_         gbuffer             = GBuffer_(scene_desc.gbuffer_addr);

uint pixel_idx = gl_LaunchIDEXT.y * gl_LaunchSizeEXT.x + gl_LaunchIDEXT.x;
vec3 gBuffer_normal;
vec3 gBuffer_position;
uint gBuffer_material_idx;
vec2 gBuffer_uv;

uint gbuffer_pixel_count() {
    return gl_LaunchSizeEXT.x * gl_LaunchSizeEXT.y;
}

uint gbuffer_slot_base(const uint slot_index) {
    return (slot_index & 1u) * gbuffer_pixel_count();
}

uint gbuffer_current_base() {
    return gbuffer_slot_base(pc_ray.gbuffer_current_index);
}

uint gbuffer_previous_base() {
    return gbuffer_slot_base(pc_ray.gbuffer_current_index ^ 1u);
}

void load_gbuffer() {
    uint idx             = gbuffer_current_base() + pixel_idx;
    gBuffer_normal       = gbuffer.r[idx].normal;
    gBuffer_position     = gbuffer.r[idx].position;
    gBuffer_material_idx = gbuffer.r[idx].material_idx;
    gBuffer_uv           = gbuffer.r[idx].uv;
    if (gBuffer_material_idx == uint(-1)) {
        return;
    }
}

bool load_gbuffer_at_slot(const uint slot_index,
                          const uint idx,
                          out vec3 normal,
                          out vec3 position,
                          out uint material_idx,
                          out vec2 uv) {
    GBuffer gb   = gbuffer.r[gbuffer_slot_base(slot_index) + idx];
    material_idx = gb.material_idx;
    if (material_idx == uint(-1)) {
        normal   = vec3(0);
        position = vec3(0);
        uv       = vec2(0);
        return false;
    }
    normal   = gb.normal;
    position = gb.position;
    uv       = gb.uv;
    return true;
}

bool load_gbuffer_at_current(const uint idx, out vec3 normal, out vec3 position, out uint material_idx, out vec2 uv) {
    return load_gbuffer_at_slot(pc_ray.gbuffer_current_index, idx, normal, position, material_idx, uv);
}

bool load_gbuffer_at_previous(const uint idx, out vec3 normal, out vec3 position, out uint material_idx, out vec2 uv) {
    return load_gbuffer_at_slot(pc_ray.gbuffer_current_index ^ 1u, idx, normal, position, material_idx, uv);
}

void store_gbuffer_current(const uint idx, const GBuffer value) {
    gbuffer.r[gbuffer_current_base() + idx] = value;
}

void store_gbuffer_invalid_current(const uint idx) {
    GBuffer gb;
    gb.position     = vec3(0);
    gb.material_idx = uint(-1);
    gb.uv           = vec2(1, 1);
    gb.pad          = vec2(0);
    gb.normal       = vec3(0);
    gb.pad2         = 0;
    store_gbuffer_current(idx, gb);
}

float surface_linear_depth(const vec3 world_pos) {
    return abs((scene_ubo.view * vec4(world_pos, 1.0)).z);
}

bool is_similar_surface(const vec3 center_normal,
                        const vec3 center_pos,
                        const uint center_material_idx,
                        const vec3 neighbor_normal,
                        const vec3 neighbor_pos,
                        const uint neighbor_material_idx,
                        const float normal_threshold,
                        const float depth_threshold,
                        const bool enable_material_similarity) {
    if (dot(center_normal, neighbor_normal) < normal_threshold) {
        return false;
    }
    float center_depth   = max(surface_linear_depth(center_pos), 1e-4);
    float neighbor_depth = surface_linear_depth(neighbor_pos);
    float relative_depth_error = abs(center_depth - neighbor_depth) / center_depth;
    if (relative_depth_error > depth_threshold) {
        return false;
    }
    if (enable_material_similarity && center_material_idx != neighbor_material_idx) {
        return false;
    }
    return true;
}

RestirReservoir init_restir_reservoir() {
    RestirReservoir reservoir;
    reservoir.weightSum                   = 0;
    reservoir.targetPdf                   = 0;
    reservoir.M                           = 0;
    reservoir.reservoirWeight             = 0;
    reservoir.selectedSample.light_idx    = uint(-1);
    reservoir.selectedSample.triangle_idx = uint(-1);
    reservoir.selectedSample.light_uv     = vec2(0);

    return reservoir;
}

bool stream_reservoir(inout RestirReservoir reservoir,
                      const RestirData candidate,
                      const float target_pdf,
                      const float source_pdf_inv,
                      const float sample_count) {
    float w = target_pdf * source_pdf_inv;
    if (w <= 0 || sample_count <= 0) {
        return false;
    }

    reservoir.weightSum += w;
    reservoir.M += sample_count;
    bool selected = rand1(seed) < w / reservoir.weightSum;
    if (selected) {
        reservoir.selectedSample = candidate;
        reservoir.targetPdf      = target_pdf;
    }
    return selected;
}

void finalize_reservoir(inout RestirReservoir reservoir) {
    if (reservoir.M <= 0 || reservoir.targetPdf <= 0) {
        reservoir.reservoirWeight = 0;
        return;
    }
    reservoir.reservoirWeight = reservoir.weightSum / (reservoir.targetPdf * reservoir.M);
}

void finalize_reservoir_with_normalization(inout RestirReservoir reservoir,
                                           const float normalization_numerator,
                                           const float normalization_denominator) {
    float denom = reservoir.targetPdf * normalization_denominator;
    if (denom <= 0 || normalization_numerator <= 0) {
        reservoir.reservoirWeight = 0;
        return;
    }
    reservoir.reservoirWeight = reservoir.weightSum * normalization_numerator / denom;
}

vec3 eval_env_restir(vec3 dir) {
    dir = normalize(dir);
    if (scene_desc.envmap_idx == uint(-1)) {
        return vec3(0);
    }
    mat4 m      = transpose(lights[scene_desc.envmap_idx].world_matrix);
    vec2 dir_uv = envdir_to_uv(m, dir);
    return texture(scene_textures[lights[scene_desc.envmap_idx].light_texture_id], dir_uv).xyz;
}

vec3 restir_sample_light(inout SurfaceScatterEvent event,
                         const vec4 rand,
                         const uint light_num,
                         out uint light_idx,
                         out vec2 light_uv,
                         out LightSample light_sample) {
    vec3 result = vec3(0);
    light_uv    = vec2(0);
    if (light_num == 0) {
        light_idx                 = uint(-1);
        light_sample.indensity    = vec3(0);
        light_sample.wi           = vec3(0);
        light_sample.pdf          = 0;
        light_sample.triangle_idx = 0;
        light_sample.p            = vec3(0);
        light_sample.n            = vec3(0);
        light_sample.dist         = 0;
        light_sample.is_infinite  = false;
        return result;
    }

    float light_choose_rand = rand.x;

    light_idx = min(uint(light_choose_rand * light_num), light_num - 1);

    vec3 light_sample_rand = rand.yzw;

    const RTLight light = lights[light_idx];

    light_sample = sample_li(light, event, light_sample_rand);
    if (light.light_type == RT_LIGHT_TYPE_AREA) {
        float su = sqrt(light_sample_rand.y);
        light_uv = vec2(1.0 - su, light_sample_rand.z * su);
    }

    uint material_idx = event.material_idx;
    event.wi          = to_local(event.frame, light_sample.wi);

    vec3 bsdf = eval_bsdf(materials.m[material_idx], event);

    if (light_sample.pdf > 0) {
        result = light_sample.indensity * bsdf / light_sample.pdf;
    }
    //result = vec3(1, 0, 0);
    light_sample.pdf /= light_num;

    return result;
}

vec3 restir_sample_brdf(in SurfaceScatterEvent event, const uvec4 base_seed, out RestirData sample_data) {

    sample_data.light_idx    = uint(-1);
    sample_data.triangle_idx = uint(-1);
    sample_data.light_uv     = vec2(0);


    uvec4               local_seed  = base_seed;
    SurfaceScatterEvent local_event = event;
    BsdfSampleRecord    bsdf_record = sample_bsdf(materials.m[local_event.material_idx], local_event, rand2(local_seed));
    if (bsdf_record.pdf <= 0 || isBlack(bsdf_record.f)) {
        return vec3(0);
    }



    vec3 world_wi           = to_world(local_event.frame, local_event.wi);
    hitPayload.material_idx = uint(-1);
    hitPayload.prim_idx     = uint(-1);
    traceRayEXT(tlas,
                gl_RayFlagsOpaqueEXT,
                0xFF,
                0,
                0,
                0,
                offset_ray_origin(event.p, world_wi),
                0.0,
                world_wi,
                10000.0,
                0);

    vec3 throughput = bsdf_record.f / bsdf_record.pdf;

    if (hitPayload.material_idx == uint(-1)) {
        if (scene_desc.envmap_idx == uint(-1)) {
            return vec3(0);
        }
        sample_data.light_idx = scene_desc.envmap_idx;
        sample_data.light_uv  = envdir_to_uv(transpose(lights[sample_data.light_idx].world_matrix), world_wi);
        return throughput * eval_env_restir(world_wi);
    }

    uint light_idx = prim_infos.p[hitPayload.prim_idx].light_index;
    if (light_idx == uint(-1) || light_idx >= pc_ray.light_num) {
        return vec3(0);
    }

    sample_data.light_idx = light_idx;
    if (lights[light_idx].light_type == RT_LIGHT_TYPE_AREA) {
        sample_data.triangle_idx = hitPayload.triangle_idx;
        sample_data.light_uv     = hitPayload.bary_uv;
    } else {
        sample_data.triangle_idx = uint(-1);
        sample_data.light_uv     = vec2(0);
    }

    const RTLight light = lights[light_idx];
    vec3          Le    = eval_light(light, hitPayload.p, hitPayload.n_g, world_wi);
    return throughput * Le;
}

void stream_candidate(inout RestirReservoir reservoir, const RestirData sample_data, const vec3 contribution) {
    stream_reservoir(reservoir, sample_data, length(contribution), 1.0, 1.0);
}

RestirReservoir SampleLightRestirDI(inout SurfaceScatterEvent event, inout uvec4 rng_state, const uint sample_count) {
    RestirReservoir reservoir = init_restir_reservoir();
    for (uint i = 0; i < sample_count; ++i) {
        RestirData  light_data;
        LightSample light_sample;
        uint        light_idx;
        vec2        light_uv;
        vec4        light_rand = rand4(rng_state);
        vec3        light_contrib = restir_sample_light(event, light_rand, pc_ray.light_num, light_idx, light_uv, light_sample);
        float target_pdf = length(light_contrib);
        if(target_pdf  == 0 || light_sample.pdf == 0)
            continue;
        light_data.light_idx    = light_idx;
        light_data.triangle_idx = light_sample.triangle_idx;
        light_data.light_uv     = light_uv;
        stream_reservoir(reservoir, light_data, target_pdf,1.f / light_sample.pdf,1);
    }
    if (reservoir.weightSum > 0) {
        finalize_reservoir(reservoir);
    }
    return reservoir;
}

RestirReservoir SampleBRDFRestirDI(in SurfaceScatterEvent event, inout uvec4 rng_state, const uint sample_count) {
    RestirReservoir reservoir = init_restir_reservoir();
    for (uint i = 0; i < sample_count; ++i) {
        RestirData brdf_data;
        vec3       brdf_contrib = restir_sample_brdf(event, rng_state, brdf_data);
        stream_candidate(reservoir, brdf_data, brdf_contrib);
    }
    if (reservoir.weightSum > 0) {
        finalize_reservoir(reservoir);
    }
    return reservoir;
}

vec3 restir_sample_light(inout SurfaceScatterEvent event, const vec4 rand, const uint light_num) {
    vec3 result = vec3(0);
    if (light_num == 0) {
        return result;
    }

    float light_choose_rand = rand.x;

    uint light_idx = min(uint(light_choose_rand * light_num), light_num - 1);

    vec3 light_sample_rand = rand.yzw;

    const RTLight light = lights[light_idx];

    LightSample light_sample = sample_li(light, event, light_sample_rand);

    uint material_idx = event.material_idx;
    event.wi          = to_local(event.frame, light_sample.wi);

    vec3 bsdf = eval_bsdf(materials.m[material_idx], event);

    if (light_sample.pdf > 0) {
        result = light_sample.indensity * bsdf / light_sample.pdf;
    }
    return result;
}

vec3 restir_sample_light_with_vis(inout SurfaceScatterEvent event, const vec4 rand, const uint light_num) {
    vec3 result = vec3(0);
    if (light_num == 0) {
        return result;
    }

    float light_choose_rand = rand.x;

    uint light_idx = min(uint(light_choose_rand * light_num), light_num - 1);

    vec3 light_sample_rand = rand.yzw;

    const RTLight light = lights[light_idx];

    LightSample light_sample = sample_li(light, event, light_sample_rand);

    if (light_sample.pdf == 0 || isBlack(light_sample.indensity)) {
        return vec3(0);
    }

    bool visible = true;
    if (light_sample.pdf > 0) {
        traceRayEXT(tlas,
                    gl_RayFlagsTerminateOnFirstHitEXT |
                        gl_RayFlagsSkipClosestHitShaderEXT,
                    0xFF,
                    1,
                    0,
                    1,
                    event.p,
                    EPS,
                    light_sample.wi,
                    light_sample.dist - EPS,
                    1);
        visible = any_hit_payload.hit == 0;
    }
    if (!visible) {
        return vec3(0);
    }

    uint material_idx = event.material_idx;
    event.wi          = to_local(event.frame, light_sample.wi);

    vec3 bsdf = eval_bsdf(materials.m[material_idx], event);

    if (light_sample.pdf > 0) {
        result = light_sample.indensity * bsdf / light_sample.pdf;
    }
    return result;
}

LightSample sample_reservoir_di_light(const RTLight light,
                                      const SurfaceScatterEvent event,
                                      const uint triangle_idx,
                                      const vec2 light_uv) {
    if (light.light_type == RT_LIGHT_TYPE_AREA && triangle_idx != uint(-1)) {
        LightSample result;
        result.indensity = light.L;

        RTPrimitive mesh_info    = prim_infos.p[light.prim_idx];
        uint        index_offset = mesh_info.index_offset + triangle_idx * 3;
        ivec3       ind          = ivec3(indices.i[index_offset + 0], indices.i[index_offset + 1], indices.i[index_offset + 2]) + ivec3(mesh_info.vertex_offset);

        vec3 p0 = (light.world_matrix * vec4(vertices.v[ind.x], 1.0)).xyz;
        vec3 p1 = (light.world_matrix * vec4(vertices.v[ind.y], 1.0)).xyz;
        vec3 p2 = (light.world_matrix * vec4(vertices.v[ind.z], 1.0)).xyz;

        vec4 n0 = vec4(normals.n[ind.x], 1.0);
        vec4 n1 = vec4(normals.n[ind.y], 1.0);
        vec4 n2 = vec4(normals.n[ind.z], 1.0);

        vec3 bary = vec3(1.0 - light_uv.x - light_uv.y, light_uv.x, light_uv.y);
        vec3 pos  = p0 * bary.x + p1 * bary.y + p2 * bary.z;

        mat4 inv_tr_mat = transpose(inverse(light.world_matrix));
        vec3 nrm        = normalize(vec3(inv_tr_mat * normalize(n0 * bary.x + n1 * bary.y + n2 * bary.z)));

        vec3  wi   = pos - event.p;
        float dist = length(wi);
        if (dist <= EPS) {
            result.wi        = vec3(0);
            result.n         = nrm;
            result.p         = pos;
            result.dist      = 0;
            result.pdf       = 0;
            result.indensity = vec3(0);
            return result;
        }
        wi /= dist;
        dist -= EPS;

        float cos_theta_light = dot(nrm, -wi);
        if (cos_theta_light <= 1e-4) {
            result.wi        = wi;
            result.n         = nrm;
            result.p         = pos;
            result.dist      = dist;
            result.pdf       = 0;
            result.indensity = vec3(0);
            return result;
        }

        float area_pdf = 2.0 / length(cross(p1 - p0, p2 - p0));
        result.wi           = wi;
        result.n            = nrm;
        result.p            = pos;
        result.dist         = dist;
        result.pdf          = area_pdf * dist * dist / abs(cos_theta_light);
        result.triangle_idx = triangle_idx;
        return result;
    }

    LightSample result;
    result.triangle_idx = uint(-1);
    result.n            = vec3(0);

    if (light.light_type == RT_LIGHT_TYPE_INFINITE) {
        float sin_theta = 0;
        vec3  wi        = normalize(uv_to_envdir(light.world_matrix, light_uv, sin_theta));
        result.wi       = wi;
        result.indensity = texture(scene_textures[light.light_texture_id], light_uv).xyz;
        result.pdf       = eval_light_pdf(light, event.p, vec3(0), vec3(0), wi);
        result.p         = event.p + wi * 10000.0;
        result.dist      = 10000.0;
        result.is_infinite = true;
        return result;
    }

    if (light.light_type == RT_LIGHT_TYPE_DIRECTIONAL) {
        result.indensity   = light.L;
        result.wi          = normalize(-light.direction);
        result.pdf         = 1.0;
        result.p           = event.p + result.wi * 10000.0;
        result.dist        = 10000.0;
        result.is_infinite = true;
        return result;
    }

    if (light.light_type == RT_LIGHT_TYPE_POINT) {
        vec3 to_light = light.position - event.p;
        float dist    = length(to_light);
        if (dist <= EPS) {
            result.wi          = vec3(0);
            result.indensity   = vec3(0);
            result.pdf         = 0;
            result.p           = light.position;
            result.dist        = 0;
            result.is_infinite = false;
            return result;
        }
        result.wi          = to_light / dist;
        result.indensity   = light.L / max(dist * dist, 1e-6);
        result.pdf         = 1.0;
        result.p           = light.position;
        result.dist        = dist - EPS;
        result.is_infinite = false;
        return result;
    }

    result.wi          = vec3(0);
    result.indensity   = vec3(0);
    result.pdf         = 0;
    result.p           = event.p;
    result.dist        = 0;
    result.is_infinite = false;
    return result;
}

vec3 calc_primary_hit_emission(const vec3 ray_dir) {
    if (hitPayload.material_idx == uint(-1) || hitPayload.prim_idx == uint(-1)) {
        return vec3(0);
    }
    uint light_idx = prim_infos.p[hitPayload.prim_idx].light_index;
    if (light_idx == uint(-1) || light_idx >= pc_ray.light_num) {
        return vec3(0);
    }
    return eval_light(lights[light_idx], hitPayload.p, hitPayload.n_g, ray_dir);
}

vec3 calc_L(const RestirReservoir r, in SurfaceScatterEvent event) {
    uint light_idx = r.selectedSample.light_idx;
    if (light_idx == uint(-1) || light_idx >= pc_ray.light_num) {
        return vec3(0);
    }

    const RTLight       light  = lights[light_idx];
    LightSample         light_sample =
        sample_reservoir_di_light(light, event, r.selectedSample.triangle_idx, r.selectedSample.light_uv);

    if (light_sample.pdf <= 0 || isBlack(light_sample.indensity)) {
        return vec3(0);
    }

    event.wi = to_local(event.frame, light_sample.wi);
    vec3 bsdf = eval_bsdf(materials.m[event.material_idx], event);
    return light_sample.indensity * bsdf / light_sample.pdf;
}

float calc_target_pdf_for_sample(const RestirData sample_data, in SurfaceScatterEvent event) {
    uint light_idx = sample_data.light_idx;
    if (light_idx == uint(-1) || light_idx >= pc_ray.light_num) {
        return 0.0;
    }

    const RTLight light = lights[light_idx];
    LightSample   light_sample =
        sample_reservoir_di_light(light, event, sample_data.triangle_idx, sample_data.light_uv);

    if (light_sample.pdf <= 0 || isBlack(light_sample.indensity)) {
        return 0.0;
    }

    event.wi = to_local(event.frame, light_sample.wi);
    vec3 bsdf = eval_bsdf(materials.m[event.material_idx], event);
    return length(light_sample.indensity * bsdf / light_sample.pdf);
}

vec3 calc_L_vis(const RestirReservoir r, in SurfaceScatterEvent event) {
    uint light_idx = r.selectedSample.light_idx;
    if (light_idx == uint(-1) || light_idx >= pc_ray.light_num) {
        return vec3(0);
    }

    const RTLight       light  = lights[light_idx];
    LightSample         light_sample =
        sample_reservoir_di_light(light, event, r.selectedSample.triangle_idx, r.selectedSample.light_uv);
    if (light_sample.pdf <= 0 || isBlack(light_sample.indensity)) {
        return vec3(0);
    }

    // Bias the shadow ray origin to reduce self-intersection from GBuffer reconstruction.
    vec3 shadow_origin = offset_ray_origin(event.p, event.frame.n, light_sample.wi, 8.0, 2.0);
    float shadow_tmax   = max(light_sample.dist - EPS, 0.0);

    any_hit_payload.hit = 1;
    traceRayEXT(tlas,
                gl_RayFlagsTerminateOnFirstHitEXT |
                    gl_RayFlagsSkipClosestHitShaderEXT,
                0xFF,
                1,
                0,
                1,
                shadow_origin,
                0.0,
                light_sample.wi,
                shadow_tmax,
                1);
    bool visible = any_hit_payload.hit == 0;
    if (!visible) {
        return vec3(0);
    }

    event.wi = to_local(event.frame, light_sample.wi);
    vec3 bsdf = eval_bsdf(materials.m[event.material_idx], event);
    return r.reservoirWeight * light_sample.indensity * bsdf / light_sample.pdf;
}

float calc_p_hat(const RestirReservoir r, in SurfaceScatterEvent event) {
    return calc_target_pdf_for_sample(r.selectedSample, event);
}

bool combine_reservoir(inout RestirReservoir r1,
                       const RestirReservoir r2,
                       in SurfaceScatterEvent event,
                       out float reevaluated_target_pdf) {
    reevaluated_target_pdf = 0.0;
    if (r2.reservoirWeight <= 0 || r2.M <= 0 || r2.selectedSample.light_idx == uint(-1)) {
        return false;
    }
    reevaluated_target_pdf = calc_target_pdf_for_sample(r2.selectedSample, event);
    if (reevaluated_target_pdf <= 0) {
        return false;
    }
    return stream_reservoir(r1, r2.selectedSample, reevaluated_target_pdf, r2.reservoirWeight * r2.M, r2.M);
}

void combine_reservoir(inout RestirReservoir r1, const RestirReservoir r2, in SurfaceScatterEvent event) {
    float unused_target_pdf;
    combine_reservoir(r1, r2, event, unused_target_pdf);
}

void printf_restir_reservoir(const RestirReservoir r, in SurfaceScatterEvent event) {
    debugPrintfEXT("all message in one line %f %f %f %f %d %d %d %d %d %f  \n",
                   r.reservoirWeight,
                   r.M,
                   r.weightSum,
                   r.targetPdf,
                   r.selectedSample.light_idx,
                   r.selectedSample.triangle_idx,
                   uint(r.selectedSample.light_uv.x * 65535.0),
                   uint(r.selectedSample.light_uv.y * 65535.0),
                   0u,
                   calc_p_hat(r, event));
}

void compate_two_reservoir(const RestirReservoir r1, RestirReservoir r2, in SurfaceScatterEvent event) {
    debugPrintfEXT("W1 %f W2 %f WSum1 %f WSum2 %f M1 %f M2 %f phat1 %f phat2 %f seed1 %d %d %d %d  seed2 %d %d %d %d\n",
                   r1.reservoirWeight,
                   r2.reservoirWeight,
                   r1.weightSum,
                   r2.weightSum,
                   r1.M,
                   r2.M,
                   calc_p_hat(r1, event),
                   calc_p_hat(r2, event),
                   uint(r1.selectedSample.light_uv.x * 65535.0),
                   uint(r1.selectedSample.light_uv.y * 65535.0),
                   r1.selectedSample.light_idx,
                   r1.selectedSample.triangle_idx,
                   uint(r2.selectedSample.light_uv.x * 65535.0),
                   uint(r2.selectedSample.light_uv.y * 65535.0),
                   r2.selectedSample.light_idx,
                   r2.selectedSample.triangle_idx);
}
