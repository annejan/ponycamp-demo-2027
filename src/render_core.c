// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// One band of the screen, RENDER_BAND_W wide: a small3dlib of its own (band
// 1 renames every external S3L_ symbol, src/s3l_rename_b.h), so that the
// two bands can draw at the same time on the two cores.
//
// A band sees the whole scene through its own projection: twice the focal
// length (small3dlib scales by half its own width), and a shear in camera
// space, x += 0.5 z (left) or -0.5 z (right), that puts the band's centre
// at its edge of the screen. The shear is an exact integer in small3dlib's
// fixed point (256), so the two halves meet without a seam.
//
// small3dlib draws; this file shades the pixels it hands over: a texel times
// the light of its triangle, worked out once per triangle.

#ifndef RC_BAND
#define RC_BAND 0
#endif

#include "render_shared.h"

#include <math.h>

#if RC_BAND == 1
#include "s3l_rename_b.h"
#define RC(name) rc1_##name
#else
#define RC(name) rc0_##name
#endif

#define BAND_X0 (RC_BAND * RENDER_BAND_W)

#define S3L_RESOLUTION_X           RENDER_BAND_W
#define S3L_RESOLUTION_Y           DEMO_H
#define S3L_PIXEL_FUNCTION         render_pixel
#define S3L_PERSPECTIVE_CORRECTION 2
#define S3L_PC_APPROX_LENGTH       16
// 3: triangles through the near plane are cut, with correct texturing. The
// ground passes under the camera; push (1) warped it.
#define S3L_NEAR_CROSS_STRATEGY    3
#define S3L_SORT                   0
#define S3L_STENCIL_BUFFER         0
#define S3L_Z_BUFFER               DEMO_ZBUFFER
#define S3L_REDUCED_Z_BUFFER_GRANULARITY RENDER_Z_GRANULARITY

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define DEMO_HOT IRAM_ATTR
#else
#define DEMO_HOT
#endif

#include "small3dlib.h"

#define rs render_shared

static S3L_Model3D models[RENDER_MAX_OBJECTS];
static S3L_Mat4    matrices[RENDER_MAX_OBJECTS];
static S3L_Scene   scene3d;
static uint32_t    pixels, triangles;

// The current triangle
static uint32_t        tri_id = UINT32_MAX;
static const uint16_t* tex;
static S3L_Vec4        uv0, uv1, uv2;
static uint32_t        lr, lg, lb;  // light, 256 = 1.0
static uint32_t        ar, ag, ab;  // fog added after the light, in RGB565 steps * 256
static uint8_t         plain;       // light is exactly 1.0 and no fog

static inline uint32_t light_channel(float v) {
    if (v < 0.0f) return 0;
    if (v > 3.9f) v = 3.9f;
    return (uint32_t)(v * 256.0f);
}

