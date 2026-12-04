// Particle systems and line objects of our CPU driver.
//
// e2mfc's reference CPU driver has neither (createParticlePrimitive returns null, createLinePrimitive asks the
// D3D CPU driver back), and the original driver's (P_D3DCPUDriver) objects need its own D3D8 device.
//
// Particles are a port of the original's P_D3DParticleBuffer / P_D3DParticlePrimitive: the same particle record
// (setParticleData 0x10018ca0) and the same camera-facing quads (process 0x10019400, quad builder 0x10019a80).
// The original then let D3D8 transform and light the quads; here they go through a triangle mesh of e2mfc's
// reference CPU driver (BRIDGE, like the other meshes until the T&L path is ported), which transforms, lights,
// clips, fogs and depth-sorts them into our output primitive exactly as it does for every other mesh.
// Lines are still STUBS (buffers keep the data, nothing is drawn).
//
// UPDATE (CPU driver port): particles now take the T&L path like the original's (object-space quads drawn with the
// object's world matrix, lit and fogged by the fixed-function shader); no reference CPU driver mesh any more.
#pragma once
#include <cmath>
#include "render.h"
#include "tnl_render.h"

#pragma pack(push, 1)

class P_D3D11LineBuffer : public P_LineBuffer {
public:
    struct Line { M_Vector3Template<float> p0, p1; G_FColor c0, c1; };
    explicit P_D3D11LineBuffer(P_CPUDriver* cpu) : P_LineBuffer(cpu) {}
    ~P_D3D11LineBuffer() override { delete[] m_data; }

    bool isDeviceDependentValidated() const override { return true; }
    void allocate(unsigned int count, P_VertexFormat const*) override {
        delete[] m_data;
        m_data = new Line[count ? count : 1]();
    }
    void reallocateKeep(unsigned int count, unsigned int old, P_VertexFormat const*) override {
        Line* n = new Line[count ? count : 1]();
        if (m_data) for (unsigned i = 0; i < old && i < count; ++i) n[i] = m_data[i];
        delete[] m_data;
        m_data = n;
    }
    void deallocate() override { delete[] m_data; m_data = nullptr; }
    void copyFrom(P_Buffer const* src, unsigned int count) override {
        const P_D3D11LineBuffer* s = static_cast<const P_D3D11LineBuffer*>(src);
        if (m_data && s->m_data) for (unsigned i = 0; i < count; ++i) m_data[i] = s->m_data[i];
    }

    void setStartPosition(int i, M_Vector3Template<float> const& v) override { m_data[i].p0 = v; }
    void setStartDiffuseRGBA(int i, G_FColor const& c) override { m_data[i].c0 = c; }
    void setStartDiffuseRGB(int i, M_Vector3Template<float> const& v) override { rgb(m_data[i].c0, v); }
    void setStartAlpha(int i, float a) override { m_data[i].c0.a = a; }
    void setEndPosition(int i, M_Vector3Template<float> const& v) override { m_data[i].p1 = v; }
    void setEndDiffuseRGBA(int i, G_FColor const& c) override { m_data[i].c1 = c; }
    void setEndDiffuseRGB(int i, M_Vector3Template<float> const& v) override { rgb(m_data[i].c1, v); }
    void setEndAlpha(int i, float a) override { m_data[i].c1.a = a; }
    M_Vector3Template<float> getStartPosition(int i) const override { return m_data[i].p0; }
    G_FColor getStartDiffuseRGBA(int i) const override { return m_data[i].c0; }
    M_Vector3Template<float> getStartDiffuseRGB(int i) const override { return torgb(m_data[i].c0); }
    float getStartAlpha(int i) const override { return m_data[i].c0.a; }
    M_Vector3Template<float> getEndPosition(int i) const override { return m_data[i].p1; }
    G_FColor getEndDiffuseRGBA(int i) const override { return m_data[i].c1; }
    M_Vector3Template<float> getEndDiffuseRGB(int i) const override { return torgb(m_data[i].c1); }
    float getEndAlpha(int i) const override { return m_data[i].c1.a; }

