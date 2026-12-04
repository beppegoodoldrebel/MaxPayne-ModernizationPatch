// Output primitive and its device-dependent ("DD") vertex / index buffers.
//
// The engine (here e2mfc's reference CPU driver) asks the output primitive for buffers, fills them through the
// buffer interface and calls render(). Same field layout as the original's P_D3DDDVertexBuffer (0x46 bytes),
// P_D3DDDIndexBuffer (0x32) and P_D3DOutputPrimitive (0x27), in case anything reads them directly:
//   vertex buffer +0x2e data, +0x32 FVF, +0x36 stride, +0x38 normal, +0x39 diffuse, +0x3a specular, +0x3b weights,
//   +0x3c matrix indices, +0x3d VS vectors, +0x3e.. texture coordinate sets (byte offsets in a vertex);
//   index buffer +0x2e data (16-bit); output primitive +0x14 vertices, +0x18 clipper vertices, +0x1c indices.
// Layout rules ported from the original's allocate (driver 0x1001cf40), see docs/dx11_driver.md.
#pragma once
#include "render.h"
#include "tnl.h"


static inline uint32_t vf_word(const P_VertexFormat* f, int i) { return reinterpret_cast<const uint32_t*>(f)[i]; }

#pragma pack(push, 1)

// The engine's per-texture driver object (P_Map +4). The original's P_D3DMap (0x38 bytes, created inline in
// DRV_createDriverMap 0x10006c60): P_DriverMap with the chosen P_TextureFormat at +4 (e2mfc fills it), then the
// IDirect3DTexture8* at +0x30 and a second surface at +0x34. Ours keeps the D3D11 texture from +0x30 on.
class P_D3D11Map : public P_DriverMap {
public:
    P_D3D11Map() {}
    ~P_D3D11Map() override { tex.release(); }
    uint8_t m_formatArea[0x30 - sizeof(P_DriverMap)];  // rest of the embedded P_TextureFormat: not touched here
    Texture tex;  // +0x30
};
static_assert(sizeof(P_DriverMap) <= 0x30, "P_DriverMap grew past the original P_D3DMap's texture pointer");

class P_D3D11DDIndexBuffer : public P_DDIndexBuffer {
public:
    explicit P_D3D11DDIndexBuffer(P_CPUDriver* cpu) : P_DDIndexBuffer(cpu) {}
    ~P_D3D11DDIndexBuffer() override { destruct(); delete[] m_data; }

    bool isDeviceDependentValidated() const override { return true; }
    void allocate(unsigned int count, P_VertexFormat const*) override {
        delete[] m_data;
        m_data = new uint16_t[count ? count : 1]();
    }
    void reallocateKeep(unsigned int count, unsigned int old, P_VertexFormat const*) override {
        uint16_t* n = new uint16_t[count ? count : 1]();
        if (m_data) memcpy(n, m_data, sizeof(uint16_t) * (old < count ? old : count));
        delete[] m_data;
        m_data = n;
    }
    void deallocate() override { delete[] m_data; m_data = nullptr; }
    void copyFrom(P_Buffer const* src, unsigned int count) override {
        const P_D3D11DDIndexBuffer* s = static_cast<const P_D3D11DDIndexBuffer*>(src);
        if (m_data && s->m_data) memcpy(m_data, s->m_data, sizeof(uint16_t) * count);
    }
protected:
    void internalLock() override {}
    void internalUnlock() override {}
public:
    void setIndex(int i, int v) override { m_data[i] = (uint16_t)v; }
    int getIndex(int i) const override { return m_data[i]; }
    unsigned short* getIndexAddress() const override { return m_data; }

    uint32_t m_d3d = 0;          // +0x2a (the original's IDirect3DIndexBuffer8*)
    uint16_t* m_data = nullptr;  // +0x2e
};

class P_D3D11DDVertexBuffer : public P_DDVertexBuffer {
public:
    explicit P_D3D11DDVertexBuffer(P_CPUDriver* cpu) : P_DDVertexBuffer(cpu) {}
    ~P_D3D11DDVertexBuffer() override { destruct(); delete[] m_data; }

