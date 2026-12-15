// SPDX-License-Identifier: MIT
/*
 * hevc-v4l2-dec: V4L2 stateless HEVC decoder test client for the avd-hevc444
 * experiment (version 2).
 *
 * Two phases:
 *  1. Parse the whole Annex B stream: VPS/SPS/PPS (several ids, re-sent and
 *     changed parameter sets), slice segment headers (several slices and
 *     dependent slice segments per picture, entry points, weighted
 *     prediction, short-term RPS), POC, the DPB and reference lists, and
 *     the display order. Every picture gets its V4L2 controls and a
 *     timestamp up front.
 *  2. Decode one picture at a time (one request in flight, so per-frame
 *     latency is exact) with a recycled pool of CAPTURE buffers: a buffer
 *     returns to the pool once no later picture references its picture.
 *     When the coded size or chroma format changes at an IRAP picture, the
 *     queues are stopped, the buffers freed and the formats renegotiated in
 *     the same file handle (or, with -R, on a freshly opened device).
 *
 * Checking:
 *  - With -c <ref.crc> (scripts/make-ref-crc.py) every decoded picture is
 *    compared plane by plane (CRC-32 of Y, Cb, Cr, cropped to the
 *    conformance window) with FFmpeg's software output in display order.
 *  - The first -k pictures (default 16 without -c, 2 with it) are decoded
 *    into buffers pre-filled with the 0xdeadbeef sentinel and dumped whole
 *    (prefix.NN.bin), so scripts/compare.py and scripts/written-regions.py
 *    can tell which bytes the decoder wrote. Mismatching pictures are
 *    dumped too (at most 4).
 *
 * Stops at the first error or timeout and never retries.
 * Exit codes: 0 ok, 1 usage, 2 setup/format refused, 3 frame error,
 * 4 timeout, 5 decoded fine but differs from the reference.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#include <linux/media.h>
#include <linux/videodev2.h>
#include <linux/v4l2-controls.h>
#ifndef V4L2_PIX_FMT_P210
#define V4L2_PIX_FMT_P210 v4l2_fourcc('P','2','1','0')
#endif

#define SENTINEL 0xdeadbeefu
#define MAX_CAP 32
#define NUM_OUT 2
#define MAX_RPS 65
#define MAX_SLICES 600
#define MAX_EP 4096
#define MAX_MISMATCH_DUMPS 4

static void die(int code, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fprintf(stderr, "hevc-v4l2-dec: ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(code);
}

static void *xcalloc(size_t n, size_t s)
{
	void *p = calloc(n ? n : 1, s);

	if (!p)
		die(1, "out of memory");
	return p;
}

/* ---------------------------------------------------------------- bits */
struct nal {
	const uint8_t *raw;	/* NAL including 2-byte header, no start code */
	size_t raw_len;
	uint8_t *rbsp;		/* EPB removed, header included */
	size_t *raw_pos;	/* rbsp index -> raw index */
	size_t rbsp_len;
	int type, tid_plus1;
};

struct br {
	const uint8_t *d;
	size_t len, pos;	/* pos in bits */
};

static unsigned u(struct br *b, int n)
{
	unsigned v = 0;

	while (n--) {
		if (b->pos >= b->len * 8)
			die(2, "bitstream overrun");
		v = (v << 1) | ((b->d[b->pos >> 3] >> (7 - (b->pos & 7))) & 1);
		b->pos++;
	}
	return v;
}

static unsigned ue(struct br *b)
{
	int lz = 0;

	while (!u(b, 1))
		if (++lz > 31)
			die(2, "bad exp-golomb");
	return ((1u << lz) - 1) + u(b, lz);
}

static int se(struct br *b)
{
	unsigned k = ue(b);

	return (k & 1) ? (int)((k + 1) / 2) : -(int)(k / 2);
}

static int ceil_log2(unsigned v)
{
	int n = 0;

	while ((1u << n) < v)
		n++;
	return n;
}

/* ---------------------------------------------------------------- syntax */
struct st_rps {
	int num_neg, num_pos;
	int s0[16], s1[16];
	bool u0[16], u1[16];
};

struct sps {
	struct v4l2_ctrl_hevc_sps v;
	int log2_max_poc_lsb;
	int num_st_rps;
	struct st_rps rps[MAX_RPS];
	bool lt_present, tmvp, sao, sep_colour;
	int chroma_format_idc;
	int ctb_log2, pic_w_ctb, pic_h_ctb;
	int crop_l, crop_r, crop_t, crop_b;	/* in luma samples */
};

struct pps {
	struct v4l2_ctrl_hevc_pps v;
	int sps_id;
	bool dep_slices, output_flag, cabac_init_present, slice_chroma_qp,
	     wp, wbp, tiles, wpp, dbk_override, dbk_disabled, lists_mod,
	     slice_hdr_ext, lf_across_slices;
	int extra_bits, beta, tc;
};

static void parse_ptl(struct br *b, int max_sub_layers_minus1)
{
	bool pp[8] = {0}, lp[8] = {0};
	int i;

	u(b, 8); u(b, 32); u(b, 4); u(b, 32); u(b, 12); /* 2+1+5, flags, 4, 43+1 */
	u(b, 8); /* general_level_idc */
	for (i = 0; i < max_sub_layers_minus1; i++) {
		pp[i] = u(b, 1);
		lp[i] = u(b, 1);
	}
	if (max_sub_layers_minus1 > 0)
		for (i = max_sub_layers_minus1; i < 8; i++)
			u(b, 2);
	for (i = 0; i < max_sub_layers_minus1; i++) {
		if (pp[i]) {
			u(b, 32); u(b, 32); u(b, 24);
		}
		if (lp[i])
			u(b, 8);
	}
}

/* Returns the number of delta POCs of the reference RPS (for V4L2). */
static int parse_st_rps(struct br *b, struct sps *s, int idx, struct st_rps *out)
{
	bool inter = false;
	int ref_ndp = 0, i, j;

	memset(out, 0, sizeof(*out));
	if (idx != 0)
		inter = u(b, 1);
	if (inter) {
		int delta_idx_minus1 = 0, sign, abs_m1, delta_rps;
		bool used[33], use_delta[33];
		const struct st_rps *r;
		int R, n;

		if (idx == s->num_st_rps)
			delta_idx_minus1 = ue(b);
		sign = u(b, 1);
		abs_m1 = ue(b);
		R = idx - (delta_idx_minus1 + 1);
		if (R < 0)
			die(2, "bad inter RPS");
		r = &s->rps[R];
		ref_ndp = r->num_neg + r->num_pos;
		delta_rps = (1 - 2 * sign) * (abs_m1 + 1);
		for (j = 0; j <= ref_ndp; j++) {
			used[j] = u(b, 1);
			use_delta[j] = used[j] ? true : u(b, 1);
		}
		n = 0;
		for (j = r->num_pos - 1; j >= 0; j--) {
			int d = r->s1[j] + delta_rps;
			if (d < 0 && use_delta[r->num_neg + j]) {
				out->s0[n] = d; out->u0[n++] = used[r->num_neg + j];
			}
		}
		if (delta_rps < 0 && use_delta[ref_ndp]) {
			out->s0[n] = delta_rps; out->u0[n++] = used[ref_ndp];
		}
		for (j = 0; j < r->num_neg; j++) {
			int d = r->s0[j] + delta_rps;
			if (d < 0 && use_delta[j]) {
				out->s0[n] = d; out->u0[n++] = used[j];
			}
		}
		out->num_neg = n;
		n = 0;
		for (j = r->num_neg - 1; j >= 0; j--) {
			int d = r->s0[j] + delta_rps;
			if (d > 0 && use_delta[j]) {
				out->s1[n] = d; out->u1[n++] = used[j];
			}
		}
		if (delta_rps > 0 && use_delta[ref_ndp]) {
			out->s1[n] = delta_rps; out->u1[n++] = used[ref_ndp];
		}
		for (j = 0; j < r->num_pos; j++) {
			int d = r->s1[j] + delta_rps;
			if (d > 0 && use_delta[r->num_neg + j]) {
				out->s1[n] = d; out->u1[n++] = used[r->num_neg + j];
			}
		}
		out->num_pos = n;
	} else {
		out->num_neg = ue(b);
		out->num_pos = ue(b);
		if (out->num_neg > 16 || out->num_pos > 16)
			die(2, "bad RPS size");
		for (i = 0; i < out->num_neg; i++) {
			int d = ue(b) + 1;
			out->s0[i] = (i ? out->s0[i - 1] : 0) - d;
			out->u0[i] = u(b, 1);
		}
		for (i = 0; i < out->num_pos; i++) {
			int d = ue(b) + 1;
			out->s1[i] = (i ? out->s1[i - 1] : 0) + d;
			out->u1[i] = u(b, 1);
		}
	}
	return ref_ndp;
}

