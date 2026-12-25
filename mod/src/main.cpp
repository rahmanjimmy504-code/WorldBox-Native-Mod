// WorldBox 0.51.4 (725) native mod — spike build.
//
// Strategy: RUNTIME RESOLUTION (WBoxLoader pattern), no RVAs.
//   1. Wait for libil2cpp.so to load, resolve the il2cpp_* API by dlsym.
//   2. Attach to the VM, find classes by namespace+name.
//   3. Hook methods by name with Dobby.
//
// Spike hook (milestone 2): UnityEngine.Application::get_installerName
//   -> "com.android.vending"
// This is the call behind the "Thanks for testing!" anti-sideload popup
// (C# Application.installerName -> libunity GetInstallerName -> JNI
// PackageManager.getInstallerPackageName). If the popup survives this
// hook, the gate checks something else too (install mode / signature) —
// the dump (milestone 1) will show the neighboring calls.
//
// Premium hook (milestone 3): fill in once dump.cs confirms the exact
// entitlement getter/field behind PremiumElementsChecker /
// PurchaseListener. See docs/FEASIBILITY.md.

#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>

#include "dobby.h"

#define LOG_TAG "WorldBoxNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ---- Minimal IL2CPP API surface (resolved at runtime) --------------------
// Signatures follow the public il2cpp-api.h. Only what the hooks need.
typedef struct Il2CppDomain Il2CppDomain;
typedef struct Il2CppClass Il2CppClass;
typedef struct Il2CppString Il2CppString;
typedef struct MethodInfo MethodInfo;

typedef Il2CppDomain* (*pfn_il2cpp_domain_get)(void);
typedef const Il2CppClass** (*pfn_il2cpp_domain_get_assemblies_t)(void);
typedef Il2CppClass* (*pfn_il2cpp_class_from_name_t)(const Il2CppDomain*,
                                                     const char* image,
                                                     const char* name);
typedef MethodInfo* (*pfn_il2cpp_class_get_method_from_name_t)(
    Il2CppClass*, const char* name, int argsCount);
typedef void* (*pfn_method_get_pointer_t)(MethodInfo*);
typedef Il2CppString* (*pfn_il2cpp_string_new_t)(const char*);
typedef void (*pfn_il2cpp_thread_attach_t)(Il2CppDomain*);
typedef void (*pfn_il2cpp_thread_detach_t)(void*);

// Image lookup: il2cpp_domain_get_assemblies returns Il2CppAssembly**;
// each assembly's image name is at a stable-ish offset — instead of
// fingerprinting structs, resolve classes by scanning assemblies via
// il2cpp_assembly_get_image + il2cpp_image_get_name. Those two are
// looked up dynamically too; if either is missing we log and bail.
typedef struct Il2CppAssembly Il2CppAssembly;
typedef struct Il2CppImage Il2CppImage;
typedef const Il2CppImage* (*pfn_il2cpp_assembly_get_image_t)(const Il2CppAssembly*);
typedef const char* (*pfn_il2cpp_image_get_name_t)(const Il2CppImage*);
typedef const Il2CppAssembly** (*pfn_il2cpp_domain_get_assemblies_t)(size_t*);

typedef const Il2CppClass** (*pfn_domain_get_assemblies_fallback_t)(void);

static struct {
    pfn_il2cpp_domain_get domain_get = nullptr;
    pfn_il2cpp_class_from_name_t class_from_name = nullptr;
    pfn_il2cpp_class_get_method_from_name_t get_method = nullptr;
    pfn_method_get_pointer_t method_get_pointer = nullptr;
    pfn_il2cpp_string_new_t string_new = nullptr;
    pfn_il2cpp_thread_attach_t thread_attach = nullptr;
    pfn_il2cpp_assembly_get_image_t assembly_get_image = nullptr;
    pfn_il2cpp_image_get_name_t image_get_name = nullptr;
    // domain_get_assemblies has two known ABI shapes across Unity
    // versions; we try the size_t* form first, then the plain form.
    pfn_il2cpp_domain_get_assemblies_t domain_get_assemblies_sz = nullptr;
    pfn_domain_get_assemblies_fallback_t domain_get_assemblies_plain = nullptr;
} g_api;

static void* resolve(void* handle, const char* name) {
    void* p = dlsym(handle, name);
    if (!p) LOGE("dlsym missing: %s", name);
    return p;
}

static bool load_api(void* handle) {
    g_api.domain_get = (pfn_il2cpp_domain_get)resolve(handle, "il2cpp_domain_get");
    g_api.class_from_name =
        (pfn_il2cpp_class_from_name_t)resolve(handle, "il2cpp_class_from_name");
    g_api.get_method = (pfn_il2cpp_class_get_method_from_name_t)resolve(
        handle, "il2cpp_class_get_method_from_name");
    g_api.method_get_pointer =
        (pfn_method_get_pointer_t)resolve(handle, "il2cpp_method_get_pointer");
    g_api.string_new =
        (pfn_il2cpp_string_new_t)resolve(handle, "il2cpp_string_new");
    g_api.thread_attach =
        (pfn_il2cpp_thread_attach_t)resolve(handle, "il2cpp_thread_attach");
    g_api.assembly_get_image = (pfn_il2cpp_assembly_get_image_t)resolve(
        handle, "il2cpp_assembly_get_image");
    g_api.image_get_name =
        (pfn_il2cpp_image_get_name_t)resolve(handle, "il2cpp_image_get_name");
    g_api.domain_get_assemblies_sz =
        (pfn_il2cpp_domain_get_assemblies_t)resolve(handle, "il2cpp_domain_get_assemblies");
    // If the export exists, the plain form is the same symbol — the
    // difference is only in how we call it. Decided by trial in
    // find_class() below; keep both pointers in sync.
    g_api.domain_get_assemblies_plain =
        (pfn_domain_get_assemblies_fallback_t)g_api.domain_get_assemblies_sz;
    return g_api.domain_get && g_api.class_from_name && g_api.get_method &&
           g_api.method_get_pointer && g_api.string_new;
}

