// D3D11 side of the driver: the device objects and one draw path for the engine's output primitives.
// MILESTONE 4: pre-transformed (XYZRHW) vertices and the material layer chain evaluated in one pixel shader.
#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdint>
#include <cstring>
#include <vector>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <cmath>

#pragma comment(lib, "d3dcompiler.lib")

void logf(const char* fmt, ...);

// One line the first time a not-yet-implemented entry point runs (they can be called every frame).
#define STUB_ONCE(name)                                       \
    do {                                                      \
        static bool seen_ = false;                            \
        if (!seen_) { seen_ = true; logf("stub: %s", name); } \
    } while (0)


// The engine's small math and colour types, laid out as e2mfc uses them (P_D3DDDVertexBuffer::setPosition copies
// 3 floats, setTextureCoordinate2D 2, setDiffuseRGBA one dword). They need a user constructor: e2mfc returns them
// by value through a hidden pointer (getPosition pops 8 bytes = index + pointer), which MSVC only does for non-POD.
template <class T> class M_Vector2Template { public: M_Vector2Template() {} T x, y; };
template <class T> class M_Vector3Template { public: M_Vector3Template() {} T x, y, z; };
template <class T> class M_Vector4Template { public: M_Vector4Template() {} T x, y, z, w; };
class G_Color { public: G_Color() {} uint8_t b, g, r, a; };  // a D3DCOLOR in memory order
class G_FColor { public: G_FColor() : r(0), g(0), b(0), a(0) {} float r, g, b, a; };  // e2mfc setDiffuseColor(r,g,b)

// What one draw needs from its material: the layer chain the driver got in validate(P_LayerArray*) and the
// material's render states (setupPass, original 0x100175c0).
struct Program {
    // P_LayerArray words (P_LayerArray::verbose 0x10022150, P_Material::addTextureLayer 0x100248e0):
    //   bits 0-2 texture index, 3-5 UV set, 0x8000 texture layer, 0x60000 diffuse (COPY/MUL/ADD),
    //   0x180000 specular (COPY/ADD), 0xe00000 blending (COPY/ADD/MUL/VERTEX_ALPHA/TEXTURE_ALPHA/
    //   VERTEX_AND_TEXTURE_ALPHA), 0x7000000 filter.
    unsigned count = 0;
    uint32_t layer[4] = {};
};

// The fixed-function vertex pipeline of D3D8 as the original driver used it (HW T&L path: world / view /
// projection, indexed vertex blending, lights, material colour sources, vertex fog, texture coordinate generation
// and texture transforms; the original's setup is P_D3DOutputPrimitive 0x10015ef0 + setupPass 0x100175c0).
// FFPVertex is the vertex every mesh is converted to for the GPU; FFPConst mirrors cbuffer T of the shader.
struct FFPVertex {
    float pos[3];
    float weight[3];     // explicit blend weights (matrices - 1 of them; the last weight is 1 - their sum)
    uint8_t index[4];    // blend matrix indices
    float normal[3];
    uint32_t diffuse;    // D3DCOLOR
    uint32_t specular;   // D3DCOLOR, alpha = vertex fog
    float uv[4][4];      // texture coordinate sets 0..3 (missing components 0)
};
static_assert(sizeof(FFPVertex) == 112, "FFP vertex");

struct FFPLight {  // D3DLIGHT8, in camera space
    float diffuse[4], specular[4], ambient[4];
    float pos[3];
    uint32_t type;  // 1 point, 2 spot, 3 directional
    float dir[3];
    float range;
    float att[3];
    float falloff;
    float cosTheta, cosPhi, pad[2];  // cos(theta / 2), cos(phi / 2)
};
static_assert(sizeof(FFPLight) == 112, "FFP light");

struct FFPConst {
    float proj[16];
    float matDiffuse[4], matAmbient[4], matSpecular[4], matEmissive[4];
    float globalAmbient[4];
    float power;
    uint32_t lightCount;
    uint32_t flags;       // 1 lighting, 2 vertex has diffuse, 4 vertex has specular, 8 COLORVERTEX
    uint32_t blendCount;  // 0: world matrix 0 only; n: indexed blending of n matrices
    uint32_t src[4];      // material colour sources diffuse, specular, ambient, emissive: 0 material, 1 colour 1, 2 colour 2
    float fog[4];         // start, end, density, mode (0 none: vertex specular alpha, 1 exp, 2 exp2, 3 linear)
    uint32_t tci[4];      // per texture slot: UV set (bits 0-2) | generation (bits 16-17: 1 normal, 2 position, 3 reflection)
    uint32_t ttf[4];      // per slot: transform count (bits 0-2, 0 none) | 0x100 projected | source size (bits 4-6)
    float texm[4][16];
    FFPLight light[8];
    float clip[8][4];     // user clip planes in camera space (D3DRS_CLIPPLANEENABLE): kept where dot(P, plane) >= 0
    uint32_t clipCount;
    float edgeX;          // OPTIONAL widescreen: overlay vertices at |x/w| >= edgeX go to the screen edge (0 = off)
    uint32_t pad2[2];
};

struct Renderer {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    unsigned width = 0, height = 0;  // render target size the XYZRHW coordinates refer to
    // OPTIONAL enhancements (e2_d3d11.ini [Graphics], not in the original; defaults = the original's look)
    float scale = 1;         // RenderScale: the frame is drawn at width x scale (supersampling); viewports scale
    unsigned anisotropy = 1; // Anisotropy: max anisotropy for the linear-filtered texture modes
    bool a2c = false;        // AlphaToCoverage (only with multisampling): alpha-tested opaque materials
    ID3D11RenderTargetView* rtv = nullptr;  // owned by the driver (swap chain back buffer)
    ID3D11DepthStencilView* dsv = nullptr;
    D3D11_VIEWPORT viewport = {};    // DRV_setViewport (the camera's), for the T&L path

    struct Vertex { float x, y, z, rhw; uint32_t color, specular; float uv[4][2]; };

    enum Blend { BLEND_NONE = 0, BLEND_ADD = 1, BLEND_MUL = 2, BLEND_ALPHA = 3 };
    struct State {
        Program program;
        ID3D11ShaderResourceView* tex[4] = {};  // one per texture layer, in layer order
        uint8_t filter[4] = {6, 6, 6, 6};       // per texture slot: the layer's FILTER_MODE (bits 0x7000000 >> 24)
        float lodBias[4] = {};                  // per texture slot: D3DTSS_MIPMAPLODBIAS (the map's P_Map +0xa8)
        bool clamp[4] = {};                     // per texture slot: layer bit 0x20000000 -> ADDRESSU/V/W CLAMP
        Blend blend = BLEND_NONE;
        int depthMode = 3;       // P_Material::getDepthBufferMode: 0 always/no write, 1 test, 2 always/write, 3 test/write
        bool alphaTest = false;  // P_MaterialInfo +0x35
        float alphaRef = 0;      // P_Material::getAlphaReference / 255
        int cull = 0;            // P_OutputPrimitive +0xc: 0 none, 1 D3DCULL_CCW, 2 D3DCULL_CW
        bool fog = false;        // D3DRS_FOGENABLE: fog factor in the specular alpha
        uint32_t fogColor = 0;   // D3DRS_FOGCOLOR
    };

    bool ready() { return dev && ctx && (m_vs || init()); }

    // debug: E2_D3D11_DEBUG=wire draws triangle edges, one colour per draw, to check geometry without textures
    bool wire = false;

