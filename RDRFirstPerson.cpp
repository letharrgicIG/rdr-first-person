// RDR First Person v1.0.1 (no C runtime, no external libraries)
// V switches between first person and the normal camera. One game build only, see README.md.
typedef unsigned long long u64; typedef unsigned int u32; typedef unsigned char u8;
typedef void* HANDLE; typedef int BOOL;
#define WINAPI __stdcall
extern "C" {
__declspec(dllimport) void* WINAPI GetModuleHandleA(const char*);
__declspec(dllimport) HANDLE WINAPI CreateThread(void*, u64, u32 (WINAPI*)(void*), void*, u32, u32*);
__declspec(dllimport) void WINAPI Sleep(u32);
__declspec(dllimport) void* WINAPI VirtualAlloc(void*, u64, u32, u32);
__declspec(dllimport) BOOL WINAPI VirtualProtect(void*, u64, u32, u32*);
__declspec(dllimport) BOOL WINAPI FlushInstructionCache(HANDLE, const void*, u64);
__declspec(dllimport) HANDLE WINAPI GetCurrentProcess(void);
__declspec(dllimport) void WINAPI OutputDebugStringA(const char*);
__declspec(dllimport) BOOL WINAPI DisableThreadLibraryCalls(void*);
__declspec(dllimport) short WINAPI GetAsyncKeyState(int);
__declspec(dllimport) BOOL WINAPI ReadProcessMemory(HANDLE, const void*, void*, u64, u64*);
__declspec(dllimport) void* WINAPI AddVectoredExceptionHandler(u32, long (WINAPI*)(void*));
__declspec(dllimport) u32 WINAPI GetModuleFileNameA(void*, char*, u32);
__declspec(dllimport) HANDLE WINAPI CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
__declspec(dllimport) BOOL WINAPI ReadFile(HANDLE, void*, u32, u32*, void*);
__declspec(dllimport) BOOL WINAPI CloseHandle(HANDLE);
int _fltused = 0;
}

static u64 g_base = 0;
static volatile int g_enabled = 0;

static const u32 V42_IMAGE_SIZE   = 1516160512u;
static const u64 OFF_FRAME_COPY   = 0x394DE0;
static const u64 OFF_CAM_MANAGER  = 0x2C45738;
static const u64 CAM_FRAME_OFFSET = 0x190;
static const u64 FRAME_POS_OFFSET = 0x70;

typedef long long (*FrameCopy_t)(void*, const void*);
static FrameCopy_t g_orig = 0;
extern "C" { u64 g_origAddr = 0; }

// --- diagnostics ---
static volatile long long g_calls = 0, g_matched = 0;
static volatile u64 g_camSrc = 0;
static volatile u64 g_dsts[8]; static volatile long long g_dstCount[8];
static void NoteDst(u64 d)
{
    for (int i = 0; i < 8; i++) { if (g_dsts[i] == d) { g_dstCount[i]++; return; } }
    for (int i = 0; i < 8; i++) { if (g_dsts[i] == 0) { g_dsts[i] = d; g_dstCount[i] = 1; return; } }
}
static char* Hex(char* p, u64 v) { const char* h = "0123456789ABCDEF"; *p++='0'; *p++='x'; for (int i = 15; i >= 0; i--) *p++ = h[(v >> (i*4)) & 15]; return p; }
static char* Dec(char* p, long long v) { char t[24]; int n = 0; if (v < 0) { *p++='-'; v = -v; } do { t[n++] = '0' + (char)(v % 10); v /= 10; } while (v); while (n) *p++ = t[--n]; return p; }
static char* Str(char* p, const char* s) { while (*s) *p++ = *s++; return p; }
static char* Flt(char* p, float f) { if (f < 0) { *p++='-'; f = -f; } long long w = (long long)f; p = Dec(p, w); *p++='.'; long long fr = (long long)((f - (float)w) * 100.0f); if (fr < 10) *p++='0'; return Dec(p, fr); }

static int bytesEqual(const u8* a, const u8* b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }

// Safe memory read: fails instead of crashing if the address isn't readable yet
static int SafeRead(u64 addr, void* out, u64 size)
{
    u64 got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void*)addr, out, size, &got) && got == size;
}

// Worked out on the key thread (never inside the hook), so the hook itself never dereferences game pointers
static volatile u64 g_activeFrame = 0;
static u64 FindActiveFrame()
{
    // camera manager: cams[] at +8, index of the camera actually in use at +0x48
    u64 mgr = 0, cam = 0; int idx = 0;
    if (!SafeRead(g_base + OFF_CAM_MANAGER, &mgr, 8) || !mgr) return 0;
    if (!SafeRead(mgr + 0x48, &idx, 4) || idx < 0 || idx > 64) return 0;
    if (!SafeRead(mgr + 8 + (u64)idx * 8, &cam, 8) || !cam) return 0;
    u64 frame = cam + CAM_FRAME_OFFSET;
    float test[3];
    if (!SafeRead(frame + FRAME_POS_OFFSET, test, sizeof(test))) return 0;
    return frame;
}

