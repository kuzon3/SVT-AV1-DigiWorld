/*
* Copyright(c) 2019 Intel Corporation
* Copyright (c) 2016, Alliance for Open Media. All rights reserved
*
* This source code is subject to the terms of the BSD 3-Clause Clear License and
* the Alliance for Open Media Patent License 1.0. If the BSD 3-Clause Clear License
* was not distributed with this source code in the LICENSE file, you can
* obtain it at https://www.aomedia.org/license. If the Alliance for Open
* Media Patent License 1.0 was not distributed with this source code in the
* PATENTS file, you can obtain it at https://www.aomedia.org/license/patent-license.
*/

#include <stdlib.h>
#include "definitions.h"
#include "full_loop.h"
#include "transforms.h"
#include "pcs.h"
#include "rd_cost.h"
#include "aom_dsp_rtcd.h"
#include "sequence_control_set.h"
#include "utility.h"
#include "ac_bias.h"

const int av1_get_tx_scale_tab[TX_SIZES_ALL] = {0, 0, 0, 1, 2, 0, 0, 0, 0, 1, 1, 2, 2, 0, 0, 0, 0, 1, 1};

void svt_aom_residual_kernel(uint8_t* input, uint32_t input_offset, uint32_t input_stride, uint8_t* pred,
                             uint32_t pred_offset, uint32_t pred_stride, int16_t* residual, uint32_t residual_offset,
                             uint32_t residual_stride, bool hbd, uint32_t area_width, uint32_t area_height);
uint64_t svt_spatial_full_distortion_ssim_kernel(uint8_t* input, uint32_t input_offset, uint32_t input_stride,
                                                 uint8_t* recon, int32_t recon_offset, uint32_t recon_stride,
                                                 uint32_t area_width, uint32_t area_height, bool hbd, double ac_bias);

void svt_aom_quantize_b_c(const TranLow* coeff_ptr, intptr_t n_coeffs, const int16_t* zbin_ptr,
                          const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                          TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr, uint16_t* eob_ptr,
                          const int16_t* scan, const int16_t* iscan, const QmVal* qm_ptr, const QmVal* iqm_ptr,
                          const int32_t log_scale) {
    const int32_t zbins[2]  = {ROUND_POWER_OF_TWO(zbin_ptr[0], log_scale), ROUND_POWER_OF_TWO(zbin_ptr[1], log_scale)};
    const int32_t nzbins[2] = {zbins[0] * -1, zbins[1] * -1};
    intptr_t      non_zero_count = n_coeffs, eob = -1;
    (void)iscan;

    memset(qcoeff_ptr, 0, n_coeffs * sizeof(*qcoeff_ptr));
    memset(dqcoeff_ptr, 0, n_coeffs * sizeof(*dqcoeff_ptr));

    // Pre-scan pass
    for (intptr_t i = n_coeffs - 1; i >= 0; i--) {
        const int32_t rc    = scan[i];
        const QmVal   wt    = qm_ptr != NULL ? qm_ptr[rc] : (1 << AOM_QM_BITS);
        const int32_t coeff = coeff_ptr[rc] * wt;

        if (coeff < (zbins[rc != 0] * (1 << AOM_QM_BITS)) && coeff > (nzbins[rc != 0] * (1 << AOM_QM_BITS))) {
            non_zero_count--;
        } else {
            break;
        }
    }

    // Quantization pass: All coefficients with index >= zero_flag are
    // skippable. Note: zero_flag can be zero.
    for (intptr_t i = 0; i < non_zero_count; i++) {
        const int32_t rc         = scan[i];
        const int32_t coeff      = coeff_ptr[rc];
        const int     coeff_sign = coeff < 0 ? -1 : 0;
        const int32_t abs_coeff  = (coeff ^ coeff_sign) - coeff_sign;

        const QmVal wt = qm_ptr != NULL ? qm_ptr[rc] : (1 << AOM_QM_BITS);
        if (abs_coeff * wt >= (zbins[rc != 0] << AOM_QM_BITS)) {
            int64_t tmp = clamp(abs_coeff + ROUND_POWER_OF_TWO(round_ptr[rc != 0], log_scale), INT16_MIN, INT16_MAX);
            tmp *= wt;
            int32_t tmp32         = (int32_t)(((((tmp * quant_ptr[rc != 0]) >> 16) + tmp) * quant_shift_ptr[rc != 0]) >>
                                              (16 - log_scale + AOM_QM_BITS)); // quantization
            qcoeff_ptr[rc]        = (tmp32 ^ coeff_sign) - coeff_sign;
            const int32_t iwt     = iqm_ptr != NULL ? iqm_ptr[rc] : (1 << AOM_QM_BITS);
            const int32_t dequant = (dequant_ptr[rc != 0] * iwt + (1 << (AOM_QM_BITS - 1))) >> AOM_QM_BITS;
            const TranLow abs_dqcoeff = (tmp32 * dequant) >> log_scale;
            dqcoeff_ptr[rc]           = (TranLow)((abs_dqcoeff ^ coeff_sign) - coeff_sign);

            if (tmp32) {
                eob = i;
            }
        }
    }
    *eob_ptr = (uint16_t)(eob + 1);
}

void svt_aom_highbd_quantize_b_c(const TranLow* coeff_ptr, intptr_t n_coeffs, const int16_t* zbin_ptr,
                                 const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                                 TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr,
                                 uint16_t* eob_ptr, const int16_t* scan, const int16_t* iscan, const QmVal* qm_ptr,
                                 const QmVal* iqm_ptr, const int32_t log_scale) {
    intptr_t eob = -1;
    (void)iscan;

    memset(qcoeff_ptr, 0, n_coeffs * sizeof(*qcoeff_ptr));
    memset(dqcoeff_ptr, 0, n_coeffs * sizeof(*dqcoeff_ptr));

    const int32_t zbins[2]  = {ROUND_POWER_OF_TWO(zbin_ptr[0], log_scale), ROUND_POWER_OF_TWO(zbin_ptr[1], log_scale)};
    const int32_t nzbins[2] = {zbins[0] * -1, zbins[1] * -1};
    intptr_t      idx_arr[4096];
    int           idx = 0;
    // Pre-scan pass
    for (intptr_t i = 0; i < n_coeffs; i++) {
        const int32_t rc    = scan[i];
        const QmVal   wt    = qm_ptr != NULL ? qm_ptr[rc] : (1 << AOM_QM_BITS);
        const int32_t coeff = coeff_ptr[rc] * wt;

        // If the coefficient is out of the base ZBIN range, keep it for
        // quantization.
        if (coeff >= (zbins[rc != 0] * (1 << AOM_QM_BITS)) || coeff <= (nzbins[rc != 0] * (1 << AOM_QM_BITS))) {
            idx_arr[idx++] = i;
        }
    }

    // Quantization pass: only process the coefficients selected in
    // pre-scan pass. Note: idx can be zero.
    for (int i = 0; i < idx; i++) {
        const int32_t rc          = scan[idx_arr[i]];
        const int32_t coeff       = coeff_ptr[rc];
        const int     coeff_sign  = coeff < 0 ? -1 : 0;
        const QmVal   wt          = qm_ptr != NULL ? qm_ptr[rc] : (1 << AOM_QM_BITS);
        const QmVal   iwt         = iqm_ptr != NULL ? iqm_ptr[rc] : (1 << AOM_QM_BITS);
        const int32_t abs_coeff   = (coeff ^ coeff_sign) - coeff_sign;
        const int64_t tmp1        = abs_coeff + ROUND_POWER_OF_TWO(round_ptr[rc != 0], log_scale);
        const int64_t tmpw        = tmp1 * wt;
        const int64_t tmp2        = ((tmpw * quant_ptr[rc != 0]) >> 16) + tmpw;
        const int32_t abs_qcoeff  = (int32_t)((tmp2 * quant_shift_ptr[rc != 0]) >> (16 - log_scale + AOM_QM_BITS));
        qcoeff_ptr[rc]            = (TranLow)((abs_qcoeff ^ coeff_sign) - coeff_sign);
        int32_t       dequant     = (dequant_ptr[rc != 0] * iwt + (1 << (AOM_QM_BITS - 1))) >> AOM_QM_BITS;
        const TranLow abs_dqcoeff = (abs_qcoeff * dequant) >> log_scale;
        dqcoeff_ptr[rc]           = (TranLow)((abs_dqcoeff ^ coeff_sign) - coeff_sign);
        if (abs_qcoeff) {
            eob = idx_arr[i];
        }
    }

    *eob_ptr = (uint16_t)(eob + 1);
}

#if CONFIG_ENABLE_HIGH_BIT_DEPTH
void svt_av1_highbd_quantize_b_facade(const TranLow* coeff_ptr, intptr_t n_coeffs, const MacroblockPlane* p,
                                      TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, uint16_t* eob_ptr, const ScanOrder* sc,
                                      const QuantParam* qparam) {
    const QmVal* qm_ptr  = qparam->qmatrix;
    const QmVal* iqm_ptr = qparam->iqmatrix;
    if (qm_ptr || iqm_ptr) {
        svt_av1_highbd_quantize_b_qm(coeff_ptr,
                                     n_coeffs,
                                     p->zbin_qtx,
                                     p->round_qtx,
                                     p->quant_qtx,
                                     p->quant_shift_qtx,
                                     qcoeff_ptr,
                                     dqcoeff_ptr,
                                     p->dequant_qtx,
                                     eob_ptr,
                                     sc->scan,
                                     sc->iscan,
                                     qm_ptr,
                                     iqm_ptr,
                                     qparam->log_scale);
    } else {
        svt_aom_highbd_quantize_b(coeff_ptr,
                                  n_coeffs,
                                  p->zbin_qtx,
                                  p->round_qtx,
                                  p->quant_qtx,
                                  p->quant_shift_qtx,
                                  qcoeff_ptr,
                                  dqcoeff_ptr,
                                  p->dequant_qtx,
                                  eob_ptr,
                                  sc->scan,
                                  sc->iscan,
                                  NULL,
                                  NULL,
                                  qparam->log_scale);
    }
    assert(qparam->log_scale <= 2);
}
#endif

static void av1_quantize_b_facade_ii(const TranLow* coeff_ptr, intptr_t n_coeffs, const MacroblockPlane* p,
                                     TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, uint16_t* eob_ptr, const ScanOrder* sc,
                                     const QuantParam* qparam) {
    const QmVal* qm_ptr  = qparam->qmatrix;
    const QmVal* iqm_ptr = qparam->iqmatrix;
    if (qm_ptr || iqm_ptr) {
        svt_av1_quantize_b_qm(coeff_ptr,
                              n_coeffs,
                              p->zbin_qtx,
                              p->round_qtx,
                              p->quant_qtx,
                              p->quant_shift_qtx,
                              qcoeff_ptr,
                              dqcoeff_ptr,
                              p->dequant_qtx,
                              eob_ptr,
                              sc->scan,
                              sc->iscan,
                              qm_ptr,
                              iqm_ptr,
                              qparam->log_scale);
    } else {
        svt_aom_quantize_b(coeff_ptr,
                           n_coeffs,
                           p->zbin_qtx,
                           p->round_qtx,
                           p->quant_qtx,
                           p->quant_shift_qtx,
                           qcoeff_ptr,
                           dqcoeff_ptr,
                           p->dequant_qtx,
                           eob_ptr,
                           sc->scan,
                           sc->iscan,
                           NULL,
                           NULL,
                           qparam->log_scale);
    }
    assert(qparam->log_scale <= 2);
}

static void quantize_fp_helper_c(const TranLow* coeff_ptr, intptr_t n_coeffs, const int16_t* zbin_ptr,
                                 const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                                 TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr,
                                 uint16_t* eob_ptr, const int16_t* scan, const int16_t* iscan, const QmVal* qm_ptr,
                                 const QmVal* iqm_ptr, int log_scale) {
    int       i, eob = -1;
    const int rounding[2] = {ROUND_POWER_OF_TWO(round_ptr[0], log_scale), ROUND_POWER_OF_TWO(round_ptr[1], log_scale)};
    (void)zbin_ptr;
    (void)quant_shift_ptr;
    (void)iscan;

    memset(qcoeff_ptr, 0, n_coeffs * sizeof(*qcoeff_ptr));
    memset(dqcoeff_ptr, 0, n_coeffs * sizeof(*dqcoeff_ptr));

    if (qm_ptr == NULL && iqm_ptr == NULL) {
        for (i = 0; i < n_coeffs; i++) {
            const int     rc         = scan[i];
            const int32_t thresh     = (int32_t)(dequant_ptr[rc != 0]);
            const int     coeff      = coeff_ptr[rc];
            const int     coeff_sign = coeff < 0 ? -1 : 0;
            int64_t       abs_coeff  = (coeff ^ coeff_sign) - coeff_sign;
            int           tmp32      = 0;
            if ((abs_coeff << (1 + log_scale)) >= thresh) {
                abs_coeff = clamp64(abs_coeff + rounding[rc != 0], INT16_MIN, INT16_MAX);
                tmp32     = (int)((abs_coeff * quant_ptr[rc != 0]) >> (16 - log_scale));
                if (tmp32) {
                    qcoeff_ptr[rc]            = (tmp32 ^ coeff_sign) - coeff_sign;
                    const TranLow abs_dqcoeff = (tmp32 * dequant_ptr[rc != 0]) >> log_scale;
                    dqcoeff_ptr[rc]           = (abs_dqcoeff ^ coeff_sign) - coeff_sign;
                }
            }
            if (tmp32) {
                eob = i;
            }
        }
    } else {
        // Quantization pass: All coefficients with index >= zero_flag are
        // skippable. Note: zero_flag can be zero.
        for (i = 0; i < n_coeffs; i++) {
            const int   rc         = scan[i];
            const int   coeff      = coeff_ptr[rc];
            const QmVal wt         = qm_ptr ? qm_ptr[rc] : (1 << AOM_QM_BITS);
            const QmVal iwt        = iqm_ptr ? iqm_ptr[rc] : (1 << AOM_QM_BITS);
            const int   dequant    = (dequant_ptr[rc != 0] * iwt + (1 << (AOM_QM_BITS - 1))) >> AOM_QM_BITS;
            const int   coeff_sign = coeff < 0 ? -1 : 0;
            int64_t     abs_coeff  = (coeff ^ coeff_sign) - coeff_sign;
            int         tmp32      = 0;
            if (abs_coeff * wt >= (dequant_ptr[rc != 0] << (AOM_QM_BITS - (1 + log_scale)))) {
                abs_coeff += rounding[rc != 0];
                abs_coeff      = clamp64(abs_coeff, INT16_MIN, INT16_MAX);
                tmp32          = (int)((abs_coeff * wt * quant_ptr[rc != 0]) >> (16 - log_scale + AOM_QM_BITS));
                qcoeff_ptr[rc] = (tmp32 ^ coeff_sign) - coeff_sign;
                const TranLow abs_dqcoeff = (tmp32 * dequant) >> log_scale;
                dqcoeff_ptr[rc]           = (abs_dqcoeff ^ coeff_sign) - coeff_sign;
            }

            if (tmp32) {
                eob = i;
            }
        }
    }
    *eob_ptr = eob + 1;
}

void svt_av1_quantize_fp_c(const TranLow* coeff_ptr, intptr_t n_coeffs, const int16_t* zbin_ptr,
                           const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                           TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr, uint16_t* eob_ptr,
                           const int16_t* scan, const int16_t* iscan) {
    quantize_fp_helper_c(coeff_ptr,
                         n_coeffs,
                         zbin_ptr,
                         round_ptr,
                         quant_ptr,
                         quant_shift_ptr,
                         qcoeff_ptr,
                         dqcoeff_ptr,
                         dequant_ptr,
                         eob_ptr,
                         scan,
                         iscan,
                         NULL,
                         NULL,
                         0);
}

void svt_av1_quantize_fp_qm_c(const TranLow* coeff_ptr, intptr_t n_coeffs, const int16_t* zbin_ptr,
                              const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                              TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr, uint16_t* eob_ptr,
                              const int16_t* scan, const int16_t* iscan, const QmVal* qm_ptr, const QmVal* iqm_ptr,
                              int16_t log_scale) {
    quantize_fp_helper_c(coeff_ptr,
                         n_coeffs,
                         zbin_ptr,
                         round_ptr,
                         quant_ptr,
                         quant_shift_ptr,
                         qcoeff_ptr,
                         dqcoeff_ptr,
                         dequant_ptr,
                         eob_ptr,
                         scan,
                         iscan,
                         qm_ptr,
                         iqm_ptr,
                         log_scale);
}

static void highbd_quantize_fp_helper_c(const TranLow* coeff_ptr, intptr_t count, const int16_t* zbin_ptr,
                                        const int16_t* round_ptr, const int16_t* quant_ptr,
                                        const int16_t* quant_shift_ptr, TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr,
                                        const int16_t* dequant_ptr, uint16_t* eob_ptr, const int16_t* scan,
                                        const int16_t* iscan, const QmVal* qm_ptr, const QmVal* iqm_ptr,
                                        int16_t log_scale) {
    int       i;
    int       eob   = -1;
    const int shift = 16 - log_scale;
    (void)zbin_ptr;
    (void)quant_shift_ptr;
    (void)iscan;

    if (qm_ptr || iqm_ptr) {
        // Quantization pass: All coefficients with index >= zero_flag are
        // skippable. Note: zero_flag can be zero.
        for (i = 0; i < count; i++) {
            const int     rc         = scan[i];
            const int     coeff      = coeff_ptr[rc];
            const QmVal   wt         = qm_ptr != NULL ? qm_ptr[rc] : (1 << AOM_QM_BITS);
            const QmVal   iwt        = iqm_ptr != NULL ? iqm_ptr[rc] : (1 << AOM_QM_BITS);
            const int     dequant    = (dequant_ptr[rc != 0] * iwt + (1 << (AOM_QM_BITS - 1))) >> AOM_QM_BITS;
            const int     coeff_sign = coeff < 0 ? -1 : 0;
            const int64_t abs_coeff  = (coeff ^ coeff_sign) - coeff_sign;
            if (abs_coeff * wt >= (dequant_ptr[rc != 0] << (AOM_QM_BITS - (1 + log_scale)))) {
                const int64_t tmp         = abs_coeff + ROUND_POWER_OF_TWO(round_ptr[rc != 0], log_scale);
                const int     abs_qcoeff  = (int)((tmp * quant_ptr[rc != 0] * wt) >> (shift + AOM_QM_BITS));
                qcoeff_ptr[rc]            = (TranLow)((abs_qcoeff ^ coeff_sign) - coeff_sign);
                const TranLow abs_dqcoeff = (abs_qcoeff * dequant) >> log_scale;
                dqcoeff_ptr[rc]           = (TranLow)((abs_dqcoeff ^ coeff_sign) - coeff_sign);
                if (abs_qcoeff) {
                    eob = i;
                }
            } else {
                qcoeff_ptr[rc]  = 0;
                dqcoeff_ptr[rc] = 0;
            }
        }
    } else {
        const int log_scaled_round_arr[2] = {
            ROUND_POWER_OF_TWO(round_ptr[0], log_scale),
            ROUND_POWER_OF_TWO(round_ptr[1], log_scale),
        };
        for (i = 0; i < count; i++) {
            const int rc               = scan[i];
            const int coeff            = coeff_ptr[rc];
            const int rc01             = (rc != 0);
            const int coeff_sign       = coeff < 0 ? -1 : 0;
            const int abs_coeff        = (coeff ^ coeff_sign) - coeff_sign;
            const int log_scaled_round = log_scaled_round_arr[rc01];
            if ((abs_coeff << (1 + log_scale)) >= dequant_ptr[rc01]) {
                const int     quant       = quant_ptr[rc01];
                const int     dequant     = dequant_ptr[rc01];
                const int64_t tmp         = (int64_t)abs_coeff + log_scaled_round;
                const int     abs_qcoeff  = (int)((tmp * quant) >> shift);
                qcoeff_ptr[rc]            = (TranLow)((abs_qcoeff ^ coeff_sign) - coeff_sign);
                const TranLow abs_dqcoeff = (abs_qcoeff * dequant) >> log_scale;
                if (abs_qcoeff) {
                    eob = i;
                }
                dqcoeff_ptr[rc] = (TranLow)((abs_dqcoeff ^ coeff_sign) - coeff_sign);
            } else {
                qcoeff_ptr[rc]  = 0;
                dqcoeff_ptr[rc] = 0;
            }
        }
    }
    *eob_ptr = eob + 1;
}

