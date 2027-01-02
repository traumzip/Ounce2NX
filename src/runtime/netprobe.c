/* The network probe (game.ini network_probe = on): a boot test, before the
   game's code runs, of a game's shared sessions (o2n/sesspool.h) on the
   console's network module. It does what the SDK's socket library does, with
   its requests sent the way the gate sends a game's: it clones a session of
   bsd:s, registers a client and opens two UDP sockets on the loopback
   address. Then two threads each wait in a receive while this one goes on
   making calls and at last sends each its packet. It checks that
     - the clones are the same handle and cost no session,
     - calls return while both receives wait,
     - both packets arrive,
     - as many sessions are real as requests ran at once, and one free one,
     - nothing is left after the closes.
   The receives end by themselves after RECV_MAX_S, so a failure cannot hang
   the boot. Needs no internet connection. */

#include <switch.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>

#include "o2n/boot.h"
#include "o2n/gate.h"
#include "o2n/ipc.h"
#include "o2n/log.h"
#include "o2n/netprobe.h"
#include "o2n/sesspool.h"

#define HELD 8u /* the session and its clones */
#define READERS 2u
#define CALLS 64u
#define CALL_MAX_MS 100u /* a call that waited for a receive takes seconds */
#define RECV_MAX_S 3

/* Commands of the bsd services (libnx, services/bsd.c). */
enum { REGISTER = 0, MONITOR = 1, SOCKET = 2, RECVFROM = 9, SENDTO = 11, BIND = 13,
       GETSOCKNAME = 16, SETSOCKOPT = 21, CLOSE = 26 };

typedef struct {
    s32 ret, err;
    u32 len;
    u32 pad;
} Reply;

static Service g_bsd, g_monitor;

/* One request, as serviceDispatch makes it, but sent through the gate. */
static Result call(Service *s, u32 cmd, const void *in, u32 in_size, Reply *out, u32 out_size,
                   SfDispatchParams p)
{
    void *raw = serviceMakeRequest(s, cmd, 0, in_size, p.in_send_pid, p.buffer_attrs, p.buffers,
                                   0, NULL, p.in_num_handles, p.in_handles);
    if (in_size) {
        memcpy(raw, in, in_size);
    }
    Result rc = o2n_gate_probe_send(s->session);
    void *data = NULL;
    if (R_SUCCEEDED(rc)) {
        rc = serviceParseResponse(s, out_size, &data, 0, NULL, p.out_handle_attrs, NULL);
    }
    if (R_SUCCEEDED(rc) && out_size) {
        memcpy(out, data, out_size);
    }
    return rc;
}

/* A control request; *out gets its first data word or its handle. */
static Result control(Handle h, u32 cmd, u32 *out)
{
    cmifMakeControlRequest(armGetTls(), cmd, 0);
    Result rc = o2n_gate_probe_send(h);
    CmifResponse resp = {0};
    if (R_SUCCEEDED(rc)) {
        rc = cmifParseResponse(&resp, armGetTls(), false, cmd == 0 ? 4 : cmd == 3 ? 2 : 0);
    }
    if (R_SUCCEEDED(rc)) {
        *out = cmd == 2 ? resp.move_handles[0] : cmd == 3 ? *(u16 *)resp.data : *(u32 *)resp.data;
    }
    return rc;
}

/* A socket call's return value, or -1 with the reason in the log. */
static s32 value(const char *what, Result rc, const Reply *r)
{
    if (R_FAILED(rc) || r->ret < 0) {
        O2N_ERR("network probe: %s: 0x%x, returned %d, errno %d", what, rc, r->ret, r->err);
        return -1;
    }
    return r->ret;
}

typedef struct {
    s32 fd;
    struct sockaddr_in at;
    Thread thread;
    bool started;
    u32 done;
    Result rc;
    Reply reply;
    u32 got;
} Reader;

static Reader g_reader[READERS] = {{.fd = -1}, {.fd = -1}};

static void reader_main(void *arg)
{
    Reader *r = arg;
    const s32 in[2] = {r->fd, 0};
    struct sockaddr_in from = {0};
    r->rc = call(&g_bsd, RECVFROM, in, sizeof(in), &r->reply, 12, (SfDispatchParams){
        .buffer_attrs = {SfBufferAttr_HipcAutoSelect | SfBufferAttr_Out,
                         SfBufferAttr_HipcAutoSelect | SfBufferAttr_Out},
        .buffers = {{&r->got, sizeof(r->got)}, {&from, sizeof(from)}},
    });
    __atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
}

