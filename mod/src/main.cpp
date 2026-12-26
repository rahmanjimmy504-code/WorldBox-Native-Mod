// WorldBox 0.51.4 (725) native mod — spike build v2.
//
// Il2CppDumper cannot dump this build (non-standard metadata header ->
// no dump.cs), so everything is RUNTIME RESOLUTION (WBoxLoader pattern):
//   1. Wait for libil2cpp.so, resolve the il2cpp_* API by dlsym.
//   2. Attach to the VM, find classes by namespace+name / image scan.
//   3. Spike hook: UnityEngine.Application::get_installerName
//      -> "com.android.vending" (bypasses the "Thanks for testing!"
//      anti-sideload popup gate).
//   4. RECON (new in v2): enumerate every class whose name contains
//      "Premium" or "Purchase" (plus UnityEngine.Application) — dump
//      field names/types and method names/param counts to logcat AND
//      to WorldBoxNative.log in external storage. This replaces the
//      dump: it reveals the premium entitlement getter/field behind
//      PremiumElementsChecker / PurchaseListener without dump.cs.
//
// Retrieve the log: enable "All files access" for WorldBox, launch the
// game ~30 s, then share WorldBoxNative.log from
//   /storage/emulated/0/Android/data/com.mkarpenko.worldbox/files/
// or /sdcard/Download/ (whichever got written).

#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <unistd.h>

#include <jni.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "dobby.h"

#define LOG_TAG "WorldBoxNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// Captured in JNI_OnLoad (System.loadLibrary triggers it). Used only to
// write the recon log into Downloads via MediaStore (no permission needed).
static JavaVM* g_vm = nullptr;
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
    return JNI_VERSION_1_6;
}

// ---- Minimal IL2CPP API surface (resolved at runtime) --------------------
typedef struct Il2CppDomain Il2CppDomain;
typedef struct Il2CppClass Il2CppClass;
typedef struct Il2CppString Il2CppString;
typedef struct MethodInfo MethodInfo;
typedef struct FieldInfo FieldInfo;
typedef struct Il2CppType Il2CppType;
typedef struct Il2CppAssembly Il2CppAssembly;
typedef struct Il2CppImage Il2CppImage;

typedef Il2CppDomain* (*pfn_il2cpp_domain_get)(void);
typedef Il2CppClass* (*pfn_il2cpp_class_from_name_t)(const Il2CppDomain*,
                                                     const char* image,
                                                     const char* name);
typedef MethodInfo* (*pfn_il2cpp_class_get_method_from_name_t)(
    Il2CppClass*, const char* name, int argsCount);
typedef void* (*pfn_method_get_pointer_t)(MethodInfo*);
typedef Il2CppString* (*pfn_il2cpp_string_new_t)(const char*);
typedef void (*pfn_il2cpp_thread_attach_t)(Il2CppDomain*);
typedef const Il2CppImage* (*pfn_il2cpp_assembly_get_image_t)(const Il2CppAssembly*);
typedef const char* (*pfn_il2cpp_image_get_name_t)(const Il2CppImage*);
typedef const Il2CppAssembly** (*pfn_il2cpp_domain_get_assemblies_t)(size_t*);
typedef size_t (*pfn_il2cpp_image_get_class_count_t)(const Il2CppImage*);
typedef Il2CppClass* (*pfn_il2cpp_image_get_class_t)(const Il2CppImage*, size_t);
typedef const char* (*pfn_il2cpp_class_get_name_t)(const Il2CppClass*);
typedef const char* (*pfn_il2cpp_class_get_namespace_t)(const Il2CppClass*);
typedef const MethodInfo* (*pfn_il2cpp_class_get_methods_t)(Il2CppClass*, void**);
typedef const char* (*pfn_il2cpp_method_get_name_t)(const MethodInfo*);
typedef unsigned int (*pfn_il2cpp_method_get_param_count_t)(const MethodInfo*);
typedef const Il2CppType* (*pfn_il2cpp_method_get_param_t)(const MethodInfo*, uint32_t);
typedef FieldInfo* (*pfn_il2cpp_class_get_fields_t)(Il2CppClass*, void**);
typedef const char* (*pfn_il2cpp_field_get_name_t)(const FieldInfo*);
typedef const Il2CppType* (*pfn_il2cpp_field_get_type_t)(const FieldInfo*);
typedef char* (*pfn_il2cpp_type_get_name_t)(const Il2CppType*);