    Line* m_data = nullptr;

private:
    static void rgb(G_FColor& c, M_Vector3Template<float> const& v) { c.r = v.x; c.g = v.y; c.b = v.z; }
    static M_Vector3Template<float> torgb(G_FColor const& c) {
        M_Vector3Template<float> v;
        v.x = c.r; v.y = c.g; v.z = c.b;
        return v;
    }
};

// One particle as the original stores it (0x2c bytes, P_D3DParticleBuffer +0x2c array), filled by
// setParticleData from the engine's ParticleData (11 dwords): position [0..2], width [3], height [4],
// uv0 [5,6], uv1 [7,8], colour [9] (a D3DCOLOR), rotation [10].
struct Particle {
    float pos[3];
    float angle;      // +0x0c
    float width;      // +0x10
    float height;     // +0x14
    uint32_t color;   // +0x18
    float u0, v0;     // +0x1c
    float u1, v1;     // +0x24
};
static_assert(sizeof(Particle) == 0x2c, "particle record");

class P_D3D11ParticleBuffer : public P_ParticleBuffer {
public:
    explicit P_D3D11ParticleBuffer(P_CPUDriver* cpu) : P_ParticleBuffer(cpu) {}
    ~P_D3D11ParticleBuffer() override { delete[] m_data; }

    bool isDeviceDependentValidated() const override { return true; }
    void allocate(unsigned int count, P_VertexFormat const*) override {
        delete[] m_data;
        m_data = new Particle[count ? count : 1]();
    }
    void reallocateKeep(unsigned int count, unsigned int old, P_VertexFormat const*) override {
        Particle* n = new Particle[count ? count : 1]();
        if (m_data) memcpy(n, m_data, sizeof(Particle) * (old < count ? old : count));
        delete[] m_data;
        m_data = n;
    }
    void deallocate() override { delete[] m_data; m_data = nullptr; }
    void copyFrom(P_Buffer const* src, unsigned int count) override {
        const P_D3D11ParticleBuffer* s = static_cast<const P_D3D11ParticleBuffer*>(src);
        if (m_data && s->m_data) memcpy(m_data, s->m_data, sizeof(Particle) * count);
    }
    void setParticleData(int i, P_ParticleBuffer::ParticleData const& data) override {  // 0x10018ca0
        const uint32_t* d = reinterpret_cast<const uint32_t*>(&data);
        uint32_t* p = reinterpret_cast<uint32_t*>(&m_data[i]);
        p[0] = d[0]; p[1] = d[1]; p[2] = d[2];
        p[4] = d[3]; p[5] = d[4];
        p[3] = d[10];
        p[6] = d[9];
        p[7] = d[5]; p[8] = d[6]; p[9] = d[7]; p[10] = d[8];
    }

    Particle* m_data = nullptr;
};

class P_D3D11LinePrimitive : public P_LinePrimitive {
public:
    explicit P_D3D11LinePrimitive(P_CPUDriver* cpu) : P_LinePrimitive(cpu) {}
    P_D3D11LinePrimitive(P_D3D11LinePrimitive const& o) : P_LinePrimitive(o) {}
    ~P_D3D11LinePrimitive() override {}
    P_Primitive* createDuplicate() override { return new P_D3D11LinePrimitive(*this); }
    void process(P_VirtualObject const*, int, P_SortBuffer*) override {
        STUB_ONCE("line primitive (not drawn)");
        if (g_render.drawLog) ++g_render.dstats.lineCalls;
    }
};