static volatile int g_dumpReq = 0;

// Camera frame layout (worked out from the v4 dump, row-vector matrices):
//  +0x40..+0x7F  world matrix (right, up, forward, position)   +0x140..+0x17F same again (w=1)
//  +0x180        view matrix (inverse world), translation row at +0x1B0
//  +0x1C0        projection
//  +0x100        view*proj, translation row at +0x130
//  +0x280        viewport,  +0x240 = view*proj*viewport (translation row +0x270)
//  +0x2C0/+0x3F0 frustum planes packed 4-wide (nx,ny,nz,d rows); +0x390 six planes one per row;
//  +0x430        near/far planes packed 4-wide
static inline float* F(u8* f, int off) { return (float*)(f + off); }

static void PlanesPacked(u8* f, int off, float dx, float dy, float dz)
{
    float* nx = F(f, off); float* ny = F(f, off + 0x10); float* nz = F(f, off + 0x20); float* d = F(f, off + 0x30);
    for (int i = 0; i < 4; i++) d[i] -= nx[i]*dx + ny[i]*dy + nz[i]*dz;
}

// Move the camera by (dx,dy,dz) world units and patch every matrix derived from its position.
static void MoveCamera(u8* f, float dx, float dy, float dz)
{
    if (*F(f, 0x54) <= 0.0f) return;              // skip the mirrored water-reflection camera
    float* r = F(f, 0x40); float* u = F(f, 0x50); float* fw = F(f, 0x60);
    F(f, 0x70)[0] += dx;  F(f, 0x70)[1] += dy;  F(f, 0x70)[2] += dz;
    F(f, 0x170)[0] += dx; F(f, 0x170)[1] += dy; F(f, 0x170)[2] += dz;
    // view translation changes by -(d . axis)
    float dt[3] = { -(dx*r[0] + dy*r[1] + dz*r[2]), -(dx*u[0] + dy*u[1] + dz*u[2]), -(dx*fw[0] + dy*fw[1] + dz*fw[2]) };
    float* vt = F(f, 0x1B0); vt[0] += dt[0]; vt[1] += dt[1]; vt[2] += dt[2];
    // view*proj translation row changes by dt * P
    float* P = F(f, 0x1C0); float dvp[4];
    for (int k = 0; k < 4; k++) dvp[k] = dt[0]*P[k] + dt[1]*P[4 + k] + dt[2]*P[8 + k];
    float* vpt = F(f, 0x130); for (int k = 0; k < 4; k++) vpt[k] += dvp[k];
    // view*proj*viewport translation row changes by dvp * Viewport
    float* Vp = F(f, 0x280); float* vppt = F(f, 0x270);
    for (int k = 0; k < 4; k++) vppt[k] += dvp[0]*Vp[k] + dvp[1]*Vp[4 + k] + dvp[2]*Vp[8 + k] + dvp[3]*Vp[12 + k];
    // culling planes
    PlanesPacked(f, 0x2C0, dx, dy, dz);
    PlanesPacked(f, 0x3F0, dx, dy, dz);
    PlanesPacked(f, 0x430, dx, dy, dz);
    for (int i = 0; i < 6; i++) { float* p = F(f, 0x390 + i*0x10); p[3] -= p[0]*dx + p[1]*dy + p[2]*dz; }
}

static volatile float g_lastPos[3];
static float g_lineC[3], g_lineF[3];
static volatile float g_downPush = 0.35f;
static volatile float g_conv = 12.0f;
static u64 g_self = 0;
static volatile int g_zoomed = 0, g_state = 0;
static u64 g_lastAf = 0;
static int g_cfgAimThird = 1, g_cfgTuning = 0, g_cfgLog = 0, g_cfgKey = 'V', g_cfgPadToggle = 1;
static volatile float g_baseZoom = 0.0f, g_aimT = 0.0f, g_aimBack = 0.4f;
static volatile float g_fwd = 0.15f, g_up = 0.0f, g_side = 0.0f;