static struct {
    pfn_il2cpp_domain_get domain_get = nullptr;
    pfn_il2cpp_class_from_name_t class_from_name = nullptr;
    pfn_il2cpp_class_get_method_from_name_t get_method = nullptr;
    pfn_method_get_pointer_t method_get_pointer = nullptr;
    pfn_il2cpp_string_new_t string_new = nullptr;
    pfn_il2cpp_thread_attach_t thread_attach = nullptr;
    pfn_il2cpp_assembly_get_image_t assembly_get_image = nullptr;
    pfn_il2cpp_image_get_name_t image_get_name = nullptr;
    pfn_il2cpp_domain_get_assemblies_t domain_get_assemblies = nullptr;
    // Recon-only (optional; recon degrades gracefully if missing)
    pfn_il2cpp_image_get_class_count_t image_get_class_count = nullptr;
    pfn_il2cpp_image_get_class_t image_get_class = nullptr;
    pfn_il2cpp_class_get_name_t class_get_name = nullptr;
    pfn_il2cpp_class_get_namespace_t class_get_namespace = nullptr;
    pfn_il2cpp_class_get_methods_t class_get_methods = nullptr;
    pfn_il2cpp_method_get_name_t method_get_name = nullptr;
    pfn_il2cpp_method_get_param_count_t method_get_param_count = nullptr;
    pfn_il2cpp_method_get_param_t method_get_param = nullptr;
    pfn_il2cpp_class_get_fields_t class_get_fields = nullptr;
    pfn_il2cpp_field_get_name_t field_get_name = nullptr;
    pfn_il2cpp_field_get_type_t field_get_type = nullptr;
    pfn_il2cpp_type_get_name_t type_get_name = nullptr;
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
    g_api.domain_get_assemblies =
        (pfn_il2cpp_domain_get_assemblies_t)resolve(handle, "il2cpp_domain_get_assemblies");
    // Recon API (best effort)
    g_api.image_get_class_count = (pfn_il2cpp_image_get_class_count_t)resolve(
        handle, "il2cpp_image_get_class_count");
    g_api.image_get_class =
        (pfn_il2cpp_image_get_class_t)resolve(handle, "il2cpp_image_get_class");
    g_api.class_get_name =
        (pfn_il2cpp_class_get_name_t)resolve(handle, "il2cpp_class_get_name");
    g_api.class_get_namespace = (pfn_il2cpp_class_get_namespace_t)resolve(
        handle, "il2cpp_class_get_namespace");
    g_api.class_get_methods = (pfn_il2cpp_class_get_methods_t)resolve(
        handle, "il2cpp_class_get_methods");
    g_api.method_get_name = (pfn_il2cpp_method_get_name_t)resolve(
        handle, "il2cpp_method_get_name");
    g_api.method_get_param_count =
        (pfn_il2cpp_method_get_param_count_t)resolve(
            handle, "il2cpp_method_get_param_count");
    g_api.method_get_param = (pfn_il2cpp_method_get_param_t)resolve(
        handle, "il2cpp_method_get_param");
    g_api.class_get_fields = (pfn_il2cpp_class_get_fields_t)resolve(
        handle, "il2cpp_class_get_fields");
    g_api.field_get_name =
        (pfn_il2cpp_field_get_name_t)resolve(handle, "il2cpp_field_get_name");
    g_api.field_get_type =
        (pfn_il2cpp_field_get_type_t)resolve(handle, "il2cpp_field_get_type");
    g_api.type_get_name =
        (pfn_il2cpp_type_get_name_t)resolve(handle, "il2cpp_type_get_name");
    return g_api.domain_get && g_api.class_from_name && g_api.get_method &&
           g_api.method_get_pointer && g_api.string_new &&
           g_api.domain_get_assemblies;
}

