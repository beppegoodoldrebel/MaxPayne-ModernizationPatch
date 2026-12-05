// The T&L path between the meshes (tnl.h, particles.h) and the output primitive (buffers.h):
//  - ffp_hand_over: the common part of P_D3DTriangleMesh::process (0x1001c9f0) / P_D3DSkinMesh::process
//    (0x1001b290), with the "what does D3D do for this material" decision (0x10014ca0) and the sort keys (0x10014a20);
//  - P_D3D11OutputPrimitive::renderFFP: the D3D pipeline set-up of the original's render (0x10015ef0: world / bone
//    matrices, view, projection with the material's detail offset, lights, ambient, fog) and of setupPass
//    (0x100175c0: material colours and colour sources, texture transforms), then the draw (0x100170e0 / 0x10016ca0).
#pragma once
#include <array>
#include <algorithm>
#include "tnl.h"
#include "buffers.h"

namespace tnl {

// 0x10014ca0 for a hardware T&L device: nothing needs software processing; lighting from the material, fog when
// the material's fog source is D3D's (2 linear, 3 exp, 4 exp2), texture pipeline when a UV set is generated or
// transformed, clipping when the object has user clip planes (P_BaseObject +0xe2)
struct Processing { bool lighting, fog, texture, clip; };
inline Processing decide(P_Material* mat, void* vo) {
    Processing p = {};
    uint8_t* m = reinterpret_cast<uint8_t*>(mat);
    if (*reinterpret_cast<int*>(m + 0xbc) == 0) {  // no vertex shader
        p.lighting = mat->isLightingEnabled();
        int fs = (int)mat->getFogSource();
        p.fog = fs == 2 || fs == 3 || fs == 4;
        uint32_t sets = *reinterpret_cast<const uint32_t*>(&mat->getPipelineVertexFormat()) & 0xf;
        P_MaterialInfo* mi = *reinterpret_cast<P_MaterialInfo**>(m + 4);
        for (uint32_t i = 0; i < sets; ++i) {
            int s = (int)mi->getTextureCoordinateSource(i);
            if (s == 3 || s == 4 || s == 5 || mi->usesTextureTransformation(i) || mi->usesTextureProjection(i))
                p.texture = true;
        }
    }
    p.clip = *reinterpret_cast<uint16_t*>(static_cast<uint8_t*>(vo) + 0xe2) != 0;
    return p;
}

inline P_D3D11VirtualObject* dd_object(void* vo) {
    return *reinterpret_cast<P_D3D11VirtualObject**>(static_cast<uint8_t*>(vo) + 0x114);
}
inline P_PrimitiveInstance* instance(void* vo, int index) {
    typedef P_PrimitiveInstance*(__thiscall * gi_t)(void*, int);
    static gi_t gi = (gi_t)e2proc("?getPrimitiveInstance@P_VirtualObject@@QBEAAVP_PrimitiveInstance@@H@Z");
    return gi ? gi(vo, index) : nullptr;
}

// depth-sort keys of a mesh's triangles (0x10014a20): the sum of the three vertices' distances along the view
// direction from the camera, both in object space (P_D3DVirtualObject +8 / +0x14)
inline void add_sort_entries(P_SortBuffer* sort, void* vo, int index, const FFPVertex* v, const uint16_t* idx,
                             unsigned triangles, P_D3D11VirtualObject* dd) {
    static addEntry_t add = (addEntry_t)e2proc("?addEntry@P_SortBuffer@@QAEXIIII@Z");
    if (!add || !sort || !dd) return;
    const float* d = dd->m_viewDir;
    const float* e = dd->m_eye;
    for (unsigned t = 0; t < triangles; ++t) {
        float k = 0;
        for (int c = 0; c < 3; ++c) {
            const float* p = v[idx[t * 3 + c]].pos;
            k += (p[0] - e[0]) * d[0] + (p[1] - e[1]) * d[1] + (p[2] - e[2]) * d[2];
        }
        add(sort, (unsigned)(int)lrintf(k), (unsigned)(uintptr_t)vo, (unsigned)index, t);
    }
}

}  // namespace tnl

