// BLA (Better Long Arms) - Quest standalone, arm64-v8a
// Toggle: left X. Active only when not in a room, or in a private room.
//
// Built by build.yml on GitHub Actions. Same arm math as BetterLongArms 1.2.0.
// X: on/off. X + A: next preset. Hold A + left stick up/down: adjust (1x to 5x).

#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <ctime>
#include <stdint.h>
#include "And64InlineHook.hpp"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "BLA", __VA_ARGS__)

struct Vector3 { float x, y, z; };
struct Vector2 { float x, y; };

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
API(size_t, il2cpp_field_get_offset, void*)
API(void*, il2cpp_field_get_type, void*)
API(void*, il2cpp_class_from_type, void*)
API(bool, il2cpp_class_is_valuetype, void*)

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
static void *getInRoom, *getCurrentRoom, *getMain, *getTransform, *getPosition, *inverseDirection;
static void *pollerInstance, *xButton, *aButton, *leftStick;

struct Hand {
    void* field;             // GTPlayer.leftHand / rightHand
    bool isStruct;
    size_t offset, controller, armLength;
    Vector3 defaultOffset;
    float defaultArm;
};
static Hand hands[2];

static const char* CONFIG = "/sdcard/Android/data/com.AnotherAxiom.GorillaTag/files/bla.cfg";
static float presets[3] = {1.5f, 2.5f, 3.5f};
static int active = 1;

static void load() {
    FILE* f = fopen(CONFIG, "r");
    if (!f) return;
    float p[3];
    int a;
    if (fscanf(f, "%f %f %f %d", &p[0], &p[1], &p[2], &a) == 4 && a >= 0 && a < 3) {
        for (int i = 0; i < 3; i++) presets[i] = fminf(fmaxf(p[i], 1.0f), 5.0f);
        active = a;
    }
    fclose(f);
}

static void save() {
    FILE* f = fopen(CONFIG, "w");
    if (!f) { LOG("could not save presets"); return; }
    fprintf(f, "%f %f %f %d", presets[0], presets[1], presets[2], active);
    fclose(f);
}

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

static char* handData(void* player, const Hand& h) {
    char* at = (char*)player + il2cpp_field_get_offset(h.field);
    return h.isStruct ? at : *(char**)at;
}

static bool position(void* transform, Vector3& out) {
    void* boxed = invoke(getPosition, transform);
    if (boxed) out = *(Vector3*)il2cpp_object_unbox(boxed);
    return boxed != nullptr;
}

static void setHand(void* player, const Hand& h, bool on) {
    char* data = handData(player, h);
    if (!data) return;
    Vector3 offset = h.defaultOffset;
    float arm = h.defaultArm;

    if (on) {
        void* camera = invoke(getMain, nullptr);
        void* head = camera ? invoke(getTransform, camera) : nullptr;
        void* controller = *(void**)(data + h.controller);
        Vector3 headPos, handPos;
        if (!head || !controller || !position(head, headPos) || !position(controller, handPos)) return;

        float s = presets[active];
        Vector3 reach{handPos.x - headPos.x, handPos.y - (headPos.y - 0.15f), handPos.z - headPos.z};
        void* args[] = { &reach };
        void* boxed = invoke(inverseDirection, controller, args);
        if (!boxed) return;
        Vector3 local = *(Vector3*)il2cpp_object_unbox(boxed);

        offset.x += local.x * (s - 1);
        offset.y += local.y * (s - 1);
        offset.z += local.z * (s - 1);
        arm *= s;
    }

    *(Vector3*)(data + h.offset) = offset;
    *(float*)(data + h.armLength) = arm;
}

template <typename T>
static T read(void* obj, void* field) {
    T value{};
    il2cpp_field_get_value(obj, field, &value);
    return value;
}

static float now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9f;
}

static bool enabled;