static DEMO_HOT void triangle_setup(const S3L_PixelInfo* p) {
    const unsigned        mi    = p->modelIndex;
    const render_obj_t*   o     = &rs.objs[mi];
    const demo_mesh_t*    m     = o->mesh;
    const render_light_t* light = rs.light;
    tex                         = m->texels;
    S3L_getIndexedTriangleValues(p->triangleIndex, m->triangles, m->uvs, 2, &uv0, &uv1, &uv2);
    triangles++;
    if (o->emissive) {
        lr = lg = lb = 256;
        ar = ag = ab = 0;
        plain        = 1;
        return;
    }
    const float* n = m->tri_normal + p->triangleIndex * 3;
    const float* c = m->tri_centre + p->triangleIndex * 3;
    const float* s = rs.obj_sun[mi];
    float        d = n[0] * s[0] + n[1] * s[1] + n[2] * s[2];
    if (o->two_sided && d < 0.0f) d = -d;
    if (d < 0.0f) d = 0.0f;
    float r = light->ambient[0] + light->sun[0] * d;
    float g = light->ambient[1] + light->sun[1] * d;
    float b = light->ambient[2] + light->sun[2] * d;
    const float sc = rs.obj_scale[mi];
    if (light->fire_radius > 0.0f) {
        const float* f     = rs.obj_fire[mi];
        const float  dx    = f[0] - c[0], dy = f[1] - c[1], dz = f[2] - c[2];
        const float  dist2 = (dx * dx + dy * dy + dz * dz) * sc * sc;
        const float  rad2  = light->fire_radius * light->fire_radius;
        if (dist2 < rad2) {
            const float dist = sqrtf(dist2) + 1e-3f;
            float       att  = 1.0f - dist / light->fire_radius;
            att *= att;
            float nf = (n[0] * dx + n[1] * dy + n[2] * dz) * sc / dist;
            if (o->two_sided && nf < 0.0f) nf = -nf;
            nf = 0.35f + 0.65f * (nf > 0.0f ? nf : 0.0f);
            r += light->fire[0] * att * nf;
            g += light->fire[1] * att * nf;
            b += light->fire[2] * att * nf;
        }
    }
    // Haze: towards the fog colour with the distance of the triangle's centre
    float fog = 0.0f;
    if (light->fog_end > 0.0f) {
        const float(*R)[3] = rs.obj_rot[mi];
        float w[3];
        for (int k = 0; k < 3; k++) {
            w[k] = rs.obj_pos[mi][k] + (R[k][0] * c[0] + R[k][1] * c[1] + R[k][2] * c[2]) * sc - rs.cam_pos[k];
        }
        const float dist = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
        fog              = (dist - light->fog_start) / (light->fog_end - light->fog_start);
        fog              = fog < 0.0f ? 0.0f : fog > 1.0f ? 1.0f : fog;
    }
    r *= 1.0f - fog;
    g *= 1.0f - fog;
    b *= 1.0f - fog;
    lr    = light_channel(r);
    lg    = light_channel(g);
    lb    = light_channel(b);
    ar    = (uint32_t)(light->fog[0] * fog * 31.0f * 256.0f);
    ag    = (uint32_t)(light->fog[1] * fog * 63.0f * 256.0f);
    ab    = (uint32_t)(light->fog[2] * fog * 31.0f * 256.0f);
    plain = lr == 256 && lg == 256 && lb == 256 && fog == 0.0f;
}

static inline DEMO_HOT void render_pixel(S3L_PixelInfo* p) {
#ifdef RENDER_PROBE
    if (rs.debug & RENDER_DEBUG_NO_PIXEL) {
        pixels++;
        return;
    }
#endif
    if (p->triangleID != tri_id) {
        tri_id = p->triangleID;
        triangle_setup(p);
#ifdef RENDER_PROBE
        if (rs.debug & RENDER_DEBUG_NO_LIGHT) plain = 1;
#endif
    }
#ifdef RENDER_PROBE
    if (rs.debug & RENDER_DEBUG_NO_TEXTURE) {
        uint16_t* px = rs.fb + p->y * DEMO_W + p->x + BAND_X0;
        pixels++;
        *px = 0x8410;
        return;
    }
#endif
    // UVs are S3L units, 512 a texture width; the texture is 128x128 and
    // repeats.
    const S3L_Unit u  = S3L_interpolateBarycentric(uv0.x, uv1.x, uv2.x, p->barycentric);
    const S3L_Unit v  = S3L_interpolateBarycentric(uv0.y, uv1.y, uv2.y, p->barycentric);
    const uint32_t t  = tex[((((uint32_t)v >> 2) & 127) << 7) | (((uint32_t)u >> 2) & 127)];
    uint16_t*      px = rs.fb + p->y * DEMO_W + p->x + BAND_X0;
    pixels++;
    if (plain) {
        *px = (uint16_t)t;
        return;
    }
    uint32_t r = ((t >> 11) * lr + ar) >> 8, g = (((t >> 5) & 63) * lg + ag) >> 8, b = ((t & 31) * lb + ab) >> 8;
    if (r > 31) r = 31;
    if (g > 63) g = 63;
    if (b > 31) b = 31;
    *px = (uint16_t)(r << 11 | g << 5 | b);
}