inline P_D3D11OutputPrimitive* output_of(void* vo, int index) {
    P_PrimitiveInstance* pi = tnl::instance(vo, index);
    return pi ? *reinterpret_cast<P_D3D11OutputPrimitive**>(reinterpret_cast<uint8_t*>(pi) + 8) : nullptr;
}

inline void ffp_hand_over(P_VirtualObject const* cvo, int index, P_SortBuffer* sort, P_TriangleMeshBase* mesh, bool skin) {
    using namespace tnl;
    void* vo = const_cast<P_VirtualObject*>(cvo);
    P_D3D11VertexBuffer* vb = static_cast<P_D3D11VertexBuffer*>(reinterpret_cast<P_VertexBuffer*>(mesh->f_18));
    P_D3D11TriangleBuffer* tb = static_cast<P_D3D11TriangleBuffer*>(reinterpret_cast<P_TriangleBuffer*>(mesh->f_1c));
    unsigned nv = vb ? vb->getUsedCount() : 0, nt = tb ? tb->getUsedCount() : 0;
    if (!nv || !nt || vb->m_data.empty() || tb->m_idx.empty()) return;
    P_PrimitiveInstance* pi = instance(vo, index);
    P_D3D11OutputPrimitive* op = output_of(vo, index);
    if (!pi || !op) return;
    P_Material* mat = *reinterpret_cast<P_Material**>(reinterpret_cast<uint8_t*>(pi) + 0xc);
    Processing p = decide(mat, vo);
    unsigned skinning = skin ? ((vb->m_format >> 8) & 7) : 0;
    op->setD3DProcessing(true, false, p.lighting, p.fog, p.texture, p.clip, false, skinning);
    *reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(op) + 0xc) = (int)mat->getBackfaceCullingMode();
    *reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(op) + 0x10) = 3;
    if (nt * 3 > tb->m_idx.size()) nt = (unsigned)(tb->m_idx.size() / 3);
    if (reinterpret_cast<uint8_t*>(pi)[0x40])  // depth-sorted instance
        add_sort_entries(sort, vo, index, vb->m_data.data(), tb->m_idx.data(), nt, dd_object(vo));
    FFPSource s;
    s.vb = vb;
    s.vertices = nv;
    s.indices = tb->m_idx.data();
    s.triangles = nt;
    s.format = vb->m_format;
    op->setFFP(s);
}

