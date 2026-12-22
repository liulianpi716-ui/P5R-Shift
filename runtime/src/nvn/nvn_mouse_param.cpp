// NX_MOUSE_ENABLE=1: make the game's own mouse system believe "enable-mouse=true" was configured.
//
// WHY THIS EXISTS
// ---------------
// P5R (Switch, 1.0.0) still contains the whole GFD mouse stack: MouseManager, and 30+ *MouseWork classes
// (MouseMenuWork, CmpPersonaStatusMouseWork, FugouCardMouseWork, ...). The engine asks for exactly three
// startup parameters to switch it on:
//
//     enable-mouse            main+0x10a4210   handler
//     draw-mouse-collider     main+0x10a4720
//     display-mouse-info      main+0x10a4840
//
// They are three of the 24 entries in the parameter descriptor table at main+0x21effb8, each entry being
// { name_ptr, handler_ptr }. Entry [10] is enable-mouse; its name string is the one at main+0x1584289.
//
// The handler itself (disassembled 2026-12-13) is a pure bit job:
//
//     main+0x10a4230  adrp x1,#0x157f000 / add x1,x1,#0x71e   ; "true"
//     main+0x10a4244  adrp x1,#0x1559000 / add x1,x1,#0x2c0   ; "false"
//     main+0x10a4264  ldr x8,[x19,#8] ; orr  x8,x8,#0x200     ; true  -> set   bit 9
//     main+0x10a4270  ldr x8,[x19,#8] ; and  x8,x8,#~0x200    ; false -> clear bit 9
//
// so the switch is ONE bit in the parameter node, and the only thing missing on the Switch build is a
// source that ever supplies the string "true".
//
// THE PROBLEM THIS HAD TO SOLVE
// -----------------------------
// The parameters do NOT come from argv: nx::boot() enters through nn::init::Start(main_thread,
// module_base, init, fini), which has no argc/argv. They also are not in the port's config.txt (nothing
// there is named enable-mouse), and they are not in romfs/app_config (only fiber_version.txt and
// region_asia.txt). Measured on the device 2026-12-13: the literal "enable-mouse" exists ONLY in the
// module's rodata (main+0x1584289) and has ZERO hits anywhere in the 3.15 GB guest heap, i.e. the game
// never built a parameter node for it at all. So there is nothing to patch in memory; the value has to be
// supplied at the point the game asks for it.
//
// That point is main+0x1006adc, the single accessor every parameter handler goes through:
//
//     main+0x10a3c20  bl #0x1006adc      ; in EVERY handler, to read the parameter's value
//     ...
//     main+0x10a3c38  ldrh w8,[sp]       ; region handler then compares the returned text ("JP"/"US"/"ASIA")
//
// main+0x1006adc returns a POINTER TO THE VALUE STRING (the region handler copies 0x80 bytes from it and
// compares). So by returning our own "true" for the requested name we switch the system on without
// touching the game's code or data.
//
// HOW THE NAME IS RECOVERED
// -------------------------
// The accessor is called with x0 = the parameter node/context, but the NAME is not in a register at that
// point; it is a static string in the descriptor table. Rather than guess, this hook identifies the call
// by its CALLER: each handler is a distinct address, and enable-mouse's is main+0x10a4210. The caller is
// in x30 (the return address) at entry to the accessor, so `lr - kModuleBase == 0x10a4210` identifies the
// enable-mouse query exactly and unambiguously.
//
// WHY NOT JUST PATCH THE BIT
// -------------------------
// Because the node does not exist (0 heap hits for the name): there is no +8 to set. The value must be
// forced at read time. That is also why this is a hook and not a memory write.
//
// SAFETY
// ------
// * Off by default. NX_MOUSE_ENABLE=1 is required.
// * Chains to the original with call(c, g_orig) exactly like every other hook in this project
//   (90_negative_conclusions A#22: hook_function REPLACES, it does not wrap).
// * Only answers for the one caller address; every other parameter read is untouched.
// * Read-only with respect to the game: nothing in the module or the heap is modified.
// * Rolling back is deleting the env var; no state is persisted.
//
// VERDICT CRITERIA (what "it worked" means)
// -----------------------------------------
// The mouse system being ON is not the same as it being USABLE, and this file only claims the first.
//   1. nx.log gains lines from this hook: "mouseparam: answered enable-mouse -> true".
//   2. If the engine built its mouse UI, draw-mouse-collider / display-mouse-info would now draw on
//      screen. NX_MOUSE_ENABLE=1 alone may not be enough: the handlers for those two also need "true",
//      which is why NX_MOUSE_COLLIDER / NX_MOUSE_INFO exist below.
//   3. The input side (touch -> mouse position/buttons) is NOT part of this file. Even with the system on,
//      no cursor movement happens until something feeds it; that is the next step, and it is the only
//      remaining piece that has to be written from scratch.