void svt_av1_highbd_quantize_fp_c(const TranLow* coeff_ptr, intptr_t count, const int16_t* zbin_ptr,
                                  const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                                  TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr,
                                  uint16_t* eob_ptr, const int16_t* scan, const int16_t* iscan, int16_t log_scale) {
    highbd_quantize_fp_helper_c(coeff_ptr,
                                count,
                                zbin_ptr,
                                round_ptr,
                                quant_ptr,
                                quant_shift_ptr,
                                qcoeff_ptr,
                                dqcoeff_ptr,
                                dequant_ptr,
                                eob_ptr,
                                scan,
                                iscan,
                                NULL,
                                NULL,
                                log_scale);
}

void svt_av1_quantize_fp_32x32_c(const TranLow* coeff_ptr, intptr_t n_coeffs, const int16_t* zbin_ptr,
                                 const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                                 TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr,
                                 uint16_t* eob_ptr, const int16_t* scan, const int16_t* iscan) {
    quantize_fp_helper_c(coeff_ptr,
                         n_coeffs,
                         zbin_ptr,
                         round_ptr,
                         quant_ptr,
                         quant_shift_ptr,
                         qcoeff_ptr,
                         dqcoeff_ptr,
                         dequant_ptr,
                         eob_ptr,
                         scan,
                         iscan,
                         NULL,
                         NULL,
                         1);
}

void svt_av1_quantize_fp_64x64_c(const TranLow* coeff_ptr, intptr_t n_coeffs, const int16_t* zbin_ptr,
                                 const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                                 TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr,
                                 uint16_t* eob_ptr, const int16_t* scan, const int16_t* iscan) {
    quantize_fp_helper_c(coeff_ptr,
                         n_coeffs,
                         zbin_ptr,
                         round_ptr,
                         quant_ptr,
                         quant_shift_ptr,
                         qcoeff_ptr,
                         dqcoeff_ptr,
                         dequant_ptr,
                         eob_ptr,
                         scan,
                         iscan,
                         NULL,
                         NULL,
                         2);
}

void svt_av1_quantize_fp_facade(const TranLow* coeff_ptr, intptr_t n_coeffs, const MacroblockPlane* p,
                                TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, uint16_t* eob_ptr, const ScanOrder* sc,
                                const QuantParam* qparam) {
    const QmVal* qm_ptr  = qparam->qmatrix;
    const QmVal* iqm_ptr = qparam->iqmatrix;

    if (qm_ptr || iqm_ptr) {
        svt_av1_quantize_fp_qm(coeff_ptr,
                               n_coeffs,
                               p->zbin_qtx,
                               p->round_fp_qtx,
                               p->quant_fp_qtx,
                               p->quant_shift_qtx,
                               qcoeff_ptr,
                               dqcoeff_ptr,
                               p->dequant_qtx,
                               eob_ptr,
                               sc->scan,
                               sc->iscan,
                               qm_ptr,
                               iqm_ptr,
                               qparam->log_scale);
    } else {
        switch (qparam->log_scale) {
        case 0:
            svt_av1_quantize_fp(coeff_ptr,
                                n_coeffs,
                                p->zbin_qtx,
                                p->round_fp_qtx,
                                p->quant_fp_qtx,
                                p->quant_shift_qtx,
                                qcoeff_ptr,
                                dqcoeff_ptr,
                                p->dequant_qtx,
                                eob_ptr,
                                sc->scan,
                                sc->iscan);
            break;
        case 1:
            svt_av1_quantize_fp_32x32(coeff_ptr,
                                      n_coeffs,
                                      p->zbin_qtx,
                                      p->round_fp_qtx,
                                      p->quant_fp_qtx,
                                      p->quant_shift_qtx,
                                      qcoeff_ptr,
                                      dqcoeff_ptr,
                                      p->dequant_qtx,
                                      eob_ptr,
                                      sc->scan,
                                      sc->iscan);
            break;
        case 2:
            svt_av1_quantize_fp_64x64(coeff_ptr,
                                      n_coeffs,
                                      p->zbin_qtx,
                                      p->round_fp_qtx,
                                      p->quant_fp_qtx,
                                      p->quant_shift_qtx,
                                      qcoeff_ptr,
                                      dqcoeff_ptr,
                                      p->dequant_qtx,
                                      eob_ptr,
                                      sc->scan,
                                      sc->iscan);
            break;
        default:
            assert(0);
        }
    }
}

#if CONFIG_ENABLE_HIGH_BIT_DEPTH
void svt_av1_highbd_quantize_fp_facade(const TranLow* coeff_ptr, intptr_t n_coeffs, const MacroblockPlane* p,
                                       TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, uint16_t* eob_ptr,
                                       const ScanOrder* sc, const QuantParam* qparam) {
    const QmVal* qm_ptr  = qparam->qmatrix;
    const QmVal* iqm_ptr = qparam->iqmatrix;
    if (qm_ptr != NULL && iqm_ptr != NULL) {
        svt_av1_highbd_quantize_fp_qm(coeff_ptr,
                                      n_coeffs,
                                      p->zbin_qtx,
                                      p->round_fp_qtx,
                                      p->quant_fp_qtx,
                                      p->quant_shift_qtx,
                                      qcoeff_ptr,
                                      dqcoeff_ptr,
                                      p->dequant_qtx,
                                      eob_ptr,
                                      sc->scan,
                                      sc->iscan,
                                      qm_ptr,
                                      iqm_ptr,
                                      qparam->log_scale);
    } else {
        svt_av1_highbd_quantize_fp(coeff_ptr,
                                   n_coeffs,
                                   p->zbin_qtx,
                                   p->round_fp_qtx,
                                   p->quant_fp_qtx,
                                   p->quant_shift_qtx,
                                   qcoeff_ptr,
                                   dqcoeff_ptr,
                                   p->dequant_qtx,
                                   eob_ptr,
                                   sc->scan,
                                   sc->iscan,
                                   qparam->log_scale);
    }
}
#endif

void svt_av1_highbd_quantize_fp_qm_c(const TranLow* coeff_ptr, intptr_t count, const int16_t* zbin_ptr,
                                     const int16_t* round_ptr, const int16_t* quant_ptr, const int16_t* quant_shift_ptr,
                                     TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, const int16_t* dequant_ptr,
                                     uint16_t* eob_ptr, const int16_t* scan, const int16_t* iscan, const QmVal* qm_ptr,
                                     const QmVal* iqm_ptr, int16_t log_scale) {
    highbd_quantize_fp_helper_c(coeff_ptr,
                                count,
                                zbin_ptr,
                                round_ptr,
                                quant_ptr,
                                quant_shift_ptr,
                                qcoeff_ptr,
                                dqcoeff_ptr,
                                dequant_ptr,
                                eob_ptr,
                                scan,
                                iscan,
                                qm_ptr,
                                iqm_ptr,
                                log_scale);
}

static INLINE int get_lower_levels_ctx_general(int is_last, int scan_idx, int bwl, int height, const uint8_t* levels,
                                               int coeff_idx, TxSize tx_size, TxClass tx_class) {
    if (is_last) {
        if (scan_idx == 0) {
            return 0;
        }
        if (scan_idx <= (height << bwl) >> 3) {
            return 1;
        }
        if (scan_idx <= (height << bwl) >> 2) {
            return 2;
        }
        return 3;
    }
    return get_lower_levels_ctx(levels, coeff_idx, bwl, tx_size, tx_class);
}

static INLINE int32_t get_golomb_cost(int32_t abs_qc) {
    if (abs_qc >= 1 + NUM_BASE_LEVELS + COEFF_BASE_RANGE) {
        const int32_t r      = abs_qc - COEFF_BASE_RANGE - NUM_BASE_LEVELS;
        const int32_t length = get_msb(r) + 1;
        return av1_cost_literal(2 * length - 1);
    }
    return 0;
}

static INLINE int get_br_cost(TranLow level, const int* coeff_lps) {
    const int base_range = AOMMIN(level - 1 - NUM_BASE_LEVELS, COEFF_BASE_RANGE);
    return coeff_lps[base_range] + get_golomb_cost(level);
}

static INLINE int get_coeff_cost_general(int is_last, int ci, TranLow abs_qc, int sign, int coeff_ctx, int dc_sign_ctx,
                                         const LvMapCoeffCost* txb_costs, int bwl, TxClass tx_class,
                                         const uint8_t* levels) {
    int cost = 0;
    if (is_last) {
        cost += txb_costs->base_eob_cost[coeff_ctx][AOMMIN(abs_qc, 3) - 1];
    } else {
        cost += txb_costs->base_cost[coeff_ctx][AOMMIN(abs_qc, 3)];
    }
    // All callers invoke this only on the non-zero coeff path, so abs_qc != 0 always.
    if (ci == 0) {
        cost += txb_costs->dc_sign_cost[dc_sign_ctx][sign];
    } else {
        cost += av1_cost_literal(1);
    }
    if (abs_qc > NUM_BASE_LEVELS) {
        int br_ctx;
        if (is_last) {
            br_ctx = get_br_ctx_eob(ci, bwl, tx_class);
        } else {
            br_ctx = get_br_ctx(levels, ci, bwl, tx_class);
        }
        cost += get_br_cost(abs_qc, txb_costs->lps_cost[br_ctx]);
    }
    return cost;
}

void svt_aom_get_block_txb_ctx(PictureControlSet* pcs, ModeDecisionContext* ctx, int32_t plane, NeighborArrayUnit* na,
                               uint32_t x, uint32_t y, BlockSize plane_bsize, TxSize tx_size, int16_t* txb_skip_ctx,
                               int16_t* dc_sign_ctx) {
    TxbCtxCache* c = &ctx->txb_ctx_cache[plane];
    if (c->gen != ctx->txb_ctx_gen || c->na != na || c->x != x || c->y != y || c->tx_size != tx_size ||
        c->bsize != plane_bsize) {
        svt_aom_get_txb_ctx(pcs,
                            plane ? COMPONENT_CHROMA : COMPONENT_LUMA,
                            na,
                            x,
                            y,
                            plane_bsize,
                            tx_size,
                            &c->skip_ctx,
                            &c->dc_sign_ctx);
        c->gen     = ctx->txb_ctx_gen;
        c->na      = na;
        c->x       = x;
        c->y       = y;
        c->tx_size = tx_size;
        c->bsize   = plane_bsize;
    }
#ifndef NDEBUG
    int16_t skip_ctx, dc_ctx;
    svt_aom_get_txb_ctx(
        pcs, plane ? COMPONENT_CHROMA : COMPONENT_LUMA, na, x, y, plane_bsize, tx_size, &skip_ctx, &dc_ctx);
    assert(skip_ctx == c->skip_ctx && dc_ctx == c->dc_sign_ctx);
#endif
    *txb_skip_ctx = c->skip_ctx;
    *dc_sign_ctx  = c->dc_sign_ctx;
}

static INLINE int64_t get_coeff_dist(TranLow tcoeff, TranLow dqcoeff, int shift) {
    return SQR(((int64_t)tcoeff - dqcoeff) * (int64_t)(1lu << shift));
}

// get_coeff_dist(t, d) - get_coeff_dist(t, 0) = d * (d - 2t) << (2 * shift).
// RDCOST() is affine in distortion, so an RD comparison shifted by -dist0 is
// unchanged; this drops dist0 instead of computing and subtracting it back.
static INLINE int64_t get_coeff_dist_diff0(TranLow tcoeff, TranLow dqcoeff, int shift) {
    const int64_t d = (int64_t)dqcoeff;
    return d * (d - 2 * (int64_t)tcoeff) * ((int64_t)1 << (2 * shift));
}

static INLINE void get_qc_dqc_low(TranLow abs_qc, int sign, int dqv, int shift, TranLow* qc_low, TranLow* dqc_low) {
    TranLow abs_qc_low = abs_qc - 1;
    *qc_low            = (-sign ^ abs_qc_low) + sign;
    assert((sign ? -abs_qc_low : abs_qc_low) == *qc_low);
    TranLow abs_dqc_low = (abs_qc_low * dqv) >> shift;
    *dqc_low            = (-sign ^ abs_dqc_low) + sign;
    assert((sign ? -abs_dqc_low : abs_dqc_low) == *dqc_low);
}

static const int golomb_bits_cost[32] = {0,       512,     512 * 3, 512 * 3, 512 * 5, 512 * 5, 512 * 5, 512 * 5,
                                         512 * 7, 512 * 7, 512 * 7, 512 * 7, 512 * 7, 512 * 7, 512 * 7, 512 * 7,
                                         512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9,
                                         512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9, 512 * 9};
static const int golomb_cost_diff[32] = {0,       512, 512 * 2, 0, 512 * 2, 0, 0, 0, 512 * 2, 0, 0, 0, 0, 0, 0, 0,
                                         512 * 2, 0,   0,       0, 0,       0, 0, 0, 0,       0, 0, 0, 0, 0, 0, 0};

static INLINE int get_br_cost_with_diff(TranLow level, const int* coeff_lps, int* diff) {
    const int base_range  = AOMMIN(level - 1 - NUM_BASE_LEVELS, COEFF_BASE_RANGE);
    int       golomb_bits = 0;
    if (level <= COEFF_BASE_RANGE + 1 + NUM_BASE_LEVELS) {
        *diff += coeff_lps[base_range + COEFF_BASE_RANGE + 1];
    }

    if (level >= COEFF_BASE_RANGE + 1 + NUM_BASE_LEVELS) {
        int r = level - COEFF_BASE_RANGE - NUM_BASE_LEVELS;
        if (r < 32) {
            golomb_bits = golomb_bits_cost[r];
            *diff += golomb_cost_diff[r];
        } else {
            golomb_bits = get_golomb_cost(level);
            *diff += (r & (r - 1)) == 0 ? 1024 : 0;
        }
    }

    return coeff_lps[base_range] + golomb_bits;
}

static AOM_FORCE_INLINE int get_two_coeff_cost_simple(int ci, TranLow abs_qc, int coeff_ctx,
                                                      const LvMapCoeffCost* txb_costs, int bwl, TxClass tx_class,
                                                      const uint8_t* levels, int* cost_low) {
    // this simple version assumes the coeff's scan_idx is not DC (scan_idx != 0)
    // and not the last (scan_idx != eob - 1)
    assert(ci > 0);
    //assert(abs_qc + 4 < 4);
    int cost = txb_costs->base_cost[coeff_ctx][AOMMIN(abs_qc, 3)];
    int diff = 0;
    if (abs_qc <= 3) {
        diff = txb_costs->base_cost[coeff_ctx][abs_qc + 4];
    }
    // Caller (update_coeff_simple) only invokes this with abs_qc != 0.
    cost += av1_cost_literal(1);
    if (abs_qc > NUM_BASE_LEVELS) {
        const int br_ctx      = get_br_ctx(levels, ci, bwl, tx_class);
        int       brcost_diff = 0;
        cost += get_br_cost_with_diff(abs_qc, txb_costs->lps_cost[br_ctx], &brcost_diff);
        diff += brcost_diff;
    }
    *cost_low = cost - diff;

    return cost;
}

static INLINE int get_coeff_cost_eob(int ci, TranLow abs_qc, int sign, int coeff_ctx, int dc_sign_ctx,
                                     const LvMapCoeffCost* txb_costs, int bwl, TxClass tx_class) {
    int cost = 0;
    cost += txb_costs->base_eob_cost[coeff_ctx][AOMMIN(abs_qc, 3) - 1];
    // Callers only invoke this on the non-zero coeff path, so abs_qc != 0 always.
    if (ci == 0) {
        cost += txb_costs->dc_sign_cost[dc_sign_ctx][sign];
    } else {
        cost += av1_cost_literal(1);
    }
    if (abs_qc > NUM_BASE_LEVELS) {
        const int br_ctx = get_br_ctx_eob(ci, bwl, tx_class);
        cost += get_br_cost(abs_qc, txb_costs->lps_cost[br_ctx]);
    }
    return cost;
}

static INLINE int get_dqv(const int16_t* dequant, int coeff_idx, const QmVal* iqm_ptr) {
    int dqv = dequant[!!coeff_idx];
    if (iqm_ptr != NULL) {
        dqv = ((iqm_ptr[coeff_idx] * dqv) + (1 << (AOM_QM_BITS - 1))) >> AOM_QM_BITS;
    }
    return dqv;
}

// nz_ctx holds the TX_CLASS_2D contexts of the positions still to be visited; after levels[ci] is set to level, refresh
// the positions whose context reads it. level is passed in rather than reloaded: a wider load spanning the byte just
// stored stalls on store forwarding.
static AOM_FORCE_INLINE void refresh_nz_ctx_2d(int8_t* nz_ctx, const uint8_t* levels, int ci, int level, int bwl,
                                               TxSize tx_size) {
    const int            w   = 1 << bwl;
    const int            s   = w + TX_PAD_HOR;
    const int            col = ci & (w - 1);
    const uint8_t* const c   = levels + get_padded_idx(ci, bwl);
    const int            m0  = AOMMIN(level, 3);
#define L3(o) AOMMIN((int)c[o], 3)
    if (col >= 1) {
        const int mag  = m0 + L3(s - 1) + L3(s) + L3(1) + L3(2 * s - 1);
        nz_ctx[ci - 1] = get_nz_map_ctx_from_stats(mag, ci - 1, bwl, tx_size, TX_CLASS_2D);
        if (col >= 2) {
            const int mag2 = L3(-1) + L3(s - 2) + L3(s - 1) + m0 + L3(2 * s - 2);
            nz_ctx[ci - 2] = get_nz_map_ctx_from_stats(mag2, ci - 2, bwl, tx_size, TX_CLASS_2D);
        }
        if (ci >= w) {
            const int mag3     = L3(-s) + L3(-1) + m0 + L3(1 - s) + L3(s - 1);
            nz_ctx[ci - w - 1] = get_nz_map_ctx_from_stats(mag3, ci - w - 1, bwl, tx_size, TX_CLASS_2D);
        }
    }
    if (ci >= w) {
        const int mag  = L3(1 - s) + m0 + L3(1) + L3(2 - s) + L3(s);
        nz_ctx[ci - w] = get_nz_map_ctx_from_stats(mag, ci - w, bwl, tx_size, TX_CLASS_2D);
        if (ci >= 2 * w) {
            const int mag2     = L3(1 - 2 * s) + L3(-s) + L3(1 - s) + L3(2 - 2 * s) + m0;
            nz_ctx[ci - 2 * w] = get_nz_map_ctx_from_stats(mag2, ci - 2 * w, bwl, tx_size, TX_CLASS_2D);
        }
    }
#undef L3
}

// Accumulates the zero-coefficient rate from si down to the first non-zero coefficient (or si_end - 1); returns
// its scan index. The tight loop keeps the counters in registers.
static AOM_FORCE_INLINE int skip_zero_coeffs_2d(int si, int si_end, const int16_t* scan, const TranLow* qcoeff,
                                                const int8_t* nz_ctx, const LvMapCoeffCost* txb_costs, int* accu_rate) {
    int rate = *accu_rate;
    for (; si >= si_end; --si) {
        const int ci = scan[si];
        if (qcoeff[ci]) {
            break;
        }
        rate += txb_costs->base_cost[nz_ctx[ci]][0];
    }
    *accu_rate = rate;
    return si;
}

