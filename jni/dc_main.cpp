// dc_main.cpp — DontCrycheats OXIDE arm64 (merged + diagnostics)
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <ctime>
#include <GLES2/gl2.h>
#include <EGL/egl.h>
#include "profiles.h"

#define TAG "DC_"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

static const char* AIM_FLAG  = "/data/data/com.catsbit.oxidesurvivalisland/cache/aim_on";
static const char* ESP_FLAG  = "/data/data/com.catsbit.oxidesurvivalisland/cache/esp_on";
static const char* CONF_PATH = "/data/data/com.catsbit.oxidesurvivalisland/cache/offsets.conf";

static bool file_exists(const char* p){ return access(p, F_OK) == 0; }

struct V3 { float x,y,z; };
static inline V3 v3(float x,float y,float z){ return {x,y,z}; }
static inline V3 v3sub(V3 a, V3 b){ return {a.x-b.x,a.y-b.y,a.z-b.z}; }
static inline float v3len(V3 a){ return sqrtf(a.x*a.x+a.y*a.y+a.z*a.z); }

static uintptr_t find_module_base(const char* name){
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), f)){
        if (strstr(line, name)){
            unsigned long start = 0;
            if (sscanf(line, "%lx-", &start) == 1){
                if (!base || start < base) base = start;
            }
        }
    }
    fclose(f);
    return base;
}

static bool is_readable(uintptr_t addr, size_t len) {
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return false;
    char line[512];
    bool ok = false;
    while (fgets(line, sizeof(line), f)) {
        unsigned long start, end; char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) == 3) {
            if (perms[0] == 'r' && addr >= start && addr + len <= end) { ok = true; break; }
        }
    }
    fclose(f);
    return ok;
}

static const Profile* g_prof = nullptr;
static uintptr_t g_il2cpp_base = 0;
static uintptr_t g_unity_base = 0;
static void*     g_playerClass = nullptr;
static void*     g_staticFields = nullptr;
static bool      g_resolved = false;
static int       g_detect_attempts = 0;
static int       g_w = 0, g_h = 0;
static bool      g_aim = true, g_esp = true;

struct UnityCore {
    void* transformKlass = nullptr;
    void* getPositionM   = nullptr;
    void* cameraKlass    = nullptr;
    void* getMainM       = nullptr;
    void* worldToScreenM = nullptr;
};
static UnityCore g_uc;

struct IC {
    void* h = nullptr;
    void* (*domain_get)() = nullptr;
    void**(*domain_get_assemblies)(void*, size_t*) = nullptr;
    void* (*assembly_get_image)(void*) = nullptr;
    const char* (*image_get_name)(void*) = nullptr;
    void* (*class_from_name)(void*, const char*, const char*) = nullptr;
    void* (*class_get_method_from_name)(void*, const char*, int) = nullptr;
    void* (*runtime_invoke)(void*, void*, void**, void**) = nullptr;
    void* (*string_new)(const char*) = nullptr;
};
static IC g_ic;

static float g_cfg_fov = 180.0f;
static float g_cfg_smooth = 0.22f;
static float g_cfg_maxdist = 400.0f;
static float g_cfg_aim_jitter_deg = 0.25f;
static float g_esp_color[4] = {1.0f, 0.15f, 0.15f, 1.0f};
static float g_head_color[4] = {0.15f, 1.0f, 0.15f, 1.0f};

static void load_cfg(){
    FILE* f = fopen(CONF_PATH, "r");
    if (!f) return;
    char l[256];
    while (fgets(l, sizeof(l), f)){
        char* eq = strchr(l, '='); if (!eq) continue;
        *eq = 0; const char* k = l; const char* v = eq+1;
        if      (!strcmp(k,"AIM_FOV"))        g_cfg_fov = atof(v);
        else if (!strcmp(k,"AIM_SMOOTH"))     g_cfg_smooth = atof(v);
        else if (!strcmp(k,"AIM_MAX_DIST"))   g_cfg_maxdist = atof(v);
        else if (!strcmp(k,"AIM_RANDOM_DEG")) g_cfg_aim_jitter_deg = atof(v);
    }
    fclose(f);
}

static void* img_of_assembly(const char* needle){
    size_t n=0; void** asms = g_ic.domain_get_assemblies(g_ic.domain_get(), &n);
    for (size_t i=0;i<n;i++){
        void* img = g_ic.assembly_get_image(asms[i]);
        const char* nm = g_ic.image_get_name(img);
        if (nm && strstr(nm, needle)) return img;
    }
    return nullptr;
}