    // vertices: XYZRHW + colours + 4 UV sets; indices: 16-bit triangle list (nullptr = non-indexed list)
    // diagnostics (widescreen study): per-frame draw counts by kind, reset by the driver at present
    struct FrameStats {
        unsigned ffp = 0;        // T&L draws (3D)
        unsigned rhwFlat = 0;    // XYZRHW draws with every vertex at rhw 1 and z 0 or 1 (flat screen 2D)
        unsigned rhwDepth = 0;   // XYZRHW draws with depth / perspective (software-transformed 3D)
        unsigned partialClears = 0;  // rectangle clears smaller than the screen (cinema bars, split views)
        float minX = 1e9f, maxX = -1e9f;  // horizontal extent of the flat 2D draws (screen pixels)
        struct Cam {
            const void* cam;
            float p0, p5, p11, vpX, vpY, vpW, vpH;
            unsigned draws;
        } cams[6];
        unsigned ncams = 0;
        RECT clears[4] = {};
    } frameStats;
    // OPTIONAL photo mode: with hideOverlays the HUD / text / menu scenes are not drawn. They are the scenes drawn
    // with the overlay camera, whose FOV is always 75 degrees (1.3090 rad; seen for the HUD, the tutorial text and
    // the menus), while the level's camera has its own. The scene with the most draws (the level) is never hidden.
    // (A first rule, "only the scene with the most draws", hid level parts that come in a second scene.)
    bool hideOverlays = false;
    const void* mainScene = nullptr;
    struct SceneCount { const void* s; unsigned n; } sceneCounts[8] = {};
    unsigned nScenes = 0;
    bool scene_allowed(const void* s, const uint8_t* cam) {
        unsigned i = 0;
        while (i < nScenes && sceneCounts[i].s != s) ++i;
        if (i < nScenes) sceneCounts[i].n++;
        else if (nScenes < 8) sceneCounts[nScenes++] = {s, 1};
        if (!hideOverlays || s == mainScene || !cam) return true;
        return !is_overlay_camera(cam);
    }
    // the overlay camera (HUD, texts, menus, fades): FOV 75 degrees
    static bool is_overlay_camera(const uint8_t* cam) {
        return cam && fabsf(*reinterpret_cast<const float*>(cam + 0x110) - 1.3089969f) < 0.002f;
    }
    float wideK = 1.f;  // OPTIONAL widescreen: the current horizontal factor (full-screen overlays are widened by it)
    // OPTIONAL effects: called once per frame at the first overlay draw (the 3D scene is complete then)
    void (*beforeOverlays)(void*) = nullptr;
    void* beforeOverlaysCtx = nullptr;
    bool overlaysStarted = false;
    void before_overlays() {
        if (overlaysStarted) return;
        overlaysStarted = true;
        if (beforeOverlays) beforeOverlays(beforeOverlaysCtx);
    }
    bool overlayLog = false;  // debug: e2_d3d11.ini [Debug] OverlayLog=1
    // photo mode's free camera: the projection of the level's last full-screen view (kept up to date outside photo
    // mode), used for every draw while the culling is widened; full-screen viewport; no rectangle clears (portal
    // sub-views)
    float lastFullProj[16] = {}, photoProj[16] = {};
    bool haveFullProj = false, freeView = false;
    void note_proj(const void* s, float* proj) {
        if (freeView) {
            if (haveFullProj) memcpy(proj, photoProj, sizeof photoProj);
            return;
        }
        if (s == mainScene && viewport.TopLeftX == 0 && viewport.TopLeftY == 0 && viewport.Width >= width &&
            viewport.Height >= height)
            memcpy(lastFullProj, proj, sizeof lastFullProj), haveFullProj = true;
    }
    // debug ([Debug] DrawLog=1, 2026-12-02: bullets in flight vanish under the game's pause): what reached the driver
    // this frame, by kind; the driver logs it around a change of the pause flag
    struct DrawStats {
        unsigned ffpMain = 0, ffpSkinned = 0, ffpSorted = 0, ffpOther = 0, ffpVerts = 0;  // T&L draws (main scene / other)
        unsigned particleCalls = 0, particles = 0, lineCalls = 0, xformDraws = 0;
        char particleList[200] = {};  // "object:count " of the first particle systems
    } dstats;
    bool drawLog = false;
    // OPTIONAL per-pixel lighting ([Graphics] PerPixelLighting, user 2026-12-04): the T&L draws' D3D8 lights computed
    // again at each pixel (renderFFP sets FFPConst flag 0x10000)
    bool perPixelLighting = false;
    // ---- photo mode shutter speed (2026-12-05, user): the history of every T&L object of the main scene ----
    // While playing, each object's world matrix (P_VirtualObject object-to-world, 4x3) and bone matrices are kept
    // with the game time (real time x game speed: bullet time stretches it), one pose per 2 ms of game time at most,
    // only when they change (a still object keeps one pose). In photo mode (game paused) the driver asks pose_at for
    // a past instant: the object is drawn there, or not at all if it did not exist yet (spawned or jumped since).
    // measured (2026-12-05, a debug log since removed): 25-90 objects, up to 77 moving, 1-6 characters of 28 bones: ~2-10 KB a frame.
    // Jumps are not movement: the whole scene moved 46.4 units in one frame at a level start, single objects 10-45
    // units (re-used ones): such a step cuts the history (the object did not exist before).
    struct Pose {
        double t = 0;
        float w[12] = {};
        std::vector<float> bones;  // nb x 12
    };
    struct Track {
        std::vector<Pose> ring;  // up to kPoses, oldest at head once full
        unsigned head = 0, seen = 0;
        double since = 0, lastTime = 0;  // the history starts at since; lastTime: when last drawn
        float speed = -1;                // units per second of game time at the last move, -1 = not moved yet
        // born at since (hidden before it): a jump cut, or an unskinned object already moving when first drawn (bullets,
        // shells). Anything else only came into view (camera turned, room culled): drawn at its first pose before since
        bool spawned = false;
        // drawn with another world matrix in the same frame: one P_VirtualObject standing for several things (its
        // history would mix them: every copy drawn where another one was). Never posed
        bool shared = false;
        size_t count() const { return ring.size(); }
        Pose& at(size_t i) { return ring[(head + i) % ring.size()]; }
        Pose& newest() { return at(ring.size() - 1); }
    };
    static constexpr size_t kPoses = 1024;
    std::unordered_map<const void*, Track> tracks;
    bool recordPoses = false;   // photo mode and its effects on, not in photo mode
    double gameTime = 0;        // seconds of game time (the driver advances it at each present)
    double shutterAt = -1;      // photo mode shutter: the instant the objects are drawn at this frame (< 0: as they are)
    static bool same_pose(const Pose& p, const float* w, const float* const* bones, unsigned nb) {
        if (memcmp(p.w, w, 48) || p.bones.size() != nb * 12) return false;
        for (unsigned i = 0; i < nb; ++i)
            if (memcmp(&p.bones[i * 12], bones[i], 48)) return false;
        return true;
    }
    static void set_pose(Pose& p, double t, const float* w, const float* const* bones, unsigned nb) {
        p.t = t;
        memcpy(p.w, w, 48);
        p.bones.resize(nb * 12);
        for (unsigned i = 0; i < nb; ++i) memcpy(&p.bones[i * 12], bones[i], 48);
    }
    static void push(Track& tr, double t, const float* w, const float* const* bones, unsigned nb) {
        if (tr.ring.size() < kPoses) tr.ring.emplace_back();
        else tr.head = (tr.head + 1) % kPoses;
        set_pose(tr.newest(), t, w, bones, nb);
    }
    void record_pose(const void* vo, const float* w, const float* const* bones, unsigned nb) {
        Track& tr = tracks[vo];
        if (tr.seen == frameNo && !tr.ring.empty()) {  // its other primitives, or another thing drawn with it
            if (!tr.shared && memcmp(tr.newest().w, w, 48)) tr.shared = true;
            return;
        }
        // game time, not frames: photo mode (no recording, the game time stopped) must not age the histories
        bool known = !tr.ring.empty() && gameTime - tr.lastTime < 2.0;
        tr.seen = frameNo;
        if (!known) {  // new (or not drawn for long): its history starts now
            tr.ring.clear(), tr.head = 0, tr.speed = -1, tr.spawned = false;
            push(tr, gameTime, w, bones, nb);
            tr.since = tr.lastTime = gameTime;
            return;
        }
        Pose& last = tr.newest();
        if (same_pose(last, w, bones, nb)) {
            tr.lastTime = gameTime;
            return;
        }
        float d[3] = {w[9] - last.w[9], w[10] - last.w[10], w[11] - last.w[11]};
        float step = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        double dt = gameTime - tr.lastTime;
        float v = dt > 1e-6 ? (float)(step / dt) : (step > 0 ? 1e9f : 0);
        // a jump: a long step much faster than the object went so far (a first move: only its length tells)
        bool jump = tr.speed < 0 ? step > 5 : step > 1 && v > tr.speed * 4 + 5;
        if (jump) {
            tr.ring.clear(), tr.head = 0, tr.speed = -1, tr.spawned = true;
            push(tr, gameTime, w, bones, nb);
            tr.since = tr.lastTime = gameTime;
            return;
        }
        if (tr.speed < 0 && !nb && gameTime - tr.since < 0.05) tr.spawned = true;  // moving from its first frame
        if (step > 1e-5f && dt > 1e-6) tr.speed = v;
        // still until the last frame: that pose held until then (else the move would be spread over the still time)
        bool held = false;
        if (tr.lastTime > last.t + 1e-9) {
            Pose h = last;
            push(tr, tr.lastTime, h.w, nullptr, 0);
            tr.newest().bones = h.bones;
            held = true;
        }
        if (!held && tr.count() > 1 && gameTime - tr.at(tr.count() - 2).t < 0.002)  // 2 ms: the newest is replaced
            set_pose(tr.newest(), gameTime, w, bones, nb);
        else
            push(tr, gameTime, w, bones, nb);
        tr.lastTime = gameTime;
    }
    // 4x3 row-vector matrices (rotation rows 0..8, translation 9..11): r = a then b
    static void mul43r(const float* a, const float* b, float* r) {
        float t[12];
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 3; ++j)
                t[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j] + (i == 3 ? b[9 + j] : 0);
        memcpy(r, t, sizeof t);
    }
    static bool inv43(const float* m, float* r) {
        float c0 = m[4] * m[8] - m[5] * m[7], c1 = m[5] * m[6] - m[3] * m[8], c2 = m[3] * m[7] - m[4] * m[6];
        float det = m[0] * c0 + m[1] * c1 + m[2] * c2;
        if (fabsf(det) < 1e-12f) return false;
        float k = 1 / det;
        r[0] = c0 * k, r[1] = (m[2] * m[7] - m[1] * m[8]) * k, r[2] = (m[1] * m[5] - m[2] * m[4]) * k;
        r[3] = c1 * k, r[4] = (m[0] * m[8] - m[2] * m[6]) * k, r[5] = (m[2] * m[3] - m[0] * m[5]) * k;
        r[6] = c2 * k, r[7] = (m[1] * m[6] - m[0] * m[7]) * k, r[8] = (m[0] * m[4] - m[1] * m[3]) * k;
        for (int j = 0; j < 3; ++j) r[9 + j] = -(m[9] * r[j] + m[10] * r[3 + j] + m[11] * r[6 + j]);
        return true;
    }
    // the object's pose at shutterAt: 1 = w / bones written, 0 = draw it as it is, -1 = it did not exist then
    // cur: its world matrix now. The game is paused in photo mode, yet an object's matrix may differ from the last
    // one recorded (2026-12-05 retests): the engine moves the world's origin with the camera (all objects 33 units
    // once the fly camera went through a portal: the shutter did nothing there; before, the old places were drawn:
    // ghost walls), and an object carried by another one (Max's gun) is placed again. The history is then carried
    // over to where the object is now: past x newest^-1 x now
    int pose_at(const void* vo, const float* cur, float* w, std::vector<float>& bones) {
        auto it = tracks.find(vo);
        if (it == tracks.end() || it->second.ring.empty()) return 0;
        Track& tr = it->second;
        if (tr.shared) return 0;
        float carry[12];
        bool carried = false;
        {
            // not bit for bit (the game recomputes them): rotation within 1e-3, place within 1 cm
            const float* n = tr.newest().w;
            float d[3] = {cur[9] - n[9], cur[10] - n[10], cur[11] - n[11]};
            float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            bool live = dist > 0.01f;
            for (int i = 0; i < 9 && !live; ++i) live = fabsf(cur[i] - n[i]) > 1e-3f;
            if (live) {
                float ni[12];
                if (!inv43(n, ni)) return 0;
                mul43r(ni, cur, carry);
                carried = true;
            }
        }
        double t = shutterAt;
        if (t < tr.since - 1e-6) {
            // 2026-12-05 test: rooms and pillars that came into view while the camera turned were hidden in the
            // older pictures and showed see-through, cut at the portal edges
            if (tr.spawned) return -1;
            t = tr.since;
        }
        size_t n = tr.count();
        if (n == 1 || t >= tr.newest().t) return 0;
        size_t lo = 0, hi = n - 1;  // at(lo).t <= t < at(hi).t
        if (t <= tr.at(0).t) hi = 1, t = tr.at(0).t;
        while (hi - lo > 1) {
            size_t mid = (lo + hi) / 2;
            (tr.at(mid).t <= t ? lo : hi) = mid;
        }
        const Pose &a = tr.at(lo), &b = tr.at(hi);
        float f = b.t > a.t ? (float)((t - a.t) / (b.t - a.t)) : 1.f;
        for (int i = 0; i < 12; ++i) w[i] = a.w[i] + (b.w[i] - a.w[i]) * f;  // small steps: matrices interpolate well
        if (a.bones.size() == b.bones.size()) {
            bones.resize(a.bones.size());
            for (size_t i = 0; i < bones.size(); ++i) bones[i] = a.bones[i] + (b.bones[i] - a.bones[i]) * f;
        } else
            bones = f < 0.5f ? a.bones : b.bones;
        if (carried) mul43r(w, carry, w);
        return 1;
    }
    // objects not drawn for 10 s of game time (levels change, bullets end). Not in photo mode: its game time is
    // stopped (2026-12-05 test: the histories were dropped by frame count while the player tried the shutter values)
    void forget_old_tracks() {
        for (auto it = tracks.begin(); it != tracks.end();)
            it = gameTime - it->second.lastTime > 10 ? tracks.erase(it) : std::next(it);
    }
    // the shutter following Max, a panning shot (user, 2026-12-05: "the camera turns to follow him"): the camera stays
    // where it is and each picture's view is turned (panR, row-vector 3x3, applied after the view) so that Max at
    // shutterAt stands where he stands now; he stays sharp and the scene streaks. (Before: the whole scene moved with
    // him, a tracking shot.)
    float panR[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    bool panOn = false;
    // which object is Max: the skinned main-scene object nearest to his character's place (X_Character +0x72), and
    // his matrix as drawn this frame
    float playerPos[3] = {};
    bool playerKnown = false;
    const void* charBest = nullptr;
    float charBestDist = 1e30f;
    const void* maxVo = nullptr;
    float maxCur[12] = {};
    std::vector<float> maxCurBones;  // nb x 12, his bones now (object space)
    unsigned maxCurFrame = ~0u;
    // where the body is: the mean of the bones' places in the world (2026-12-05 test: the object's own place, on a
    // dive, is not where the body goes, and Max came out blurred)
    static void body_centre(const float* w, const float* bones, size_t nb, float* c) {
        float s[3] = {};
        for (size_t i = 0; i < nb; ++i)
            for (int j = 0; j < 3; ++j) s[j] += bones[i * 12 + 9] * w[j] + bones[i * 12 + 10] * w[3 + j] + bones[i * 12 + 11] * w[6 + j];
        for (int j = 0; j < 3; ++j) c[j] = (nb ? s[j] / nb : 0) + w[9 + j];
    }
    void note_character(const void* vo, const float* w, const float* const* bb, unsigned nb) {
        if (vo == maxVo) {
            memcpy(maxCur, w, sizeof maxCur), maxCurFrame = frameNo;
            maxCurBones.resize(nb * 12);
            for (unsigned i = 0; i < nb; ++i) memcpy(&maxCurBones[i * 12], bb[i], 48);
        }
        if (!playerKnown) return;
        float d[3] = {w[9] - playerPos[0], w[10] - playerPos[1], w[11] - playerPos[2]};
        float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (dist < charBestDist) charBestDist = dist, charBest = vo;
    }

    void note_particles(const void* vo, int n) {
        if (!drawLog) return;
        ++dstats.particleCalls, dstats.particles += n > 0 ? n : 0;
        size_t l = strlen(dstats.particleList);
        if (l < sizeof dstats.particleList - 16)
            snprintf(dstats.particleList + l, sizeof dstats.particleList - l, "%p:%d ", vo, n);
    }
    // the view matrix of the same draws (gameplay motion blur: this frame's and the last frame's camera)
    float lastFullView[16] = {};
    unsigned fullViewFrame = 0, frameNo = 0;  // the frame the view was last noted in
    float shotView[16] = {};  // the main scene's view this frame, whatever camera (photo mode shutter: did it move?)
    void note_view(const void* s, const float* view) {
        if (s == mainScene) memcpy(shotView, view, sizeof shotView);
        if (freeView || s != mainScene || viewport.TopLeftX != 0 || viewport.TopLeftY != 0 || viewport.Width < width ||
            viewport.Height < height)
            return;
        memcpy(lastFullView, view, sizeof lastFullView);
        fullViewFrame = frameNo;
    }
    void set_free_view(bool on) {
        freeView = on;
        if (on) memcpy(photoProj, lastFullProj, sizeof photoProj);
    }
    void end_frame_scenes() {
        overlaysStarted = false;
        ++frameNo;
        static int dbg = getenv("E2_D3D11_SCENES") ? 1 : 0;
        static unsigned frame = 0;
        if (dbg && ++frame % 120 == 0)
            for (unsigned i = 0; i < nScenes; ++i) {
                const uint8_t* cam = *reinterpret_cast<uint8_t* const*>(static_cast<const uint8_t*>(sceneCounts[i].s) + 0x38);
                logf("scene %u: %p, %u draws, camera %p fov %.3f", i, sceneCounts[i].s, sceneCounts[i].n, cam,
                     cam ? *reinterpret_cast<const float*>(cam + 0x110) : 0.f);
            }
        unsigned best = 0;
        for (unsigned i = 0; i < nScenes; ++i)
            if (sceneCounts[i].n > best) best = sceneCounts[i].n, mainScene = sceneCounts[i].s;
        nScenes = 0;
    }
    void note_camera(const void* cam, const float* proj) {  // T&L draws by camera (diagnostics)
        auto& s = frameStats;
        for (unsigned i = 0; i < s.ncams; ++i)
            if (s.cams[i].cam == cam) { s.cams[i].draws++; return; }
        if (s.ncams < 6)
            s.cams[s.ncams++] = {cam, proj[0], proj[5], proj[11], viewport.TopLeftX, viewport.TopLeftY, viewport.Width,
                                 viewport.Height, 1};
    }

    void draw(const Vertex* v, unsigned nv, const uint16_t* idx, unsigned ni, const State& st) {
        if (!ready() || nv == 0) return;
        if (drawLog) ++dstats.xformDraws;
        // debug (E2_D3D11_FRAMESTATS=1) only: the vertex scan ran on every 2D draw (review 2026-12-04)
        static const bool statsOn = [] {
            char b[8] = {};
            return GetEnvironmentVariableA("E2_D3D11_FRAMESTATS", b, sizeof b) && b[0] == '1';
        }();
        if (statsOn) {
            bool flat = true;
            for (unsigned i = 0; i < nv && flat; ++i)
                flat = fabsf(v[i].rhw - 1.f) < 1e-4f && (v[i].z < 1e-4f || v[i].z > 0.9999f);
            if (flat) {
                frameStats.rhwFlat++;
                for (unsigned i = 0; i < nv; ++i) {
                    if (v[i].x < frameStats.minX) frameStats.minX = v[i].x;
                    if (v[i].x > frameStats.maxX) frameStats.maxX = v[i].x;
                }
            } else
                frameStats.rhwDepth++;
        }
        if (!fit(m_vb, m_vbBytes, nv * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER)) return;
        upload(m_vb, v, nv * sizeof(Vertex));
        if (idx && !indices(idx, ni)) return;
        D3D11_VIEWPORT vp = {0, 0, (float)width, (float)height, 0, 1};
        common(st, scaled(vp));
        UINT stride = sizeof(Vertex), off = 0;
        ctx->IASetVertexBuffers(0, 1, &m_vb, &stride, &off);
        ctx->IASetInputLayout(m_il);
        ctx->VSSetShader(m_vs, nullptr, 0);
        submit(idx != nullptr, idx ? ni : nv);
    }

    // T&L path: object-space vertices (a static GPU buffer, or CPU vertices uploaded now), the fixed-function
    // state, and the bone / world matrices (world x view, one per blend matrix; an array of 256, the first nwv used)
    void drawFFP(ID3D11Buffer* gpu, const FFPVertex* cpu, unsigned nv, const uint16_t* idx, unsigned ni, const State& st,
                 const FFPConst& fc, const float (*wv)[16], unsigned nwv) {
        if (!ready() || nv == 0 || !m_vsFFP) return;
        frameStats.ffp++;
        if (!gpu) {
            if (!fit(m_vbFFP, m_vbFFPBytes, nv * sizeof(FFPVertex), D3D11_BIND_VERTEX_BUFFER)) return;
            upload(m_vbFFP, cpu, nv * sizeof(FFPVertex));
            gpu = m_vbFFP;
        }
        if (idx && !indices(idx, ni)) return;
        ctx->UpdateSubresource(m_cbFFP, 0, nullptr, &fc, 0, 0);
        // a constant buffer can only be updated whole (no D3D11_BOX before D3D 11.1): a skinned draw uploads all 256
        // matrices; a draw without bones only its one (review 2026-12-04: the 16 KB upload on every draw was ~5 MB a
        // frame) into a 64-byte buffer bound in its place (the shader then reads wv[0] only; past the end reads 0)
        ID3D11Buffer* bones = m_cbBones;
        if (fc.blendCount == 0 && m_cbBone1) {
            ctx->UpdateSubresource(m_cbBone1, 0, nullptr, wv[0], 0, 0);
            bones = m_cbBone1;
        } else
            ctx->UpdateSubresource(m_cbBones, 0, nullptr, wv, 0, 0);
        (void)nwv;
        common(st, scaled(viewport.Width > 0 && !freeView ? viewport : D3D11_VIEWPORT{0, 0, (float)width, (float)height, 0, 1}));
        UINT stride = sizeof(FFPVertex), off = 0;
        ctx->IASetVertexBuffers(0, 1, &gpu, &stride, &off);
        ctx->IASetInputLayout(m_ilFFP);
        ctx->VSSetShader(m_vsFFP, nullptr, 0);
        ID3D11Buffer* cbs[3] = {m_cb, m_cbFFP, bones};
        ctx->VSSetConstantBuffers(0, 3, cbs);
        ctx->PSSetConstantBuffers(1, 1, &m_cbFFP);  // the lights, for the OPTIONAL per-pixel lighting
        submit(idx != nullptr, idx ? ni : nv);
    }

    // a static vertex buffer for a mesh (D3D8 managed vertex buffer); the caller owns it
    ID3D11Buffer* createStatic(const void* data, unsigned bytes, UINT bind) {
        if (!ready() || !bytes) return nullptr;
        D3D11_BUFFER_DESC d = {bytes, D3D11_USAGE_DEFAULT, bind, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA s = {data, 0, 0};
        ID3D11Buffer* b = nullptr;
        dev->CreateBuffer(&d, &s, &b);
        return b;
    }

    // D3D8 Clear with one rectangle (original DRV_clearBuffer 0x100299c0): colour and / or depth (1.0) inside the
    // rectangle only. D3D11 clears whole views, so a partial rectangle is a quad drawn into it.
    void clearRect(const RECT& r, const float rgba[4], bool color, bool depth) {
        if (!ready() || !rtv) return;
        RECT c = {r.left < 0 ? 0 : r.left, r.top < 0 ? 0 : r.top, r.right > (LONG)width ? (LONG)width : r.right,
                  r.bottom > (LONG)height ? (LONG)height : r.bottom};
        if (c.right <= c.left || c.bottom <= c.top) return;
        bool whole = c.left == 0 && c.top == 0 && c.right == (LONG)width && c.bottom == (LONG)height;
        if (!whole) {
            if (frameStats.partialClears < 4) frameStats.clears[frameStats.partialClears] = c;
            frameStats.partialClears++;
            if (freeView) return;  // portal sub-view clears would wipe parts of the full-screen picture
        }
        if (whole || !m_vsClear) {
            if (color) ctx->ClearRenderTargetView(rtv, rgba);
            if (depth && dsv) ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.f, 0);
            return;
        }
        ctx->UpdateSubresource(m_cbClear, 0, nullptr, rgba, 0, 0);
        ctx->OMSetRenderTargets(1, &rtv, dsv);
        D3D11_VIEWPORT vp = scaled({(float)c.left, (float)c.top, (float)(c.right - c.left), (float)(c.bottom - c.top), 0, 1});
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_vsClear, nullptr, 0);
        ctx->PSSetShader(m_psClear, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &m_cbClear);
        ctx->RSSetState(m_rs);
        ctx->OMSetDepthStencilState(depth ? m_dsClear : m_dsNone, 0);
        ctx->OMSetBlendState(color ? nullptr : m_blendNoColor, nullptr, 0xffffffff);
        ctx->Draw(3, 0);
    }

    // Present: the game's frame (rendered off screen at the game's resolution) into the back buffer, through the
    // gamma ramp (original DRV_setGamma 0x10029890: ramp[i] = pow(i / 255, exponent) x 255 on R, G and B; exponent
    // 1 = none). keepAspect is OPTIONAL (not in the original, off by default, e2_d3d11.ini [Display]
    // KeepAspect=1): the largest centred 4:3 rectangle with black bars instead of stretching to the back buffer.
    // game coordinates -> the frame texture's (RenderScale)
    D3D11_VIEWPORT scaled(D3D11_VIEWPORT v) const {
        if (scale != 1) v.TopLeftX *= scale, v.TopLeftY *= scale, v.Width *= scale, v.Height *= scale;
        return v;
    }
    // OPTIONAL HDR output: src (the SDR picture, w x h) into dst (the scRGB back buffer, same size); paper / peak in
    // scRGB units (nits / 80)
    bool hdr_out(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, unsigned w, unsigned h, float paper,
                 float peak, float highlights) {
        if (!ready() || !src || !dst || !m_vsCompose || !m_psHdr) return false;
        float k[4] = {paper, peak, highlights, 0};
        ctx->UpdateSubresource(m_cbClear, 0, nullptr, k, 0, 0);
        ctx->PSSetConstantBuffers(0, 1, &m_cbClear);
        D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
        ctx->OMSetRenderTargets(1, &dst, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_vsCompose, nullptr, 0);
        ctx->PSSetShader(m_psHdr, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &src);
        ctx->RSSetState(m_rs);
        ctx->OMSetDepthStencilState(m_dsNone, 0);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
        return true;
    }
    // linear: filter the frame (KeepAspect stretch, RenderScale reduction); otherwise a 1:1 point copy
    void compose(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, unsigned dw, unsigned dh, bool keepAspect,
                 float gammaExponent, bool linear = false) {
        if (!ready() || !src || !dst || !m_vsCompose) return;
        const float black[4] = {0, 0, 0, 1};
        float w = (float)dw, h = (float)dh, rw = w, rh = h;
        if (keepAspect) {
            ctx->ClearRenderTargetView(dst, black);
            if (w * 3 > h * 4) rw = h * 4 / 3;  // wider than 4:3: bars left and right
            else rh = w * 3 / 4;                 // taller: bars above and below
        }
        // taps: with bilinear samples, ceil(scale / 2) per axis cover each output pixel's source texels evenly
        float taps = linear && scale > 2 ? ceilf(scale / 2) * 2 : 1;
        float k[4] = {gammaExponent, taps, sharpenAmount, 0};
        ctx->UpdateSubresource(m_cbClear, 0, nullptr, k, 0, 0);
        ctx->PSSetConstantBuffers(0, 1, &m_cbClear);
        D3D11_VIEWPORT vp = {(w - rw) / 2, (h - rh) / 2, rw, rh, 0, 1};
        ctx->OMSetRenderTargets(1, &dst, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_vsCompose, nullptr, 0);
        ctx->PSSetShader(m_psCompose, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &src);
        ctx->PSSetSamplers(0, 1, keepAspect || linear ? &m_samplerClamp : &m_samplerPoint);
        ctx->RSSetState(m_rs);
        ctx->OMSetDepthStencilState(m_dsNone, 0);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);  // the frame texture is a render target again next frame
    }

    // OPTIONAL FXAA: src (w x h) -> dst, same size
    void fxaa(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, unsigned w, unsigned h) {
        if (!ready() || !src || !dst || !m_psFxaa) return;
        float k[4] = {1.f / w, 1.f / h, 0, 0};
        ctx->UpdateSubresource(m_cbClear, 0, nullptr, k, 0, 0);
        ctx->PSSetConstantBuffers(0, 1, &m_cbClear);
        D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
        ctx->OMSetRenderTargets(1, &dst, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_vsCompose, nullptr, 0);
        ctx->PSSetShader(m_psFxaa, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &src);
        ctx->PSSetSamplers(0, 1, &m_samplerClamp);
        ctx->RSSetState(m_rs);
        ctx->OMSetDepthStencilState(m_dsNone, 0);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
    }
    float sharpenAmount = 0;  // OPTIONAL Sharpen (e2_d3d11.ini), applied in compose

    // a texture with alpha (photo mode messages) blended into dst at a pixel rectangle, faded by alpha
    void draw_overlay(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, float x, float y, float w, float h,
                      float alpha) {
        if (!ready() || !src || !dst || !m_vsCompose || !m_psOverlay) return;
        float k[4] = {alpha, 0, 0, 0};
        ctx->UpdateSubresource(m_cbClear, 0, nullptr, k, 0, 0);
        ctx->PSSetConstantBuffers(0, 1, &m_cbClear);
        D3D11_VIEWPORT vp = {x, y, w, h, 0, 1};
        ctx->OMSetRenderTargets(1, &dst, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_vsCompose, nullptr, 0);
        ctx->PSSetShader(m_psOverlay, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &src);
        ctx->PSSetSamplers(0, 1, &m_samplerPoint);
        ctx->RSSetState(m_rs);
        ctx->OMSetDepthStencilState(m_dsNone, 0);
        ctx->OMSetBlendState(m_blend[BLEND_ALPHA], nullptr, 0xffffffff);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
    }

    unsigned draws = 0;

    void release() {
        ID3D11DeviceChild** all[] = {(ID3D11DeviceChild**)&m_vs, (ID3D11DeviceChild**)&m_ps, (ID3D11DeviceChild**)&m_il,
                                     (ID3D11DeviceChild**)&m_vb, (ID3D11DeviceChild**)&m_ib, (ID3D11DeviceChild**)&m_cb,
                                     (ID3D11DeviceChild**)&m_rs, (ID3D11DeviceChild**)&m_rsWire,
                                     (ID3D11DeviceChild**)&m_rsCull[0], (ID3D11DeviceChild**)&m_rsCull[1],
                                     (ID3D11DeviceChild**)&m_vsFFP, (ID3D11DeviceChild**)&m_ilFFP,
                                     (ID3D11DeviceChild**)&m_vbFFP, (ID3D11DeviceChild**)&m_cbFFP,
                                     (ID3D11DeviceChild**)&m_cbBones, (ID3D11DeviceChild**)&m_cbBone1,
                                     (ID3D11DeviceChild**)&m_vsClear, (ID3D11DeviceChild**)&m_psClear,
                                     (ID3D11DeviceChild**)&m_cbClear, (ID3D11DeviceChild**)&m_dsClear,
                                     (ID3D11DeviceChild**)&m_dsNone, (ID3D11DeviceChild**)&m_blendNoColor,
                                     (ID3D11DeviceChild**)&m_vsCompose, (ID3D11DeviceChild**)&m_psCompose,
                                     (ID3D11DeviceChild**)&m_psHdr,
                                     (ID3D11DeviceChild**)&m_samplerClamp, (ID3D11DeviceChild**)&m_samplerPoint,
                                     (ID3D11DeviceChild**)&m_sampler,

                                     (ID3D11DeviceChild**)&m_ds[0], (ID3D11DeviceChild**)&m_ds[1],
                                     (ID3D11DeviceChild**)&m_ds[2], (ID3D11DeviceChild**)&m_ds[3],                                     (ID3D11DeviceChild**)&m_blend[0], (ID3D11DeviceChild**)&m_blend[1],
                                     (ID3D11DeviceChild**)&m_blend[2], (ID3D11DeviceChild**)&m_blend[3],
                                     (ID3D11DeviceChild**)&m_blendA2C, (ID3D11DeviceChild**)&m_psFxaa,
                                     (ID3D11DeviceChild**)&m_psOverlay};
        for (auto p : all)
            if (*p) { (*p)->Release(); *p = nullptr; }
        m_vbBytes = m_ibBytes = m_vbFFPBytes = 0;
        for (auto& kv : m_samplers)
            if (kv.second) kv.second->Release();
        m_samplers.clear();
    }