// ---- Log sinks: logcat + candidate files ---------------------------------
static std::vector<FILE*> g_logfiles;
static std::string g_logbuf;
static pthread_mutex_t g_logbuf_mutex = PTHREAD_MUTEX_INITIALIZER;

static void open_logfiles() {
    const char* paths[] = {
        "/storage/emulated/0/Android/data/com.mkarpenko.worldbox/files/WorldBoxNative.log",
        "/sdcard/Download/WorldBoxNative.log",
        "/sdcard/WorldBoxNative.log",
    };
    for (const char* p : paths) {
        FILE* f = fopen(p, "w");
        if (f) {
            g_logfiles.push_back(f);
            LOGI("recon log -> %s", p);
        }
    }
    if (g_logfiles.empty()) LOGE("no writable recon log path (grant All files access?)");
}

static void rlog(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "%s", buf);
    pthread_mutex_lock(&g_logbuf_mutex);
    if (g_logbuf.size() < 8 * 1024 * 1024) {
        g_logbuf += buf;
        g_logbuf += '\n';
    }
    pthread_mutex_unlock(&g_logbuf_mutex);
    for (FILE* f : g_logfiles) {
        fputs(buf, f);
        fputc('\n', f);
        fflush(f);
    }
}

// ---- Class lookup ---------------------------------------------------------
static Il2CppClass* find_class(const char* ns, const char* name) {
    Il2CppDomain* domain = g_api.domain_get();
    if (!domain) return nullptr;
    if (!g_api.assembly_get_image || !g_api.image_get_name ||
        !g_api.domain_get_assemblies) {
        LOGE("assembly enumeration unavailable; cannot scan images");
        return nullptr;
    }
    size_t count = 0;
    const Il2CppAssembly** assemblies = g_api.domain_get_assemblies(&count);
    if (!assemblies || count == 0) {
        LOGE("domain_get_assemblies(size_t*) returned none");
        return nullptr;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!assemblies[i]) break;
        const Il2CppImage* image = g_api.assembly_get_image(assemblies[i]);
        if (!image) continue;
        const char* image_name = g_api.image_get_name(image);
        if (!image_name) continue;
        char qualified[256];
        Il2CppClass* klass = nullptr;
        if (ns && ns[0]) {
            snprintf(qualified, sizeof(qualified), "%s.%s", ns, name);
            klass = g_api.class_from_name(domain, image_name, qualified);
        }
        if (!klass) klass = g_api.class_from_name(domain, image_name, name);
        if (!klass) continue;
        LOGI("found class %s::%s in image %s", ns ? ns : "", name, image_name);
        return klass;
    }
    LOGE("class not found: %s::%s", ns ? ns : "", name);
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

static int g_installer_calls = 0;
static Il2CppString* hook_get_installerName(void* thiz, MethodInfo* method) {
    Il2CppString* fake = g_api.string_new("com.android.vending");
    int n = __sync_add_and_fetch(&g_installer_calls, 1);
    if (n <= 5 || n % 50 == 0) {
        // rlog is defined above; keep this cheap and thread-tolerant.
        rlog("get_installerName call #%d -> com.android.vending (fake)", n);
    }
    return fake ? fake : orig_get_installerName(thiz, method);
}

static bool g_hook_installed = false;
static bool install_spike_hook() {
    Il2CppClass* app = find_class("UnityEngine", "UnityEngine.Application");
    if (!app) app = find_class("", "Application");
    if (!app) return false;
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
    g_hook_installed = true;
    return true;
}