    bool isDeviceDependentValidated() const override { return true; }
    void allocate(unsigned int count, P_VertexFormat const* f) override {
        layout(f);
        delete[] m_data;
        m_data = new uint8_t[(size_t)(count ? count : 1) * m_stride]();
    }
    void reallocateKeep(unsigned int count, unsigned int old, P_VertexFormat const* f) override {
        unsigned oldStride = m_stride;
        layout(f);
        uint8_t* n = new uint8_t[(size_t)(count ? count : 1) * m_stride]();
        if (m_data && oldStride == m_stride) memcpy(n, m_data, (size_t)m_stride * (old < count ? old : count));
        delete[] m_data;
        m_data = n;
    }
    void deallocate() override { delete[] m_data; m_data = nullptr; }
    void copyFrom(P_Buffer const* src, unsigned int count) override {
        const P_D3D11DDVertexBuffer* s = static_cast<const P_D3D11DDVertexBuffer*>(src);
        if (m_data && s->m_data && s->m_stride == m_stride) memcpy(m_data, s->m_data, (size_t)m_stride * count);
    }
protected:
    void internalLock() override {}
    void internalUnlock() override {}
public:
    // ---- element access (original: offset = i * stride + element offset) ----
    void setPosition(int i, M_Vector3Template<float> const& v) override { put(i, 0, &v, 12); }
    void setTransformedPosition(int i, M_Vector4Template<float> const& v) override { put(i, 0, &v, 16); }
    void setVertexNormal(int i, M_Vector3Template<float> const& v) override { put(i, m_offNormal, &v, 12); }
    void setDiffuseRGBA(int i, G_Color const& c) override { put(i, m_offDiffuse, &c, 4); }
    void setSpecularRGBA(int i, G_Color const& c) override { put(i, m_offSpecular, &c, 4); }
    void setDiffuseRGB(int i, M_Vector3Template<float> const& v) override { rgb(i, m_offDiffuse, v); }
    void setSpecularRGB(int i, M_Vector3Template<float> const& v) override { rgb(i, m_offSpecular, v); }
    void setAlpha(int i, float a) override { at8(i, m_offDiffuse)[3] = unit(a); }
    void setFog(int i, float f) override { at8(i, m_offSpecular)[3] = unit(f); }
    void setTextureCoordinate2D(int i, int s, M_Vector2Template<float> const& v) override { put(i, m_offTex[s], &v, 8); }
    void setTextureCoordinate3D(int i, int s, M_Vector3Template<float> const& v) override { put(i, m_offTex[s], &v, 12); }
    void setTextureCoordinate4D(int i, int s, M_Vector4Template<float> const& v) override { put(i, m_offTex[s], &v, 16); }
    void setWeight(int i, int k, float w) override { put(i, m_offWeights + 4 * k, &w, 4); }
    void setMatrixIndex(int i, int k, int m) override { at8(i, m_offMatrix)[k] = (uint8_t)m; }
    void setVSVector1(int i, int k, float& v) override { put(i, m_offVS + 16 * k, &v, 4); }
    void setVSVector2(int i, int k, M_Vector2Template<float> const& v) override { put(i, m_offVS + 16 * k, &v, 8); }
    void setVSVector3(int i, int k, M_Vector3Template<float> const& v) override { put(i, m_offVS + 16 * k, &v, 12); }
    void setVSVector4(int i, int k, M_Vector4Template<float> const& v) override { put(i, m_offVS + 16 * k, &v, 16); }

    M_Vector3Template<float> getPosition(int i) const override { return get<M_Vector3Template<float>>(i, 0); }
    M_Vector4Template<float> getTransformedPosition(int i) const override { return get<M_Vector4Template<float>>(i, 0); }
    M_Vector3Template<float> getVertexNormal(int i) const override { return get<M_Vector3Template<float>>(i, m_offNormal); }
    G_Color getDiffuseRGBA(int i) const override { return get<G_Color>(i, m_offDiffuse); }
    G_Color getSpecularRGBA(int i) const override { return get<G_Color>(i, m_offSpecular); }
    M_Vector3Template<float> getDiffuseRGB(int i) const override { return torgb(get<G_Color>(i, m_offDiffuse)); }
    M_Vector3Template<float> getSpecularRGB(int i) const override { return torgb(get<G_Color>(i, m_offSpecular)); }
    float getAlpha(int i) const override { return get<G_Color>(i, m_offDiffuse).a / 255.f; }
    float getFog(int i) const override { return get<G_Color>(i, m_offSpecular).a / 255.f; }
    M_Vector2Template<float> getTextureCoordinate2D(int i, int s) const override { return get<M_Vector2Template<float>>(i, m_offTex[s]); }
    M_Vector3Template<float> getTextureCoordinate3D(int i, int s) const override { return get<M_Vector3Template<float>>(i, m_offTex[s]); }
    M_Vector4Template<float> getTextureCoordinate4D(int i, int s) const override { return get<M_Vector4Template<float>>(i, m_offTex[s]); }
    float getWeight(int i, int k) const override { return get<float>(i, m_offWeights + 4 * k); }
    int getMatrixIndex(int i, int k) const override { return m_data[(size_t)i * m_stride + m_offMatrix + k]; }
    float getVSVector1(int i, int k) const override { return get<float>(i, m_offVS + 16 * k); }
    M_Vector2Template<float> getVSVector2(int i, int k) const override { return get<M_Vector2Template<float>>(i, m_offVS + 16 * k); }
    M_Vector3Template<float> getVSVector3(int i, int k) const override { return get<M_Vector3Template<float>>(i, m_offVS + 16 * k); }
    M_Vector4Template<float> getVSVector4(int i, int k) const override { return get<M_Vector4Template<float>>(i, m_offVS + 16 * k); }

