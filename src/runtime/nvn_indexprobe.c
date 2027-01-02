/*
 * The negative index probe (negative_index_probe; NVN service thread, inside
 * the NVN self-test while its deko3d device is up): a compute shader reads,
 * writes, adds and compares-and-swaps before the start of storage buffers the
 * self-test names (nvn_selftest.c index_probe). The address the GPU then uses
 * lies 4 GiB further up, where the runtime maps the pools' memory once more
 * (o2n/gpushare.h, lanes): each access must do there what it would do at the
 * place it means. Where no memory is, reads give 0 whatever was written. Run
 * on a queue of its own, so that a fault stops no other.
 */

#include <switch.h>

#include <deko3d.h>
#include <stdio.h>
#include <string.h>

#include "indexprobe_csh_dksh.h"
#include "nvn_priv.h"
#include "o2n/nvn_pack.h"

#define IP_CMD_SIZE 0x10000u
#define IP_SLOT 0x200u /* uniforms, then the results at IP_RESULT */
#define IP_EXPECT 0x80u /* what the results should be (the shader does not look) */
#define IP_RESULT 0x100u
#define IP_WAIT_NS 5000000000ll
#define IP_SCRATCH 0x800u /* what a compute queue needs at least (uam: CRS stack) */
#define IP_UNSET 0x5EED5EEDu

/* The shader's operations, and what is done at each place. */
enum { OP_READ, OP_STORE, OP_ADD, OP_SWAP };
static const struct {
    uint32_t op, value;
    const char *name;
} k_step[] = {{OP_READ, 0, "read"},
              {OP_STORE, 0x1DE0001, "store"},
              {OP_READ, 0, "read after the store"},
              {OP_ADD, 0x1DE0002, "add"},
              {OP_SWAP, 0x1DE0004, "compare-and-swap"},
              {OP_READ, 0, "read after them all"}};
#define IP_OPS ((uint32_t)(sizeof(k_step) / sizeof(k_step[0])))

/* Step k at *w (NULL: no memory there): what the shader gives. */
static uint32_t step_model(uint32_t k, uint32_t *w)
{
    const uint32_t was = w ? *w : 0, v = k_step[k].value;
    if (w && k_step[k].op != OP_READ) {
        *w = k_step[k].op == OP_ADD ? was + v : v;
    }
    return k_step[k].op == OP_STORE ? 0 : was;
}