// Inside the half's view? A sphere against the four sides of its sheared
// frustum: |x| <= z / 2 (twice the focal length over half the width) and
// |y| <= z * 0.6 (240 rows against 200 columns), and in front of the camera.
static int sphere_visible(const S3L_Mat4 m, const demo_mesh_t* mesh, int32_t scale) {
    S3L_Vec4 c = {mesh->sphere[0], mesh->sphere[1], mesh->sphere[2], S3L_F};
    S3L_vec3Xmat4(&c, (S3L_Unit(*)[4])m);
    const float r = (float)mesh->sphere[3] * scale / S3L_F;
    const float x = (float)c.x, y = (float)c.y, z = (float)c.z;
    if (z < S3L_NEAR - r) return 0;
    if (x - 0.5f * z > r * 1.1181f || -x - 0.5f * z > r * 1.1181f) return 0;
    if (y - 0.6f * z > r * 1.1662f || -y - 0.6f * z > r * 1.1662f) return 0;
    return 1;
}

static inline int outside(const S3L_Vec4* p0, const S3L_Vec4* p1, const S3L_Vec4* p2) {
#define CLIP(c, cmp, v) (p0->c cmp(v) && p1->c cmp(v) && p2->c cmp(v))
    return CLIP(z, <=, S3L_NEAR) || CLIP(x, <, 0) || CLIP(x, >=, S3L_RESOLUTION_X) || CLIP(y, <, 0) ||
           CLIP(y, >, S3L_RESOLUTION_Y);
#undef CLIP
}

// small3dlib's S3L_drawScene for models with their own matrix, without
// sorting, with two changes: a model outside the half's view is skipped
// whole, and of a triangle that the near plane cuts in two each part is
// tested on its own. small3dlib tests only the first part and drops the
// second with it (small3dlib.h:2882, c986e9b): a hole in the ground at the
// bottom of the picture, once the screen was drawn in two halves.
static void draw_models(S3L_Unit focal) {
    S3L_Vec4 tr[6];
    for (int mi = 0; mi < rs.count; mi++) {
        const S3L_Model3D* model = &models[mi];
        if (!sphere_visible(matrices[mi], rs.objs[mi].mesh, rs.objs[mi].scale)) continue;
        const uint8_t cull = model->config.backfaceCulling;
        for (S3L_Index ti = 0; ti < model->triangleCount; ti++) {
            _S3L_projectTriangle(model, ti, matrices[mi], focal, tr);
            const uint8_t state = _S3L_projectedTriangleState;
            // The first part keeps the triangle's turn: it decides the culling
            // of both
            if (cull != 0) {
                const int8_t w = S3L_triangleWinding(tr[0].x, tr[0].y, tr[1].x, tr[1].y, tr[2].x, tr[2].y);
                if ((cull == 1 && w > 0) || (cull == 2 && w < 0)) continue;
            }
            if (!outside(&tr[0], &tr[1], &tr[2])) S3L_drawTriangle(tr[0], tr[1], tr[2], (S3L_Index)mi, ti);
            if (state == 2 && !outside(&tr[3], &tr[4], &tr[5])) {
                _S3L_triangleRemapBarycentrics[0] = _S3L_triangleRemapBarycentrics[3];
                _S3L_triangleRemapBarycentrics[1] = _S3L_triangleRemapBarycentrics[4];
                _S3L_triangleRemapBarycentrics[2] = _S3L_triangleRemapBarycentrics[5];
                S3L_drawTriangle(tr[3], tr[4], tr[5], (S3L_Index)mi, ti);
            }
        }
    }
}

