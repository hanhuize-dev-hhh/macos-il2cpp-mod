// Punch The Walls - "Free & Full Supplies" mod
// ------------------------------------------------------------
// Loaded into the game process through DYLD_INSERT_LIBRARIES and talks to the
// game's own IL2CPP runtime API (no external mod loader needed).
//
// What it does:
//   * C4 and Dynamite become free (basePrice / priceGrowth -> 0)
//   * their purchasable stock (V3State.stockC4 / stockDyn) is raised and kept full
//   * their max owned amount (ShopItem.maxCount) is raised
//   * optionally rewrites Progress.StockMax so the UI agrees with the new stock
//
// Config: ptw_mod.cfg next to this dylib (key=value).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <dlfcn.h>
#include <pthread.h>
#include <mach-o/dyld.h>
#include <sys/mman.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>

typedef void Il2CppDomain;
typedef void Il2CppAssembly;
typedef void Il2CppImage;
typedef void Il2CppClass;
typedef void Il2CppObject;
typedef void FieldInfo;
typedef void MethodInfo;
typedef void Il2CppException;
typedef void Il2CppType;

static void *(*p_il2cpp_domain_get)(void);
static const Il2CppAssembly **(*p_il2cpp_domain_get_assemblies)(const Il2CppDomain *, size_t *);
static Il2CppImage *(*p_il2cpp_assembly_get_image)(const Il2CppAssembly *);
static const char *(*p_il2cpp_image_get_name)(const Il2CppImage *);
static Il2CppClass *(*p_il2cpp_class_from_name)(const Il2CppImage *, const char *, const char *);
static FieldInfo *(*p_il2cpp_class_get_field_from_name)(Il2CppClass *, const char *);
static MethodInfo *(*p_il2cpp_class_get_method_from_name)(Il2CppClass *, const char *, int);
static void (*p_il2cpp_field_get_value)(Il2CppObject *, FieldInfo *, void *);
static void (*p_il2cpp_field_set_value)(Il2CppObject *, FieldInfo *, void *);
static void (*p_il2cpp_field_static_get_value)(FieldInfo *, void *);
static void (*p_il2cpp_field_static_set_value)(FieldInfo *, void *);
static Il2CppObject *(*p_il2cpp_runtime_invoke)(MethodInfo *, void *, void **, Il2CppException **);
static void *(*p_il2cpp_thread_attach)(Il2CppDomain *);

static void *g_handle;
static FILE *g_log;

#define SYM(v, n) do { *(void **)(&v) = g_handle ? dlsym(g_handle, n) : NULL; if (!v) return 0; } while (0)
#define LOG(...) do { if (g_log) { fprintf(g_log, __VA_ARGS__); fflush(g_log); } } while (0)

#define C4_ID 1
#define DYN_ID 0

static int g_max_stock = 999;
static int g_patch_stock_max = 1;
static int g_done_logged = 0;

/* ---------------------------------------------------------------- loader --- */

static void *open_gameassembly(void) {
    Dl_info info;
    if (dladdr((void *)open_gameassembly, &info) && info.dli_fname) {
        char path[2048];
        snprintf(path, sizeof path, "%s", info.dli_fname);
        char *slash = strrchr(path, '/');
        if (slash) {
            *slash = 0; /* <game>/PunchMods */
            const char *rel[] = {
                "/../Punch The Walls.app/Contents/Frameworks/GameAssembly.dylib",
                "/Punch The Walls.app/Contents/Frameworks/GameAssembly.dylib",
            };
            for (size_t k = 0; k < sizeof(rel) / sizeof(rel[0]); k++) {
                char cand[2200];
                snprintf(cand, sizeof cand, "%s%s", path, rel[k]);
                void *h = dlopen(cand, RTLD_LAZY | RTLD_NOLOAD); /* only if the game already loaded it */
                if (h) return h;
            }
        }
    }
    return NULL;
}