static bool il2cpp_bootstrap(){
    if (g_ic.h) return true;
    g_ic.h = dlopen("libil2cpp.so", RTLD_NOW);
    if (!g_ic.h){ LOGE("dlopen libil2cpp.so failed: %s", dlerror()); return false; }
    #define LD(n) g_ic.n = (decltype(g_ic.n))dlsym(g_ic.h, "il2cpp_" #n); \
        if(!g_ic.n) { LOGE("missing il2cpp_" #n); return false; }
    LD(domain_get) LD(domain_get_assemblies) LD(assembly_get_image)
    LD(image_get_name) LD(class_from_name) LD(class_get_method_from_name)
    LD(runtime_invoke)
    #undef LD
    g_ic.string_new = (decltype(g_ic.string_new))dlsym(g_ic.h, "il2cpp_string_new");
    return true;
}

static const Profile* detect_profile(){
    if (!g_il2cpp_base) g_il2cpp_base = find_module_base("libil2cpp.so");
    if (!g_il2cpp_base) { LOGE("libil2cpp base not found"); return nullptr; }
    const Profile* cands[2] = { &PROFILE_RELEASE, &PROFILE_BETA };
    for (const Profile* p : cands){
        uintptr_t slot_addr = g_il2cpp_base + p->playerTypeInfo;
        if (!is_readable(slot_addr, 8)) { LOGE("slot not readable for %s", p->tag); continue; }
        void* klass = *(void**)slot_addr;
        if (!klass) { LOGI("profile %s: slot null", p->tag); continue; }
        if (!is_readable((uintptr_t)klass + 0x10, 8)) { LOGI("profile %s: klass %p unreadable", p->tag, klass); continue; }
        const char* nm = *(const char**)((uintptr_t)klass + 0x10);
        LOGI("profile %s: klass=%p name=%s", p->tag, klass, nm ? nm : "(null)");
        if (nm && strncmp(nm, p->playerClassName, 12) == 0){
            LOGI("detected profile %s", p->tag);
            return p;
        }
    }
    return nullptr;
}

static bool resolve_class_methods(){
    if (!g_ic.h) return false;
    void* coreImg = img_of_assembly("UnityEngine.CoreModule");
    if (!coreImg) { LOGE("CoreModule not found"); return false; }
    g_uc.transformKlass = g_ic.class_from_name(coreImg, "UnityEngine", "Transform");
    if (g_uc.transformKlass)
        g_uc.getPositionM = g_ic.class_get_method_from_name(g_uc.transformKlass, "get_position", 0);
    g_uc.cameraKlass = g_ic.class_from_name(coreImg, "UnityEngine", "Camera");
    if (g_uc.cameraKlass){
        g_uc.getMainM = g_ic.class_get_method_from_name(g_uc.cameraKlass, "get_main", 0);
        g_uc.worldToScreenM = g_ic.class_get_method_from_name(g_uc.cameraKlass, "WorldToScreenPoint", 1);
    }
    return g_uc.getPositionM && g_uc.getMainM && g_uc.worldToScreenM;
}

static bool resolve_all(){
    if (g_resolved) return true;
    if (!il2cpp_bootstrap()) return false;
    if (!g_il2cpp_base) g_il2cpp_base = find_module_base("libil2cpp.so");
    if (!g_unity_base)  g_unity_base  = find_module_base("libunity.so");
    if (!g_il2cpp_base) return false;

    if (!g_prof){
        g_prof = detect_profile();
        if (!g_prof){
            if (++g_detect_attempts % 30 == 0)
                LOGE("profile detect failed, retrying (attempt %d)", g_detect_attempts);
            return false;
        }
    }
    if (!g_playerClass){
        g_playerClass = *(void**)(g_il2cpp_base + g_prof->playerTypeInfo);
        if (!g_playerClass) return false;
        g_staticFields = *(void**)((uintptr_t)g_playerClass + g_prof->staticFields);
        if (!g_staticFields) return false;
        LOGI("resolved: playerClass=%p staticFields=%p", g_playerClass, g_staticFields);
    }
    if (!g_uc.getPositionM){
        if (!resolve_class_methods()) return false;
    }
    g_resolved = true;
    LOGI("DontCrycheats OXIDE fully resolved on %s", g_prof->tag);
    return true;
}

static V3 invoke_get_position(void* transform){
    if (!transform) return {0,0,0};
    void* exc = nullptr;
    void* boxed = g_ic.runtime_invoke(g_uc.getPositionM, transform, nullptr, &exc);
    if (!boxed) return {0,0,0};
    float* p = (float*)((uintptr_t)boxed + 0x10);
    return { p[0], p[1], p[2] };
}

static void* invoke_camera_main(){
    void* exc = nullptr;
    return g_ic.runtime_invoke(g_uc.getMainM, nullptr, nullptr, &exc);
}

static bool invoke_world_to_screen(void* cam, V3 world, V3& out){
    if (!cam) return false;
    V3 arg = world;
    void* args[1] = { &arg };
    void* exc = nullptr;
    void* boxed = g_ic.runtime_invoke(g_uc.worldToScreenM, cam, args, &exc);
    if (!boxed) return false;
    float* p = (float*)((uintptr_t)boxed + 0x10);
    out = { p[0], p[1], p[2] };
    return true;
}

template <typename F>
static void for_each_player(F&& fn){
    if (!g_staticFields || !g_prof) return;
    void* list = *(void**)((uintptr_t)g_staticFields + g_prof->clientList);
    if (!list) return;
    void* items = *(void**)((uintptr_t)list + 0x10);
    int   size  = *(int*)((uintptr_t)list + 0x18);
    if (!items || size <= 0 || size > 512) return;
    void** data = (void**)((uintptr_t)items + 0x20);
    for (int i=0;i<size;i++){
        void* p = data[i];
        if (p) fn(p);
    }
}

static bool is_local(void* player){
    if (!g_prof) return false;
    return *(bool*)((uintptr_t)player + g_prof->localFlag);
}
static bool is_spawned(void* player){
    if (!g_prof) return false;
    return *(bool*)((uintptr_t)player + g_prof->clientSpawned);
}
static void* player_head_transform(void* player){
    if (!g_prof) return nullptr;
    void* proxy = *(void**)((uintptr_t)player + g_prof->playerModelProxy);
    if (!proxy) return nullptr;
    void* model = *(void**)((uintptr_t)proxy + g_prof->proxyModel);
    if (!model) return nullptr;
    return *(void**)((uintptr_t)model + g_prof->modelHead);
}

static inline uint32_t look_mask(uint32_t seed, int axis){
    uint32_t idx = ((seed >> 30) + (uint32_t)axis) & 3u;
    uint32_t key = seed * (0x9E3779B1u + (uint32_t)idx * 2u);
    key ^= key >> 15;
    key *= 0x2C1B3C6Du;
    return key ^ (key >> 12);
}
static void* look_array(void* lookCtrl){
    if (!lookCtrl || !g_prof) return nullptr;
    return *(void**)((uintptr_t)lookCtrl + g_prof->lookArray);
}
static uint32_t look_seed(void* lookCtrl){
    if (!lookCtrl || !g_prof) return 0;
    return *(uint32_t*)((uintptr_t)lookCtrl + g_prof->lookSeed);
}
static bool look_read(void* lookCtrl, int axis, float& outDeg){
    void* arr = look_array(lookCtrl);
    if (!arr) return false;
    uint32_t seed = look_seed(lookCtrl);
    uint32_t idx = ((seed >> 30) + (uint32_t)axis) & 3u;
    uint32_t enc = *(uint32_t*)((uintptr_t)arr + 0x20 + idx*4);
    uint32_t m = look_mask(seed, axis);
    uint32_t bits = enc ^ m;
    memcpy(&outDeg, &bits, 4);
    return true;
}
static bool look_write(void* lookCtrl, int axis, float deg){
    void* arr = look_array(lookCtrl);
    if (!arr) return false;
    uint32_t seed = look_seed(lookCtrl);
    uint32_t idx = ((seed >> 30) + (uint32_t)axis) & 3u;
    uint32_t bits; memcpy(&bits, &deg, 4);
    uint32_t m = look_mask(seed, axis);
    *(uint32_t*)((uintptr_t)arr + 0x20 + idx*4) = bits ^ m;
    return true;
}

static void* local_look_ctrl(void* localPlayer){
    if (!localPlayer || !g_prof) return nullptr;
    void* ctrl = *(void**)((uintptr_t)localPlayer + g_prof->lookCtrlFromPlayer);
    return ctrl;
}

static GLuint g_prog = 0, g_vbo = 0;
static GLint  g_locColor = -1;
static const char* VS = "attribute vec2 a; void main(){ gl_Position = vec4(a, 0.0, 1.0); }";
static const char* FS = "precision mediump float; uniform vec4 u_color; void main(){ gl_FragColor = u_color; }";

static GLuint compile(GLenum t, const char* s){
    GLuint sh = glCreateShader(t); glShaderSource(sh,1,&s,nullptr); glCompileShader(sh);
    return sh;
}
static void gl_overlay_init(){
    if (g_prog) return;
    GLuint vs = compile(GL_VERTEX_SHADER, VS);
    GLuint fs = compile(GL_FRAGMENT_SHADER, FS);
    g_prog = glCreateProgram();
    glAttachShader(g_prog, vs);
    glAttachShader(g_prog, fs);
    glBindAttribLocation(g_prog, 0, "a");
    glLinkProgram(g_prog);
    g_locColor = glGetUniformLocation(g_prog, "u_color");
    glGenBuffers(1, &g_vbo);
    LOGI("overlay gl ready");
}

struct GLState {
    GLint prog = 0, array_buf = 0;
    GLboolean blend = 0, depth = 0, cull = 0;
};
static GLState save_gl(){
    GLState s;
    glGetIntegerv(GL_CURRENT_PROGRAM, &s.prog);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s.array_buf);
    s.blend = glIsEnabled(GL_BLEND);
    s.depth = glIsEnabled(GL_DEPTH_TEST);
    s.cull  = glIsEnabled(GL_CULL_FACE);
    return s;
}
static void restore_gl(const GLState& s){
    glUseProgram((GLuint)s.prog);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)s.array_buf);
    if (!s.blend) glDisable(GL_BLEND); else glEnable(GL_BLEND);
    if (!s.depth) glDisable(GL_DEPTH_TEST); else glEnable(GL_DEPTH_TEST);
    if (!s.cull)  glDisable(GL_CULL_FACE); else glEnable(GL_CULL_FACE);
}
static void ndc_px(float px, float py, float& nx, float& ny){
    nx = (px / (float)g_w) * 2.0f - 1.0f;
    ny = 1.0f - (py / (float)g_h) * 2.0f;
}
static void draw_lines(const float* verts, int count, const float* rgba){
    if (count < 2) return;
    glUseProgram(g_prog);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, count * 2 * sizeof(float), verts, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glUniform4fv(g_locColor, 1, rgba);
    glDrawArrays(GL_LINES, 0, count);
    glDisableVertexAttribArray(0);
}
static void draw_box_px(float x, float y, float w, float h, const float* rgba){
    float nx[4], ny[4];
    float cx[4] = {x, x+w, x+w, x};
    float cy[4] = {y, y,   y+h, y+h};
    for (int i=0;i<4;i++) ndc_px(cx[i], cy[i], nx[i], ny[i]);
    float v[16];
    for (int i=0;i<4;i++){
        int j = (i+1)&3;
        v[i*4+0]=nx[i]; v[i*4+1]=ny[i];
        v[i*4+2]=nx[j]; v[i*4+3]=ny[j];
    }
    draw_lines(v, 8, rgba);
}
static void draw_line_screen(float x1,float y1,float x2,float y2,const float* rgba){
    float nx1,ny1,nx2,ny2;
    ndc_px(x1,y1,nx1,ny1);
    ndc_px(x2,y2,nx2,ny2);
    float v[4] = {nx1,ny1,nx2,ny2};
    draw_lines(v, 2, rgba);
}

