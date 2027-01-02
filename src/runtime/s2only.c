/*
 * Switch 2 SDK features that have no Switch 1 service, and one SDK call that
 * needs an older Switch 1 command (nn::nifm, at the end). GameShare guests
 * (nn::streamplay, service stpl:u) and the Joy-Con 2 mouse sensor and pointer
 * (nn::hid Jcms and Nmouse). Unhooked, their SDK code asks sm for a service
 * that is never registered (sm defers such a request: the game would wait
 * forever without a word) or sends hid commands the Switch 1's hid does not
 * have. A Switch 1 has no GameShare guest and no mouse sensor, and these
 * answer exactly that: no guest, no display, not connected, no sensor, no
 * pointer state. Calls that open a session (a player action) are not here:
 * the hook table sends them to the missing-function stop, which names them.
 *
 * Semantics (return values, handle encoding, state sizes) are the facts the
 * reference HLE documents for these calls; signatures follow the mangled
 * names: references are pointers, enums and BitFlagSet<32> are 32-bit
 * values, handles are passed by value.
 *
 * Game threads: general registers only, no newlib (app/Makefile).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/gate.h"
#include "o2n/iface.h"
#include "o2n/log.h"
#include "o2n/s2only.h"
#include "o2n/util.h"

#define FIRST(what)                                                                                \
    do {                                                                                           \
        static bool once_;                                                                         \
        if (!__atomic_exchange_n(&once_, true, __ATOMIC_RELAXED)) {                                \
            O2N_INFO("s2only: " what);                                                             \
        }                                                                                          \
    } while (0)

/* --- nn::streamplay (GameShare) ------------------------------------------------ */

uint64_t o2n_s2_stpl_memory_size(int type, int mode, int n)
{
    (void)type;
    (void)mode;
    (void)n;
    FIRST("nn::streamplay::GetRequiredMemorySize: one page (no Switch 1 service keeps state)");
    return 0x1000;
}

uint32_t o2n_s2_stpl_initialize(int type, int mode, void *work, size_t size)
{
    (void)type;
    (void)mode;
    (void)work;
    (void)size;
    FIRST("nn::streamplay::Initialize: no GameShare on a Switch 1; ready, no session, no guest");
    return 0;
}

void o2n_s2_stpl_finalize(void)
{
    FIRST("nn::streamplay::Finalize: nothing to release");
}

void o2n_s2_stpl_create_displays(int n)
{
    FIRST("nn::streamplay::CreateIndividualDisplays: no guest, no guest display");
    (void)n;
}

void *o2n_s2_stpl_native_window(int guest)
{
    (void)guest;
    FIRST("nn::streamplay::GetNativeWindowHandle: no guest window (NULL)");
    return NULL;
}

void o2n_s2_stpl_connection_state(uint32_t *state)
{
    FIRST("nn::streamplay::GetConnectionState: not connected (0)");
    if (state) {
        *state = 0;
    }
}

void o2n_s2_stpl_set_styles(uint32_t styles)
{
    (void)styles;
    FIRST("nn::streamplay::SetSupportedGuestNpadStyleSet: no guest to apply it to");
}

void o2n_s2_stpl_set_hold(uint32_t hold)
{
    (void)hold;
    FIRST("nn::streamplay::SetGuestNpadJoyHoldType: no guest to apply it to");
}

/* The SDK's own aborts unless its GameShare library was initialized, which
   the Initialize above leaves alone. A game can set the features right after
   Initialize, before it opens a session. */
void o2n_s2_stpl_set_features(uint32_t features)
{
    (void)features;
    FIRST("nn::streamplay::SetSupportedHidFeatureSet: no guest to apply it to");
}

/* The SDK shows its matchmaking applet (0x01000024, which a Switch 1 does
   not have) and answers 0x3d1f when it ends with no guest, leaving the
   session info alone. On a Switch 1 no guest can join, so that is the
   answer. A game then takes the GameShare start as ended without showing an
   error, and finalizes. */