static void input() {
    static bool prevX = false, tainted = false, combo = false, adjusting = false;
    static float last = 0;

    void* poller = nullptr;
    il2cpp_field_static_get_value(pollerInstance, &poller);
    if (!poller) return;
    bool x = read<bool>(poller, xButton);
    bool a = read<bool>(poller, aButton);

    float time = now();
    float dt = last ? fminf(time - last, 0.05f) : 0;
    last = time;

    if (x && a) {
        tainted = true;
        if (!combo) {
            combo = true;
            active = (active + 1) % 3;
            save();
            LOG("preset %d: %.1fx", active + 1, presets[active]);
        }
    } else {
        combo = false;
    }

    // Toggle when X is released, unless it was part of X + A
    static float lastToggle = 0;
    if (!x && prevX) {
        if (!tainted && time - lastToggle > 0.3f) {
            lastToggle = time;
            enabled = !enabled;
            LOG("long arms %s", enabled ? "ON" : "OFF");
        }
        tainted = false;
    }
    prevX = x;

    float y = enabled && a ? read<Vector2>(poller, leftStick).y : 0;
    if (fabsf(y) >= 0.2f) {
        presets[active] = fminf(fmaxf(presets[active] + y * dt * 1.5f, 1.0f), 5.0f);
        adjusting = true;
    } else if (adjusting && !a) {
        adjusting = false;
        save();
        LOG("saved preset %d: %.1fx", active + 1, presets[active]);
    }
}

static void (*origLateUpdate)(void*, void*);

// Runs on Unity's main thread every frame
static void hookLateUpdate(void* self, void* methodInfo) {
    static void* owner = nullptr;
    static bool applied = false;

    if (self != owner) {
        char* left = handData(self, hands[0]);
        char* right = handData(self, hands[1]);
        if (left && right) {
            for (Hand& h : hands) {
                char* data = handData(self, h);
                h.defaultOffset = *(Vector3*)(data + h.offset);
                h.defaultArm = *(float*)(data + h.armLength);
            }
            owner = self;
            applied = false;
        }
    }

    input();

    bool on = self == owner && enabled && allowed();
    if (self == owner && (on || applied)) {
        for (const Hand& h : hands) setHand(self, h, on);
        applied = on;
    }

    origLateUpdate(self, methodInfo);
}

static void* field(void* klass, const char* name) {
    void* f = klass ? il2cpp_class_get_field_from_name(klass, name) : nullptr;
    if (!f) LOG("field not found: %s", name);
    return f;
}

static bool setupHand(Hand& h, void* player, const char* name) {
    h.field = field(player, name);
    if (!h.field) return false;
    void* klass = il2cpp_class_from_type(il2cpp_field_get_type(h.field));
    h.isStruct = il2cpp_class_is_valuetype(klass);
    // Struct field offsets include a 16-byte object header
    size_t header = h.isStruct ? 2 * sizeof(void*) : 0;
    void* offset = field(klass, "handOffset");
    void* controller = field(klass, "controllerTransform");
    void* arm = field(klass, "maxArmLength");
    if (!offset || !controller || !arm) return false;
    h.offset = il2cpp_field_get_offset(offset) - header;
    h.controller = il2cpp_field_get_offset(controller) - header;
    h.armLength = il2cpp_field_get_offset(arm) - header;
    return true;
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
    LOAD(il2cpp_field_get_offset)
    LOAD(il2cpp_field_get_type)
    LOAD(il2cpp_class_from_type)
    LOAD(il2cpp_class_is_valuetype)

    sleep(15);  // let the game finish starting up
    il2cpp_thread_attach(il2cpp_domain_get());

    void* player = findClass("GorillaLocomotion", "GTPlayer");
    void* photon = findClass("Photon.Pun", "PhotonNetwork");
    pollerClass = findClass("", "ControllerInputPoller");
    getInRoom = method(photon, "get_InRoom", 0);
    getCurrentRoom = method(photon, "get_CurrentRoom", 0);
    getMain = method(findClass("UnityEngine", "Camera"), "get_main", 0);
    getTransform = method(findClass("UnityEngine", "Component"), "get_transform", 0);
    void* transform = findClass("UnityEngine", "Transform");
    getPosition = method(transform, "get_position", 0);
    inverseDirection = method(transform, "InverseTransformDirection", 1);
    pollerInstance = field(pollerClass, "instance");
    xButton = field(pollerClass, "leftControllerPrimaryButton");
    aButton = field(pollerClass, "rightControllerPrimaryButton");
    leftStick = field(pollerClass, "leftControllerPrimary2DAxis");
    void* lateUpdate = method(player, "LateUpdate", 0);

    bool found = getInRoom && getCurrentRoom && getMain && getTransform && getPosition &&
                 inverseDirection && pollerInstance && xButton && aButton && leftStick && lateUpdate;
    if (!found || !setupHand(hands[0], player, "leftHand") || !setupHand(hands[1], player, "rightHand")) {
        LOG("setup failed, not hooking");
        return nullptr;
    }
    load();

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