void RC(draw)(void) {
    const uint64_t start = rs.clock_us ? rs.clock_us() : 0;
    if (rs.background) rs.background(rs.fb, BAND_X0, BAND_X0 + RENDER_BAND_W);
    pixels    = 0;
    triangles = 0;
    tri_id    = UINT32_MAX;
    // camera space, then the band's shear: out_x = x + k z (m[0][2] = k F)
    S3L_Mat4 shear;
    S3L_mat4Init(shear);
    shear[0][2] = RC_BAND == 0 ? S3L_F / 2 : -S3L_F / 2;
    S3L_Mat4 cam;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) cam[i][j] = rs.cam_matrix[i][j];
    for (int i = 0; i < rs.count; i++) {
        const render_obj_t* o = &rs.objs[i];
        const demo_mesh_t*  m = o->mesh;
        S3L_model3DInit(m->vertices, m->vertex_count, m->triangles, m->triangle_count, &models[i]);
        S3L_Transform3D t;
        S3L_transform3DSet(o->pos[0], o->pos[1], o->pos[2], o->rot[0], o->rot[1], o->rot[2], o->scale, o->scale,
                           o->scale, &t);
        S3L_makeWorldMatrix(t, matrices[i]);
        S3L_mat4Xmat4(matrices[i], cam);
        S3L_mat4Xmat4(matrices[i], shear);
        models[i].customTransformMatrix  = &matrices[i];
        models[i].config.backfaceCulling = o->two_sided ? 0 : 2;
    }
    S3L_sceneInit(models, (S3L_Index)rs.count, &scene3d);  // for its camera: at the origin, unturned
    scene3d.camera.focalLength = rs.focal * RENDER_BANDS;
    S3L_newFrame();
    draw_models(scene3d.camera.focalLength);
    rs.band_us[RC_BAND] = rs.clock_us ? (uint32_t)(rs.clock_us() - start) : 0;
}

uint8_t RC(zbuf)(int x, int y) {
#if S3L_Z_BUFFER == 2
    return S3L_zBuffer[y * RENDER_BAND_W + x];
#else
    (void)x, (void)y;
    return 255;
#endif
}

uint32_t RC(pixels)(void) {
    return pixels;
}

uint32_t RC(triangles)(void) {
    return triangles;
}

#if RC_BAND == 0
// Rotates v by the transposed (inverse) rotation of `rot`
static void to_object_space(const int32_t rot[3], const float in[3], float out[3]) {
    S3L_Mat4 m;
    S3L_makeRotationMatrixZXY(rot[0], rot[1], rot[2], m);
    // S3L_vec3Xmat4 rotates by out_j = sum_i in_i m[j][i]. The inverse of a
    // rotation is its transpose: out_j = sum_i in_i m[i][j].
    for (int j = 0; j < 3; j++) {
        out[j] = (in[0] * m[0][j] + in[1] * m[1][j] + in[2] * m[2][j]) / S3L_F;
    }
}

void rc0_prepare_camera(const render_cam_t* cam) {
    S3L_Transform3D t;
    S3L_transform3DSet(cam->pos[0], cam->pos[1], cam->pos[2], cam->rot[0], cam->rot[1], cam->rot[2], S3L_F, S3L_F,
                       S3L_F, &t);
    S3L_Mat4 m;
    S3L_makeCameraMatrix(t, m);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) rs.cam_matrix[i][j] = m[i][j];
    for (int k = 0; k < 3; k++) rs.cam_pos[k] = cam->pos[k] / (float)S3L_F;
    rs.focal = cam->focal > 0 ? cam->focal : S3L_F;
}

void rc0_prepare_objects(void) {
    const render_light_t* l = rs.light;
    for (int i = 0; i < rs.count; i++) {
        const render_obj_t* o = &rs.objs[i];
        rs.obj_scale[i]       = o->scale / (float)S3L_F;
        to_object_space(o->rot, l->sun_dir, rs.obj_sun[i]);
        S3L_Mat4 m;
        S3L_makeRotationMatrixZXY(o->rot[0], o->rot[1], o->rot[2], m);
        // world_k = sum_i local_i m[k][i] (S3L_vec3Xmat4)
        for (int k = 0; k < 3; k++) {
            for (int j = 0; j < 3; j++) rs.obj_rot[i][k][j] = m[k][j] / (float)S3L_F;
            rs.obj_pos[i][k] = o->pos[k] / (float)S3L_F;
        }
        // The fire in object space, in the mesh's own units
        const float rel[3] = {l->fire_pos[0] - rs.obj_pos[i][0], l->fire_pos[1] - rs.obj_pos[i][1],
                              l->fire_pos[2] - rs.obj_pos[i][2]};
        to_object_space(o->rot, rel, rs.obj_fire[i]);
        for (int k = 0; k < 3; k++) rs.obj_fire[i][k] /= rs.obj_scale[i];
    }
}
#endif
