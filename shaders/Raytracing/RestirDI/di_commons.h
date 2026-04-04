#ifndef DI_COMMONS_H
#define DI_COMMONS_H
#ifdef __cplusplus
using vec2  = glm::vec2;
using ivec3 = glm::ivec3;
using vec3  = glm::vec3;
using vec4  = glm::vec4;
using mat4  = glm::mat4;
using uvec4 = glm::uvec4;
using ivec2 = glm::ivec2;
using uint  = unsigned int;
using uvec2 = glm::uvec2;
#define ALIGN16 alignas(16)

#endif

struct RestirData {
    uint  light_idx;
    uint  triangle_idx;
    vec2  light_uv;
};

struct RestirDIPC {
    vec3  sky_col;
    uint  frame_num;
    uint  light_num;
    uint  max_depth;
    uint  min_depth;
    uint  enable_sample_bsdf;
    uint  enable_sample_light;
    uint  enable_accumulation;
    // Active chain toggles used by shaders for current DI/GI pass execution.
    uint  do_temporal_reuse;
    uint  do_spatial_reuse;
    // UI/runtime toggles for DI and GI chains.
    uint  do_temporal_reuse_di;
    uint  do_spatial_reuse_di;
    uint  do_temporal_reuse_gi;
    uint  do_spatial_reuse_gi;
    uint  spatial_sample_count;
    float temporal_depth_threshold;
    float temporal_normal_threshold;
    float spatial_depth_threshold;
    float spatial_normal_threshold;
    float spatial_sampling_radius;
    uint  temporal_search_radius;
    uint  enable_material_similarity;
    uint  gbuffer_current_index;
    uint  frame_num_from_view_changed;
    uint  max_history_length;
    uint  per_frame_light_sample_count;
    uint  per_frame_brdf_sample_count;
    uint  enable_di;
    uint  enable_gi;
    uint  restir_mode;// 0: DI, 1: GI
    uint  output_additive;
    uint  gi_sample_count;
    float gi_scale;
    uint  gi_temporal_bias_correction_mode; // 0: off, 1: basic, 2: ray-traced
    uint  gi_spatial_bias_correction_mode;  // 0: off, 1: basic, 2: ray-traced
    uint  gi_max_reservoir_age;
    uint  gi_enable_permutation_sampling;
    uint  gi_enable_fallback_sampling;
    uint  gi_uniform_random_number;
    uint  gi_enable_final_visibility;
    uint  debug_mode;
    float debug_scale;
    uint  debug_padding0;
};

struct RestirReservoir {
    // RIS streaming weight sum.
    float weightSum;
    // Target PDF (or p-hat) of the selected sample.
    float targetPdf;
    // Number of candidates represented by this reservoir.
    float M;
    // Final reservoir weight after finalize.
    float reservoirWeight;
    RestirData selectedSample;
};

#endif