static inline float Sqrt(float x) { float r; __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x)); return r; }
static inline void Cross(const float* a, const float* b, float* o) { o[0] = a[1]*b[2]-a[2]*b[1]; o[1] = a[2]*b[0]-a[0]*b[2]; o[2] = a[0]*b[1]-a[1]*b[0]; }
static inline float Dot(const float* a, const float* b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
static inline int Norm(float* v) { float l = Dot(v, v); if (l < 1e-8f) return 0; l = 1.0f / Sqrt(l); v[0]*=l; v[1]*=l; v[2]*=l; return 1; }

// Re-place a camera plane (nx,ny,nz,d with n.x+d=0) from the old camera pose to the new one.
static void MovePlane(float* nx, float* ny, float* nz, float* d, const float* oR, const float* oU, const float* oB, const float* oP,
                      const float* nR, const float* nU, const float* nB, const float* nP)
{
    float n[3] = { *nx, *ny, *nz };
    float lx = Dot(n, oR), ly = Dot(n, oU), lz = Dot(n, oB);
    float dl = *d + Dot(n, oP);
    float m[3] = { lx*nR[0]+ly*nU[0]+lz*nB[0], lx*nR[1]+ly*nU[1]+lz*nB[1], lx*nR[2]+ly*nU[2]+lz*nB[2] };
    *nx = m[0]; *ny = m[1]; *nz = m[2]; *d = dl - Dot(m, nP);
}

// Put the camera at newPos looking along newFwd and rebuild every matrix derived from the pose.
static void SetPose(u8* f, const float* newPos, const float* newFwd)
{
    float oR[3], oU[3], oB[3], oP[3];
    for (int k = 0; k < 3; k++) { oR[k] = F(f,0x40)[k]; oU[k] = F(f,0x50)[k]; oB[k] = F(f,0x60)[k]; oP[k] = F(f,0x70)[k]; }
    float nB[3] = { -newFwd[0], -newFwd[1], -newFwd[2] };
    if (!Norm(nB)) return;
    float nR[3]; Cross(oU, nB, nR); if (!Norm(nR)) return;      // r = u x b
    float nU[3]; Cross(nB, nR, nU); Norm(nU);                    // u = b x r
    const float* nP = newPos;
    // world matrices
    for (int k = 0; k < 3; k++)
    {
        F(f,0x40)[k] = nR[k]; F(f,0x50)[k] = nU[k]; F(f,0x60)[k] = nB[k]; F(f,0x70)[k] = nP[k];
        F(f,0x140)[k] = nR[k]; F(f,0x150)[k] = nU[k]; F(f,0x160)[k] = nB[k]; F(f,0x170)[k] = nP[k];
    }
    // view = inverse world (rotation transposed, translation -p.axis)
    float V[16] = { nR[0], nU[0], nB[0], 0,  nR[1], nU[1], nB[1], 0,  nR[2], nU[2], nB[2], 0,
                    -Dot(nP,nR), -Dot(nP,nU), -Dot(nP,nB), 1 };
    for (int i = 0; i < 16; i++) F(f,0x180)[i] = V[i];
    float* P = F(f,0x1C0); float* Vp = F(f,0x280);
    float VP[16], VP0[16], VPP[16];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++)
    {
        float a = 0, b0 = 0;
        for (int k = 0; k < 4; k++) { a += V[i*4+k]*P[k*4+j]; b0 += (i == 3 ? (k == 3 ? 1.0f : 0.0f) : V[i*4+k])*P[k*4+j]; }
        VP[i*4+j] = a; VP0[i*4+j] = b0;
    }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++)
    { float a = 0; for (int k = 0; k < 4; k++) a += VP[i*4+k]*Vp[k*4+j]; VPP[i*4+j] = a; }
    for (int i = 0; i < 16; i++) { F(f,0x100)[i] = VP[i]; F(f,0xC0)[i] = VP0[i]; F(f,0x240)[i] = VPP[i]; }
    // culling planes follow the camera
    int packs[3] = { 0x2C0, 0x3F0, 0x430 };
    for (int q = 0; q < 3; q++)
        for (int i = 0; i < 4; i++)
            MovePlane(&F(f,packs[q])[i], &F(f,packs[q]+0x10)[i], &F(f,packs[q]+0x20)[i], &F(f,packs[q]+0x30)[i], oR,oU,oB,oP, nR,nU,nB,nP);
    for (int i = 0; i < 6; i++) { float* p = F(f, 0x390 + i*0x10); MovePlane(&p[0], &p[1], &p[2], &p[3], oR,oU,oB,oP, nR,nU,nB,nP); }
}