static int resolve(void) {
    SYM(p_il2cpp_domain_get, "il2cpp_domain_get");
    SYM(p_il2cpp_domain_get_assemblies, "il2cpp_domain_get_assemblies");
    SYM(p_il2cpp_assembly_get_image, "il2cpp_assembly_get_image");
    SYM(p_il2cpp_image_get_name, "il2cpp_image_get_name");
    SYM(p_il2cpp_class_from_name, "il2cpp_class_from_name");
    SYM(p_il2cpp_class_get_field_from_name, "il2cpp_class_get_field_from_name");
    SYM(p_il2cpp_class_get_method_from_name, "il2cpp_class_get_method_from_name");
    SYM(p_il2cpp_field_get_value, "il2cpp_field_get_value");
    SYM(p_il2cpp_field_set_value, "il2cpp_field_set_value");
    SYM(p_il2cpp_field_static_get_value, "il2cpp_field_static_get_value");
    SYM(p_il2cpp_field_static_set_value, "il2cpp_field_static_set_value");
    SYM(p_il2cpp_runtime_invoke, "il2cpp_runtime_invoke");
    SYM(p_il2cpp_thread_attach, "il2cpp_thread_attach");
    return 1;
}

static Il2CppImage *find_image(const char *needle) {
    Il2CppDomain *d = p_il2cpp_domain_get();
    if (!d) return NULL;
    size_t n = 0;
    const Il2CppAssembly **asms = p_il2cpp_domain_get_assemblies(d, &n);
    if (!asms) return NULL;
    for (size_t i = 0; i < n; i++) {
        Il2CppImage *img = p_il2cpp_assembly_get_image(asms[i]);
        if (!img) continue;
        const char *nm = p_il2cpp_image_get_name(img);
        if (nm && strcmp(nm, needle) == 0) return img;
    }
    return NULL;
}

/* IL2CPP arrays: [0]=klass [8]=monitor [16]=bounds [24]=length [32]=data */
static int array_len(Il2CppObject *arr) {
    if (!arr) return 0;
    unsigned long len = 0;
    memcpy(&len, (char *)arr + 24, sizeof len);
    return (len > 0 && len < 100000) ? (int)len : 0;
}

static Il2CppObject *array_at(Il2CppObject *arr, int i) {
    Il2CppObject *o = NULL;
    memcpy(&o, (char *)arr + 32 + (size_t)i * sizeof(void *), sizeof o);
    return o;
}

static int call_int(Il2CppClass *k, const char *name, int nargs, int *args) {
    MethodInfo *m = (k && name) ? p_il2cpp_class_get_method_from_name(k, name, nargs) : NULL;
    if (!m) return 0;
    void *params[4] = {0};
    int vals[4] = {0};
    for (int i = 0; i < nargs && i < 4; i++) { vals[i] = args[i]; params[i] = &vals[i]; }
    Il2CppException *exc = NULL;
    Il2CppObject *r = p_il2cpp_runtime_invoke(m, NULL, params, &exc);
    if (exc || !r) return 0;
    int v = 0;
    memcpy(&v, (char *)r + 16, sizeof v);
    return v;
}