struct BoneChain {
    void* head  = nullptr;
    void* torso = nullptr;
    void* hips  = nullptr;
    void* hands[2] = {nullptr,nullptr};
    void* feet[2]  = {nullptr,nullptr};
};

static void read_bone_chain(void* player, BoneChain& bc){
    if (!g_prof) return;
    void* proxy = *(void**)((uintptr_t)player + g_prof->playerModelProxy);
    if (!proxy) return;
    void* model = *(void**)((uintptr_t)proxy + g_prof->proxyModel);
    if (!model) return;
    void* anim = *(void**)((uintptr_t)model + g_prof->modelAnimation);
    if (!anim) return;
    void* ragdoll = *(void**)((uintptr_t)anim + g_prof->animationRagdoll);
    if (!ragdoll) return;
    void* partsPtr = *(void**)((uintptr_t)ragdoll + g_prof->ragdollParts);
    if (!partsPtr) return;

    void* items = *(void**)((uintptr_t)partsPtr + 0x10);
    int size = *(int*)((uintptr_t)partsPtr + 0x18);
    if (!items || size <= 0 || size > 64) return;
    void** parts = (void**)((uintptr_t)items + 0x20);

    auto tx = [&](int i)->void*{
        if (i < 0 || i >= size) return nullptr;
        void* part = parts[i];
        if (!part) return nullptr;
        return *(void**)((uintptr_t)part + g_prof->bodyPartTransform);
    };
    bc.head  = tx(0);
    bc.torso = tx(1);
    bc.hips  = tx(2);
    bc.hands[0] = tx(3);
    bc.hands[1] = tx(4);
    bc.feet[0]  = tx(5);
    bc.feet[1]  = tx(6);
}