uint32_t o2n_nvn_index_probe(DkDevice dev, const NvnIndexSpot *spot, uint32_t n, uint32_t *mem,
                             char *out, size_t outsz)
{
    O2nDkshHeader dh;
    memcpy(&dh, indexprobe_csh_dksh, sizeof(dh));
    const uint32_t slots = (n * IP_OPS * IP_SLOT + DK_MEMBLOCK_ALIGNMENT - 1) &
                           ~(DK_MEMBLOCK_ALIGNMENT - 1);
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, dev,
                            (dh.code_size + DK_SHADER_CODE_UNUSABLE_SIZE + DK_MEMBLOCK_ALIGNMENT -
                             1) & ~(DK_MEMBLOCK_ALIGNMENT - 1));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    DkMemBlock code = o2n_nvn_memblock(&mm);
    dkMemBlockMakerDefaults(&mm, dev, IP_CMD_SIZE + slots);
    DkMemBlock data = code ? o2n_nvn_memblock(&mm) : NULL;
    DkQueue q = NULL;
    DkCmdBuf cb = NULL;
    uint32_t failed = 1;
    snprintf(out, outsz, "no memory for the shader, its queue or its commands");
    if (!data) {
        goto out;
    }
    memcpy(dkMemBlockGetCpuAddr(code), indexprobe_csh_dksh + dh.control_size, dh.code_size);
    DkShader sh;
    DkShaderMaker sm;
    dkShaderMakerDefaults(&sm, code, 0);
    sm.control = indexprobe_csh_dksh;
    dkShaderInitialize(&sh, &sm);
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, dev);
    qm.flags = DkQueueFlags_Compute;
    qm.perWarpScratchMemorySize = IP_SCRATCH;
    q = dkQueueCreate(&qm);
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, dev);
    cb = q ? dkCmdBufCreate(&cm) : NULL;
    if (!cb || !dkShaderIsValid(&sh)) {
        goto out;
    }

    uint8_t *cpu = (uint8_t *)dkMemBlockGetCpuAddr(data) + IP_CMD_SIZE;
    const DkGpuAddr gpu = dkMemBlockGetGpuAddr(data) + IP_CMD_SIZE;
    const DkShader *shp = &sh;
    dkCmdBufAddMemory(cb, data, 0, IP_CMD_SIZE);
    dkCmdBufBindShaders(cb, DkStageFlag_Compute, &shp, 1);
    for (uint32_t i = 0; i < n * IP_OPS; i++) {
        const NvnIndexSpot *s = &spot[i / IP_OPS];
        const uint32_t k = i % IP_OPS, at = i * IP_SLOT;
        uint32_t *w = s->word != O2N_INDEX_NONE ? &mem[s->word] : NULL;
        const int32_t p[4] = {(int32_t)k_step[k].op, s->index, (int32_t)k_step[k].value,
                              w ? (int32_t)*w : 0};
        memcpy(cpu + at, p, sizeof(p));
        const uint32_t gives = step_model(k, w);
        const uint32_t expect[2] = {s->first != O2N_INDEX_NONE ? mem[s->first] : 0, gives};
        memcpy(cpu + at + IP_EXPECT, expect, sizeof(expect));
        ((uint32_t *)(cpu + at + IP_RESULT))[0] = ((uint32_t *)(cpu + at + IP_RESULT))[1] =
            IP_UNSET;
        dkCmdBufBindUniformBuffer(cb, DkStage_Compute, 0, gpu + at, 0x100);
        dkCmdBufBindStorageBuffer(cb, DkStage_Compute, 0, s->gpu, 0x100);
        dkCmdBufBindStorageBuffer(cb, DkStage_Compute, 1, gpu + at + IP_RESULT, 0x10);
        dkCmdBufDispatchCompute(cb, 1, 1, 1);
        dkCmdBufBarrier(cb, DkBarrier_Full, DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
    }
    const uint32_t e0 = o2n_nvn_dk_errors();
    dkQueueSubmitCommands(q, dkCmdBufFinishList(cb));
    DkFence done;
    dkQueueSignalFence(q, &done, true);
    dkQueueFlush(q);
    const DkResult wr = dkFenceWait(&done, IP_WAIT_NS);
    if (wr != DkResult_Success || o2n_nvn_dk_errors() != e0 || dkQueueIsInErrorState(q)) {
        snprintf(out, outsz, "the GPU did not finish (wait %d, deko3d errors %u)", (int)wr,
                 o2n_nvn_dk_errors() - e0);
        o2n_nvn_channel_log("negative index probe", q);
        return 1; /* the GPU may still use the queue and its memory: they stay */
    }
    failed = 0;
    for (uint32_t i = 0; i < n * IP_OPS; i++) {
        const NvnIndexSpot *s = &spot[i / IP_OPS];
        const uint32_t *r = (const uint32_t *)(cpu + i * IP_SLOT + IP_RESULT);
        const uint32_t *e = (const uint32_t *)(cpu + i * IP_SLOT + IP_EXPECT);
        if ((r[0] != e[0] || r[1] != e[1]) && !failed++) {
            snprintf(out, outsz,
                     "%s, index %d, %s: gave 0x%08x, should be 0x%08x (the buffer's first word "
                     "read as 0x%08x, should be 0x%08x)",
                     s->name, s->index, k_step[i % IP_OPS].name, r[1], e[1], r[0], e[0]);
        }
    }
out:
    if (q) {
        dkQueueDestroy(q);
    }
    if (cb) {
        dkCmdBufDestroy(cb);
    }
    if (data) {
        dkMemBlockDestroy(data);
    }
    if (code) {
        dkMemBlockDestroy(code);
    }
    return failed;
}
