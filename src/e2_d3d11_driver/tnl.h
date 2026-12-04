// Transform & lighting objects of our CPU driver: a port of the original's P_D3DCPUDriver mesh side
// (P_D3DVirtualObject, P_D3DVertexBuffer, P_D3DTriangleBuffer, P_D3DTriangleMesh, P_D3DSkinMesh and the scene
// lights). The original handed object-space vertices to D3D8's fixed-function pipeline; here they go to a vertex
// shader that implements the same pipeline (render.h, vs_ffp), set up by the output primitive (buffers.h,
// P_D3D11OutputPrimitive::renderFFP, port of 0x10015ef0).
#pragma once
#include <cmath>
#include <vector>
#include <algorithm>
#include "render.h"

namespace tnl {

// ---- e2mfc entry points that are not in the draft header (thiscall through GetProcAddress) ----
inline void* e2proc(const char* name) { return (void*)GetProcAddress(GetModuleHandleA("e2mfc.dll"), name); }
typedef void(__thiscall* calc_t)(void*);
typedef void*(__thiscall* get_t)(void*);
typedef const float*(__thiscall* getIdx_t)(void*, int);
typedef unsigned(__fastcall* ustatic_t)();
typedef void(__thiscall* addEntry_t)(void*, unsigned, unsigned, unsigned, unsigned);

// P_BaseObject (not in the header): +0x5c object-to-world 4x3 (rotation rows +0x5c, translation +0x80),
// +0x8c world-to-object 4x3 (translation +0xb0), +0xe0 bit 5 "matrices valid"
inline const float* matrices(void* obj) {
    static calc_t calc = (calc_t)e2proc("?calculateObjectToWorldMatrix@P_BaseObject@@IAEXXZ");
    uint8_t* o = static_cast<uint8_t*>(obj);
    if (!((o[0xe0] >> 5) & 1) && calc) calc(obj);
    return reinterpret_cast<const float*>(o);
}
inline const float* o2w(void* obj) { return matrices(obj) + 0x5c / 4; }
inline const float* w2o(void* obj) { return matrices(obj) + 0x8c / 4; }

// the scene of a virtual object (its vtable slot 1) and the scene's camera (+0x38); scene +0x54 ambient
// (G_FColor), +0x64 / +0x68 / +0x6c fog start / end / density (original 0x10015ef0, 0x100235e0)
inline uint8_t* scene_of(void* vo) {
    typedef void*(__thiscall * fn)(void*);
    fn f = (*reinterpret_cast<fn**>(vo))[1];
    return static_cast<uint8_t*>(f(vo));
}
inline void* camera_of_scene(uint8_t* scene) { return *reinterpret_cast<void**>(scene + 0x38); }

// row-major 4x4 (D3DMATRIX) helpers; convertMatrix (original 0x10025cc0) widens a 4x3
inline void m43(const float* m, float* o) {
    const float r[16] = {m[0], m[1], m[2], 0, m[3], m[4], m[5], 0, m[6], m[7], m[8], 0, m[9], m[10], m[11], 1};
    memcpy(o, r, sizeof r);
}
inline void mul(const float* a, const float* b, float* o) {
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(o, r, sizeof r);
}
// 4x3 x 4x3 (row vectors): r = a then b
inline void mul43(const float* a, const float* b, float* r) {
    float t[12];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 3; ++j)
            t[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j] + (i == 3 ? b[9 + j] : 0);
    memcpy(r, t, sizeof t);
}