private:
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_ps = nullptr;
    ID3D11InputLayout* m_il = nullptr;
    ID3D11Buffer* m_vb = nullptr;
    ID3D11Buffer* m_ib = nullptr;
    ID3D11Buffer* m_cb = nullptr;
    ID3D11RasterizerState* m_rs = nullptr;
    ID3D11RasterizerState* m_rsWire = nullptr;
    ID3D11RasterizerState* m_rsCull[2] = {};  // D3DCULL_CCW (D3D11 back faces), D3DCULL_CW (front faces)
    ID3D11VertexShader* m_vsFFP = nullptr;
    ID3D11InputLayout* m_ilFFP = nullptr;
    ID3D11Buffer* m_vbFFP = nullptr;
    ID3D11Buffer* m_cbFFP = nullptr;
    ID3D11Buffer* m_cbBones = nullptr;
    ID3D11Buffer* m_cbBone1 = nullptr;  // one matrix: the draws without bones
    ID3D11VertexShader* m_vsClear = nullptr;
    ID3D11PixelShader* m_psClear = nullptr;
    ID3D11Buffer* m_cbClear = nullptr;
    ID3D11DepthStencilState* m_dsClear = nullptr;  // always pass, write depth
    ID3D11DepthStencilState* m_dsNone = nullptr;   // no depth
    ID3D11BlendState* m_blendNoColor = nullptr;    // colour writes off
    ID3D11VertexShader* m_vsCompose = nullptr;
    ID3D11PixelShader* m_psCompose = nullptr;
    ID3D11PixelShader* m_psHdr = nullptr;  // OPTIONAL HDR output (hdr_out)
    ID3D11SamplerState* m_samplerClamp = nullptr;
    ID3D11SamplerState* m_samplerPoint = nullptr;
    ID3D11DepthStencilState* m_ds[4] = {};
    ID3D11SamplerState* m_sampler = nullptr;
    std::map<std::pair<unsigned, uint32_t>, ID3D11SamplerState*> m_samplers;  // (FILTER_MODE | clamp << 3, LOD bias bits)

    // the original's texture stage filters per FILTER_MODE (0x10003350; D3D8 1 point, 2 linear, 3 anisotropic,
    // MAXANISOTROPY never set: D3D's default 1): 1 point / no mips, 2 point / point mip, 3 point / linear mip,
    // 4 linear / no mips, 5 linear / point mip, 6 linear / linear mip, 7 anisotropic / linear mip; 0 (no mode in
    // the layer) the default trilinear sampler. Plus the map's MIPMAPLODBIAS (setupPass 0x100175c0).
    // Addressing (validate 0x10004750 + the pass apply): WRAP, or CLAMP on U, V and W when the layer has bit
    // 0x20000000 and the caps allow clamping (+0x7e, which ours do).
    ID3D11SamplerState* sampler(unsigned mode, float bias, bool clamp) {
        mode &= 7;
        uint32_t bits;
        memcpy(&bits, &bias, 4);
        auto key = std::make_pair(mode | (clamp ? 8u : 0u), bits);
        auto it = m_samplers.find(key);
        if (it != m_samplers.end()) return it->second;
        static const D3D11_FILTER modes[8] = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_FILTER_MIN_MAG_MIP_POINT,
                                              D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR,
                                              D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT, D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT,
                                              D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_FILTER_ANISOTROPIC};
        D3D11_SAMPLER_DESC d = {};
        d.Filter = modes[mode];
        d.AddressU = d.AddressV = d.AddressW = clamp ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
        d.MaxAnisotropy = 1;
        // OPTIONAL Anisotropy: the linearly filtered, mipmapped modes (0, 5, 6, 7); point modes stay as they are
        if (anisotropy > 1 && (mode == 0 || mode == 5 || mode == 6 || mode == 7)) {
            d.Filter = D3D11_FILTER_ANISOTROPIC;
            d.MaxAnisotropy = anisotropy > 16 ? 16 : anisotropy;
        }
        d.MipLODBias = bias;
        d.MaxLOD = (mode == 1 || mode == 4) ? 0 : D3D11_FLOAT32_MAX;  // D3DTEXF_NONE mip filter: the top level only
        ID3D11SamplerState* s = nullptr;
        if (FAILED(dev->CreateSamplerState(&d, &s))) s = nullptr;
        m_samplers[key] = s;
        if (m_samplers.size() <= 24) logf("sampler: filter mode %u, lod bias %g, %s", mode, bias, clamp ? "clamp" : "wrap");  // debug
        return s ? s : m_sampler;
    }
    ID3D11BlendState* m_blend[4] = {};
    ID3D11BlendState* m_blendA2C = nullptr;  // m_blend[0] + alpha to coverage
    ID3D11PixelShader* m_psFxaa = nullptr;
    ID3D11PixelShader* m_psOverlay = nullptr;
    unsigned m_vbBytes = 0, m_ibBytes = 0, m_vbFFPBytes = 0;

    bool indices(const uint16_t* idx, unsigned ni) {
        if (!fit(m_ib, m_ibBytes, ni * sizeof(uint16_t), D3D11_BIND_INDEX_BUFFER)) return false;
        upload(m_ib, idx, ni * sizeof(uint16_t));
        return true;
    }

    // what both paths share: the pixel side (layer chain, textures, fog, alpha test) and the output merger
    void common(const State& st, const D3D11_VIEWPORT& vp) {
        struct CB {
            float invSize[2];
            float alphaRef;
            uint32_t flags;  // bit 0 alpha test, bit 1 wireframe debug, bit 2 fog
            uint32_t count, pad[3];
            uint32_t layer[4];
            uint32_t slotUV[4];  // UV set each texture slot samples with (XYZRHW path)
            float fogColor[4];
        } cb = {};
        cb.invSize[0] = 1.f / (width ? width : 1);
        cb.invSize[1] = 1.f / (height ? height : 1);
        cb.alphaRef = st.alphaRef;
        // OPTIONAL AlphaToCoverage: alpha-tested opaque draws turn the alpha edge into MSAA coverage (bit 3)
        bool cover = a2c && st.alphaTest && st.blend == BLEND_NONE && !wire && m_blendA2C;
        cb.flags = (st.alphaTest ? 1u : 0u) | (wire ? 2u : 0u) | (st.fog ? 4u : 0u) | (cover ? 8u : 0u);
        cb.count = st.program.count;
        for (int i = 0; i < 4; ++i) cb.layer[i] = st.program.layer[i];
        for (unsigned i = 0, slot = 0; i < st.program.count && slot < 4; ++i)
            if ((st.program.layer[i] & 0x18000) == 0x8000) cb.slotUV[slot++] = (st.program.layer[i] >> 3) & 3;
        cb.fogColor[0] = ((st.fogColor >> 16) & 0xff) / 255.f;
        cb.fogColor[1] = ((st.fogColor >> 8) & 0xff) / 255.f;
        cb.fogColor[2] = (st.fogColor & 0xff) / 255.f;
        cb.fogColor[3] = 1;
        ctx->UpdateSubresource(m_cb, 0, nullptr, &cb, 0, 0);
        // a flip-model swap chain unbinds the back buffer at every Present: bind it for each draw
        ctx->OMSetRenderTargets(1, &rtv, dsv);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetConstantBuffers(0, 1, &m_cb);
        ctx->PSSetShader(m_ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &m_cb);
        ctx->PSSetShaderResources(0, 4, const_cast<ID3D11ShaderResourceView* const*>(st.tex));
        ID3D11SamplerState* smp[4];
        for (int i = 0; i < 4; ++i) smp[i] = sampler(st.filter[i], st.lodBias[i], st.clamp[i]);
        ctx->PSSetSamplers(0, 4, smp);
        ctx->RSSetState(wire ? m_rsWire : st.cull == 1 ? m_rsCull[0] : st.cull == 2 ? m_rsCull[1] : m_rs);
        ctx->OMSetDepthStencilState(m_ds[st.depthMode & 3], 0);
        ctx->OMSetBlendState(wire ? nullptr : cover ? m_blendA2C : m_blend[st.blend], nullptr, 0xffffffff);
    }
    void submit(bool indexed, unsigned n) {
        if (indexed) {
            ctx->IASetIndexBuffer(m_ib, DXGI_FORMAT_R16_UINT, 0);
            ctx->DrawIndexed(n - n % 3, 0, 0);
        } else {
            ctx->Draw(n - n % 3, 0);
        }
        ++draws;
    }

    bool init() {
        // XYZRHW: x, y in render-target pixels, z in 0..1, rhw = 1/w. D3D8 puts pixel centres on integer coordinates,
        // D3D11 on halves: +0.5 keeps the original's texel-to-pixel mapping (1:1 for the 2D screens and fonts).
        // The pixel shader evaluates the material's layer chain in one pass (the original split it into D3D8
        // texture stages and passes, P_D3DMaterialInfo::validate 0x10004750 + endValidation 0x10003a40).
        // Both vertex shaders hand the pixel shader one coordinate per texture slot (xy / w).
        static const char* src = R"(
cbuffer C : register(b0) { float2 invSize; float alphaRef; uint flags; uint count; uint3 pad; uint4 layer; uint4 slotUV;
                           float4 fogColor; };
Texture2D t0 : register(t0); Texture2D t1 : register(t1); Texture2D t2 : register(t2); Texture2D t3 : register(t3);
SamplerState s0 : register(s0); SamplerState s1 : register(s1); SamplerState s2 : register(s2); SamplerState s3 : register(s3);
struct VI { float4 pos : POSITION; float4 col : COLOR0; float4 spec : COLOR1;
            float2 uv0 : TEXCOORD0; float2 uv1 : TEXCOORD1; float2 uv2 : TEXCOORD2; float2 uv3 : TEXCOORD3; };
// lp / ln / lmd / lma / lme / lms: OPTIONAL per-pixel lighting (vs_ffp fills them when ln.w = 1): the camera-space
// position, the normal (its length in lp.w: D3D8 does not normalise it) and the material's diffuse, ambient,
// emissive and specular colours as the vertex chose them
struct VO { float4 pos : SV_Position; float4 col : COLOR0; float4 spec : COLOR1;
            float4 uv0 : TEXCOORD0; float4 uv1 : TEXCOORD1; float4 uv2 : TEXCOORD2; float4 uv3 : TEXCOORD3;
            float4 lp : TEXCOORD4; float4 ln : TEXCOORD5; float4 lmd : TEXCOORD6; float4 lma : TEXCOORD7;
            float4 lme : TEXCOORD8; float4 lms : TEXCOORD9;
            float4 clipA : SV_ClipDistance0; float4 clipB : SV_ClipDistance1; };
float2 uvset(VI i, uint s) { return s == 0 ? i.uv0 : s == 1 ? i.uv1 : s == 2 ? i.uv2 : i.uv3; }
VO vs(VI i) {
    VO o;
    float w = (i.pos.w != 0) ? 1.0 / i.pos.w : 1.0;
    float2 p = i.pos.xy + 0.5;
    float2 ndc = float2(p.x * invSize.x * 2 - 1, 1 - p.y * invSize.y * 2);
    o.pos = float4(ndc * w, i.pos.z * w, w);
    o.col = i.col; o.spec = i.spec;
    o.uv0 = float4(uvset(i, slotUV.x), 0, 1); o.uv1 = float4(uvset(i, slotUV.y), 0, 1);
    o.uv2 = float4(uvset(i, slotUV.z), 0, 1); o.uv3 = float4(uvset(i, slotUV.w), 0, 1);
    o.lp = 0; o.ln = 0; o.lmd = 0; o.lma = 0; o.lme = 0; o.lms = 0;  // pre-transformed: lit as given
    o.clipA = 1; o.clipB = 1;
    return o;
}

// ---- fixed-function T&L (D3D8 semantics) ----
struct Light { float4 d, s, a; float3 pos; uint type; float3 dir; float range; float3 att; float falloff; float2 cs; float2 pad2; };
cbuffer T : register(b1) {
    row_major float4x4 proj; float4 mD, mA, mS, mE, gA;
    float power; uint lightCount; uint tflags; uint blendCount;
    uint4 src; float4 fog; uint4 tci; uint4 ttf;
    row_major float4x4 texm[4];
    Light L[8];
    float4 clipPlane[8]; uint clipCount; float edgeX; uint2 pad3;
};
cbuffer B : register(b2) { row_major float4x4 wv[256]; };
struct FI { float3 pos : POSITION; float3 w : BLENDWEIGHT; uint4 idx : BLENDINDICES; float3 nrm : NORMAL;
            float4 col : COLOR0; float4 spec : COLOR1;
            float4 t0 : TEXCOORD0; float4 t1 : TEXCOORD1; float4 t2 : TEXCOORD2; float4 t3 : TEXCOORD3; };
float4 pick(uint s, float4 m, float4 c1, float4 c2) { return s == 1 ? c1 : s == 2 ? c2 : m; }
// D3D8's lights at camera-space point P with normal N (not normalised: D3D8 does not either): ambient, diffuse and
// specular sums. One function for the vertex (the original) and the OPTIONAL per-pixel lighting
void light_sum(float3 P, float3 N, out float3 amb, out float3 dif, out float3 sp) {
    amb = gA.rgb; dif = 0; sp = 0;
    for (uint l = 0; l < lightCount && l < 8; ++l) {
        float3 Ld;
        float att = 1;
        if (L[l].type == 3) {
            Ld = -L[l].dir;
        } else {
            float3 v = L[l].pos - P;
            float d = length(v);
            if (d > L[l].range) continue;
            Ld = d > 0 ? v / d : float3(0, 0, 1);
            att = 1 / max(L[l].att.x + L[l].att.y * d + L[l].att.z * d * d, 1e-6);
            if (L[l].type == 2) {
                float rho = dot(-Ld, L[l].dir);
                float s = rho > L[l].cs.x ? 1 : rho <= L[l].cs.y ? 0
                        : pow(saturate((rho - L[l].cs.y) / max(L[l].cs.x - L[l].cs.y, 1e-6)), L[l].falloff);
                att *= s;
            }
        }
        amb += att * L[l].a.rgb;
        float nl = dot(N, Ld);
        if (nl > 0) {
            dif += att * nl * L[l].d.rgb;
            float nh = dot(N, normalize(normalize(-P) + Ld));
            if (nh > 0 && power > 0) sp += att * pow(nh, power) * L[l].s.rgb;
        }
    }
}
float4 tset(FI i, uint s) { return s == 0 ? i.t0 : s == 1 ? i.t1 : s == 2 ? i.t2 : i.t3; }
float4 texcoord(FI i, uint s, float3 P, float3 N) {
    uint t = tci[s], f = ttf[s];
    uint gen = (t >> 16) & 3;
    float4 c;
    if (gen == 1) c = float4(N, 1);
    else if (gen == 2) c = float4(P, 1);
    else if (gen == 3) c = float4(reflect(normalize(P), N), 1);
    else {
        c = tset(i, t & 3);
        uint dims = (f >> 4) & 7;
        if (dims <= 2) c = float4(c.xy, 1, 0);  // D3D pads a 2D coordinate to (u, v, 1, 0) for the texture matrix
        else if (dims == 3) c = float4(c.xyz, 1);
    }
    uint n = f & 7;
    if (n == 0) return float4(c.xy, 0, 1);
    float4 r = mul(c, texm[s]);
    float q = (f & 0x100) ? (n == 4 ? r.w : n == 3 ? r.z : r.y) : 1;
    return float4(r.xy, 0, q);
}
VO vs_ffp(FI i) {
    VO o;
    float3 P = 0, N = 0;
    if (blendCount == 0) {
        P = mul(float4(i.pos, 1), wv[0]).xyz;
        N = mul(i.nrm, (float3x3)wv[0]);
    } else {
        float sum = 0;
        for (uint k = 0; k < blendCount && k < 4; ++k) {
            float w = (k + 1 < blendCount) ? i.w[min(k, 2u)] : 1 - sum;
            sum += w;
            uint m = i.idx[k];
            P += w * mul(float4(i.pos, 1), wv[m]).xyz;
            N += w * mul(i.nrm, (float3x3)wv[m]);
        }
    }
    float4 c1 = (tflags & 2) ? i.col : float4(1, 1, 1, 1);
    float4 c2 = (tflags & 4) ? i.spec : float4(0, 0, 0, 0);
    float4 col = c1, spc = c2;
    o.lp = 0; o.ln = 0; o.lmd = 0; o.lma = 0; o.lme = 0; o.lms = 0;
    if (tflags & 1) {
        bool cv = (tflags & 8) != 0;
        float4 md = cv ? pick(src.x, mD, c1, c2) : mD;
        float4 ms = cv ? pick(src.y, mS, c1, c2) : mS;
        float4 ma = cv ? pick(src.z, mA, c1, c2) : mA;
        float4 me = cv ? pick(src.w, mE, c1, c2) : mE;
        float3 amb, dif, sp;
        light_sum(P, N, amb, dif, sp);
        col = float4(saturate(ma.rgb * amb + md.rgb * dif + me.rgb), md.a);
        spc = float4(saturate(ms.rgb * sp), c2.a);
        if (tflags & 0x10000) {  // OPTIONAL per-pixel lighting: the pixel shader computes it again from these
            float nlen = length(N);
            o.lp = float4(P, nlen); o.ln = float4(nlen > 0 ? N / nlen : float3(0, 0, 1), 1);
            o.lmd = md; o.lma = ma; o.lme = me; o.lms = ms;
        }
    }
    float f = (tflags & 4) ? c2.a : 1;
    if (fog.w == 3) f = (fog.y - P.z) / max(fog.y - fog.x, 1e-6);
    else if (fog.w == 1) f = exp(-fog.z * P.z);
    else if (fog.w == 2) f = exp(-(fog.z * P.z) * (fog.z * P.z));
    spc.a = saturate(f);
    o.pos = mul(float4(P, 1), proj);
    if (edgeX > 0 && o.pos.w > 0) {  // widescreen: full-screen overlay layers reach the screen edges
        float nx = o.pos.x / o.pos.w;
        if (nx >= edgeX) o.pos.x = o.pos.w;
        else if (nx <= -edgeX) o.pos.x = -o.pos.w;
    }
    o.col = col; o.spec = spc;
    o.uv0 = texcoord(i, 0, P, N); o.uv1 = texcoord(i, 1, P, N); o.uv2 = texcoord(i, 2, P, N); o.uv3 = texcoord(i, 3, P, N);
    float d[8];
    for (uint c = 0; c < 8; ++c) d[c] = c < clipCount ? dot(float4(P, 1), clipPlane[c]) : 1;
    o.clipA = float4(d[0], d[1], d[2], d[3]); o.clipB = float4(d[4], d[5], d[6], d[7]);
    return o;
}

float2 at(float4 t) { return t.xy / (t.w != 0 ? t.w : 1); }
float4 ps(VO vin) : SV_Target {
    VO i = vin;
    if (i.ln.w > 0.5) {  // OPTIONAL per-pixel lighting: the lights again at this pixel (the same formulas)
        float3 N = normalize(i.ln.xyz) * i.lp.w, amb, dif, sp;  // the normal's own (interpolated) length
        light_sum(i.lp.xyz, N, amb, dif, sp);
        i.col.rgb = saturate(i.lma.rgb * amb + i.lmd.rgb * dif + i.lme.rgb);
        i.spec.rgb = saturate(i.lms.rgb * sp);
    }
    if (flags & 2) return i.col;
    // sample every slot up front, in uniform control flow: inside the layer loop the gradients are undefined and
    // the hardware falls back to the smallest mip (each surface came out as one flat colour)
    float4 ts[4];
    ts[0] = t0.Sample(s0, at(i.uv0));
    ts[1] = t1.Sample(s1, at(i.uv1));
    ts[2] = t2.Sample(s2, at(i.uv2));
    ts[3] = t3.Sample(s3, at(i.uv3));
    float4 r = i.col;
    uint slot = 0;
    for (uint n = 0; n < count && n < 4; ++n) {
        uint w = layer[n];
        bool isTex = (w & 0x18000) == 0x8000;
        uint dm = w & 0x60000, sm = w & 0x180000, mode = w & 0xe00000;
        float4 l = r;
        float ta = 1;  // the texture's own alpha, before any diffuse modulation
        if (isTex) {
            l = ts[min(slot, 3u)];
            ta = l.a;
            slot++;
            if (dm == 0x40000) l *= i.col;
            else if (dm == 0x60000) l.rgb += i.col.rgb;
            else if (dm == 0x20000) l = i.col;
        } else {
            if (dm == 0x20000) l = i.col;
            else if (dm == 0x40000) l = r * i.col;
            else if (dm == 0x60000) l = float4(r.rgb + i.col.rgb, r.a);
            else if (sm == 0) continue;  // a layer with nothing of its own (the fog layer e2mfc appends)
        }
        if (sm == 0x80000) l.rgb = i.spec.rgb;
        else if (sm == 0x100000) l.rgb += i.spec.rgb;
        if (n == 0) {
            r = l;
            if (mode == 0x600000) r.a = i.col.a;
            else if (mode == 0x800000) r.a = ta;
            else if (mode == 0xa00000) r.a = ta * i.col.a;
            continue;
        }
        if (mode == 0) r = l;
        else if (mode == 0x200000) r.rgb += l.rgb;
        else if (mode == 0x400000) r *= l;
        else if (mode == 0x600000) r.rgb = lerp(r.rgb, l.rgb, i.col.a);
        else if (mode == 0x800000) r.rgb = lerp(r.rgb, l.rgb, ta);
        else if (mode == 0xa00000) r.rgb = lerp(r.rgb, l.rgb, ta * i.col.a);
    }
    if (flags & 8) {  // alpha to coverage: a sharp ramp around the reference over about one pixel
        float w = max(fwidth(r.a), 1e-4);
        r.a = saturate((r.a - alphaRef) / w + 0.5);
        if (r.a <= 0) discard;
    } else if ((flags & 1) && r.a < alphaRef) discard;
    if (flags & 4) r.rgb = lerp(fogColor.rgb, r.rgb, i.spec.a);  // D3D fog blend after the texture stages
    return r;
}
)";
        ID3DBlob *vsb = nullptr, *psb = nullptr, *ffb = nullptr, *err = nullptr;
        if (FAILED(D3DCompile(src, strlen(src), "material", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vsb, &err)) ||
            FAILED(D3DCompile(src, strlen(src), "material", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &psb, &err)) ||
            FAILED(D3DCompile(src, strlen(src), "material", nullptr, nullptr, "vs_ffp", "vs_4_0", 0, 0, &ffb, &err))) {
            logf("Renderer: shader compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
            return false;
        }
        dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &m_vs);
        dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &m_ps);
        dev->CreateVertexShader(ffb->GetBufferPointer(), ffb->GetBufferSize(), nullptr, &m_vsFFP);
        D3D11_INPUT_ELEMENT_DESC fl[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 44, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 80, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 96, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev->CreateInputLayout(fl, 10, ffb->GetBufferPointer(), ffb->GetBufferSize(), &m_ilFFP);
        ffb->Release();
        D3D11_BUFFER_DESC fcd = {(UINT)((sizeof(FFPConst) + 15) & ~15u), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        dev->CreateBuffer(&fcd, nullptr, &m_cbFFP);
        D3D11_BUFFER_DESC bcd = {256 * 64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        dev->CreateBuffer(&bcd, nullptr, &m_cbBones);
        bcd.ByteWidth = 64;  // one matrix: the draws without bones (most of them)
        dev->CreateBuffer(&bcd, nullptr, &m_cbBone1);
        // rectangle clears: one triangle covering the viewport at depth 1, the clear colour from b0
        static const char* clr = R"(
cbuffer K : register(b0) { float4 colour; };
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 1, 1);
}
float4 ps() : SV_Target { return colour; }
)";
        ID3DBlob *cvs = nullptr, *cps = nullptr;
        if (SUCCEEDED(D3DCompile(clr, strlen(clr), "clear", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &cvs, nullptr)) &&
            SUCCEEDED(D3DCompile(clr, strlen(clr), "clear", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &cps, nullptr))) {
            dev->CreateVertexShader(cvs->GetBufferPointer(), cvs->GetBufferSize(), nullptr, &m_vsClear);
            dev->CreatePixelShader(cps->GetBufferPointer(), cps->GetBufferSize(), nullptr, &m_psClear);
        }
        if (cvs) cvs->Release();
        if (cps) cps->Release();
        D3D11_BUFFER_DESC kcd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        dev->CreateBuffer(&kcd, nullptr, &m_cbClear);
        D3D11_DEPTH_STENCIL_DESC cdd = {};
        cdd.DepthEnable = TRUE;
        cdd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        cdd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        dev->CreateDepthStencilState(&cdd, &m_dsClear);
        cdd.DepthEnable = FALSE;
        cdd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dev->CreateDepthStencilState(&cdd, &m_dsNone);
        D3D11_BLEND_DESC nb = {};
        nb.RenderTarget[0].RenderTargetWriteMask = 0;
        dev->CreateBlendState(&nb, &m_blendNoColor);
        // KeepAspect composition: one triangle over the viewport sampling the frame texture
        static const char* cmp = R"(