    int getVertexSize() const override { return m_stride; }
    unsigned char* getVertexAddress() const override { return m_data; }
    unsigned char* getPositionAddress() const override { return m_data; }
    unsigned char* getNormalAddress() const override { return m_data + m_offNormal; }
    unsigned char* getDiffuseAddress() const override { return m_data + m_offDiffuse; }
    unsigned char* getSpecularAddress() const override { return m_data + m_offSpecular; }
    unsigned char* getTextureCoordinateAddress(int s) const override { return m_data + m_offTex[s]; }
    unsigned char* getWeightAddress() const override { return m_data + m_offWeights; }
    unsigned char* getMatrixIndexAddress() const override { return m_data + m_offMatrix; }
    unsigned char* getVSVectorAddress() const override { return m_data + m_offVS; }

    bool transformed() const { return (m_fvf & 0xe) == 4; }  // D3DFVF_XYZRHW
    bool hasDiffuse() const { return (m_fvf & 0x40) != 0; }

    // ---- the original's fields ----
    uint32_t m_d3d = 0;          // +0x2a (the original's IDirect3DVertexBuffer8*)
    uint8_t* m_data = nullptr;   // +0x2e
    uint32_t m_fvf = 0;          // +0x32
    uint16_t m_stride = 0;       // +0x36
    uint8_t m_offNormal = 0, m_offDiffuse = 0, m_offSpecular = 0, m_offWeights = 0, m_offMatrix = 0, m_offVS = 0;  // +0x38..
    uint8_t m_offTex[8] = {};    // +0x3e

private:
    // P_VertexFormat word 0: bit 4 position (bit 27: transformed, XYZRHW), bits 8-10 blend weights, bit 5 normal,
    // bit 6 diffuse, bit 7 specular, bits 0-3 texture coordinate sets, bits 11+2i their size (0 2D, 1 3D, 2 4D).
    // Word 1 bits 1-5 / 6-7: vertex shader vectors (count, type).
    void layout(P_VertexFormat const* f) {
        uint32_t w0 = vf_word(f, 0), w1 = vf_word(f, 1);
        m_fvf = 0;
        m_stride = 0;
        m_offNormal = m_offDiffuse = m_offSpecular = m_offWeights = m_offMatrix = m_offVS = 0;
        memset(m_offTex, 0, sizeof(m_offTex));
        if (w0 & 0x10) {
            if (!(w0 & 0x8000000)) {
                m_stride += 12;
                unsigned b = (w0 >> 8) & 7;
                static const uint32_t fvf[5] = {0x2, 0x1006, 0x1008, 0x100a, 0x100c};
                if (b <= 4) {
                    m_fvf |= fvf[b];
                    if (b) {
                        m_offWeights = (uint8_t)m_stride;
                        m_offMatrix = (uint8_t)(m_stride + 4 * (b - 1));
                        m_stride += (uint16_t)(4 * b);
                    }
                }
                if (w0 & 0x20) {
                    m_offNormal = (uint8_t)m_stride;
                    m_stride += 12;
                    m_fvf |= 0x10;
                }
            } else {
                m_stride += 16;
                m_fvf |= 4;
            }
        }
        if (w0 & 0x40) { m_fvf |= 0x40; m_offDiffuse = (uint8_t)m_stride; m_stride += 4; }
        if (w0 & 0x80) { m_fvf |= 0x80; m_offSpecular = (uint8_t)m_stride; m_stride += 4; }
        unsigned tc = w0 & 0xf;
        m_fvf |= tc << 8;
        for (unsigned i = 0; i < tc && i < 8; ++i) {
            unsigned code = (w0 >> (11 + 2 * i)) & 3;
            m_offTex[i] = (uint8_t)m_stride;
            if (code == 0) m_stride += 8;
            else if (code == 1) { m_fvf |= 1u << (16 + 2 * i); m_stride += 12; }
            else { m_fvf |= 2u << (16 + 2 * i); m_stride += 16; }
        }
        if (w1 & 0x3e) {
            m_fvf = 0;
            m_offVS = (uint8_t)m_stride;
            m_stride += (uint16_t)((((w1 >> 6) & 3) + 1) * ((w1 >> 1) & 0x1f) * 4);
        }
        if (!m_stride) m_stride = 4;
    }
    uint8_t* at8(int i, unsigned off) const { return m_data + (size_t)i * m_stride + off; }
    void put(int i, unsigned off, const void* v, unsigned n) { memcpy(at8(i, off), v, n); }
    template <class T> T get(int i, unsigned off) const { T t; memcpy(&t, at8(i, off), sizeof(T)); return t; }
    static uint8_t unit(float f) { return (uint8_t)(f <= 0 ? 0 : f >= 1 ? 255 : f * 255.f + 0.5f); }
    void rgb(int i, unsigned off, M_Vector3Template<float> const& v) {
        uint8_t* c = at8(i, off);
        c[2] = unit(v.x); c[1] = unit(v.y); c[0] = unit(v.z);
    }
    static M_Vector3Template<float> torgb(G_Color c) {
        M_Vector3Template<float> v;
        v.x = c.r / 255.f; v.y = c.g / 255.f; v.z = c.b / 255.f;
        return v;
    }
};

