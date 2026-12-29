/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic unit tests for cross-character DOAXBV swimsuit refitting
   (no game data). Verifies UV-landmark RBF warping, normal Jacobian transform,
   skin clearance preservation, multi-bone offset rebinding, chain/skirt/collider
   warping, exact-fit identity shortcut, warp cache reuse, and live posing. */
#include "suit_refit.h"
#include "costume_pose.h"
#include "d3d_draw_model.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

typedef struct Vtx2 {
    float x, y, z;
    float w0;
    float nx, ny, nz;
    float u, v;
} Vtx2;

static void set_trans(float m[16], float x, float y, float z)
{
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
    m[12] = x; m[13] = y; m[14] = z;
}

static RecompCostumeTexture make_tex(uint32_t seed)
{
    RecompCostumeTexture t;
    memset(&t, 0, sizeof t);
    t.desc.format_byte = 0x06u;
    t.desc.width = 4u;
    t.desc.height = 4u;
    t.desc.mip_levels = 1u;
    t.desc.bits_per_pixel = 32u;
    t.byte_count = 64u;
    t.bytes = calloc(64u, 1u);
    if (t.bytes) t.bytes[0] = (uint8_t)seed;
    return t;
}

/* Builds a synthetic parametric cylinder torso (front z > 0, back z < 0)
   with exact shared UVs across different radius/height scales. */
static RecompCostumePart make_torso_part(float rx, float rz, float y0, float y1,
    float bone0_y, float bone23_y, bool front, int32_t tex, uint32_t flags, float clearance)
{
    enum { NU = 9, NV = 7 };
    RecompCostumePart p;
    memset(&p, 0, sizeof p);
    p.stride = sizeof(Vtx2);
    p.fvf = 0x116u; /* XYZB1 | NORMAL | TEX1 */
    p.primitive = RECOMP_D3D_PT_TRIANGLELIST;
    p.vertex_count = NU * NV;
    p.index_count = (NU - 1) * (NV - 1) * 6;
    p.texture = tex;
    p.flags = flags;
    p.world_count = 2u;
    p.bones[0] = 0u;
    p.bones[1] = 23u;
    set_trans(p.offsets[0], 0.0f, 0.0f, 0.0f);
    set_trans(p.offsets[1], 0.0f, bone0_y - bone23_y, 0.0f);
    p.has_material = true;
    p.material[0] = p.material[1] = p.material[2] = p.material[3] = 1.0f;
    p.material[4] = p.material[5] = p.material[6] = p.material[7] = 1.0f;

    Vtx2 *verts = calloc(p.vertex_count, sizeof *verts);
    uint16_t *idx = calloc(p.index_count, sizeof *idx);
    p.vertices = (uint8_t *)verts;
    p.indices = idx;
    p.skinned = calloc((size_t)p.vertex_count * 8u, sizeof(float));

    const float pi = 3.14159265f;
    for (int iv = 0; iv < NV; ++iv) {
        const float tv = (float)iv / (float)(NV - 1);
        const float y_world = y0 + tv * (y1 - y0);
        for (int iu = 0; iu < NU; ++iu) {
            const float tu = (float)iu / (float)(NU - 1);
            const float ang = front ? (-0.45f * pi + tu * 0.90f * pi)
                                    : (0.55f * pi + tu * 0.90f * pi);
            const float sn = sinf(ang), cs = cosf(ang);
            float nx = sn / rx, nz = cs / rz;
            const float nl = sqrtf(nx * nx + nz * nz);
            nx /= nl; nz /= nl;
            const float wx = rx * sn + clearance * nx;
            const float wz = rz * cs + clearance * nz;
            Vtx2 *v = &verts[iv * NU + iu];
            v->x = wx;
            v->y = y_world - bone0_y;
            v->z = wz;
            v->w0 = tv;
            v->nx = nx;
            v->ny = 0.0f;
            v->nz = nz;
            v->u = 0.1f + 0.8f * tu;
            v->v = 0.1f + 0.8f * tv;
        }
    }
    uint32_t at = 0u;
    for (int iv = 0; iv < NV - 1; ++iv) {
        for (int iu = 0; iu < NU - 1; ++iu) {
            const uint16_t a = (uint16_t)(iv * NU + iu);
            const uint16_t b = (uint16_t)(a + 1u);
            const uint16_t c = (uint16_t)(a + NU);
            const uint16_t d = (uint16_t)(c + 1u);
            idx[at++] = a; idx[at++] = b; idx[at++] = d;
            idx[at++] = a; idx[at++] = d; idx[at++] = c;
        }
    }
    if (flags & 4u) {
        p.soft = true;
        p.hang = true;
        p.soft_params[0] = 110.0f; p.soft_params[1] = 6.0f; p.soft_params[2] = 0.32f; p.soft_params[3] = 0.045f;
        p.anchor[0] = 0.0f; p.anchor[1] = (0.5f * (y0 + y1)) - bone0_y; p.anchor[2] = rz;
        p.mask = calloc(p.vertex_count, sizeof(float));
        for (uint32_t i = 0; i < p.vertex_count; ++i) p.mask[i] = 0.5f;
    }
    return p;
}