static void render_esp_frame(void* cam, void* localPlayer){
    if (!cam || !g_prof) return;
    for_each_player([&](void* p){
        if (p == localPlayer) return;
        if (!is_spawned(p)) return;
        void* head = player_head_transform(p);
        V3 headWorld = invoke_get_position(head);
        if (headWorld.x == 0 && headWorld.y == 0 && headWorld.z == 0) return;
        V3 headScreen;
        if (!invoke_world_to_screen(cam, headWorld, headScreen)) return;
        if (headScreen.z <= 0.0f) return;
        float h = 220.0f / (1.0f + headScreen.z * 0.05f);
        if (h < 20) h = 20;
        if (h > 600) h = 600;
        float w = h * 0.45f;
        float x = headScreen.x - w * 0.5f;
        float y = headScreen.y - h * 0.15f;
        draw_box_px(x, y, w, h, g_esp_color);
        draw_box_px(headScreen.x - 6, headScreen.y - 6, 12, 12, g_head_color);

        BoneChain bc;
        read_bone_chain(p, bc);
        V3 pos[7];
        void* t[7] = {bc.head, bc.torso, bc.hips, bc.hands[0], bc.hands[1], bc.feet[0], bc.feet[1]};
        bool ok[7] = {false};
        V3 sp[7];
        for (int i=0;i<7;i++){
            if (!t[i]) continue;
            pos[i] = invoke_get_position(t[i]);
            if (invoke_world_to_screen(cam, pos[i], sp[i]) && sp[i].z > 0)
                ok[i] = true;
        }
        auto L = [&](int a, int b){
            if (ok[a] && ok[b]) draw_line_screen(sp[a].x, sp[a].y, sp[b].x, sp[b].y, g_head_color);
        };
        L(0,1); L(1,2);
        L(1,3); L(1,4);
        L(2,5); L(2,6);
    });
}

