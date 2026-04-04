#ifndef GI_COMMONS_H
#define GI_COMMONS_H

#include "../commons.h"
#include "../RestirDI/di_commons.h"

#ifdef __cplusplus
struct ALIGN16 RestirGISample {
    vec3 position;
    float pad0;
    vec3 normal;
    float pad1;
    vec3 radiance;
    float pad2;
    uint age;
    uint prim_idx;
    uint samplePad0;
    uint samplePad1;
};

struct ALIGN16 RestirGIReservoir {
    float weightSum;
    float targetPdf;
    float M;
    float reservoirWeight;
    ALIGN16 RestirGISample selectedSample;
};

static_assert(sizeof(RestirGISample) == 64, "RestirGISample host layout must match std430 (64 bytes)");
static_assert(sizeof(RestirGIReservoir) == 80, "RestirGIReservoir host layout must match std430 (80 bytes)");
#else
struct RestirGISample {
    vec3 position;
    float pad0;
    vec3 normal;
    float pad1;
    vec3 radiance;
    float pad2;
    uint age;
    uint prim_idx;
    uint samplePad0;
    uint samplePad1;
};

struct RestirGIReservoir {
    float weightSum;
    float targetPdf;
    float M;
    float reservoirWeight;
    RestirGISample selectedSample;
};
#endif

#endif