static RecompCostumeAsset *make_girl_asset(float rx, float rz, float y0, float y1,
    float bone0_y, float bone23_y, float neck_y, float head_up, bool with_suit)
{
    RecompCostumeAsset *a = calloc(1, sizeof *a);
    a->head_up = head_up;
    a->head_forward = 0.02f;
    a->hierarchy_count = 3u;
    a->hierarchy_bone[0] = 23u; a->hierarchy_parent[0] = 2u; a->hierarchy_offset[0][1] = bone23_y;
    a->hierarchy_bone[1] = 0u;  a->hierarchy_parent[1] = 23u; a->hierarchy_offset[1][1] = bone0_y - bone23_y;
    a->hierarchy_bone[2] = 19u; a->hierarchy_parent[2] = 0u;  a->hierarchy_offset[2][1] = neck_y - bone0_y;

    a->texture_count = with_suit ? 3u : 2u;
    a->textures = calloc(a->texture_count, sizeof *a->textures);
    a->textures[0] = make_tex(10u); /* front skin */
    a->textures[1] = make_tex(20u); /* back skin */
    if (with_suit) a->textures[2] = make_tex(30u); /* suit fabric */

    a->part_count = with_suit ? 4u : 2u;
    a->parts = calloc(a->part_count, sizeof *a->parts);
    a->parts[0] = make_torso_part(rx, rz, y0, y1, bone0_y, bone23_y, true,  0, 0x02u, 0.0f);
    a->parts[1] = make_torso_part(rx, rz, y0, y1, bone0_y, bone23_y, false, 1, 0x02u, 0.0f);
    a->parts[0].file_index = 0u;
    a->parts[1].file_index = 1u;

    if (with_suit) {
        /* Front chest soft-cloth bikini top + back strap, 2 mm outside skin. */
        a->parts[2] = make_torso_part(rx, rz, y0 + 0.04f, y1 - 0.02f, bone0_y, bone23_y, true,  2, 0x16u, 0.002f);
        a->parts[3] = make_torso_part(rx, rz, y0 + 0.06f, y1 - 0.06f, bone0_y, bone23_y, false, 2, 0x13u, 0.002f);
        a->parts[2].file_index = 2u;
        a->parts[3].file_index = 3u;

        /* One physics chain hanging off the front chest center + capsule collider. */
        a->chain_count = 1u;
        a->chains = calloc(1, sizeof *a->chains);
        a->chains[0].shape.bone = 0u;
        a->chains[0].shape.nodes = 2u;
        a->chains[0].shape.length = 0.02f;
        a->chains[0].shape.gravity = 0.005f;
        a->chains[0].shape.damping = 0.8f;
        a->chains[0].shape.root[0] = 0.0f;
        a->chains[0].shape.root[1] = (y0 + 0.08f) - bone0_y;
        a->chains[0].shape.root[2] = rz + 0.002f;
        a->chains[0].shape.collider_count = 1u;
        a->chains[0].shape.collider[0].bone = 0u;
        a->chains[0].shape.collider[0].axis = 1u;
        a->chains[0].shape.collider[0].a = 0.0f;
        a->chains[0].shape.collider[0].b = 0.0f;
        a->chains[0].shape.collider[0].radius = rx;
        a->chains[0].shape.collider[0].low = y0 - bone0_y;
        a->chains[0].shape.collider[0].high = y1 - bone0_y;
        a->chains[0].ref_count = 1u;
        a->chains[0].ref = calloc(1, sizeof *a->chains[0].ref);
        a->chains[0].ref[0].node = 0u;
        a->chains[0].ref[0].part = 2u;
        a->chains[0].ref[0].vertex = 0u;

        /* One closed skirt around waist + ellipsoid collider. */
        a->skirt_count = 1u;
        a->skirts = calloc(1, sizeof *a->skirts);
        RecompSuitSkirtShape *sk = &a->skirts[0].shape;
        sk->bone = 2u;
        sk->ring_mode = 0u;
        sk->cols = 4u;
        sk->rows = 2u;
        sk->spacing[0] = 2.0f * rx;
        sk->spacing[1] = 2.0f * rx;
        for (uint32_t c = 0; c < 4u; ++c) {
            const float ang = (float)c * 1.5707963f;
            sk->length[c] = 0.05f;
            sk->root[c][0] = rx * sinf(ang);
            sk->root[c][1] = y0 + 0.05f;
            sk->root[c][2] = rz * cosf(ang);
            sk->rest[c][1] = -1.0f;
        }
        sk->collider_count = 1u;
        sk->collider[0].bone = 2u;
        sk->collider[0].type = 5u; /* ellipsoid */
        sk->collider[0].p[0] = 0.0f; sk->collider[0].p[1] = y0 + 0.05f; sk->collider[0].p[2] = 0.0f;
        sk->collider[0].p[3] = rx;   sk->collider[0].p[4] = 0.10f;      sk->collider[0].p[5] = rz;
        /* Two vertices sharing physics point 0 with symmetric authored offsets. */
        const Vtx2 *sv3 = (const Vtx2 *)a->parts[3].vertices;
        a->skirts[0].ref_count = 2u;
        a->skirts[0].ref = calloc(2, sizeof *a->skirts[0].ref);
        a->skirts[0].ref[0].point = 0u;
        a->skirts[0].ref[0].part = 3u;
        a->skirts[0].ref[0].vertex = 0u;
        a->skirts[0].ref[1].point = 0u;
        a->skirts[0].ref[1].part = 3u;
        a->skirts[0].ref[1].vertex = 1u;
        for (unsigned q = 0; q < 3u; ++q) {
            const float p0 = (&sv3[0].x)[q], p1 = (&sv3[1].x)[q];
            const float mid = 0.5f * (p0 + p1);
            a->skirts[0].ref[0].offset[q] = p0 - mid;
            a->skirts[0].ref[1].offset[q] = p1 - mid;
        }
    }
    return a;
}