/* Two UDP sockets, each bound to a loopback port the module picks. */
static bool open_socket(Reader *r)
{
    const s32 in[3] = {AF_INET, SOCK_DGRAM, IPPROTO_UDP};
    Reply o = {0};
    r->fd = value("socket", call(&g_bsd, SOCKET, in, sizeof(in), &o, 8, (SfDispatchParams){0}), &o);
    if (r->fd < 0) {
        return false;
    }
    const s32 opt[3] = {r->fd, SOL_SOCKET, SO_RCVTIMEO};
    const struct timeval tv = {.tv_sec = RECV_MAX_S};
    Result rc = call(&g_bsd, SETSOCKOPT, opt, sizeof(opt), &o, 8, (SfDispatchParams){
        .buffer_attrs = {SfBufferAttr_HipcAutoSelect | SfBufferAttr_In},
        .buffers = {{&tv, sizeof(tv)}},
    });
    if (value("receive timeout", rc, &o) < 0) {
        return false;
    }
    r->at = (struct sockaddr_in){.sin_len = sizeof(r->at), .sin_family = AF_INET,
                                 .sin_addr = {htonl(INADDR_LOOPBACK)}};
    rc = call(&g_bsd, BIND, &r->fd, 4, &o, 8, (SfDispatchParams){
        .buffer_attrs = {SfBufferAttr_HipcAutoSelect | SfBufferAttr_In},
        .buffers = {{&r->at, sizeof(r->at)}},
    });
    return value("bind to the loopback address", rc, &o) >= 0;
}

static Result sockname(Reader *r, struct sockaddr_in *at, Reply *o)
{
    return call(&g_bsd, GETSOCKNAME, &r->fd, 4, o, 12, (SfDispatchParams){
        .buffer_attrs = {SfBufferAttr_HipcAutoSelect | SfBufferAttr_Out},
        .buffers = {{at, sizeof(*at)}},
    });
}

static bool stats_of(Handle h, O2nSessStats *s)
{
    for (u32 k = 0; o2n_sesspool_stats(k, s); k++) {
        if (s->handle == h) {
            return true;
        }
    }
    return false;
}

static u64 ms_since(u64 t0)
{
    return armTicksToNs(armGetSystemTick() - t0) / 1000000;
}

/* The part with both receives waiting. */
static bool overlap(void)
{
    for (u32 k = 0; k < READERS; k++) {
        Reader *r = &g_reader[k];
        Reply o = {0};
        if (!open_socket(r) || value("getsockname", sockname(r, &r->at, &o), &o) < 0) {
            return false;
        }
        Result rc = threadCreate(&r->thread, reader_main, r, NULL, 0x10000, 0x2c, -2);
        if (R_SUCCEEDED(rc)) {
            rc = threadStart(&r->thread);
            r->started = R_SUCCEEDED(rc);
            if (!r->started) {
                threadClose(&r->thread);
            }
        }
        if (!r->started) {
            O2N_ERR("network probe: reader thread: 0x%x", rc);
            return false;
        }
    }
    svcSleepThread(200000000LL); /* both are in their receive by now: checked below */
    bool ok = true;
    u64 longest = 0;
    for (u32 k = 0; k < CALLS; k++) {
        struct sockaddr_in at;
        Reply o = {0};
        u64 t0 = armGetSystemTick();
        ok = value("getsockname during the receives", sockname(&g_reader[k % READERS], &at, &o),
                   &o) >= 0 && ok;
        u64 ms = ms_since(t0);
        longest = ms > longest ? ms : longest;
    }
    u32 waiting = 0;
    for (u32 k = 0; k < READERS; k++) {
        waiting += !__atomic_load_n(&g_reader[k].done, __ATOMIC_ACQUIRE);
    }
    bool free_calls = longest < CALL_MAX_MS && waiting == READERS;
    o2n_log(free_calls ? O2N_LOG_INFO : O2N_LOG_ERROR,
            "network probe: %u calls while %u of %u receives waited, the longest %lu ms: %s", CALLS,
            waiting, READERS, (unsigned long)longest, free_calls ? "passed" : "FAILED");
    ok = ok && free_calls;
    for (u32 k = 0; k < READERS; k++) {
        Reader *r = &g_reader[k];
        const s32 in[2] = {g_reader[0].fd, 0};
        const u32 word = 0x4F320000u + k;
        Reply o = {0};
        Result rc = call(&g_bsd, SENDTO, in, sizeof(in), &o, 8, (SfDispatchParams){
            .buffer_attrs = {SfBufferAttr_HipcAutoSelect | SfBufferAttr_In,
                             SfBufferAttr_HipcAutoSelect | SfBufferAttr_In},
            .buffers = {{&word, sizeof(word)}, {&r->at, sizeof(r->at)}},
        });
        ok = value("send", rc, &o) == (s32)sizeof(word) && ok;
    }
    return ok;
}