// The engine's per-material driver object (P_Material::getDeviceMaterial). Same virtual layout as the original
// P_D3DMaterialInfo (driver vtable 0x10063050, 8 slots; ret sizes 4/4/16/32/0/0/4).
//
// e2mfc normalises the material's layers (joining, breaking, appending a fog layer, e2mfc 0x10029160) and hands
// the chain to validate(P_LayerArray*). The original compiled it into D3D8 texture-stage passes (0x10004750 +
// endValidation 0x10003a40); here the chain is kept as is and evaluated by one pixel shader (render.h). What the
// engine reads back is filled like the original: P_MaterialInfo +0x20 pass count, +0x24 the vertex components the
// passes read (0x1000/0x4000 diffuse colour/alpha, 0x2000/0x8000 specular colour/alpha: requestVertices puts a
// diffuse colour in the vertices when +0x24 & 0x5000, a specular one when & 0xa000), +0x28/+0x2c texture
// sources / transforms (kept: they come from the material definition), +0x36 "opaque" (first pass not blended).
class P_D3D11MaterialInfo : public P_DeviceMaterialInfo {
public:
    explicit P_D3D11MaterialInfo(P_MaterialInfo* info) : m_info(info) {}
    ~P_D3D11MaterialInfo() override {}
    // slots 1 and 2 are overloads: MSVC puts them in the vtable in reverse declaration order
    virtual bool validate(int) { return true; }  // 2: the original re-validates one pass against the device
    virtual void validate(P_LayerArray* layers) {  // 1
        const uint32_t* b = *reinterpret_cast<uint32_t**>(reinterpret_cast<uint8_t*>(layers) + 4);  // vector begin
        const uint32_t* e = *reinterpret_cast<uint32_t**>(reinterpret_cast<uint8_t*>(layers) + 8);  // vector end
        unsigned n = (b && e > b) ? (unsigned)(e - b) : 0;
        // The program keeps the layers that do something: a layer after the first with no texture, no diffuse and
        // no specular source (e2mfc's appended fog layer, e.g. 00200000) has no effect in the shader; fog itself is
        // the D3D fog blend (state_for). Only a chain still longer than 4 is cut (and logged).
        unsigned kept = 0;
        for (unsigned i = 0; i < n; ++i) {
            uint32_t w = b[i];
            bool tex = (w & 0x18000) == 0x8000, own = tex || (w & 0x60000) || (w & 0x180000);
            if (i > 0 && !own) continue;
            if (kept == 4) {
                static unsigned big = 0;  // debug: chains that do not fit
                if (big < 20) {
                    ++big;
                    char line[256];
                    int o = snprintf(line, sizeof line, "material with more than 4 working layers (%u):", n);
                    for (unsigned j = 0; j < n && j < 12 && o < (int)sizeof line - 10; ++j) o += snprintf(line + o, sizeof line - o, " %08x", b[j]);
                    logf("%s", line);
                }
                break;
            }
            program.layer[kept++] = w;
        }
        program.count = kept;
        uint8_t* info = reinterpret_cast<uint8_t*>(m_info);
        uint32_t flags = 0;
        for (unsigned i = 0; i < n; ++i) {
            uint32_t w = b[i], mode = w & 0xe00000;
            if ((w & 0x60000) || mode == 0x600000 || mode == 0xa00000) flags |= 0x1000 | 0x4000;
            if (w & 0x180000) flags |= 0x2000;
        }
        if (info[0x34]) flags |= 0x8000;  // fogging: vertex fog lives in the specular alpha
        *reinterpret_cast<uint32_t*>(info + 0x20) = 1;
        *reinterpret_cast<uint32_t*>(info + 0x24) = flags;
        // +0x28 (texture coordinate source per UV set, 3 bits each: P_MaterialInfo::getTextureCoordinateSource) and
        // +0x2c (transformation / projection per set) come from the material definition: left as e2mfc set them.
        info[0x36] = !(info[0x37] && n && (b[0] & 0xe00000) != 0);
        static unsigned logged = 0;  // debug: the first materials in the log
        if (logged < 40) {
            ++logged;
            logf("material: %u layers (%u kept) %08x %08x %08x %08x | blend %d alphatest %d fog %d -> flags %04x", n, kept,
                 n > 0 ? b[0] : 0, n > 1 ? b[1] : 0, n > 2 ? b[2] : 0, n > 3 ? b[3] : 0, info[0x37], info[0x35], info[0x34], flags);
        }
    }
    virtual void endValidation(int, unsigned long* const, unsigned long* const, unsigned long* const) {}  // 3
    virtual void setTexture(int, int, int, int, unsigned long* const, unsigned long* const, unsigned long, int) {}  // 4
    virtual void convertToDeviceDependentFormat() {}  // 5
    virtual void deleteDeviceDependentData() {}       // 6
    virtual void* getD3DPassInfo(int) {               // 7: D3D8 pass data, nothing to give
        STUB_ONCE("getD3DPassInfo");
        static uint8_t none[0x2f8] = {};
        return none;
    }