static void run_aimbot(void* cam, void* localPlayer){
    if (!g_aim || !cam || !localPlayer || !g_prof) return;
    void* lookCtrl = local_look_ctrl(localPlayer);
    if (!lookCtrl) return;
    void* headTf = player_head_transform(localPlayer);
    V3 eye = invoke_get_position(headTf);
    if (eye.x == 0 && eye.y == 0 && eye.z == 0) return;

    float curPitch = 0, curYaw = 0;
    look_read(lookCtrl, 0, curPitch);
    look_read(lookCtrl, 1, curYaw);
    float bestDot = -1.0f;
    V3 bestPos = {0,0,0};
    bool have = false;
    float maxDist = g_cfg_maxdist;

    for_each_player([&](void* p){
        if (p == localPlayer) return;
        if (!is_spawned(p)) return;
        void* t = player_head_transform(p);
        V3 tp = invoke_get_position(t);
        if (tp.x == 0 && tp.y == 0 && tp.z == 0) return;
        V3 d = v3sub(tp, eye);
        float dist = v3len(d);
        if (dist < 1.0f || dist > maxDist) return;
        V3 sp;
        if (!invoke_world_to_screen(cam, tp, sp)) return;
        if (sp.z <= 0) return;
        float cx = g_w * 0.5f, cy = g_h * 0.5f;
        float dx = sp.x - cx, dy = sp.y - cy;
        float sd = sqrtf(dx*dx + dy*dy);
        float fovR = (g_h * 0.5f) * (g_cfg_fov / 180.0f);
        if (sd > fovR) return;
        float dot = 1.0f - (sd / (fovR + 1.0f));
        if (dot > bestDot){ bestDot = dot; bestPos = tp; have = true; }
    });

    if (!have) return;
    V3 d = v3sub(bestPos, eye);
    float yawTarget   = atan2f(d.x, d.z) * 180.0f / 3.14159265f;
    float pitchTarget = -atan2f(d.y, sqrtf(d.x*d.x + d.z*d.z)) * 180.0f / 3.14159265f;
    float jit = g_cfg_aim_jitter_deg;
    float jx = ((rand() % 2000) / 1000.0f - 1.0f) * jit;
    float jy = ((rand() % 2000) / 1000.0f - 1.0f) * jit;
    yawTarget   += jy;
    pitchTarget += jx;
    float a = g_cfg_smooth;
    float newYaw   = curYaw   * (1.0f - a) + yawTarget   * a;
    float newPitch = curPitch * (1.0f - a) + pitchTarget * a;
    look_write(lookCtrl, 0, newPitch);
    look_write(lookCtrl, 1, newYaw);
}