static bool finish_readers(void)
{
    bool ok = true;
    for (u32 k = 0; k < READERS; k++) {
        Reader *r = &g_reader[k];
        if (r->started) {
            threadWaitForExit(&r->thread);
            threadClose(&r->thread);
            bool got = value("receive", r->rc, &r->reply) == 4 && r->got == 0x4F320000u + k;
            O2N_INFO("network probe: receive %u: %s", k, got ? "its packet" : "FAILED");
            ok = ok && got;
        }
        if (r->fd >= 0) {
            Reply o = {0};
            (void)value("close", call(&g_bsd, CLOSE, &r->fd, 4, &o, 8, (SfDispatchParams){0}), &o);
        }
    }
    return ok;
}

/* Closes the game's hold on a session as the SDK does: the close request,
   then CloseHandle. */
static void close_hold(Handle h)
{
    cmifMakeCloseRequest(armGetTls(), 0);
    o2n_gate_probe_send(h);
    o2n_gate_probe_close(h);
}

static bool run(TransferMemory *tmem)
{
    const Handle h = g_bsd.session;
    u32 v = 0;
    Result rc = control(h, 3, &v);
    g_bsd.pointer_buffer_size = (u16)v;
    if (R_SUCCEEDED(rc)) {
        rc = control(h, 0, &v);
        g_bsd.object_id = v;
    }
    if (R_FAILED(rc)) {
        O2N_ERR("network probe: domain: 0x%x", rc);
        return false;
    }
    u32 held = 1;
    bool same = true;
    for (; held < HELD && R_SUCCEEDED(rc = control(h, 2, &v)); held++) {
        same = same && v == h;
    }
    O2nSessStats s = {0};
    bool one = stats_of(h, &s) && s.real == 1;
    O2N_INFO("network probe: session held %u times (0x%x), %u real: %s", held, rc, s.real,
             same && one ? "passed" : "FAILED");
    bool ok = held == HELD && same && one;
    if (same && R_SUCCEEDED(rc)) {
        const struct {
            u32 config[8];
            u64 pid, size;
        } in = {{1, 0x8000, 0x10000, 0, 0, 0x2400, 0xA500, 2}, 0, tmem->size};
        u64 pid = 0;
        Reply o = {0};
        rc = call(&g_bsd, REGISTER, &in, sizeof(in), &o, 8, (SfDispatchParams){
            .in_send_pid = true, .in_num_handles = 1, .in_handles = {tmem->handle}});
        if (R_SUCCEEDED(rc)) {
            memcpy(&pid, &o, 8);
            rc = call(&g_monitor, MONITOR, &pid, 8, NULL, 0,
                      (SfDispatchParams){.in_send_pid = true});
        }
        if (R_FAILED(rc)) {
            O2N_ERR("network probe: the client was not registered: 0x%x", rc);
            ok = false;
        } else {
            bool sent = overlap();
            ok = finish_readers() && sent && ok;
            bool count = stats_of(h, &s) && s.most_in_use == READERS + 1 &&
                         s.most_real == READERS + 2 && !s.waited;
            o2n_log(count ? O2N_LOG_INFO : O2N_LOG_ERROR,
                    "network probe: at most %u requests at once on at most %u real sessions, %lu "
                    "waited: %s",
                    s.most_in_use, s.most_real, (unsigned long)s.waited,
                    count ? "passed" : "FAILED");
            ok = ok && count;
        }
    }
    for (u32 k = 0; same && k < held; k++) {
        close_hold(h);
    }
    bool gone = !stats_of(h, &s) && svcCloseHandle(h) != 0;
    O2N_INFO("network probe: after the closes: %s", gone ? "nothing left" : "FAILED");
    return ok && gone;
}

void o2n_net_probe(void)
{
    O2N_INFO("network probe: starts (if the log ends in it, it stopped the boot)");
    o2n_logfile_pump();
    TransferMemory tmem = {0};
    Result rc = tmemCreate(&tmem, 0x4A000, Perm_None);
    const char *name = "bsd:s";
    if (R_SUCCEEDED(rc)) {
        rc = smGetService(&g_bsd, name);
    }
    if (R_SUCCEEDED(rc)) {
        rc = smGetService(&g_monitor, name);
    }
    if (R_SUCCEEDED(rc)) {
        o2n_ipc_name_handle(g_bsd.session, "netprobe");
        o2n_ipc_name_handle(g_monitor.session, "netprobe:monitor");
        bool ok = run(&tmem);
        o2n_log(ok ? O2N_LOG_INFO : O2N_LOG_ERROR, "network probe: %s", ok ? "PASSED" : "FAILED");
    } else {
        O2N_ERR("network probe: not run (0x%x)", rc);
        serviceClose(&g_bsd);
    }
    if (g_monitor.session) {
        close_hold(g_monitor.session);
    }
    tmemClose(&tmem);
    o2n_logfile_pump();
}
