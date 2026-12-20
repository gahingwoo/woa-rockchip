/* oglue.h - see oglue.c */
#ifndef OGLUE_H
#define OGLUE_H
#include <stddef.h>
#include <stdint.h>
#include <linux/v4l2-controls.h>
int og_init(unsigned pic_w, unsigned pic_h, unsigned bit_depth, unsigned stride, const uint32_t *ref_dma,
            const uint32_t *out_dma, unsigned nsurf, uint32_t strm_dma, uint32_t strm_size);
int og_run(const struct v4l2_ctrl_av1_sequence *seq, const struct v4l2_ctrl_av1_frame *frame,
           const struct v4l2_ctrl_av1_film_grain *fg, const struct v4l2_ctrl_av1_tile_group_entry *tge,
           unsigned ntge, unsigned cur, uint64_t ts, uint32_t len);
void og_done(const uint8_t *cdf_out, size_t n);
const uint32_t *og_regs(void);
int og_name(uint32_t a, char *buf, size_t n);
const uint8_t *og_buf(const char *name);
#endif