#define STPL_RC_NO_GUEST 0x3d1fu

uint32_t o2n_s2_stpl_open_matchmake(void *session, const void *config)
{
    (void)session;
    (void)config;
    FIRST("nn::streamplay::OpenSessionWithMatchmakeSupport: no guest can join on a Switch 1; "
          "answered as the matchmaking ending with no guest (0x3d1f)");
    return STPL_RC_NO_GUEST;
}

/* No session is ever opened here (above), so there is none to close. A
   game's GameShare streaming step can queue CloseSession when it is asked to
   quit, which can happen before its no-guest finalize has ended the step. */
void o2n_s2_stpl_close_session(void)
{
    FIRST("nn::streamplay::CloseSession: no session was opened (no guest can join on a "
          "Switch 1); nothing to close");
}

uint32_t o2n_s2_stpl_pad_styles(const void *id)
{
    (void)id;
    FIRST("nn::streamplay::GetGuestPadStyleSet: no guest pad (0)");
    return 0;
}

int o2n_s2_stpl_pad_states(void *out, int n, const void *id)
{
    (void)out;
    (void)n;
    (void)id;
    FIRST("nn::streamplay::GetGuestPadStates: no guest pad (0 states)");
    return 0;
}

/* The SDK aborts unless its GameShare library was initialized, which the
   Initialize above leaves alone. The guest pad, six-axis, Jcms and
   vibration reads instead answer a disconnected guest from SDK code. There
   is never a guest; 0 is the vertical hold. */
uint32_t o2n_s2_stpl_guest_hold(void)
{
    FIRST("nn::streamplay::GetGuestNpadJoyHoldType: no guest (vertical, 0)");
    return 0;
}

/* --- nn::hid Joy-Con 2 mouse sensor (Jcms) and pointer (Nmouse) ---------------- */

void o2n_s2_jcms_initialize(void *work, size_t size)
{
    (void)work;
    (void)size;
    FIRST("nn::hid::InitializeJcms: no Joy-Con 2 mouse sensor on a Switch 1");
}

void o2n_s2_jcms_finalize(void)
{
    FIRST("nn::hid::FinalizeJcms: nothing to release");
}

/* The SDK's own encoding: npad id in the low byte, the Jcms type above it. */
uint32_t o2n_s2_jcms_handle(const uint32_t *id, const uint32_t *type)
{
    FIRST("nn::hid::GetJcmsHandle: npad id | type << 8");
    return (id ? *id & 0xFF : 0) | (type ? (*type & 0xFF) << 8 : 0);
}

void o2n_s2_jcms_start(const uint32_t *handle)
{
    (void)handle;
    FIRST("nn::hid::StartJcms: no sensor to start");
}

/* A JcmsState is 32 bytes; cleared means sampling number 0, no movement,
   attributes 0 (not connected). */
void o2n_s2_jcms_state(void *out, const uint32_t *handle)
{
    (void)handle;
    FIRST("nn::hid::GetJcmsState: cleared (no sensor connected)");
    if (out) {
        o2n_memset(out, 0, 32);
    }
}

/* As GetJcmsState: one cleared state, if there is room for one. */
int o2n_s2_jcms_states(void *out, int n, const uint32_t *handle)
{
    (void)handle;
    FIRST("nn::hid::GetJcmsStates: one cleared state (no sensor connected)");
    if (!out || n < 1) {
        return 0;
    }
    o2n_memset(out, 0, 32);
    return 1;
}

void o2n_s2_jcms_stop(const uint32_t *handle)
{
    (void)handle;
    FIRST("nn::hid::StopJcms: no sensor to stop");
}

/* --- Switch 1 USB mouse -> Switch 2 Nmouse bridge ------------------------------
 *
 * Reads Switch 1's live HidSharedMemory->mouse LIFO (at offset 0x3400 inside
 * g_o2n_hid_shmem) lock-free, integrates delta_x / delta_y onto the game's
 * Nmouse pointer range & movement area, and answers GetNmouseState /
 * GetNmouseStates with Switch 2's 48-byte NmouseState layout. Pure integer
 * code (s2only.o is compiled with -mgeneral-regs-only). */