// ---- scene lights (P_D3DCPUDriver::prepareScene*Light 0x1000b620 / 0x1000b990 / 0x1000bba0): D3DLIGHT8 in world
// space by the light's scene index; LightEnable per object follows the virtual object's list ----
struct SceneLight {
    uint32_t type = 0;  // 1 point, 2 spot, 3 directional
    float diffuse[4] = {}, specular[4] = {};
    float pos[3] = {}, dir[3] = {};
    float range = 0, falloff = 0, att[3] = {1, 0, 0}, theta = 0, phi = 0;
};
inline std::vector<SceneLight>& scene_lights() {
    static std::vector<SceneLight> v;
    return v;
}
inline SceneLight& light_slot(int i) {
    auto& v = scene_lights();
    if (i < 0) i = 0;
    if ((size_t)i >= v.size()) v.resize(i + 1);
    return v[i];
}
// P_VirtualLight: +0x118 diffuse rgb, +0x128 specular rgb (0..255), +0x13c direction (directional / spot) or
// range (point), +0x154 spot range, +0x158 / +0x15c spot theta / phi
inline void light_colours(uint8_t* l, SceneLight& s) {
    const float* f = reinterpret_cast<const float*>(l);
    for (int c = 0; c < 3; ++c) {
        s.diffuse[c] = f[0x118 / 4 + c] / 255.f;
        s.specular[c] = f[0x128 / 4 + c] / 255.f;
    }
    s.diffuse[3] = s.specular[3] = 1;
}
inline void world_direction(uint8_t* l, float* out) {
    const float* d = reinterpret_cast<const float*>(l + 0x13c);
    const float* m = o2w(l);
    float v[3];
    for (int j = 0; j < 3; ++j) v[j] = d[0] * m[j] + d[1] * m[3 + j] + d[2] * m[6 + j];
    float n = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    float k = n != 0 ? 1.f / n : 0.f;
    for (int j = 0; j < 3; ++j) out[j] = v[j] * k;
}
inline const float* attenuation(uint8_t* l, bool spot) {
    static getIdx_t pa = (getIdx_t)e2proc("?getAttenuation@P_PointLight@@QBEABV?$M_Vector3Template@M@@XZ");
    static getIdx_t sa = (getIdx_t)e2proc("?getAttenuation@P_SpotLight@@QBEABV?$M_Vector3Template@M@@XZ");
    typedef const float*(__thiscall * att_t)(void*);
    att_t f = (att_t)(spot ? sa : pa);
    static const float none[3] = {1, 0, 0};
    return f ? f(l) : none;
}
inline void prepare_directional(void* light, int index) {
    uint8_t* l = static_cast<uint8_t*>(light);
    SceneLight& s = light_slot(index);
    s = SceneLight();
    s.type = 3;
    light_colours(l, s);
    world_direction(l, s.dir);
    s.range = 1.8446742e+19f;  // 0x5f7fffff
}
inline void prepare_point(void* light, int index) {
    uint8_t* l = static_cast<uint8_t*>(light);
    SceneLight& s = light_slot(index);
    s = SceneLight();
    s.type = 1;
    light_colours(l, s);
    memcpy(s.pos, o2w(l) + 9, 12);
    memcpy(s.att, attenuation(l, false), 12);
    s.range = *reinterpret_cast<const float*>(l + 0x13c);
}
inline void prepare_spot(void* light, int index) {
    uint8_t* l = static_cast<uint8_t*>(light);
    SceneLight& s = light_slot(index);
    s = SceneLight();
    s.type = 2;
    light_colours(l, s);
    memcpy(s.pos, o2w(l) + 9, 12);
    world_direction(l, s.dir);
    memcpy(s.att, attenuation(l, true), 12);
    s.range = *reinterpret_cast<const float*>(l + 0x154);
    s.falloff = 1;
    s.theta = *reinterpret_cast<const float*>(l + 0x158);
    s.phi = *reinterpret_cast<const float*>(l + 0x15c);
}

// ---- the view matrix (P_D3D::DRV_setViewMatrix 0x10029850 -> D3DTS_VIEW) ----
inline float* view_matrix() {
    static float v[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    return v;
}

}  // namespace tnl

#pragma pack(push, 1)

// ---------------------------------------------------------------------------------------------------------------
// P_D3DVirtualObject (0x34 bytes, vtable 0x10063a54): +8 the camera's view direction in object space (scaled for
// the integer sort keys), +0x14 the camera position in object space, +0x20..+0x2c the object's lights as
// (intensity, scene light index) pairs, sorted by intensity, +0x30 / +0x31 "has directional / point-or-spot".
class P_D3D11VirtualObject : public P_DeviceDependentVirtualObject {
public:
    struct Entry { float intensity; int index; };
    explicit P_D3D11VirtualObject(P_VirtualObject* vo) : P_DeviceDependentVirtualObject(vo) {}
    ~P_D3D11VirtualObject() override { delete[] m_begin; }

    void* object() const { return reinterpret_cast<void*>(f_04); }

