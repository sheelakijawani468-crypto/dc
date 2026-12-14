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
    if (!il2cpp_bootstrap()){ LOGE("il2cpp preload missing, deferring"); }
    if (!g_il2cpp_base) g_il2cpp_base = find_module_base("libil2cpp.so");
    if (!g_unity_base)  g_unity_base  = find_module_base("libunity.so");
    LOGI("loaded. il2cpp=%lx unity=%lx", (unsigned long)g_il2cpp_base, (unsigned long)g_unity_base);
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    if (egl){
        void* swap = dlsym(egl, "eglSwapBuffers");
        g_real_swap = (fn_swap)swap;
        if (swap) install_hook(g_swapHook, swap, (void*)hook_swap);
    }
    resolve_all();
}