static AOM_FORCE_INLINE void update_coeff_eob(int* accu_rate, int64_t* accu_dist, uint16_t* eob, int* nz_num,
                                              int* nz_ci, int si, TxSize tx_size, TxClass tx_class, int bwl, int height,
                                              int dc_sign_ctx, int64_t rdmult, int shift, const int16_t* dequant,
                                              const int16_t* scan, const LvMapEobCost* txb_eob_costs,
                                              const LvMapCoeffCost* txb_costs, const TranLow* tcoeff, TranLow* qcoeff,
                                              TranLow* dqcoeff, uint8_t* levels, int sharpness, const QmVal* iqm_ptr,
                                              int8_t* nz_ctx) {
    assert(si != *eob - 1);
    const int     ci        = scan[si];
    const TranLow qc        = qcoeff[ci];
    const int     coeff_ctx = nz_ctx ? nz_ctx[ci] : get_lower_levels_ctx(levels, ci, bwl, tx_size, tx_class);
    if (qc == 0) {
        *accu_rate += txb_costs->base_cost[coeff_ctx][0];
    } else {
        int           lower_level = 0;
        const TranLow abs_qc      = abs(qc);
        const TranLow tqc         = tcoeff[ci];
        const TranLow dqc         = dqcoeff[ci];
        const int     sign        = (qc < 0) ? 1 : 0;
        int64_t       dist        = get_coeff_dist_diff0(tqc, dqc, shift);
        int           rate        = get_coeff_cost_general(
            0, ci, abs_qc, sign, coeff_ctx, dc_sign_ctx, txb_costs, bwl, tx_class, levels);
        int64_t rd = RDCOST(rdmult, *accu_rate + rate, *accu_dist + dist);

        TranLow qc_low, dqc_low;
        TranLow abs_qc_low;
        int64_t dist_low, rd_low;
        int     rate_low;
        if (abs_qc == 1) {
            abs_qc_low = 0;
            dqc_low = qc_low = 0;
            dist_low         = 0;
            rate_low         = txb_costs->base_cost[coeff_ctx][0];
            rd_low           = RDCOST(rdmult, *accu_rate + rate_low, *accu_dist);
        } else {
            const int dqv = get_dqv(dequant, ci, iqm_ptr);
            get_qc_dqc_low(abs_qc, sign, dqv, shift, &qc_low, &dqc_low);
            abs_qc_low = abs_qc - 1;
            dist_low   = get_coeff_dist_diff0(tqc, dqc_low, shift);
            rate_low   = get_coeff_cost_general(
                0, ci, abs_qc_low, sign, coeff_ctx, dc_sign_ctx, txb_costs, bwl, tx_class, levels);
            rd_low = RDCOST(rdmult, *accu_rate + rate_low, *accu_dist + dist_low);
        }

        int       lower_level_new_eob = 0;
        const int new_eob             = si + 1;
        const int coeff_ctx_new_eob   = get_lower_levels_ctx_eob(bwl, height, si);
        const int new_eob_cost        = get_eob_cost(new_eob, txb_eob_costs, txb_costs, tx_class);
        int       rate_coeff_eob      = new_eob_cost +
            get_coeff_cost_eob(ci, abs_qc, sign, coeff_ctx_new_eob, dc_sign_ctx, txb_costs, bwl, tx_class);
        int64_t dist_new_eob = dist;
        int64_t rd_new_eob   = RDCOST(rdmult, rate_coeff_eob, dist_new_eob);

        if (abs_qc_low > 0) {
            const int rate_coeff_eob_low = new_eob_cost +
                get_coeff_cost_eob(ci, abs_qc_low, sign, coeff_ctx_new_eob, dc_sign_ctx, txb_costs, bwl, tx_class);
            const int64_t dist_new_eob_low = dist_low;
            const int64_t rd_new_eob_low   = RDCOST(rdmult, rate_coeff_eob_low, dist_new_eob_low);
            if (rd_new_eob_low < rd_new_eob) {
                lower_level_new_eob = 1;
                rd_new_eob          = rd_new_eob_low;
                rate_coeff_eob      = rate_coeff_eob_low;
                dist_new_eob        = dist_new_eob_low;
            }
        }

        if (rd_low < rd) {
            lower_level = 1;
            rd          = rd_low;
            rate        = rate_low;
            dist        = dist_low;
        }

        if (sharpness == 0 && rd_new_eob < rd) {
            for (int ni = 0; ni < *nz_num; ++ni) {
                int last_ci                          = nz_ci[ni];
                levels[get_padded_idx(last_ci, bwl)] = 0;
                qcoeff[last_ci]                      = 0;
                dqcoeff[last_ci]                     = 0;
                if (nz_ctx) {
                    refresh_nz_ctx_2d(nz_ctx, levels, last_ci, 0, bwl, tx_size);
                }
            }
            *eob        = new_eob;
            *nz_num     = 0;
            *accu_rate  = rate_coeff_eob;
            *accu_dist  = dist_new_eob;
            lower_level = lower_level_new_eob;
        } else {
            *accu_rate += rate;
            *accu_dist += dist;
        }

        if (lower_level) {
            qcoeff[ci]                      = qc_low;
            dqcoeff[ci]                     = dqc_low;
            levels[get_padded_idx(ci, bwl)] = AOMMIN(abs_qc_low, INT8_MAX);
            if (nz_ctx) {
                refresh_nz_ctx_2d(nz_ctx, levels, ci, AOMMIN(abs_qc_low, INT8_MAX), bwl, tx_size);
            }
        }
        if (qcoeff[ci]) {
            nz_ci[*nz_num] = ci;
            ++*nz_num;
        }
    }
}

static INLINE void update_coeff_general(int* accu_rate, int64_t* accu_dist, int si, int eob, TxSize tx_size,
                                        TxClass tx_class, int bwl, int height, int64_t rdmult, int shift,
                                        int dc_sign_ctx, const int16_t* dequant, const int16_t* scan,
                                        const LvMapCoeffCost* txb_costs, const TranLow* tcoeff, TranLow* qcoeff,
                                        TranLow* dqcoeff, uint8_t* levels, const QmVal* iqm_ptr, int8_t* nz_ctx) {
    const int     ci        = scan[si];
    const TranLow qc        = qcoeff[ci];
    const int     is_last   = si == (eob - 1);
    const int     coeff_ctx = get_lower_levels_ctx_general(is_last, si, bwl, height, levels, ci, tx_size, tx_class);
    if (qc == 0) {
        *accu_rate += txb_costs->base_cost[coeff_ctx][0];
    } else {
        const int     sign   = (qc < 0) ? 1 : 0;
        const TranLow abs_qc = abs(qc);
        const TranLow tqc    = tcoeff[ci];
        const TranLow dqc    = dqcoeff[ci];
        const int64_t dist   = get_coeff_dist_diff0(tqc, dqc, shift);
        const int     rate   = get_coeff_cost_general(
            is_last, ci, abs_qc, sign, coeff_ctx, dc_sign_ctx, txb_costs, bwl, tx_class, levels);
        const int64_t rd = RDCOST(rdmult, rate, dist);

        TranLow qc_low, dqc_low;
        TranLow abs_qc_low;
        int64_t dist_low, rd_low;
        int     rate_low;
        if (abs_qc == 1) {
            abs_qc_low = qc_low = dqc_low = 0;
            dist_low                      = 0;
            rate_low                      = txb_costs->base_cost[coeff_ctx][0];
        } else {
            const int dqv = get_dqv(dequant, ci, iqm_ptr);
            get_qc_dqc_low(abs_qc, sign, dqv, shift, &qc_low, &dqc_low);
            abs_qc_low = abs_qc - 1;
            dist_low   = get_coeff_dist_diff0(tqc, dqc_low, shift);
            rate_low   = get_coeff_cost_general(
                is_last, ci, abs_qc_low, sign, coeff_ctx, dc_sign_ctx, txb_costs, bwl, tx_class, levels);
        }

        rd_low = RDCOST(rdmult, rate_low, dist_low);
        if (rd_low < rd) {
            qcoeff[ci]                      = qc_low;
            dqcoeff[ci]                     = dqc_low;
            levels[get_padded_idx(ci, bwl)] = AOMMIN(abs_qc_low, INT8_MAX);
            if (nz_ctx) {
                refresh_nz_ctx_2d(nz_ctx, levels, ci, AOMMIN(abs_qc_low, INT8_MAX), bwl, tx_size);
            }
            *accu_rate += rate_low;
            *accu_dist += dist_low;
        } else {
            *accu_rate += rate;
            *accu_dist += dist;
        }
    }
}

static AOM_FORCE_INLINE void update_coeff_simple(int* accu_rate, int si, int eob, TxSize tx_size, TxClass tx_class,
                                                 int bwl, int64_t rdmult, int shift, const int16_t* dequant,
                                                 const int16_t* scan, const LvMapCoeffCost* txb_costs,
                                                 const TranLow* tcoeff, TranLow* qcoeff, TranLow* dqcoeff,
                                                 uint8_t* levels, const QmVal* iqm_ptr, int8_t* nz_ctx) {
    (void)eob;
    // this simple version assumes the coeff's scan_idx is not DC (scan_idx != 0)
    // and not the last (scan_idx != eob - 1)
    assert(si != eob - 1);
    assert(si > 0);
    const int     ci        = scan[si];
    const TranLow qc        = qcoeff[ci];
    const int     coeff_ctx = nz_ctx ? nz_ctx[ci] : get_lower_levels_ctx(levels, ci, bwl, tx_size, tx_class);
    if (nz_ctx && abs(qc) <= 1) {
        // Same decisions as below for levels 0 and 1, selected without data-dependent branches: zero and one
        // coefficients interleave unpredictably. For a zero coefficient dqcoeff is 0 and lower is never set.
        const int32_t* const base_cost = txb_costs->base_cost[coeff_ctx];
        const TranLow        abs_qc    = abs(qc);
        const TranLow        abs_tqc   = abs(tcoeff[ci]);
        const TranLow        abs_dqc   = abs(dqcoeff[ci]);
        const int            rate      = abs_qc ? base_cost[1] + av1_cost_literal(1) : base_cost[0];
        const int            rate_low  = rate - base_cost[5];
        const int64_t        rd        = RDCOST(rdmult, rate, get_coeff_dist_diff0(abs_tqc, abs_dqc, shift));
        const int64_t        rd_low    = RDCOST(rdmult, rate_low, 0);
        const int            lower     = abs_qc & (abs_dqc >= abs_tqc) & (rd_low < rd);
        *accu_rate += lower ? rate_low : rate;
        if (lower) {
            qcoeff[ci]                      = 0;
            dqcoeff[ci]                     = 0;
            levels[get_padded_idx(ci, bwl)] = 0;
            refresh_nz_ctx_2d(nz_ctx, levels, ci, 0, bwl, tx_size);
        }
        return;
    }
    if (qc == 0) {
        *accu_rate += txb_costs->base_cost[coeff_ctx][0];
    } else {
        const TranLow abs_qc  = abs(qc);
        const TranLow abs_tqc = abs(tcoeff[ci]);
        const TranLow abs_dqc = abs(dqcoeff[ci]);
        if (abs_qc == 1) {
            // Lower candidate is 0: dqv, the dequant multiply and the sign
            // reconstruction are all dead, and get_two_coeff_cost_simple()
            // collapses to two table reads (1 <= NUM_BASE_LEVELS, so no br
            // cost and no get_br_ctx() scan). dist_low is then exactly dist0.
            const int32_t* const base_cost = txb_costs->base_cost[coeff_ctx];
            const int            rate      = base_cost[1] + av1_cost_literal(1);
            if (abs_dqc < abs_tqc) {
                *accu_rate += rate;
                return;
            }
            const int     rate_low = rate - base_cost[5];
            const int64_t rd       = RDCOST(rdmult, rate, get_coeff_dist_diff0(abs_tqc, abs_dqc, shift));
            const int64_t rd_low   = RDCOST(rdmult, rate_low, 0);
            if (rd_low < rd) {
                qcoeff[ci]                      = 0;
                dqcoeff[ci]                     = 0;
                levels[get_padded_idx(ci, bwl)] = 0;
                if (nz_ctx) {
                    refresh_nz_ctx_2d(nz_ctx, levels, ci, 0, bwl, tx_size);
                }
                *accu_rate += rate_low;
            } else {
                *accu_rate += rate;
            }
            return;
        }
        int       rate_low = 0;
        const int rate = get_two_coeff_cost_simple(ci, abs_qc, coeff_ctx, txb_costs, bwl, tx_class, levels, &rate_low);
        if (abs_dqc < abs_tqc) {
            *accu_rate += rate;
            return;
        }

        const int64_t dist = get_coeff_dist(abs_tqc, abs_dqc, shift);
        const int64_t rd   = RDCOST(rdmult, rate, dist);

        const int     dqv         = get_dqv(dequant, ci, iqm_ptr);
        const TranLow abs_qc_low  = abs_qc - 1;
        const TranLow abs_dqc_low = (abs_qc_low * dqv) >> shift;
        const int64_t dist_low    = get_coeff_dist(abs_tqc, abs_dqc_low, shift);
        const int64_t rd_low      = RDCOST(rdmult, rate_low, dist_low);

        if (rd_low < rd) {
            const int sign                  = (qc < 0) ? 1 : 0;
            qcoeff[ci]                      = (-sign ^ abs_qc_low) + sign;
            dqcoeff[ci]                     = (-sign ^ abs_dqc_low) + sign;
            levels[get_padded_idx(ci, bwl)] = AOMMIN(abs_qc_low, INT8_MAX);
            if (nz_ctx) {
                refresh_nz_ctx_2d(nz_ctx, levels, ci, AOMMIN(abs_qc_low, INT8_MAX), bwl, tx_size);
            }
            *accu_rate += rate_low;
        } else {
            *accu_rate += rate;
        }
    }
}

static INLINE void update_skip(int* accu_rate, int64_t accu_dist, uint16_t* eob, int nz_num, int* nz_ci, int64_t rdmult,
                               int skip_cost, int non_skip_cost, TranLow* qcoeff, TranLow* dqcoeff, int sharpness) {
    const int64_t rd         = RDCOST(rdmult, *accu_rate + non_skip_cost, accu_dist);
    const int64_t rd_new_eob = RDCOST(rdmult, skip_cost, 0);
    if (sharpness == 0 && rd_new_eob < rd) {
        for (int i = 0; i < nz_num; ++i) {
            const int ci = nz_ci[i];
            qcoeff[ci]   = 0;
            dqcoeff[ci]  = 0;
            // no need to set up levels because this is the last step
            // levels[get_padded_idx(ci, bwl)] = 0;
        }
        *accu_rate = 0;
        *eob       = 0;
    }
}

enum {
    NO_AQ             = 0,
    VARIANCE_AQ       = 1,
    COMPLEXITY_AQ     = 2,
    CYCLIC_REFRESH_AQ = 3,
    AQ_MODE_COUNT // This should always be the last member of the enum
} UENUM1BYTE(AQ_MODE);

enum {
    NO_DELTA_Q   = 0,
    DELTA_Q_ONLY = 1,
    DELTA_Q_LF   = 2,
    DELTAQ_MODE_COUNT // This should always be the last member of the enum
} UENUM1BYTE(DELTAQ_MODE);

// These numbers are empirically obtained.
#if TUNE_CHROMA_SSIM
static const int plane_rd_mult[2][REF_TYPES][PLANE_TYPES] = {{
                                                                 {17, 13},
                                                                 {16, 10},
                                                             },
                                                             {
                                                                 {17, 13},
                                                                 {16, 10},
                                                             }};
#else
static const int plane_rd_mult[2][REF_TYPES][PLANE_TYPES] = {{{17, 20}, {16, 20}},
                                                             {
                                                                 {17, 13},
                                                                 {16, 10},
                                                             }};
#endif

/*
 * Reduce the number of non-zero quantized coefficients before getting to the main/complex RDOQ stage
 * (it performs an early check of whether to zero out each of the non-zero quantized coefficients,
 * and updates the quantized coeffs if it is determined it can be zeroed out).
 */
static INLINE void update_coeff_eob_fast(uint16_t* eob, int shift, const int16_t* dequant_ptr, const int16_t* scan,
                                         const TranLow* coeff_ptr, TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr) {
    int       eob_out = *eob;
    const int zbin[2] = {dequant_ptr[0] + ROUND_POWER_OF_TWO(dequant_ptr[0] * 70, 7),
                         dequant_ptr[1] + ROUND_POWER_OF_TWO(dequant_ptr[1] * 70, 7)};
    for (int i = *eob - 1; i >= 0; i--) {
        const int rc         = scan[i];
        const int qcoeff     = qcoeff_ptr[rc];
        const int coeff      = coeff_ptr[rc];
        const int coeff_sign = -(coeff < 0);
        int64_t   abs_coeff  = (coeff ^ coeff_sign) - coeff_sign;
        if (((abs_coeff << (1 + shift)) < zbin[rc != 0]) || (qcoeff == 0)) {
            eob_out--;
            qcoeff_ptr[rc]  = 0;
            dqcoeff_ptr[rc] = 0;
        } else {
            break;
        }
    }
    *eob = eob_out;
}

static void svt_fast_optimize_b(const TranLow* coeff_ptr, const MacroblockPlane* p, TranLow* qcoeff_ptr,
                                TranLow* dqcoeff_ptr, uint16_t* eob, TxSize tx_size, TxType tx_type)

{
    const ScanOrder* const scan_order = get_scan_order(tx_size, tx_type);
    const int16_t*         scan       = scan_order->scan;
    const int              shift      = av1_get_tx_scale_tab[tx_size];
    update_coeff_eob_fast(eob, shift, p->dequant_qtx, scan, coeff_ptr, qcoeff_ptr, dqcoeff_ptr);
}