#define S1_HID_MOUSE_OFFSET 0x3400u
#define S1_HID_MOUSE_SLOTS 17u
#define S1_HID_MOUSE_CONNECTED (1u << 1)
#define NMOUSE_HANDLE_MERGED 1ull
#define NMOUSE_HANDLE_JOY_RIGHT 0x4e4d0001ull

typedef struct {
    uint64_t sampling_number; /* 0x00 */
    int32_t x;                /* 0x08 */
    int32_t y;                /* 0x0c */
    int32_t delta_x;          /* 0x10 */
    int32_t delta_y;          /* 0x14 */
    int32_t wheel_delta_x;    /* 0x18 */
    int32_t wheel_delta_y;    /* 0x1c */
    uint32_t buttons;         /* 0x20 */
    uint32_t attributes;      /* 0x24 */
} O2nS1MouseState;
_Static_assert(sizeof(O2nS1MouseState) == 40, "Switch 1 HidMouseState is 40 bytes");

typedef struct {
    uint64_t sampling_number;
    O2nS1MouseState state;
} O2nS1MouseSlot;
_Static_assert(sizeof(O2nS1MouseSlot) == 48, "Switch 1 HidMouseStateAtomicStorage is 48 bytes");

typedef struct {
    uint64_t header[4]; /* HidCommonLifoHeader (32 bytes) */
    O2nS1MouseSlot storage[S1_HID_MOUSE_SLOTS];
} O2nS1MouseLifo;
_Static_assert(offsetof(O2nS1MouseLifo, storage) == 32, "HidCommonLifoHeader is 32 bytes");

typedef struct {
    uint64_t reserved;        /* 0x00 */
    uint64_t sampling_number; /* 0x08 */
    int32_t x;                /* 0x10 */
    int32_t y;                /* 0x14 */
    int32_t delta_x;          /* 0x18 */
    int32_t delta_y;          /* 0x1c */
    int32_t wheel_delta_x;    /* 0x20 */
    int32_t wheel_delta_y;    /* 0x24 */
    uint32_t buttons;         /* 0x28 */
    uint32_t attributes;      /* 0x2c */
} O2nNmouseState;
_Static_assert(sizeof(O2nNmouseState) == 48, "Switch 2 NmouseState is 48 bytes");
_Static_assert(offsetof(O2nNmouseState, sampling_number) == 0x08, "NmouseState.sampling_number");
_Static_assert(offsetof(O2nNmouseState, x) == 0x10, "NmouseState.x");
_Static_assert(offsetof(O2nNmouseState, delta_x) == 0x18, "NmouseState.delta_x");
_Static_assert(offsetof(O2nNmouseState, buttons) == 0x28, "NmouseState.buttons");
_Static_assert(offsetof(O2nNmouseState, attributes) == 0x2c, "NmouseState.attributes");

static O2nS2Hid g_hid_sdk;
static uint32_t g_nm_lock;
static bool g_nm_mouse_inited;
static bool g_nm_connected;
static bool g_nm_has_area;
static int g_nm_range_w = 1280, g_nm_range_h = 720;
static int g_nm_area_x, g_nm_area_y, g_nm_area_w, g_nm_area_h;
static int32_t g_nm_x = 640, g_nm_y = 360;
static uint32_t g_nm_sources;
static uint64_t g_nm_last_s1_sn;
static uint64_t g_nm_out_sn;
static O2nNmouseState g_nm_ring[S1_HID_MOUSE_SLOTS];
static uint32_t g_nm_ring_head;
static uint32_t g_nm_ring_count;

void o2n_s2_hid_set_sdk(const O2nS2Hid *sdk)
{
    g_hid_sdk = *sdk;
    __atomic_store_n(&g_nm_mouse_inited, false, __ATOMIC_RELEASE);
}

