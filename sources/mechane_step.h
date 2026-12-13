/* Mechane's STEP reader (slice B2): a small C interface over Open CASCADE Technology, built with it into the
 * MechaneSTEP framework by scripts/opencascade.sh. Mechane uses Open CASCADE Technology, under the LGPL 2.1 with the
 * Open CASCADE exception: this file and mechane_step.cpp are published with its source, so the framework can be
 * rebuilt with another build of the library.
 *
 * A model is read whole: its assembly as a tree of nodes (names, placements), each part's shape meshed once (a part
 * used several times shares its mesh), the colours, and every length in metres. */
#ifndef MECHANE_STEP_H
#define MECHANE_STEP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The framework exports these functions only. */
#define MX_EXPORT __attribute__((visibility("default")))

typedef struct MXStepModel MXStepModel;

/* Called as the parts are meshed, with the share done from 0 to 1. Returns nonzero to cancel. */
typedef int (*MXStepProgress)(void *context, double fraction);

/* Reads the STEP file at `path`. On failure or cancel, returns NULL with a sentence in `message`. */
MX_EXPORT MXStepModel *mx_step_read(const char *path, MXStepProgress progress, void *context, char *message, size_t messageSize);
MX_EXPORT void mx_step_free(MXStepModel *model);

/* How many parts could not be meshed: they are left out, their nodes kept with an empty mesh. */
MX_EXPORT int32_t mx_step_skipped_count(const MXStepModel *model);

/* The nodes, parents before children. A root's parent is -1. */
MX_EXPORT int32_t mx_step_node_count(const MXStepModel *model);
/* Its name in UTF-8, empty when the file gives none. */
MX_EXPORT const char *mx_step_node_name(const MXStepModel *model, int32_t node);
MX_EXPORT int32_t mx_step_node_parent(const MXStepModel *model, int32_t node);
/* Its placement in its parent, a 4 by 4 matrix by columns, translation in metres. */
MX_EXPORT void mx_step_node_transform(const MXStepModel *model, int32_t node, double out[16]);
/* Its mesh, or -1 for a node that only holds others. */
MX_EXPORT int32_t mx_step_node_mesh(const MXStepModel *model, int32_t node);

/* The meshes: positions in metres and normals, three floats a vertex, and triangles as three indices each. */
MX_EXPORT int32_t mx_step_mesh_count(const MXStepModel *model);
MX_EXPORT int32_t mx_step_mesh_vertex_count(const MXStepModel *model, int32_t mesh);
MX_EXPORT const float *mx_step_mesh_positions(const MXStepModel *model, int32_t mesh);
MX_EXPORT const float *mx_step_mesh_normals(const MXStepModel *model, int32_t mesh);
/* A mesh's triangles come in groups, one colour each. */
MX_EXPORT int32_t mx_step_mesh_group_count(const MXStepModel *model, int32_t mesh);
MX_EXPORT int32_t mx_step_mesh_group_index_count(const MXStepModel *model, int32_t mesh, int32_t group);
MX_EXPORT const uint32_t *mx_step_mesh_group_indices(const MXStepModel *model, int32_t mesh, int32_t group);
/* The group's colour as sRGB and alpha, from 0 to 1. Returns 0 when the file gives none. */
MX_EXPORT int mx_step_mesh_group_color(const MXStepModel *model, int32_t mesh, int32_t group, float out[4]);

#ifdef __cplusplus
}
#endif

#endif