// ---- Recon: enumerate fields/methods of interesting classes --------------
static bool contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle) return false;
    size_t nl = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nl && p[i] &&
               (p[i] | 32) == (needle[i] | 32)) {
            ++i;
        }
        if (i == nl) return true;
    }
    return false;
}

static void dump_class(Il2CppClass* klass, const char* image_name) {
    const char* cname = g_api.class_get_name ? g_api.class_get_name(klass) : "?";
    const char* cns = g_api.class_get_namespace ? g_api.class_get_namespace(klass) : "";
    rlog("=== CLASS %s.%s (image %s) ===", cns ? cns : "", cname ? cname : "?",
         image_name ? image_name : "?");
    if (g_api.class_get_fields && g_api.field_get_name) {
        void* iter = nullptr;
        FieldInfo* field;
        while ((field = g_api.class_get_fields(klass, &iter)) != nullptr) {
            const char* fname = g_api.field_get_name(field);
            char typebuf[128] = "?";
            if (g_api.field_get_type && g_api.type_get_name) {
                const Il2CppType* t = g_api.field_get_type(field);
                char* tn = t ? g_api.type_get_name(t) : nullptr;
                if (tn) {
                    snprintf(typebuf, sizeof(typebuf), "%s", tn);
                }
            }
            rlog("  FIELD %s %s", typebuf, fname ? fname : "?");
        }
    }
    if (g_api.class_get_methods && g_api.method_get_name) {
        void* iter = nullptr;
        const MethodInfo* method;
        while ((method = g_api.class_get_methods(klass, &iter)) != nullptr) {
            const char* mname = g_api.method_get_name(method);
            unsigned int pc = g_api.method_get_param_count
                                  ? g_api.method_get_param_count(method)
                                  : 0;
            char params[256] = "";
            if (g_api.method_get_param && g_api.type_get_name) {
                size_t off = 0;
                for (unsigned int i = 0; i < pc && off < sizeof(params) - 2; ++i) {
                    const Il2CppType* t = g_api.method_get_param(method, i);
                    char* tn = t ? g_api.type_get_name(t) : nullptr;
                    int n = snprintf(params + off, sizeof(params) - off, "%s%s",
                                     i ? ", " : "", tn ? tn : "?");
                    if (n > 0) off += (size_t)n;
                }
            }
            rlog("  METHOD %s(%s) argc=%u", mname ? mname : "?", params, pc);
        }
    }
}

