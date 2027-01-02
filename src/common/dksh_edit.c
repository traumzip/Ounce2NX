/* Changes to a DKSH shader module before the runtime loads it
   (o2n/dksh_edit.h). */

#include "o2n/dksh_edit.h"

#include <string.h>

#include "o2n/nvn_pack.h"

/* The shader program header (the first 0x50 bytes of the program's code) of
   a module that holds one pixel shader. False for any other module. *program:
   where its program header is in the control section, *entry: where the
   shader program header is in the code section. */
static bool pixel_header(const uint8_t *ctl, uint32_t ctl_size, const uint8_t *code,
                         uint32_t code_size, uint32_t *program, uint32_t *entry, uint32_t sph[20])
{
    O2nDkshHeader dh;
    if (ctl_size < sizeof(dh)) {
        return false;
    }
    memcpy(&dh, ctl, sizeof(dh));
    if (dh.magic != O2N_DKSH_MAGIC || dh.program_count != 1 || dh.control_size > ctl_size ||
        dh.code_size > code_size || (uint64_t)dh.programs_offset + 64 > dh.control_size) {
        return false;
    }
    uint32_t type;
    memcpy(&type, ctl + dh.programs_offset, 4);
    memcpy(entry, ctl + dh.programs_offset + 4, 4);
    if (type != 1 || (uint64_t)*entry + 80 > dh.code_size) {
        return false;
    }
    memcpy(sph, code + *entry, 80);
    *program = dh.programs_offset;
    return (sph[0] & 31) == 2; /* sph_type 2: a pixel shader */
}

bool o2n_dksh_drop_colour(const uint8_t *ctl, uint32_t ctl_size, uint8_t *code,
                          uint32_t code_size)
{
    uint32_t program, entry, sph[20];
    if (!pixel_header(ctl, ctl_size, code, code_size, &program, &entry, sph) || !sph[18] ||
        (sph[19] & 2)) {
        return false;
    }
    sph[18] = 0;
    memcpy(code + entry, sph, sizeof(sph));
    return true;
}

bool o2n_dksh_drop_depth(uint8_t *ctl, uint32_t ctl_size, uint8_t *code, uint32_t code_size)
{
    uint32_t program, entry, d8, sph[20];
    uint16_t zcull;
    if (!pixel_header(ctl, ctl_size, code, code_size, &program, &entry, sph)) {
        return false;
    }
    uint8_t *ph = ctl + program;
    memcpy(&d8, ph + 44, 4);
    memcpy(&zcull, ph + 48, 2);
    /* The depth output bit, and the two parameters as uam sets them for a
       depth write. */
    if (!(sph[19] & 2) || zcull != 0x11 || d8 != 0x087F6080u) {
        return false;
    }
    uint32_t targets = 0;
    for (uint32_t i = 0; i < 8; i++) {
        targets += (sph[18] >> (4 * i) & 15) != 0;
    }
    sph[19] &= ~2u;
    zcull = 0;
    d8 = targets >= 3 ? 0x20806080u : 0x087F6080u;
    memcpy(code + entry, sph, sizeof(sph));
    memcpy(ph + 44, &d8, 4);
    memcpy(ph + 48, &zcull, 2);
    return true;
}

bool o2n_dksh_set_subtiling(uint8_t *ctl, uint32_t ctl_size, uint32_t value)
{
    O2nDkshHeader dh;
    if (ctl_size < sizeof(dh)) {
        return false;
    }
    memcpy(&dh, ctl, sizeof(dh));
    if (dh.magic != O2N_DKSH_MAGIC || dh.program_count != 1 || dh.control_size > ctl_size ||
        (uint64_t)dh.programs_offset + 64 > dh.control_size) {
        return false;
    }
    uint8_t *ph = ctl + dh.programs_offset;
    uint32_t type;
    memcpy(&type, ph, 4);
    if (type != 1) {
        return false;
    }
    memcpy(ph + 44, &value, 4);
    return true;
}
