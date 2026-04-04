#include "gi_commons.h"

layout(buffer_reference, std430, buffer_reference_align = 4) buffer RestirGIReservoir_ { RestirGIReservoir r[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) buffer GBuffer_ { GBuffer r[]; };

RestirGIReservoir_ temporal_reservoirs = RestirGIReservoir_(scene_desc.restir_temporal_reservoir_addr);
RestirGIReservoir_ spatial_reservoirs  = RestirGIReservoir_(scene_desc.restir_spatial_reservoir_addr);
RestirGIReservoir_ pass_reservoir      = RestirGIReservoir_(scene_desc.restir_pass_reservoir_addr);
GBuffer_           gbuffer             = GBuffer_(scene_desc.gbuffer_addr);

const uint GI_BIAS_CORRECTION_OFF        = 0u;
const uint GI_BIAS_CORRECTION_BASIC      = 1u;
const uint GI_BIAS_CORRECTION_RAY_TRACED = 2u;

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

void load_gbuffer() {
    uint idx             = gbuffer_current_base() + pixel_idx;
    gBuffer_normal       = gbuffer.r[idx].normal;
    gBuffer_position     = gbuffer.r[idx].position;
    gBuffer_material_idx = gbuffer.r[idx].material_idx;
    gBuffer_uv           = gbuffer.r[idx].uv;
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
    gb.uv           = vec2(0);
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
    float center_depth         = max(surface_linear_depth(center_pos), 1e-4);
    float neighbor_depth       = surface_linear_depth(neighbor_pos);
    float relative_depth_error = abs(center_depth - neighbor_depth) / center_depth;
    if (relative_depth_error > depth_threshold) {
        return false;
    }
    if (enable_material_similarity && center_material_idx != neighbor_material_idx) {
        return false;
    }
    return true;
}

RestirGIReservoir init_restir_gi_reservoir() {
    RestirGIReservoir reservoir;
    reservoir.weightSum                 = 0;
    reservoir.targetPdf                 = 0;
    reservoir.M                         = 0;
    reservoir.reservoirWeight           = 0;
    reservoir.selectedSample.position   = vec3(0);
    reservoir.selectedSample.normal     = vec3(0);
    reservoir.selectedSample.radiance   = vec3(0);
    reservoir.selectedSample.age        = 0;
    reservoir.selectedSample.prim_idx   = uint(-1);
    reservoir.selectedSample.pad0       = 0;
    reservoir.selectedSample.pad1       = 0;
    reservoir.selectedSample.pad2       = 0;
    reservoir.selectedSample.samplePad0 = 0;
    reservoir.selectedSample.samplePad1 = 0;
    return reservoir;
}

bool is_valid_gi_sample(const RestirGISample sample_data) {
    return !isBlack(sample_data.radiance) && sample_data.prim_idx != uint(-1);
}

bool stream_reservoir(inout RestirGIReservoir reservoir,
                      const RestirGISample candidate,
                      const float target_pdf,
                      const float source_pdf_inv,
                      const float sample_count,
                      inout uvec4 rng_state) {
    float w = target_pdf * source_pdf_inv;
    if (w <= 0 || sample_count <= 0) {
        return false;
    }

    reservoir.weightSum += w;
    reservoir.M += sample_count;
    bool selected = rand1(rng_state) < w / reservoir.weightSum;
    if (selected) {
        reservoir.selectedSample = candidate;
        reservoir.targetPdf      = target_pdf;
    }
    return selected;
}

void finalize_reservoir(inout RestirGIReservoir reservoir) {
    if (reservoir.M <= 0 || reservoir.targetPdf <= 0) {
        reservoir.reservoirWeight = 0;
        return;
    }
    reservoir.reservoirWeight = reservoir.weightSum / (reservoir.targetPdf * reservoir.M);
}

void finalize_reservoir_with_normalization(inout RestirGIReservoir reservoir,
                                           const float normalization_numerator,
                                           const float normalization_denominator) {
    float denom = reservoir.targetPdf * normalization_denominator;
    if (denom <= 0 || normalization_numerator <= 0) {
        reservoir.reservoirWeight = 0;
        return;
    }
    reservoir.reservoirWeight = reservoir.weightSum * normalization_numerator / denom;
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

vec3 eval_gi_sample_unshadowed(inout SurfaceScatterEvent event, const RestirGISample sample_data) {
    if (!is_valid_gi_sample(sample_data)) {
        return vec3(0);
    }
    vec3 to_sample = sample_data.position - event.p;
    float dist     = length(to_sample);
    if (dist <= EPS) {
        return vec3(0);
    }
    vec3 wi_world = to_sample / dist;
    event.wi      = to_local(event.frame, wi_world);
    vec3 bsdf     = eval_bsdf(materials.m[event.material_idx], event);
    return bsdf * sample_data.radiance;
}

bool test_gi_sample_visibility(in SurfaceScatterEvent event, const RestirGISample sample_data) {
    vec3 to_sample = sample_data.position - event.p;
    float dist     = length(to_sample);
    if (dist <= EPS) {
        return false;
    }
    vec3 wi_world      = to_sample / dist;
    vec3 shadow_origin = offset_ray_origin(event.p, event.frame.n, wi_world, 8.0, 2.0);
    float shadow_tmax  = max(dist - EPS, 0.0);

    HitPayload saved_payload = hitPayload;
    hitPayload.material_idx = uint(-1);
    hitPayload.prim_idx     = uint(-1);
    traceRayEXT(tlas,
                gl_RayFlagsOpaqueEXT,
                0xFF,
                0,
                0,
                0,
                shadow_origin,
                0.0,
                wi_world,
                shadow_tmax + EPS,
                0);
    bool visible = hitPayload.prim_idx == sample_data.prim_idx;
    hitPayload   = saved_payload;
    return visible;
}

bool conservative_visibility_to_sample(in SurfaceScatterEvent event, const vec3 sample_position) {
    vec3 to_sample = sample_position - event.p;
    float dist     = length(to_sample);
    if (dist <= EPS) {
        return false;
    }
    vec3 wi_world      = to_sample / dist;
    vec3 shadow_origin = offset_ray_origin(event.p, event.frame.n, wi_world, 8.0, 2.0);
    float shadow_tmax  = max(dist - EPS, 0.0);

    AnyHitPayload saved_any_payload = any_hit_payload;
    any_hit_payload.hit = 0;
    traceRayEXT(tlas,
                gl_RayFlagsTerminateOnFirstHitEXT |
                    gl_RayFlagsSkipClosestHitShaderEXT,
                0xFF,
                1,
                0,
                1,
                shadow_origin,
                0.0,
                wi_world,
                shadow_tmax + EPS,
                1);
    bool visible    = any_hit_payload.hit == 0;
    any_hit_payload = saved_any_payload;
    return visible;
}

float calc_target_pdf_for_sample(const RestirGISample sample_data, in SurfaceScatterEvent event);

vec3 sample_secondary_direct_lighting(in SurfaceScatterEvent secondary_event, inout uvec4 rng_state) {
    if (pc_ray.light_num == 0) {
        return vec3(0);
    }
    SurfaceScatterEvent local_event = secondary_event;
    return uniform_sample_one_light(rng_state, local_event, pc_ray.light_num, true, false);
}

bool restir_sample_gi(in SurfaceScatterEvent event,
                      inout uvec4 rng_state,
                      out RestirGISample sample_data,
                      out float source_pdf_inv) {
    sample_data.position = vec3(0);
    sample_data.normal   = vec3(0);
    sample_data.radiance = vec3(0);
    sample_data.age      = 0;
    sample_data.prim_idx = uint(-1);
    sample_data.pad0     = 0;
    sample_data.pad1     = 0;
    sample_data.pad2     = 0;
    sample_data.samplePad0 = 0;
    sample_data.samplePad1 = 0;
    source_pdf_inv = 0.0;

    SurfaceScatterEvent local_event = event;
    BsdfSampleRecord bsdf_record = sample_bsdf(materials.m[local_event.material_idx], local_event, rand2(rng_state));
    if (bsdf_record.pdf <= 0 || isBlack(bsdf_record.f)) {
        return false;
    }

    vec3 secondary_ray_dir = to_world(local_event.frame, local_event.wi);
    hitPayload.material_idx = uint(-1);
    hitPayload.prim_idx     = uint(-1);
    traceRayEXT(tlas,
                gl_RayFlagsOpaqueEXT,
                0xFF,
                0,
                0,
                0,
                offset_ray_origin(event.p, secondary_ray_dir),
                0.0,
                secondary_ray_dir,
                10000.0,
                0);

    if (hitPayload.material_idx == uint(-1)) {
        return false;
    }

    SurfaceScatterEvent secondary_event = make_surface_scatter_event(hitPayload, -secondary_ray_dir);
    vec3 direct_radiance = sample_secondary_direct_lighting(secondary_event, rng_state);
    vec3 emissive_radiance = calc_primary_hit_emission(-secondary_ray_dir);
    vec3 secondary_radiance = direct_radiance + emissive_radiance;
    if (isBlack(secondary_radiance)) {
        return false;
    }

    sample_data.position = hitPayload.p;
    sample_data.normal   = hitPayload.n_g;
    sample_data.radiance = secondary_radiance;
    sample_data.prim_idx = hitPayload.prim_idx;
    sample_data.pad0     = luminance(bsdf_record.f);
    sample_data.pad1     = bsdf_record.pdf;
    sample_data.pad2     = luminance(secondary_radiance);
    source_pdf_inv       = 1.0 / max(bsdf_record.pdf, 1e-6);

    return true;
}

RestirGIReservoir SampleGIReservoir(in SurfaceScatterEvent event, inout uvec4 rng_state, const uint sample_count) {
    // ReSTIR GI initial sample path: one secondary sample -> one initial reservoir.
    // Additional sample_count handling is intentionally disabled for now.
    (sample_count);
    RestirGIReservoir reservoir = init_restir_gi_reservoir();
    RestirGISample candidate;
    float source_pdf_inv = 0.0;
    if (!restir_sample_gi(event, rng_state, candidate, source_pdf_inv)) {
        return reservoir;
    }
    if (!is_valid_gi_sample(candidate) || source_pdf_inv <= 0.0) {
        return reservoir;
    }

    float target_pdf          = calc_target_pdf_for_sample(candidate, event);
    reservoir.selectedSample  = candidate;
    reservoir.weightSum       = source_pdf_inv;
    reservoir.reservoirWeight = source_pdf_inv;
    reservoir.M               = 1.0;
    reservoir.targetPdf       = max(target_pdf, 0.0);
    return reservoir;
}

vec3 calc_L(const RestirGIReservoir r, in SurfaceScatterEvent event) {
    if (!is_valid_gi_sample(r.selectedSample)) {
        return vec3(0);
    }
    return eval_gi_sample_unshadowed(event, r.selectedSample);
}

float calc_target_pdf_for_sample(const RestirGISample sample_data, in SurfaceScatterEvent event) {
    if (!is_valid_gi_sample(sample_data)) {
        return 0.0;
    }
    return max(0.0, luminance(eval_gi_sample_unshadowed(event, sample_data)));
}

float calc_gi_jacobian(const vec3 receiver_pos, const vec3 neighbor_receiver_pos, const RestirGISample sample_data) {
    vec3 sample_to_receiver = receiver_pos - sample_data.position;
    vec3 sample_to_neighbor = neighbor_receiver_pos - sample_data.position;

    float d2_receiver = dot(sample_to_receiver, sample_to_receiver);
    float d2_neighbor = dot(sample_to_neighbor, sample_to_neighbor);
    if (d2_receiver <= 1e-8 || d2_neighbor <= 1e-8) {
        return 0.0;
    }

    vec3 wr = sample_to_receiver / sqrt(d2_receiver);
    vec3 wn = sample_to_neighbor / sqrt(d2_neighbor);
    float cos_receiver = clamp(dot(sample_data.normal, wr), 0.0, 1.0);
    float cos_neighbor = clamp(dot(sample_data.normal, wn), 0.0, 1.0);
    if (cos_receiver <= 1e-4 || cos_neighbor <= 1e-4) {
        return 0.0;
    }

    float jacobian = (cos_receiver / cos_neighbor) * (d2_neighbor / d2_receiver);
    if (isnan(jacobian) || isinf(jacobian) || jacobian <= 0.0) {
        return 0.0;
    }

    // Match RTXDI GI validation semantics:
    // reject outliers, then clamp to limit variance amplification.
    if (jacobian > 10.0 || jacobian < (1.0 / 10.0)) {
        return 0.0;
    }
    return clamp(jacobian, 1.0 / 3.0, 3.0);
}

vec3 calc_L_vis(const RestirGIReservoir r, in SurfaceScatterEvent event) {
    if (!is_valid_gi_sample(r.selectedSample)) {
        return vec3(0);
    }
    if (!test_gi_sample_visibility(event, r.selectedSample)) {
        return vec3(0);
    }
    return r.reservoirWeight * eval_gi_sample_unshadowed(event, r.selectedSample);
}

float calc_p_hat(const RestirGIReservoir r, in SurfaceScatterEvent event) {
    return calc_target_pdf_for_sample(r.selectedSample, event);
}

bool combine_reservoir(inout RestirGIReservoir r1,
                       const RestirGIReservoir r2,
                       in SurfaceScatterEvent event,
                       out float reevaluated_target_pdf,
                       inout uvec4 rng_state) {
    reevaluated_target_pdf = 0.0;
    if (r2.reservoirWeight <= 0 || r2.M <= 0 || !is_valid_gi_sample(r2.selectedSample)) {
        return false;
    }
    reevaluated_target_pdf = calc_target_pdf_for_sample(r2.selectedSample, event);
    if (reevaluated_target_pdf <= 0) {
        return false;
    }
    return stream_reservoir(r1, r2.selectedSample, reevaluated_target_pdf, r2.reservoirWeight * r2.M, r2.M, rng_state);
}

bool combine_reservoir_with_jacobian(inout RestirGIReservoir r1,
                                     const RestirGIReservoir r2,
                                     in SurfaceScatterEvent event,
                                     const vec3 neighbor_receiver_pos,
                                     out float reevaluated_target_pdf,
                                     inout uvec4 rng_state) {
    reevaluated_target_pdf = 0.0;
    if (r2.reservoirWeight <= 0 || r2.M <= 0 || !is_valid_gi_sample(r2.selectedSample)) {
        return false;
    }
    float jacobian = calc_gi_jacobian(event.p, neighbor_receiver_pos, r2.selectedSample);
    if (jacobian <= 0) {
        return false;
    }
    reevaluated_target_pdf = calc_target_pdf_for_sample(r2.selectedSample, event);
    if (reevaluated_target_pdf <= 0) {
        return false;
    }
    float source_pdf_inv = (r2.reservoirWeight * r2.M) * jacobian;
    return stream_reservoir(r1, r2.selectedSample, reevaluated_target_pdf, source_pdf_inv, r2.M, rng_state);
}

void combine_reservoir(inout RestirGIReservoir r1, const RestirGIReservoir r2, in SurfaceScatterEvent event, inout uvec4 rng_state) {
    float ignored_pdf;
    combine_reservoir(r1, r2, event, ignored_pdf, rng_state);
}