static void svt_av1_optimize_b(PictureControlSet* pcs, ModeDecisionContext* ctx, int16_t txb_skip_context,
                               int16_t dc_sign_context, const TranLow* coeff_ptr, const MacroblockPlane* p,
                               TranLow* qcoeff_ptr, TranLow* dqcoeff_ptr, uint16_t* eob, const QuantParam* qparam,
                               TxSize tx_size, TxType tx_type, bool is_inter, uint8_t use_sharpness,
                               uint8_t delta_q_present, uint8_t picture_qp, uint32_t lambda, int plane) {
    SequenceControlSet*    scs        = pcs->scs;
    bool                   allintra   = scs->allintra;
    bool                   rtc        = scs->static_config.rtc;
    int                    sharpness  = 0; // No Sharpness
    const ScanOrder* const scan_order = get_scan_order(tx_size, tx_type);
    const int16_t*         scan       = scan_order->scan;
    const int              shift      = av1_get_tx_scale_tab[tx_size];
    const PlaneType        plane_type = plane;
    const TxSize           txs_ctx    = get_txsize_entropy_ctx(tx_size);
    const TxClass          tx_class   = tx_type_to_class[tx_type];
    const int              bwl        = get_txb_bwl(tx_size);
    const int              width      = get_txb_wide(tx_size);
    const int              height     = get_txb_high(tx_size);
    assert(width == (1 << bwl));
    assert(txs_ctx < TX_SIZES);
    const LvMapCoeffCost* txb_costs      = &ctx->md_rate_est_ctx->coeff_fac_bits[txs_ctx][plane_type];
    const int             eob_multi_size = txsize_log2_minus4[tx_size];
    const LvMapEobCost*   txb_eob_costs  = &ctx->md_rate_est_ctx->eob_frac_bits[eob_multi_size][plane_type];
    const int             non_skip_cost  = txb_costs->txb_skip_cost[txb_skip_context][0];
    const int             skip_cost      = txb_costs->txb_skip_cost[txb_skip_context][1];
    const int             eob_cost       = get_eob_cost(*eob, txb_eob_costs, txb_costs, tx_class);
    int                   rweight        = 100;
    const int32_t         sharpness_val  = CLIP3(0, 7, pcs->scs->static_config.sharpness);
    const int             rshift         = MAX(2, (int)sharpness_val);
    if (use_sharpness && delta_q_present && plane == 0) {
        int diff = ctx->sb_ptr->qindex - quantizer_to_qindex[picture_qp];
        if (diff < 0) {
            sharpness = 1;
            rweight   = 0;
        }
    }
    const int      prm    = (is_inter && plane_type == PLANE_TYPE_Y && ctx->rdoq_ctrls.inter_y_rd_mult)
        ? ctx->rdoq_ctrls.inter_y_rd_mult
        : plane_rd_mult[allintra || rtc][is_inter][plane_type];
    const int64_t  rdmult = (((((int64_t)lambda * prm) * rweight) / 100) + 2) >> rshift;
    uint8_t* const levels = set_levels(ctx->md_levels_buf, width, height);

    if (*eob > 1) {
        svt_av1_txb_init_levels(qcoeff_ptr, width, get_levels_rows(scan, *eob, bwl, height, tx_class), levels);
    }
    DECLARE_ALIGNED(32, int8_t, nz_ctx_buf[32 * 32]);
    int8_t* nz_ctx = NULL;
    if (SVT_RDOQ_2D_CONTEXTS && tx_class == TX_CLASS_2D && *eob > 8) {
        // the visited positions lie on the anti-diagonals up to that of the last one
        const int last = scan[*eob - 1];
        const int rows = AOMMIN(height, ((last >> bwl) + (last & (width - 1)) + 2) & ~1);
        svt_av1_get_nz_map_contexts_2d_rows(levels, tx_size, rows, nz_ctx_buf);
        nz_ctx = nz_ctx_buf;
    }
    int accu_rate = eob_cost;

    int64_t       accu_dist  = 0;
    int           si         = *eob - 1;
    const int     ci         = scan[si];
    const TranLow qc         = qcoeff_ptr[ci];
    const TranLow abs_qc     = abs(qc);
    const int     sign       = qc < 0;
    const int     max_nz_num = 4;
    int           nz_num     = 1;
    int           nz_ci[5]   = {ci, 0, 0, 0, 0};
    if (abs_qc >= 2) {
        update_coeff_general(&accu_rate,
                             &accu_dist,
                             si,
                             *eob,
                             tx_size,
                             tx_class,
                             bwl,
                             height,
                             rdmult,
                             shift,
                             dc_sign_context,
                             p->dequant_qtx,
                             scan,
                             txb_costs,
                             coeff_ptr,
                             qcoeff_ptr,
                             dqcoeff_ptr,
                             levels,
                             qparam->iqmatrix,
                             nz_ctx);
        --si;
    } else {
        assert(abs_qc == 1);
        const int coeff_ctx = get_lower_levels_ctx_eob(bwl, height, si);
        accu_rate += get_coeff_cost_eob(ci, abs_qc, sign, coeff_ctx, dc_sign_context, txb_costs, bwl, tx_class);

        const TranLow tqc = coeff_ptr[ci];
        const TranLow dqc = dqcoeff_ptr[ci];
        accu_dist += get_coeff_dist_diff0(tqc, dqc, shift);
        --si;
    }
#define UPDATE_COEFF_EOB_LOOP(tx_class_literal, nz_ctx_arg)                                       \
    for (; si >= 0 && nz_num <= max_nz_num; --si) {                                               \
        if (nz_ctx_arg) {                                                                         \
            si = skip_zero_coeffs_2d(si, 0, scan, qcoeff_ptr, nz_ctx_arg, txb_costs, &accu_rate); \
            if (si < 0) {                                                                         \
                break;                                                                            \
            }                                                                                     \
        }                                                                                         \
        update_coeff_eob(&accu_rate,                                                              \
                         &accu_dist,                                                              \
                         eob,                                                                     \
                         &nz_num,                                                                 \
                         nz_ci,                                                                   \
                         si,                                                                      \
                         tx_size,                                                                 \
                         tx_class_literal,                                                        \
                         bwl,                                                                     \
                         height,                                                                  \
                         dc_sign_context,                                                         \
                         rdmult,                                                                  \
                         shift,                                                                   \
                         p->dequant_qtx,                                                          \
                         scan,                                                                    \
                         txb_eob_costs,                                                           \
                         txb_costs,                                                               \
                         coeff_ptr,                                                               \
                         qcoeff_ptr,                                                              \
                         dqcoeff_ptr,                                                             \
                         levels,                                                                  \
                         sharpness,                                                               \
                         qparam->iqmatrix,                                                        \
                         nz_ctx_arg);                                                             \
    }
    switch (tx_class) {
    case TX_CLASS_2D:
        if (nz_ctx) {
            UPDATE_COEFF_EOB_LOOP(TX_CLASS_2D, nz_ctx);
        } else {
            UPDATE_COEFF_EOB_LOOP(TX_CLASS_2D, NULL);
        }
        break;
    case TX_CLASS_HORIZ:
        UPDATE_COEFF_EOB_LOOP(TX_CLASS_HORIZ, NULL);
        break;
    case TX_CLASS_VERT:
        UPDATE_COEFF_EOB_LOOP(TX_CLASS_VERT, NULL);
        break;
#undef UPDATE_COEFF_EOB_LOOP
    default:
        assert(false);
    }

    if (si == -1 && nz_num <= max_nz_num) {
        update_skip(&accu_rate,
                    accu_dist,
                    eob,
                    nz_num,
                    nz_ci,
                    rdmult,
                    skip_cost,
                    non_skip_cost,
                    qcoeff_ptr,
                    dqcoeff_ptr,
                    sharpness);
    }

    // The "simple" RDOQ loop only runs for coeffs below the eob region (needs si >= si_end,
    // and si_end >= 1). When the eob region already consumed everything (si < 1, e.g. eob==1
    // or <= max_nz_num nonzero coeffs) skip the cut-off divide and the loop dispatch entirely.
    if (si >= 1) {
        int si_end = 1; // default: full RDOQ
        if (ctx->rdoq_ctrls.cut_off_num) {
            const int cut_off_coeff = AOMMAX((width * height) >> 7,
                                             (*eob * ctx->rdoq_ctrls.cut_off_num) / ctx->rdoq_ctrls.cut_off_denum);
            si_end                  = AOMMAX(1, *eob - cut_off_coeff);
        }
#define UPDATE_COEFF_SIMPLE_LOOP(tx_class_literal, nz_ctx_arg) \
    for (; si >= si_end; --si) {                               \
        update_coeff_simple(&accu_rate,                        \
                            si,                                \
                            *eob,                              \
                            tx_size,                           \
                            tx_class_literal,                  \
                            bwl,                               \
                            rdmult,                            \
                            shift,                             \
                            p->dequant_qtx,                    \
                            scan,                              \
                            txb_costs,                         \
                            coeff_ptr,                         \
                            qcoeff_ptr,                        \
                            dqcoeff_ptr,                       \
                            levels,                            \
                            qparam->iqmatrix,                  \
                            nz_ctx_arg);                       \
    }
        switch (tx_class) {
        case TX_CLASS_2D:
            if (nz_ctx) {
                UPDATE_COEFF_SIMPLE_LOOP(TX_CLASS_2D, nz_ctx);
            } else {
                UPDATE_COEFF_SIMPLE_LOOP(TX_CLASS_2D, NULL);
            }
            break;
        case TX_CLASS_HORIZ:
            UPDATE_COEFF_SIMPLE_LOOP(TX_CLASS_HORIZ, NULL);
            break;
        case TX_CLASS_VERT:
            UPDATE_COEFF_SIMPLE_LOOP(TX_CLASS_VERT, NULL);
            break;
#undef UPDATE_COEFF_SIMPLE_LOOP
        default:
            assert(false);
        }
    }

    // DC position
    if (si == 0) {
        // no need to update accu_dist because it's not used after this point
        int64_t dummy_dist = 0;
        update_coeff_general(&accu_rate,
                             &dummy_dist,
                             si,
                             *eob,
                             tx_size,
                             tx_class,
                             bwl,
                             height,
                             rdmult,
                             shift,
                             dc_sign_context,
                             p->dequant_qtx,
                             scan,
                             txb_costs,
                             coeff_ptr,
                             qcoeff_ptr,
                             dqcoeff_ptr,
                             levels,
                             qparam->iqmatrix,
                             NULL);
    }
    // a cut-off pass (si_end > 1) does not cost the positions below si_end, so its rate is not the full rate
    ctx->rdoq_rate        = accu_rate;
    ctx->rdoq_rate_qcoeff = si > 0 ? NULL : qcoeff_ptr;
    ctx->rdoq_rate_eob    = *eob;
    ctx->rdoq_rate_key    = get_rdoq_rate_key(tx_size, tx_type, plane_type, txb_skip_context, dc_sign_context);
}

static INLINE TxSize aom_av1_get_adjusted_tx_size(TxSize tx_size) {
    switch (tx_size) {
    case TX_64X64:
    case TX_64X32:
    case TX_32X64:
        return TX_32X32;
    case TX_64X16:
        return TX_32X16;
    case TX_16X64:
        return TX_16X32;
    default:
        return tx_size;
    }
}

void svt_aom_quantize_inv_quantize_light(PictureControlSet* pcs, int32_t* coeff, int32_t* quant_coeff,
                                         int32_t* recon_coeff, uint32_t qindex, TxSize txsize, uint16_t* eob,
                                         uint32_t bit_depth, TxType tx_type) {
    EncodeContext* enc_ctx = pcs->scs->enc_ctx;

    uint32_t q_index = qindex;

    const ScanOrder* const scan_order = get_scan_order(txsize, tx_type);

    const int32_t n_coeffs = av1_get_max_eob(txsize);

    int32_t qmatrix_level = (IS_2D_TRANSFORM(tx_type) && pcs->ppcs->frm_hdr.quantization_params.using_qmatrix)

        ? pcs->ppcs->frm_hdr.quantization_params.qm[PLANE_Y]

        : NUM_QM_LEVELS - 1;

    TxSize adjusted_tx_size = aom_av1_get_adjusted_tx_size(txsize);

    const QmVal* q_matrix = pcs->ppcs->gqmatrix[qmatrix_level][PLANE_Y][adjusted_tx_size];

    const QmVal* iq_matrix = pcs->ppcs->giqmatrix[qmatrix_level][PLANE_Y][adjusted_tx_size];

    if (q_matrix == NULL && iq_matrix == NULL) {
#if CONFIG_ENABLE_HIGH_BIT_DEPTH
        if (bit_depth > EB_EIGHT_BIT) {
            svt_aom_highbd_quantize_b((TranLow*)coeff,
                                      n_coeffs,
                                      enc_ctx->quants_bd.y_zbin[q_index],
                                      enc_ctx->quants_bd.y_round[q_index],
                                      enc_ctx->quants_bd.y_quant[q_index],
                                      enc_ctx->quants_bd.y_quant_shift[q_index],
                                      quant_coeff,
                                      (TranLow*)recon_coeff,
                                      enc_ctx->deq_bd.v_dequant_qtx[q_index],
                                      eob,
                                      scan_order->scan,
                                      scan_order->iscan,
                                      q_matrix,
                                      iq_matrix,
                                      av1_get_tx_scale_tab[txsize]);
        } else
#else
        UNUSED(bit_depth);
#endif
        {
            svt_aom_quantize_b((TranLow*)coeff,
                               n_coeffs,
                               enc_ctx->quants_8bit.v_zbin[q_index],
                               enc_ctx->quants_8bit.v_round[q_index],
                               enc_ctx->quants_8bit.v_quant[q_index],
                               enc_ctx->quants_8bit.v_quant_shift[q_index],
                               quant_coeff,
                               (TranLow*)recon_coeff,
                               enc_ctx->deq_8bit.y_dequant_qtx[q_index],
                               eob,
                               scan_order->scan,
                               scan_order->iscan,
                               q_matrix,
                               iq_matrix,
                               av1_get_tx_scale_tab[txsize]);
        }
    } else {
#if CONFIG_ENABLE_HIGH_BIT_DEPTH
        if (bit_depth > EB_EIGHT_BIT) {
            svt_av1_highbd_quantize_b_qm((TranLow*)coeff,
                                         n_coeffs,
                                         enc_ctx->quants_bd.y_zbin[q_index],
                                         enc_ctx->quants_bd.y_round[q_index],
                                         enc_ctx->quants_bd.y_quant[q_index],
                                         enc_ctx->quants_bd.y_quant_shift[q_index],
                                         quant_coeff,
                                         (TranLow*)recon_coeff,
                                         enc_ctx->deq_bd.v_dequant_qtx[q_index],
                                         eob,
                                         scan_order->scan,
                                         scan_order->iscan,
                                         q_matrix,
                                         iq_matrix,
                                         av1_get_tx_scale_tab[txsize]);
        } else
#endif
        {
            svt_av1_quantize_b_qm((TranLow*)coeff,
                                  n_coeffs,
                                  enc_ctx->quants_8bit.v_zbin[q_index],
                                  enc_ctx->quants_8bit.v_round[q_index],
                                  enc_ctx->quants_8bit.v_quant[q_index],
                                  enc_ctx->quants_8bit.v_quant_shift[q_index],
                                  quant_coeff,
                                  (TranLow*)recon_coeff,
                                  enc_ctx->deq_8bit.y_dequant_qtx[q_index],
                                  eob,
                                  scan_order->scan,
                                  scan_order->iscan,
                                  q_matrix,
                                  iq_matrix,
                                  av1_get_tx_scale_tab[txsize]);
        }
    }
}

// See av1_get_txb_entropy_context in libaom. Reference: sum |quant_coeff| over the eob coded coeffs
// in scan order, capped at COEFF_CONTEXT_MASK; the caller applies the clamp + DC sign. (The SIMD
// kernels additionally switch to a linear whole-block sum for dense blocks; the C reference stays
// simple and eob-bounded.)
int32_t svt_av1_compute_cul_level_c(const int16_t* const scan, const int32_t* const quant_coeff, int32_t eob,
                                    int32_t n_coeffs) {
    (void)n_coeffs;
    int32_t cul_level = 0;
    for (int32_t c = 0; c < eob; ++c) {
        cul_level += ABS(quant_coeff[scan[c]]);
        if (cul_level >= COEFF_CONTEXT_MASK) {
            break;
        }
    }
    return cul_level;
}

// Retract EOB by removing trailing low-magnitude coefficients separated by zero gaps
// Tracks symbol-count knees at levels 3/6/9/12 and golomb tail at 15+.
static INLINE int32_t ec_shave_est_zero_rate_save(int32_t ref_level, int32_t bit_cost) {
    int32_t save = ((ref_level > 3) + (ref_level > 6) + (ref_level > 9) + (ref_level > 12)) * bit_cost;
    if (ref_level > 14) {
        save += get_golomb_cost(ref_level);
    }
    return save;
}

static INLINE uint16_t shave_coeff(int32_t* quant_buf, int32_t* recon_buf, const int32_t* tcoeff, uint16_t eob,
                                   TxSize tx_size, TxType tx_type, uint32_t lambda, const CoeffShavingCtrls* ctrls) {
    const int16_t* const scan             = get_scan_order(tx_size, tx_type)->scan;
    const int            level_th         = ctrls->level_threshold;
    const int            gap_th           = ctrls->zero_gap_threshold;
    int                  updated_eob      = (int)eob;
    int                  prev_nz_scan_idx = updated_eob - 2;

    // Two-phase design rationale:
    // 1) Run a cheap structural pass first (gap/level only, no RD math) to retract EOB quickly.
    // 2) Then run the expensive RD-gated pass only on the shortened tail.

    // Phase 1: trailing coeff zeroing by zero-gap criterion.
    while (updated_eob > 1) {
        const int     last_scan_idx = updated_eob - 1;
        const int     last_pos      = scan[last_scan_idx];
        const int32_t val           = quant_buf[last_pos];
        const int32_t abs_val       = (val < 0) ? -val : val;

        // Current trailing coeff is not eligible for shaving.
        // Since phase 2 obeys the same level-threshold rule, we are done.
        if (abs_val > level_th) {
            return (uint16_t)updated_eob;
        }

        while (prev_nz_scan_idx >= 0) {
            const int pos = scan[prev_nz_scan_idx];
            if (quant_buf[pos] != 0) {
                break;
            }
            --prev_nz_scan_idx;
        }

        if (prev_nz_scan_idx < 0) {
            break;
        }

        const int gap = last_scan_idx - prev_nz_scan_idx - 1;
        if (gap < gap_th) {
            break;
        }

        quant_buf[last_pos] = 0;
        recon_buf[last_pos] = 0;

        updated_eob = prev_nz_scan_idx + 1;
        --prev_nz_scan_idx;
    }

    // Nothing more to do if RD shaving is disabled or no trailing coeff remains.
    if (ctrls->rd_zero_strength <= 0 || updated_eob <= 1) {
        return (uint16_t)updated_eob;
    }

    const int     shift         = av1_get_tx_scale_tab[tx_size];
    const int32_t bit_cost      = av1_cost_literal(1);
    const int64_t rd_rate_scale = (int64_t)ctrls->rd_zero_strength;

    // Fast path: only |level| == 1 is eligible.
    if (level_th == 1) {
        while (updated_eob > 1) {
            const int     last_scan_idx = updated_eob - 1;
            const int     last_pos      = scan[last_scan_idx];
            const int32_t val           = quant_buf[last_pos];
            const int32_t abs_val       = (val >= 0) ? val : -val;

            if (abs_val > 1) {
                break;
            }

            const TranLow tqc      = (TranLow)tcoeff[last_pos];
            const TranLow dqc_cur  = (TranLow)recon_buf[last_pos];
            const int64_t dist_cur = get_coeff_dist(tqc, dqc_cur, shift);
            const int64_t dist_new = get_coeff_dist(tqc, 0, shift);

            // For |level| == 1, ec_shave_est_zero_rate_save() contributes 0.
            const int64_t rate_save = (int64_t)bit_cost * rd_rate_scale;

            const int64_t dist_term = (dist_new - dist_cur) * ((int64_t)1 << RDDIV_BITS);
            const int64_t rate_term = ROUND_POWER_OF_TWO(rate_save * lambda, AV1_PROB_COST_SHIFT);
            if (dist_term >= rate_term) {
                break;
            }

            quant_buf[last_pos] = 0;
            recon_buf[last_pos] = 0;

            int next_eob = last_scan_idx;
            while (next_eob > 0 && quant_buf[scan[next_eob - 1]] == 0) {
                --next_eob;
            }
            updated_eob = next_eob;
        }

        return (uint16_t)updated_eob;
    }

    // Generic phase 2 for level_threshold > 1.
    while (updated_eob > 1) {
        const int     last_scan_idx = updated_eob - 1;
        const int     last_pos      = scan[last_scan_idx];
        const int32_t val           = quant_buf[last_pos];
        const int32_t abs_val       = (val >= 0) ? val : -val;

        if (abs_val > level_th) {
            break;
        }

        const int64_t rate_save = (int64_t)(ec_shave_est_zero_rate_save(abs_val, bit_cost) + bit_cost) * rd_rate_scale;

        const TranLow tqc      = (TranLow)tcoeff[last_pos];
        const TranLow dqc_cur  = (TranLow)recon_buf[last_pos];
        const int64_t dist_cur = get_coeff_dist(tqc, dqc_cur, shift);
        const int64_t dist_new = get_coeff_dist(tqc, 0, shift);

        const int64_t dist_term = (dist_new - dist_cur) * ((int64_t)1 << RDDIV_BITS);
        const int64_t rate_term = ROUND_POWER_OF_TWO(rate_save * lambda, AV1_PROB_COST_SHIFT);
        if (dist_term >= rate_term) {
            break;
        }

        quant_buf[last_pos] = 0;
        recon_buf[last_pos] = 0;

        int next_eob = last_scan_idx;
        while (next_eob > 0 && quant_buf[scan[next_eob - 1]] == 0) {
            --next_eob;
        }
        updated_eob = next_eob;
    }

    return (uint16_t)updated_eob;
}

// eob<=1 is a single (possibly zero) DC coefficient whose raw level is |dc|; eob>1 uses the ISA
// kernel (scan/gather for sparse blocks, linear for dense). The clamp + DC sign is applied here
// once, shared by both paths and all ISA variants.
static INLINE uint8_t compute_cul_level_fast(const int16_t* const scan, const int32_t* const quant_coeff,
                                             int32_t n_coeffs, uint16_t* eob) {
    int32_t cul_level = (*eob <= 1) ? abs(quant_coeff[0])
                                    : svt_av1_compute_cul_level(scan, quant_coeff, *eob, n_coeffs);
    cul_level         = AOMMIN(COEFF_CONTEXT_MASK, cul_level);
    set_dc_sign(&cul_level, quant_coeff[0]);
    return (uint8_t)cul_level;
}