// Find an Il2CppClass by namespace+name across all loaded assemblies.
// il2cpp_class_from_name needs an image name, so scan assemblies and
// try each image until the class resolves.
static Il2CppClass* find_class(const char* ns, const char* name) {
    Il2CppDomain* domain = g_api.domain_get();
    if (!domain) return nullptr;
    if (!g_api.assembly_get_image || !g_api.image_get_name ||
        !g_api.domain_get_assemblies_sz) {
        LOGE("assembly enumeration unavailable; cannot scan images");
        return nullptr;
    }
    size_t count = 0;
    const Il2CppAssembly** assemblies =
        g_api.domain_get_assemblies_sz(&count);
    if (!assemblies || count == 0) {
        LOGE("domain_get_assemblies(size_t*) returned none; trying plain form");
        assemblies = g_api.domain_get_assemblies_plain();
        if (!assemblies) return nullptr;
        count = 64;  // guess; loop stops at first null entry below
    }
    for (size_t i = 0; i < count; ++i) {
        if (!assemblies[i]) break;
        const Il2CppImage* image = g_api.assembly_get_image(assemblies[i]);
        if (!image) continue;
        const char* image_name = g_api.image_get_name(image);
        if (!image_name) continue;
        // il2cpp_class_from_name wants the (possibly namespace-qualified)
        // class name within one image; try qualified, then bare.
        char qualified[256];
        Il2CppClass* klass = nullptr;
        if (ns && ns[0]) {
            snprintf(qualified, sizeof(qualified), "%s.%s", ns, name);
            klass = g_api.class_from_name(domain, image_name, qualified);
        }
        if (!klass) klass = g_api.class_from_name(domain, image_name, name);
        if (!klass) continue;
        LOGI("found class %s::%s in image %s", ns, name, image_name);
        return klass;
    }
    LOGE("class not found: %s::%s", ns, name);
    return nullptr;
}

static void* method_pointer(Il2CppClass* klass, const char* name, int args) {
    MethodInfo* m = g_api.get_method(klass, name, args);
    if (!m) {
        LOGE("method not found: %s (args=%d)", name, args);
        return nullptr;
    }
    return g_api.method_get_pointer(m);
}

// ---- Spike hook: Application.get_installerName ---------------------------
typedef Il2CppString* (*pfn_get_installerName_t)(void* thiz, MethodInfo* method);
static pfn_get_installerName_t orig_get_installerName = nullptr;

static Il2CppString* hook_get_installerName(void* thiz, MethodInfo* method) {
    Il2CppString* fake = g_api.string_new("com.android.vending");
    LOGI("get_installerName -> com.android.vending (fake)");
    return fake ? fake : orig_get_installerName(thiz, method);
}

static bool install_spike_hook() {
    Il2CppClass* app = find_class("UnityEngine", "UnityEngine.Application");
    if (!app) {
        // class_from_name takes the bare name; retry with qualified name
        // in case the image scan needs it.
        app = find_class("", "Application");
        if (!app) return false;
    }
    void* target = method_pointer(app, "get_installerName", 0);
    if (!target) return false;
    LOGI("hooking get_installerName at %p", target);
    int rc = DobbyHook(target, (void*)hook_get_installerName,
                       (void**)&orig_get_installerName);
    if (rc != 0) {
        LOGE("DobbyHook failed rc=%d", rc);
        return false;
    }
    LOGI("spike hook installed");
    return true;
}

// ---- Bootstrap ------------------------------------------------------------
static void* bootstrap(void*) {
    // Wait for the game runtime (libil2cpp is dlopened by Unity).
    void* handle = nullptr;
    for (int i = 0; i < 120 && !handle; ++i) {
        handle = dlopen("libil2cpp.so", RTLD_NOLOAD);
        if (!handle) usleep(500 * 1000);
    }
    if (!handle) {
        LOGE("libil2cpp.so never appeared");
        return nullptr;
    }
    if (!load_api(handle)) {
        LOGE("il2cpp API resolution failed (exports stripped?)");
        return nullptr;
    }
    Il2CppDomain* domain = g_api.domain_get();
    if (domain && g_api.thread_attach) g_api.thread_attach(domain);

    // The domain/assemblies may need a few seconds to populate.
    for (int attempt = 0; attempt < 30; ++attempt) {
        if (install_spike_hook()) break;
        LOGI("spike hook attempt %d failed; retrying", attempt);
        usleep(1000 * 1000);
    }
    // Milestone 3 hook(s) go here once dump.cs confirms signatures,
    // e.g. install_premium_hook().
    return nullptr;
}

__attribute__((constructor)) static void init() {
    pthread_t t;
    if (pthread_create(&t, nullptr, bootstrap, nullptr) == 0) {
        pthread_detach(t);
    } else {
        LOGE("pthread_create failed");
    }
}