extern "C" void PreHook(void* dst, const void* src)
{
    u64 af = g_activeFrame;
    if (af && (u64)src == af)
    {
        g_matched++; g_camSrc = (u64)dst;
        // move the live camera frame itself (the game rebuilds it every frame), once per frame
        float* p = (float*)((u8*)src + 0x70);
        if (!(p[0] == g_lastPos[0] && p[1] == g_lastPos[1] && p[2] == g_lastPos[2]))
        {
            float* b0 = (float*)((u8*)src + 0x60);
            for (int k = 0; k < 3; k++) { g_lineC[k] = p[k]; g_lineF[k] = -b0[k]; }
        }
        if (g_enabled && !(p[0] == g_lastPos[0] && p[1] == g_lastPos[1] && p[2] == g_lastPos[2]))
        {
            // John's head: *(*(*(cam+0x38)+0x98)+0x600)  (found by the wide scan; leads the smoothed
            // camera target when moving). Fall back to the follow target + 0.62 if the chain is missing.
            u64 cam = af - CAM_FRAME_OFFSET, q1 = 0, q2 = 0, tgtObj = 0; float H[3]; int ok = 0;
            if (SafeRead(cam + 0x38, &q1, 8) && q1 && SafeRead(q1 + 0x98, &q2, 8) && q2 && SafeRead(q2 + 0x600, H, sizeof(H))) ok = 1;
            else if (SafeRead(cam + 0x3C8, &tgtObj, 8) && tgtObj && SafeRead(tgtObj + 0xD70, H, sizeof(H))) { H[1] += 0.62f; ok = 1; }
            if (!ok) g_state = 3;
            if (ok)
            {
                float* fz = (float*)((u8*)src + 0x60);
                float* rx = (float*)((u8*)src + 0x40);
                float F = g_fwd, U = g_up, S = g_side;
                float want[3];
                for (int k = 0; k < 3; k++) want[k] = H[k] - fz[k]*F + rx[k]*S;
                want[1] += U;
                // looking down: slide the camera forward (horizontally) so it clears his neck and chest
                float vx = -fz[0], vy = -fz[1], vz = -fz[2];
                float down = vy < 0 ? -vy : 0.0f;
                float hl = vx*vx + vz*vz;
                if (down > 0 && hl > 0.01f)
                {
                    // fast inverse sqrt-free normalisation: hl in (0,1], use a couple of Newton steps
                    float inv = 1.0f; for (int it = 0; it < 20; it++) inv = inv * (1.5f - 0.5f * hl * inv * inv);
                    float push = g_downPush * down;
                    want[0] += vx * inv * push; want[2] += vz * inv * push;
                }
                float dx = want[0] - p[0], dy = want[1] - p[1], dz = want[2] - p[2];
                // only when the camera is near John (skips cutscene / scripted cameras)
                if (af != g_lastAf) { g_lastAf = af; g_baseZoom = 0; g_aimT = 0; }
                if (!(dx*dx + dy*dy + dz*dz < 15.0f*15.0f)) { g_baseZoom = 0; g_aimT = 0; g_state = 2; }
                else
                {
                    g_state = 1;
                    // keep the crosshair honest: look from the head at the point the game's camera
                    // is aiming at (g_conv metres down its view line)
                    float aim[3] = { p[0] + vx*g_conv, p[1] + vy*g_conv, p[2] + vz*g_conv };
                    float nf[3] = { aim[0] - want[0], aim[1] - want[1], aim[2] - want[2] };
                    Norm(nf);
                    // Aiming? The game zooms in, so the projection's x scale goes up. Track the normal
                    // (un-zoomed) value and blend toward an "on the aim line" camera while zoomed.
                    float p0 = *(float*)((u8*)src + 0x1C0);
                    if (g_baseZoom <= 0 || p0 < g_baseZoom) g_baseZoom = p0;
                    else g_baseZoom += (p0 - g_baseZoom) * 0.001f;
                    g_zoomed = (p0 > g_baseZoom * 1.06f);
                    float tgt = (g_cfgAimThird && g_zoomed) ? 1.0f : 0.0f;
                    g_aimT += (tgt - g_aimT) * 0.2f;
                    float t = g_aimT;
                    if (t > 0.001f)
                    {
                        // aiming: ease back to the game's own camera (exact aiming, no clipping)
                        float v[3] = { vx, vy, vz };
                        for (int k = 0; k < 3; k++) { want[k] += (p[k] - want[k]) * t; nf[k] += (v[k] - nf[k]) * t; }
                    }
                    if (t > 0.995f) { /* fully third person: leave the game's camera untouched */ }
                    else
                    SetPose((u8*)src, want, nf);
                }
            }
            g_lastPos[0] = p[0]; g_lastPos[1] = p[1]; g_lastPos[2] = p[2];
        }
    }
    g_calls++;
}


// The game calls the frame copy with a custom convention: callers keep using r8 etc. after it
// returns (the original only touches rax/rcx/rdx). So save every volatile register, run our
// C code, restore them, and jump straight into the original copy.
extern "C" __attribute__((naked)) void HookWrapper()
{
    __asm__ volatile(
        "pushq %rax\n pushq %rcx\n pushq %rdx\n pushq %r8\n pushq %r9\n pushq %r10\n pushq %r11\n"
        "subq $0x80, %rsp\n"
        "movdqu %xmm0, 0x20(%rsp)\n movdqu %xmm1, 0x30(%rsp)\n movdqu %xmm2, 0x40(%rsp)\n"
        "movdqu %xmm3, 0x50(%rsp)\n movdqu %xmm4, 0x60(%rsp)\n movdqu %xmm5, 0x70(%rsp)\n"
        "callq PreHook\n"
        "movdqu 0x20(%rsp), %xmm0\n movdqu 0x30(%rsp), %xmm1\n movdqu 0x40(%rsp), %xmm2\n"
        "movdqu 0x50(%rsp), %xmm3\n movdqu 0x60(%rsp), %xmm4\n movdqu 0x70(%rsp), %xmm5\n"
        "addq $0x80, %rsp\n"
        "popq %r11\n popq %r10\n popq %r9\n popq %r8\n popq %rdx\n popq %rcx\n popq %rax\n"
        "jmpq *g_origAddr(%rip)\n");
}