// Points p at row q of the quantizer tables of plane.
static void set_quant_rows(MacroblockPlane* p, const EncodeContext* enc_ctx, uint32_t bit_depth, int32_t plane,
                           int32_t q) {
    const Quants*   qs  = bit_depth == EB_EIGHT_BIT ? &enc_ctx->quants_8bit : &enc_ctx->quants_bd;
    const Dequants* deq = bit_depth == EB_EIGHT_BIT ? &enc_ctx->deq_8bit : &enc_ctx->deq_bd;
    switch (plane) {
    case PLANE_Y:
        p->quant_qtx       = qs->y_quant[q];
        p->quant_fp_qtx    = qs->y_quant_fp[q];
        p->round_fp_qtx    = qs->y_round_fp[q];
        p->quant_shift_qtx = qs->y_quant_shift[q];
        p->zbin_qtx        = qs->y_zbin[q];
        p->round_qtx       = qs->y_round[q];
        p->dequant_qtx     = deq->y_dequant_qtx[q];
        break;
    case PLANE_U:
        p->quant_qtx       = qs->u_quant[q];
        p->quant_fp_qtx    = qs->u_quant_fp[q];
        p->round_fp_qtx    = qs->u_round_fp[q];
        p->quant_shift_qtx = qs->u_quant_shift[q];
        p->zbin_qtx        = qs->u_zbin[q];
        p->round_qtx       = qs->u_round[q];
        p->dequant_qtx     = deq->u_dequant_qtx[q];
        break;
    default:
        p->quant_qtx       = qs->v_quant[q];
        p->quant_fp_qtx    = qs->v_quant_fp[q];
        p->round_fp_qtx    = qs->v_round_fp[q];
        p->quant_shift_qtx = qs->v_quant_shift[q];
        p->zbin_qtx        = qs->v_zbin[q];
        p->round_qtx       = qs->v_round[q];
        p->dequant_qtx     = deq->v_dequant_qtx[q];
        break;
    }
}

// Points p at copies of its rows, held in rows, that take the DC entry (entry 0) from dc.
static void merge_dc_rows(MacroblockPlane* p, const MacroblockPlane* dc, int16_t rows[7][8]) {
    const int16_t** const dst[7] = {&p->quant_qtx,
                                    &p->quant_fp_qtx,
                                    &p->round_fp_qtx,
                                    &p->quant_shift_qtx,
                                    &p->zbin_qtx,
                                    &p->round_qtx,
                                    &p->dequant_qtx};
    const int16_t* const  src[7] = {dc->quant_qtx,
                                    dc->quant_fp_qtx,
                                    dc->round_fp_qtx,
                                    dc->quant_shift_qtx,
                                    dc->zbin_qtx,
                                    dc->round_qtx,
                                    dc->dequant_qtx};
    for (int i = 0; i < 7; i++) {
        memcpy(rows[i], *dst[i], sizeof(rows[i]));
        rows[i][0] = src[i][0];
        *dst[i]    = rows[i];
    }
}

// DigiWorld Focus. Score an AC change against both the incoming seam and
// the right and bottom samples later intra blocks can use for prediction.
static int dw_crossing(int src, int dec) {
    return abs(src)<=8 && abs(dec)>=16 && abs(dec-src)>=16;
}
// Intra density in Q8. Only read completed superblocks in this tile.
// One 4x4 mode-info entry spans two chroma samples along the boundary.
static int dw_outgoing_risk(const PictureControlSet *pcs,const DwVBoundary *edge,int w,int h) {
    int mx=edge->x/2,my=edge->y/2,seen=0,intra=0;
    const int cols=pcs->ppcs->aligned_width/4, rows=pcs->ppcs->aligned_height/4;
    if(edge->top && my>0) for(int x=mx;x<MIN(mx+w/2,cols);x++) {
        const MbModeInfo *mi=pcs->mi_grid_base[(my-1)*pcs->mi_stride+x];
        if(mi){seen++;intra+=is_intra_mode(mi->block_mi.mode);}
    }
    if(edge->left && mx>0) for(int y=my;y<MIN(my+h/2,rows);y++) {
        const MbModeInfo *mi=pcs->mi_grid_base[y*pcs->mi_stride+mx-1];
        if(mi){seen++;intra+=is_intra_mode(mi->block_mi.mode);}
    }
    int local=seen?(intra*256+seen/2)/seen:0;
    {
        // Sample one mode per 16x16 luma cell over the completed upper-left
        // region, up to 12 superblocks back. At a tile edge, use a shorter
        // history only if the single immediate edge is entirely intra.
        int sx=mx&~15,sy=my&~15,density=0,count=0;
        for(int y=MAX(edge->ymin,sy-192);y<MIN(rows,sy+16);y+=4)
            for(int x=MAX(edge->xmin,sx-192);x<MIN(cols,sx+16);x+=4){
                if(x>=sx && y>=sy)continue;
                const MbModeInfo *mi=pcs->mi_grid_base[y*pcs->mi_stride+x];
                if(mi){count++;density+=is_intra_mode(mi->block_mi.mode);}
            }
        if(count<16)return 0;
        int one_side=(sx==edge->xmin||sy==edge->ymin)&&local==256;
        if(one_side && density*3>=count*2)return local;
        // Suppress high edge drift only in areas dominated by intra coding.
        // This includes inter-coded islands surrounded by intra-coded blocks.
        const int threshold=7;
        return density*8>=threshold*count ? (local+256*density/count)/2 : 0;
    }
}
// Squared movement and coherent bias are both costly on exposed edges.
// Scale to 64 samples so a short side has comparable protection.
static int dw_edge_cost(const PictureControlSet *pcs,const DwVBoundary *edge,const uint16_t *a,const uint16_t *b,int w,int h){
    int energy=0,n=0;
    for(int side=0;side<2;side++){
        if(side?edge->y+h>=pcs->ppcs->aligned_height/2:edge->x+w>=pcs->ppcs->aligned_width/2)continue;
        int len=side?w:h,bias=0;
        for(int i=0;i<len;i++){
            int k=side?(h-1)*w+i:i*w+w-1;
            int delta=(int)b[k]-a[k];
            energy+=delta*delta;bias+=delta;
        }
        // Count the corner on both sides, as it can feed both predictors.
        energy+=(bias*bias+len/2)/len;n+=len;
    }
    return n?(energy*64+n/2)/n:0;
}

// Relay reads completed superblocks in the current tile. Sample one mode
// per 16x16 luma cell. A warning may be raised locally or inherited from
// the left or above. No future predictors or saved reconstruction are used.
static bool dw_relay_veto(const PictureControlSet *pcs, const DwVBoundary *edge, bool high_drift) {
    const bool warned = *edge->relay_warning;
    if (!high_drift && !warned)
        return false;

    const int sx = (edge->x / 2) & ~15;
    const int sy = (edge->y / 2) & ~15;
    const int radius = warned ? 48 : 16; // one or three 64x64 superblocks in 4x4 units
    const int x_end = MIN((int)pcs->ppcs->aligned_width / 4, sx + 16);
    const int y_end = MIN((int)pcs->ppcs->aligned_height / 4, sy + 16);
    int close_count = 0, close_intra = 0, total = 0, intra = 0;
    for (int y = MAX(edge->ymin, sy - radius); y < y_end; y += 4) {
        for (int x = MAX(edge->xmin, sx - radius); x < x_end; x += 4) {
            if (x >= sx && y >= sy)
                continue;
            const MbModeInfo *mi = pcs->mi_grid_base[y * pcs->mi_stride + x];
            if (!mi)
                continue;
            const int spatial = is_intra_mode(mi->block_mi.mode);
            total++;
            intra += spatial;
            if (x >= sx - 16 && y >= sy - 16) {
                close_count++;
                close_intra += spatial;
            }
        }
    }
    if (close_count < 16)
        return false;
    if (high_drift && 4 * close_intra >= close_count) {
        *edge->relay_warning = true;
        return true;
    }
    return warned && 4 * close_intra >= 3 * close_count && 4 * intra >= 3 * total;
}

// A coherent shift of at least four 10-bit levels on either outgoing
// edge can be repeated by neighboring predictors. Compare the normalized
// edge cost with the reduction in squared error inside the transform.
static bool dw_high_edge_drift(const PictureControlSet *pcs, const DwVBoundary *edge,
                               const uint16_t *before, const uint16_t *after, int w, int h, int gain) {
    int right = 0, bottom = 0;
    for (int y = 0; y < h; ++y)
        right += after[y * w + w - 1] - before[y * w + w - 1];
    for (int x = 0; x < w; ++x)
        bottom += after[(h - 1) * w + x] - before[(h - 1) * w + x];
    return (abs(right) >= 4 * h || abs(bottom) >= 4 * w) &&
           dw_edge_cost(pcs, edge, before, after, w, h) > 4 * gain;
}

static int dw_live_try(const PictureControlSet *pcs, const DwVBoundary *edge, TxSize tx, TxType ty, uint16_t *last, const int16_t *scan,
                       int32_t *q, int32_t *dq, const QmVal *iq, int ac, int shift) {
    const uint16_t *s=edge->source, *p=edge->pred;
    int w=tx_size_wide[tx], h=tx_size_high[tx], end=*last;
    if(!s || !p || !end || w>32 || h>32 || w<8 || h<8 || end>w*h)return 0;
    int left=edge->left, top=edge->top, ss=edge->ss, ps=edge->ps;
    if(!left && !top)return 0;
    // Skip neutral chroma and natural source edges before doing inverse transforms.
    const int red=640;
    int potential=0;
    if(left)for(int y=0;y<h;y++)
        potential+=s[y*ss]>=red && abs(s[y*ss]-s[y*ss-1])<=8;
    if(top)for(int x=0;x<w;x++)
        potential+=s[x]>=red && abs(s[x]-s[x-ss])<=8;
    if(potential<3)return 0;

    DECLARE_ALIGNED(32,int32_t,tmp[1024]);
    DECLARE_ALIGNED(32,uint16_t,rec[2][1024]);
    int best=-1,bq=0,bdq=0,stop=end,oldmarks=0;
    int64_t bestscore=0;
    bool high_drift = false;
    int risk=0;
    // Do not remove an existing level or change DC. Permit one new AC level.
    const int limit=MIN(w*h,32);
    memcpy(tmp,dq,w*h*sizeof(*dq));
    for(int k=end;k<w*h;k++)tmp[scan[k]]=0;
    for(int j=0;j<2*limit-1;j++){
        int k=(j+1)/2,pos=scan[k],level=0,val=0;
        if(k){
            int weight=iq?iq[pos]:(1<<AOM_QM_BITS);
            int step=(ac*weight+(1<<(AOM_QM_BITS-1)))>>AOM_QM_BITS;
            level=(k>=end?0:q[pos])+((j&1)?1:-1);
            if(step<=0 || !level || abs(level)>32767)continue;
            int v=(int)(((int64_t)abs(level)*step)>>shift);
            if(!v || v>131071)continue;
            val=level<0?-v:v;
            tmp[pos]=val;
        }
        svt_aom_inv_transform_recon(tmp,CONVERT_TO_BYTEPTR((uint16_t*)p),ps,
            CONVERT_TO_BYTEPTR(rec[j!=0]),w,tx,EB_TEN_BIT,ty,PLANE_TYPE_UV,MAX(end,k+1),0);
        if(!j){
            int own=0;
            for(int a=0;a<2;a++){
                if(a?!top:!left)continue;
                for(int u=0;u<(a?w:h);u++){
                    int b=a?u:u*ss, z=a?u:u*w, o=a?u-ps:u*ps-1;
                    int src=s[b], prev=s[b-(a?ss:1)], dec=rec[0][z];
                    if(src>=red && dw_crossing(src-prev,dec-p[o])){
                        oldmarks++;
                        own+=abs(dec-src)>abs(p[o]-prev);
                    }
                }
            }
            if(oldmarks<4 || own*2<oldmarks)return 0;
            risk=dw_outgoing_risk(pcs,edge,w,h);
            continue;
        }
        tmp[pos]=k<end?dq[pos]:0;
        int gain=0,rim=0,tail=0,gone=0,invalid=0,drop=0;
        for(int y=0;y<h && !invalid;y++)for(int x=0;x<w;x++){
            int z=y*w+x, b=y*ss+x, orig=s[b], u=rec[0][z], v=rec[1][z];
            if(u==v)continue;
            int e=u-orig,g=v-orig,change=e*e-g*g;
            gain+=change;tail+=(abs(e)>=16)-(abs(g)>=16);
            if(x==w-1 || y==h-1 || (!x&&!left) || (!y&&!top))rim+=change;
            if(abs(v-u)>12){invalid=1;break;}
            for(int axis=0;axis<2;axis++){
                if(axis?y||!top:x||!left)continue;
                int po=p[y*ps+x-(axis?ps:1)],d=orig-s[b-(axis?ss:1)];
                int was=dw_crossing(d,u-po),now=dw_crossing(d,v-po);
                if(now&&!was){invalid=1;break;}
                if(abs(d)<=8)drop+=abs(u-po-d)-abs(v-po-d);
                if(orig>=red)gone+=was-now;
            }
        }
        if(invalid || gain<=0 || rim<0 || tail<0 || drop<=0 || gone<3)continue;
        // Forbid a new sharp sample pair anywhere inside the transform.
        for(int y=0;y<h && !invalid;y++)for(int x=0;x<w;x++){
            int z=y*w+x,b=y*ss+x;
            for(int a=0;a<2;a++){
                if(a?!y:!x)continue;
                int o=z-(a?w:1),d=s[b]-s[b-(a?ss:1)];
                if(dw_crossing(d,rec[1][z]-rec[1][o])&&!dw_crossing(d,rec[0][z]-rec[0][o])){
                    invalid=1;break;
                }
            }
        }
        int64_t score=gone*32768LL+drop*32LL+gain+rim-8*MAX(0,k-end);
        if(!invalid && risk){
            int cost=dw_edge_cost(pcs,edge,rec[0],rec[1],w,h);
            // Retain the unmodified transform if no candidate has a positive balance.
            const int weight=1024;
            score-=(int64_t)weight*risk*cost/256;
        }
        if(!invalid && score>bestscore){
            high_drift = dw_high_edge_drift(pcs, edge, rec[0], rec[1], w, h, gain);
            bestscore=score;best=pos;bq=level;bdq=val;stop=MAX(end,k+1);
        }
    }
    if (best < 0 || dw_relay_veto(pcs, edge, high_drift))
        return 0;
    for(int k=end;k<stop;k++)q[scan[k]]=dq[scan[k]]=0;
    q[best]=bq;dq[best]=bdq;*last=(uint16_t)stop;
    return 1;
}

uint8_t svt_aom_quantize_inv_quantize(PictureControlSet* pcs, ModeDecisionContext* ctx, int32_t* coeff,
                                      int32_t* quant_coeff, int32_t* recon_coeff, uint32_t qindex,
                                      int32_t segmentation_qp_offset, TxSize txsize, uint16_t* eob,
                                      uint32_t component_type, uint32_t bit_depth, TxType tx_type,
                                      int16_t txb_skip_context, int16_t dc_sign_context, PredictionMode pred_mode,
                                      uint32_t lambda, bool is_encode_pass) {
    return svt_aom_quantize_inv_quantize_with_boundary(
        pcs, ctx, coeff, quant_coeff, recon_coeff, qindex, segmentation_qp_offset, txsize, eob,
        component_type, bit_depth, tx_type, txb_skip_context, dc_sign_context, pred_mode, lambda,
        is_encode_pass, NULL);
}

uint8_t svt_aom_quantize_inv_quantize_with_boundary(PictureControlSet* pcs, ModeDecisionContext* ctx, int32_t* coeff,
                                      int32_t* quant_coeff, int32_t* recon_coeff, uint32_t qindex,
                                      int32_t segmentation_qp_offset, TxSize txsize, uint16_t* eob,
                                      uint32_t component_type, uint32_t bit_depth, TxType tx_type,
                                      int16_t txb_skip_context, int16_t dc_sign_context, PredictionMode pred_mode,
                                      uint32_t lambda, bool is_encode_pass, const DwVBoundary *edge) {
    // the last RDOQ result becomes the previous one, unless this call rewrites its coefficients
    ctx->rdoq_rate_prev_qcoeff = ctx->rdoq_rate_qcoeff == (const TranLow*)quant_coeff ? NULL : ctx->rdoq_rate_qcoeff;
    ctx->rdoq_rate_prev        = ctx->rdoq_rate;
    ctx->rdoq_rate_prev_key    = ctx->rdoq_rate_key;
    ctx->rdoq_rate_prev_eob    = ctx->rdoq_rate_eob;
    ctx->rdoq_rate_qcoeff      = NULL;

    SequenceControlSet* scs     = pcs->scs;
    EncodeContext*      enc_ctx = scs->enc_ctx;
    int32_t             plane   = component_type == COMPONENT_LUMA ? PLANE_Y
                                                                   : (component_type == COMPONENT_CHROMA_CB ? PLANE_U : PLANE_V);

    int32_t qmatrix_level = (IS_2D_TRANSFORM(tx_type) && pcs->ppcs->frm_hdr.quantization_params.using_qmatrix)
        ? pcs->ppcs->frm_hdr.quantization_params.qm[plane]
        : NUM_QM_LEVELS - 1;

    TxSize          adjusted_tx_size = aom_av1_get_adjusted_tx_size(txsize);
    MacroblockPlane candidate_plane;
    const QmVal*    q_matrix  = pcs->ppcs->gqmatrix[qmatrix_level][plane][adjusted_tx_size];
    const QmVal*    iq_matrix = pcs->ppcs->giqmatrix[qmatrix_level][plane][adjusted_tx_size];
    int32_t         q_index   = pcs->ppcs->frm_hdr.delta_q_params.delta_q_present
        ? qindex
        : pcs->ppcs->frm_hdr.quantization_params.base_q_idx;
    if (segmentation_qp_offset != 0) {
        q_index = CLIP3(0, 255, q_index + segmentation_qp_offset);
    }
    // The tables hold row q for qindex q with no qindex offsets (initial_rc_process.c). The decoder dequantizes the DC
    // coefficient at qindex + delta_q_dc and the AC ones at qindex + delta_q_ac (0 for luma); when the two differ, the
    // DC entries come from their own row.
    const QuantizationParams* qparams = &pcs->ppcs->frm_hdr.quantization_params;
    const int32_t             q_dc    = CLIP3(0, 255, q_index + qparams->delta_q_dc[plane]);
    const int32_t             q_ac    = CLIP3(0, 255, q_index + qparams->delta_q_ac[plane]);
    DECLARE_ALIGNED(16, int16_t, dc_rows[7][8]);
    set_quant_rows(&candidate_plane, enc_ctx, bit_depth, plane, q_ac);
    if (q_dc != q_ac) {
        MacroblockPlane dc_plane;
        set_quant_rows(&dc_plane, enc_ctx, bit_depth, plane, q_dc);
        merge_dc_rows(&candidate_plane, &dc_plane, dc_rows);
    }

    const ScanOrder* const scan_order = get_scan_order(txsize, tx_type);

    const int32_t n_coeffs = av1_get_max_eob(txsize);

    QuantParam qparam;

    qparam.log_scale = av1_get_tx_scale_tab[txsize];
    qparam.tx_size   = txsize;
    qparam.qmatrix   = q_matrix;
    qparam.iqmatrix  = iq_matrix;

    bool is_inter = (pred_mode >= NEARESTMV);
    bool perform_rdoq;

    // If rdoq_level is specified in the command line instruction, set perform_rdoq accordingly. RDOQ is off on lossless
    // frames (set_rdoq_controls()).
    perform_rdoq = (ctx->mds_do_rdoq || is_encode_pass) && ctx->rdoq_ctrls.enabled;
    if (!is_encode_pass) {
        if ((ctx->rdoq_ctrls.dct_dct_only && tx_type != DCT_DCT) ||
            (ctx->rdoq_ctrls.skip_uv && component_type != COMPONENT_LUMA)) {
            perform_rdoq = 0;
        }
    }
    // RDOQ normally starts from fp levels; with inter_quant_b, inter blocks start from deadzone (quantize_b) levels
    // and RDOQ still runs on them, so perform_rdoq stays set
    const bool rdoq_on_b_levels = perform_rdoq && ctx->rdoq_ctrls.inter_quant_b && is_inter;
    if (perform_rdoq && !rdoq_on_b_levels) {
#if CONFIG_ENABLE_HIGH_BIT_DEPTH
        if ((bit_depth > EB_EIGHT_BIT) || (is_encode_pass && SVT_EFFECTIVE_IS_16BIT_PIPELINE(scs->is_16bit_pipeline))) {
            svt_av1_highbd_quantize_fp_facade((TranLow*)coeff,
                                              n_coeffs,
                                              &candidate_plane,
                                              quant_coeff,
                                              (TranLow*)recon_coeff,
                                              eob,
                                              scan_order,
                                              &qparam);
        } else
#endif
        {
            svt_av1_quantize_fp_facade((TranLow*)coeff,
                                       n_coeffs,
                                       &candidate_plane,
                                       quant_coeff,
                                       (TranLow*)recon_coeff,
                                       eob,
                                       scan_order,
                                       &qparam);
        }
    } else {
#if CONFIG_ENABLE_HIGH_BIT_DEPTH
        if ((bit_depth > EB_EIGHT_BIT) || (is_encode_pass && SVT_EFFECTIVE_IS_16BIT_PIPELINE(scs->is_16bit_pipeline))) {
            svt_av1_highbd_quantize_b_facade((TranLow*)coeff,
                                             n_coeffs,
                                             &candidate_plane,
                                             quant_coeff,
                                             (TranLow*)recon_coeff,
                                             eob,
                                             scan_order,
                                             &qparam);
        } else
#endif
        {
            av1_quantize_b_facade_ii((TranLow*)coeff,
                                     n_coeffs,
                                     &candidate_plane,
                                     quant_coeff,
                                     (TranLow*)recon_coeff,
                                     eob,
                                     scan_order,
                                     &qparam);
        }
    }
    if (perform_rdoq && *eob != 0) {
        int width  = tx_size_wide[txsize];
        int height = tx_size_high[txsize];
        // eob_perc >= th  <=>  eob*100 >= th*(w*h) for positive integers; avoids a per-TU divide.
        const int eob_scaled = (*eob) * 100;
        const int wh         = width * height;
        if (eob_scaled >= ctx->rdoq_ctrls.eob_th * wh) {
            perform_rdoq = 0;
        }
        if (perform_rdoq && (eob_scaled >= ctx->rdoq_ctrls.eob_fast_th * wh)) {
            svt_fast_optimize_b(
                (TranLow*)coeff, &candidate_plane, quant_coeff, (TranLow*)recon_coeff, eob, txsize, tx_type);
        }
        // RDOQ dropped: replace fp levels with quantize_b levels (already in place when rdoq_on_b_levels)
        if (perform_rdoq == 0 && !rdoq_on_b_levels) {
#if CONFIG_ENABLE_HIGH_BIT_DEPTH
            if ((bit_depth > EB_EIGHT_BIT) ||
                (is_encode_pass && SVT_EFFECTIVE_IS_16BIT_PIPELINE(scs->is_16bit_pipeline))) {
                svt_av1_highbd_quantize_b_facade((TranLow*)coeff,
                                                 n_coeffs,
                                                 &candidate_plane,
                                                 quant_coeff,
                                                 (TranLow*)recon_coeff,
                                                 eob,
                                                 scan_order,
                                                 &qparam);
            } else
#endif
            {
                av1_quantize_b_facade_ii((TranLow*)coeff,
                                         n_coeffs,
                                         &candidate_plane,
                                         quant_coeff,
                                         (TranLow*)recon_coeff,
                                         eob,
                                         scan_order,
                                         &qparam);
            }
        }
    }
    if (perform_rdoq && *eob != 0) {
        // Perform rdoq
        svt_av1_optimize_b(pcs,
                           ctx,
                           txb_skip_context,
                           dc_sign_context,
                           (TranLow*)coeff,
                           &candidate_plane,
                           quant_coeff,
                           (TranLow*)recon_coeff,
                           eob,
                           &qparam,
                           txsize,
                           tx_type,
                           is_inter,
                           scs->vq_ctrls.sharpness_ctrls.rdoq,
                           pcs->ppcs->frm_hdr.delta_q_params.delta_q_present,
                           pcs->ppcs->picture_qp,
                           lambda,
                           (component_type == COMPONENT_LUMA) ? 0 : 1);
    }

    // Apply coefficient shaving for luma after all quantization/RDOQ is complete.
    // This catches all luma quantize paths (light PD1, regular TX, encode pass)
    // in a single place.
    if (component_type == COMPONENT_LUMA && ctx->coeff_shaving_ctrls.enabled && *eob > 1) {
        *eob = shave_coeff(quant_coeff, recon_coeff, coeff, *eob, txsize, tx_type, lambda, &ctx->coeff_shaving_ctrls);
        ctx->rdoq_rate_qcoeff = NULL;
    }

    if (edge && is_encode_pass && is_inter && plane == PLANE_V && q_index > 0 && !pcs->ppcs->is_ref &&
        dw_live_try(pcs, edge, txsize, tx_type, eob, scan_order->scan, quant_coeff, recon_coeff, iq_matrix,
                    candidate_plane.dequant_qtx[1], qparam.log_scale)) {
        // The cached rate belongs to the original coefficient vector.
        ctx->rdoq_rate_qcoeff = NULL;
    }

    if (!ctx->rate_est_ctrls.update_skip_ctx_dc_sign_ctx) {
        return 0;
    }

    // Derive cul_level
    return compute_cul_level_fast(scan_order->scan, quant_coeff, n_coeffs, eob);
}