    void prepareProcess() override {  // 0x100235e0
        using namespace tnl;
        void* vo = object();
        uint8_t* scene = scene_of(vo);
        uint8_t* cam = static_cast<uint8_t*>(camera_of_scene(scene));
        float m[12];
        mul43(o2w(cam), w2o(vo), m);  // camera-to-object
        memcpy(m_eye, m + 9, 12);
        float n = sqrtf(m[6] * m[6] + m[7] * m[7] + m[8] * m[8]);
        float k = n != 0 ? 1.f / n : 0.f;
        float farZ = *reinterpret_cast<const float*>(cam + 0x1d8);
        float s = (farZ != 0 ? 1.f / farZ : 0.f) * 7.1582074e+08f;
        for (int j = 0; j < 3; ++j) m_viewDir[j] = m[6 + j] * k * s;
        m_hasDirectional = m_hasPoint = 0;
        m_end = m_begin;
        static get_t first = (get_t)e2proc("?getFirstLightCollision@P_BaseObject@@QAEPAVP_VirtualLight@@XZ");
        static get_t next = (get_t)e2proc("?getNextLightCollision@P_BaseObject@@QAEPAVP_VirtualLight@@XZ");
        if (first && next)
            for (void* l = first(vo); l; l = next(vo)) {
                typedef void(__thiscall * pp_t)(void*, void*);
                pp_t pp = (*reinterpret_cast<pp_t**>(l))[0x60 / 4];  // P_VirtualLight::prepareProcess(P_VirtualObject*)
                pp(l, vo);
            }
        std::stable_sort(m_begin, m_end, [](const Entry& a, const Entry& b) { return a.intensity > b.intensity; });
    }
    void prepareDirectionalLight(P_DirectionalLight* light) override {  // 0x10023cb0
        uint8_t* l = reinterpret_cast<uint8_t*>(light);
        m_hasDirectional = 1;
        push(colour_length(l) / 255.f, *reinterpret_cast<int*>(l + 0x110));
    }
    void preparePointLight(P_PointLight* light) override {  // 0x10023ec0
        uint8_t* l = reinterpret_cast<uint8_t*>(light);
        m_hasPoint = 1;
        float d2 = dist2(l);
        const float* a = tnl::attenuation(l, false);
        float inv = 1.f / (d2 * a[2] + sqrtf(d2) * a[1] + a[0]);
        push(colour_length(l) * inv / 255.f, *reinterpret_cast<int*>(l + 0x110));
    }
    void prepareSpotLight(P_SpotLight* light) override {  // 0x10024270
        using namespace tnl;
        uint8_t* l = reinterpret_cast<uint8_t*>(light);
        m_hasPoint = 1;
        const float* op = o2w(object()) + 9;
        const float* lp = o2w(l) + 9;
        float v[3] = {op[0] - lp[0], op[1] - lp[1], op[2] - lp[2]};
        float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        float k = len != 0 ? 1.f / len : 0.f;
        float dir[3];
        world_direction(l, dir);
        float rho = (v[0] * dir[0] + v[1] * dir[1] + v[2] * dir[2]) * k;
        float cosOuter = cosf(*reinterpret_cast<const float*>(l + 0x15c) * 0.5f);
        float cosInner = cosf(*reinterpret_cast<const float*>(l + 0x158) * 0.5f);
        float spot = 0;
        if (cosOuter < rho) spot = rho <= cosInner ? (rho - cosOuter) / (cosInner - cosOuter) : 1.f;
        float d2 = dist2(l);
        const float* a = attenuation(l, true);
        float inv = 1.f / (d2 * a[2] + sqrtf(d2) * a[1] + a[0]);
        push(colour_length(l) * inv * spot / 255.f, *reinterpret_cast<int*>(l + 0x110));
    }

    float m_viewDir[3] = {};    // +0x08
    float m_eye[3] = {};        // +0x14
    uint32_t m_alloc = 0;       // +0x20
    Entry* m_begin = nullptr;   // +0x24
    Entry* m_end = nullptr;     // +0x28
    Entry* m_cap = nullptr;     // +0x2c
    uint8_t m_hasDirectional = 0, m_hasPoint = 0;  // +0x30, +0x31
    uint8_t m_pad[2] = {};

private:
    static float colour_length(uint8_t* l) {
        const float* c = reinterpret_cast<const float*>(l + 0x118);
        return sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    }
    float dist2(uint8_t* l) {  // squared distance object - light, times the object's scale (+0xbc) squared
        const float* op = tnl::o2w(object()) + 9;
        const float* lp = tnl::o2w(l) + 9;
        float d[3] = {lp[0] - op[0], lp[1] - op[1], lp[2] - op[2]};
        float s = *reinterpret_cast<const float*>(static_cast<uint8_t*>(object()) + 0xbc);
        return (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) * s * s;
    }
    void push(float intensity, int index) {
        if (m_end == m_cap) {
            size_t n = m_end - m_begin, cap = n ? n * 2 : 8;
            Entry* b = new Entry[cap];
            if (n) memcpy(b, m_begin, n * sizeof(Entry));
            delete[] m_begin;
            m_begin = b;
            m_end = b + n;
            m_cap = b + cap;
        }
        m_end->intensity = intensity;
        m_end->index = index;
        ++m_end;
    }
};
static_assert(sizeof(P_D3D11VirtualObject) == 0x34, "P_D3DVirtualObject is 0x34 bytes");