// Scan the active camera object (and one level of pointers inside it) for a position
// near where John's head should be, so we can lock onto the real target.
static void LogHit(const char* tag, u64 ptrOff, u64 off, float* v, float d2)
{
    char b[200]; char* p = b; p = Str(p, "[RDRFirstPerson] HIT "); p = Str(p, tag);
    p = Str(p, " ptr+"); p = Hex(p, ptrOff); p = Str(p, " off+"); p = Hex(p, off);
    p = Str(p, " = "); p = Flt(p, v[0]); *p++=','; p = Flt(p, v[1]); *p++=','; p = Flt(p, v[2]);
    p = Str(p, " d2="); p = Flt(p, d2); p = Str(p, "\n"); *p = 0; OutputDebugStringA(b);
}
static int ScanBlock(const char* tag, u64 ptrOff, u64 base, u64 size, const float* t, int budget)
{
    static float buf[0x4000 / 4];
    if (size > sizeof(buf)) size = sizeof(buf);
    if (!SafeRead(base, buf, size)) return budget;
    for (u64 i = 0; i + 3 <= size / 4 && budget > 0; i++)
    {
        float dx = buf[i] - t[0], dy = buf[i+1] - t[1], dz = buf[i+2] - t[2];
        float d2 = dx*dx + dy*dy + dz*dz;
        if (d2 < 2.25f) { LogHit(tag, ptrOff, i * 4, &buf[i], d2); budget--; }
    }
    return budget;
}
// Wide scan: walk pointers two levels deep from the camera object and the follow-target object,
// and log every 3-float vector within 4 m (horizontally) of the follow target.
static u64 g_seen[4096]; static int g_seenN; static int g_reads; static int g_hits;
static int Seen(u64 q) { for (int i = 0; i < g_seenN; i++) if (g_seen[i] == q) return 1; if (g_seenN < 4096) g_seen[g_seenN++] = q; return 0; }
static void ScanObj(const char* path, u64 obj, const float* t, int depth)
{
    static float bufs[3][0x1000 / 4];
    if (g_reads >= 4000 || g_hits >= 400) return;
    float* buf = bufs[depth];
    g_reads++;
    if (!SafeRead(obj, buf, 0x1000)) return;
    for (int i = 0; i + 3 <= 0x1000 / 4 && g_hits < 400; i++)
    {
        float wx = buf[i] - g_lineC[0], wy = buf[i+1] - g_lineC[1], wz = buf[i+2] - g_lineC[2];
        float along = wx*g_lineF[0] + wy*g_lineF[1] + wz*g_lineF[2];
        float perp2 = wx*wx + wy*wy + wz*wz - along*along;
        if (along > 2.5f && along < 800.0f && perp2 < 0.09f + along*along*0.0004f)
        {
            char b[220]; char* p = b; p = Str(p, "[RDRFirstPerson] W "); p = Str(p, path); p = Str(p, " +"); p = Hex(p, (u64)i * 4);
            p = Str(p, " = "); p = Flt(p, buf[i]); *p++=','; p = Flt(p, buf[i+1]); *p++=','; p = Flt(p, buf[i+2]); p = Str(p, " dist="); p = Flt(p, along);
            p = Str(p, "\n"); *p = 0; OutputDebugStringA(b); g_hits++;
        }
    }
    if (depth >= 2) return;
    u64* ptrs = (u64*)buf;
    static u64 locals[3][0x1000 / 8]; u64* local = locals[depth];
    for (int i = 0; i < 0x1000 / 8; i++) local[i] = ptrs[i];
    for (int i = 0; i < 0x1000 / 8; i++)
    {
        u64 q = local[i];
        if (q < 0x10000 || q > 0x7FFFFFFFFFFF || (q & 7) || Seen(q)) continue;
        char np[96]; char* p = np; p = Str(p, path); *p++ = '>'; p = Hex(p, (u64)i * 8); *p = 0;
        // shorten: keep only last 70 chars
        ScanObj(np, q, t, depth + 1);
    }
}
static void HeadScan(u64 af)
{
    if (!af) return;
    u64 cam = af - CAM_FRAME_OFFSET, tgtObj = 0; float T[3];
    if (!SafeRead(cam + 0x3C8, &tgtObj, 8) || !tgtObj || !SafeRead(tgtObj + 0xD70, T, sizeof(T))) { OutputDebugStringA("[RDRFirstPerson] no target\n"); return; }
    char b[160]; char* p = b; p = Str(p, "[RDRFirstPerson] target "); p = Flt(p, T[0]); *p++=','; p = Flt(p, T[1]); *p++=','; p = Flt(p, T[2]);
    p = Str(p, "\n"); *p = 0; OutputDebugStringA(b);
    g_seenN = 0; g_reads = 0; g_hits = 0;
    p = b; p = Str(p, "[RDRFirstPerson] aim line from "); p = Flt(p, g_lineC[0]); *p++=','; p = Flt(p, g_lineC[1]); *p++=','; p = Flt(p, g_lineC[2]);
    p = Str(p, " zoomed="); p = Dec(p, g_zoomed); p = Str(p, "\n"); *p = 0; OutputDebugStringA(b);
    u64 q1 = 0, q2 = 0; SafeRead(cam + 0x38, &q1, 8); if (q1) SafeRead(q1 + 0x98, &q2, 8);
    Seen(cam); Seen(tgtObj); if (q1) Seen(q1); if (q2) Seen(q2);
    ScanObj("T", tgtObj, T, 0);
    ScanObj("C", cam, T, 0);
    if (q1) ScanObj("Q1", q1, T, 0);
    if (q2) ScanObj("Q2", q2, T, 0);
    p = b; p = Str(p, "[RDRFirstPerson] scan done reads="); p = Dec(p, g_reads); p = Str(p, " hits="); p = Dec(p, g_hits); p = Str(p, "\n"); *p = 0; OutputDebugStringA(b);
}