// Write the accumulated log buffer into Downloads via MediaStore.
// No permission needed on Android 10+ for app-inserted Downloads items.
// All JNI failures are caught and reported to logcat only.
static void mediastore_write_log() {
    rlog("MEDIASTORE_SINK_START bytes_so_far=%zu", g_logbuf.size());
    if (!g_vm) { LOGE("mediastore: no JavaVM"); rlog("MEDIASTORE_SINK_FAIL step=no_JavaVM"); return; }
    JNIEnv* env = nullptr;
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
        LOGE("mediastore: AttachCurrentThread failed");
        return;
    }
    auto fail = [&](const char* step) {
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
        }
        LOGE("mediastore sink failed at: %s", step);
        rlog("MEDIASTORE_SINK_FAIL step=%s", step);
        g_vm->DetachCurrentThread();
    };
    // Context via ActivityThread.currentApplication()
    jclass atCls = env->FindClass("android/app/ActivityThread");
    if (!atCls) { fail("FindClass ActivityThread"); return; }
    jmethodID cam = env->GetStaticMethodID(atCls, "currentApplication",
                                           "()Landroid/app/Application;");
    if (!cam) { fail("currentApplication method"); return; }
    jobject app = env->CallStaticObjectMethod(atCls, cam);
    if (!app || env->ExceptionCheck()) { fail("currentApplication call"); return; }
    jclass appCls = env->GetObjectClass(app);
    jmethodID getCR = env->GetMethodID(appCls, "getContentResolver",
                                       "()Landroid/content/ContentResolver;");
    if (!getCR) { fail("getContentResolver method"); return; }
    jobject cr = env->CallObjectMethod(app, getCR);
    if (!cr || env->ExceptionCheck()) { fail("getContentResolver call"); return; }
    // MediaStore.Downloads.EXTERNAL_CONTENT_URI
    jclass dlCls = env->FindClass("android/provider/MediaStore$Downloads");
    if (!dlCls) { fail("FindClass MediaStore$Downloads"); return; }
    jfieldID uriFid = env->GetStaticFieldID(dlCls, "EXTERNAL_CONTENT_URI",
                                            "Landroid/net/Uri;");
    if (!uriFid) { fail("EXTERNAL_CONTENT_URI field"); return; }
    jobject downloadsUri = env->GetStaticObjectField(dlCls, uriFid);
    if (!downloadsUri || env->ExceptionCheck()) { fail("EXTERNAL_CONTENT_URI get"); return; }
    // ContentValues
    jclass cvCls = env->FindClass("android/content/ContentValues");
    if (!cvCls) { fail("FindClass ContentValues"); return; }
    jmethodID cvCtor = env->GetMethodID(cvCls, "<init>", "()V");
    jmethodID cvPut = env->GetMethodID(cvCls, "put",
        "(Ljava/lang/String;Ljava/lang/String;)V");
    if (!cvCtor || !cvPut) { fail("ContentValues methods"); return; }
    jobject cv = env->NewObject(cvCls, cvCtor);
    if (!cv || env->ExceptionCheck()) { fail("ContentValues new"); return; }
    auto putStr = [&](const char* k, const char* v) {
        jstring jk = env->NewStringUTF(k);
        jstring jv = env->NewStringUTF(v);
        env->CallVoidMethod(cv, cvPut, jk, jv);
        env->DeleteLocalRef(jk);
        env->DeleteLocalRef(jv);
    };
    putStr("display_name", "WorldBoxNative-mediastore.log");
    putStr("mime_type", "text/plain");
    putStr("relative_path", "Download");
    if (env->ExceptionCheck()) { fail("ContentValues put"); return; }
    // resolver.insert(uri, values)
    jclass crCls = env->GetObjectClass(cr);
    jmethodID insertM = env->GetMethodID(crCls, "insert",
        "(Landroid/net/Uri;Landroid/content/ContentValues;)Landroid/net/Uri;");
    if (!insertM) { fail("insert method"); return; }
    jobject itemUri = env->CallObjectMethod(cr, insertM, downloadsUri, cv);
    if (!itemUri || env->ExceptionCheck()) { fail("insert call"); return; }
    // resolver.openOutputStream(uri)
    jmethodID openM = env->GetMethodID(crCls, "openOutputStream",
        "(Landroid/net/Uri;)Ljava/io/OutputStream;");
    if (!openM) { fail("openOutputStream method"); return; }
    jobject os = env->CallObjectMethod(cr, openM, itemUri);
    if (!os || env->ExceptionCheck()) { fail("openOutputStream call"); return; }
    jclass osCls = env->GetObjectClass(os);
    jmethodID writeM = env->GetMethodID(osCls, "write", "([B)V");
    jmethodID flushM = env->GetMethodID(osCls, "flush", "()V");
    jmethodID closeM = env->GetMethodID(osCls, "close", "()V");
    if (!writeM) { fail("OutputStream.write method"); return; }
    std::string snapshot;
    pthread_mutex_lock(&g_logbuf_mutex);
    snapshot = g_logbuf;
    pthread_mutex_unlock(&g_logbuf_mutex);
    const size_t CH = 8192;
    for (size_t off = 0; off < snapshot.size(); off += CH) {
        size_t n = snapshot.size() - off < CH ? snapshot.size() - off : CH;
        jbyteArray chunk = env->NewByteArray((jsize)n);
        env->SetByteArrayRegion(chunk, 0, (jsize)n, (const jbyte*)(snapshot.data() + off));
        env->CallVoidMethod(os, writeM, chunk);
        env->DeleteLocalRef(chunk);
        if (env->ExceptionCheck()) { fail("write call"); return; }
    }
    if (flushM) env->CallVoidMethod(os, flushM);
    if (closeM) env->CallVoidMethod(os, closeM);
    if (env->ExceptionCheck()) { fail("flush/close"); return; }
    LOGI("mediastore sink: wrote %zu bytes to Downloads/WorldBoxNative-mediastore.log",
         snapshot.size());
    rlog("MEDIASTORE_SINK_OK bytes=%zu", snapshot.size());
    g_vm->DetachCurrentThread();
}