void svt_aom_inv_transform_recon_wrapper(PictureControlSet* pcs, ModeDecisionContext* ctx, uint8_t* pred_buffer,
                                         uint32_t pred_offset, uint32_t pred_stride, uint8_t* rec_buffer,
                                         uint32_t rec_offset, uint32_t rec_stride, int32_t* rec_coeff_buffer,
                                         uint32_t coeff_offset, bool hbd, TxSize txsize, TxType transform_type,
                                         PlaneType component_type, uint32_t eob) {
#if CONFIG_ENABLE_HIGH_BIT_DEPTH
    if (hbd) {
        svt_aom_inv_transform_recon(rec_coeff_buffer + coeff_offset,
                                    CONVERT_TO_BYTEPTR(((uint16_t*)pred_buffer) + pred_offset),
                                    pred_stride,
                                    CONVERT_TO_BYTEPTR(((uint16_t*)rec_buffer) + rec_offset),
                                    rec_stride,
                                    txsize,
                                    EB_TEN_BIT,
                                    transform_type,
                                    component_type,
                                    eob,
                                    svt_av1_is_lossless_segment(pcs, ctx->blk_ptr->segment_id));
    } else
#else
    (void)hbd;
#endif
    {
        svt_aom_inv_transform_recon8bit(rec_coeff_buffer + coeff_offset,
                                        pred_buffer + pred_offset,
                                        pred_stride,
                                        rec_buffer + rec_offset,
                                        rec_stride,
                                        txsize,
                                        transform_type,
                                        component_type,
                                        eob,
                                        svt_av1_is_lossless_segment(pcs, ctx->blk_ptr->segment_id));
    }
}

// Computes an EOB-based approximation of chroma coefficient rate.
// Returns true if the approximation was applied; false if full estimation is required.
static bool skip_chroma_rate_est(const ModeDecisionContext* ctx, const ModeDecisionCandidateBuffer* cand_bf,
                                 COMPONENT_TYPE component_type, uint32_t tx_width_uv, uint32_t tx_height_uv,
                                 uint64_t* cb_coeff_bits, uint64_t* cr_coeff_bits) {
    // lvl=1 always uses full estimation; lvl=0 and lvl>=2 use approximation
    if (!(ctx->rate_est_ctrls.coeff_rate_est_lvl >= 2 || ctx->rate_est_ctrls.coeff_rate_est_lvl == 0)) {
        return false;
    }
    const uint64_t th = ((uint64_t)tx_width_uv * tx_height_uv) >> 6;
    if (component_type == COMPONENT_CHROMA || component_type == COMPONENT_CHROMA_CB) {
        if (cand_bf->eob.u[0] < th) {
            *cb_coeff_bits = cand_bf->eob.u[0] ? (3000 + (uint64_t)cand_bf->eob.u[0] * 500) : 0;
        } else if (ctx->rate_est_ctrls.coeff_rate_est_lvl == 0) {
            *cb_coeff_bits = cand_bf->eob.u[0] ? (1500 + (uint64_t)cand_bf->eob.u[0] * 50) : 0;
        } else {
            return false;
        }
    }
    if (component_type == COMPONENT_CHROMA || component_type == COMPONENT_CHROMA_CR) {
        if (cand_bf->eob.v[0] < th) {
            *cr_coeff_bits = cand_bf->eob.v[0] ? (3000 + (uint64_t)cand_bf->eob.v[0] * 500) : 0;
        } else if (ctx->rate_est_ctrls.coeff_rate_est_lvl == 0) {
            *cr_coeff_bits = cand_bf->eob.v[0] ? (1500 + (uint64_t)cand_bf->eob.v[0] * 50) : 0;
        } else {
            return false;
        }
    }
    return true;
}

/*
  tx path for light PD1 chroma
*/
void svt_aom_full_loop_chroma_light_pd1(PictureControlSet* pcs, ModeDecisionContext* ctx,
                                        ModeDecisionCandidateBuffer* cand_bf, EbPictureBufferDesc* input_pic,
                                        uint32_t input_cb_origin_in_index, uint32_t blk_chroma_origin_index,
                                        COMPONENT_TYPE component_type, uint32_t chroma_qindex,
                                        uint64_t cb_full_distortion[DIST_CALC_TOTAL],
                                        uint64_t cr_full_distortion[DIST_CALC_TOTAL], uint64_t* cb_coeff_bits,
                                        uint64_t* cr_coeff_bits) {
    uint32_t     full_lambda  = SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? ctx->full_lambda_md[EB_10_BIT_MD]
                                                                  : ctx->full_lambda_md[EB_8_BIT_MD];
    const TxSize tx_size_uv   = av1_get_max_uv_txsize(ctx->blk_geom->bsize, 1, 1);
    const int    tx_width_uv  = tx_size_wide[tx_size_uv];
    const int    tx_height_uv = tx_size_high[tx_size_uv];

    TxCoeffShape pf_shape = ctx->pf_ctrls.pf_shape;
    // If Cb component not detected as complex, can use TX shortcuts
    if (ctx->use_tx_shortcuts_mds3 &&
        (ctx->chroma_complexity == COMPONENT_LUMA || ctx->chroma_complexity == COMPONENT_CHROMA_CR)) {
        pf_shape = N4_SHAPE;
    } else {
        uint8_t use_pfn4_cond = 0;
        if (ctx->lpd1_tx_ctrls.use_uv_shortcuts_on_y_coeffs &&
            (ctx->chroma_complexity == COMPONENT_LUMA || ctx->chroma_complexity == COMPONENT_CHROMA_CR)) {
            const uint16_t th = ((tx_width_uv >> 4) * (tx_height_uv >> 4));
            use_pfn4_cond     = (cand_bf->cnt_nz_coeff < th) || !cand_bf->block_has_coeff ? 1 : 0;
        }
        if (use_pfn4_cond) {
            pf_shape = N4_SHAPE;
        }
    }
    assert(tx_size_uv < TX_SIZES_ALL);
    const int32_t chroma_shift = (MAX_TX_SCALE - av1_get_tx_scale_tab[tx_size_uv]) * 2;
    uint32_t      bwidth       = tx_width_uv;
    uint32_t      bheight      = tx_height_uv;
    if (pf_shape) {
        bwidth  = MAX((bwidth >> pf_shape), 4);
        bheight = (bheight >> pf_shape);
    }
    if (component_type == COMPONENT_CHROMA || component_type == COMPONENT_CHROMA_CB) {
        svt_aom_residual_kernel(input_pic->u_buffer,
                                input_cb_origin_in_index,
                                input_pic->u_stride,
                                cand_bf->pred->u_buffer,
                                blk_chroma_origin_index,
                                cand_bf->pred->u_stride,
                                (int16_t*)cand_bf->residual->u_buffer,
                                blk_chroma_origin_index,
                                cand_bf->residual->u_stride,
                                SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                                ctx->blk_geom->bwidth_uv,
                                ctx->blk_geom->bheight_uv);

        // Cb Transform
        svt_aom_estimate_transform(pcs,
                                   ctx,
                                   &(((int16_t*)cand_bf->residual->u_buffer)[blk_chroma_origin_index]),
                                   cand_bf->residual->u_stride,
                                   &(((int32_t*)ctx->tx_coeffs->u_buffer)[0]),
                                   NOT_USED_VALUE,
                                   tx_size_uv,
                                   &ctx->three_quad_energy,
                                   SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
                                   cand_bf->cand->transform_type_uv,
                                   PLANE_TYPE_UV,
                                   pf_shape);
        cand_bf->quant_dc.u[0] = svt_aom_quantize_inv_quantize(
            pcs,
            ctx,
            &(((int32_t*)ctx->tx_coeffs->u_buffer)[0]),
            &(((int32_t*)cand_bf->quant->u_buffer)[0]),
            &(((int32_t*)cand_bf->rec_coeff->u_buffer)[0]),
            chroma_qindex,
            0,
            tx_size_uv,
            &cand_bf->eob.u[0],
            COMPONENT_CHROMA_CB,
            SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
            cand_bf->cand->transform_type_uv,
            0,
            0,
            cand_bf->cand->block_mi.mode,
            full_lambda,
            false);

        svt_aom_picture_full_distortion32_bits_single(&(((int32_t*)ctx->tx_coeffs->u_buffer)[0]),
                                                      &(((int32_t*)cand_bf->rec_coeff->u_buffer)[0]),
                                                      tx_width_uv,
                                                      bwidth,
                                                      bheight,
                                                      cb_full_distortion,
                                                      cand_bf->eob.u[0]);
        cb_full_distortion[DIST_CALC_RESIDUAL]   = RIGHT_SIGNED_SHIFT(cb_full_distortion[DIST_CALC_RESIDUAL],
                                                                      chroma_shift);
        cb_full_distortion[DIST_CALC_PREDICTION] = RIGHT_SIGNED_SHIFT(cb_full_distortion[DIST_CALC_PREDICTION],
                                                                      chroma_shift);
        cand_bf->u_has_coeff                     = (cand_bf->eob.u[0] > 0);
    }

    pf_shape = ctx->pf_ctrls.pf_shape;
    // If Cr component not detected as complex, can use TX shortcuts
    if (ctx->use_tx_shortcuts_mds3 &&
        (ctx->chroma_complexity == COMPONENT_LUMA || ctx->chroma_complexity == COMPONENT_CHROMA_CB)) {
        pf_shape = N4_SHAPE;
    } else {
        uint8_t use_pfn4_cond = 0;
        if (ctx->lpd1_tx_ctrls.use_uv_shortcuts_on_y_coeffs &&
            (ctx->chroma_complexity == COMPONENT_LUMA || ctx->chroma_complexity == COMPONENT_CHROMA_CB)) {
            const uint16_t th = ((tx_width_uv >> 4) * (tx_height_uv >> 4));
            use_pfn4_cond     = (cand_bf->cnt_nz_coeff < th) || !cand_bf->block_has_coeff ? 1 : 0;
        }
        if (use_pfn4_cond) {
            pf_shape = N4_SHAPE;
        }
    }
    bwidth  = tx_width_uv;
    bheight = tx_height_uv;
    if (pf_shape) {
        bwidth  = MAX((bwidth >> pf_shape), 4);
        bheight = (bheight >> pf_shape);
    }

    if (component_type == COMPONENT_CHROMA || component_type == COMPONENT_CHROMA_CR) {
        //Cr Residual
        svt_aom_residual_kernel(input_pic->v_buffer,
                                input_cb_origin_in_index,
                                input_pic->v_stride,
                                cand_bf->pred->v_buffer,
                                blk_chroma_origin_index,
                                cand_bf->pred->v_stride,
                                (int16_t*)cand_bf->residual->v_buffer,
                                blk_chroma_origin_index,
                                cand_bf->residual->v_stride,
                                SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                                ctx->blk_geom->bwidth_uv,
                                ctx->blk_geom->bheight_uv);
        // Cr Transform
        svt_aom_estimate_transform(pcs,
                                   ctx,
                                   &(((int16_t*)cand_bf->residual->v_buffer)[blk_chroma_origin_index]),
                                   cand_bf->residual->v_stride,
                                   &(((int32_t*)ctx->tx_coeffs->v_buffer)[0]),
                                   NOT_USED_VALUE,
                                   tx_size_uv,
                                   &ctx->three_quad_energy,
                                   SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
                                   cand_bf->cand->transform_type_uv,
                                   PLANE_TYPE_UV,
                                   pf_shape);
        cand_bf->quant_dc.v[0] = svt_aom_quantize_inv_quantize(
            pcs,
            ctx,
            &(((int32_t*)ctx->tx_coeffs->v_buffer)[0]),
            &(((int32_t*)cand_bf->quant->v_buffer)[0]),
            &(((int32_t*)cand_bf->rec_coeff->v_buffer)[0]),
            chroma_qindex,
            0,
            tx_size_uv,
            &cand_bf->eob.v[0],
            COMPONENT_CHROMA_CR,
            SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
            cand_bf->cand->transform_type_uv,
            0,
            0,
            cand_bf->cand->block_mi.mode,
            full_lambda,
            false);

        svt_aom_picture_full_distortion32_bits_single(&(((int32_t*)ctx->tx_coeffs->v_buffer)[0]),
                                                      &(((int32_t*)cand_bf->rec_coeff->v_buffer)[0]),
                                                      tx_width_uv,
                                                      bwidth,
                                                      bheight,
                                                      cr_full_distortion,
                                                      cand_bf->eob.v[0]);

        cr_full_distortion[DIST_CALC_RESIDUAL]   = RIGHT_SIGNED_SHIFT(cr_full_distortion[DIST_CALC_RESIDUAL],
                                                                      chroma_shift);
        cr_full_distortion[DIST_CALC_PREDICTION] = RIGHT_SIGNED_SHIFT(cr_full_distortion[DIST_CALC_PREDICTION],
                                                                      chroma_shift);
        cand_bf->v_has_coeff                     = (cand_bf->eob.v[0] > 0);
    }

    //CHROMA-ONLY
    if (!skip_chroma_rate_est(ctx, cand_bf, component_type, tx_width_uv, tx_height_uv, cb_coeff_bits, cr_coeff_bits)) {
        svt_aom_txb_estimate_coeff_bits(ctx,
                                        0,
                                        NULL,
                                        pcs,
                                        cand_bf,
                                        NOT_USED_VALUE,
                                        0,
                                        cand_bf->quant,
                                        NOT_USED_VALUE,
                                        cand_bf->eob.u[0],
                                        cand_bf->eob.v[0],
                                        NOT_USED_VALUE,
                                        cb_coeff_bits,
                                        cr_coeff_bits,
                                        NOT_USED_VALUE,
                                        tx_size_uv,
                                        NOT_USED_VALUE,
                                        cand_bf->cand->transform_type_uv,
                                        component_type);
    }
}