#include <cstdlib>
#include <cstring>

#include <nx/cpu.h>
#include <nx/module.h>
#include <nx/runtime.h>

#include "platform.h"

namespace nx::nvn {
namespace {

// The three mouse parameters, as (handler offset, description). The handler offset is what identifies the
// caller of the accessor; see "HOW THE NAME IS RECOVERED" above.
constexpr uint64_t kAccessor = 0x1006adc;      // main+0x1006adc: read one parameter's value
constexpr uint64_t kEnableMouse = 0x10a4210;   // main+0x10a4210: enable-mouse handler
constexpr uint64_t kMouseCollider = 0x10a4720; // main+0x10a4720: draw-mouse-collider handler
constexpr uint64_t kMouseInfo = 0x10a4840;     // main+0x10a4840: display-mouse-info handler

uint64_t g_orig = 0;
uint64_t g_calls = 0;
uint64_t g_answered = 0;

bool want(uint64_t caller) {
    const uint64_t off = caller - kModuleBase;
    if (off == kEnableMouse) return true;
    static const bool collider = [] {
        const char* e = std::getenv("NX_MOUSE_COLLIDER");
        return e && *e && e[0] != '0';
    }();
    if (off == kMouseCollider && collider) return true;
    static const bool info = [] {
        const char* e = std::getenv("NX_MOUSE_INFO");
        return e && *e && e[0] != '0';
    }();
    if (off == kMouseInfo && info) return true;
    return false;
}

// A static "true" the guest can read: the accessor's contract is "pointer to the value text".
char g_true[] = "true";

void on_read_param(CPU& c) {
    const uint64_t caller = c.x[30];  // the handler's return address, i.e. which parameter is being read
    g_calls++;
    // DIAGNOSIS (2026-12-13): the first run hooked the accessor but never printed an "answered" line, which
    // means the caller address did not match the handler offsets. Log every distinct caller so the real
    // return addresses can be identified instead of assumed. NX_MOUSE_CALLERS=1 turns this on.
    {
        static const bool trace = std::getenv("NX_MOUSE_CALLERS") != nullptr;
        if (trace) {
            static uint64_t seen[64] = {0};
            static int ns = 0;
            bool known = false;
            for (int k = 0; k < ns; k++) if (seen[k] == caller) { known = true; break; }
            if (!known && ns < 64) {
                seen[ns++] = caller;
                log("mouseparam: accessor caller main+%llx (x0=%llx x1=%llx)",
                    (unsigned long long)(caller - kModuleBase), (unsigned long long)c.x[0],
                    (unsigned long long)c.x[1]);
            }
        }
    }
    if (want(caller)) {
        // First call per parameter is worth one line; after that stay quiet so the log does not fill.
        if (g_answered++ < 8)
            log("mouseparam: answered caller main+%llx -> \"true\" (call #%llu)",
                (unsigned long long)(caller - kModuleBase), (unsigned long long)g_answered);
        c.x[0] = reinterpret_cast<uint64_t>(g_true);
        return;  // deliberately do NOT chain: the original would return the real (absent) value
    }
    call(c, g_orig);  // every other parameter read goes through untouched
}

}  // namespace

void cam_install_mouse_param_hook() {
    static const char* e = std::getenv("NX_MOUSE_ENABLE");
    static bool tried = false;
    if (tried || !e || !*e || e[0] == '0') return;
    tried = true;
    const uint64_t addr = kModuleBase + kAccessor;
    g_orig = hook_function(addr, on_read_param);
    log("mouseparam: parameter accessor at %llx (main+%llx): %s", (unsigned long long)addr,
        (unsigned long long)kAccessor, g_orig ? "hooked" : "HOOK FAILED");
    if (!g_orig) return;
    log("mouseparam: will answer enable-mouse=true (collider=%s info=%s)",
        std::getenv("NX_MOUSE_COLLIDER") ? std::getenv("NX_MOUSE_COLLIDER") : "0",
        std::getenv("NX_MOUSE_INFO") ? std::getenv("NX_MOUSE_INFO") : "0");
}

// Called once per present from uw_cameras(), like the other probes; it is a no-op unless the switch is set.
void mouse_param_tick() {
    cam_install_mouse_param_hook();
}

}  // namespace nx::nvn
