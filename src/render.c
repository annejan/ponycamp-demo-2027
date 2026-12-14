// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// small3dlib draws; this file shades the pixels it hands over: a texel times
// the light of its triangle, worked out once per triangle.

#include "render.h"

#include <math.h>
#include <string.h>

#define S3L_RESOLUTION_X           DEMO_W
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
// 8-bit depth in steps of 64/512: 1/8 m, 32 m deep
#define S3L_REDUCED_Z_BUFFER_GRANULARITY 6

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define DEMO_HOT IRAM_ATTR
#else
#define DEMO_HOT
#endif

#include "small3dlib.h"

static S3L_Model3D         models[RENDER_MAX_OBJECTS];
static const render_obj_t* objects;
static S3L_Scene           scene3d;
static S3L_Mat4            cam_matrix;

// Light in each object's own space, per frame
static float obj_sun[RENDER_MAX_OBJECTS][3];
static float obj_fire[RENDER_MAX_OBJECTS][3];
static float obj_scale[RENDER_MAX_OBJECTS];
static float obj_rot[RENDER_MAX_OBJECTS][3][3];  // object to world, rows
static float obj_pos[RENDER_MAX_OBJECTS][3];     // metres
static float cam_pos[3];
static const render_light_t* light;

static uint16_t* fb;
static uint32_t  pixels, triangles;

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
    const unsigned           mi = p->modelIndex;
    const render_obj_t*      o  = &objects[mi];
    const demo_mesh_t*       m  = o->mesh;
    tex                         = m->texels;
    S3L_getIndexedTriangleValues(p->triangleIndex, m->triangles, m->uvs, 2, &uv0, &uv1, &uv2);
    triangles++;
    if (o->emissive) {
        lr = lg = lb = 256;
        ar = ag = ab = 0;
        plain        = 1;
        return;
    }
    const float* n  = m->tri_normal + p->triangleIndex * 3;
    const float* c  = m->tri_centre + p->triangleIndex * 3;
    const float* s  = obj_sun[mi];
    float        d  = n[0] * s[0] + n[1] * s[1] + n[2] * s[2];
    if (o->two_sided && d < 0.0f) d = -d;
    if (d < 0.0f) d = 0.0f;
    float r = light->ambient[0] + light->sun[0] * d;
    float g = light->ambient[1] + light->sun[1] * d;
    float b = light->ambient[2] + light->sun[2] * d;
    if (light->fire_radius > 0.0f) {
        const float* f  = obj_fire[mi];
        const float  dx = f[0] - c[0], dy = f[1] - c[1], dz = f[2] - c[2];
        const float  dist2 = (dx * dx + dy * dy + dz * dz) * obj_scale[mi] * obj_scale[mi];
        const float  rad2  = light->fire_radius * light->fire_radius;
        if (dist2 < rad2) {
            const float dist = sqrtf(dist2) + 1e-3f;
            float       att  = 1.0f - dist / light->fire_radius;
            att *= att;
            float nf = (n[0] * dx + n[1] * dy + n[2] * dz) * obj_scale[mi] / dist;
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
        const float(*R)[3] = obj_rot[mi];
        const float sc     = obj_scale[mi];
        float       w[3];
        for (int k = 0; k < 3; k++) {
            w[k] = obj_pos[mi][k] + (R[k][0] * c[0] + R[k][1] * c[1] + R[k][2] * c[2]) * sc - cam_pos[k];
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
    if (p->triangleID != tri_id) {
        tri_id = p->triangleID;
        triangle_setup(p);
    }
    // UVs are S3L units, 512 a texture width; the texture is 128x128 and
    // repeats.
    const S3L_Unit u  = S3L_interpolateBarycentric(uv0.x, uv1.x, uv2.x, p->barycentric);
    const S3L_Unit v  = S3L_interpolateBarycentric(uv0.y, uv1.y, uv2.y, p->barycentric);
    const uint32_t t  = tex[((((uint32_t)v >> 2) & 127) << 7) | (((uint32_t)u >> 2) & 127)];
    uint16_t*      px = fb + p->y * DEMO_W + p->x;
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

void render_camera(const render_cam_t* cam) {
    S3L_cameraInit(&scene3d.camera);
    scene3d.camera.transform.translation.x = cam->pos[0];
    scene3d.camera.transform.translation.y = cam->pos[1];
    scene3d.camera.transform.translation.z = cam->pos[2];
    scene3d.camera.transform.rotation.x    = cam->rot[0];
    scene3d.camera.transform.rotation.y    = cam->rot[1];
    scene3d.camera.transform.rotation.z    = cam->rot[2];
    if (cam->focal > 0) scene3d.camera.focalLength = cam->focal;
    S3L_makeCameraMatrix(scene3d.camera.transform, cam_matrix);
    for (int k = 0; k < 3; k++) cam_pos[k] = cam->pos[k] / (float)S3L_F;
}

void render_frame(uint16_t* out, const render_obj_t* objs, int count, const render_light_t* l) {
    if (count > RENDER_MAX_OBJECTS) count = RENDER_MAX_OBJECTS;
    fb        = out;
    objects   = objs;
    light     = l;
    pixels    = 0;
    triangles = 0;
    tri_id    = UINT32_MAX;
    for (int i = 0; i < count; i++) {
        const render_obj_t* o = &objs[i];
        const demo_mesh_t*  m = o->mesh;
        S3L_model3DInit(m->vertices, m->vertex_count, m->triangles, m->triangle_count, &models[i]);
        S3L_Transform3D* t = &models[i].transform;
        t->translation.x   = o->pos[0];
        t->translation.y   = o->pos[1];
        t->translation.z   = o->pos[2];
        t->rotation.x      = o->rot[0];
        t->rotation.y      = o->rot[1];
        t->rotation.z      = o->rot[2];
        t->scale.x = t->scale.y = t->scale.z = o->scale;
        models[i].config.backfaceCulling     = o->two_sided ? 0 : 2;
        obj_scale[i]                         = o->scale / (float)S3L_F;
        to_object_space(o->rot, l->sun_dir, obj_sun[i]);
        {
            S3L_Mat4 m;
            S3L_makeRotationMatrixZXY(o->rot[0], o->rot[1], o->rot[2], m);
            // world_k = sum_i local_i m[k][i] (S3L_vec3Xmat4)
            for (int k = 0; k < 3; k++) {
                for (int j = 0; j < 3; j++) obj_rot[i][k][j] = m[k][j] / (float)S3L_F;
                obj_pos[i][k] = o->pos[k] / (float)S3L_F;
            }
        }
        // The fire in object space, in the mesh's own units (metres before scaling)
        const float rel[3] = {l->fire_pos[0] - o->pos[0] / (float)S3L_F, l->fire_pos[1] - o->pos[1] / (float)S3L_F,
                              l->fire_pos[2] - o->pos[2] / (float)S3L_F};
        to_object_space(o->rot, rel, obj_fire[i]);
        for (int k = 0; k < 3; k++) obj_fire[i][k] /= obj_scale[i];
    }
    const S3L_Camera camera = scene3d.camera;
    S3L_sceneInit(models, (S3L_Index)count, &scene3d);
    scene3d.camera = camera;
    S3L_newFrame();
    S3L_drawScene(scene3d);
}

int render_project(const float p[3], int* x, int* y, int32_t* depth) {
    S3L_Vec4 v = {(S3L_Unit)(p[0] * S3L_F), (S3L_Unit)(p[1] * S3L_F), (S3L_Unit)(p[2] * S3L_F), S3L_F};
    S3L_vec3Xmat4(&v, cam_matrix);
    if (v.z <= S3L_NEAR) return 0;
    const S3L_Unit f = scene3d.camera.focalLength;
    *x               = S3L_HALF_RESOLUTION_X + (int)((int64_t)v.x * f / v.z * S3L_HALF_RESOLUTION_X / S3L_F);
    *y               = S3L_HALF_RESOLUTION_Y - (int)((int64_t)v.y * f / v.z * S3L_HALF_RESOLUTION_X / S3L_F);
    *depth           = v.z;
    return 1;
}

static inline uint16_t add565(uint16_t a, uint32_t r, uint32_t g, uint32_t b) {
    r += a >> 11;
    g += (a >> 5) & 63;
    b += a & 31;
    if (r > 31) r = 31;
    if (g > 63) g = 63;
    if (b > 31) b = 31;
    return (uint16_t)(r << 11 | g << 5 | b);
}

void render_particles(uint16_t* out, const render_particle_t* parts, int count) {
    const S3L_Unit f = scene3d.camera.focalLength;
    for (int i = 0; i < count; i++) {
        const render_particle_t* q = &parts[i];
        int                      sx, sy;
        int32_t                  depth;
        if (q->strength == 0 || !render_project(q->pos, &sx, &sy, &depth)) continue;
        int rad = (int)(q->size * S3L_F * f / depth * S3L_HALF_RESOLUTION_X / S3L_F);
        if (rad < 1) rad = 1;
        if (rad > 24) rad = 24;
        if (sx + rad < 0 || sx - rad >= DEMO_W || sy + rad < 0 || sy - rad >= DEMO_H) continue;
#if S3L_Z_BUFFER
        const S3L_Unit z = S3L_zBufferFormat(depth);
#endif
        const uint32_t cr = q->colour >> 11, cg = (q->colour >> 5) & 63, cb = q->colour & 31;
        const int      r2 = rad * rad;
        for (int dy = -rad; dy <= rad; dy++) {
            const int py = sy + dy;
            if (py < 0 || py >= DEMO_H) continue;
            for (int dx = -rad; dx <= rad; dx++) {
                const int px = sx + dx;
                const int d2 = dx * dx + dy * dy;
                if (px < 0 || px >= DEMO_W || d2 > r2) continue;
#if S3L_Z_BUFFER
                if (z > S3L_zBuffer[py * DEMO_W + px]) continue;
#endif
                // Brightest in the middle
                const uint32_t k = (uint32_t)q->strength * (uint32_t)(r2 - d2) / (uint32_t)r2;  // 0..255
                uint16_t*      o = out + py * DEMO_W + px;
                *o               = add565(*o, cr * k >> 8, cg * k >> 8, cb * k >> 8);
            }
        }
    }
}

uint32_t render_pixels_drawn(void) {
    return pixels;
}

uint32_t render_triangles_drawn(void) {
    return triangles;
}