int main(void)
{
    recomp_suit_refit_clear_cache();

    /* Girl A (tall/wide owner) vs Girl B (smaller target). */
    const float rxA = 0.130f, rzA = 0.110f, y0A = 0.12f, y1A = 0.44f, b0A = 0.25f, b23A = 0.13f, nA = 0.51f;
    const float rxB = 0.105f, rzB = 0.090f, y0B = 0.10f, y1B = 0.38f, b0B = 0.21f, b23B = 0.11f, nB = 0.45f;
    RecompCostumeAsset *girlA = make_girl_asset(rxA, rzA, y0A, y1A, b0A, b23A, nA, 0.07f, true);
    RecompCostumeAsset *girlB = make_girl_asset(rxB, rzB, y0B, y1B, b0B, b23B, nB, 0.05f, false);
    RecompCostumeAsset *girlC = make_girl_asset(rxA, rzA, y0A, y1A, b0A, b23A, nA, 0.07f, false);

    /* 1. Cross-body refit: Girl A's exclusive suit onto Girl B's body. */
    RecompCostumeAsset *out = calloc(1, sizeof *out);
    CHECK(recomp_suit_refit_compose(girlB, girlA, 2u, out));
    CHECK(out->part_count == 4u && out->texture_count == 3u);
    CHECK(fabsf(out->head_up - 0.05f) < 1e-6f);
    CHECK(out->textures[0].desc.data == 0xd0000000u + 2u * 0x00800000u);

    /* Verify opaque parts sorted before alpha-blended parts, and chain/skirt refs remapped. */
    CHECK((out->parts[out->part_count - 1u].flags & 1u) == 1u);
    CHECK(out->chain_count == 1u && out->chains[0].ref[0].part < out->part_count);
    CHECK((out->parts[out->chains[0].ref[0].part].flags & 16u) != 0u);
    CHECK(out->skirt_count == 1u && out->skirts[0].ref[0].part < out->part_count);
    CHECK((out->parts[out->skirts[0].ref[0].part].flags & 16u) != 0u);

    /* Verify warped suit vertices hug Girl B's smaller elliptical torso outside her skin,
       with re-bound target bone offsets and unit normals. */
    uint32_t suit_parts_checked = 0u;
    for (uint32_t i = 0; i < out->part_count; ++i) {
        const RecompCostumePart *p = &out->parts[i];
        if ((p->flags & 16u) == 0u) continue;
        ++suit_parts_checked;
        /* Offsets must match Girl B's bone 0 - bone 23 translation (0.21 - 0.11 = 0.10). */
        CHECK(fabsf(p->offsets[0][13] - 0.0f) < 1e-5f);
        CHECK(fabsf(p->offsets[1][13] - (b0B - b23B)) < 1e-5f);
        const Vtx2 *vs = (const Vtx2 *)p->vertices;
        for (uint32_t v = 0; v < p->vertex_count; ++v) {
            const float wx = vs[v].x;
            const float wy = vs[v].y + b0B;
            const float wz = vs[v].z;
            /* Elliptical radius on Girl B: >= 1.0 (outside skin) and close to target surface. */
            const float ell = sqrtf((wx / rxB) * (wx / rxB) + (wz / rzB) * (wz / rzB));
            CHECK(ell >= 0.995f && ell <= 1.10f);
            CHECK(wy >= y0B - 0.01f && wy <= y1B + 0.01f);
            const float nl = sqrtf(vs[v].nx * vs[v].nx + vs[v].ny * vs[v].ny + vs[v].nz * vs[v].nz);
            CHECK(fabsf(nl - 1.0f) < 1e-3f);
        }
        if (p->soft && p->hang) {
            /* Warped chest hang anchor must move inward to Girl B's smaller rzB. */
            CHECK(fabsf(p->anchor[2] - rzB) < 0.008f);
        }
    }
    CHECK(suit_parts_checked == 2u);

    /* Chain root and capsule collider must shrink to Girl B's chest dimensions. */
    CHECK(fabsf(out->chains[0].shape.root[2] - (rzB + 0.002f)) < 0.008f);
    CHECK(out->chains[0].shape.collider[0].radius < rxA &&
          fabsf(out->chains[0].shape.collider[0].radius - rxB) < 0.012f);

    /* Skirt roots, link lengths, spacing, and ellipsoid collider must shrink to Girl B. */
    CHECK(fabsf(out->skirts[0].shape.root[1][0] - rxB) < 0.008f);
    CHECK(out->skirts[0].shape.length[0] < 0.05f && out->skirts[0].shape.length[0] > 0.035f);
    CHECK(out->skirts[0].shape.spacing[0] < 2.0f * rxA);
    CHECK(fabsf(out->skirts[0].shape.collider[0].p[3] - rxB) < 0.012f);

    /* Pose the refitted asset through the real pose engine to ensure finite outputs
       and verify posed skirt vertices preserve their refitted separation. */
    float bones[RECOMP_COSTUME_DOAX_BONES][16];
    for (unsigned b = 0; b < RECOMP_COSTUME_DOAX_BONES; ++b) set_trans(bones[b], 0.0f, 0.0f, 0.0f);
    set_trans(bones[23], 0.0f, b23B, 0.0f);
    set_trans(bones[0],  0.0f, b0B,  0.0f);
    set_trans(bones[19], 0.0f, nB,   0.0f);
    RecompCostumeFighterPose pose;
    memset(&pose, 0, sizeof pose);
    const float relaxed[2] = {0.0f, 0.0f};
    recomp_costume_pose_fighter(&pose, out, bones, 1u, false, false, relaxed, relaxed, NULL);
    for (uint32_t i = 0; i < out->part_count; ++i) {
        const RecompCostumePart *p = &out->parts[i];
        for (uint32_t v = 0; v < p->vertex_count * 8u; ++v)
            CHECK(isfinite(p->skinned[v]));
    }
    {
        const RecompCostumeAssetSkirt *sk_out = &out->skirts[0];
        const RecompCostumePart *sp_out = &out->parts[sk_out->ref[0].part];
        const float *q0 = sp_out->skinned + (size_t)sk_out->ref[0].vertex * 8u;
        const float *q1 = sp_out->skinned + (size_t)sk_out->ref[1].vertex * 8u;
        const float posed_sep = sqrtf((q1[0] - q0[0]) * (q1[0] - q0[0]) +
            (q1[1] - q0[1]) * (q1[1] - q0[1]) + (q1[2] - q0[2]) * (q1[2] - q0[2]));
        const Vtx2 *src_v = (const Vtx2 *)girlA->parts[3].vertices;
        const float src_sep = sqrtf((src_v[1].x - src_v[0].x) * (src_v[1].x - src_v[0].x) +
            (src_v[1].y - src_v[0].y) * (src_v[1].y - src_v[0].y) +
            (src_v[1].z - src_v[0].z) * (src_v[1].z - src_v[0].z));
        const Vtx2 *dst_v = (const Vtx2 *)sp_out->vertices;
        const float refit_sep = sqrtf((dst_v[1].x - dst_v[0].x) * (dst_v[1].x - dst_v[0].x) +
            (dst_v[1].y - dst_v[0].y) * (dst_v[1].y - dst_v[0].y) +
            (dst_v[1].z - dst_v[0].z) * (dst_v[1].z - dst_v[0].z));
        CHECK(refit_sep < src_sep - 0.004f);
        CHECK(fabsf(posed_sep - refit_sep) < 1e-4f);
    }
    recomp_costume_pose_free(&pose);

    /* 2. Cache hit produces identical result; changing non-first body vertices must
       invalidate the cache key rather than reusing Girl B's warp. */
    RecompCostumeAsset *out2 = calloc(1, sizeof *out2);
    CHECK(recomp_suit_refit_compose(girlB, girlA, 2u, out2));
    CHECK(out2->part_count == out->part_count);
    for (uint32_t i = 0; i < out->part_count; ++i)
        CHECK(memcmp(out->parts[i].vertices, out2->parts[i].vertices,
            (size_t)out->parts[i].vertex_count * out->parts[i].stride) == 0);

    RecompCostumeAsset *girlB_mod = make_girl_asset(rxB, rzB, y0B, y1B, b0B, b23B, nB, 0.05f, false);
    Vtx2 *mod_front = (Vtx2 *)girlB_mod->parts[0].vertices;
    for (uint32_t v = 1u; v < girlB_mod->parts[0].vertex_count; ++v) mod_front[v].z += 0.020f;
    RecompCostumeAsset *mod_warm = calloc(1, sizeof *mod_warm);
    CHECK(recomp_suit_refit_compose(girlB_mod, girlA, 2u, mod_warm));
    recomp_suit_refit_clear_cache();
    RecompCostumeAsset *mod_cold = calloc(1, sizeof *mod_cold);
    CHECK(recomp_suit_refit_compose(girlB_mod, girlA, 2u, mod_cold));
    bool mod_differs_from_orig = false;
    for (uint32_t i = 0; i < mod_warm->part_count; ++i) {
        const size_t bytes = (size_t)mod_warm->parts[i].vertex_count * mod_warm->parts[i].stride;
        CHECK(memcmp(mod_warm->parts[i].vertices, mod_cold->parts[i].vertices, bytes) == 0);
        if ((mod_warm->parts[i].flags & 16u) != 0u &&
            memcmp(mod_warm->parts[i].vertices, out->parts[i].vertices, bytes) != 0)
            mod_differs_from_orig = true;
    }
    CHECK(mod_differs_from_orig);

    /* 3. Exact-fit pair (Girl C shares Girl A's exact body): zero warp drift. */
    RecompCostumeAsset *exact = calloc(1, sizeof *exact);
    CHECK(recomp_suit_refit_compose(girlC, girlA, 0u, exact));
    CHECK(exact->part_count == 4u);
    for (uint32_t i = 0; i < exact->part_count; ++i) {
        const RecompCostumePart *p = &exact->parts[i];
        if ((p->flags & 16u) == 0u || (p->flags & 1u) != 0u) continue;
        CHECK(memcmp(p->vertices, girlA->parts[2].vertices, (size_t)p->vertex_count * p->stride) == 0);
    }

    /* 4. Partially matched shared region must NOT trigger the identity shortcut:
       leave half of back skin matching identically while shifting the other half
       outward with perturbed UVs so zone_matches > 0 yet zone_matches != na. */
    recomp_suit_refit_clear_cache();
    RecompCostumeAsset *girlD = make_girl_asset(rxA, rzA, y0A, y1A, b0A, b23A, nA, 0.07f, false);
    Vtx2 *d_back = (Vtx2 *)girlD->parts[1].vertices;
    for (uint32_t v = girlD->parts[1].vertex_count / 2u; v < girlD->parts[1].vertex_count; ++v) {
        d_back[v].z -= 0.015f;
        d_back[v].u += 0.5f;
    }
    RecompCostumeAsset *partial = calloc(1, sizeof *partial);
    CHECK(recomp_suit_refit_compose(girlD, girlA, 0u, partial));
    bool back_suit_pushed = false;
    for (uint32_t i = 0; i < partial->part_count; ++i) {
        const RecompCostumePart *p = &partial->parts[i];
        if ((p->flags & 16u) == 0u || (p->flags & 1u) == 0u) continue;
        const Vtx2 *sv = (const Vtx2 *)p->vertices;
        const Vtx2 *av = (const Vtx2 *)girlA->parts[3].vertices;
        for (uint32_t v = 0; v < p->vertex_count; ++v)
            if (sv[v].z < av[v].z - 0.005f) back_suit_pushed = true;
    }
    CHECK(back_suit_pushed);

    recomp_costume_asset_free(out);
    recomp_costume_asset_free(out2);
    recomp_costume_asset_free(mod_warm);
    recomp_costume_asset_free(mod_cold);
    recomp_costume_asset_free(exact);
    recomp_costume_asset_free(partial);
    recomp_costume_asset_free(girlA);
    recomp_costume_asset_free(girlB);
    recomp_costume_asset_free(girlB_mod);
    recomp_costume_asset_free(girlC);
    recomp_costume_asset_free(girlD);

    if (failures) return 1;
    printf("suit refit: ok\n");
    return 0;
}