Texture2D frame : register(t0); SamplerState s : register(s0);
cbuffer G : register(b0) { float exponent; float taps; float sharpen; float pad; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float4 ps(V i) : SV_Target {
    float3 c = 0;
    float2 fp = float2(ddx(i.uv.x), ddy(i.uv.y));  // one output pixel in the source's uv
    if (taps > 1) {  // reduction (RenderScale): a box over the output pixel's footprint, taps x taps bilinear samples
        for (float y = 0; y < taps; y++)
            for (float x = 0; x < taps; x++)
                c += frame.SampleLevel(s, i.uv + fp * (float2(x, y) + 0.5) / taps - fp * 0.5, 0).rgb;
        c /= taps * taps;
    } else
        c = frame.SampleLevel(s, i.uv, 0).rgb;
    if (sharpen > 0) {  // OPTIONAL Sharpen: unsharp mask over the 4 neighbours (output pixels), kept inside their range
        float3 n = frame.SampleLevel(s, i.uv - float2(0, fp.y), 0).rgb, so = frame.SampleLevel(s, i.uv + float2(0, fp.y), 0).rgb;
        float3 w = frame.SampleLevel(s, i.uv - float2(fp.x, 0), 0).rgb, e = frame.SampleLevel(s, i.uv + float2(fp.x, 0), 0).rgb;
        float3 mn = min(c, min(min(n, so), min(w, e))), mx = max(c, max(max(n, so), max(w, e)));
        c = clamp(c + sharpen * (c - (n + so + w + e) * 0.25) * 2, mn, mx);
    }
    if (exponent != 1) c = floor(pow(c, exponent) * 255 + 0.5) / 255;  // the 8-bit ramp of SetGammaRamp
    return float4(c, 1);
}
)";
        ID3DBlob *mvs = nullptr, *mps = nullptr;
        if (SUCCEEDED(D3DCompile(cmp, strlen(cmp), "compose", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &mvs, nullptr)) &&
            SUCCEEDED(D3DCompile(cmp, strlen(cmp), "compose", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &mps, nullptr))) {
            dev->CreateVertexShader(mvs->GetBufferPointer(), mvs->GetBufferSize(), nullptr, &m_vsCompose);
            dev->CreatePixelShader(mps->GetBufferPointer(), mps->GetBufferSize(), nullptr, &m_psCompose);
        }
        if (mvs) mvs->Release();
        if (mps) mps->Release();
        // OPTIONAL HDR output: the finished SDR picture (sRGB, back-buffer size) into the scRGB back buffer (linear,
        // 1.0 = 80 nits): white at `paper`; the brightest parts (luminance 0.5..1 of SDR) stretched towards `peak` by
        // `highlights` (lamps, muzzle flashes, sky), the rest as it was
        static const char* hdrSrc = R"(