inline void P_D3D11OutputPrimitive::renderFFP(P_Material* mat, const int* ob, const int* oe, bool sorted) {
    using namespace tnl;
    if (!mat || !m_ffp.vertices || !m_ffp.triangles) return;
    void* vo = reinterpret_cast<void*>(getObject());
    P_D3D11VirtualObject* dd = dd_object(vo);
    uint8_t* scene = scene_of(vo);
    uint8_t* cam = static_cast<uint8_t*>(camera_of_scene(scene));
    if (Renderer::is_overlay_camera(cam)) g_render.before_overlays();  // effects: the 3D scene is complete
    if (!g_render.scene_allowed(scene, cam)) return;  // photo mode: HUD / text / menus hidden
    Renderer::State st = state_for(mat);
    st.cull = cull_mode();

    static FFPConst fc;
    memset(&fc, 0, sizeof fc);
    // projection (P_Camera +0x114, M_Matrix4Template) with the material's detail offset taken off _43
    memcpy(fc.proj, cam + 0x114, 64);
    g_render.note_proj(scene, fc.proj);  // photo mode's free camera: its own projection
    g_render.note_camera(cam, fc.proj);
    fc.proj[14] -= mat->getDetailOffset();

    // world x view, or bone x world x view per blend matrix (WORLDMATRIX(i), indexed vertex blending)
    static float wv[256][16];
    unsigned nwv = 1;
    float world[16];
    const float* o2wm = o2w(vo);  // the object's pose now (photo mode shutter: a past one, below)
    const float* view = view_matrix();
    g_render.note_view(scene, view);  // gameplay motion blur
    // photo mode shutter following Max (a panning shot): this picture's camera turned about its own place so that Max,
    // where he was at its instant, stands where he stands now (render.h panR; the camera itself stays put)
    static float panned[16];
    if (scene == g_render.mainScene && g_render.panOn) {
        const float* R = g_render.panR;
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 3; ++j)
                panned[i * 4 + j] = view[i * 4] * R[j] + view[i * 4 + 1] * R[3 + j] + view[i * 4 + 2] * R[6 + j];
            panned[i * 4 + 3] = view[i * 4 + 3];
        }
        view = panned;
    }
    unsigned skinning = getD3DSkinningMatrices();
    const float* const* bb = nullptr;
    if (skinning) {
        const uint8_t* bones = static_cast<uint8_t*>(vo) + 0x128;  // P_VirtualObject::getBoneMatrices (std::vector)
        bb = *reinterpret_cast<const float* const* const*>(bones + 4);
        const float* const* be = *reinterpret_cast<const float* const* const*>(bones + 8);
        nwv = (bb && be > bb) ? (unsigned)(be - bb) : 0;
        if (nwv > 256) nwv = 256;
        if (!nwv) skinning = 0;
    }
    bool mainScene = scene == g_render.mainScene;
    // photo mode shutter (render.h Track): while playing every object's pose is kept; in photo mode it is drawn at
    // the instant this frame stands for, or not drawn if it did not exist then
    if (mainScene && g_render.recordPoses) g_render.record_pose(vo, o2wm, bb, skinning ? nwv : 0);
    if (mainScene && skinning) g_render.note_character(vo, o2wm, bb, nwv);  // which object is Max (the panning shot)
    static float pastW[12];
    static std::vector<float> pastBones;
    static const float* pastPtr[256];
    if (mainScene && g_render.shutterAt >= 0) {
        int r = g_render.pose_at(vo, o2wm, pastW, pastBones);
        if (r < 0) return;
        if (r > 0) {
            o2wm = pastW;
            if (skinning && pastBones.size() == nwv * 12) {
                for (unsigned i = 0; i < nwv; ++i) pastPtr[i] = &pastBones[i * 12];
                bb = pastPtr;
            }
        }
    }
    m43(o2wm, world);
    if (skinning) {
        for (unsigned i = 0; i < nwv; ++i) {
            float b[12], bw[16];
            mul43(bb[i], o2wm, b);
            m43(b, bw);
            mul(bw, view, wv[i]);
        }
    } else {
        nwv = 1;
        mul(world, view, wv[0]);
    }
    fc.blendCount = skinning;
    if (g_render.drawLog) {  // debug ([Debug] DrawLog): what the game sends, by kind
        auto& s = g_render.dstats;
        if (scene != g_render.mainScene) ++s.ffpOther;
        else ++s.ffpMain, s.ffpSkinned += skinning != 0, s.ffpSorted += sorted, s.ffpVerts += m_ffp.vertices;
    }

    // lighting (0x10015ef0 + setupPass): ambient from the scene, the object's strongest lights, the material
    if (usesD3DLighting()) {
        fc.flags |= 1;
        if (g_render.perPixelLighting) fc.flags |= 0x10000;  // OPTIONAL: the lights again per pixel (render.h ps)
        const float* amb = reinterpret_cast<const float*>(scene + 0x54);
        for (int c = 0; c < 3; ++c) fc.globalAmbient[c] = (amb[c] <= 0 ? 0 : amb[c] >= 255 ? 255 : amb[c]) / 255.f;
        fc.globalAmbient[3] = 1;
        unsigned n = dd ? (unsigned)(dd->m_end - dd->m_begin) : 0;
        typedef unsigned(__fastcall * mlpo_t)();
        static mlpo_t mlpo = (mlpo_t)e2proc("?getMaximumLightsPerObject@P_VirtualLight@@SIIXZ");
        unsigned maxl = mlpo ? mlpo() : 8;
        if (n > maxl) n = maxl;
        if (n > 8) n = 8;
        auto& lights = scene_lights();
        unsigned used = 0;
        for (unsigned i = 0; i < n; ++i) {
            int idx = dd->m_begin[i].index;
            if (idx < 0 || (size_t)idx >= lights.size() || !lights[idx].type) continue;
            const SceneLight& s = lights[idx];
            FFPLight& L = fc.light[used++];
            memcpy(L.diffuse, s.diffuse, 16);
            memcpy(L.specular, s.specular, 16);
            L.type = s.type;
            for (int j = 0; j < 3; ++j) {
                L.pos[j] = s.pos[0] * view[j] + s.pos[1] * view[4 + j] + s.pos[2] * view[8 + j] + view[12 + j];
                L.dir[j] = s.dir[0] * view[j] + s.dir[1] * view[4 + j] + s.dir[2] * view[8 + j];
            }
            float dl = sqrtf(L.dir[0] * L.dir[0] + L.dir[1] * L.dir[1] + L.dir[2] * L.dir[2]);
            if (dl > 0) for (int j = 0; j < 3; ++j) L.dir[j] /= dl;
            L.range = s.range;
            memcpy(L.att, s.att, 12);
            L.falloff = s.falloff;
            L.cosTheta = cosf(s.theta * 0.5f);
            L.cosPhi = cosf(s.phi * 0.5f);
        }
        fc.lightCount = used;
        // material (D3DMATERIAL8 from the 0..255 colours) and colour sources (COLORVERTEX + the four sources)
        auto put = [](float* d, const G_FColor& c) {
            const float* f = reinterpret_cast<const float*>(&c);
            for (int k = 0; k < 4; ++k) d[k] = f[k] * 0.003921569f;
        };
        put(fc.matAmbient, mat->getAmbientColor());
        put(fc.matDiffuse, mat->getDiffuseColor());
        put(fc.matSpecular, mat->getSpecularColor());
        put(fc.matEmissive, mat->getEmissiveColor());
        fc.power = mat->getSpecularExponent();
        unsigned cs = mat->getLightingColorSource();
        if (cs) {
            fc.flags |= 8;
            auto src = [](unsigned v) { return v == 0 ? 0u : v == 1 ? 1u : v == 2 ? 2u : 0u; };
            fc.src[2] = src(cs & 3);         // ambient  (0x93)
            fc.src[0] = src((cs >> 2) & 3);  // diffuse  (0x91)
            fc.src[1] = src((cs >> 4) & 3);  // specular (0x92)
            fc.src[3] = src((cs >> 6) & 3);  // emissive (0x94)
        }
    }
    if (m_ffp.format & 0x40) fc.flags |= 2;
    if (m_ffp.format & 0x80) fc.flags |= 4;

    // vertex fog (0x10015ef0 end): FOGVERTEXMODE from the material's fog source, parameters from the scene
    if (usesD3DFogging()) {
        const float* sf = reinterpret_cast<const float*>(scene + 0x64);
        fc.fog[0] = sf[0];
        fc.fog[1] = sf[1];
        fc.fog[2] = sf[2];
        int fs = (int)mat->getFogSource();
        fc.fog[3] = fs == 2 ? 3.f : fs == 3 ? 1.f : fs == 4 ? 2.f : 0.f;
    }

    // texture coordinates per slot (validate 0x10004750: TEXCOORDINDEX + TEXTURETRANSFORMFLAGS; setupPass: the
    // instance's texture matrix of the slot's texture when the texture pipeline is on)
    P_MaterialInfo* mi = *reinterpret_cast<P_MaterialInfo**>(reinterpret_cast<uint8_t*>(mat) + 4);
    typedef const float*(__thiscall * tm_t)(void*, int);
    static tm_t texMatrix = (tm_t)e2proc("?getTextureMatrix@P_PrimitiveInstance@@QBEABV?$M_Matrix4Template@M@@H@Z");
    unsigned slot = 0;
    for (unsigned i = 0; i < st.program.count && slot < 4; ++i) {
        uint32_t w = st.program.layer[i];
        if ((w & 0x18000) != 0x8000) continue;
        unsigned set = (w >> 3) & 7, tex = w & 7;
        int src = (int)mi->getTextureCoordinateSource(set);
        unsigned gen = src == 3 ? 2u : src == 4 ? 1u : src == 5 ? 3u : 0u;
        fc.tci[slot] = (set & 3) | (gen << 16);
        unsigned dims = gen ? 3u : 2u + ((m_ffp.format >> (11 + 2 * set)) & 3);
        uint32_t f = dims << 4;
        if (usesD3DTexturePipeline() && mi->usesTextureTransformation(set)) {
            f |= src == 1 ? 2u : (src > 1 && src < 6) ? 3u : 2u;
            if (mi->usesTextureProjection(set)) f |= 0x100;
            const float* m = texMatrix ? texMatrix(&getPrimitiveInstance(), (int)tex) : nullptr;
            if (m) memcpy(fc.texm[slot], m, 64);
            else f &= ~7u;
        }
        fc.ttf[slot] = f;
        ++slot;
    }
    // user clip planes (0x10015ef0): the object's flags (P_BaseObject +0xe2) bits 10..15 select the camera's planes
    // (entries of 0x1c bytes from camera +0x324: normal, point on the plane; camera +0x3c8 = 10 + count). D3D gets
    // (-n, dot(p, n)) in world space; here the plane goes to camera space (view is a rigid transform).
    if (usesD3DClipping()) {
        uint16_t bits = *reinterpret_cast<uint16_t*>(static_cast<uint8_t*>(vo) + 0xe2);
        int end = *reinterpret_cast<int*>(cam + 0x3c8);
        unsigned n = 0;
        if (bits & 0xfc00)
            for (int b = 10; b < end && b < 16 && n < 8; ++b) {
                if (!(bits & (1u << b))) continue;
                const float* e = reinterpret_cast<const float*>(cam + 0x324 + (b - 10) * 0x1c);
                float w[4] = {-e[0], -e[1], -e[2], e[3] * e[0] + e[4] * e[1] + e[5] * e[2]};
                float* c = fc.clip[n++];
                for (int j = 0; j < 3; ++j) c[j] = w[0] * view[j] + w[1] * view[4 + j] + w[2] * view[8 + j];
                c[3] = w[3] - (c[0] * view[12] + c[1] * view[13] + c[2] * view[14]);
            }
        fc.clipCount = n;
        static unsigned clogged = 0;
        if (n && clogged < 3) {
            ++clogged;
            logf("ffp clip: %u planes (object bits %04x), first %.3f %.3f %.3f %.3f", n, bits, fc.clip[0][0], fc.clip[0][1],
                 fc.clip[0][2], fc.clip[0][3]);
        }
    }

    // the draw: all triangles, or the sorted list
    const uint16_t* idx = m_ffp.indices;
    unsigned ni = m_ffp.triangles * 3;
    static std::vector<uint16_t> ordered;
    if (sorted) {
        ordered.clear();
        for (const int* p = ob; p != oe; ++p) {
            uint32_t t = (uint32_t)*p & 0x7fffffffu;
            if (t < m_ffp.triangles) ordered.insert(ordered.end(), idx + t * 3, idx + t * 3 + 3);
        }
        if (ordered.empty()) return;
        idx = ordered.data();
        ni = (unsigned)ordered.size();
    }
    ID3D11Buffer* gpu = m_ffp.vb ? m_ffp.vb->gpu() : nullptr;
    unsigned nv = m_ffp.vb ? m_ffp.vb->m_gpuCount : m_ffp.vertices;
    if (m_ffp.vb && !gpu) return;
    // OPTIONAL widescreen: the overlay camera's full-screen layers (fades, flashes, the sniper scope's mask, the
    // security-monitor frame) are made for the 4:3 view and would cover only its centre. In the vertex shader, their
    // vertices on the 4:3 area's left / right border (the 4:3 area spans +-1/k in the widened view) go to the screen
    // edge; inner vertices stay, so shapes inside (the scope's circle, the frame) are unchanged and HUD items / text
    // keep their place. (A first version stretched whole draws that spanned the 4:3 width: the scope mask comes in
    // pieces and was missed.) Only tall draws: full-screen layers are, HUD items that touch the 4:3 border (the
    // health figure) are not. (Requiring the whole height missed the scope's side pieces.)
    if (g_render.wideK > 1.f && Renderer::is_overlay_camera(cam) && !skinning) {
        const FFPVertex* v = m_ffp.vb ? m_ffp.vb->m_data.data() : m_ffp.cpu;
        unsigned n = m_ffp.vb ? (unsigned)m_ffp.vb->m_data.size() : m_ffp.vertices;
        float mn = 1e9f, mx = -1e9f, xmn = 1e9f, xmx = -1e9f;
        const float* w = wv[0];
        const float* p = fc.proj;
        for (unsigned i = 0; i < n && v; ++i) {
            float x = v[i].pos[0], y = v[i].pos[1], z = v[i].pos[2];
            float c[4];
            for (int j = 0; j < 4; ++j) c[j] = x * w[j] + y * w[4 + j] + z * w[8 + j] + w[12 + j];
            float cx = c[0] * p[0] + c[1] * p[4] + c[2] * p[8] + c[3] * p[12];
            float cy = c[0] * p[1] + c[1] * p[5] + c[2] * p[9] + c[3] * p[13];
            float cw = c[0] * p[3] + c[1] * p[7] + c[2] * p[11] + c[3] * p[15];
            if (cw <= 1e-6f) continue;
            float nx = cx / cw, ny = cy / cw;
            if (ny < mn) mn = ny;
            if (ny > mx) mx = ny;
            if (nx < xmn) xmn = nx;
            if (nx > xmx) xmx = nx;
        }
        // tall (at least ~half the screen height, NDC 0.9 of 2: fades, the scope mask's side pieces) or as wide as
        // the whole 4:3 area (both borders: the scope mask's top / bottom strips); HUD items and text lines are
        // neither (the health figure touches one border and is ~0.4 high)
        // From the logged scope: each side of its mask is 4 pieces (corner pieces 0.08 high reaching the top /
        // bottom of the screen exactly); the health figure touches the left border but stops at y -0.992; text rows
        // reach x 0.743, just inside the border.
        float edge = 0.99f / g_render.wideK, border = 0.999f / g_render.wideK;
        bool touches = xmn <= -edge || xmx >= edge;
        bool tall = mx - mn >= 0.9f;
        bool wide = xmn <= -border && xmx >= border;
        // the scope's corner quads are 0.234 wide; the console prompt '>' also sits on the 4:3 border at the screen's
        // bottom but is a single glyph (was stretched to the screen edge): at least 0.1 wide
        bool screenEdge = touches && (mn <= -0.999f || mx >= 0.999f) && xmx - xmn >= 0.1f;
        if (tall || wide || screenEdge) fc.edgeX = edge;
        // debug ([Debug] OverlayLog=1): the overlay draws near the 4:3 borders, each distinct extent once
        static std::vector<std::array<int, 4>> seen;
        std::array<int, 4> key = {(int)(xmn * 100), (int)(xmx * 100), (int)(mn * 100), (int)(mx * 100)};
        if (g_render.overlayLog && (xmn <= -edge * 0.8f || xmx >= edge * 0.8f) && seen.size() < 400 &&
            std::find(seen.begin(), seen.end(), key) == seen.end()) {
            seen.push_back(key);
            logf("overlay draw: %u vertices, NDC x %.3f..%.3f y %.3f..%.3f (4:3 border %.3f) -> %s", n, xmn, xmx, mn, mx,
                 edge, fc.edgeX > 0 ? "extended" : "kept");
        }
    }
    g_render.drawFFP(gpu, m_ffp.cpu, nv, idx, ni, st, fc, wv, nwv);

    static unsigned total = 0, nLit = 0, nFog = 0, nSkin = 0, nTex = 0, nGen = 0, nSorted = 0, nLights = 0, nCpu = 0;
    ++total;  // debug: which parts of the pipeline the game uses, every 20000 draws
    nLit += usesD3DLighting();
    nFog += usesD3DFogging();
    nSkin += skinning != 0;
    nTex += usesD3DTexturePipeline();
    nGen += ((fc.tci[0] | fc.tci[1] | fc.tci[2] | fc.tci[3]) >> 16) != 0;
    nSorted += sorted;
    nLights += fc.lightCount;
    nCpu += m_ffp.cpu != nullptr;
    if (total % 20000 == 0)
        logf("ffp stats: %u draws, lit %u (%u lights), fog %u, skin %u, texture pipeline %u, texgen %u, sorted %u, particles %u",
             total, nLit, nLights, nFog, nSkin, nTex, nGen, nSorted, nCpu);
    static unsigned logged = 0;  // debug: the first T&L draws
    if (logged < 12) {
        ++logged;
        const FFPVertex& v0 = m_ffp.vb ? m_ffp.vb->m_data[0] : m_ffp.cpu[0];
        float p[4] = {v0.pos[0], v0.pos[1], v0.pos[2], 1}, c[4], q[4];
        for (int j = 0; j < 4; ++j) c[j] = p[0] * wv[0][j] + p[1] * wv[0][4 + j] + p[2] * wv[0][8 + j] + wv[0][12 + j];
        for (int j = 0; j < 4; ++j) q[j] = c[0] * fc.proj[j] + c[1] * fc.proj[4 + j] + c[2] * fc.proj[8 + j] + c[3] * fc.proj[12 + j];
        logf("ffp v0 %.3f %.3f %.3f -> cam %.3f %.3f %.3f -> clip %.3f %.3f %.3f %.3f | diffuse %08x uv %.2f %.2f",
             p[0], p[1], p[2], c[0], c[1], c[2], q[0], q[1], q[2], q[3], v0.diffuse, v0.uv[0][0], v0.uv[0][1]);
        if (logged == 1) {
            logf("   view %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f", view[0], view[1],
                 view[2], view[3], view[4], view[5], view[6], view[7], view[8], view[9], view[10], view[11], view[12], view[13],
                 view[14], view[15]);
            logf("   proj %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f", fc.proj[0],
                 fc.proj[1], fc.proj[2], fc.proj[3], fc.proj[4], fc.proj[5], fc.proj[6], fc.proj[7], fc.proj[8], fc.proj[9],
                 fc.proj[10], fc.proj[11], fc.proj[12], fc.proj[13], fc.proj[14], fc.proj[15]);
            logf("   viewport %.0f %.0f %.0f %.0f z %.2f %.2f; tex0 %p", g_render.viewport.TopLeftX, g_render.viewport.TopLeftY,
                 g_render.viewport.Width, g_render.viewport.Height, g_render.viewport.MinDepth, g_render.viewport.MaxDepth,
                 (void*)st.tex[0]);
        }
        logf("ffp: %u verts %u idx fmt %08x skin %u bones %u light %d (%u lights) fog %d tex %d cull %d sorted %d",
             nv, ni, m_ffp.format, skinning, nwv, (int)usesD3DLighting(), fc.lightCount, (int)usesD3DFogging(),
             (int)usesD3DTexturePipeline(), st.cull, (int)sorted);
    }
}