static void parse_hrd_sub(struct br *b, int cpb_cnt, bool sub_pic)
{
	for (int i = 0; i < cpb_cnt; i++) {
		ue(b); ue(b);
		if (sub_pic) {
			ue(b); ue(b);
		}
		u(b, 1);
	}
}

static void parse_hrd(struct br *b, bool common, int max_sub)
{
	bool nal = false, vcl = false, sub_pic = false;

	if (common) {
		nal = u(b, 1);
		vcl = u(b, 1);
		if (nal || vcl) {
			sub_pic = u(b, 1);
			if (sub_pic) {
				u(b, 8); u(b, 5); u(b, 1); u(b, 5);
			}
			u(b, 4); u(b, 4);
			if (sub_pic)
				u(b, 4);
			u(b, 5); u(b, 5); u(b, 5);
		}
	}
	for (int i = 0; i <= max_sub; i++) {
		bool fixed = u(b, 1), low_delay = false;
		int cpb_cnt = 1;

		if (!fixed)
			fixed = u(b, 1);
		if (fixed)
			ue(b);
		else
			low_delay = u(b, 1);
		if (!low_delay)
			cpb_cnt = ue(b) + 1;
		if (nal)
			parse_hrd_sub(b, cpb_cnt, sub_pic);
		if (vcl)
			parse_hrd_sub(b, cpb_cnt, sub_pic);
	}
}

static void parse_vui(struct br *b, int max_sub)
{
	if (u(b, 1)) {			/* aspect_ratio_info_present */
		if (u(b, 8) == 255) {
			u(b, 16); u(b, 16);
		}
	}
	if (u(b, 1))			/* overscan_info_present */
		u(b, 1);
	if (u(b, 1)) {			/* video_signal_type_present */
		u(b, 4);
		if (u(b, 1)) {
			u(b, 8); u(b, 8); u(b, 8);
		}
	}
	if (u(b, 1)) {			/* chroma_loc_info_present */
		ue(b); ue(b);
	}
	u(b, 1); u(b, 1); u(b, 1);	/* neutral_chroma, field_seq, frame_field_info */
	if (u(b, 1)) {			/* default_display_window */
		ue(b); ue(b); ue(b); ue(b);
	}
	if (u(b, 1)) {			/* vui_timing_info_present */
		u(b, 32); u(b, 32);
		if (u(b, 1))
			ue(b);
		if (u(b, 1))
			parse_hrd(b, true, max_sub);
	}
	if (u(b, 1)) {			/* bitstream_restriction */
		u(b, 1); u(b, 1); u(b, 1);
		ue(b); ue(b); ue(b); ue(b); ue(b);
	}
}

static int parse_sps(struct nal *n, struct sps *s)
{
	struct br b = { n->rbsp + 2, n->rbsp_len - 2, 0 };
	struct v4l2_ctrl_hevc_sps *v = &s->v;
	int i, max_sub, ordering, sub_w, sub_h;

	memset(s, 0, sizeof(*s));
	v->video_parameter_set_id = u(&b, 4);
	max_sub = u(&b, 3);
	v->sps_max_sub_layers_minus1 = max_sub;
	u(&b, 1);
	parse_ptl(&b, max_sub);
	v->seq_parameter_set_id = ue(&b);
	if (v->seq_parameter_set_id > 15)
		die(2, "bad SPS id");
	s->chroma_format_idc = v->chroma_format_idc = ue(&b);
	if (v->chroma_format_idc == 3) {
		s->sep_colour = u(&b, 1);
		if (s->sep_colour)
			v->flags |= V4L2_HEVC_SPS_FLAG_SEPARATE_COLOUR_PLANE;
	}
	v->pic_width_in_luma_samples = ue(&b);
	v->pic_height_in_luma_samples = ue(&b);
	sub_w = (s->chroma_format_idc == 1 || s->chroma_format_idc == 2) ? 2 : 1;
	sub_h = s->chroma_format_idc == 1 ? 2 : 1;
	if (u(&b, 1)) {
		s->crop_l = ue(&b) * sub_w;
		s->crop_r = ue(&b) * sub_w;
		s->crop_t = ue(&b) * sub_h;
		s->crop_b = ue(&b) * sub_h;
	}
	v->bit_depth_luma_minus8 = ue(&b);
	v->bit_depth_chroma_minus8 = ue(&b);
	v->log2_max_pic_order_cnt_lsb_minus4 = ue(&b);
	s->log2_max_poc_lsb = v->log2_max_pic_order_cnt_lsb_minus4 + 4;
	ordering = u(&b, 1);
	for (i = ordering ? 0 : max_sub; i <= max_sub; i++) {
		v->sps_max_dec_pic_buffering_minus1 = ue(&b);
		v->sps_max_num_reorder_pics = ue(&b);
		v->sps_max_latency_increase_plus1 = ue(&b);
	}
	v->log2_min_luma_coding_block_size_minus3 = ue(&b);
	v->log2_diff_max_min_luma_coding_block_size = ue(&b);
	v->log2_min_luma_transform_block_size_minus2 = ue(&b);
	v->log2_diff_max_min_luma_transform_block_size = ue(&b);
	v->max_transform_hierarchy_depth_inter = ue(&b);
	v->max_transform_hierarchy_depth_intra = ue(&b);
	if (u(&b, 1)) {
		v->flags |= V4L2_HEVC_SPS_FLAG_SCALING_LIST_ENABLED;
		if (u(&b, 1))
			die(2, "SPS scaling list data not supported by this client");
	}
	if (u(&b, 1))
		v->flags |= V4L2_HEVC_SPS_FLAG_AMP_ENABLED;
	if ((s->sao = u(&b, 1)))
		v->flags |= V4L2_HEVC_SPS_FLAG_SAMPLE_ADAPTIVE_OFFSET;
	if (u(&b, 1)) {
		v->flags |= V4L2_HEVC_SPS_FLAG_PCM_ENABLED;
		v->pcm_sample_bit_depth_luma_minus1 = u(&b, 4);
		v->pcm_sample_bit_depth_chroma_minus1 = u(&b, 4);
		v->log2_min_pcm_luma_coding_block_size_minus3 = ue(&b);
		v->log2_diff_max_min_pcm_luma_coding_block_size = ue(&b);
		if (u(&b, 1))
			v->flags |= V4L2_HEVC_SPS_FLAG_PCM_LOOP_FILTER_DISABLED;
	}
	s->num_st_rps = v->num_short_term_ref_pic_sets = ue(&b);
	if (s->num_st_rps > 64)
		die(2, "too many RPS");
	for (i = 0; i < s->num_st_rps; i++)
		parse_st_rps(&b, s, i, &s->rps[i]);
	if ((s->lt_present = u(&b, 1))) {
		v->flags |= V4L2_HEVC_SPS_FLAG_LONG_TERM_REF_PICS_PRESENT;
		v->num_long_term_ref_pics_sps = ue(&b);
		if (v->num_long_term_ref_pics_sps)
			die(2, "SPS long-term refs not supported by this client");
	}
	if ((s->tmvp = u(&b, 1)))
		v->flags |= V4L2_HEVC_SPS_FLAG_SPS_TEMPORAL_MVP_ENABLED;
	if (u(&b, 1))
		v->flags |= V4L2_HEVC_SPS_FLAG_STRONG_INTRA_SMOOTHING_ENABLED;
	if (u(&b, 1))
		parse_vui(&b, max_sub);
	if (u(&b, 1)) {			/* sps_extension_present */
		bool range_ext = u(&b, 1);

		if (u(&b, 1) || u(&b, 1) || u(&b, 1))
			die(2, "multilayer/3D/SCC SPS extensions not supported");
		u(&b, 4);
		if (range_ext) {
			unsigned f = u(&b, 9);
			if (f)
				die(2, "SPS range extension tools in use (%#x): the V4L2 uAPI cannot convey them", f);
		}
	}
	s->ctb_log2 = v->log2_min_luma_coding_block_size_minus3 + 3 +
		      v->log2_diff_max_min_luma_coding_block_size;
	s->pic_w_ctb = (v->pic_width_in_luma_samples + (1 << s->ctb_log2) - 1) >> s->ctb_log2;
	s->pic_h_ctb = (v->pic_height_in_luma_samples + (1 << s->ctb_log2) - 1) >> s->ctb_log2;
	return v->seq_parameter_set_id;
}

