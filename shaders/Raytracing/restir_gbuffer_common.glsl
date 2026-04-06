layout(buffer_reference, std430, buffer_reference_align = 4) buffer GBuffer_ { GBuffer r[]; };

GBuffer_ gbuffer = GBuffer_(scene_desc.gbuffer_addr);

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
