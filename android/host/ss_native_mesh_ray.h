/* A ray through a triangle mesh: ss_native_mopp.c walks the tree, ss_native_mesh.c does the triangles. */
#ifndef SS_NATIVE_MESH_RAY_H
#define SS_NATIVE_MESH_RAY_H
#include <arm_neon.h>
#include <stdint.h>

typedef struct {
    const uint8_t *mesh;
    uint8_t *run, *out;                             /* the walker's object and the result it fills */
    uint32_t mask, info, groups;                    /* key mask; filter word of the ray, its row of the group table */
    int filter;
    double from[3], to[3];
    float32x4_t scale;
} ss_mesh_ray;

int ss_native_mesh_ray_open(ss_mesh_ray *r, uint32_t self);     /* 0: this ray needs the calls of the original */
void ss_native_mesh_ray(const ss_mesh_ray *r, uint32_t key);
#endif