// ---------------------------------------------------------------------------------------------------------------
// Mesh vertex buffer (P_D3DVertexBuffer, 0xc4 bytes): the original keeps one array per component (+0x2c positions,
// +0x30 normals, +0x34 diffuse, +0x38 specular, +0x3c.. texture sets, +0x5c.. one dword per blend matrix holding
// the weight with the matrix index in its low byte, +0x6c.. vertex shader vectors) and converts them to a D3D
// vertex buffer when it changes. Here the components live in FFPVertex records, converted to a GPU buffer when the
// buffer changed (P_Buffer +0x14 change bits, set by every setter like the original's).
class P_D3D11VertexBuffer : public P_VertexBuffer {
public:
    explicit P_D3D11VertexBuffer(P_CPUDriver* cpu) : P_VertexBuffer(cpu) {}
    ~P_D3D11VertexBuffer() override { drop(); }

    bool isDeviceDependentValidated() const override { return true; }
    void allocate(unsigned int count, P_VertexFormat const* f) override {
        m_format = vf(f);
        m_data.assign(count ? count : 1, FFPVertex());
        init_defaults(0);
        changed();
    }
    void reallocateKeep(unsigned int count, unsigned int old, P_VertexFormat const* f) override {
        m_format = vf(f);
        m_data.resize(count ? count : 1);
        init_defaults(old < count ? old : count);
        changed();
    }
    void deallocate() override { m_data.clear(); drop(); }
    void copyFrom(P_Buffer const* src, unsigned int count) override {
        const P_D3D11VertexBuffer* s = static_cast<const P_D3D11VertexBuffer*>(src);
        for (unsigned i = 0; i < count && i < m_data.size() && i < s->m_data.size(); ++i) m_data[i] = s->m_data[i];
        changed();
    }
protected:
    void internalLock() override {}
    void internalUnlock() override {}
public:
    void setPosition(int i, M_Vector3Template<float> const& v) override { memcpy(m_data[i].pos, &v, 12); flag(0x10); }
    void setVertexNormal(int i, M_Vector3Template<float> const& v) override { memcpy(m_data[i].normal, &v, 12); flag(0x20); }
    void setDiffuseRGBA(int i, G_Color const& c) override { memcpy(&m_data[i].diffuse, &c, 4); flag(0x40); }
    void setSpecularRGBA(int i, G_Color const& c) override { memcpy(&m_data[i].specular, &c, 4); flag(0x80); }
    void setDiffuseRGB(int i, M_Vector3Template<float> const& v) override { rgb(m_data[i].diffuse, v); flag(0x40); }
    void setSpecularRGB(int i, M_Vector3Template<float> const& v) override { rgb(m_data[i].specular, v); flag(0x80); }
    void setAlpha(int i, float a) override { byte3(m_data[i].diffuse, a); flag(0x40); }
    void setFog(int i, float f) override { byte3(m_data[i].specular, f); flag(0x80); }
    void setTextureCoordinate2D(int i, int s, M_Vector2Template<float> const& v) override { memcpy(m_data[i].uv[s & 3], &v, 8); flag(0xf); }
    void setTextureCoordinate3D(int i, int s, M_Vector3Template<float> const& v) override { memcpy(m_data[i].uv[s & 3], &v, 12); flag(0xf); }
    void setTextureCoordinate4D(int i, int s, M_Vector4Template<float> const& v) override { memcpy(m_data[i].uv[s & 3], &v, 16); flag(0xf); }
    void setWeight(int i, int k, float w) override {  // 0x10009af0: the weight keeps the matrix index in its low byte
        if (k > 2) return;
        uint32_t old, nw;
        memcpy(&old, &m_data[i].weight[k], 4);
        memcpy(&nw, &w, 4);
        nw = (nw & 0xffffff00u) | (old & 0xff);
        memcpy(&m_data[i].weight[k], &nw, 4);
        flag(0x700);
    }
    void setMatrixIndex(int i, int k, int m) override {  // 0x10009aa0
        if (k < 4) m_data[i].index[k] = (uint8_t)m;
        if (k < 3) {
            uint32_t w;
            memcpy(&w, &m_data[i].weight[k], 4);
            w = (w & 0xffffff00u) | (uint8_t)m;
            memcpy(&m_data[i].weight[k], &w, 4);
        }
        flag(0x700);
    }