namespace particle_detail {
// e2mfc's P_BaseObject (not in the draft header): +0x5c object-to-world rotation (3x3, row vectors) and +0x80 its
// translation, +0x8c world-to-object rotation and +0xb0 its translation, +0xe0 bit 5 "matrices valid".
typedef P_BaseObject*(__thiscall* getCamera_t)(const void*);
typedef void(__thiscall* calcMatrix_t)(void*);
inline void* e2(const char* name) { return (void*)GetProcAddress(GetModuleHandleA("e2mfc.dll"), name); }
inline const float* matrices(const void* obj) {
    static calcMatrix_t calc = (calcMatrix_t)e2("?calculateObjectToWorldMatrix@P_BaseObject@@IAEXXZ");
    const uint8_t* o = static_cast<const uint8_t*>(obj);
    if (!((o[0xe0] >> 5) & 1) && calc) calc(const_cast<void*>(obj));
    return reinterpret_cast<const float*>(o);
}
inline const void* camera_of(const void* obj) {
    static getCamera_t get = (getCamera_t)e2("?getCamera@P_BaseObject@@QBEPAVP_Camera@@XZ");
    return get ? get(obj) : nullptr;
}
// 3x3 row-vector products and inverse (the original 0x1001aba0)
inline void mul3(const float* a, const float* b, float* r) {
    float t[9];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) t[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    memcpy(r, t, sizeof t);
}
inline void inverse3(const float* m, float* r) {
    float c0 = m[4] * m[8] - m[5] * m[7], c1 = m[5] * m[6] - m[8] * m[3], c2 = m[7] * m[3] - m[4] * m[6];
    float det = c0 * m[0] + c1 * m[1] + c2 * m[2];
    float k = det != 0 ? 1.f / det : 0.f;
    float t[9] = {c0 * k, (m[7] * m[2] - m[8] * m[1]) * k, (m[5] * m[1] - m[4] * m[2]) * k,
                  c1 * k, (m[8] * m[0] - m[6] * m[2]) * k, (m[3] * m[2] - m[5] * m[0]) * k,
                  c2 * k, (m[6] * m[1] - m[7] * m[0]) * k, (m[4] * m[0] - m[3] * m[1]) * k};
    memcpy(r, t, sizeof t);
}
}  // namespace particle_detail

class P_D3D11ParticlePrimitive : public P_ParticlePrimitive {
public:
    explicit P_D3D11ParticlePrimitive(P_CPUDriver* cpu) : P_ParticlePrimitive(cpu) {}
    P_D3D11ParticlePrimitive(P_D3D11ParticlePrimitive const& o) : P_ParticlePrimitive(o) {}
    ~P_D3D11ParticlePrimitive() override {}
    P_Primitive* createDuplicate() override { return new P_D3D11ParticlePrimitive(*this); }