static void run_recon() {
    open_logfiles();
    rlog("WorldBoxNative recon start (build 0.51.4-725)");
    rlog("SPIKE_HOOK_INSTALLED=%d", g_hook_installed ? 1 : 0);
    rlog("INSTALLER_CALLS_AT_RECON=%d", g_installer_calls);
    if (!g_api.image_get_class_count || !g_api.image_get_class ||
        !g_api.class_get_name) {
        LOGE("recon API unavailable; skipping enumeration");
        rlog("RECON UNAVAILABLE: image/class enumeration symbols missing");
        return;
    }
    Il2CppDomain* domain = g_api.domain_get();
    (void)domain;
    size_t count = 0;
    const Il2CppAssembly** assemblies = g_api.domain_get_assemblies(&count);
    if (!assemblies) {
        rlog("RECON FAILED: no assemblies");
        return;
    }
    // One retry if count looks wrong (ABI variant): cap scan sanely.
    size_t scanned = 0, dumped = 0;
    for (size_t a = 0; a < count; ++a) {
        if (!assemblies[a]) break;
        const Il2CppImage* image = g_api.assembly_get_image(assemblies[a]);
        if (!image) continue;
        const char* image_name = g_api.image_get_name(image);
        size_t class_count = g_api.image_get_class_count(image);
        rlog("IMAGE %s classes=%zu", image_name ? image_name : "?",
             class_count);
        if (class_count > 100000) {
            rlog("  (implausible count; skipping image)");
            continue;
        }
        for (size_t i = 0; i < class_count; ++i) {
            Il2CppClass* klass = g_api.image_get_class(image, i);
            if (!klass) continue;
            ++scanned;
            const char* cname = g_api.class_get_name(klass);
            const char* cns =
                g_api.class_get_namespace ? g_api.class_get_namespace(klass) : "";
            bool interesting =
                contains_ci(cname, "Premium") || contains_ci(cname, "Purchase") ||
                contains_ci(cname, "Test") || contains_ci(cname, "License") ||
                contains_ci(cname, "Install") || contains_ci(cname, "Verif") ||
                (cname && strcmp(cname, "Application") == 0 &&
                 cns && strcmp(cns, "UnityEngine") == 0);
            if (interesting) {
                dump_class(klass, image_name);
                ++dumped;
            }
        }
    }
    rlog("RECON DONE scanned=%zu dumped=%zu", scanned, dumped);
    rlog("INSTALLER_CALLS_TOTAL=%d", g_installer_calls);
    mediastore_write_log();
}

// ---- Bootstrap ------------------------------------------------------------
static void* bootstrap(void*) {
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

    bool hooked = false;
    for (int attempt = 0; attempt < 30 && !hooked; ++attempt) {
        hooked = install_spike_hook();
        if (!hooked) {
            LOGI("spike hook attempt %d failed; retrying", attempt);
            usleep(1000 * 1000);
        }
    }
    LOGI("spike hook %s", hooked ? "INSTALLED" : "FAILED after retries");
    // NOTE: g_logfiles not open yet here; recon log re-states the result
    // via these persistent globals on its first lines (see run_recon).

    // Recon runs regardless of hook state (needs only enumeration API).
    run_recon();

    // Milestone 3 hook(s) go here once recon confirms signatures,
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