Texture2D sdr : register(t0); SamplerState s : register(s0);
cbuffer H : register(b0) { float paper; float peak; float highlights; float pad; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
float3 lin(float3 c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float4 ps(V i) : SV_Target {
    float3 c = lin(sdr.Load(int3(i.pos.xy, 0)).rgb);
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    float t = saturate((l - 0.5) * 2);
    float k = paper * lerp(1, max(peak / paper, 1), t * t * highlights);
    return float4(c * k, 1);
}
)";
        ID3DBlob* hps = nullptr;
        ID3DBlob* herr = nullptr;
        if (SUCCEEDED(D3DCompile(hdrSrc, strlen(hdrSrc), "hdr", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &hps, &herr)))
            dev->CreatePixelShader(hps->GetBufferPointer(), hps->GetBufferSize(), nullptr, &m_psHdr);
        else
            logf("hdr shader: %s", herr ? (const char*)herr->GetBufferPointer() : "?");
        if (hps) hps->Release();
        if (herr) herr->Release();
        // OPTIONAL FXAA (after the FXAA 3.11 "quality" algorithm): edge direction from the luma of the 3x3
        // neighbourhood, search along the edge for its ends, blend across it by the distance to the nearer end;
        // plus the sub-pixel blend for one-pixel features. Runs on the frame at its own resolution.
        static const char* fx = R"(
Texture2D t : register(t0); SamplerState s : register(s0);
cbuffer F : register(b0) { float2 rcp; float2 pad; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float L(float2 uv) { return dot(t.SampleLevel(s, uv, 0).rgb, float3(0.299, 0.587, 0.114)); }
float4 ps(V i) : SV_Target {
    float2 uv = i.uv;
    float3 rgbM = t.SampleLevel(s, uv, 0).rgb;
    float lM = dot(rgbM, float3(0.299, 0.587, 0.114));
    float lN = L(uv + float2(0, -rcp.y)), lS = L(uv + float2(0, rcp.y));
    float lW = L(uv + float2(-rcp.x, 0)), lE = L(uv + float2(rcp.x, 0));
    float mx = max(lM, max(max(lN, lS), max(lW, lE))), mn = min(lM, min(min(lN, lS), min(lW, lE)));
    float range = mx - mn;
    if (range < max(0.0312, mx * 0.125)) return float4(rgbM, 1);
    float lNW = L(uv - rcp), lSE = L(uv + rcp), lNE = L(uv + float2(rcp.x, -rcp.y)), lSW = L(uv + float2(-rcp.x, rcp.y));
    float lNS = lN + lS, lWE = lW + lE;
    float edgeH = abs(lNW + lSW - 2 * lW) + 2 * abs(lNS - 2 * lM) + abs(lNE + lSE - 2 * lE);
    float edgeV = abs(lNW + lNE - 2 * lN) + 2 * abs(lWE - 2 * lM) + abs(lSW + lSE - 2 * lS);
    bool horz = edgeH >= edgeV;
    float l1 = horz ? lN : lW, l2 = horz ? lS : lE;
    float g1 = l1 - lM, g2 = l2 - lM;
    bool steep1 = abs(g1) >= abs(g2);
    float gradScaled = 0.25 * max(abs(g1), abs(g2));
    float stepLen = horz ? rcp.y : rcp.x;
    float lAvgEdge;
    if (steep1) { stepLen = -stepLen; lAvgEdge = 0.5 * (l1 + lM); } else lAvgEdge = 0.5 * (l2 + lM);
    float2 cuv = uv;
    if (horz) cuv.y += stepLen * 0.5; else cuv.x += stepLen * 0.5;
    float2 off = horz ? float2(rcp.x, 0) : float2(0, rcp.y);
    float2 uv1 = cuv - off, uv2 = cuv + off;
    float e1 = L(uv1) - lAvgEdge, e2 = L(uv2) - lAvgEdge;
    bool r1 = abs(e1) >= gradScaled, r2 = abs(e2) >= gradScaled;
    static const float Q[11] = {1.5, 2, 2, 2, 2, 4, 8, 8, 8, 8, 8};
    [unroll] for (int k = 0; k < 11; k++) {
        if (r1 && r2) break;
        if (!r1) { uv1 -= off * Q[k]; e1 = L(uv1) - lAvgEdge; r1 = abs(e1) >= gradScaled; }
        if (!r2) { uv2 += off * Q[k]; e2 = L(uv2) - lAvgEdge; r2 = abs(e2) >= gradScaled; }
    }
    float d1 = horz ? uv.x - uv1.x : uv.y - uv1.y, d2 = horz ? uv2.x - uv.x : uv2.y - uv.y;
    bool dir1 = d1 < d2;
    float edgeLen = d1 + d2;
    float pixOff = -min(d1, d2) / edgeLen + 0.5;
    bool correct = ((dir1 ? e1 : e2) < 0) != (lM < lAvgEdge);
    float fin = correct ? pixOff : 0;
    float lAvg = (2 * (lNS + lWE) + (lNW + lNE + lSW + lSE)) / 12;
    float sub = saturate(abs(lAvg - lM) / range);
    sub = (-2 * sub + 3) * sub * sub;
    fin = max(fin, sub * sub * 0.75);
    if (horz) uv.y += fin * stepLen; else uv.x += fin * stepLen;
    return float4(t.SampleLevel(s, uv, 0).rgb, 1);
}
)";
        ID3DBlob* fps = nullptr;
        ID3DBlob* ferr = nullptr;
        if (SUCCEEDED(D3DCompile(fx, strlen(fx), "fxaa", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &fps, &ferr)))
            dev->CreatePixelShader(fps->GetBufferPointer(), fps->GetBufferSize(), nullptr, &m_psFxaa);
        else
            logf("Renderer: FXAA shader compile failed: %s", ferr ? (const char*)ferr->GetBufferPointer() : "?");
        if (fps) fps->Release();
        if (ferr) ferr->Release();
        // photo mode messages: a texture with alpha, faded
        static const char* ov = R"(
Texture2D t : register(t0); SamplerState s : register(s0);
cbuffer O : register(b0) { float alpha; float3 pad; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
float4 ps(V i) : SV_Target { float4 c = t.Sample(s, i.uv); return float4(c.rgb, c.a * alpha); }
)";
        ID3DBlob* ops = nullptr;
        if (SUCCEEDED(D3DCompile(ov, strlen(ov), "overlay", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &ops, nullptr)))
            dev->CreatePixelShader(ops->GetBufferPointer(), ops->GetBufferSize(), nullptr, &m_psOverlay);
        if (ops) ops->Release();
        D3D11_SAMPLER_DESC csd = {};
        csd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        csd.AddressU = csd.AddressV = csd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        csd.MaxLOD = D3D11_FLOAT32_MAX;
        dev->CreateSamplerState(&csd, &m_samplerClamp);
        csd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;  // 1:1 copy when the frame and back buffer have the same size
        dev->CreateSamplerState(&csd, &m_samplerPoint);
        D3D11_INPUT_ELEMENT_DESC il[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev->CreateInputLayout(il, 7, vsb->GetBufferPointer(), vsb->GetBufferSize(), &m_il);
        vsb->Release();
        psb->Release();
        D3D11_BUFFER_DESC cbd = {80, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        dev->CreateBuffer(&cbd, nullptr, &m_cb);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        dev->CreateRasterizerState(&rd, &m_rs);
        // D3D8 and D3D11 both call clockwise (in screen space) the front: D3DCULL_CCW = cull back, D3DCULL_CW = front
        rd.CullMode = D3D11_CULL_BACK;
        dev->CreateRasterizerState(&rd, &m_rsCull[0]);
        rd.CullMode = D3D11_CULL_FRONT;
        dev->CreateRasterizerState(&rd, &m_rsCull[1]);
        rd.CullMode = D3D11_CULL_NONE;
        rd.FillMode = D3D11_FILL_WIREFRAME;
        dev->CreateRasterizerState(&rd, &m_rsWire);
        char dbg[32] = {};
        wire = GetEnvironmentVariableA("E2_D3D11_DEBUG", dbg, sizeof(dbg)) && strstr(dbg, "wire");
        // depth modes of setupPass (0x100175c0): ZFUNC ALWAYS/LESSEQUAL (caps +0x164 = 4), ZWRITE off/on
        for (int m = 0; m < 4; ++m) {
            D3D11_DEPTH_STENCIL_DESC dd = {};
            dd.DepthEnable = TRUE;
            dd.DepthWriteMask = (m >= 2) ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
            dd.DepthFunc = (m == 0 || m == 2) ? D3D11_COMPARISON_ALWAYS : D3D11_COMPARISON_LESS_EQUAL;
            dev->CreateDepthStencilState(&dd, &m_ds[m]);
        }
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        dev->CreateSamplerState(&sd, &m_sampler);
        // frame-buffer blending of the first layer: COPY opaque, ADD one/one (caps +0x14c/+0x150), MUL
        // destcolor/zero (+0x154/+0x158), the alpha modes srcalpha/invsrcalpha (+0x15c/+0x160)
        const D3D11_BLEND srcB[4] = {D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_DEST_COLOR, D3D11_BLEND_SRC_ALPHA};
        const D3D11_BLEND dstB[4] = {D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_INV_SRC_ALPHA};
        for (int b = 0; b < 4; ++b) {
            D3D11_BLEND_DESC bd = {};
            bd.RenderTarget[0].BlendEnable = b != 0;
            bd.RenderTarget[0].SrcBlend = srcB[b];
            bd.RenderTarget[0].DestBlend = dstB[b];
            bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
            bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
            bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            dev->CreateBlendState(&bd, &m_blend[b]);
            if (b == 0) {
                bd.AlphaToCoverageEnable = TRUE;
                dev->CreateBlendState(&bd, &m_blendA2C);
            }
        }
        logf("Renderer: material pipeline ready");
        return m_vs && m_ps && m_il && m_cb && m_rs && m_ds[3] && m_sampler && m_blend[3];
    }

    bool fit(ID3D11Buffer*& b, unsigned& have, unsigned need, UINT bind) {
        if (b && have >= need) return true;
        if (b) { b->Release(); b = nullptr; }
        unsigned size = 64 * 1024;
        while (size < need) size *= 2;
        D3D11_BUFFER_DESC d = {size, D3D11_USAGE_DYNAMIC, bind, D3D11_CPU_ACCESS_WRITE, 0, 0};
        if (FAILED(dev->CreateBuffer(&d, nullptr, &b))) { have = 0; return false; }
        have = size;
        return true;
    }
    void upload(ID3D11Buffer* b, const void* data, unsigned bytes) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, data, bytes);
            ctx->Unmap(b, 0);
        }
    }
};