    // 0x10019400 + quad builder 0x10019a80: camera-facing quads in the object's space, drawn through the T&L path
    // with the object's world matrix like the original's (its vertex format: position, normal, diffuse, one 2D set)
    void process(P_VirtualObject const* cvo, int index, P_SortBuffer* sort) override {
        using namespace particle_detail;
        ++f_0c;  // in use (the base class's recycle takes it back)
        void* vo = const_cast<P_VirtualObject*>(cvo);
        P_D3D11ParticleBuffer* pb = buffer();
        int n = pb && pb->m_data ? (int)pb->getUsedCount() : 0;
        g_render.note_particles(vo, n);  // debug ([Debug] DrawLog)
        P_PrimitiveInstance* pi = tnl::instance(vo, index);
        P_D3D11OutputPrimitive* op = output_of(vo, index);
        if (n <= 0 || !pi || !op) return;
        P_Material* mat = *reinterpret_cast<P_Material**>(reinterpret_cast<uint8_t*>(pi) + 0xc);
        P_D3D11VirtualObject* dd = tnl::dd_object(vo);

        // R = camera rotation x object's world-to-object rotation x inverse(reference rotation): maps the quad's
        // corner offsets (camera x/y) into the particles' space
        const float* cam = matrices(camera_of(vo));
        const float* obj = matrices(vo);
        const float* ref = reference();  // 4x3: rotation [0..8], translation [9..11]
        float R[9], inv[9];
        mul3(cam + 0x5c / 4, obj + 0x8c / 4, R);
        inverse3(ref, inv);
        mul3(R, inv, R);
        tnl::Processing pr = tnl::decide(mat, vo);

        std::vector<FFPVertex>& out = op->m_ownVertices;
        std::vector<uint16_t>& tri = op->m_ownIndices;
        out.resize((size_t)n * 4);
        tri.resize((size_t)n * 6);
        for (int i = 0; i < n; ++i) {
            const Particle& p = pb->m_data[i];
            float hw = p.width * 0.5f, hh = p.height * 0.5f;
            float s = sinf(-p.angle), c = cosf(-p.angle);
            static const float sx[4] = {-1, 1, 1, -1}, sy[4] = {1, 1, -1, -1};
            const float uv[4][2] = {{p.u0, p.v0}, {p.u1, p.v0}, {p.u1, p.v1}, {p.u0, p.v1}};
            float nrm[3] = {0, 0, 0};
            if (pr.lighting && dd) {  // towards the camera (the original: -(centre - eye) normalised)
                float centre[3];
                transform(ref, p.pos, centre);
                float d[3] = {centre[0] - dd->m_eye[0], centre[1] - dd->m_eye[1], centre[2] - dd->m_eye[2]};
                float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                float k = len != 0 ? 1.f / len : 0.f;
                for (int j = 0; j < 3; ++j) nrm[j] = -(d[j] * k);
            }
            for (int v = 0; v < 4; ++v) {
                float X = sx[v] * hw, Y = sy[v] * hh;
                float x = c * X + s * Y, y = -s * X + c * Y;
                float local[3] = {x * R[0] + y * R[3] + p.pos[0], x * R[1] + y * R[4] + p.pos[1],
                                  x * R[2] + y * R[5] + p.pos[2]};
                FFPVertex& o = out[(size_t)i * 4 + v];
                memset(&o, 0, sizeof o);
                transform(ref, local, o.pos);
                memcpy(o.normal, nrm, 12);
                o.diffuse = p.color;
                o.uv[0][0] = uv[v][0];
                o.uv[0][1] = uv[v][1];
            }
            uint16_t b = (uint16_t)(i * 4);  // the original's shared index buffer (0x10018f30): 0,1,2 0,2,3
            uint16_t* t = &tri[(size_t)i * 6];
            t[0] = b; t[1] = b + 1; t[2] = b + 2; t[3] = b; t[4] = b + 2; t[5] = b + 3;
        }
        op->setD3DProcessing(true, false, pr.lighting, pr.fog, pr.texture, pr.clip, false, 0);
        *reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(op) + 0xc) = (int)mat->getBackfaceCullingMode();
        *reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(op) + 0x10) = 3;
        if (reinterpret_cast<uint8_t*>(pi)[0x40])
            tnl::add_sort_entries(sort, vo, index, out.data(), tri.data(), (unsigned)n * 2, dd);
        FFPSource src;
        src.cpu = out.data();
        src.vertices = (unsigned)out.size();
        src.indices = tri.data();
        src.triangles = (unsigned)n * 2;
        src.format = 0x10 | 0x20 | 0x40 | 1;
        op->setFFP(src);
    }

    // the base class keeps its reference matrix (M_Matrix4x3, 0x30 bytes) at +0x14 and the particle buffer at +0x44
    uint8_t m_baseArea[0x48 - sizeof(P_ParticlePrimitive)];

private:
    const float* reference() const { return reinterpret_cast<const float*>(reinterpret_cast<const uint8_t*>(this) + 0x14); }
    P_D3D11ParticleBuffer* buffer() const {
        return *reinterpret_cast<P_D3D11ParticleBuffer* const*>(reinterpret_cast<const uint8_t*>(this) + 0x44);
    }
    static void transform(const float* m, const float* v, float* r) {
        for (int j = 0; j < 3; ++j) r[j] = v[0] * m[j] + v[1] * m[3 + j] + v[2] * m[6 + j] + m[9 + j];
    }
};
static_assert(sizeof(P_ParticlePrimitive) <= 0x48, "P_ParticlePrimitive grew past its particle buffer pointer");

#pragma pack(pop)
