// BLA (Better Long Arms) - Quest standalone, arm64-v8a
// Toggle: left X. Active only when not in a room, or in a private room.
//
// Built by build.yml on GitHub Actions

#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <cstring>
#include <stdint.h>
#include "And64InlineHook.hpp"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "BLA", __VA_ARGS__)

static const float ARM_SCALE = 1.2f;

struct Vector3 { float x, y, z; };

// IL2CPP exports
#define API(ret, name, ...) static ret (*name)(__VA_ARGS__);
API(void*, il2cpp_domain_get)
API(void*, il2cpp_thread_attach, void*)
API(void**, il2cpp_domain_get_assemblies, void*, size_t*)
API(void*, il2cpp_assembly_get_image, void*)
API(void*, il2cpp_class_from_name, void*, const char*, const char*)
API(void*, il2cpp_class_get_method_from_name, void*, const char*, int)
API(void*, il2cpp_class_get_field_from_name, void*, const char*)
API(void, il2cpp_field_static_get_value, void*, void*)
API(void, il2cpp_field_get_value, void*, void*, void*)
API(void*, il2cpp_runtime_invoke, void*, void*, void**, void**)
API(void*, il2cpp_object_unbox, void*)
API(void*, il2cpp_object_get_class, void*)

static void* findClass(const char* ns, const char* name) {
    size_t count = 0;
    void** assemblies = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &count);
    for (size_t i = 0; i < count; i++) {
        void* k = il2cpp_class_from_name(il2cpp_assembly_get_image(assemblies[i]), ns, name);
        if (k) return k;
    }
    LOG("class not found: %s.%s", ns, name);
    return nullptr;
}

static void* method(void* klass, const char* name, int args) {
    void* m = klass ? il2cpp_class_get_method_from_name(klass, name, args) : nullptr;
    if (!m) LOG("method not found: %s", name);
    return m;
}

static void* invoke(void* m, void* obj, void** args = nullptr) {
    if (!m) return nullptr;
    void* exc = nullptr;
    void* result = il2cpp_runtime_invoke(m, obj, args, &exc);
    return exc ? nullptr : result;
}

static void* pollerClass;
static void* getInRoom;
static void* getCurrentRoom;
static void* getTransform;
static void* setLocalScale;

// Anything uncertain counts as "not allowed"
static bool allowed() {
    void* boxed = invoke(getInRoom, nullptr);
    if (!boxed) return false;
    if (!*(bool*)il2cpp_object_unbox(boxed)) return true;

    void* room = invoke(getCurrentRoom, nullptr);
    if (!room) return false;
    void* visible = invoke(method(il2cpp_object_get_class(room), "get_IsVisible", 0), room);
    return visible && !*(bool*)il2cpp_object_unbox(visible);
}

static bool xPressed() {
    void* field = il2cpp_class_get_field_from_name(pollerClass, "instance");
    void* button = il2cpp_class_get_field_from_name(pollerClass, "leftControllerPrimaryButton");
    if (!field || !button) return false;
    void* poller = nullptr;
    il2cpp_field_static_get_value(field, &poller);
    if (!poller) return false;
    bool pressed = false;
    il2cpp_field_get_value(poller, button, &pressed);
    return pressed;
}

static void (*origLateUpdate)(void*, void*);

// Runs on Unity's main thread every frame
static void hookLateUpdate(void* self, void* methodInfo) {
    static bool enabled = false, wasPressed = false, applied = false;

    bool pressed = xPressed();
    if (pressed && !wasPressed) enabled = !enabled;
    wasPressed = pressed;

    bool want = enabled && allowed();
    if (want || applied) {
        void* transform = invoke(getTransform, self);
        if (transform) {
            float s = want ? ARM_SCALE : 1.0f;
            Vector3 scale{s, s, s};
            void* args[] = { &scale };
            invoke(setLocalScale, transform, args);
            applied = want;
        }
    }

    origLateUpdate(self, methodInfo);
}

static void* init(void*) {
    void* lib = nullptr;
    while (!(lib = dlopen("libil2cpp.so", RTLD_NOLOAD | RTLD_NOW))) sleep(1);

#define LOAD(name) name = reinterpret_cast<decltype(name)>(dlsym(lib, #name)); \
    if (!name) { LOG("missing export: %s", #name); return nullptr; }
    LOAD(il2cpp_domain_get)
    LOAD(il2cpp_thread_attach)
    LOAD(il2cpp_domain_get_assemblies)
    LOAD(il2cpp_assembly_get_image)
    LOAD(il2cpp_class_from_name)
    LOAD(il2cpp_class_get_method_from_name)
    LOAD(il2cpp_class_get_field_from_name)
    LOAD(il2cpp_field_static_get_value)
    LOAD(il2cpp_field_get_value)
    LOAD(il2cpp_runtime_invoke)
    LOAD(il2cpp_object_unbox)
    LOAD(il2cpp_object_get_class)

    sleep(15);  // let the game finish starting up
    il2cpp_thread_attach(il2cpp_domain_get());

    void* player = findClass("GorillaLocomotion", "GTPlayer");
    void* photon = findClass("Photon.Pun", "PhotonNetwork");
    pollerClass = findClass("", "ControllerInputPoller");
    getInRoom = method(photon, "get_InRoom", 0);
    getCurrentRoom = method(photon, "get_CurrentRoom", 0);
    getTransform = method(findClass("UnityEngine", "Component"), "get_transform", 0);
    setLocalScale = method(findClass("UnityEngine", "Transform"), "set_localScale", 1);
    void* lateUpdate = method(player, "LateUpdate", 0);

    if (!pollerClass || !getInRoom || !getCurrentRoom || !getTransform || !setLocalScale || !lateUpdate) {
        LOG("setup failed, not hooking");
        return nullptr;
    }

    // The first field of MethodInfo is the native code pointer
    A64HookFunction(*(void**)lateUpdate, reinterpret_cast<void*>(hookLateUpdate),
                    reinterpret_cast<void**>(&origLateUpdate));
    if (!origLateUpdate) { LOG("hook failed"); return nullptr; }
    LOG("loaded");
    return nullptr;
}

__attribute__((constructor)) static void onLoad() {
    pthread_t thread;
    pthread_create(&thread, nullptr, init, nullptr);
    pthread_detach(thread);
}
