/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Frame generation at the present (src/runtime/nvn_fg.cpp). NVN service thread only. */
#pragma once
#include <deko3d.h>
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void o2n_fg_log(const char *line); /* nvn_dk.c */
/* The images the present draws into (real) and frame generation fills (made). */
bool o2n_fg_images(DkDevice dev, uint32_t img_w, uint32_t img_h, const DkImage **real,
                   const DkImage **made);
/* The real picture (w x h of the real image) through the generator, on its own queue after fence
   before; done is signalled after it. mode: the counter's marks (1 to 3), 0 hides the counter. -1: failed, done not signalled. 0: no generated frame yet.
   1: made holds one. */
int o2n_fg_run(DkDevice dev, uint32_t w, uint32_t h, int mode, int shown_fps, int real_fps, const DkFence *before, DkFence *done);
void o2n_fg_reset(void);
void o2n_fg_failed(void);
uint32_t o2n_fg_gpu_us(void);
#ifdef __cplusplus
}
#endif