static inline void nm_lock(void)
{
    while (__atomic_exchange_n(&g_nm_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
#if defined(__aarch64__)
        __asm__ volatile("yield" ::: "memory");
#endif
    }
}

static inline void nm_unlock(void)
{
    __atomic_store_n(&g_nm_lock, 0u, __ATOMIC_RELEASE);
}

static void nm_clamp_locked(int64_t x, int64_t y)
{
    int64_t min_x = 0, min_y = 0;
    int64_t max_x = g_nm_range_w > 1 ? (int64_t)g_nm_range_w - 1 : 0;
    int64_t max_y = g_nm_range_h > 1 ? (int64_t)g_nm_range_h - 1 : 0;
    if (g_nm_has_area) {
        if (g_nm_area_x > min_x) {
            min_x = g_nm_area_x;
        }
        if (g_nm_area_y > min_y) {
            min_y = g_nm_area_y;
        }
        int64_t ax_end = (int64_t)g_nm_area_x + (int64_t)g_nm_area_w - 1;
        int64_t ay_end = (int64_t)g_nm_area_y + (int64_t)g_nm_area_h - 1;
        if (ax_end < max_x) {
            max_x = ax_end;
        }
        if (ay_end < max_y) {
            max_y = ay_end;
        }
        if (max_x < min_x) {
            max_x = min_x;
        }
        if (max_y < min_y) {
            max_y = min_y;
        }
    }
    if (x < min_x) {
        x = min_x;
    } else if (x > max_x) {
        x = max_x;
    }
    if (y < min_y) {
        y = min_y;
    } else if (y > max_y) {
        y = max_y;
    }
    g_nm_x = (int32_t)x;
    g_nm_y = (int32_t)y;
}

static void nm_push_locked(const O2nNmouseState *ns)
{
    g_nm_ring_head = (g_nm_ring_head + 1u) % S1_HID_MOUSE_SLOTS;
    g_nm_ring[g_nm_ring_head] = *ns;
    if (g_nm_ring_count < S1_HID_MOUSE_SLOTS) {
        g_nm_ring_count++;
    }
}

static bool nm_valid_handle(uint64_t handle)
{
    return handle == NMOUSE_HANDLE_MERGED || handle == NMOUSE_HANDLE_JOY_RIGHT;
}

static void nm_poll_locked(void)
{
    uint64_t a = __atomic_load_n(&g_o2n_hid_shmem, __ATOMIC_ACQUIRE);
    if (!a) {
        return;
    }
    const O2nS1MouseLifo *lifo =
        (const O2nS1MouseLifo *)(uintptr_t)(a + S1_HID_MOUSE_OFFSET);

    typedef struct {
        uint64_t slot_sn;
        O2nS1MouseState st;
    } SnapItem;
    SnapItem snap[S1_HID_MOUSE_SLOTS];
    uint32_t count = 0;
    for (uint32_t k = 0; k < S1_HID_MOUSE_SLOTS; k++) {
        const O2nS1MouseSlot *slot = &lifo->storage[k];
        uint64_t sn1 = __atomic_load_n(&slot->sampling_number, __ATOMIC_ACQUIRE);
        if (!sn1) {
            continue;
        }
        O2nS1MouseState st;
        st.sampling_number = __atomic_load_n(&slot->state.sampling_number, __ATOMIC_ACQUIRE);
        st.x = __atomic_load_n(&slot->state.x, __ATOMIC_ACQUIRE);
        st.y = __atomic_load_n(&slot->state.y, __ATOMIC_ACQUIRE);
        st.delta_x = __atomic_load_n(&slot->state.delta_x, __ATOMIC_ACQUIRE);
        st.delta_y = __atomic_load_n(&slot->state.delta_y, __ATOMIC_ACQUIRE);
        st.wheel_delta_x = __atomic_load_n(&slot->state.wheel_delta_x, __ATOMIC_ACQUIRE);
        st.wheel_delta_y = __atomic_load_n(&slot->state.wheel_delta_y, __ATOMIC_ACQUIRE);
        st.buttons = __atomic_load_n(&slot->state.buttons, __ATOMIC_ACQUIRE);
        st.attributes = __atomic_load_n(&slot->state.attributes, __ATOMIC_ACQUIRE);
        if (__atomic_load_n(&slot->sampling_number, __ATOMIC_ACQUIRE) != sn1) {
            continue;
        }
        /* In HOS HID LIFO, outer slot->sampling_number is the atomic entry counter
           (often state.sampling_number + 1); never reject on state.sampling_number != sn1. */
        uint32_t pos = count;
        while (pos > 0 && snap[pos - 1].slot_sn > sn1) {
            snap[pos] = snap[pos - 1];
            pos--;
        }
        if (pos > 0 && snap[pos - 1].slot_sn == sn1) {
            continue;
        }
        snap[pos].slot_sn = sn1;
        snap[pos].st = st;
        count++;
    }
    if (!count) {
        return;
    }
    if (snap[count - 1].slot_sn < g_nm_last_s1_sn) {
        g_nm_last_s1_sn = 0;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint64_t slot_sn = snap[i].slot_sn;
        const O2nS1MouseState *s = &snap[i].st;
        if (slot_sn <= g_nm_last_s1_sn) {
            continue;
        }
        bool connected = (s->attributes & S1_HID_MOUSE_CONNECTED) != 0;
        g_nm_connected = connected;
        if (connected) {
            nm_clamp_locked((int64_t)g_nm_x + (int64_t)s->delta_x,
                            (int64_t)g_nm_y + (int64_t)s->delta_y);
        }
        O2nNmouseState ns;
        ns.reserved = 0;
        ns.sampling_number = ++g_nm_out_sn;
        ns.x = g_nm_x;
        ns.y = g_nm_y;
        ns.delta_x = connected ? s->delta_x : 0;
        ns.delta_y = connected ? s->delta_y : 0;
        ns.wheel_delta_x = connected ? s->wheel_delta_x : 0;
        ns.wheel_delta_y = connected ? s->wheel_delta_y : 0;
        ns.buttons = connected ? s->buttons : 0;
        /* Switch 2 Nmouse consumers check bit 1 (connected) and bit 0 (active/surface). */
        ns.attributes = connected ? (s->attributes | 3u) : 0u;
        nm_push_locked(&ns);
        g_nm_last_s1_sn = slot_sn;
    }
}

void o2n_s2_nmouse_initialize(void *work, size_t size, int w, int h)
{
    (void)work;
    (void)size;
    nm_lock();
    g_nm_range_w = w > 0 ? w : 1280;
    g_nm_range_h = h > 0 ? h : 720;
    g_nm_has_area = false;
    g_nm_x = g_nm_range_w / 2;
    g_nm_y = g_nm_range_h / 2;
    g_nm_ring_count = 0;
    g_nm_ring_head = 0;
    g_nm_last_s1_sn = 0;
    nm_unlock();
    FIRST("nn::hid::InitializeNmouse: bridged to Switch 1 USB mouse (HidSharedMemory->mouse)");
    /* Ensure Switch 1 hid activates USB mouse sampling even if the game only
       uses Switch 2's Nmouse API and never calls nn::hid::InitializeMouse(). */
    if (g_hid_sdk.init_mouse &&
        !__atomic_exchange_n(&g_nm_mouse_inited, true, __ATOMIC_ACQ_REL)) {
        typedef void (*InitMouseFn)(void);
        ((InitMouseFn)(uintptr_t)g_hid_sdk.init_mouse)();
    }
}

/* The overload with a pointer type. */
void o2n_s2_nmouse_initialize_type(void *work, size_t size, int w, int h, uint32_t type)
{
    (void)type;
    o2n_s2_nmouse_initialize(work, size, w, h);
}

void o2n_s2_nmouse_set_ranges(int w, int h)
{
    FIRST("nn::hid::SetNmousePointerRanges: updated bridge pointer range");
    nm_lock();
    if (w > 0) {
        g_nm_range_w = w;
    }
    if (h > 0) {
        g_nm_range_h = h;
    }
    nm_clamp_locked(g_nm_x, g_nm_y);
    nm_unlock();
}

void o2n_s2_nmouse_get_ranges(int *w, int *h)
{
    FIRST("nn::hid::GetNmousePointerRanges: the ranges the game set");
    nm_lock();
    if (w) {
        *w = g_nm_range_w;
    }
    if (h) {
        *h = g_nm_range_h;
    }
    nm_unlock();
}

/* RestrictNmousePointer(float, float, float, float): the floats arrive in
   registers this code (built without floating point) leaves alone. */
void o2n_s2_nmouse_restrict(void)
{
    FIRST("nn::hid::RestrictNmousePointer: ignored (no FP in game-thread hook)");
}

void o2n_s2_nmouse_area(int x, int y, int w, int h)
{
    FIRST("nn::hid::SetNmousePointerMovementArea: clamped bridge pointer area");
    nm_lock();
    if (w > 0 && h > 0) {
        g_nm_area_x = x;
        g_nm_area_y = y;
        g_nm_area_w = w;
        g_nm_area_h = h;
        g_nm_has_area = true;
    } else {
        g_nm_has_area = false;
    }
    nm_clamp_locked(g_nm_x, g_nm_y);
    nm_unlock();
}

void o2n_s2_nmouse_finalize(void)
{
    FIRST("nn::hid::FinalizeNmouse: stopped bridge");
    nm_lock();
    g_nm_ring_count = 0;
    g_nm_ring_head = 0;
    nm_unlock();
}

void o2n_s2_nmouse_sources(uint32_t types)
{
    FIRST("nn::hid::SetMergedNmouseSourceTypes: recorded source mask");
    nm_lock();
    g_nm_sources = types;
    nm_unlock();
}

bool o2n_s2_nmouse_merged(uint64_t *out)
{
    FIRST("nn::hid::GetMergedNmouseHandle: bridged USB mouse handle");
    if (out) {
        *out = NMOUSE_HANDLE_MERGED;
    }
    return true;
}

bool o2n_s2_nmouse_standard(uint64_t *out)
{
    (void)out;
    FIRST("nn::hid::GetStandardMouseNmouseHandle: none (routing USB mouse as Joy-Con 2 mouse)");
    return false;
}

bool o2n_s2_nmouse_npad_id(uint32_t *out, uint64_t handle)
{
    FIRST("nn::hid::GetNpadIdType: Npad No1 (0) for bridged Joy-Con 2 mouse handle");
    if (handle != NMOUSE_HANDLE_JOY_RIGHT) {
        return false;
    }
    if (out) {
        *out = 0u; /* NpadId::No1 */
    }
    return true;
}

bool o2n_s2_nmouse_state(void *out, uint64_t handle)
{
    FIRST("nn::hid::GetNmouseState: reading Switch 1 USB mouse");
    if (!out || !nm_valid_handle(handle)) {
        return false;
    }
    nm_lock();
    nm_poll_locked();
    bool ok = g_nm_ring_count > 0;
    if (ok) {
        *(O2nNmouseState *)out = g_nm_ring[g_nm_ring_head];
    }
    nm_unlock();
    return ok;
}

bool o2n_s2_nmouse_enable(uint64_t handle, bool on)
{
    (void)on;
    FIRST("nn::hid::EnableNmousePointer: accepted");
    return nm_valid_handle(handle);
}

bool o2n_s2_nmouse_position(uint64_t handle, int x, int y)
{
    FIRST("nn::hid::SetNmousePointerPosition: moved bridge pointer");
    if (!nm_valid_handle(handle)) {
        return false;
    }
    nm_lock();
    nm_clamp_locked(x, y);
    nm_unlock();
    return true;
}

int o2n_s2_nmouse_handles(void *out, int n, uint32_t id)
{
    FIRST("nn::hid::GetNmouseHandles: exposing USB mouse as Joy-Con 2 Right on Npad No1");
    if (!out || n < 1 || id != 0u) {
        return 0;
    }
    nm_lock();
    nm_poll_locked();
    bool connected = g_nm_connected;
    nm_unlock();
    if (!connected) {
        return 0;
    }
    ((uint64_t *)out)[0] = NMOUSE_HANDLE_JOY_RIGHT;
    return 1;
}

bool o2n_s2_nmouse_types(uint32_t *out, uint64_t handle)
{
    FIRST("nn::hid::GetNmouseTypeSet: reporting Joy-Con 2 Right mouse (0x4) when connected");
    if (!out) {
        return false;
    }
    if (!nm_valid_handle(handle)) {
        *out = 0;
        return true;
    }
    nm_lock();
    nm_poll_locked();
    bool connected = g_nm_connected;
    uint32_t sources = g_nm_sources;
    nm_unlock();
    if (!connected) {
        *out = 0;
    } else if (handle == NMOUSE_HANDLE_MERGED && sources) {
        *out = sources & 4u;
    } else {
        *out = 4u; /* BIT(2): JoyRightJcms */
    }
    return true;
}

bool o2n_s2_nmouse_states(int *count, void *out, int n, uint64_t handle)
{
    FIRST("nn::hid::GetNmouseStates: reading Switch 1 USB mouse history");
    if (!count) {
        return false;
    }
    if (!out || n <= 0 || !nm_valid_handle(handle)) {
        *count = 0;
        return true;
    }
    nm_lock();
    nm_poll_locked();
    uint32_t k = g_nm_ring_count;
    if ((uint32_t)n < k) {
        k = (uint32_t)n;
    }
    O2nNmouseState *dst = (O2nNmouseState *)out;
    for (uint32_t i = 0; i < k; i++) {
        uint32_t idx = (g_nm_ring_head + S1_HID_MOUSE_SLOTS - i) % S1_HID_MOUSE_SLOTS;
        dst[i] = g_nm_ring[idx];
    }
    nm_unlock();
    *count = (int)k;
    return true;
}

void o2n_s2_nmouse_config(const void *config)
{
    (void)config;
    FIRST("nn::hid::SetNmouseButtonConfig*: accepted");
}

/* --- nn::nifm network profile ------------------------------------------------- */

/* The Switch 2 SDK's nn::nifm::GetCurrentNetworkProfile asks IGeneralService
   for command 101, a 0x1b4-byte profile (sf::NetworkProfileDataV2). A
   Switch 1's nifm does not have it: a recent Switch 1 SDK's proxy for that
   interface ends at command 57. A Switch 1 server answers a command it does
   not know with an error (fs) or closes the session (am). The SDK's
   GetCurrentProxySetting calls it. This does what the SDK function does,
   with Switch 1 command 5 in place of 101: GetCurrentNetworkProfile in the
   older 0x17c-byte layout (sf::NetworkProfileDataV1), which a Switch 1 SDK
   asks for and the Switch 2 SDK's proxy still has. The SDK's own converter
   turns that layout into its NetworkProfileDataV2. */
#define NIFM_V1_SIZE 0x17cu
#define NIFM_SLOT_RELEASE 1u
#define NIFM_SLOT_CMD5 7u /* proxy vtable offset 56 */

static O2nS2Nifm g_nifm;

void o2n_s2_nifm_set_sdk(const O2nS2Nifm *sdk)
{
    g_nifm = *sdk;
}

/* The proxy thunk for command 5 loads the profile size and the command ID
   (mov w2, #0x17c; mov w3, #5) before it branches to the request code. */
bool o2n_s2_nifm_is_cmd5(const uint32_t *thunk)
{
    bool size = false, cmd = false;
    for (unsigned i = 0; i < 4; i++) {
        size |= thunk[i] == 0x52802F82u;
        cmd |= thunk[i] == 0x528000A3u;
    }
    return size && cmd;
}

uint32_t o2n_s2_nifm_current_profile(void *out)
{
    typedef uint32_t (*GetFn)(void **);
    typedef uint32_t (*Cmd5Fn)(void *, void *);
    typedef void (*ReleaseFn)(void *);
    typedef void (*ConvertFn)(void *, const void *);
    if (!g_nifm.general_service || !g_nifm.convert_v1) {
        FIRST("nn::nifm::GetCurrentNetworkProfile: the SDK's general service or profile "
              "converter was not found; answered with an error (Switch 1 nifm has no command "
              "101)");
        return O2N_IPC_RC_UNKNOWN_COMMAND;
    }
    void *gs = NULL;
    uint32_t rc = ((GetFn)(uintptr_t)g_nifm.general_service)(&gs);
    if (rc == 0 && gs) {
        void *const *vt = *(void *const *const *)gs;
        if (!o2n_s2_nifm_is_cmd5((const uint32_t *)vt[NIFM_SLOT_CMD5])) {
            FIRST("nn::nifm::GetCurrentNetworkProfile: the proxy's slot 7 is not command 5; "
                  "answered with an error (Switch 1 nifm has no command 101)");
            rc = O2N_IPC_RC_UNKNOWN_COMMAND;
        } else {
            FIRST("nn::nifm::GetCurrentNetworkProfile: sent as Switch 1 IGeneralService "
                  "command 5 (0x17c-byte profile) and converted by the SDK");
            uint64_t buf[(NIFM_V1_SIZE + 7) / 8];
            o2n_memset(buf, 0, sizeof(buf));
            rc = ((Cmd5Fn)vt[NIFM_SLOT_CMD5])(gs, buf);
            if (rc == 0) {
                ((ConvertFn)(uintptr_t)g_nifm.convert_v1)(out, buf);
            }
        }
    }
    if (gs) {
        void *const *vt = *(void *const *const *)gs;
        ((ReleaseFn)vt[NIFM_SLOT_RELEASE])(gs);
    }
    return rc;
}

/* --- nn::pl: the Switch 1's fonts (Nx) ---------------------------------------- */

static O2nS2Pl g_pl;

void o2n_s2_pl_set_sdk(const O2nS2Pl *sdk)
{
    g_pl = *sdk;
}

bool o2n_s2_pl_request_load_nx_font(void *work, size_t size)
{
    (void)work;
    (void)size;
    FIRST("nn::pl::RequestLoadNxFont: done at once (the Switch 1's shared fonts are loaded)");
    return true;
}

bool o2n_s2_pl_get_builtin_font_nx(void *out, uint32_t type, bool flag)
{
    typedef bool (*Fn)(void *, uint32_t, bool);
    if (!g_pl.get_builtin_ounce) {
        FIRST("nn::pl::GetBuiltInFontData (Nx): no built-in font function in this SDK, no font");
        return false;
    }
    FIRST("nn::pl::GetBuiltInFontData (Nx): answered with the SDK's built-in fonts");
    return ((Fn)(uintptr_t)g_pl.get_builtin_ounce)(out, type, flag);
}

bool o2n_s2_pl_get_builtin_font_set_nx(int *out_count, void *out, const uint8_t *types,
                                       int count, uint64_t lang_code, bool flag)
{
    typedef bool (*Fn)(int *, void *, const uint8_t *, int, uint64_t, bool);
    if (!g_pl.get_builtin_set_ounce) {
        FIRST("nn::pl::GetBuiltInFontDataSet (Nx): no built-in font function in this SDK, "
              "no fonts");
        if (out_count) {
            *out_count = 0;
        }
        return false;
    }
    FIRST("nn::pl::GetBuiltInFontDataSet (Nx): answered with the SDK's built-in fonts");
    return ((Fn)(uintptr_t)g_pl.get_builtin_set_ounce)(out_count, out, types, count, lang_code,
                                                       flag);
}