/****************************************
 ************  Full loop ****************
****************************************/
void svt_aom_full_loop_uv(PictureControlSet* pcs, ModeDecisionContext* ctx, ModeDecisionCandidateBuffer* cand_bf,
                          EbPictureBufferDesc* input_pic, COMPONENT_TYPE component_type, uint32_t chroma_qindex,
                          uint64_t cb_full_distortion[DIST_TOTAL][DIST_CALC_TOTAL],
                          uint64_t cr_full_distortion[DIST_TOTAL][DIST_CALC_TOTAL], uint64_t* cb_coeff_bits,
                          uint64_t* cr_coeff_bits, bool is_full_loop) {
    EbSpatialFullDistType spatial_full_dist_type_fun = SVT_EFFECTIVE_HBD_MD(ctx->hbd_md)
        ? svt_full_distortion_kernel16_bits
        : svt_spatial_full_distortion_kernel;
    EB_ALIGN(16) uint64_t txb_full_distortion[DIST_TOTAL][3][DIST_CALC_TOTAL];
    const SsimLevel       ssim_level = ctx->tune_ssim_level;
    if (ssim_level > SSIM_LVL_0) {
        assert(ctx->pd_pass == PD_PASS_1);
        assert(ctx->md_stage == MD_STAGE_3);
    }
    cand_bf->u_has_coeff = 0;
    cand_bf->v_has_coeff = 0;
    int16_t* chroma_residual_ptr;
    uint32_t full_lambda = SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? ctx->full_lambda_md[EB_10_BIT_MD]
                                                             : ctx->full_lambda_md[EB_8_BIT_MD];

    ctx->three_quad_energy = 0;

    const double effective_ac_bias = get_effective_ac_bias(
        pcs->scs->static_config.ac_bias, pcs->slice_type == I_SLICE, pcs->temporal_layer_index);
    const uint8_t tx_depth     = cand_bf->cand->block_mi.tx_depth;
    const TxSize  tx_size      = av1_get_tx_size(ctx->blk_geom->bsize, tx_depth, PLANE_TYPE_Y);
    const TxSize  tx_size_uv   = av1_get_max_uv_txsize(ctx->blk_geom->bsize, 1, 1);
    const int     tx_width_uv  = tx_size_wide[tx_size_uv];
    const int     tx_height_uv = tx_size_high[tx_size_uv];
    const bool is_inter = (is_inter_mode(cand_bf->cand->block_mi.mode) || cand_bf->cand->block_mi.use_intrabc) ? true
                                                                                                               : false;
    const int  tu_count = tx_depth ? 1 : tx_blocks_per_depth[ctx->blk_geom->bsize][tx_depth]; //NM: 128x128 exeption
    uint32_t   txb_1d_offset = 0;

    int txb_itr = 0;
    do {
        const uint32_t txb_origin_x        = tx_org[ctx->blk_geom->bsize][is_inter][tx_depth][txb_itr].x;
        const uint32_t txb_origin_y        = tx_org[ctx->blk_geom->bsize][is_inter][tx_depth][txb_itr].y;
        int32_t        cropped_tx_width_uv = MIN(
            (uint32_t)tx_width_uv, (pcs->ppcs->aligned_width >> 1) - ((ROUND_UV(ctx->blk_org_x + txb_origin_x)) >> 1));
        int32_t cropped_tx_height_uv = MIN(
            (uint32_t)tx_height_uv,
            (pcs->ppcs->aligned_height >> 1) - ((ROUND_UV(ctx->blk_org_y + txb_origin_y)) >> 1));
        uint32_t tu_cb_origin_index = (ROUND_UV(txb_origin_x) +
                                       (ROUND_UV(txb_origin_y) * cand_bf->residual->u_stride)) >>
            1;
        uint32_t tu_cr_origin_index = (ROUND_UV(txb_origin_x) +
                                       (ROUND_UV(txb_origin_y) * cand_bf->residual->v_stride)) >>
            1;
        TxCoeffShape pf_shape = ctx->pf_ctrls.pf_shape;
        if (ctx->md_stage == MD_STAGE_3 && ctx->use_tx_shortcuts_mds3 && ctx->chroma_complexity == COMPONENT_LUMA) {
            pf_shape = N4_SHAPE;
        }
        // for chroma path, use luma coeff info to make shortcut decisions (available even if MDS1 is skipped)
        else if (ctx->tx_shortcut_ctrls.apply_pf_on_coeffs && ctx->md_stage == MD_STAGE_3 &&
                 ctx->chroma_complexity == COMPONENT_LUMA) {
            uint8_t use_pfn4_cond = 0;

            const uint16_t th = (tx_width_uv >> 4) * (tx_height_uv >> 4);
            use_pfn4_cond     = (cand_bf->cnt_nz_coeff < th) || !cand_bf->block_has_coeff ? 1 : 0;

            if (use_pfn4_cond) {
                pf_shape = N4_SHAPE;
            }
        }
        //    This function replaces the previous Intra Chroma mode if the LM fast
        //    cost is better.
        //    *Note - this might require that we have inv transform in the loop
        if (component_type == COMPONENT_CHROMA_CB || component_type == COMPONENT_CHROMA ||
            component_type == COMPONENT_ALL) {
            ctx->cb_txb_skip_context = 0;
            ctx->cb_dc_sign_context  = 0;
            if (ctx->rate_est_ctrls.update_skip_ctx_dc_sign_ctx) {
                svt_aom_get_block_txb_ctx(pcs,
                                          ctx,
                                          1,
                                          ctx->cb_dc_sign_level_coeff_na,
                                          ROUND_UV(ctx->blk_org_x + txb_origin_x) >> 1,
                                          ROUND_UV(ctx->blk_org_y + txb_origin_y) >> 1,
                                          ctx->blk_geom->bsize_uv,
                                          tx_size_uv,
                                          &ctx->cb_txb_skip_context,
                                          &ctx->cb_dc_sign_context);
            }
            // Configure the Chroma Residual Ptr

            chroma_residual_ptr = &(((int16_t*)cand_bf->residual->u_buffer)[tu_cb_origin_index]);

            // Cb Transform
            svt_aom_estimate_transform(pcs,
                                       ctx,
                                       chroma_residual_ptr,
                                       cand_bf->residual->u_stride,
                                       &(((int32_t*)ctx->tx_coeffs->u_buffer)[txb_1d_offset]),
                                       NOT_USED_VALUE,
                                       tx_size_uv,
                                       &ctx->three_quad_energy,
                                       SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
                                       cand_bf->cand->transform_type_uv,
                                       PLANE_TYPE_UV,
                                       pf_shape);

            int32_t seg_qp               = pcs->ppcs->frm_hdr.segmentation_params.segmentation_enabled
                ? pcs->ppcs->frm_hdr.segmentation_params.feature_data[ctx->blk_ptr->segment_id][SEG_LVL_ALT_Q]
                : 0;
            cand_bf->quant_dc.u[txb_itr] = svt_aom_quantize_inv_quantize(
                pcs,
                ctx,
                &(((int32_t*)ctx->tx_coeffs->u_buffer)[txb_1d_offset]),
                &(((int32_t*)cand_bf->quant->u_buffer)[txb_1d_offset]),
                &(((int32_t*)cand_bf->rec_coeff->u_buffer)[txb_1d_offset]),
                chroma_qindex,
                seg_qp,
                tx_size_uv,
                &cand_bf->eob.u[txb_itr],
                COMPONENT_CHROMA_CB,
                SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
                cand_bf->cand->transform_type_uv,
                ctx->cb_txb_skip_context,
                ctx->cb_dc_sign_context,
                cand_bf->cand->block_mi.mode,
                full_lambda,
                false);

            if (is_full_loop && ctx->mds_do_spatial_sse) {
                uint32_t cb_has_coeff = cand_bf->eob.u[txb_itr] > 0;

                if (cb_has_coeff) {
                    svt_aom_inv_transform_recon_wrapper(pcs,
                                                        ctx,
                                                        cand_bf->pred->u_buffer,
                                                        tu_cb_origin_index,
                                                        cand_bf->pred->u_stride,
                                                        cand_bf->recon->u_buffer,
                                                        tu_cb_origin_index,
                                                        cand_bf->recon->u_stride,
                                                        (int32_t*)cand_bf->rec_coeff->u_buffer,
                                                        txb_1d_offset,
                                                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                                                        tx_size_uv,
                                                        cand_bf->cand->transform_type_uv,
                                                        PLANE_TYPE_UV,
                                                        (uint32_t)cand_bf->eob.u[txb_itr]);
                } else {
                    svt_av1_picture_copy_cb(cand_bf->pred,
                                            tu_cb_origin_index,
                                            cand_bf->recon,
                                            tu_cb_origin_index,
                                            tx_width_uv,
                                            tx_height_uv,
                                            SVT_EFFECTIVE_HBD_MD(ctx->hbd_md));
                }

                const uint32_t input_chroma_txb_origin_index = ((ROUND_UV(ctx->blk_org_x + txb_origin_x)) >> 1) +
                    ((ROUND_UV(ctx->blk_org_y + txb_origin_y)) >> 1) * input_pic->u_stride;
                const int32_t txb_uv_origin_index = (ROUND_UV(txb_origin_x) +
                                                     (ROUND_UV(txb_origin_y) * cand_bf->quant->u_stride)) >>
                    1;

                if (ssim_level == SSIM_LVL_1 || ssim_level == SSIM_LVL_3) {
                    txb_full_distortion[DIST_SSIM][1][DIST_CALC_PREDICTION] = svt_spatial_full_distortion_ssim_kernel(
                        input_pic->u_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->u_stride,
                        cand_bf->pred->u_buffer,
                        txb_uv_origin_index,
                        cand_bf->pred->u_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);

                    txb_full_distortion[DIST_SSIM][1][DIST_CALC_RESIDUAL] = svt_spatial_full_distortion_ssim_kernel(
                        input_pic->u_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->u_stride,
                        cand_bf->recon->u_buffer,
                        txb_uv_origin_index,
                        cand_bf->recon->u_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);

                    txb_full_distortion[DIST_SSIM][1][DIST_CALC_PREDICTION] <<= 4;
                    txb_full_distortion[DIST_SSIM][1][DIST_CALC_RESIDUAL] <<= 4;
                }
                txb_full_distortion[DIST_SSD][1][DIST_CALC_PREDICTION] = spatial_full_dist_type_fun(
                    input_pic->u_buffer,
                    input_chroma_txb_origin_index,
                    input_pic->u_stride,
                    cand_bf->pred->u_buffer,
                    txb_uv_origin_index,
                    cand_bf->pred->u_stride,
                    cropped_tx_width_uv,
                    cropped_tx_height_uv);
                if (effective_ac_bias) {
                    txb_full_distortion[DIST_SSD][1][DIST_CALC_PREDICTION] += get_svt_psy_full_dist(
                        input_pic->u_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->u_stride,
                        cand_bf->pred->u_buffer,
                        txb_uv_origin_index,
                        cand_bf->pred->u_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);
                }

                txb_full_distortion[DIST_SSD][1][DIST_CALC_RESIDUAL] = spatial_full_dist_type_fun(
                    input_pic->u_buffer,
                    input_chroma_txb_origin_index,
                    input_pic->u_stride,
                    cand_bf->recon->u_buffer,
                    txb_uv_origin_index,
                    cand_bf->recon->u_stride,
                    cropped_tx_width_uv,
                    cropped_tx_height_uv);
                if (effective_ac_bias) {
                    txb_full_distortion[DIST_SSD][1][DIST_CALC_RESIDUAL] += get_svt_psy_full_dist(
                        input_pic->u_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->u_stride,
                        cand_bf->recon->u_buffer,
                        txb_uv_origin_index,
                        cand_bf->recon->u_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);
                }

                txb_full_distortion[DIST_SSD][1][DIST_CALC_PREDICTION] <<= 4;
                txb_full_distortion[DIST_SSD][1][DIST_CALC_RESIDUAL] <<= 4;
            } else {
                // *Full Distortion (SSE)
                // *Note - there are known issues with how this distortion metric is currently
                //    calculated.  The amount of scaling between the two arrays is not
                //    equivalent.
                uint32_t bwidth  = tx_width_uv;
                uint32_t bheight = tx_height_uv;
                if (pf_shape) {
                    bwidth  = MAX((bwidth >> pf_shape), 4);
                    bheight = (bheight >> pf_shape);
                }
                svt_aom_picture_full_distortion32_bits_single(
                    &(((int32_t*)ctx->tx_coeffs->u_buffer)[txb_1d_offset]),
                    &(((int32_t*)cand_bf->rec_coeff->u_buffer)[txb_1d_offset]),
                    tx_width_uv,
                    bwidth,
                    bheight,
                    txb_full_distortion[DIST_SSD][1],
                    cand_bf->eob.u[txb_itr]);

                const int32_t chroma_shift = (MAX_TX_SCALE - av1_get_tx_scale_tab[tx_size_uv]) * 2;
                txb_full_distortion[DIST_SSD][1][DIST_CALC_RESIDUAL] = RIGHT_SIGNED_SHIFT(
                    txb_full_distortion[DIST_SSD][1][DIST_CALC_RESIDUAL], chroma_shift);
                txb_full_distortion[DIST_SSD][1][DIST_CALC_PREDICTION] = RIGHT_SIGNED_SHIFT(
                    txb_full_distortion[DIST_SSD][1][DIST_CALC_PREDICTION], chroma_shift);
            }
            cand_bf->u_has_coeff |= ((cand_bf->eob.u[txb_itr] != 0) << txb_itr);
            cb_full_distortion[DIST_SSIM][DIST_CALC_RESIDUAL] += txb_full_distortion[DIST_SSIM][1][DIST_CALC_RESIDUAL];
            cb_full_distortion[DIST_SSIM][DIST_CALC_PREDICTION] +=
                txb_full_distortion[DIST_SSIM][1][DIST_CALC_PREDICTION];

            cb_full_distortion[DIST_SSD][DIST_CALC_RESIDUAL] += txb_full_distortion[DIST_SSD][1][DIST_CALC_RESIDUAL];
            cb_full_distortion[DIST_SSD][DIST_CALC_PREDICTION] +=
                txb_full_distortion[DIST_SSD][1][DIST_CALC_PREDICTION];
        }

        if (component_type == COMPONENT_CHROMA_CR || component_type == COMPONENT_CHROMA ||
            component_type == COMPONENT_ALL) {
            ctx->cr_txb_skip_context = 0;
            ctx->cr_dc_sign_context  = 0;
            if (ctx->rate_est_ctrls.update_skip_ctx_dc_sign_ctx) {
                svt_aom_get_block_txb_ctx(pcs,
                                          ctx,
                                          2,
                                          ctx->cr_dc_sign_level_coeff_na,
                                          ROUND_UV(ctx->blk_org_x + txb_origin_x) >> 1,
                                          ROUND_UV(ctx->blk_org_y + txb_origin_y) >> 1,
                                          ctx->blk_geom->bsize_uv,
                                          tx_size_uv,
                                          &ctx->cr_txb_skip_context,
                                          &ctx->cr_dc_sign_context);
            }
            // Configure the Chroma Residual Ptr

            chroma_residual_ptr = &(((int16_t*)cand_bf->residual->v_buffer)[tu_cr_origin_index]);

            // Cr Transform
            svt_aom_estimate_transform(pcs,
                                       ctx,
                                       chroma_residual_ptr,
                                       cand_bf->residual->v_stride,
                                       &(((int32_t*)ctx->tx_coeffs->v_buffer)[txb_1d_offset]),
                                       NOT_USED_VALUE,
                                       tx_size_uv,
                                       &ctx->three_quad_energy,
                                       SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
                                       cand_bf->cand->transform_type_uv,
                                       PLANE_TYPE_UV,
                                       pf_shape);
            int32_t seg_qp               = pcs->ppcs->frm_hdr.segmentation_params.segmentation_enabled
                ? pcs->ppcs->frm_hdr.segmentation_params.feature_data[ctx->blk_ptr->segment_id][SEG_LVL_ALT_Q]
                : 0;
            cand_bf->quant_dc.v[txb_itr] = svt_aom_quantize_inv_quantize(
                pcs,
                ctx,
                &(((int32_t*)ctx->tx_coeffs->v_buffer)[txb_1d_offset]),
                &(((int32_t*)cand_bf->quant->v_buffer)[txb_1d_offset]),
                &(((int32_t*)cand_bf->rec_coeff->v_buffer)[txb_1d_offset]),
                chroma_qindex,
                seg_qp,
                tx_size_uv,
                &cand_bf->eob.v[txb_itr],
                COMPONENT_CHROMA_CR,
                SVT_EFFECTIVE_HBD_MD(ctx->hbd_md) ? EB_TEN_BIT : EB_EIGHT_BIT,
                cand_bf->cand->transform_type_uv,
                ctx->cr_txb_skip_context,
                ctx->cr_dc_sign_context,
                cand_bf->cand->block_mi.mode,
                full_lambda,
                false);
            if (is_full_loop && ctx->mds_do_spatial_sse) {
                uint32_t cr_has_coeff = cand_bf->eob.v[txb_itr] > 0;

                if (cr_has_coeff) {
                    svt_aom_inv_transform_recon_wrapper(pcs,
                                                        ctx,
                                                        cand_bf->pred->v_buffer,
                                                        tu_cr_origin_index,
                                                        cand_bf->pred->v_stride,
                                                        cand_bf->recon->v_buffer,
                                                        tu_cr_origin_index,
                                                        cand_bf->recon->v_stride,
                                                        (int32_t*)cand_bf->rec_coeff->v_buffer,
                                                        txb_1d_offset,
                                                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                                                        tx_size_uv,
                                                        cand_bf->cand->transform_type_uv,
                                                        PLANE_TYPE_UV,
                                                        (uint32_t)cand_bf->eob.v[txb_itr]);
                } else {
                    svt_av1_picture_copy_cr(cand_bf->pred,
                                            tu_cb_origin_index,
                                            cand_bf->recon,
                                            tu_cb_origin_index,
                                            tx_width_uv,
                                            tx_height_uv,
                                            SVT_EFFECTIVE_HBD_MD(ctx->hbd_md));
                }
                const uint32_t input_chroma_txb_origin_index = ((ROUND_UV(ctx->blk_org_x + txb_origin_x)) >> 1) +
                    ((ROUND_UV(ctx->blk_org_y + txb_origin_y)) >> 1) * input_pic->v_stride;
                const int32_t txb_uv_origin_index = (ROUND_UV(txb_origin_x) +
                                                     (ROUND_UV(txb_origin_y) * cand_bf->quant->v_stride)) >>
                    1;

                if (ssim_level == SSIM_LVL_1 || ssim_level == SSIM_LVL_3) {
                    txb_full_distortion[DIST_SSIM][2][DIST_CALC_PREDICTION] = svt_spatial_full_distortion_ssim_kernel(
                        input_pic->v_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->v_stride,
                        cand_bf->pred->v_buffer,
                        txb_uv_origin_index,
                        cand_bf->pred->v_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);

                    txb_full_distortion[DIST_SSIM][2][DIST_CALC_RESIDUAL] = svt_spatial_full_distortion_ssim_kernel(
                        input_pic->v_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->v_stride,
                        cand_bf->recon->v_buffer,
                        txb_uv_origin_index,
                        cand_bf->recon->v_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);

                    txb_full_distortion[DIST_SSIM][2][DIST_CALC_PREDICTION] <<= 4;
                    txb_full_distortion[DIST_SSIM][2][DIST_CALC_RESIDUAL] <<= 4;
                }
                txb_full_distortion[DIST_SSD][2][DIST_CALC_PREDICTION] = spatial_full_dist_type_fun(
                    input_pic->v_buffer,
                    input_chroma_txb_origin_index,
                    input_pic->v_stride,
                    cand_bf->pred->v_buffer,
                    txb_uv_origin_index,
                    cand_bf->pred->v_stride,
                    cropped_tx_width_uv,
                    cropped_tx_height_uv);
                if (effective_ac_bias) {
                    txb_full_distortion[DIST_SSD][2][DIST_CALC_PREDICTION] += get_svt_psy_full_dist(
                        input_pic->v_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->v_stride,
                        cand_bf->pred->v_buffer,
                        txb_uv_origin_index,
                        cand_bf->pred->v_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);
                }

                txb_full_distortion[DIST_SSD][2][DIST_CALC_RESIDUAL] = spatial_full_dist_type_fun(
                    input_pic->v_buffer,
                    input_chroma_txb_origin_index,
                    input_pic->v_stride,
                    cand_bf->recon->v_buffer,
                    txb_uv_origin_index,
                    cand_bf->recon->v_stride,
                    cropped_tx_width_uv,
                    cropped_tx_height_uv);
                if (effective_ac_bias) {
                    txb_full_distortion[DIST_SSD][2][DIST_CALC_RESIDUAL] += get_svt_psy_full_dist(
                        input_pic->v_buffer,
                        input_chroma_txb_origin_index,
                        input_pic->v_stride,
                        cand_bf->recon->v_buffer,
                        txb_uv_origin_index,
                        cand_bf->recon->v_stride,
                        cropped_tx_width_uv,
                        cropped_tx_height_uv,
                        SVT_EFFECTIVE_HBD_MD(ctx->hbd_md),
                        effective_ac_bias);
                }

                txb_full_distortion[DIST_SSD][2][DIST_CALC_PREDICTION] <<= 4;
                txb_full_distortion[DIST_SSD][2][DIST_CALC_RESIDUAL] <<= 4;
            } else {
                // *Full Distortion (SSE)
                // *Note - there are known issues with how this distortion metric is currently
                //    calculated.  The amount of scaling between the two arrays is not
                //    equivalent.
                uint32_t bwidth  = tx_width_uv;
                uint32_t bheight = tx_height_uv;
                if (pf_shape) {
                    bwidth  = MAX((bwidth >> pf_shape), 4);
                    bheight = (bheight >> pf_shape);
                }
                svt_aom_picture_full_distortion32_bits_single(
                    &(((int32_t*)ctx->tx_coeffs->v_buffer)[txb_1d_offset]),
                    &(((int32_t*)cand_bf->rec_coeff->v_buffer)[txb_1d_offset]),
                    tx_width_uv,
                    bwidth,
                    bheight,
                    txb_full_distortion[DIST_SSD][2],
                    cand_bf->eob.v[txb_itr]);

                const int32_t chroma_shift = (MAX_TX_SCALE - av1_get_tx_scale_tab[tx_size_uv]) * 2;
                txb_full_distortion[DIST_SSD][2][DIST_CALC_RESIDUAL] = RIGHT_SIGNED_SHIFT(
                    txb_full_distortion[DIST_SSD][2][DIST_CALC_RESIDUAL], chroma_shift);
                txb_full_distortion[DIST_SSD][2][DIST_CALC_PREDICTION] = RIGHT_SIGNED_SHIFT(
                    txb_full_distortion[DIST_SSD][2][DIST_CALC_PREDICTION], chroma_shift);
            }
            cand_bf->v_has_coeff |= ((cand_bf->eob.v[txb_itr] != 0) << txb_itr);
            cr_full_distortion[DIST_SSIM][DIST_CALC_RESIDUAL] += txb_full_distortion[DIST_SSIM][2][DIST_CALC_RESIDUAL];
            cr_full_distortion[DIST_SSIM][DIST_CALC_PREDICTION] +=
                txb_full_distortion[DIST_SSIM][2][DIST_CALC_PREDICTION];

            cr_full_distortion[DIST_SSD][DIST_CALC_RESIDUAL] += txb_full_distortion[DIST_SSD][2][DIST_CALC_RESIDUAL];
            cr_full_distortion[DIST_SSD][DIST_CALC_PREDICTION] +=
                txb_full_distortion[DIST_SSD][2][DIST_CALC_PREDICTION];
        }

        const uint32_t txb_origin_index = txb_origin_x + txb_origin_y * cand_bf->quant->y_stride;

        // Reset the Bit Costs
        uint64_t y_txb_coeff_bits  = 0;
        uint64_t cb_txb_coeff_bits = 0;
        uint64_t cr_txb_coeff_bits = 0;

        if (!skip_chroma_rate_est(
                ctx, cand_bf, component_type, tx_width_uv, tx_height_uv, cb_coeff_bits, cr_coeff_bits)) {
            //CHROMA-ONLY
            svt_aom_txb_estimate_coeff_bits(ctx,
                                            0,
                                            NULL,
                                            pcs,
                                            cand_bf,
                                            txb_origin_index,
                                            txb_1d_offset,
                                            cand_bf->quant,
                                            cand_bf->eob.y[txb_itr],
                                            cand_bf->eob.u[txb_itr],
                                            cand_bf->eob.v[txb_itr],
                                            &y_txb_coeff_bits,
                                            &cb_txb_coeff_bits,
                                            &cr_txb_coeff_bits,
                                            tx_size,
                                            tx_size_uv,
                                            cand_bf->cand->transform_type[txb_itr],
                                            cand_bf->cand->transform_type_uv,
                                            component_type);

            *cb_coeff_bits += cb_txb_coeff_bits;
            *cr_coeff_bits += cr_txb_coeff_bits;
        }
        txb_1d_offset += tx_width_uv * tx_height_uv;

        ++txb_itr;
    } while (txb_itr < tu_count);
}