    M_Vector3Template<float> getPosition(int i) const override { return as<M_Vector3Template<float>>(m_data[i].pos); }
    M_Vector3Template<float> getVertexNormal(int i) const override { return as<M_Vector3Template<float>>(m_data[i].normal); }
    G_Color getDiffuseRGBA(int i) const override { return as<G_Color>(&m_data[i].diffuse); }
    G_Color getSpecularRGBA(int i) const override { return as<G_Color>(&m_data[i].specular); }
    M_Vector3Template<float> getDiffuseRGB(int i) const override { return torgb(m_data[i].diffuse); }
    M_Vector3Template<float> getSpecularRGB(int i) const override { return torgb(m_data[i].specular); }
    float getAlpha(int i) const override { return (m_data[i].diffuse >> 24) / 255.f; }
    float getFog(int i) const override { return (m_data[i].specular >> 24) / 255.f; }
    M_Vector2Template<float> getTextureCoordinate2D(int i, int s) const override { return as<M_Vector2Template<float>>(m_data[i].uv[s & 3]); }
    M_Vector3Template<float> getTextureCoordinate3D(int i, int s) const override { return as<M_Vector3Template<float>>(m_data[i].uv[s & 3]); }
    M_Vector4Template<float> getTextureCoordinate4D(int i, int s) const override { return as<M_Vector4Template<float>>(m_data[i].uv[s & 3]); }
    float getWeight(int i, int k) const override { return k < 3 ? m_data[i].weight[k] : 0.f; }
    int getMatrixIndex(int i, int k) const override { return k < 4 ? m_data[i].index[k] : 0; }

    // the GPU copy, rebuilt when the buffer changed since the last draw
    ID3D11Buffer* gpu() {
        uint32_t& changes = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(this) + 0x14);
        if (m_gpu && !m_dirty) return m_gpu;
        drop();
        unsigned n = getUsedCount() ? getUsedCount() : (unsigned)m_data.size();
        if (n > m_data.size()) n = (unsigned)m_data.size();
        m_gpu = g_render.createStatic(m_data.data(), n * (unsigned)sizeof(FFPVertex), D3D11_BIND_VERTEX_BUFFER);
        m_gpuCount = n;
        m_dirty = false;
        (void)changes;
        return m_gpu;
    }
    void changed() { m_dirty = true; }

    std::vector<FFPVertex> m_data;
    uint32_t m_format = 0;  // P_VertexFormat word 0
    ID3D11Buffer* m_gpu = nullptr;
    unsigned m_gpuCount = 0;
    bool m_dirty = true;

private:
    void flag(uint32_t bits) {
        *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(this) + 0x14) |= bits;
        m_dirty = true;
    }
    void drop() {
        if (m_gpu) { m_gpu->Release(); m_gpu = nullptr; }
        m_dirty = true;
    }
    void init_defaults(size_t from) {  // D3D's defaults for components a vertex does not carry
        for (size_t i = from; i < m_data.size(); ++i) {
            m_data[i].diffuse = 0xffffffffu;
            m_data[i].specular = 0;
        }
    }
    static uint32_t vf(P_VertexFormat const* f) { return f ? *reinterpret_cast<const uint32_t*>(f) : 0; }
    template <class T> static T as(const void* p) { T t; memcpy(&t, p, sizeof(T)); return t; }
    static uint8_t unit(float f) { return (uint8_t)(f <= 0 ? 0 : f >= 1 ? 255 : f * 255.f + 0.5f); }
    static void rgb(uint32_t& c, M_Vector3Template<float> const& v) {
        c = (c & 0xff000000u) | ((uint32_t)unit(v.x) << 16) | ((uint32_t)unit(v.y) << 8) | unit(v.z);
    }
    static void byte3(uint32_t& c, float a) { c = (c & 0x00ffffffu) | ((uint32_t)unit(a) << 24); }
    static M_Vector3Template<float> torgb(uint32_t c) {
        M_Vector3Template<float> v;
        v.x = ((c >> 16) & 0xff) / 255.f; v.y = ((c >> 8) & 0xff) / 255.f; v.z = (c & 0xff) / 255.f;
        return v;
    }
};