extern Renderer g_render;

// ---------------------------------------------------------------------------------------------------------------
// textures: every P_Map gets a B8G8R8A8 texture (the byte order of D3D8's A8R8G8B8, the engine's image format)

struct Texture {
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    unsigned width = 0, height = 0, levels = 0;

    void release() {
        if (srv) { srv->Release(); srv = nullptr; }
        if (tex) { tex->Release(); tex = nullptr; }
        width = height = levels = 0;
    }
    bool create(unsigned w, unsigned h, unsigned lv) {
        release();
        if (!g_render.dev || !w || !h) return false;
        unsigned full = 1;
        for (unsigned s = w > h ? w : h; s > 1; s >>= 1) ++full;
        if (!lv || lv > full) lv = full;
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w;
        d.Height = h;
        d.MipLevels = lv;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_render.dev->CreateTexture2D(&d, nullptr, &tex))) return false;
        g_render.dev->CreateShaderResourceView(tex, nullptr, &srv);
        width = w;
        height = h;
        levels = lv;
        return srv != nullptr;
    }
    void upload(unsigned level, const void* bgra, unsigned pitch) {
        if (tex && level < levels) g_render.ctx->UpdateSubresource(tex, level, nullptr, bgra, pitch, 0);
    }
    // level 0 from 32-bit pixels of any size (bilinear when sizes differ, as D3DXLoadSurface with a filter), then
    // the mip chain with a 2x2 box filter (the original: D3DXFilterTexture(..., D3DX_FILTER_BOX))
    void fill(const uint8_t* src, unsigned sw, unsigned sh, unsigned spitch) {
        if (!tex) return;
        std::vector<uint8_t> cur((size_t)width * height * 4);
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                uint8_t* d = &cur[((size_t)y * width + x) * 4];
                if (sw == width && sh == height) {
                    memcpy(d, src + (size_t)y * spitch + x * 4, 4);
                    continue;
                }
                float fx = (x + 0.5f) * sw / width - 0.5f, fy = (y + 0.5f) * sh / height - 0.5f;
                int x0 = fx < 0 ? 0 : (int)fx, y0 = fy < 0 ? 0 : (int)fy;
                int x1 = x0 + 1 < (int)sw ? x0 + 1 : x0, y1 = y0 + 1 < (int)sh ? y0 + 1 : y0;
                float ax = fx - x0, ay = fy - y0;
                if (ax < 0) ax = 0;
                if (ay < 0) ay = 0;
                for (int c = 0; c < 4; ++c) {
                    float a = src[(size_t)y0 * spitch + x0 * 4 + c] * (1 - ax) + src[(size_t)y0 * spitch + x1 * 4 + c] * ax;
                    float b = src[(size_t)y1 * spitch + x0 * 4 + c] * (1 - ax) + src[(size_t)y1 * spitch + x1 * 4 + c] * ax;
                    d[c] = (uint8_t)(a * (1 - ay) + b * ay + 0.5f);
                }
            }
        upload(0, cur.data(), width * 4);
        unsigned w = width, h = height;
        for (unsigned lv = 1; lv < levels; ++lv) {
            unsigned nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
            std::vector<uint8_t> next((size_t)nw * nh * 4);
            for (unsigned y = 0; y < nh; ++y)
                for (unsigned x = 0; x < nw; ++x)
                    for (int c = 0; c < 4; ++c) {
                        unsigned xa = x * 2 < w ? x * 2 : w - 1, xb = x * 2 + 1 < w ? x * 2 + 1 : xa;
                        unsigned ya = y * 2 < h ? y * 2 : h - 1, yb = y * 2 + 1 < h ? y * 2 + 1 : ya;
                        unsigned s = cur[((size_t)ya * w + xa) * 4 + c] + cur[((size_t)ya * w + xb) * 4 + c] +
                                     cur[((size_t)yb * w + xa) * 4 + c] + cur[((size_t)yb * w + xb) * 4 + c];
                        next[((size_t)y * nw + x) * 4 + c] = (uint8_t)((s + 2) / 4);
                    }
            upload(lv, next.data(), nw * 4);
            cur.swap(next);
            w = nw;
            h = nh;
        }
    }
};