static int parse_pps(struct nal *n, struct pps *p)
{
	struct br b = { n->rbsp + 2, n->rbsp_len - 2, 0 };
	struct v4l2_ctrl_hevc_pps *v = &p->v;
	int i;

	memset(p, 0, sizeof(*p));
	v->pic_parameter_set_id = ue(&b);
	if (v->pic_parameter_set_id > 63)
		die(2, "bad PPS id");
	p->sps_id = ue(&b);
	if ((p->dep_slices = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_DEPENDENT_SLICE_SEGMENT_ENABLED;
	if ((p->output_flag = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_OUTPUT_FLAG_PRESENT;
	p->extra_bits = v->num_extra_slice_header_bits = u(&b, 3);
	if (u(&b, 1))
		v->flags |= V4L2_HEVC_PPS_FLAG_SIGN_DATA_HIDING_ENABLED;
	if ((p->cabac_init_present = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_CABAC_INIT_PRESENT;
	v->num_ref_idx_l0_default_active_minus1 = ue(&b);
	v->num_ref_idx_l1_default_active_minus1 = ue(&b);
	v->init_qp_minus26 = se(&b);
	if (u(&b, 1))
		v->flags |= V4L2_HEVC_PPS_FLAG_CONSTRAINED_INTRA_PRED;
	if (u(&b, 1))
		v->flags |= V4L2_HEVC_PPS_FLAG_TRANSFORM_SKIP_ENABLED;
	if (u(&b, 1)) {
		v->flags |= V4L2_HEVC_PPS_FLAG_CU_QP_DELTA_ENABLED;
		v->diff_cu_qp_delta_depth = ue(&b);
	}
	v->pps_cb_qp_offset = se(&b);
	v->pps_cr_qp_offset = se(&b);
	if ((p->slice_chroma_qp = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_PPS_SLICE_CHROMA_QP_OFFSETS_PRESENT;
	if ((p->wp = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_WEIGHTED_PRED;
	if ((p->wbp = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_WEIGHTED_BIPRED;
	if (u(&b, 1))
		v->flags |= V4L2_HEVC_PPS_FLAG_TRANSQUANT_BYPASS_ENABLED;
	if ((p->tiles = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_TILES_ENABLED;
	if ((p->wpp = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_ENTROPY_CODING_SYNC_ENABLED;
	if (p->tiles) {
		v->num_tile_columns_minus1 = ue(&b);
		v->num_tile_rows_minus1 = ue(&b);
		if (v->num_tile_columns_minus1 >= 20 || v->num_tile_rows_minus1 >= 22)
			die(2, "too many tiles");
		if (u(&b, 1)) {
			v->flags |= V4L2_HEVC_PPS_FLAG_UNIFORM_SPACING;
		} else {
			for (i = 0; i < v->num_tile_columns_minus1; i++)
				v->column_width_minus1[i] = ue(&b);
			for (i = 0; i < v->num_tile_rows_minus1; i++)
				v->row_height_minus1[i] = ue(&b);
		}
		if (u(&b, 1))
			v->flags |= V4L2_HEVC_PPS_FLAG_LOOP_FILTER_ACROSS_TILES_ENABLED;
	}
	if ((p->lf_across_slices = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_PPS_LOOP_FILTER_ACROSS_SLICES_ENABLED;
	if (u(&b, 1)) {
		v->flags |= V4L2_HEVC_PPS_FLAG_DEBLOCKING_FILTER_CONTROL_PRESENT;
		if ((p->dbk_override = u(&b, 1)))
			v->flags |= V4L2_HEVC_PPS_FLAG_DEBLOCKING_FILTER_OVERRIDE_ENABLED;
		if ((p->dbk_disabled = u(&b, 1)))
			v->flags |= V4L2_HEVC_PPS_FLAG_PPS_DISABLE_DEBLOCKING_FILTER;
		if (!p->dbk_disabled) {
			p->beta = v->pps_beta_offset_div2 = se(&b);
			p->tc = v->pps_tc_offset_div2 = se(&b);
		}
	}
	if (u(&b, 1))
		die(2, "PPS scaling list data not supported by this client");
	if ((p->lists_mod = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_LISTS_MODIFICATION_PRESENT;
	v->log2_parallel_merge_level_minus2 = ue(&b);
	if ((p->slice_hdr_ext = u(&b, 1)))
		v->flags |= V4L2_HEVC_PPS_FLAG_SLICE_SEGMENT_HEADER_EXTENSION_PRESENT;
	if (u(&b, 1)) {			/* pps_extension_present */
		bool range = u(&b, 1);

		if (u(&b, 1) || u(&b, 1) || u(&b, 1))
			die(2, "multilayer/3D/SCC PPS extensions not supported");
		u(&b, 4);
		if (range) {
			if (v->flags & V4L2_HEVC_PPS_FLAG_TRANSFORM_SKIP_ENABLED)
				if (ue(&b))
					die(2, "log2_max_transform_skip_block_size_minus2 in use: not conveyable via V4L2");
			if (u(&b, 1))
				die(2, "cross_component_prediction in use: not conveyable via V4L2");
			if (u(&b, 1))
				die(2, "chroma_qp_offset_list in use: not conveyable via V4L2");
			if (ue(&b) || ue(&b))
				die(2, "log2_sao_offset_scale in use: not conveyable via V4L2");
		}
	}
	return v->pic_parameter_set_id;
}

/* ---------------------------------------------------------------- pictures */
struct pic {
	struct sps *sps;
	struct pps *pps;
	struct v4l2_ctrl_hevc_decode_params dp;
	struct v4l2_ctrl_hevc_slice_params *sl;
	int nsl;
	uint32_t *ep;
	int nep;
	uint8_t *data;		/* slice NALs back to back, no start codes */
	size_t len, cap;
	int poc, cvs, display, nal_type, slice_type;
	uint64_t ts;		/* ns; the OUTPUT timestamp, copied to CAPTURE */
	int last_use;		/* last picture index whose DPB holds this one */
	int buf;		/* CAPTURE buffer at decode time */
};

static struct pic *pics;
static int npics, apics;

struct dpb_ent {
	bool used;
	int poc, pic;
};

static void pic_append(struct pic *p, const uint8_t *d, size_t n)
{
	if (p->len + n > p->cap) {
		p->cap = (p->len + n) * 2;
		p->data = realloc(p->data, p->cap);
		if (!p->data)
			die(1, "out of memory");
	}
	memcpy(p->data + p->len, d, n);
	p->len += n;
}

static void parse_pwt(struct br *b, const struct sps *sps, bool bslice, int nl0, int nl1,
		      struct v4l2_hevc_pred_weight_table *w)
{
	bool chroma = sps->chroma_format_idc && !sps->sep_colour;
	bool lf[2][16] = { { 0 } }, cf[2][16] = { { 0 } };

	w->luma_log2_weight_denom = ue(b);
	if (chroma)
		w->delta_chroma_log2_weight_denom = se(b);
	for (int l = 0; l < (bslice ? 2 : 1); l++) {
		int n = l ? nl1 : nl0;

		/* No pictures are both in the list and the current picture
		 * here (no pps_curr_pic_ref), so every flag is coded. */
		for (int i = 0; i <= n; i++)
			lf[l][i] = u(b, 1);
		if (chroma)
			for (int i = 0; i <= n; i++)
				cf[l][i] = u(b, 1);
		for (int i = 0; i <= n; i++) {
			if (lf[l][i]) {
				(l ? w->delta_luma_weight_l1 : w->delta_luma_weight_l0)[i] = se(b);
				(l ? w->luma_offset_l1 : w->luma_offset_l0)[i] = se(b);
			}
			if (cf[l][i])
				for (int j = 0; j < 2; j++) {
					(l ? w->delta_chroma_weight_l1 : w->delta_chroma_weight_l0)[i][j] = se(b);
					(l ? w->chroma_offset_l1 : w->chroma_offset_l0)[i][j] = se(b);
				}
		}
	}
}

static void parse_stream(uint8_t *data, size_t size, int max_frames)
{
	static struct nal nal;
	struct sps *sps_tab[16] = { 0 };
	struct pps *pps_tab[64] = { 0 };
	struct dpb_ent dpb[16] = { { 0 } };
	struct pic *cur = NULL;
	int prev_tid0_poc = 0, cvs = -1;
	bool after_eos = true, done = false;
	struct v4l2_ctrl_hevc_slice_params prev_sl = { 0 };

	for (size_t i = 0; i + 3 <= size && !done;) {
		if (!(data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)) {
			i++;
			continue;
		}
		size_t s = i + 3, e = s;

		while (e + 3 <= size && !(data[e] == 0 && data[e + 1] == 0 &&
					  (data[e + 2] == 1 || (data[e + 2] == 0 && e + 3 < size && data[e + 3] == 1))))
			e++;
		if (e + 3 > size)
			e = size;
		i = e;
		struct nal *n = &nal;
		free(n->rbsp);
		free(n->raw_pos);
		n->raw = data + s;
		n->raw_len = e - s;
		while (n->raw_len > 2 && n->raw[n->raw_len - 1] == 0)
			n->raw_len--;	/* trailing_zero_8bits */
		n->rbsp = xcalloc(n->raw_len, 1);
		n->raw_pos = xcalloc(n->raw_len, sizeof(size_t));
		n->rbsp_len = 0;
		for (size_t k = 0, zeros = 0; k < n->raw_len; k++) {
			if (zeros >= 2 && n->raw[k] == 3) {
				zeros = 0;
				continue;
			}
			zeros = n->raw[k] == 0 ? zeros + 1 : 0;
			n->raw_pos[n->rbsp_len] = k;
			n->rbsp[n->rbsp_len++] = n->raw[k];
		}
		n->type = (n->raw[0] >> 1) & 0x3f;
		n->tid_plus1 = n->raw[1] & 7;

		if (n->type == 33) {
			struct sps *sp = xcalloc(1, sizeof(*sp));
			int id = parse_sps(n, sp);
			sps_tab[id] = sp;	/* old copies stay alive for earlier pictures */
			continue;
		}
		if (n->type == 34) {
			struct pps *pp = xcalloc(1, sizeof(*pp));
			int id = parse_pps(n, pp);
			pps_tab[id] = pp;
			continue;
		}
		if (n->type == 36) {	/* end of sequence */
			after_eos = true;
			continue;
		}
		if (n->type > 21 || (n->type > 9 && n->type < 16))
			continue;	/* VPS, AUD, SEI, EOB, FD, reserved */

		/* ---- slice segment header */
		struct br b = { n->rbsp + 2, n->rbsp_len - 2, 0 };
		struct v4l2_ctrl_hevc_slice_params sl = { 0 };
		bool irap = n->type >= 16 && n->type <= 23;
		bool idr = n->type == 19 || n->type == 20;
		bool first = u(&b, 1), dependent = false;
		struct pps *pps;
		struct sps *sps;

		if (irap)
			u(&b, 1);	/* no_output_of_prior_pics_flag */
		int pps_id = ue(&b);
		if (pps_id > 63 || !pps_tab[pps_id] || !sps_tab[pps_tab[pps_id]->sps_id])
			die(2, "slice refers to a missing PPS/SPS");
		pps = pps_tab[pps_id];
		sps = sps_tab[pps->sps_id];
		if (first) {
			if (npics >= max_frames) {
				done = true;
				break;
			}
			if (npics == apics) {
				apics = apics ? apics * 2 : 64;
				pics = realloc(pics, apics * sizeof(*pics));
				if (!pics)
					die(1, "out of memory");
			}
			cur = &pics[npics++];
			memset(cur, 0, sizeof(*cur));
			cur->sps = sps;
			cur->pps = pps;
			cur->sl = xcalloc(MAX_SLICES, sizeof(*cur->sl));
			cur->ep = xcalloc(MAX_EP, sizeof(*cur->ep));
			cur->nal_type = n->type;
			cur->ts = (uint64_t)npics * 1000;
		} else {
			if (!cur)
				die(2, "slice segment without a first slice");
			if (cur->sps != sps || cur->pps != pps)
				die(2, "parameter sets change inside a picture");
			if (pps->dep_slices)
				dependent = u(&b, 1);
			sl.slice_segment_addr = u(&b, ceil_log2(sps->pic_w_ctb * sps->pic_h_ctb));
		}
		if (cur->nsl >= MAX_SLICES)
			die(2, "too many slices in a picture");

		int poc = cur->poc;
		bool slice_tmvp = false;
		if (dependent) {
			/* Everything up to the entry points comes from the
			 * previous independent slice segment. */
			uint32_t addr = sl.slice_segment_addr;

			sl = prev_sl;
			sl.slice_segment_addr = addr;
			sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_DEPENDENT_SLICE_SEGMENT;
		} else {
			struct st_rps cur_rps = { 0 };
			int st_bits = 0, ref_ndp = 0;

			for (int k = 0; k < pps->extra_bits; k++)
				u(&b, 1);
			sl.slice_type = ue(&b);
			if (pps->output_flag)
				u(&b, 1);
			if (sps->sep_colour)
				sl.colour_plane_id = u(&b, 2);
			if (!idr) {
				int lsb = u(&b, sps->log2_max_poc_lsb), max_lsb = 1 << sps->log2_max_poc_lsb;
				int prev_lsb = prev_tid0_poc & (max_lsb - 1), prev_msb = prev_tid0_poc - prev_lsb, msb;

				if (u(&b, 1)) {	/* short_term_ref_pic_set_sps_flag */
					int idx = sps->num_st_rps > 1 ? u(&b, ceil_log2(sps->num_st_rps)) : 0;
					cur_rps = sps->rps[idx];
				} else {
					size_t p0 = b.pos;
					ref_ndp = parse_st_rps(&b, sps, sps->num_st_rps, &cur_rps);
					st_bits = b.pos - p0;
				}
				if (sps->lt_present && ue(&b))
					die(2, "long-term pictures not supported by this client");
				if (sps->tmvp)
					slice_tmvp = u(&b, 1);
				if (irap && (n->type <= 18 || after_eos || cvs < 0))
					msb = 0;	/* BLA, or CRA with NoRaslOutputFlag */
				else if (lsb < prev_lsb && prev_lsb - lsb >= max_lsb / 2)
					msb = prev_msb + max_lsb;
				else if (lsb > prev_lsb && lsb - prev_lsb > max_lsb / 2)
					msb = prev_msb - max_lsb;
				else
					msb = prev_msb;
				poc = msb + lsb;
			} else {
				poc = 0;
			}
			if (slice_tmvp)
				sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_TEMPORAL_MVP_ENABLED;
			bool sao_l = false, sao_c = false;
			if (sps->sao) {
				sao_l = u(&b, 1);
				if (sps->chroma_format_idc && !sps->sep_colour)
					sao_c = u(&b, 1);
			}
			if (sao_l)
				sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_SAO_LUMA;
			if (sao_c)
				sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_SAO_CHROMA;

			if (first) {
				/* ---- RPS, DPB (8.3.2) and V4L2 DPB array */
				int before[16], after[16], foll[32], nb = 0, na = 0, nf = 0;
				struct v4l2_ctrl_hevc_decode_params *dp = &cur->dp;

				/* IDR, BLA, or CRA with NoRaslOutputFlag: new CVS */
				if (irap && (idr || n->type <= 18 || after_eos || cvs < 0))
					cvs++;
				after_eos = false;
				cur->cvs = cvs;
				for (int k = 0; k < cur_rps.num_neg; k++) {
					if (cur_rps.u0[k]) before[nb++] = poc + cur_rps.s0[k];
					else foll[nf++] = poc + cur_rps.s0[k];
				}
				for (int k = 0; k < cur_rps.num_pos; k++) {
					if (cur_rps.u1[k]) after[na++] = poc + cur_rps.s1[k];
					else foll[nf++] = poc + cur_rps.s1[k];
				}
				for (int k = 0; k < 16; k++) {
					bool keep = false;

					if (!dpb[k].used)
						continue;
					for (int j = 0; j < nb; j++) keep |= dpb[k].poc == before[j];
					for (int j = 0; j < na; j++) keep |= dpb[k].poc == after[j];
					for (int j = 0; j < nf; j++) keep |= dpb[k].poc == foll[j];
					if (idr || (irap && cur->cvs != pics[dpb[k].pic].cvs) || !keep)
						dpb[k].used = false;
				}
				int vb[16], va[16];
				#define ADD_DPB(pocv, outidx, must) do { \
					int _f = -1; \
					for (int _i = 0; _i < 16; _i++) if (dpb[_i].used && dpb[_i].poc == (pocv)) _f = _i; \
					if (_f < 0 && (must)) die(2, "picture %d: reference POC %d missing from DPB", npics - 1, (pocv)); \
					if (_f >= 0) { \
						dp->dpb[dp->num_active_dpb_entries].timestamp = pics[dpb[_f].pic].ts; \
						dp->dpb[dp->num_active_dpb_entries].pic_order_cnt_val = dpb[_f].poc; \
						pics[dpb[_f].pic].last_use = npics - 1; \
						outidx = dp->num_active_dpb_entries++; \
					} \
				} while (0)
				for (int j = 0; j < nb; j++) ADD_DPB(before[j], vb[j], true);
				for (int j = 0; j < na; j++) ADD_DPB(after[j], va[j], true);
				for (int j = 0; j < nf; j++) {
					int dummy = 0;
					ADD_DPB(foll[j], dummy, false);
					(void)dummy;
				}
				dp->num_poc_st_curr_before = nb;
				dp->num_poc_st_curr_after = na;
				for (int j = 0; j < nb; j++) dp->poc_st_curr_before[j] = vb[j];
				for (int j = 0; j < na; j++) dp->poc_st_curr_after[j] = va[j];
				dp->pic_order_cnt_val = poc;
				dp->short_term_ref_pic_set_size = st_bits;
				dp->num_delta_pocs_of_ref_rps_idx = ref_ndp;
				if (irap)
					dp->flags |= V4L2_HEVC_DECODE_PARAM_FLAG_IRAP_PIC;
				if (idr)
					dp->flags |= V4L2_HEVC_DECODE_PARAM_FLAG_IDR_PIC;
				cur->poc = poc;
				cur->slice_type = sl.slice_type;
				cur->last_use = npics - 1;
			}
			const struct v4l2_ctrl_hevc_decode_params *dp = &cur->dp;
			int total_curr = dp->num_poc_st_curr_before + dp->num_poc_st_curr_after;

			int nl0 = pps->v.num_ref_idx_l0_default_active_minus1;
			int nl1 = pps->v.num_ref_idx_l1_default_active_minus1;
			bool col_l0 = true;
			int list_entry[2][16] = { { 0 } };
			bool mod[2] = { false, false };
			memset(sl.ref_idx_l0, 0xff, sizeof(sl.ref_idx_l0));
			memset(sl.ref_idx_l1, 0xff, sizeof(sl.ref_idx_l1));
			if (sl.slice_type != V4L2_HEVC_SLICE_TYPE_I) {
				bool bslice = sl.slice_type == V4L2_HEVC_SLICE_TYPE_B;

				if (u(&b, 1)) {
					nl0 = ue(&b);
					if (bslice)
						nl1 = ue(&b);
				}
				if (nl0 > 14 || nl1 > 14)
					die(2, "bad num_ref_idx");
				if (pps->lists_mod && total_curr > 1) {
					for (int l = 0; l < (bslice ? 2 : 1); l++)
						if ((mod[l] = u(&b, 1)))
							for (int k = 0; k <= (l ? nl1 : nl0); k++)
								list_entry[l][k] = u(&b, ceil_log2(total_curr));
				}
				if (bslice && u(&b, 1))
					sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_MVD_L1_ZERO;
				if (pps->cabac_init_present && u(&b, 1))
					sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_CABAC_INIT;
				if (slice_tmvp) {
					if (bslice)
						col_l0 = u(&b, 1);
					if ((col_l0 && nl0 > 0) || (!col_l0 && nl1 > 0))
						sl.collocated_ref_idx = ue(&b);
				}
				if ((pps->wp && !bslice) || (pps->wbp && bslice))
					parse_pwt(&b, sps, bslice, nl0, nl1, &sl.pred_weight_table);
				sl.five_minus_max_num_merge_cand = ue(&b);
				if (total_curr == 0)
					die(2, "P/B slice without references");
				/* 8.3.4 */
				int temp[2][32];
				for (int l = 0; l < (bslice ? 2 : 1); l++) {
					int nact = (l ? nl1 : nl0) + 1, ntemp = nact > total_curr ? nact : total_curr, r = 0;

					while (r < ntemp) {
						const uint8_t *fst = l ? dp->poc_st_curr_after : dp->poc_st_curr_before;
						const uint8_t *snd = l ? dp->poc_st_curr_before : dp->poc_st_curr_after;
						int nfst = l ? dp->num_poc_st_curr_after : dp->num_poc_st_curr_before;
						int nsnd = l ? dp->num_poc_st_curr_before : dp->num_poc_st_curr_after;

						for (int k = 0; k < nfst && r < ntemp; k++) temp[l][r++] = fst[k];
						for (int k = 0; k < nsnd && r < ntemp; k++) temp[l][r++] = snd[k];
					}
					for (int k = 0; k < nact; k++)
						(l ? sl.ref_idx_l1 : sl.ref_idx_l0)[k] =
							temp[l][mod[l] ? list_entry[l][k] : k];
				}
			}
			if (col_l0)
				sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_COLLOCATED_FROM_L0;
			sl.num_ref_idx_l0_active_minus1 = nl0;
			sl.num_ref_idx_l1_active_minus1 = nl1;
			sl.slice_qp_delta = se(&b);
			if (pps->slice_chroma_qp) {
				sl.slice_cb_qp_offset = se(&b);
				sl.slice_cr_qp_offset = se(&b);
			}
			bool dbk_dis = pps->dbk_disabled;
			sl.slice_beta_offset_div2 = pps->beta;
			sl.slice_tc_offset_div2 = pps->tc;
			if (pps->dbk_override && u(&b, 1)) {
				dbk_dis = u(&b, 1);
				if (!dbk_dis) {
					sl.slice_beta_offset_div2 = se(&b);
					sl.slice_tc_offset_div2 = se(&b);
				}
			}
			if (dbk_dis)
				sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_DEBLOCKING_FILTER_DISABLED;
			bool lf_across = pps->lf_across_slices;
			if (pps->lf_across_slices && (sao_l || sao_c || !dbk_dis))
				lf_across = u(&b, 1);
			if (lf_across)
				sl.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_LOOP_FILTER_ACROSS_SLICES_ENABLED;
			sl.short_term_ref_pic_set_size = st_bits;
			prev_sl = sl;
		}
		sl.num_entry_point_offsets = 0;
		if (pps->tiles || pps->wpp) {
			int nep = ue(&b);

			if (nep) {
				int len = ue(&b) + 1;

				if (len > 32 || cur->nep + nep > MAX_EP)
					die(2, "bad entry points");
				for (int k = 0; k < nep; k++)
					cur->ep[cur->nep++] = u(&b, len) + 1;
			}
			sl.num_entry_point_offsets = nep;
		}
		if (pps->slice_hdr_ext) {
			int len = ue(&b);
			while (len--)
				u(&b, 8);
		}
		if (!u(&b, 1))
			die(2, "byte_alignment: missing stop bit");
		while (b.pos & 7)
			if (u(&b, 1))
				die(2, "byte_alignment: nonzero bit");
		size_t rbsp_data = 2 + b.pos / 8;
		if (rbsp_data >= n->rbsp_len)
			die(2, "empty slice data");

		sl.bit_size = n->raw_len * 8;
		sl.data_byte_offset = n->raw_pos[rbsp_data];
		sl.nal_unit_type = n->type;
		sl.nuh_temporal_id_plus1 = n->tid_plus1;
		sl.slice_pic_order_cnt = cur->poc;
		cur->sl[cur->nsl++] = sl;
		pic_append(cur, n->raw, n->raw_len);

		if (first) {
			/* add the current picture to the DPB */
			int k;

			for (k = 0; k < 16 && dpb[k].used; k++)
				;
			if (k == 16)
				die(2, "DPB overflow");
			dpb[k] = (struct dpb_ent){ .used = true, .poc = cur->poc, .pic = npics - 1 };
			/* prevTid0Pic: TemporalId 0 and not RASL, RADL or a sub-layer non-reference picture */
			if (n->tid_plus1 == 1 && !(n->type >= 6 && n->type <= 9) &&
			    !(n->type <= 14 && !(n->type & 1)))
				prev_tid0_poc = cur->poc;
		}
	}
	/* display order: by CVS, then POC */
	int *order = xcalloc(npics, sizeof(int));
	for (int k = 0; k < npics; k++)
		order[k] = k;
	for (int a = 1; a < npics; a++)
		for (int c = a; c > 0; c--) {
			struct pic *x = &pics[order[c - 1]], *y = &pics[order[c]];
			if (x->cvs < y->cvs || (x->cvs == y->cvs && x->poc <= y->poc))
				break;
			int t = order[c]; order[c] = order[c - 1]; order[c - 1] = t;
		}
	for (int k = 0; k < npics; k++)
		pics[order[k]].display = k;
	free(order);
}

/* ---------------------------------------------------------------- V4L2 */
struct mbuf {
	void *p;
	size_t len;
	int held;	/* picture index using it, -1 if free */
};

struct dev {
	const char *vdev, *mdev;
	int vfd, mfd;
	struct mbuf obuf[NUM_OUT], cbuf[MAX_CAP];
	int ncap;
	struct v4l2_format cfmt;
	const struct sps *cfg;	/* SPS the queues are configured for */
	bool streaming;
};

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static void set_ctrls(int fd, int req_fd, struct v4l2_ext_control *c, int n)
{
	struct v4l2_ext_controls cs = {
		.which = req_fd >= 0 ? V4L2_CTRL_WHICH_REQUEST_VAL : V4L2_CTRL_WHICH_CUR_VAL,
		.count = n,
		.request_fd = req_fd,
		.controls = c,
	};

	if (xioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0)
		die(2, "VIDIOC_S_EXT_CTRLS (%s, error_idx %u): %s",
		    req_fd >= 0 ? "request" : "current", cs.error_idx, strerror(errno));
}

static const char *fcc(uint32_t f, char *b)
{
	snprintf(b, 5, "%c%c%c%c", f & 0xff, (f >> 8) & 0xff, (f >> 16) & 0xff, f >> 24);
	return b;
}

static double now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static bool same_geometry(const struct sps *a, const struct sps *b)
{
	return a && b && a->v.pic_width_in_luma_samples == b->v.pic_width_in_luma_samples &&
	       a->v.pic_height_in_luma_samples == b->v.pic_height_in_luma_samples &&
	       a->chroma_format_idc == b->chroma_format_idc &&
	       a->v.bit_depth_luma_minus8 == b->v.bit_depth_luma_minus8;
}

static void teardown(struct dev *d, bool close_fds)
{
	if (d->vfd < 0)
		return;
	if (d->streaming) {
		for (int q = 0; q < 2; q++) {
			int type = q ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
			xioctl(d->vfd, VIDIOC_STREAMOFF, &type);
		}
		d->streaming = false;
	}
	for (int i = 0; i < NUM_OUT; i++)
		if (d->obuf[i].p)
			munmap(d->obuf[i].p, d->obuf[i].len);
	for (int i = 0; i < d->ncap; i++)
		if (d->cbuf[i].p)
			munmap(d->cbuf[i].p, d->cbuf[i].len);
	memset(d->obuf, 0, sizeof(d->obuf));
	memset(d->cbuf, 0, sizeof(d->cbuf));
	for (int q = 0; q < 2; q++) {
		struct v4l2_requestbuffers rb = {
			.count = 0, .memory = V4L2_MEMORY_MMAP,
			.type = q ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
		};
		if (xioctl(d->vfd, VIDIOC_REQBUFS, &rb) < 0)
			die(2, "REQBUFS 0: %s", strerror(errno));
	}
	d->ncap = 0;
	if (close_fds) {
		close(d->vfd);
		close(d->mfd);
		d->vfd = d->mfd = -1;
	}
}

static void setup(struct dev *d, const struct sps *sps, int ncap, size_t max_au, FILE *meta)
{
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
	struct v4l2_ext_control c = {
		.id = V4L2_CID_STATELESS_HEVC_SPS, .size = sizeof(sps->v), .ptr = (void *)&sps->v,
	};
	uint32_t want = sps->chroma_format_idc == 3 ? V4L2_PIX_FMT_NV24 :
			sps->chroma_format_idc == 2 ? V4L2_PIX_FMT_NV16 : V4L2_PIX_FMT_NV12;
	char fb[8], fb2[8];

    if (sps->v.bit_depth_luma_minus8 == 2) {
        if (sps->chroma_format_idc == 2)
            want = V4L2_PIX_FMT_P210;
        else if (sps->chroma_format_idc == 1)
            want = V4L2_PIX_FMT_P010;
        else
            die(2, "Unsupported 10-bit chroma format");
    }

	if (d->vfd < 0) {
		d->vfd = open(d->vdev, O_RDWR);
		d->mfd = open(d->mdev, O_RDWR);
		if (d->vfd < 0 || d->mfd < 0)
			die(2, "open %s/%s: %s", d->vdev, d->mdev, strerror(errno));
	}
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_HEVC_SLICE;
	f.fmt.pix_mp.width = sps->v.pic_width_in_luma_samples;
	f.fmt.pix_mp.height = sps->v.pic_height_in_luma_samples;
	f.fmt.pix_mp.num_planes = 1;
	f.fmt.pix_mp.plane_fmt[0].sizeimage = max_au + 4096 > (1 << 20) ? max_au + 4096 : (1 << 20);
	if (xioctl(d->vfd, VIDIOC_S_FMT, &f) < 0)
		die(2, "S_FMT OUTPUT: %s", strerror(errno));
	/* SPS first: the driver picks the CAPTURE format from it */
	set_ctrls(d->vfd, -1, &c, 1);
	d->cfmt = (struct v4l2_format){ .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
	if (xioctl(d->vfd, VIDIOC_G_FMT, &d->cfmt) < 0)
		die(2, "G_FMT CAPTURE: %s", strerror(errno));
	if (d->cfmt.fmt.pix_mp.pixelformat != want) {
		d->cfmt.fmt.pix_mp.pixelformat = want;
		if (xioctl(d->vfd, VIDIOC_S_FMT, &d->cfmt) < 0 ||
		    d->cfmt.fmt.pix_mp.pixelformat != want)
			die(2, "driver offers %s, not %s, for chroma_format_idc %d",
			    fcc(d->cfmt.fmt.pix_mp.pixelformat, fb), fcc(want, fb2),
			    sps->chroma_format_idc);
	}
	printf("CAPTURE %s %ux%u bpl %u sizeimage %u (%d buffers)\n", fcc(d->cfmt.fmt.pix_mp.pixelformat, fb),
	       d->cfmt.fmt.pix_mp.width, d->cfmt.fmt.pix_mp.height,
	       d->cfmt.fmt.pix_mp.plane_fmt[0].bytesperline, d->cfmt.fmt.pix_mp.plane_fmt[0].sizeimage, ncap);
	fprintf(meta, "format %s %u %u %u %u %u %u\n", fcc(d->cfmt.fmt.pix_mp.pixelformat, fb),
		d->cfmt.fmt.pix_mp.width, d->cfmt.fmt.pix_mp.height,
		d->cfmt.fmt.pix_mp.plane_fmt[0].bytesperline,
		d->cfmt.fmt.pix_mp.plane_fmt[0].sizeimage,
		sps->v.pic_width_in_luma_samples, sps->v.pic_height_in_luma_samples);

	for (int q = 0; q < 2; q++) {
		uint32_t type = q ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
		struct mbuf *mb = q ? d->cbuf : d->obuf;
		int nb = q ? ncap : NUM_OUT;
		struct v4l2_requestbuffers rb = { .count = nb, .type = type, .memory = V4L2_MEMORY_MMAP };

		if (xioctl(d->vfd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < (unsigned)nb)
			die(2, "REQBUFS %d: %s (got %u)", q, strerror(errno), rb.count);
		for (int i = 0; i < nb; i++) {
			struct v4l2_plane pl[1] = { 0 };
			struct v4l2_buffer vb = { .index = i, .type = type, .memory = V4L2_MEMORY_MMAP,
						  .m.planes = pl, .length = 1 };

			if (xioctl(d->vfd, VIDIOC_QUERYBUF, &vb) < 0)
				die(2, "QUERYBUF: %s", strerror(errno));
			mb[i].len = pl[0].length;
			mb[i].held = -1;
			mb[i].p = mmap(NULL, pl[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, d->vfd,
				       pl[0].m.mem_offset);
			if (mb[i].p == MAP_FAILED)
				die(2, "mmap: %s", strerror(errno));
		}
	}
	d->ncap = ncap;
	fprintf(meta, "buflen %zu\n", d->cbuf[0].len);
	for (int q = 0; q < 2; q++) {
		int type = q ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
		if (xioctl(d->vfd, VIDIOC_STREAMON, &type) < 0)
			die(2, "STREAMON: %s", strerror(errno));
	}
	d->streaming = true;
	d->cfg = sps;
}

/* ---------------------------------------------------------------- reference */
struct refcrc {
	int w, h;
	uint32_t crc[3];
};

static struct refcrc *refs;
static int nrefs;

static void load_refcrc(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[256];
	int a = 0;

	if (!f)
		die(1, "open %s: %s", path, strerror(errno));
	while (fgets(line, sizeof(line), f)) {
		struct refcrc r;
		char fmt[32];

		if (line[0] == '#')
			continue;
		if (sscanf(line, "%*d %d %d %31s %x %x %x", &r.w, &r.h, fmt, &r.crc[0], &r.crc[1], &r.crc[2]) != 6)
			die(1, "%s: bad line: %s", path, line);
		if (nrefs == a) {
			a = a ? a * 2 : 256;
			refs = realloc(refs, a * sizeof(*refs));
		}
		refs[nrefs++] = r;
	}
	fclose(f);
}

/* CRC-32 of the visible (conformance-window) planes of an NV12/NV16/NV24 buffer. */
static void plane_crcs(const struct dev *d, const struct sps *s, const uint8_t *buf, uint32_t crc[3],
		       uint8_t *tmp)
{
	uint32_t bpl = d->cfmt.fmt.pix_mp.plane_fmt[0].bytesperline;
	uint32_t fh = d->cfmt.fmt.pix_mp.height;
	int cfi = s->chroma_format_idc;
	int sw = cfi == 3 ? 1 : 2, sh = cfi == 1 ? 2 : 1;
	int x0 = s->crop_l, y0 = s->crop_t;
	int w = s->v.pic_width_in_luma_samples - s->crop_l - s->crop_r;
	int h = s->v.pic_height_in_luma_samples - s->crop_t - s->crop_b;
	uint32_t cbpl = cfi == 3 ? 2 * bpl : bpl;	/* NV24: interleaved CbCr is 2W wide */
	const uint8_t *uv = buf + (size_t)bpl * fh;

	crc[0] = crc32(0, NULL, 0);
	for (int y = 0; y < h; y++)
		crc[0] = crc32(crc[0], buf + (size_t)(y0 + y) * bpl + x0, w);
	for (int c = 0; c < 2; c++) {
		crc[1 + c] = crc32(0, NULL, 0);
		for (int y = 0; y < h / sh; y++) {
			const uint8_t *row = uv + (size_t)(y0 / sh + y) * cbpl + 2 * (x0 / sw);
			for (int x = 0; x < w / sw; x++)
				tmp[x] = row[2 * x + c];
			crc[1 + c] = crc32(crc[1 + c], tmp, w / sw);
		}
	}
}

/* ---------------------------------------------------------------- main */
static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
	struct dev d = { .vdev = "/dev/video10", .mdev = "/dev/media0", .vfd = -1, .mfd = -1 };
	const char *prefix = "out", *crcpath = NULL;
	int max_frames = 1 << 30, timeout_ms = 5000, opt, keep = -1, extra = 1;
	bool reopen = false, parse_only = false;
	uint8_t *data;
	size_t size;
	struct stat st;
	int in;

	while ((opt = getopt(argc, argv, "d:m:o:n:t:c:k:Re:P")) != -1) {
		switch (opt) {
		case 'd': d.vdev = optarg; break;
		case 'm': d.mdev = optarg; break;
		case 'o': prefix = optarg; break;
		case 'n': max_frames = atoi(optarg); break;
		case 't': timeout_ms = atoi(optarg); break;
		case 'c': crcpath = optarg; break;
		case 'k': keep = atoi(optarg); break;
		case 'R': reopen = true; break;
		case 'e': extra = atoi(optarg); break;
		case 'P': parse_only = true; break;
		default:
			fprintf(stderr,
				"usage: %s [-d video] [-m media] [-o prefix] [-n frames] [-t timeout_ms]\n"
				"          [-c ref.crc] [-k dump_first_N] [-e extra_capture_buffers] [-R] [-P] in.hevc\n"
				"  -P  parse only: print the picture table, no device access\n"
				"  -R  reopen the device on a coded-size/format change instead of renegotiating in place\n",
				argv[0]);
			return 1;
		}
	}
	if (optind >= argc)
		die(1, "no input");
	if (max_frames < 1)
		die(1, "-n must be >= 1");
	if (keep < 0)
		keep = crcpath ? 2 : 16;
	in = open(argv[optind], O_RDONLY);
	if (in < 0 || fstat(in, &st) < 0)
		die(1, "open %s: %s", argv[optind], strerror(errno));
	size = st.st_size;
	data = malloc(size);
	if (!data || read(in, data, size) != (ssize_t)size)
		die(1, "read input");
	close(in);
	if (crcpath)
		load_refcrc(crcpath);

	parse_stream(data, size, max_frames);
	if (!npics)
		die(2, "no pictures");

	/* CAPTURE pool size per configuration run: most pictures alive at once + extra */
	size_t max_au = 0;
	int max_live = 1;
	for (int i = 0; i < npics; i++) {
		int live = 0;

		if (pics[i].len > max_au)
			max_au = pics[i].len;
		for (int j = 0; j <= i; j++)
			if (pics[j].last_use >= i && same_geometry(pics[j].sps, pics[i].sps))
				live++;
		if (live > max_live)
			max_live = live;
	}
	int ncap = max_live + extra;
	if (ncap > MAX_CAP)
		die(2, "needs %d CAPTURE buffers", ncap);
	if (parse_only) {
		for (int i = 0; i < npics; i++) {
			const struct pic *p = &pics[i];
			printf("pic %d poc %d cvs %d display %d type %d nal %d %ux%u cfi %d slices %d ep %d refs %d last_use %d bytes %zu\n",
			       i, p->poc, p->cvs, p->display, p->slice_type, p->nal_type,
			       p->sps->v.pic_width_in_luma_samples, p->sps->v.pic_height_in_luma_samples,
			       p->sps->chroma_format_idc, p->nsl, p->nep, p->dp.num_active_dpb_entries,
			       p->last_use, p->len);
		}
		printf("PARSED pictures %d cvs %d capture_buffers %d max_au %zu\n", npics,
		       pics[npics - 1].cvs + 1, ncap, max_au);
		return 0;
	}

	char path[512];
	snprintf(path, sizeof(path), "%s.meta", prefix);
	FILE *meta = fopen(path, "w");
	if (!meta)
		die(1, "open %s", path);
	fprintf(meta, "pictures %d cvs %d\n", npics, pics[npics - 1].cvs + 1);

	double *lat = xcalloc(npics, sizeof(double));
	uint8_t *tmp = NULL;
	int ret = 0, mismatches = 0, mismatch_dumps = 0, ndone = 0, reconfigs = 0;
	double t_start = now_ms();

	for (int i = 0; i < npics; i++) {
		struct pic *p = &pics[i];

		if (!same_geometry(d.cfg, p->sps)) {
			if (d.cfg) {
				printf("picture %d: coded size/format change %ux%u cfi %d -> %ux%u cfi %d (%s)\n", i,
				       d.cfg->v.pic_width_in_luma_samples, d.cfg->v.pic_height_in_luma_samples,
				       d.cfg->chroma_format_idc, p->sps->v.pic_width_in_luma_samples,
				       p->sps->v.pic_height_in_luma_samples, p->sps->chroma_format_idc,
				       reopen ? "reopen" : "renegotiate in place");
				fprintf(meta, "reconfigure at %d\n", i);
				for (int j = 0; j < i; j++)
					if (pics[j].last_use >= i)
						die(2, "picture %d still referenced across a format change", j);
				teardown(&d, reopen);
				reconfigs++;
			}
			setup(&d, p->sps, ncap, max_au, meta);
			free(tmp);
			tmp = xcalloc(2 * p->sps->v.pic_width_in_luma_samples + 64, 1);
		}

		/* a free CAPTURE buffer */
		int bi = -1;
		for (int k = 0; k < d.ncap; k++)
			if (d.cbuf[k].held < 0) {
				bi = k;
				break;
			}
		if (bi < 0)
			die(2, "no free CAPTURE buffer for picture %d", i);
		p->buf = bi;
		d.cbuf[bi].held = i;
		bool dump = i < keep;
		if (dump)
			for (size_t k = 0; k + 4 <= d.cbuf[bi].len; k += 4)
				*(uint32_t *)((uint8_t *)d.cbuf[bi].p + k) = SENTINEL;

		int oi = i % NUM_OUT, req;
		struct v4l2_ext_control ctrls[5] = {
			{ .id = V4L2_CID_STATELESS_HEVC_SPS, .size = sizeof(p->sps->v), .ptr = &p->sps->v },
			{ .id = V4L2_CID_STATELESS_HEVC_PPS, .size = sizeof(p->pps->v), .ptr = &p->pps->v },
			{ .id = V4L2_CID_STATELESS_HEVC_DECODE_PARAMS, .size = sizeof(p->dp), .ptr = &p->dp },
			{ .id = V4L2_CID_STATELESS_HEVC_SLICE_PARAMS, .size = p->nsl * sizeof(*p->sl), .ptr = p->sl },
			{ .id = V4L2_CID_STATELESS_HEVC_ENTRY_POINT_OFFSETS, .size = p->nep * sizeof(uint32_t), .ptr = p->ep },
		};
		if (p->len > d.obuf[oi].len)
			die(2, "picture %d: %zu bytes do not fit the OUTPUT buffer", i, p->len);
		memcpy(d.obuf[oi].p, p->data, p->len);
		if (xioctl(d.mfd, MEDIA_IOC_REQUEST_ALLOC, &req) < 0)
			die(2, "REQUEST_ALLOC: %s", strerror(errno));
		set_ctrls(d.vfd, req, ctrls, p->nep ? 5 : 4);
		{
			struct v4l2_plane pl = { .bytesused = p->len, .length = d.obuf[oi].len };
			struct v4l2_buffer vb = { .index = oi, .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
						  .memory = V4L2_MEMORY_MMAP, .m.planes = &pl, .length = 1,
						  .flags = V4L2_BUF_FLAG_REQUEST_FD, .request_fd = req };
			vb.timestamp.tv_sec = p->ts / 1000000000ull;
			vb.timestamp.tv_usec = (p->ts % 1000000000ull) / 1000;
			if (xioctl(d.vfd, VIDIOC_QBUF, &vb) < 0)
				die(2, "QBUF OUTPUT: %s", strerror(errno));
		}
		{
			struct v4l2_plane pl = { .length = d.cbuf[bi].len };
			struct v4l2_buffer vb = { .index = bi, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
						  .memory = V4L2_MEMORY_MMAP, .m.planes = &pl, .length = 1 };
			if (xioctl(d.vfd, VIDIOC_QBUF, &vb) < 0)
				die(2, "QBUF CAPTURE: %s", strerror(errno));
		}
		double t0 = now_ms();
		if (xioctl(req, MEDIA_REQUEST_IOC_QUEUE, NULL) < 0)
			die(2, "REQUEST_QUEUE: %s", strerror(errno));
		struct pollfd pfd = { .fd = req, .events = POLLPRI };
		int pr = poll(&pfd, 1, timeout_ms);
		double t1 = now_ms();
		if (pr == 0) {
			fprintf(meta, "frame %d poc %d TIMEOUT\n", i, p->poc);
			fprintf(stderr, "frame %d (POC %d): no completion within %d ms; stopping\n", i, p->poc, timeout_ms);
			ret = 4;
			break;
		}
		bool err = false;
		for (int q = 0; q < 2; q++) {
			struct v4l2_plane pl = { 0 };
			struct v4l2_buffer vb = { .type = q ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE :
							      V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
						  .memory = V4L2_MEMORY_MMAP, .m.planes = &pl, .length = 1 };
			if (xioctl(d.vfd, VIDIOC_DQBUF, &vb) < 0)
				die(3, "DQBUF: %s", strerror(errno));
			if (vb.flags & V4L2_BUF_FLAG_ERROR)
				err = true;
			if (q && vb.index != (unsigned)bi)
				die(3, "DQBUF CAPTURE returned buffer %u, expected %d", vb.index, bi);
		}
		close(req);
		lat[ndone++] = t1 - t0;

		const char *verdict = "";
		uint32_t crc[3] = { 0 };
		if (!err && crcpath) {
			plane_crcs(&d, p->sps, d.cbuf[bi].p, crc, tmp);
			if (p->display >= nrefs) {
				verdict = "NOREF";
			} else {
				const struct refcrc *r = &refs[p->display];
				bool ok = !memcmp(r->crc, crc, sizeof(crc));
				verdict = ok ? "match" : "MISMATCH";
				if (!ok) {
					mismatches++;
					fprintf(stderr, "picture %d (display %d, POC %d): planes Y %s Cb %s Cr %s\n", i,
						p->display, p->poc, r->crc[0] == crc[0] ? "ok" : "DIFFER",
						r->crc[1] == crc[1] ? "ok" : "DIFFER", r->crc[2] == crc[2] ? "ok" : "DIFFER");
					if (mismatch_dumps < MAX_MISMATCH_DUMPS) {
						dump = true;
						mismatch_dumps++;
					}
				}
			}
		}
		if (i < 32 || err || (verdict[0] == 'M') || i == npics - 1)
			printf("frame %d: POC %d cvs %d display %d type %d nal %d slices %d ep %d refs %d buf %d %s %s(%.2f ms)\n",
			       i, p->poc, p->cvs, p->display, p->slice_type, p->nal_type, p->nsl, p->nep,
			       p->dp.num_active_dpb_entries, bi, err ? "ERROR" : "ok", verdict, t1 - t0);
		fprintf(meta, "frame %d poc %d slice_type %d %s display %d cvs %d crc %08x %08x %08x %s %.3f ms\n",
			i, p->poc, p->slice_type, err ? "ERROR" : "ok", p->display, p->cvs, crc[0], crc[1], crc[2],
			verdict[0] ? verdict : "-", t1 - t0);
		if (dump || err) {
			snprintf(path, sizeof(path), "%s.%02d.bin", prefix, i);
			FILE *o = fopen(path, "w");
			if (!o || fwrite(d.cbuf[bi].p, 1, d.cbuf[bi].len, o) != d.cbuf[bi].len)
				die(1, "write %s", path);
			fclose(o);
		}
		if (err) {
			ret = 3;
			break;
		}
		/* release buffers no later picture needs */
		for (int k = 0; k < d.ncap; k++)
			if (d.cbuf[k].held >= 0 && pics[d.cbuf[k].held].last_use <= i)
				d.cbuf[k].held = -1;
	}
	double t_total = now_ms() - t_start;
	teardown(&d, true);
	if (!ret && mismatches)
		ret = 5;
	if (!ret && crcpath && npics > nrefs)
		ret = 5;

	qsort(lat, ndone, sizeof(double), cmp_double);
	double sum = 0;
	for (int k = 0; k < ndone; k++)
		sum += lat[k];
	if (ndone)
		printf("SUMMARY pictures %d decoded %d reconfigs %d mismatches %d%s latency_ms mean %.3f p50 %.3f p95 %.3f max %.3f wall_s %.3f fps_sequential %.1f\n",
		       npics, ndone, reconfigs, mismatches, crcpath ? "" : " (no reference)", sum / ndone,
		       lat[ndone / 2], lat[(ndone * 95) / 100 < ndone ? (ndone * 95) / 100 : ndone - 1],
		       lat[ndone - 1], t_total / 1000, ndone / (t_total / 1000));
	fprintf(meta, "done %d frames rc %d mismatches %d\n", ndone, ret, mismatches);
	fclose(meta);
	printf("decoded %d frame(s), rc %d\n", ndone, ret);
	return ret;
}