/*
  check if we need to do inverse transform and recon
*/
uint8_t svt_aom_do_md_recon(PictureParentControlSet* pcs, ModeDecisionContext* ctx) {
    const uint8_t encdec_bypass = ctx->bypass_encdec &&
        (ctx->pd_pass == PD_PASS_1); // if enc dec is bypassed MD has to produce the final recon
    const uint8_t need_md_rec_for_intra_pred = !ctx->skip_intra ||
        ctx->inter_intra_comp_ctrls.enabled; // for intra prediction of current frame
    const uint8_t need_md_rec_for_ref = (pcs->is_ref || pcs->scs->static_config.recon_enabled) &&
        encdec_bypass; // for inter prediction of future frame or if recon is being output
    const uint8_t need_md_rec_for_dlf_search  = pcs->dlf_ctrls.enabled; // for DLF levels
    const uint8_t need_md_rec_for_cdef_search = pcs->cdef_search_ctrls.enabled &&
        pcs->cdef_search_ctrls.qp_strength_level != CDEF_QP_STRENGTH_YUV &&
        !pcs->cdef_search_ctrls.use_reference_cdef_fs; // CDEF search levels needing the recon samples
    const uint8_t need_md_rec_for_restoration_search = pcs->enable_restoration; // any resoration search level
    const uint8_t need_md_rec_for_quality            = (pcs->compute_psnr || pcs->compute_ssim) &&
        (ctx->pd_pass == PD_PASS_1); // stat report needs recon samples for metrics
    uint8_t do_recon;
    if (need_md_rec_for_intra_pred || need_md_rec_for_ref || need_md_rec_for_dlf_search ||
        need_md_rec_for_cdef_search || need_md_rec_for_restoration_search || need_md_rec_for_quality) {
        do_recon = 1;
    } else {
        do_recon = 0;
    }

    return do_recon;
}

// Blue Correction. Score a single U AC edit with the luma and V reconstructions held fixed.
static int blue_source(int u,int v) {
    if (u < 608) return 0;
    u-=512;v-=512;
    // B exceeds R and G by 32 display levels in the source (limited Rec.709).
    return (18556*u-15748*v)*255>=32*896*10000 && (20429*u+4681*v)*255>=32*896*10000;
}
static int preview_blue_plane(const uint16_t *pred,int stride,int32_t *dq,uint16_t n,
                              TxSize tx,TxType ty,PlaneType plane,uint16_t *out){
    int w=tx_size_wide[tx],h=tx_size_high[tx];
    if(!n){
        for(int i=0;i<h;i++)memcpy(out+i*w,pred+i*stride,w*sizeof(*out));
        return 1;
    }
    return svt_aom_inv_transform_recon(dq,CONVERT_TO_BYTEPTR((uint16_t*)pred),stride,
        CONVERT_TO_BYTEPTR(out),w,tx,EB_TEN_BIT,ty,plane,n,0)==EB_ErrorNone;
}
// Fixed Y and V contribution to the green residual at each 4:2:0 site.
// Units are 1/4096 of a chroma code, approximating 896/876*dY - .187324*dU - .468124*dV.
static int green_base(const DwBlueContext *c,TxSize tx,TxType ty,int *fixed){
    DECLARE_ALIGNED(32,uint16_t,Y[4096]);
    DECLARE_ALIGNED(32,uint16_t,V[1024]);
    if(!preview_blue_plane(c->py,c->py_stride,c->dy,c->ey,c->yt,c->yy,PLANE_TYPE_Y,Y) ||
       !preview_blue_plane(c->pv,c->pv_stride,c->dv,c->ev,tx,ty,PLANE_TYPE_UV,V))return 0;
    int w=tx_size_wide[tx],h=tx_size_high[tx];
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int z=y*w+x,dy=0;
        for(int i=0;i<2;i++)for(int j=0;j<2;j++)
            dy+=Y[(2*y+i)*2*w+2*x+j]-c->sy[(2*y+i)*c->sy_stride+2*x+j];
        fixed[z]=1047*dy-1917*(V[z]-c->sv[y*c->sv_stride+x]);
    }
    return 1;
}
static int green_ok(const int *fixed,const DwVBoundary *edge,const uint16_t *old,const uint16_t *edit,int w,int h){
    int64_t gain=0;int l1=0;
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int z=y*w+x;
        if(old[z]==edit[z])continue;
        int offset=fixed[z]+767*edge->source[y*edge->ss+x];
        int a=abs(offset-767*old[z]),b=abs(offset-767*edit[z]);
        if(b>a+7196)return 0; // no individual increase above half an 8-bit green level
        l1+=a-b;
        gain+=(int64_t)(a-b)*(a+b);
    }
    return gain>=0 && l1>=0;
}

// Look for new, supported low-amplitude steps within the repaired transform.
// Require a smooth source and nearly flat shoulders in reconstruction.
static int blue_plateau(const uint16_t *s,const uint16_t *r,int ss,int rs,int st){
    int j=r[0]-r[-rs],m=abs(j),d=s[0]-s[-ss];
    if(m<3 || m>=16 || abs(d)>4 || m<abs(d)+2 ||
       abs(r[0]-r[rs])>1 || abs(r[-rs]-r[-2*rs])>1)return 0;
    int a=s[-ss],b=s[0],l=s[-3*ss],h=s[2*ss];
    if(abs(h-l)>28 || abs((a-l)-(h-b))>12 || abs(a-l)>18 || abs(h-b)>18 ||
       (j>0?h-l:l-h)<-4 || abs(2*b-s[st]-s[-st])>12 ||
       abs(2*a-s[-ss+st]-s[-ss-st])>12 || abs(s[st]-s[-st])>24 ||
       abs(s[-ss+st]-s[-ss-st])>24)return 0;
    return j>0?1:-1;
}
static int blue_steps(const uint16_t *s,int ss,const uint16_t *r,int w,int h){
    int hits=0;
    for(int a=0;a<2;a++){
        int n=a?h:w,t=a?w:h,src=a?ss:1,tan=a?1:ss,rec=a?w:1,along=a?1:w;
        for(int i=3;i<n-2;i++){
            int prev=0,run=0;
            for(int k=1;k<t-1;k++){
                int b=blue_plateau(s+i*src+k*tan,r+i*rec+k*along,src,rec,tan);
                run=b?(b==prev?run+1:1):0;
                if(run>=3)hits+=run==3?3:1;
                prev=b;
            }
        }
    }
    return hits;
}


// Only pointers into the current picture and immutable scan tables survive
// until DLF. Never retain a worker scratch buffer or a predictor here.
typedef struct DwBlueEdit {
    struct DwBlueEdit* next;
    SuperBlock*        sb;
    int32_t*           levels;
    const int16_t*     scan;
    int                block, x, y, w, h, end, stop, pos, before, level;
} DwBlueEdit;

static bool blue_intra_neighbor(const PictureControlSet* pcs, int x, int y) {
    if (x < 0 || y < 0 || 4 * x >= pcs->ppcs->frame_width || 4 * y >= pcs->ppcs->frame_height)
        return false;
    const MbModeInfo* mi = pcs->mi_grid_base[y * pcs->mi_stride + x];
    return !mi || is_intra_mode(mi->block_mi.mode);
}

static void blue_commit(PictureControlSet* pcs, const DwBlueEdit* e) {
    // Chroma samples to 4x4 luma mode-info units. Include both corners.
    const int x = e->x / 2, y = e->y / 2, w = e->w / 2, h = e->h / 2;
    for (int i = -1; i <= w; ++i)
        if (blue_intra_neighbor(pcs, x + i, y + h))
            return;
    for (int i = -1; i < h; ++i)
        if (blue_intra_neighbor(pcs, x + w, y + i))
            return;
    if (e->block >= e->sb->final_blk_cnt)
        return;
    EcBlkStruct* blk = &e->sb->final_blk_arr[e->block];
    if (blk->eob.u[0] != e->end || (e->stop == e->end && e->levels[e->pos] != e->before))
        return;
    for (int i = e->end; i < e->stop; ++i)
        e->levels[e->scan[i]] = 0;
    e->levels[e->pos] = e->level;
    blk->eob.u[0] = (uint16_t)e->stop;
}

// Called after all coding workers have finished, or during destruction.
void svt_aom_finish_blue(PictureControlSet* pcs, bool apply) {
    while (pcs->blue_pending) {
        DwBlueEdit* edit = pcs->blue_pending;
        pcs->blue_pending = edit->next;
        if (apply)
            blue_commit(pcs, edit);
        free(edit);
    }
}
static void blue_search(ModeDecisionContext *ctx,PictureControlSet *pcs, const DwVBoundary *edge, TxSize tx, TxType ty, int end, const int16_t *scan,
                       int32_t *q, const int32_t *dq, const QmVal *iq, int ac, int shift, const DwBlueContext *c) {
    const uint16_t *s=edge->source, *p=edge->pred;
    int w=tx_size_wide[tx], h=tx_size_high[tx];
    if(!s || !p || !end || w>32 || h>32 || w<8 || h<8 || end>w*h)return;
    int left=edge->left, top=edge->top, ss=edge->ss, ps=edge->ps;
    if(!left && !top)return;
    // Skip neutral chroma and natural source edges before doing inverse transforms.
    int fixed[1024],oldsteps=-1;
    if(2*(edge->x+w)>pcs->ppcs->frame_width || 2*(edge->y+h)>pcs->ppcs->frame_height ||
       pcs->ppcs->is_ref || pcs->ppcs->frm_hdr.allow_intrabc ||
       pcs->scs->static_config.recon_enabled || pcs->scs->static_config.stat_report)return;
    int potential=0;
    if(left)for(int y=0;y<h;y++)
        potential+=blue_source(s[y*ss],c->sv[y*c->sv_stride]) && abs(s[y*ss]-s[y*ss-1])<=8;
    if(top)for(int x=0;x<w;x++)
        potential+=blue_source(s[x],c->sv[x]) && abs(s[x]-s[x-ss])<=8;
    if(potential<3)return;

    DECLARE_ALIGNED(32,int32_t,tmp[1024]);
    DECLARE_ALIGNED(32,uint16_t,rec[2][1024]);
    int best=-1,bq=0,stop=end,oldmarks=0;
    int64_t bestscore=0;
    bool high_drift = false;
    int risk=0;
    // Do not remove an existing level or change DC. Permit one new AC level.
    const int limit=MIN(w*h,96);
    memcpy(tmp,dq,w*h*sizeof(*dq));
    for(int k=end;k<w*h;k++)tmp[scan[k]]=0;
    for(int j=0;j<2*limit-1;j++){
        int k=(j+1)/2,pos=scan[k],level=0,val=0;
        if(k){
            int weight=iq?iq[pos]:(1<<AOM_QM_BITS);
            int step=(ac*weight+(1<<(AOM_QM_BITS-1)))>>AOM_QM_BITS;
            level=(k>=end?0:q[pos])+((j&1)?1:-1);
            if(step<=0 || !level || abs(level)>32767)continue;
            int v=(int)(((int64_t)abs(level)*step)>>shift);
            if(!v || v>131071)continue;
            val=level<0?-v:v;
            tmp[pos]=val;
        }
        svt_aom_inv_transform_recon(tmp,CONVERT_TO_BYTEPTR((uint16_t*)p),ps,
            CONVERT_TO_BYTEPTR(rec[j!=0]),w,tx,EB_TEN_BIT,ty,PLANE_TYPE_UV,MAX(end,k+1),0);
        if(!j){
            int own=0;
            for(int a=0;a<2;a++){
                if(a?!top:!left)continue;
                for(int u=0;u<(a?w:h);u++){
                    int b=a?u:u*ss, z=a?u:u*w, o=a?u-ps:u*ps-1;
                    int src=s[b], prev=s[b-(a?ss:1)], dec=rec[0][z];
                    if(blue_source(src,c->sv[a?u:u*c->sv_stride]) && dw_crossing(src-prev,dec-p[o])){
                        oldmarks++;
                        own+=abs(dec-src)>abs(p[o]-prev);
                    }
                }
            }
            if(oldmarks<4 || own*2<oldmarks)return;
            if(!green_base(c,tx,ty,fixed))return;
            risk=dw_outgoing_risk(pcs,edge,w,h);
            continue;
        }
        tmp[pos]=k<end?dq[pos]:0;
        int gain=0,rim=0,tail=0,gone=0,invalid=0,drop=0;
        for(int y=0;y<h && !invalid;y++)for(int x=0;x<w;x++){
            int z=y*w+x, b=y*ss+x, orig=s[b], u=rec[0][z], v=rec[1][z];
            if(u==v)continue;
            int e=u-orig,g=v-orig,change=e*e-g*g;
            gain+=change;tail+=(abs(e)>=16)-(abs(g)>=16);
            if(x==w-1 || y==h-1 || (!x&&!left) || (!y&&!top))rim+=change;
            if(abs(v-u)>12){invalid=1;break;}
            for(int axis=0;axis<2;axis++){
                if(axis?y||!top:x||!left)continue;
                int po=p[y*ps+x-(axis?ps:1)],d=orig-s[b-(axis?ss:1)];
                int was=dw_crossing(d,u-po),now=dw_crossing(d,v-po);
                if(now&&!was){invalid=1;break;}
                if(abs(d)<=8)drop+=abs(u-po-d)-abs(v-po-d);
                if(blue_source(orig,c->sv[y*c->sv_stride+x]))gone+=was-now;
            }
        }
        if(invalid || gain<=0 || rim<0 || tail<0 || drop<=0 || gone<1)continue;
        // Forbid a new sharp sample pair anywhere inside the transform.
        for(int y=0;y<h && !invalid;y++)for(int x=0;x<w;x++){
            int z=y*w+x,b=y*ss+x;
            for(int a=0;a<2;a++){
                if(a?!y:!x)continue;
                int o=z-(a?w:1),d=s[b]-s[b-(a?ss:1)];
                if(dw_crossing(d,rec[1][z]-rec[1][o])&&!dw_crossing(d,rec[0][z]-rec[0][o])){
                    invalid=1;break;
                }
            }
        }
        int64_t score=gone*32768LL+drop*32LL+gain+rim-8*MAX(0,k-end);
        if(!invalid && risk){
            int cost=dw_edge_cost(pcs,edge,rec[0],rec[1],w,h);
            // Retain the unmodified transform if no candidate has a positive balance.
            const int weight=1024;
            score-=(int64_t)weight*risk*cost/256;
        }
        if(!invalid && score>0){
            if(!green_ok(fixed,edge,rec[0],rec[1],w,h))continue;
        }
        if(!invalid && score>bestscore){
            if(oldsteps<0)oldsteps=blue_steps(s,ss,rec[0],w,h);
            if(blue_steps(s,ss,rec[1],w,h)>oldsteps)continue;
            high_drift=dw_high_edge_drift(pcs,edge,rec[0],rec[1],w,h,gain);
            bestscore=score;best=pos;bq=level;stop=MAX(end,k+1);
        }
    }
    if(best>=0&&!dw_relay_veto(pcs,edge,high_drift)){
        DwBlueEdit* e = malloc(sizeof(*e));
        if (!e)
            return; // Keep the unmodified coefficient on allocation failure.
        *e = (DwBlueEdit){NULL, ctx->sb_ptr, q, scan, ctx->sb_ptr->final_blk_cnt, edge->x, edge->y,
                          w, h, end, stop, best, stop == end ? q[best] : 0, bq};
        // One short critical section per successful proposal. No shared state
        // across pictures or encoder instances. Entropy coding starts later.
        svt_block_on_mutex(pcs->entropy_coding_pic_mutex);
        e->next = pcs->blue_pending;
        pcs->blue_pending = e;
        svt_release_mutex(pcs->entropy_coding_pic_mutex);
    }
}

void svt_aom_try_blue(PictureControlSet* pcs, ModeDecisionContext* ctx, const DwVBoundary* edge,
                      const DwBlueContext* c, int qindex, int seg, TxSize tx, TxType ty, int32_t* q,
                      const int32_t* dq, uint16_t end) {
    const QuantizationParams *qp=&pcs->ppcs->frm_hdr.quantization_params;
    int idx=pcs->ppcs->frm_hdr.delta_q_params.delta_q_present?qindex:qp->base_q_idx;
    idx=CLIP3(0,255,idx+seg);
    if(idx<=0)return;
    int qm=(IS_2D_TRANSFORM(ty)&&qp->using_qmatrix)?qp->qm[PLANE_U]:NUM_QM_LEVELS-1;
    const QmVal *iq=pcs->ppcs->giqmatrix[qm][PLANE_U][aom_av1_get_adjusted_tx_size(tx)];
    MacroblockPlane plane;
    set_quant_rows(&plane,pcs->scs->enc_ctx,EB_TEN_BIT,PLANE_U,CLIP3(0,255,idx+qp->delta_q_ac[PLANE_U]));
    const ScanOrder *order=get_scan_order(tx,ty);
    blue_search(ctx,pcs,edge,tx,ty,end,order->scan,q,dq,iq,plane.dequant_qtx[1],av1_get_tx_scale_tab[tx],c);
}