struct Hook {
    void* target = nullptr;
    void* tramp  = nullptr;
    bool  ok     = false;
};
static void* alloc_exec(size_t n){
    void* p = mmap(nullptr, n, PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? nullptr : p;
}
static bool install_hook(Hook& h, void* target, void* fn){
    h.target = target;
    unsigned char* t = (unsigned char*)target;
    if (mprotect((void*)((uintptr_t)target & ~0xFFF), 0x2000, PROT_READ|PROT_WRITE|PROT_EXEC) != 0){
        LOGE("install_hook mprotect failed"); return false;
    }
    unsigned char backup[16];
    memcpy(backup, t, 16);
    unsigned char* tr = (unsigned char*)alloc_exec(64);
    if (!tr){ LOGE("install_hook alloc failed"); return false; }
    memcpy(tr, backup, 16);
    tr[16] = 0x50; tr[17] = 0x00; tr[18] = 0x00; tr[19] = 0x58;
    tr[20] = 0x00; tr[21] = 0x02; tr[22] = 0x1F; tr[23] = 0xD6;
    uint64_t back = (uint64_t)((uintptr_t)target + 16);
    memcpy(tr + 24, &back, 8);
    __builtin___clear_cache((char*)tr, (char*)tr + 64);
    h.tramp = tr;
    uint64_t dst = (uint64_t)(uintptr_t)fn;
    t[0] = 0x50; t[1] = 0x00; t[2] = 0x00; t[3] = 0x58;
    t[4] = 0x00; t[5] = 0x02; t[6] = 0x1F; t[7] = 0xD6;
    memcpy(t + 8, &dst, 8);
    __builtin___clear_cache((char*)target, (char*)target + 16);
    h.ok = true;
    LOGI("hook %p -> %p (tramp %p)", target, fn, tr);
    return true;
}

typedef EGLBoolean (*fn_swap)(EGLDisplay, EGLSurface);
static fn_swap g_real_swap = nullptr;
static Hook g_swapHook;
static bool g_logged_frame = false;

static void on_frame(EGLDisplay dpy, EGLSurface surf){
    if (!g_logged_frame){ LOGI("on_frame FIRED - hook working"); g_logged_frame = true; }
    if (!g_resolved){
        if (!il2cpp_bootstrap()) return;
        if (!resolve_all()) return;
    }
    if (g_w == 0 || g_h == 0){
        EGLint w = 0, h = 0;
        eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
        g_w = w; g_h = h;
    }
    g_aim = file_exists(AIM_FLAG);
    g_esp = file_exists(ESP_FLAG);
    void* cam = invoke_camera_main();
    if (!cam) return;
    void* local = nullptr;
    for_each_player([&](void* p){ if (is_local(p)) local = p; });
    GLState st;
    if (g_esp){
        st = save_gl();
        gl_overlay_init();
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        render_esp_frame(cam, local);
        restore_gl(st);
    }
    if (g_aim && local) run_aimbot(cam, local);
}

static EGLBoolean hook_swap(EGLDisplay dpy, EGLSurface surf){
    if (g_real_swap) on_frame(dpy, surf);
    return g_real_swap(dpy, surf);
}

__attribute__((constructor))
static void on_load(){
    load_cfg();
    LOGI("loaded. Waiting for game...");
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    if (egl){
        void* swap = dlsym(egl, "eglSwapBuffers");
        g_real_swap = (fn_swap)swap;
        if (swap) install_hook(g_swapHook, swap, (void*)hook_swap);
        else LOGE("eglSwapBuffers symbol not found");
    } else {
        LOGE("libEGL.so dlopen failed");
    }
}