/* replace a method body with "return value" */
static int stub_method_int(MethodInfo *m, int value) {
    if (!m) return 0;
    void *code = ((void **)m)[0]; /* MethodInfo.methodPointer */
    if (!code) return 0;
    uintptr_t page = (uintptr_t)code & ~(uintptr_t)0xFFF;
    if (mprotect((void *)page, 0x8000, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        mach_vm_address_t addr = (mach_vm_address_t)page;
        vm_prot_t cur = 0, maxp = 0;
        kern_return_t kr = mach_vm_protect(mach_task_self(), addr, 0x8000, FALSE,
                                           VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE | VM_PROT_COPY);
        LOG("[ptw_mod] mprotect failed (errno %d); vm_protect=%d\n", errno, (int)kr);
        if (kr != KERN_SUCCESS) {
            (void)cur; (void)maxp;
            return 0;
        }
    }
#if defined(__x86_64__)
    unsigned char stub[6] = {0xB8, (unsigned char)(value & 0xFF), (unsigned char)((value >> 8) & 0xFF),
                             (unsigned char)((value >> 16) & 0xFF), (unsigned char)((value >> 24) & 0xFF), 0xC3};
    memcpy(code, stub, sizeof stub);
    __builtin___clear_cache((char *)code, (char *)code + sizeof stub);
#else
    uint32_t ins[2];
    ins[0] = 0x52800000u | (((uint32_t)value & 0xFFFFu) << 5); /* mov w0, #value */
    ins[1] = 0xD65F03C0u;                                      /* ret */
    memcpy(code, ins, sizeof ins);
    __builtin___clear_cache((char *)code, (char *)code + sizeof ins);
#endif
    return 1;
}

/* ------------------------------------------------------------------ apply --- */

static void apply(void) {
    Il2CppImage *img = find_image("Assembly-CSharp.dll");
    if (!img) return;
    Il2CppClass *prog = p_il2cpp_class_from_name(img, "PunchForEscape", "Progress");
    if (!prog) return;
    FieldInfo *fItems = p_il2cpp_class_get_field_from_name(prog, "Items");
    if (!fItems) return;

    Il2CppObject *items = NULL;
    p_il2cpp_field_static_get_value(fItems, &items);
    int n = array_len(items);
    if (n <= 0) return; /* static ctor has not run yet */

    Il2CppClass *itemCls = NULL;
    Il2CppObject *first = array_at(items, 0);
    if (!first) return;
    /* class of the array element */
    if (!itemCls) itemCls = (Il2CppClass *)((void **)first)[0]; /* obj->klass */

    FieldInfo *fId = p_il2cpp_class_get_field_from_name(itemCls, "id");
    FieldInfo *fBase = p_il2cpp_class_get_field_from_name(itemCls, "basePrice");
    FieldInfo *fGrowth = p_il2cpp_class_get_field_from_name(itemCls, "priceGrowth");
    FieldInfo *fMax = p_il2cpp_class_get_field_from_name(itemCls, "maxCount");
    if (!fId || !fBase || !fMax) return;

    int changed = 0;
    for (int i = 0; i < n && i < 32; i++) {
        Il2CppObject *it = array_at(items, i);
        if (!it) continue;
        int id = -1;
        p_il2cpp_field_get_value(it, fId, &id);
        if (id != C4_ID && id != DYN_ID) continue;

        int base = -1, maxCount = -1;
        float growth = 0.0f;
        p_il2cpp_field_get_value(it, fBase, &base);
        p_il2cpp_field_get_value(it, fMax, &maxCount);
        if (fGrowth) p_il2cpp_field_get_value(it, fGrowth, &growth);

        if (base != 0) {
            int zero = 0;
            p_il2cpp_field_set_value(it, fBase, &zero);
            LOG("[ptw_mod] %s price %d -> 0\n", id == C4_ID ? "C4" : "Dynamite", base);
            changed = 1;
        }
        if (fGrowth && growth != 0.0f) {
            float zf = 0.0f;
            p_il2cpp_field_set_value(it, fGrowth, &zf);
            changed = 1;
        }
        if (maxCount != g_max_stock) {
            int v = g_max_stock;
            p_il2cpp_field_set_value(it, fMax, &v);
            LOG("[ptw_mod] %s maxCount %d -> %d\n", id == C4_ID ? "C4" : "Dynamite", maxCount, v);
            changed = 1;
        }
    }

    /* shop stock lives in V3State.stockC4 / stockDyn (floats) */
    Il2CppClass *v3 = p_il2cpp_class_from_name(img, "PunchForEscape", "V3State");
    if (v3) {
        const char *names[2] = {"stockC4", "stockDyn"};
        for (int i = 0; i < 2; i++) {
            FieldInfo *f = p_il2cpp_class_get_field_from_name(v3, names[i]);
            if (!f) continue;
            float cur = 0.0f;
            p_il2cpp_field_static_get_value(f, &cur);
            if (cur < (float)g_max_stock) {
                float v = (float)g_max_stock;
                p_il2cpp_field_static_set_value(f, &v);
                LOG("[ptw_mod] %s stock %.0f -> %d\n", names[i], cur, g_max_stock);
                changed = 1;
            }
        }
    }

    /* make StockMax() report the new number too (UI consistency) */
    if (g_patch_stock_max) {
        static int done = 0;
        if (!done) {
            MethodInfo *m = p_il2cpp_class_get_method_from_name(prog, "StockMax", 1);
            if (!m) {
                done = 1;
            } else if (stub_method_int(m, g_max_stock)) {
                LOG("[ptw_mod] Progress.StockMax() patched -> %d\n", g_max_stock);
                done = 1;
                changed = 1;
            } else {
                LOG("[ptw_mod] note: StockMax() 显示上限无法改写（游戏二进制受签名保护），库存值本身已拉满\n");
                done = 1;
            }
        }
    }

    if (!g_done_logged) {
        g_done_logged = 1;
        int a0[1] = {DYN_ID}, a1[1] = {C4_ID};
        LOG("[ptw_mod] verify: Price(dyn)=%d Price(c4)=%d | StockMax(dyn)=%d StockMax(c4)=%d\n",
            call_int(prog, "Price", 1, a0), call_int(prog, "Price", 1, a1),
            call_int(prog, "StockMax", 1, a0), call_int(prog, "StockMax", 1, a1));
        LOG("[ptw_mod] applied (maxStock=%d, price=0)\n", g_max_stock);
    }
    (void)changed;
}

static void load_config(const char *dir) {
    char path[2048];
    snprintf(path, sizeof path, "%s/ptw_mod.cfg", dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = line;
        char *val = eq + 1;
        while (*val == ' ' || *val == '\t') val++;
        char *end = val + strlen(val);
        while (end > val && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ')) *--end = 0;
        if (strcmp(key, "maxStock") == 0) {
            int v = atoi(val);
            if (v > 0 && v <= 100000) g_max_stock = v;
        } else if (strcmp(key, "patchStockMax") == 0) {
            g_patch_stock_max = atoi(val) != 0;
        }
    }
    fclose(f);
}

static void *mod_thread(void *arg) {
    (void)arg;
    int attached = 0;
    for (;;) {
        if (!g_handle) g_handle = open_gameassembly();
        if (g_handle && resolve()) {
            Il2CppDomain *d = p_il2cpp_domain_get();
            if (d) {
                if (!attached) { p_il2cpp_thread_attach(d); attached = 1; }
                apply();
                sleep(1);
                continue;
            }
        }
        usleep(300000);
    }
    return NULL;
}

__attribute__((constructor)) static void init(void) {
    char exe[2048];
    uint32_t exe_size = sizeof exe;
    if (_NSGetExecutablePath(exe, &exe_size) != 0 || !strstr(exe, "Punch The Walls.app")) {
        return; /* not the game process -> stay inert */
    }

    Dl_info info;
    char dir[1800] = ".";
    if (dladdr((void *)init, &info) && info.dli_fname) {
        snprintf(dir, sizeof dir, "%s", info.dli_fname);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0;
    }
    load_config(dir);

    char logpath[2048];
    snprintf(logpath, sizeof logpath, "%s/ptw_mod.log", dir);
    g_log = fopen(logpath, "w");
    if (!g_log) g_log = stderr;

    LOG("[ptw_mod] loaded pid=%d arch=%s maxStock=%d patchStockMax=%d\n", getpid(),
#if defined(__x86_64__)
        "x86_64",
#else
        "arm64",
#endif
        g_max_stock, g_patch_stock_max);

    pthread_t t;
    pthread_create(&t, NULL, mod_thread, NULL);
    pthread_detach(t);
}