    Program program;

private:
    P_MaterialInfo* m_info;
};

class P_D3D11OutputPrimitive : public P_OutputPrimitive {
public:
    P_D3D11OutputPrimitive() {}
    ~P_D3D11OutputPrimitive() override {
        recycleVertices();
        recycleClipperVertices();
        recycleIndices();
    }

    // original render 0x10016b30: the D3D pipeline set-up (0x10015ef0, T&L) or the pre-transformed one (0x10015dd0),
    // then the draw: all triangles (0x100170e0 / 0x100174e0) or the depth-sorted list e2mfc passes (0x10016ca0 /
    // 0x100172e0: triangle numbers, bit 31 = a triangle of the clipper vertices)
    void render(class std::rv<int> const* order) override {
        // the material of this primitive: P_PrimitiveInstance +0xc
        P_Material* mat = *reinterpret_cast<P_Material**>(reinterpret_cast<uint8_t*>(&getPrimitiveInstance()) + 0xc);
        const int* ob = nullptr;
        const int* oe = nullptr;
        if (order) {
            ob = *reinterpret_cast<const int* const*>(reinterpret_cast<const uint8_t*>(order) + 4);
            oe = *reinterpret_cast<const int* const*>(reinterpret_cast<const uint8_t*>(order) + 8);
            if (!ob || oe < ob) ob = oe = nullptr;
        }
        if (m_useFFP) {
            renderFFP(mat, order ? ob : nullptr, order ? oe : nullptr, order != nullptr);
            return;
        }
        P_D3D11DDVertexBuffer* vb = static_cast<P_D3D11DDVertexBuffer*>(m_vertices);
        P_D3D11DDIndexBuffer* ib = static_cast<P_D3D11DDIndexBuffer*>(m_indices);
        P_D3D11DDVertexBuffer* cv = static_cast<P_D3D11DDVertexBuffer*>(m_clipper);
        if (order) {
            static std::vector<uint16_t> a, c;
            a.clear();
            c.clear();
            for (const int* p = ob; p != oe; ++p) {
                uint32_t t = (uint32_t)*p;
                if (!(t & 0x80000000u)) {
                    if (ib && ib->m_data && t * 3 + 2 < ib->getUsedCount())
                        a.insert(a.end(), ib->m_data + t * 3, ib->m_data + t * 3 + 3);
                } else {
                    uint32_t v = (t & 0x7fffffffu) * 3;
                    c.push_back((uint16_t)v); c.push_back((uint16_t)(v + 1)); c.push_back((uint16_t)(v + 2));
                }
            }
            if (vb && vb->getUsedCount() && !a.empty()) draw(mat, vb, a.data(), (unsigned)a.size());
            if (cv && cv->getUsedCount() && !c.empty()) draw(mat, cv, c.data(), (unsigned)c.size());
            return;
        }
        if (vb && vb->getUsedCount() && ib && ib->getUsedCount())  // original 0x100170e0: DrawIndexedPrimitive
            draw(mat, vb, ib->m_data, ib->getUsedCount());
        if (cv && cv->getUsedCount())  // clipper vertices: a plain triangle list
            draw(mat, cv, nullptr, 0);
    }
    bool containsData() override {
        if (m_useFFP) return m_ffp.vertices && m_ffp.triangles;
        return (m_vertices && m_vertices->getUsedCount()) || (m_clipper && m_clipper->getUsedCount());
    }
    P_DDIndexBuffer* requestIndices(int count, bool dynamic, bool x) override {
        uint32_t f[2] = {0x8000001, (dynamic ? 0x2000u : 0u) | (x ? 0xc000u : 0u)};  // original 0x10018370
        return static_cast<P_DDIndexBuffer*>(request(m_indices, count, f, true));
    }
    void recycleIndices() override { drop(m_indices); }
    P_DDIndexBuffer* getIndexBuffer() const override { return static_cast<P_DDIndexBuffer*>(m_indices); }
    P_DDVertexBuffer* requestVertices(int count, P_Material const* m, bool dynamic) override {
        uint32_t f[2];
        material_format(m, dynamic, f);
        m_useFFP = false;
        return static_cast<P_DDVertexBuffer*>(request(m_vertices, count, f, false));
    }
    P_DDVertexBuffer* requestVertices(int count, P_VertexFormat const& fmt) override {
        m_useFFP = false;
        return static_cast<P_DDVertexBuffer*>(request(m_vertices, count, reinterpret_cast<const uint32_t*>(&fmt), false));
    }
    P_DDVertexBuffer* requestClipperVertices(int count, P_Material const* m) override {
        uint32_t f[2];
        material_format(m, true, f);
        return static_cast<P_DDVertexBuffer*>(request(m_clipper, count, f, false));
    }
    P_DDVertexBuffer* getVertexBuffer() const override { return static_cast<P_DDVertexBuffer*>(m_vertices); }
    P_DDVertexBuffer* getClipperVertexBuffer() const override { return static_cast<P_DDVertexBuffer*>(m_clipper); }
    // e2mfc's P_OutputPrimitive::recycle (0x10040f70) calls recycleIndices / recycleVertices / recycleClipperVertices
    // after every frame: the T&L source goes with them, else an object whose next process() hands nothing over (a
    // particle system that ran out of particles: the shotgun's muzzle flash) was drawn again from the old data
    void recycleVertices() override {
        drop(m_vertices);
        m_useFFP = false;
        m_ffp = FFPSource();
    }
    void recycleClipperVertices() override { drop(m_clipper); }
    // 0x10015c20 and the queries after it: flag byte +0x22, skinning matrices +0x23
    void setD3DProcessing(bool pipeline, bool software, bool lighting, bool fog, bool texture, bool clip, bool tess,
                          unsigned int skin) override {
        uint8_t f = 1;
        if (pipeline) f = 0x41;
        if (software) f |= 0x80;
        if (lighting) f |= 2;
        if (fog) f |= 4;
        if (texture) f |= 8;
        if (clip) f |= 0x10;
        if (tess) f |= 0x20;
        m_flags[2] = f;
        m_extra = skin;
    }
    bool usesD3DPipeline() const override { return (m_flags[2] >> 6) & 1; }
    bool usesD3DLighting() const override { return (m_flags[2] >> 1) & 1; }
    bool usesD3DFogging() const override { return (m_flags[2] >> 2) & 1; }
    bool usesD3DTexturePipeline() const override { return (m_flags[2] >> 3) & 1; }
    bool usesD3DClipping() const override { return (m_flags[2] >> 4) & 1; }
    bool usesD3DTesselation() const override { return (m_flags[2] >> 5) & 1; }
    bool usesD3DSoftwareProcessing() const override { return (m_flags[2] >> 7) & 1; }
    unsigned int getD3DSkinningMatrices() const override { return m_extra; }