// Mesh triangle buffer (P_D3DTriangleBuffer): three 16-bit indices per triangle (+0x2c in the original)
class P_D3D11TriangleBuffer : public P_TriangleBuffer {
public:
    explicit P_D3D11TriangleBuffer(P_CPUDriver* cpu) : P_TriangleBuffer(cpu) {}
    ~P_D3D11TriangleBuffer() override {}

    bool isDeviceDependentValidated() const override { return true; }
    void allocate(unsigned int count, P_VertexFormat const*) override { m_idx.assign((size_t)(count ? count : 1) * 3, 0); }
    void reallocateKeep(unsigned int count, unsigned int, P_VertexFormat const*) override { m_idx.resize((size_t)(count ? count : 1) * 3); }
    void deallocate() override { m_idx.clear(); }
    void copyFrom(P_Buffer const* src, unsigned int count) override {
        const P_D3D11TriangleBuffer* s = static_cast<const P_D3D11TriangleBuffer*>(src);
        for (size_t i = 0; i < (size_t)count * 3 && i < m_idx.size() && i < s->m_idx.size(); ++i) m_idx[i] = s->m_idx[i];
    }
protected:
    void internalLock() override {}
    void internalUnlock() override {}
public:
    void setVertexIndices(int t, int a, int b, int c) override {  // 0x1000a280
        m_idx[t * 3] = (uint16_t)a; m_idx[t * 3 + 1] = (uint16_t)b; m_idx[t * 3 + 2] = (uint16_t)c;
        *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(this) + 0x14) |= 3;
    }
    void setVertexIndex(int t, int k, int v) override {
        m_idx[t * 3 + k] = (uint16_t)v;
        *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(this) + 0x14) |= 3;
    }
    int getVertexIndex(int t, int k) const override { return m_idx[t * 3 + k]; }

    std::vector<uint16_t> m_idx;
};

// What a mesh hands its output primitive for the T&L path (the original: setVertices / setIndices with the mesh's
// device-dependent buffers + setD3DProcessing)
struct FFPSource {
    P_D3D11VertexBuffer* vb = nullptr;      // static mesh vertices, or
    const FFPVertex* cpu = nullptr;         // vertices built this frame (particles)
    unsigned vertices = 0;
    const uint16_t* indices = nullptr;
    unsigned triangles = 0;
    uint32_t format = 0;                    // P_VertexFormat word 0 of the vertices
};

// ---------------------------------------------------------------------------------------------------------------
// Meshes. P_D3DTriangleMesh::process (0x1001c9f0) / P_D3DSkinMesh::process (0x1001b290): count, decide what the
// fixed-function pipeline does for this material (0x10014ca0), set it on the output primitive, add the triangles
// to the sort buffer when the instance is depth-sorted (0x10014a20), hand over the buffers.
void ffp_hand_over(P_VirtualObject const* vo, int index, P_SortBuffer* sort, P_TriangleMeshBase* mesh, bool skin);

class P_D3D11TriangleMesh : public P_TriangleMesh {
public:
    P_D3D11TriangleMesh(P_CPUDriver* cpu, P_VertexFormat const& f) : P_TriangleMesh(cpu, f) {}
    ~P_D3D11TriangleMesh() override {}
    P_Primitive* createDuplicate() override {  // 0x1001c880: a new mesh of the same format, then duplicate()
        P_D3D11TriangleMesh* d = new P_D3D11TriangleMesh(getCPUDriver(), *reinterpret_cast<const P_VertexFormat*>(&f_20));
        d->duplicate(*this);
        return d;
    }
    void process(P_VirtualObject const* vo, int index, P_SortBuffer* sort) override {
        ++f_0c;
        ffp_hand_over(vo, index, sort, this, false);
    }
    void preload() override {}
    uint32_t m_impl = 0;  // +0x28 (0x2c bytes like the original)
};

class P_D3D11SkinMesh : public P_SkinMesh {
public:
    P_D3D11SkinMesh(P_CPUDriver* cpu, P_VertexFormat const& f) : P_SkinMesh(cpu, f) {}
    ~P_D3D11SkinMesh() override {}
    P_Primitive* createDuplicate() override {  // 0x1001b230
        P_D3D11SkinMesh* d = new P_D3D11SkinMesh(getCPUDriver(), *reinterpret_cast<const P_VertexFormat*>(&f_20));
        d->duplicate(*this);
        return d;
    }
    void process(P_VirtualObject const* vo, int index, P_SortBuffer* sort) override {
        ++f_0c;
        ffp_hand_over(vo, index, sort, this, true);
    }
    void preload() override {}
    uint32_t m_impl = 0;
};

#pragma pack(pop)