static void DumpFrame(u64 af)
{
    static float fr[0x480 / 4];
    if (!af || !SafeRead(af, fr, sizeof(fr))) { OutputDebugStringA("[RDRFirstPerson] dump failed\n"); return; }
    char buf[256];
    for (int row = 0; row < 0x480 / 16; row++)
    {
        char* p = buf; p = Str(p, "[RDRFirstPerson] D+"); p = Hex(p, (u64)row * 16); *p++=':';
        for (int c = 0; c < 4; c++) { *p++=' '; p = Flt(p, fr[row*4+c]); }
        p = Str(p, "\n"); *p = 0; OutputDebugStringA(buf);
    }
}

// ---- settings file (RDRFirstPerson.ini next to the .asi) ----
static float ParseF(const char* p)
{
    float sign = 1, v = 0, scale = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
    for (; *p; p++)
    {
        if (*p >= '0' && *p <= '9') { if (scale == 0) v = v*10 + (*p - '0'); else { v += (*p - '0') * scale; scale *= 0.1f; } }
        else if (*p == '.' && scale == 0) scale = 0.1f;
        else break;
    }
    return v * sign;
}
static int KeyIs(const char* line, const char* key)
{
    while (*key) { char a = *line, b = *key; if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (a != b) return 0; line++; key++; }
    while (*line == ' ' || *line == '\t') line++;
    return *line == '=';
}
static void LoadSettings()
{
    char path[520]; u32 n = GetModuleFileNameA((void*)g_self, path, 512);
    if (!n || n > 510) return;
    int dot = n; while (dot > 0 && path[dot] != '.') dot--;
    if (dot <= 0) return;
    path[dot+1] = 'i'; path[dot+2] = 'n'; path[dot+3] = 'i'; path[dot+4] = 0;
    HANDLE h = CreateFileA(path, 0x80000000 /*GENERIC_READ*/, 1, 0, 3 /*OPEN_EXISTING*/, 0x80, 0);
    if (h == (HANDLE)(long long)-1) { OutputDebugStringA("[RDRFirstPerson] no .ini found, using defaults\n"); return; }
    static char txt[8192]; u32 got = 0;
    ReadFile(h, txt, sizeof(txt) - 1, &got, 0); CloseHandle(h); txt[got] = 0;
    char* line = txt;
    while (*line)
    {
        char* e = line; while (*e && *e != '\n') e++;
        char save = *e; *e = 0;
        char* l = line; while (*l == ' ' || *l == '\t') l++;
        if (*l && *l != ';' && *l != '#' && *l != '[')
        {
            char* eq = l; while (*eq && *eq != '=') eq++;
            if (*eq == '=')
            {
                float v = ParseF(eq + 1);
                if (KeyIs(l, "Forward")) g_fwd = v;
                else if (KeyIs(l, "Height")) g_up = v;
                else if (KeyIs(l, "Side")) g_side = v;
                else if (KeyIs(l, "LookDownPush")) g_downPush = v;
                else if (KeyIs(l, "AimDistance")) g_conv = v;
                else if (KeyIs(l, "ThirdPersonWhenAiming")) g_cfgAimThird = (int)v;
                else if (KeyIs(l, "StartInFirstPerson")) g_enabled = (int)v;
                else if (KeyIs(l, "ToggleKey")) { char* q = eq + 1; while (*q == ' ') q++; if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X')) { int k = 0; for (q += 2; *q; q++) { int d = (*q >= '0' && *q <= '9') ? *q - '0' : (*q >= 'a' && *q <= 'f') ? *q - 'a' + 10 : (*q >= 'A' && *q <= 'F') ? *q - 'A' + 10 : -1; if (d < 0) break; k = k*16 + d; } if (k) g_cfgKey = k; } else if (*q >= 'a' && *q <= 'z') g_cfgKey = *q - 32; else if (*q > ' ') g_cfgKey = *q; }
                else if (KeyIs(l, "TuningKeys")) g_cfgTuning = (int)v;
                else if (KeyIs(l, "DebugLog")) g_cfgLog = (int)v;
            }
        }
        *e = save; line = *e ? e + 1 : e;
    }
    OutputDebugStringA("[RDRFirstPerson] settings loaded from .ini\n");
}

static void LogTuning()
{
    char b[200]; char* p = b; p = Str(p, "[RDRFirstPerson] Forward="); p = Flt(p, g_fwd);
    p = Str(p, " Height="); p = Flt(p, g_up); p = Str(p, " Side="); p = Flt(p, g_side);
    p = Str(p, " LookDownPush="); p = Flt(p, g_downPush); p = Str(p, " AimDistance="); p = Flt(p, g_conv);
    p = Str(p, "\n"); *p = 0; OutputDebugStringA(b);
}

static u32 WINAPI KeyThread(void*)
{
    int vWas = 0, tick = 0;
    float d0f = g_fwd, d0u = g_up, d0s = g_side, d0p = g_downPush, d0c = g_conv;
    for (;;)
    {
        g_activeFrame = FindActiveFrame();
        int v = (GetAsyncKeyState(g_cfgKey) & 0x8000) != 0;
        if (v && !vWas) { g_enabled = !g_enabled; g_baseZoom = 0; g_aimT = 0; OutputDebugStringA(g_enabled ? "[RDRFirstPerson] first person ON\n" : "[RDRFirstPerson] first person OFF\n"); }
        vWas = v;
        if (g_cfgTuning)
        {
            static int kWas[11];
            static const int keys[11] = { 0x26, 0x28, 0x27, 0x25, 0x30, 0xDD, 0xDB, 0xDE, 0xBA, 0xBB, 0xBD };   // Up Down Right Left 0 ] [ ' ; = -
            for (int k = 0; k < 11; k++)
            {
                int d = (GetAsyncKeyState(keys[k]) & 0x8000) != 0;
                if (d && !kWas[k])
                {
                    if (k == 0) g_fwd += 0.05f; else if (k == 1) g_fwd -= 0.05f;
                    else if (k == 2) g_up += 0.05f; else if (k == 3) g_up -= 0.05f;
                    else if (k == 4) { g_fwd = d0f; g_up = d0u; g_side = d0s; g_downPush = d0p; g_conv = d0c; }
                    else if (k == 5) g_side += 0.05f; else if (k == 6) g_side -= 0.05f;
                    else if (k == 7) g_downPush += 0.05f; else if (k == 8) g_downPush -= 0.05f;
                    else if (k == 9) g_conv += 2.0f; else if (g_conv > 3.0f) g_conv -= 2.0f;
                    LogTuning();
                }
                kWas[k] = d;
            }
        }
        Sleep(15);
        if (g_cfgLog && ++tick >= 200)
        {
            tick = 0;
            char buf[256]; char* p = buf;
            p = Str(p, "[RDRFirstPerson] frames="); p = Dec(p, g_matched);
            p = Str(p, " on="); p = Dec(p, g_enabled); p = Str(p, " aiming="); p = Dec(p, g_zoomed); p = Str(p, " state="); p = Dec(p, g_state); p = Str(p, " zoomBase="); p = Flt(p, g_baseZoom); p = Str(p, " blend="); p = Flt(p, g_aimT);
            p = Str(p, "\n"); *p = 0; OutputDebugStringA(buf);
            g_calls = 0; g_matched = 0;
        }
    }
}

static void WriteAbsJmp(u8* at, u64 to)
{
    // jmp qword ptr [rip+0] ; dq to
    at[0] = 0xFF; at[1] = 0x25; at[2] = 0; at[3] = 0; at[4] = 0; at[5] = 0;
    for (int i = 0; i < 8; i++) at[6 + i] = (u8)(to >> (8 * i));
}


static volatile long g_crashLogs = 0;
struct ExRec { u32 code, flags; u64 rec, addr; u32 nparams, pad; u64 info[15]; };
struct ExPtrs { ExRec* rec; u8* ctx; };
static long WINAPI CrashLogger(void* pv)
{
    ExPtrs* ep = (ExPtrs*)pv;
    u32 c = ep->rec->code;
    if (c != 0xC0000005 && c != 0xC000001D && c != 0xC0000094 && c != 0xC00000FD) return 0;
    if (g_crashLogs++ > 12) return 0;
    u64 a = ep->rec->addr;
    char b[300]; char* p = b; p = Str(p, "[RDRFirstPerson] EXCEPTION code="); p = Hex(p, c);
    if (a >= g_base && a < g_base + V42_IMAGE_SIZE) { p = Str(p, " at RDR.exe+"); p = Hex(p, a - g_base); }
    else if (g_self && a >= g_self && a < g_self + 0x10000) { p = Str(p, " at OUR MOD+"); p = Hex(p, a - g_self); }
    else { p = Str(p, " at "); p = Hex(p, a); }
    if (ep->rec->nparams >= 2) { p = Str(p, " access="); p = Hex(p, ep->rec->info[1]); }
    u64 rsp = *(u64*)(ep->ctx + 0x98);   // CONTEXT.Rsp
    p = Str(p, " fp="); p = Dec(p, g_enabled);
    p = Str(p, "\n"); *p = 0; OutputDebugStringA(b);
    // a few return addresses from the stack that point into the game
    p = b; p = Str(p, "[RDRFirstPerson] stack:");
    u64 st[64]; int n = 0;
    if (SafeRead(rsp, st, sizeof(st)))
        for (int i = 0; i < 64 && n < 8; i++)
            if (st[i] >= g_base && st[i] < g_base + V42_IMAGE_SIZE) { p = Str(p, " +"); p = Hex(p, st[i] - g_base); n++; }
    p = Str(p, "\n"); *p = 0; OutputDebugStringA(b);
    return 0;   // let the game handle/crash as normal
}

static u32 WINAPI InitThread(void*)
{
    AddVectoredExceptionHandler(1, CrashLogger);
    g_base = (u64)GetModuleHandleA(0);
    u8* b = (u8*)g_base;
    u32 peOff = *(u32*)(b + 0x3C);
    u32 imageSize = *(u32*)(b + peOff + 0x50);
    if (imageSize != V42_IMAGE_SIZE) { OutputDebugStringA("[RDRFirstPerson] wrong game version, not hooking\n"); return 0; }

    // First 16 bytes of the frame copy: mov eax,[rdx] / mov [rcx],eax / ... (position independent)
    static const u8 expected[16] = { 0x8B,0x02,0x89,0x01, 0x8B,0x42,0x04,0x89,0x41,0x04, 0x8B,0x42,0x08,0x89,0x41,0x08 };
    u8* target = b + OFF_FRAME_COPY;
    int ok = 0;
    for (int i = 0; i < 600; i++) { if (bytesEqual(target, expected, 16)) { ok = 1; break; } Sleep(100); }
    if (!ok) { OutputDebugStringA("[RDRFirstPerson] frame copy function not found, not hooking\n"); return 0; }

    // Trampoline: the 16 original bytes, then jump back to target+16
    u8* tramp = (u8*)VirtualAlloc(0, 64, 0x3000 /*MEM_COMMIT|MEM_RESERVE*/, 0x40 /*PAGE_EXECUTE_READWRITE*/);
    if (!tramp) { OutputDebugStringA("[RDRFirstPerson] VirtualAlloc failed\n"); return 0; }
    for (int i = 0; i < 16; i++) tramp[i] = target[i];
    WriteAbsJmp(tramp + 16, (u64)(target + 16));
    g_orig = (FrameCopy_t)tramp; g_origAddr = (u64)tramp;

    u32 oldProt;
    if (!VirtualProtect(target, 16, 0x40, &oldProt)) { OutputDebugStringA("[RDRFirstPerson] VirtualProtect failed\n"); return 0; }
    WriteAbsJmp(target, (u64)&HookWrapper);
    target[14] = 0x90; target[15] = 0x90;
    VirtualProtect(target, 16, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), target, 16);

    LoadSettings();
    OutputDebugStringA("[RDRFirstPerson] v1.0.1 loaded - press the toggle key (default V) for first person\n"); LogTuning();
    CreateThread(0, 0, KeyThread, 0, 0, 0);
    return 0;
}

extern "C" BOOL WINAPI DllMain(void* mod, u32 reason, void*)
{
    if (reason == 1) { g_self = (u64)mod; DisableThreadLibraryCalls(mod); CreateThread(0, 0, InitThread, 0, 0, 0); }
    return 1;
}