    // ---- the original's fields (P_OutputPrimitive is 0x14 bytes) ----
    P_Buffer* m_vertices = nullptr;  // +0x14
    P_Buffer* m_clipper = nullptr;   // +0x18
    P_Buffer* m_indices = nullptr;   // +0x1c
    uint8_t m_flags[3] = {};         // +0x20..0x22
    uint32_t m_extra = 0;            // +0x23

    // ---- ours: the T&L path ----
    bool m_useFFP = false;
    FFPSource m_ffp;
    std::vector<FFPVertex> m_ownVertices;  // particles: built in process, drawn in render
    std::vector<uint16_t> m_ownIndices;
    void setFFP(const FFPSource& s) { m_ffp = s; m_useFFP = true; }
    void renderFFP(P_Material* mat, const int* ob, const int* oe, bool sorted);  // tnl_render.h

    static Renderer::State state_for_public(P_Material* mat) { return state_for(mat); }

private:
    static P_CPUDriver* cpu();

    // the original's material -> vertex format (0x10018140): transformed position + colours + texture sets
    static void material_format(P_Material const* m, bool dynamic, uint32_t f[2]) {
        P_Material* mm = const_cast<P_Material*>(m);
        uint32_t fmt = 0x8000010;
        P_MaterialInfo* info = mm->getInfoBlock();
        uint32_t lighting = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(info) + 0x24);
        if (lighting & 0x5000) fmt |= 0x40;
        if (lighting & 0xa000) fmt |= 0x80;
        int n = mm->getPipelineTextureCoordinateCount();
        fmt = (fmt & ~0xfu) | (uint32_t)n;
        P_MaterialInfo* mi = *reinterpret_cast<P_MaterialInfo**>(reinterpret_cast<uint8_t*>(mm) + 4);
        for (int i = 0; i < n; ++i) {
            int src = (int)mi->getTextureCoordinateSource(i);
            unsigned sh = 11 + 2 * i;
            if (src == 1) fmt &= ~(3u << sh);
            else if (src >= 2 && src <= 5) {
                fmt &= ~(3u << sh);
                if (!mi->usesTextureProjection(i)) fmt |= 1u << sh;
            }
        }
        f[0] = fmt;
        f[1] = (dynamic ? 0x2000u : 0u) | 1u;
    }

    P_Buffer* request(P_Buffer*& slot, int count, const uint32_t* fmt, bool index) {
        if (slot) {
            const uint32_t* have = reinterpret_cast<const uint32_t*>(reinterpret_cast<uint8_t*>(slot) + 0xc);  // P_Buffer +0xc format
            if ((unsigned)count <= slot->getMaximumCount() && have[0] == fmt[0] && have[1] == fmt[1]) return slot;
            drop(slot);
        }
        P_Buffer* b = index ? static_cast<P_Buffer*>(new P_D3D11DDIndexBuffer(cpu()))
                            : static_cast<P_Buffer*>(new P_D3D11DDVertexBuffer(cpu()));
        b->construct(count, *reinterpret_cast<const P_VertexFormat*>(fmt));
        slot = b;
        return b;
    }
    static void drop(P_Buffer*& b) {
        if (b) { delete b; b = nullptr; }
    }

    // The draw state from the material (original setupPass 0x100175c0): its layer chain, one texture per texture
    // layer (P_Material::getTexture(layer & 7)), frame-buffer blending from the first layer when the material
    // blends (P_MaterialInfo +0x37), depth mode, alpha test (+0x35) against getAlphaReference.
    static Renderer::State state_for(P_Material* mat) {
        Renderer::State st;
        if (!mat) return st;
        P_D3D11MaterialInfo* dmi = static_cast<P_D3D11MaterialInfo*>(mat->getDeviceMaterial());
        if (dmi) st.program = dmi->program;
        unsigned slot = 0;
        for (unsigned i = 0; i < st.program.count && slot < 4; ++i) {
            uint32_t w = st.program.layer[i];
            if ((w & 0x18000) != 0x8000) continue;
            P_Map* map = mat->getTexture(w & 7);
            P_D3D11Map* dm = map ? *reinterpret_cast<P_D3D11Map**>(reinterpret_cast<uint8_t*>(map) + 4) : nullptr;
            st.filter[slot] = (uint8_t)((w >> 24) & 7);
            st.clamp[slot] = (w & 0x20000000) != 0 && clamp_supported();
            if (map) st.lodBias[slot] = *reinterpret_cast<const float*>(reinterpret_cast<const uint8_t*>(map) + 0xa8);
            if (!st.filter[slot]) STUB_ONCE("texture layer without a filter mode (left to the driver's default sampler)");
            st.tex[slot++] = dm ? dm->tex.srv : nullptr;
        }
        const uint8_t* info = reinterpret_cast<const uint8_t*>(mat->getInfoBlock());
        if (info[0x37] && st.program.count) {
            switch (st.program.layer[0] & 0xe00000) {
            case 0x200000: st.blend = Renderer::BLEND_ADD; break;
            case 0x400000: st.blend = Renderer::BLEND_MUL; break;
            case 0x600000: case 0x800000: case 0xa00000: st.blend = Renderer::BLEND_ALPHA; break;
            default: break;
            }
        }
        st.depthMode = (int)mat->getDepthBufferMode() & 3;
        st.alphaTest = info[0x35] != 0;
        st.alphaRef = mat->getAlphaReference() / 255.f;
        // fog (setupPass end): when the material fogs and runtime fog is on. The original's passes choose the fog
        // colour: black for an additive pass, white for a multiplicative one, else the material's fog colour.
        typedef bool(__fastcall * rfe_t)();
        static rfe_t rfe = (rfe_t)GetProcAddress(GetModuleHandleA("e2mfc.dll"), "?getRuntimeFogEnable@P_Material@@SI_NXZ");
        if (info[0x34] && (!rfe || rfe())) {
            st.fog = true;
            if (st.blend == Renderer::BLEND_ADD) st.fogColor = 0;
            else if (st.blend == Renderer::BLEND_MUL) st.fogColor = 0xffffffffu;
            else {
                const float* fc = reinterpret_cast<const float*>(&mat->getFogColor());
                auto u = [](float v) { return (uint32_t)(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5f); };
                st.fogColor = 0xff000000u | (u(fc[0]) << 16) | (u(fc[1]) << 8) | u(fc[2]);
            }
        }
        return st;
    }
    // caps +0x7e (TextureAddressCaps CLAMP) of the initialised driver: the original falls back to WRAP without it
    static bool clamp_supported() {
        static void** init = (void**)GetProcAddress(GetModuleHandleA("e2mfc.dll"), "?m_initializedDriver@P_Driver@@0PAV1@A");
        P_Driver* d = init ? static_cast<P_Driver*>(*init) : nullptr;
        const uint8_t* caps = d ? reinterpret_cast<const uint8_t*>(d->getDriverCaps()) : nullptr;
        return caps && caps[0x7e];
    }
    int cull_mode() const { return *reinterpret_cast<const int*>(reinterpret_cast<const uint8_t*>(this) + 0xc); }
    void draw(P_Material* mat, P_D3D11DDVertexBuffer* vb, const uint16_t* idx, unsigned ni) {
        unsigned nv = vb->getUsedCount();
        if (!vb->transformed()) {
            STUB_ONCE("render: untransformed vertices (needs the T&L path)");
            return;
        }
        static std::vector<Renderer::Vertex> tmp;
        tmp.resize(nv);
        for (unsigned i = 0; i < nv; ++i) {
            const uint8_t* p = vb->m_data + (size_t)i * vb->m_stride;
            memcpy(&tmp[i], p, 16);
            tmp[i].color = vb->hasDiffuse() ? *reinterpret_cast<const uint32_t*>(p + vb->m_offDiffuse) : 0xffffffffu;
            tmp[i].specular = (vb->m_fvf & 0x80) ? *reinterpret_cast<const uint32_t*>(p + vb->m_offSpecular) : 0u;
            unsigned sets = (vb->m_fvf >> 8) & 0xf;
            for (unsigned s = 0; s < 4; ++s) {
                if (s < sets) memcpy(tmp[i].uv[s], p + vb->m_offTex[s], 8);
                else tmp[i].uv[s][0] = tmp[i].uv[s][1] = 0;
            }
            if (g_render.wire) {
                static const uint32_t pal[8] = {0xffff4040, 0xff40ff40, 0xff4040ff, 0xffffff40, 0xffff40ff, 0xff40ffff, 0xffffa040, 0xffa0a0a0};
                tmp[i].color = pal[g_render.draws % 8];
            }
        }
        static unsigned dumped = 0;  // debug: the first draws in the log
        if (dumped < 12) {
            ++dumped;
            logf("draw: %u vertices, %u indices, fvf 0x%x stride %u diffuse@%u", nv, ni, vb->m_fvf, vb->m_stride, vb->m_offDiffuse);
            for (unsigned i = 0; i < nv && i < 4; ++i)
                logf("   v%u: %.2f %.2f %.4f rhw %.4f color %08x", i, tmp[i].x, tmp[i].y, tmp[i].z, tmp[i].rhw, tmp[i].color);
            if (idx) logf("   idx: %u %u %u %u %u %u", idx[0], ni > 1 ? idx[1] : 0, ni > 2 ? idx[2] : 0, ni > 3 ? idx[3] : 0, ni > 4 ? idx[4] : 0, ni > 5 ? idx[5] : 0);
        }
        Renderer::State st = state_for(mat);
        st.cull = cull_mode();
        if (!(vb->m_fvf & 0x80)) st.fog = false;  // no specular: no per-vertex fog factor to blend with
        static unsigned sdumped = 0;  // debug: the state of the first draws
        if (sdumped < 30) {
            ++sdumped;
            logf("state: mat %p dmi %p layers %u [%08x %08x] tex %p %p blend %d depth %d at %d | v0 color %08x spec %08x uv %.3f %.3f",
                 (void*)mat, mat ? (void*)mat->getDeviceMaterial() : nullptr, st.program.count, st.program.layer[0],
                 st.program.layer[1], (void*)st.tex[0], (void*)st.tex[1], (int)st.blend, st.depthMode, (int)st.alphaTest,
                 tmp[0].color, tmp[0].specular, tmp[0].uv[0][0], tmp[0].uv[0][1]);
            logf("       fvf %x stride %u tex0@%u uv: %.3f,%.3f %.3f,%.3f %.3f,%.3f %.3f,%.3f", vb->m_fvf, vb->m_stride, vb->m_offTex[0],
                 tmp[0].uv[0][0], tmp[0].uv[0][1], nv > 1 ? tmp[1].uv[0][0] : 0, nv > 1 ? tmp[1].uv[0][1] : 0,
                 nv > 2 ? tmp[2].uv[0][0] : 0, nv > 2 ? tmp[2].uv[0][1] : 0, nv > 3 ? tmp[3].uv[0][0] : 0, nv > 3 ? tmp[3].uv[0][1] : 0);
        }
        g_render.draw(tmp.data(), nv, idx, ni, st);
    }
};

#pragma pack(pop)

static_assert(sizeof(P_D3D11DDVertexBuffer) - sizeof(P_DDVertexBuffer) >= 0x46 - 0x2a, "vertex buffer fields");
