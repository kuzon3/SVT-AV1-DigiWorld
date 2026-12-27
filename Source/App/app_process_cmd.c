/*
* Copyright(c) 2019 Intel Corporation
*
* This source code is subject to the terms of the BSD 2 Clause License and
* the Alliance for Open Media Patent License 1.0. If the BSD 2 Clause License
* was not distributed with this source code in the LICENSE file, you can
* obtain it at https://www.aomedia.org/license/software-license. If the Alliance for Open
* Media Patent License 1.0 was not distributed with this source code in the
* PATENTS file, you can obtain it at https://www.aomedia.org/license/patent-license.
*/

/***************************************
 * Includes
 ***************************************/
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include "app_context.h"
#include "app_config.h"
#ifdef DW_MEDIA
#include "dw_media.h"
#endif
#include "EbSvtAv1ErrorCodes.h"
#include "EbSvtAv1Metadata.h"
#include "app_input_y4m.h"
#include "svt_time.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <sys/mman.h>
#endif

#include "app_output_ivf.h"

/***************************************
 * Macros
 ***************************************/
#define CLIP3(min_val, max_val, a) (((a) < (min_val)) ? (min_val) : (((a) > (max_val)) ? (max_val) : (a)))
#define YUV4MPEG2_IND_SIZE 9
extern volatile int32_t keep_running;

/***************************************
* Process Error Log
***************************************/
void log_error_output(FILE* error_log_file, uint32_t error_code) {
    switch (error_code) {
        // EB_ENC_AMVP_ERRORS:

    case EB_ENC_CL_ERROR2:
        fprintf(error_log_file, "Error: Unknown coding mode!\n");
        break;

    case EB_ENC_EC_ERROR2:
        fprintf(error_log_file, "Error: copy_payload: output buffer too small!\n");
        break;

    case EB_ENC_EC_ERROR29:
        fprintf(error_log_file, "Error: No more than 6 SAO types\n");
        break;

        // EB_ENC_ERRORS:
    case EB_ENC_ROB_OF_ERROR:
        fprintf(error_log_file, "Error: Recon Output Buffer Overflow!\n");
        break;

    case EB_ENC_RC_ERROR2:
        fprintf(error_log_file, "Error: RateControlProcess: No RC interval found!\n");
        break;

        // EB_ENC_PM_ERRORS:
    case EB_ENC_PM_ERROR10:
        fprintf(error_log_file, "Error: svt_aom_picture_manager_kernel: ref_entry should never be null!\n");
        break;

    case EB_ENC_PM_ERROR4:
        fprintf(error_log_file, "Error: PictureManagerProcess: Empty input queue!\n");
        break;

    case EB_ENC_PM_ERROR5:
        fprintf(error_log_file, "Error: PictureManagerProcess: Empty reference queue!\n");
        break;

    case EB_ENC_PM_ERROR6:
        fprintf(error_log_file,
                "Error: PictureManagerProcess: The capped elaspedNonIdrCount must be larger than "
                "the maximum supported delta ref poc!\n");
        break;

    case EB_ENC_PM_ERROR7:
        fprintf(error_log_file, "Error: PictureManagerProcess: Reference Picture Queue Full!\n");
        break;

    case EB_ENC_PM_ERROR8:
        fprintf(error_log_file,
                "Error: PictureManagerProcess: No reference match found - this will lead to a "
                "memory leak!\n");
        break;

    case EB_ENC_PM_ERROR9:
        fprintf(error_log_file, "Error: PictureManagerProcess: Unknown picture type!\n");

        break;
        // picture decision Errors
    case EB_ENC_PD_ERROR8:
        fprintf(error_log_file, "Error: PictureDecisionProcess: Picture Decision Reorder Queue overflow\n");
        break;

    default:
        fprintf(error_log_file, "Error: Others!\n");
        break;
    }

    return;
}

static void (*read_input)(EbConfig* app_cfg, uint8_t is_16bit, EbBufferHeaderType* header_ptr);

/* returns a RAM address from a memory mapped file  */
static void* svt_mmap(MemMapFile* h, size_t offset, size_t size) {
    if (offset + size > h->file_size) {
        return NULL;
    }

    // align our mapping to the page size
    const size_t align = offset & h->align_mask;
    offset -= align;
    size += align;
#ifdef _WIN32
    // split offset into high and low 32 bits
    const DWORD offset_high = (DWORD)(offset >> 32);
    const DWORD offset_low  = (DWORD)(offset & 0xFFFFFFFF);
    uint8_t*    base        = MapViewOfFile(h->map_handle, FILE_MAP_READ, offset_high, offset_low, size);
    if (base) {
        return base + align;
    }
#else
    uint8_t* base = mmap(NULL, size, PROT_READ, MAP_PRIVATE, h->fd, offset);
    if (base != MAP_FAILED) {
        return base + align;
    }
#endif
    return NULL;
}

/* release  memory mapped file  */
static void svt_munmap(MemMapFile* h, void* addr, int64_t size) {
    void* base = (void*)((intptr_t)addr & ~h->align_mask);
#ifdef _WIN32
    (void)size;
    UnmapViewOfFile(base);
#else
    munmap(base, size + (intptr_t)addr - (intptr_t)base);
#endif
}

/* release  memory mapped file  */
static void release_memory_mapped_file(EbConfig* app_cfg, uint8_t is_16bit, EbBufferHeaderType* header_ptr) {
    const uint32_t input_padded_width  = app_cfg->input_padded_width;
    const uint32_t input_padded_height = app_cfg->input_padded_height;
    uint64_t       luma_read_size      = (uint64_t)input_padded_width * input_padded_height << is_16bit;
    const uint8_t  color_format        = app_cfg->config.encoder_color_format;
    EbSvtIOFormat* input_ptr           = (EbSvtIOFormat*)header_ptr->p_buffer;
    svt_munmap(&app_cfg->mmap, input_ptr->luma, luma_read_size);
    svt_munmap(&app_cfg->mmap, input_ptr->cb, luma_read_size >> (3 - color_format));
    svt_munmap(&app_cfg->mmap, input_ptr->cr, luma_read_size >> (3 - color_format));
}

/**
 * Reads and extracts one qp from the qp_file
 * @param qp_file file to read a value from
 * @param qp_read_from_file boolean value to check if a value was read
 * @return long value of qp. -1 is returned if eof or eol is reached without reading anything.
 * A 0 may also be returned if a line starting with '#', '/', or '-' is found
 */
static long get_next_qp_from_qp_file(FILE* const qp_file, int* const qp_read_from_file) {
    long qp = 0;
    char line[512], *pos = line;
    // Read single line until \n
    if (!fgets(line, 512, qp_file)) {
        // eof
        return -1;
    }
    // Clear out beginning spaces
    while (isspace(*pos)) {
        ++pos;
    }
    if (!*pos) {
        // eol
        return -1;
    }
    switch (*pos) {
    case '#':
    case '/':
    case '-':
        return 0;
    }
    if (isdigit(*pos)) {
        qp = strtol(pos, NULL, 0);
    }
    if (qp > 0) {
        *qp_read_from_file = 1;
    }
    return qp;
}

static unsigned char send_qp_on_the_fly(FILE* const qp_file, bool* use_qp_file) {
    long tmp_qp            = 0;
    int  qp_read_from_file = 0;

    while (tmp_qp == 0 || (tmp_qp == -1 && qp_read_from_file)) {
        // get next qp
        tmp_qp = get_next_qp_from_qp_file(qp_file, &qp_read_from_file);
    }

    if (tmp_qp == -1) {
        *use_qp_file = false;
        fprintf(stderr, "\nWarning: QP File did not contain any valid QPs");
    }
    return (unsigned)CLIP3(0, 63, tmp_qp);
}

static void injector(uint64_t processed_frame_count, uint32_t injector_frame_rate) {
    static uint64_t start_times_seconds;
    static uint64_t start_timesu_seconds;
    static int      first_time = 0;

    if (first_time == 0) {
        first_time = 1;
        app_svt_av1_get_time(&start_times_seconds, &start_timesu_seconds);
    } else {
        uint64_t current_times_seconds, current_timesu_seconds;
        app_svt_av1_get_time(&current_times_seconds, &current_timesu_seconds);
        const double elapsed_time = app_svt_av1_compute_overall_elapsed_time(
            start_times_seconds, start_timesu_seconds, current_times_seconds, current_timesu_seconds);
        const int    buffer_frames     = 0; // How far ahead of time should we let it get
        const double injector_interval = (double)(1 << 16) / injector_frame_rate; // 1.0 / injector frame rate (in this
        // case, 1.0/encodRate)
        const double predicted_time  = (processed_frame_count - buffer_frames) * injector_interval;
        const int    milli_sec_ahead = (int)(1000 * (predicted_time - elapsed_time));
        if (milli_sec_ahead > 0) {
            app_svt_av1_sleep(milli_sec_ahead);
        }
    }
}

static bool is_forced_keyframe(const EbConfig* app_cfg, uint64_t pts) {
    if (app_cfg->forced_keyframes.frames) {
        for (size_t i = 0; i < app_cfg->forced_keyframes.count; ++i) {
            if (app_cfg->forced_keyframes.frames[i] == pts) {
                return true;
            }
            if (app_cfg->forced_keyframes.frames[i] > pts) {
                break;
            }
        }
    }
    return false;
}

bool process_skip(EbConfig* app_cfg, EbBufferHeaderType* header_ptr) {
    const bool is_16bit = app_cfg->input_bit_depth > 8;
    for (int64_t i = 0; i < app_cfg->frames_to_be_skipped; i++) {
        read_input(app_cfg, is_16bit, header_ptr);

        if (header_ptr->n_filled_len) {
            app_cfg->mmap.file_frame_it++;
            if (app_cfg->mmap.enable) {
                release_memory_mapped_file(app_cfg, is_16bit, header_ptr);
            }
        } else {
            return false;
        }
    }
    app_cfg->need_to_skip = false;
    return true;
}
#if FTR_RATE_ON_FLY_SAMPLE
// test_update_rate_info: sample test case for updating the rate info on the fly
static EbErrorType test_update_rate_info(uint64_t pic_num, EbBufferHeaderType* header_ptr) {
    SvtAv1RateInfo* data;
    int             interval = 180;
    if (pic_num == 0) {
        return EB_ErrorNone;
    } else if (pic_num % (5 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->target_bit_rate = 2000;
    } else if (pic_num % (4 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->target_bit_rate = 300;
    } else if (pic_num % (3 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->target_bit_rate = 500;
    } else if (pic_num % (2 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->target_bit_rate = 1000;
    } else if (pic_num % interval == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->target_bit_rate = 200;
    } else {
        return EB_ErrorNone;
    }
    data->target_bit_rate *= 1000;
    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));
    new_node->size           = sizeof(SvtAv1RateInfo);
    new_node->node_type      = RATE_CHANGE_EVENT;
    new_node->data           = data;
    new_node->next           = NULL;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}

// test_update_rate_info: sample test case for updating the QP on the fly
static EbErrorType test_update_qp_info(uint64_t pic_num, EbBufferHeaderType* header_ptr) {
    SvtAv1RateInfo* data;
    int             interval = 120;
    if (pic_num == 0) {
        return EB_ErrorNone;
    } else if (pic_num % (5 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->seq_qp         = 20;
        header_ptr->pic_type = EB_AV1_KEY_PICTURE;
    } else if (pic_num % (4 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->seq_qp         = 25;
        header_ptr->pic_type = EB_AV1_KEY_PICTURE;
    } else if (pic_num % (3 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->seq_qp         = 45;
        header_ptr->pic_type = EB_AV1_KEY_PICTURE;
    } else if (pic_num % (2 * interval) == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->seq_qp         = 55;
        header_ptr->pic_type = EB_AV1_KEY_PICTURE;
    } else if (pic_num % interval == 0) {
        data = (SvtAv1RateInfo*)malloc(sizeof(SvtAv1RateInfo));
        memset(data, 0, sizeof(SvtAv1RateInfo));
        data->seq_qp         = 63;
        header_ptr->pic_type = EB_AV1_KEY_PICTURE;
    } else {
        return EB_ErrorNone;
    }
    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));
    new_node->size           = sizeof(SvtAv1RateInfo);
    new_node->node_type      = RATE_CHANGE_EVENT;
    new_node->data           = data;
    new_node->next           = NULL;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}
#endif
#if FTR_PRESET_ON_FLY_SAMPLE
// test_update_preset_info: sample test case for changing the preset (enc_mode) on the fly.
// Cycles through faster presets every 'interval' frames.
// The initial enc_mode (set via --preset) is the minimum (slowest) allowed;
// PRESET_CHANGE_EVENT can only make it equal or larger (faster).
static EbErrorType test_update_preset_info(uint64_t pic_num, int8_t init_enc_mode, EbBufferHeaderType* header_ptr) {
    int    interval = 120;
    int8_t new_mode;
    if (pic_num == 0) {
        return EB_ErrorNone;
    } else if (pic_num % (4 * interval) == 0) {
        new_mode = init_enc_mode; // back to initial (slowest)
    } else if (pic_num % (3 * interval) == 0) {
        new_mode = (int8_t)CLIP3(init_enc_mode, MAX_ENC_PRESET, init_enc_mode + 3);
    } else if (pic_num % (2 * interval) == 0) {
        new_mode = (int8_t)CLIP3(init_enc_mode, MAX_ENC_PRESET, init_enc_mode + 1);
    } else if (pic_num % interval == 0) {
        new_mode = (int8_t)CLIP3(init_enc_mode, MAX_ENC_PRESET, init_enc_mode + 2);
    } else {
        return EB_ErrorNone;
    }
    SvtAv1PresetInfo* data   = (SvtAv1PresetInfo*)malloc(sizeof(SvtAv1PresetInfo));
    data->enc_mode           = new_mode;
    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));
    new_node->size           = sizeof(SvtAv1PresetInfo);
    new_node->node_type      = PRESET_CHANGE_EVENT;
    new_node->data           = data;
    new_node->next           = NULL;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}
#endif
#if FTR_FRAME_RATE_ON_FLY_SAMPLE
// test_update_frame_rate_info: sample test case for updating the rate info on the fly
static EbErrorType test_update_frame_rate_info(uint64_t pic_num, EbBufferHeaderType* header_ptr) {
    SvtAv1FrameRateInfo* data;
    int                  interval = 500;
    if (pic_num == 0) {
        return EB_ErrorNone;
    } else if (pic_num % (5 * interval) == 0) {
        data = (SvtAv1FrameRateInfo*)malloc(sizeof(SvtAv1FrameRateInfo));
        memset(data, 0, sizeof(SvtAv1FrameRateInfo));
        data->frame_rate_numerator   = 24000;
        data->frame_rate_denominator = 1000;
    } else if (pic_num % (4 * interval) == 0) {
        data = (SvtAv1FrameRateInfo*)malloc(sizeof(SvtAv1FrameRateInfo));
        memset(data, 0, sizeof(SvtAv1FrameRateInfo));
        data->frame_rate_numerator   = 30000;
        data->frame_rate_denominator = 1000;
    } else if (pic_num % (3 * interval) == 0) {
        data = (SvtAv1FrameRateInfo*)malloc(sizeof(SvtAv1FrameRateInfo));
        memset(data, 0, sizeof(SvtAv1FrameRateInfo));
        data->frame_rate_numerator   = 15000;
        data->frame_rate_denominator = 1000;
    } else if (pic_num % (2 * interval) == 0) {
        data = (SvtAv1FrameRateInfo*)malloc(sizeof(SvtAv1FrameRateInfo));
        memset(data, 0, sizeof(SvtAv1FrameRateInfo));
        data->frame_rate_numerator   = 60000;
        data->frame_rate_denominator = 1000;
    } else if (pic_num % interval == 0) {
        data = (SvtAv1FrameRateInfo*)malloc(sizeof(SvtAv1FrameRateInfo));
        memset(data, 0, sizeof(SvtAv1FrameRateInfo));
        data->frame_rate_numerator   = 30000;
        data->frame_rate_denominator = 1000;
    } else {
        return EB_ErrorNone;
    }
    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));
    new_node->size           = sizeof(SvtAv1FrameRateInfo);
    new_node->node_type      = FRAME_RATE_CHANGE_EVENT;
    new_node->data           = data;
    new_node->next           = NULL;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}
#endif
#if FTR_PER_FRAME_QUALITY_SAMPLE
// test_update_psnr_per_frame_info: sample test case for computing PSNR per frame
static EbErrorType test_update_psnr_per_frame_info(uint64_t pic_num, EbBufferHeaderType* header_ptr) {
    int interval = 10;
    if (pic_num % (1 * interval) != 0) {
        return EB_ErrorNone;
    }
    SvtAv1ComputeQualityInfo* data = (SvtAv1ComputeQualityInfo*)malloc(sizeof(SvtAv1ComputeQualityInfo));
    data->compute_psnr             = true;
    data->compute_ssim             = false;

    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));
    new_node->size           = sizeof(SvtAv1ComputeQualityInfo);
    new_node->node_type      = COMPUTE_QUALITY_EVENT;
    new_node->data           = data;
    new_node->next           = NULL;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}
#endif
#if FTR_RES_ON_FLY_SAMPLE
// test_update_rate_info: sample test case for updating the resolution on the fly
static EbErrorType test_update_input_pic_def(uint64_t pic_num, EbBufferHeaderType* header_ptr, EbConfig* app_cfg) {
    SvtAv1InputPicDef* data;
    int                interval = 60;
    if (pic_num == 0) {
        return EB_ErrorNone;
    } else if (pic_num % (5 * interval) == 0) {
        data                    = (SvtAv1InputPicDef*)malloc(sizeof(SvtAv1InputPicDef));
        data->input_luma_height = 360;
        data->input_luma_width  = 640;
        data->input_pad_bottom  = 0;
        data->input_pad_right   = 0;
        header_ptr->pic_type    = EB_AV1_KEY_PICTURE;
    } else if (pic_num % (4 * interval) == 0) {
        data                    = (SvtAv1InputPicDef*)malloc(sizeof(SvtAv1InputPicDef));
        data->input_luma_height = 720;
        data->input_luma_width  = 1280;
        data->input_pad_bottom  = 0;
        data->input_pad_right   = 0;
        header_ptr->pic_type    = EB_AV1_KEY_PICTURE;
    } else if (pic_num % (3 * interval) == 0) {
        data                    = (SvtAv1InputPicDef*)malloc(sizeof(SvtAv1InputPicDef));
        data->input_luma_height = 1080;
        data->input_luma_width  = 1920;
        data->input_pad_bottom  = 0;
        data->input_pad_right   = 0;
        header_ptr->pic_type    = EB_AV1_KEY_PICTURE;
    } else if (pic_num % (2 * interval) == 0) {
        data                    = (SvtAv1InputPicDef*)malloc(sizeof(SvtAv1InputPicDef));
        data->input_luma_height = 720;
        data->input_luma_width  = 1280;
        data->input_pad_bottom  = 0;
        data->input_pad_right   = 0;
        header_ptr->pic_type    = EB_AV1_KEY_PICTURE;
    } else if (pic_num % (1 * interval) == 0) {
        data                    = (SvtAv1InputPicDef*)malloc(sizeof(SvtAv1InputPicDef));
        data->input_luma_height = 360;
        data->input_luma_width  = 640;
        data->input_pad_bottom  = 0;
        data->input_pad_right   = 0;
        header_ptr->pic_type    = EB_AV1_KEY_PICTURE;
    } else {
        return EB_ErrorNone;
    }
    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));

    new_node->size               = sizeof(SvtAv1InputPicDef);
    new_node->node_type          = RES_CHANGE_EVENT;
    new_node->data               = data;
    new_node->next               = NULL;
    app_cfg->input_padded_width  = data->input_luma_width;
    app_cfg->input_padded_height = data->input_luma_height;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}
#endif
#if FTR_MG_SIZE_ON_FLY_SAMPLE
// test_update_mg_size_info: sample test case for updating the MG size on the fly
static EbErrorType test_update_mg_size_info(uint64_t pic_num, EbBufferHeaderType* header_ptr) {
    SvtAv1MgSizeInfo* data;
    int               interval = 20;
    if (pic_num == 0) {
        return EB_ErrorNone;
    } else if (pic_num % (6 * interval) == 0) {
        data                      = (SvtAv1MgSizeInfo*)malloc(sizeof(SvtAv1MgSizeInfo));
        data->hierarchical_levels = 2;
    } else if (pic_num % (5 * interval) == 0) {
        data                      = (SvtAv1MgSizeInfo*)malloc(sizeof(SvtAv1MgSizeInfo));
        data->hierarchical_levels = 0;
    } else if (pic_num % (4 * interval) == 0) {
        data                      = (SvtAv1MgSizeInfo*)malloc(sizeof(SvtAv1MgSizeInfo));
        data->hierarchical_levels = 1;
    } else if (pic_num % (3 * interval) == 0) {
        data                      = (SvtAv1MgSizeInfo*)malloc(sizeof(SvtAv1MgSizeInfo));
        data->hierarchical_levels = 0;
    } else if (pic_num % (2 * interval) == 0) {
        data                      = (SvtAv1MgSizeInfo*)malloc(sizeof(SvtAv1MgSizeInfo));
        data->hierarchical_levels = 2;
    } else if (pic_num % interval == 0) {
        data                      = (SvtAv1MgSizeInfo*)malloc(sizeof(SvtAv1MgSizeInfo));
        data->hierarchical_levels = 1;
    } else {
        return EB_ErrorNone;
    }
    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));
    new_node->size           = sizeof(SvtAv1MgSizeInfo);
    new_node->node_type      = MG_SIZE_CHANGE_EVENT;
    new_node->data           = data;
    new_node->next           = NULL;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}
#endif

static EbErrorType retrieve_roi_map_event(SvtAv1RoiMap* roi_map, uint64_t pic_num, EbBufferHeaderType* header_ptr) {
    if (roi_map == NULL || roi_map->evt_list == NULL) {
        return EB_ErrorNone;
    }
    SvtAv1RoiMapEvt* evt = roi_map->cur_evt != NULL ? roi_map->cur_evt->next : roi_map->evt_list;
    if (evt == NULL) {
        return EB_ErrorUndefined;
    }

    if (pic_num != evt->start_picture_number) {
        return EB_ErrorNone;
    } else {
        roi_map->cur_evt = evt;
    }

    EbPrivDataNode* new_node = (EbPrivDataNode*)malloc(sizeof(EbPrivDataNode));
    if (new_node == NULL) {
        return EB_ErrorInsufficientResources;
    }
    SvtAv1RoiMapEvt* data = evt; // shallow copy
    new_node->size        = sizeof(SvtAv1RoiMapEvt*);
    new_node->node_type   = ROI_MAP_EVENT;
    new_node->data        = data;
    new_node->next        = NULL;

    // append to tail
    if (header_ptr->p_app_private == NULL) {
        header_ptr->p_app_private = new_node;
    } else {
        EbPrivDataNode* last = header_ptr->p_app_private;
        while (last->next != NULL) {
            last = last->next;
        }
        last->next = new_node;
    }

    return EB_ErrorNone;
}

static void free_private_data_list(void* node_head) {
    while (node_head) {
        EbPrivDataNode* node = (EbPrivDataNode*)node_head;
        node_head            = node->next;
        if ((node->node_type != PRIVATE_DATA) && (node->node_type != ROI_MAP_EVENT)) {
            if (node->data) {
                free(node->data);
                node->data = NULL;
            }
        }
        free(node);
    };
}

static void img_upshift(EbSvtIOFormat* dst, const EbSvtIOFormat* src, uint32_t width, uint32_t height,
                        EbColorFormat color_format, uint32_t input_shift) {
    // Note the offset is 1 less than half.
    const uint32_t offset         = input_shift > 0 ? (1U << (input_shift - 1)) - 1 : 0;
    const uint8_t  subsampling_x  = color_format == EB_YUV444 ? 0 : 1;
    const uint8_t  subsampling_y  = (color_format == EB_YUV444 || color_format == EB_YUV422) ? 0 : 1;
    const int32_t  num_planes     = color_format == EB_YUV400 ? 1 : 3;
    const uint8_t* src_planes[3]  = {src->luma, src->cb, src->cr};
    uint8_t*       dst_planes[3]  = {dst->luma, dst->cb, dst->cr};
    const uint32_t src_strides[3] = {src->y_stride, src->cb_stride, src->cr_stride};
    const uint32_t dst_strides[3] = {dst->y_stride, dst->cb_stride, dst->cr_stride};

    for (int32_t plane = 0; plane < num_planes; ++plane) {
        if (!src_planes[plane] || !dst_planes[plane]) {
            continue;
        }
        const uint32_t plane_w = plane ? (width + subsampling_x) >> subsampling_x : width;
        const uint32_t plane_h = plane ? (height + subsampling_y) >> subsampling_y : height;
        for (uint32_t y = 0; y < plane_h; ++y) {
            const uint8_t* src_row = src_planes[plane] + (size_t)y * src_strides[plane];
            uint16_t*      dst_row = (uint16_t*)(void*)dst_planes[plane] + (size_t)y * dst_strides[plane];
            for (uint32_t x = 0; x < plane_w; ++x) {
                dst_row[x] = (uint16_t)(((uint32_t)src_row[x] << input_shift) + offset);
            }
        }
    }
}

static void img_downshift(EbSvtIOFormat* dst, const EbSvtIOFormat* src, uint32_t width, uint32_t height,
                          EbColorFormat color_format, uint32_t down_shift) {
    const uint8_t  subsampling_x  = color_format == EB_YUV444 ? 0 : 1;
    const uint8_t  subsampling_y  = (color_format == EB_YUV444 || color_format == EB_YUV422) ? 0 : 1;
    const int32_t  num_planes     = color_format == EB_YUV400 ? 1 : 3;
    const uint8_t* src_planes[3]  = {src->luma, src->cb, src->cr};
    uint8_t*       dst_planes[3]  = {dst->luma, dst->cb, dst->cr};
    const uint32_t src_strides[3] = {src->y_stride, src->cb_stride, src->cr_stride};
    const uint32_t dst_strides[3] = {dst->y_stride, dst->cb_stride, dst->cr_stride};

    for (int32_t plane = 0; plane < num_planes; ++plane) {
        if (!src_planes[plane] || !dst_planes[plane]) {
            continue;
        }
        const uint32_t plane_w = plane ? (width + subsampling_x) >> subsampling_x : width;
        const uint32_t plane_h = plane ? (height + subsampling_y) >> subsampling_y : height;
        for (uint32_t y = 0; y < plane_h; ++y) {
            const uint8_t* src_row = src_planes[plane] + (size_t)y * src_strides[plane] * sizeof(uint16_t);
            uint8_t*       dst_row = dst_planes[plane] + (size_t)y * dst_strides[plane];
            for (uint32_t x = 0; x < plane_w; ++x) {
                uint16_t sample;
                memcpy(&sample, src_row + (size_t)x * sizeof(sample), sizeof(sample));
                dst_row[x] = (uint8_t)(sample >> down_shift);
            }
        }
    }
}

static void convert_input_bit_depth(EbConfig* app_cfg, const EbSvtIOFormat* src) {
    const EbColorFormat color_format = (EbColorFormat)app_cfg->config.encoder_color_format;
    const uint32_t      width        = app_cfg->input_padded_width;
    const uint32_t      height       = app_cfg->input_padded_height;

    if (app_cfg->config.encoder_bit_depth > app_cfg->input_bit_depth) {
        img_upshift(&app_cfg->conversion_buffer,
                    src,
                    width,
                    height,
                    color_format,
                    app_cfg->config.encoder_bit_depth - app_cfg->input_bit_depth);
    } else if (app_cfg->config.encoder_bit_depth < app_cfg->input_bit_depth) {
        img_downshift(&app_cfg->conversion_buffer,
                      src,
                      width,
                      height,
                      color_format,
                      app_cfg->input_bit_depth - app_cfg->config.encoder_bit_depth);
    }
}

//************************************/
// process_input_buffer
// Reads yuv frames from file and copy
// them into the input buffer
/************************************/

// Windows x64 private study only. Video is always planar 1080p 10-bit Y4M.
// Only the reader touches input. The main thread borrows a picture until send_picture returns.
// Events and segment arrays remain immutable and live until the encoder has shut down.
#include <intrin.h>
#include <immintrin.h>
#include <process.h>
enum { RD_GOP=161, RD_SLOTS=12, RD_CELLS=510, RD_W=960, RD_H=540, RD_BYTES=1920*1080*3 };
typedef struct {
    SvtAv1RoiMapEvt event;
    uint8_t ids[RD_CELLS];
} RedRecord;
typedef struct {
    FILE *file, *dump;
    HANDLE room, ready, thread, mapping;
    const uint8_t *view[2];
    size_t align;
    size_t offset;
    uint8_t *ring;
    // Streamed input normally uses RD_SLOTS pictures. A stalled group may
    // temporarily use up to RD_GOP in flight, including the regular pool.
    uint8_t *overflow[RD_GOP];
    SRWLOCK queue_lock;
    CONDITION_VARIABLE space;
    int consumed, borrowed, peak_borrowed;
    RedRecord *records;
    struct RedGroup *groups;
    SvtAv1RoiMap map;
    int n;
    volatile LONG stop;
    uint8_t hits[RD_GOP][RD_CELLS], moves[RD_GOP][RD_CELLS];
    LARGE_INTEGER start, frequency;
    LONGLONG ticks, first;
} LiveRed;

static void rd_fail(const char *msg) {
    fprintf(stderr, "\nLive detector error: %s\n", msg);
    exit(EXIT_FAILURE);
}
// Send each immutable row to SVT as soon as the two-frame lookahead is complete.
// Rate control can be waiting for the group while the encoder holds all
// regular input slots. Let the reader finish just that group's decision.
typedef struct RedGroup {
    HANDLE event;
    LiveRed *reader;
    bool requested;
    int hold;
} RedGroup;
static int rd_decide(void *arg) {
    RedGroup *g=arg;
    LiveRed *d=g->reader;
    if(d->ring && WaitForSingleObject(g->event,20)==WAIT_TIMEOUT) {
        AcquireSRWLockExclusive(&d->queue_lock);
        g->requested=true;
        WakeConditionVariable(&d->space);
        ReleaseSRWLockExclusive(&d->queue_lock);
    }
    if (WaitForSingleObject(g->event,60000)!=WAIT_OBJECT_0) rd_fail("group decision timeout");
    return g->hold;
}
static void rd_length(const char *name,int frames,int stride) {
    FILE *fp=NULL;
    if (fopen_s(&fp,name,"rb") || !fp) rd_fail("missing static profile map");
    if (fseek(fp,0,SEEK_END) || ftell(fp)!=(long)frames*stride) rd_fail("profile length mismatch");
    fclose(fp);
}
static inline __m256i rd_load(const uint16_t *p) {
    return _mm256_loadu_si256((const __m256i*)p);
}
static inline int rd_count(__m256i mask) {
    return (int)__popcnt((unsigned)_mm256_movemask_epi8(mask))/2;
}
// The Python reference wraps the first sampled Y column to column 1918.
// Only cells with enough ridge samples ever need these luma loads.
static bool rd_smooth(const uint16_t *y,int x0,int y0,int bottom) {
    int sharp=0;
    for(int r=y0;r<bottom;++r) {
        const uint16_t *line=y+(size_t)r*2*1920;
        for(int x=x0;x<x0+32;++x)
            sharp+=abs((int)line[2*x]-(int)line[x?2*x-2:1918])>=48;
        if(sharp>=64) return false;
    }
    return true;
}
static void rd_scan(LiveRed *d,int j,const uint8_t *pic,const uint8_t *prev) {
    const uint16_t *y=(const uint16_t*)pic;
    const uint16_t *v=y+RD_W*RD_H*5;
    const uint16_t *old=prev?(const uint16_t*)prev+RD_W*RD_H*5:NULL;
    const __m256i red=_mm256_set1_epi16(639), change=_mm256_set1_epi16(39), ridge=_mm256_set1_epi16(103);
    for(int cell=0;cell<RD_CELLS;++cell) {
        int x0=cell%30*32,y0=cell/30*32,bottom=y0+32>RD_H?RD_H:y0+32;
        int bright=0,moved=0;
        for(int r=y0;r<bottom;++r) {
            const int above=(r<12?0:r-12)*RD_W;
            const int below=(r+12<RD_H?r+12:RD_H-1)*RD_W;
            for(int x=x0;x<x0+32;x+=16) {
                const int k=r*RD_W+x;
                __m256i a=rd_load(v+k);
                if(bright>=24) break;
                __m256i hot=_mm256_cmpgt_epi16(a,red);
                if(_mm256_testz_si256(hot,hot)) continue;
                if(x==0 || x==RD_W-16) {
                    for(int u=x;u<x+16;++u) {
                        int sample=v[r*RD_W+u];
                        if(sample<640) continue;
                        int l=u<12?0:u-12,rt=u+12>=RD_W?RD_W-1:u+12;
                        bright+=(2*sample-v[r*RD_W+l]-v[r*RD_W+rt]>=104 ||
                                 2*sample-v[above+u]-v[below+u]>=104);
                    }
                } else {
                    __m256i lr=_mm256_add_epi16(rd_load(v+k-12),rd_load(v+k+12));
                    __m256i tb=_mm256_add_epi16(rd_load(v+above+x),rd_load(v+below+x));
                    __m256i high=_mm256_sub_epi16(_mm256_add_epi16(a,a),_mm256_min_epi16(lr,tb));
                    bright+=rd_count(_mm256_and_si256(hot,_mm256_cmpgt_epi16(high,ridge)));
                }
            }
            if(bright>=24) break;
        }
        d->hits[j][cell]=(uint8_t)(bright>=24 && rd_smooth(y,x0,y0,bottom));
        if(old && (d->hits[j][cell] || d->hits[j-1][cell])) {
            for(int r=y0;r<bottom && moved<18;++r) {
                int k=r*RD_W+x0;
                for(int i=0;i<32;i+=16)
                    moved+=rd_count(_mm256_cmpgt_epi16(_mm256_abs_epi16(_mm256_sub_epi16(
                        rd_load(v+k+i),rd_load(old+k+i))),change));
            }
        }
        d->moves[j][cell]=(uint8_t)(moved>=18);
    }
}
// A node uses motion from j and j+1. The neighbor weight also needs node j+1,
// so finalize a row two frames after reading it. Never use a future group.
static int rd_finalize(LiveRed *d,int base,int j,int n) {
        RedRecord *rec=&d->records[base+j];
        SvtAv1RoiMapEvt *e=&rec->event;
        e->start_picture_number=(uint64_t)(base+j);
        e->b64_seg_map=rec->ids;
        e->next=base+j+1<d->n?&rec[1].event:NULL;
        int core=0,ring=0;
        for(int c=0;c<RD_CELLS;++c) {
            if(d->hits[j][c]) {rec->ids[c]=2; ++core;}
            else if((j && d->hits[j-1][c]) || (j+1<n && d->hits[j+1][c])) {rec->ids[c]=1; ++ring;}
        }
        if(core+ring>=64) {
            memset(rec->ids,0,RD_CELLS);
            core=ring=0;
        }
        // The ROI reader assigns consecutive segment IDs in descending Q offset order.
        if(ring) e->seg_qp[++e->max_seg_id]=-12;
        if(core) {
            e->seg_qp[++e->max_seg_id]=-24;
            if(!ring) for(int c=0;c<RD_CELLS;++c) rec->ids[c]>>=1;
        }

        if(d->dump) {
            fprintf(d->dump,"%d",base+j);
            for(int c=0;c<RD_CELLS;++c) {
                int q=e->seg_qp[rec->ids[c]];
                fputs(q==-24?" -24":q==-12?" -12":" 0",d->dump);
            }
            fputc('\n',d->dump);
        }
        e->live_active=(uint8_t)(core+ring>0);
        e->live_group=&d->groups[base/RD_GOP];
        e->live_decide=rd_decide;
        e->live_audit=(uint8_t)(d->dump!=NULL);
        return core+ring>0;
}
static bool rd_acquire(LiveRed *d,int i,bool decided) {
    RedGroup *g=&d->groups[i/RD_GOP];
    AcquireSRWLockExclusive(&d->queue_lock);
    while(!InterlockedCompareExchange(&d->stop,0,0)) {
        const int pending=i-d->consumed;
        if(pending<RD_SLOTS) break;
        if(!decided && g->requested && pending<RD_GOP) {
            // No regular slot can be reused until its picture has been sent.
            uint8_t *p=malloc(RD_BYTES);
            if(!p) rd_fail("temporary picture allocation");
            d->overflow[i%RD_GOP]=p;
            if(++d->borrowed>d->peak_borrowed) d->peak_borrowed=d->borrowed;
            break;
        }
        if(!SleepConditionVariableSRW(&d->space,&d->queue_lock,INFINITE,0))
            rd_fail("wait for input space");
    }
    ReleaseSRWLockExclusive(&d->queue_lock);
    return !InterlockedCompareExchange(&d->stop,0,0);
}

static void rd_release(LiveRed *d) {
    // FIFO retirement after send_picture. The scanner has already read the
    // next two pictures (or drained the group) before publishing this one.
    AcquireSRWLockExclusive(&d->queue_lock);
    uint8_t **extra=&d->overflow[d->consumed%RD_GOP];
    if(*extra) {
        free(*extra);
        *extra=NULL;
        --d->borrowed;
    }
    ++d->consumed;
    WakeConditionVariable(&d->space);
    ReleaseSRWLockExclusive(&d->queue_lock);
}

static const uint8_t *rd_pic(LiveRed *d,int i) {
    if(!d->mapping) {
        uint8_t *extra=d->overflow[i%RD_GOP];
        return extra?extra:d->ring+(size_t)(i%RD_SLOTS)*RD_BYTES;
    }
    size_t start=d->offset+(size_t)(i-i%RD_GOP)*(RD_BYTES+6);
    return d->view[(i/RD_GOP)%2]+(start%d->align)+(size_t)(i%RD_GOP)*(RD_BYTES+6)+6;
}
static bool rd_retire(LiveRed *d,int slot) {
    if(WaitForSingleObject(d->room,INFINITE)!=WAIT_OBJECT_0) rd_fail("retire group");
    if(InterlockedCompareExchange(&d->stop,0,0)) return false;
    if(!UnmapViewOfFile(d->view[slot])) rd_fail("release mapping");
    d->view[slot]=NULL;
    return true;
}
static unsigned __stdcall rd_worker(void *opaque) {
    LiveRed *d=(LiveRed*)opaque;
    for(int base=0;base<d->n;base+=RD_GOP) {
        int count=d->n-base<RD_GOP?d->n-base:RD_GOP;
        LARGE_INTEGER a,b;
        if(d->mapping) {
            int slot=(base/RD_GOP)%2;
            if(d->view[slot] && !rd_retire(d,slot)) return 0;
            size_t begin=d->offset+(size_t)base*(RD_BYTES+6);
            size_t aligned=begin-begin%d->align;
            d->view[slot]=MapViewOfFile(d->mapping,FILE_MAP_READ,(DWORD)(aligned>>32),(DWORD)aligned,
                                       begin-aligned+(size_t)count*(RD_BYTES+6));
            if(!d->view[slot]) rd_fail("map group");
        }
        int active=0,published=0;
        bool decided=false;
        for(int j=0;j<count+2;++j) {
            if(j<count) {
            if(!d->mapping && !rd_acquire(d,base+j,decided)) return 0;
            if(InterlockedCompareExchange(&d->stop,0,0)) return 0;
            int idx=base+j;
            const uint8_t *p=rd_pic(d,idx);
            if(d->mapping) {
                if(memcmp(p-6,"FRAME\n",6)) rd_fail("frame delimiter");
            } else {
#ifdef DW_MEDIA
                if (dw_input()) {
                    if (!dw_read((uint8_t *)p, NULL, NULL)) rd_fail("media decode error");
                } else
#endif
                {
                char mark[6];
                if(fread(mark,1,6,d->file)!=6 || memcmp(mark,"FRAME\n",6) ||
                   fread((void*)p,1,RD_BYTES,d->file)!=RD_BYTES) rd_fail("incomplete Y4M frame");
                }
            }
            QueryPerformanceCounter(&a);
            rd_scan(d,j,p,j?rd_pic(d,idx-1):NULL);
            } else QueryPerformanceCounter(&a);
            if(j>0 && j<=count) {
                int k=j-1;
                for(int c=0;c<RD_CELLS;++c)
                    d->hits[k][c]&=(uint8_t)(d->moves[k][c] || (j<count && d->moves[j][c]));
            }
            if(j>=2) {
                active+=rd_finalize(d,base,j-2,count);
                int done=j-1,remaining=count-done;
                // Publish as soon as no possible suffix can change the hold decision.
                bool hold=2*active>=count;
                if(!decided && (hold || 2*(active+remaining)<count)) {
                    RedGroup *g=&d->groups[base/RD_GOP];
                    g->hold=hold;
                    if(!SetEvent(g->event)) rd_fail("notify rate control");
                    decided=true;
                }
                if(!base && !published) {
                    QueryPerformanceCounter(&b);
                    d->first=b.QuadPart-d->start.QuadPart;
                }
                if(!ReleaseSemaphore(d->ready,1,NULL)) rd_fail("publish frame");
                published=done;
            }
            QueryPerformanceCounter(&b);
            d->ticks+=b.QuadPart-a.QuadPart;
        }
        if(published!=count) rd_fail("unpublished rows");
    }
    if(d->mapping) {
        int groups=(d->n+RD_GOP-1)/RD_GOP;
        for(int k=groups>1?groups-2:0;k<groups;++k)
            if(!rd_retire(d,k%2)) return 0;
    }
    return 0;
}
static bool rd_supported(const EbConfig* cfg) {
    return IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) && cfg->y4m_input &&
        cfg->input_bit_depth == 10 && cfg->config.encoder_bit_depth == 10 &&
        cfg->config.encoder_color_format == EB_YUV420 && cfg->input_padded_width == 1920 &&
        cfg->input_padded_height == 1080 && cfg->config.roi_map_block_size == 64 &&
        cfg->buffered_input == -1 && !cfg->frames_to_be_skipped &&
        cfg->frames_to_be_encoded > 0 && cfg->frames_to_be_encoded <= 1000000 &&
        !cfg->config.multiply_keyint && cfg->config.intra_period_length == RD_GOP - 1;
}

// Decide before the normal file mapping is opened. An explicit ROI source always wins.
void configure_animation_reader(EbConfig* cfg) {
    const bool animation = cfg->config.tune == SVT_AV1_TUNE_ANIMATION;
    const bool manual_half = cfg->config.tune >= 1 && cfg->config.tune < SVT_AV1_TUNE_ANIMATION &&
        cfg->config.half_chroma;
    if ((!animation && !manual_half) || cfg->live_red)
        return;
    if (cfg->roi_map_file) {
        if (animation) fprintf(stderr, "Animation: using the supplied ROI map instead of automatic Live.\n");
        return;
    }
    if (!rd_supported(cfg) || cfg->config.pred_structure != RANDOM_ACCESS ||
        cfg->config.superres_mode || cfg->config.resize_mode || cfg->config.intra_refresh_type != 2 ||
        cfg->config.aq_mode != 2) {
        fprintf(stderr, "%s: automatic Live inactive. Requires fixed closed GOP 161, random access, "
                "AQ 2, AVX2, 1920x1080 10-bit 4:2:0 input with known length (-n for pipes), "
                "64-pixel ROI, no skip, buffering, resize or superres.\n", animation ? "Animation" : "Half Chroma");
        return;
    }
    cfg->live_red = 1;
    cfg->mmap.allow = false;
    fprintf(stderr, "%s: Live enabled with Sustained detection.\n", animation ? "Animation" : "Half Chroma");
}

void rd_begin(EbConfig *cfg) {
    if (!rd_supported(cfg) || cfg->mmap.enable)
        rd_fail("requires AVX2, 1080p10 420 input, known frame count and keyint 161");
    LiveRed *d=calloc(1,sizeof(*d));
    if(!d) rd_fail("state allocation");
    cfg->live_red_state=d;
    QueryPerformanceFrequency(&d->frequency);
    QueryPerformanceCounter(&d->start);
    d->n=(int)cfg->frames_to_be_encoded;
#ifdef DW_MEDIA
    if (!dw_scan_ready())
#endif
    {
        if(cfg->config.static_background || cfg->config.shade_boost) rd_length("shade.bin",d->n,511);
        if(cfg->config.static_background>=3) rd_length("static.bin",d->n,510);
    }
    const int ng=(d->n+RD_GOP-1)/RD_GOP;
    d->groups=calloc((size_t)ng,sizeof(*d->groups));
    if(!d->groups) rd_fail("group allocation");
    for(int i=0;i<ng;++i) {
        d->groups[i].reader=d;
        d->groups[i].event=CreateEvent(NULL,TRUE,FALSE,NULL);
        if(!d->groups[i].event) rd_fail("group event");
    }
    d->file=cfg->input_file;
    d->records=calloc((size_t)d->n,sizeof(*d->records));
    if(!d->records) rd_fail("map allocation");
    d->map.evt_list=&d->records[0].event;
    d->map.evt_num=(uint32_t)d->n;
    if(cfg->live_red==2) {
        d->dump=fopen("live-map.txt","wx");
        if(!d->dump) rd_fail("use an empty audit directory");
    }
    d->ready=CreateSemaphore(NULL,0,d->n,NULL);
    bool is_disk=d->file!=stdin && !cfg->input_file_is_fifo;
    if(!d->ready) rd_fail("ready semaphore allocation");
    if(is_disk) {
        d->room=CreateSemaphore(NULL,0,2,NULL);
        if(!d->room) rd_fail("mapping semaphore allocation");
        HANDLE fh=(HANDLE)_get_osfhandle(_fileno(d->file));
        LARGE_INTEGER size;
        d->offset=(size_t)_ftelli64(d->file);
        if(!GetFileSizeEx(fh,&size) || d->offset>65536 ||
           (size_t)size.QuadPart<d->offset+(size_t)d->n*(RD_BYTES+6)) rd_fail("short Y4M");
        d->mapping=CreateFileMappingW(fh,NULL,PAGE_READONLY,0,0,NULL);
        if(!d->mapping) rd_fail("mapping failed");
        SYSTEM_INFO info;
        GetSystemInfo(&info);
        d->align=info.dwAllocationGranularity;
    } else {
        InitializeSRWLock(&d->queue_lock);
        InitializeConditionVariable(&d->space);
        d->ring=malloc((size_t)RD_SLOTS*RD_BYTES);
        if(!d->ring) rd_fail("ring allocation");
    }
    d->thread=(HANDLE)_beginthreadex(NULL,0,rd_worker,d,0,NULL);
    if(!d->thread) rd_fail("thread launch");
}
static void rd_get(EbConfig *cfg,EbBufferHeaderType *header,EbSvtIOFormat *original) {
    if(!cfg->live_red_state) rd_fail("reader not initialized");
    LiveRed *d=cfg->live_red_state;
    if(WaitForSingleObject(d->ready,INFINITE)!=WAIT_OBJECT_0) rd_fail("wait for frame");
    EbSvtIOFormat *io=(EbSvtIOFormat*)header->p_buffer;
    *original=*io;
    io->luma=(uint8_t*)rd_pic(d,(int)cfg->processed_frame_count);
    io->cb=io->luma+1920*1080*2;
    io->cr=io->cb+RD_W*RD_H*2;
    io->y_stride=1920;
    io->cb_stride=io->cr_stride=RD_W;
    header->n_filled_len=RD_BYTES;
}
void rd_finish(EbConfig *cfg) {
    LiveRed *d=cfg->live_red_state;
    if(!d) return;
    InterlockedExchange(&d->stop,1);
    if(d->ring) {
        AcquireSRWLockExclusive(&d->queue_lock);
        WakeConditionVariable(&d->space);
        ReleaseSRWLockExclusive(&d->queue_lock);
    } else ReleaseSemaphore(d->room,1,NULL);
    if(WaitForSingleObject(d->thread,5000)!=WAIT_OBJECT_0) rd_fail("reader shutdown");
    fprintf(stderr,"\nLiveRed frames=%d scan_ms=%.3f first_group_ms=%.3f\n",d->n,
            1000.0*d->ticks/d->frequency.QuadPart,1000.0*d->first/d->frequency.QuadPart);
    if(d->dump && fclose(d->dump)) rd_fail("audit write");
    for(int i=0;i<2;++i) if(d->view[i]) UnmapViewOfFile(d->view[i]);
    if(d->mapping) CloseHandle(d->mapping);
    if(d->room) CloseHandle(d->room);
    if(d->ring) {
        fprintf(stderr,"LivePool slots=%d peak_extra=%d\n",RD_SLOTS,d->peak_borrowed);
        for(int i=0;i<RD_GOP;++i) free(d->overflow[i]);
    }
    CloseHandle(d->ready);
    CloseHandle(d->thread);
    free(d->records);
    for(int i=0;i<(d->n+RD_GOP-1)/RD_GOP;++i) CloseHandle(d->groups[i].event);
    free(d->groups);
    free(d->ring);
    free(d);
    cfg->live_red_state=NULL;
}

void process_input_buffer(EncChannel* channel) {
    EbConfig*           app_cfg          = channel->app_cfg;
    uint8_t             is_16bit         = (uint8_t)(app_cfg->input_bit_depth > 8);
    EbBufferHeaderType* header_ptr       = app_cfg->input_buffer_pool;
    EbComponentType*    component_handle = app_cfg->svt_encoder_handle;

    AppExitConditionType return_value = APP_ExitConditionNone;

    const uint64_t frames_to_be_encoded = (uint64_t)app_cfg->frames_to_be_encoded;

    if (channel->exit_cond_input != APP_ExitConditionNone) {
        return;
    }
    if (app_cfg->injector) {
        injector(app_cfg->processed_frame_count, app_cfg->injector_frame_rate);
    }

    if (frames_to_be_encoded != app_cfg->processed_frame_count && app_cfg->stop_encoder == false) {
        header_ptr->p_app_private = NULL;
        header_ptr->pic_type      = EB_AV1_INVALID_PICTURE;
#if FTR_RES_ON_FLY_SAMPLE
        test_update_input_pic_def(app_cfg->processed_frame_count, header_ptr, app_cfg);
#endif
        EbSvtIOFormat rd_original = {0};
        if (app_cfg->live_red) rd_get(app_cfg, header_ptr, &rd_original);
        else read_input(app_cfg, is_16bit, header_ptr);

        if (header_ptr->n_filled_len) {
            // Update the context parameters
            app_cfg->processed_byte_count += header_ptr->n_filled_len;
            app_cfg->mmap.file_frame_it++;
            app_cfg->frames_encoded = (int32_t)(++app_cfg->processed_frame_count);

            // Configuration parameters changed on the fly
            if (app_cfg->config.use_qp_file && app_cfg->qp_file) {
                header_ptr->qp = send_qp_on_the_fly(app_cfg->qp_file, &app_cfg->config.use_qp_file);
            }

            if (keep_running == 0 && !app_cfg->stop_encoder) {
                app_cfg->stop_encoder = true;
            }
            // Fill in Buffers Header control data
            header_ptr->pts      = app_cfg->processed_frame_count - 1;
            header_ptr->pic_type = is_forced_keyframe(app_cfg, header_ptr->pts) ? EB_AV1_KEY_PICTURE
                                                                                : header_ptr->pic_type;
            header_ptr->flags    = 0;
            header_ptr->metadata = NULL;
#if FTR_KF_ON_FLY_SAMPLE
            int interval = 19;
            if (header_ptr->pts % (interval) == 0) {
                header_ptr->pic_type = EB_AV1_KEY_PICTURE;
            }
#endif
#if FTR_RATE_ON_FLY_SAMPLE
            test_update_rate_info(header_ptr->pts, header_ptr);
            //  test_update_qp_info(header_ptr->pts, header_ptr);
#endif
#if FTR_PRESET_ON_FLY_SAMPLE
            test_update_preset_info(header_ptr->pts, app_cfg->config.enc_mode, header_ptr);
#endif
#if FTR_FRAME_RATE_ON_FLY_SAMPLE
            test_update_frame_rate_info(header_ptr->pts, header_ptr);
#endif
#if FTR_PER_FRAME_QUALITY_SAMPLE
            test_update_psnr_per_frame_info(header_ptr->pts, header_ptr);
#endif
#if FTR_MG_SIZE_ON_FLY_SAMPLE
            test_update_mg_size_info(header_ptr->pts, header_ptr);
#endif
            if (app_cfg->live_red) {
                LiveRed *d = app_cfg->live_red_state;
                if (retrieve_roi_map_event(&d->map, header_ptr->pts, header_ptr) != EB_ErrorNone
                    || d->map.cur_evt != &d->records[header_ptr->pts].event)
                    rd_fail("ROI delivery");
            } else {
                retrieve_roi_map_event(app_cfg->roi_map, header_ptr->pts, header_ptr);
            }
            AomFilmGrain   grain;
            EbPrivDataNode grain_node = {FILM_GRAIN_EVENT, &grain, sizeof(grain), header_ptr->p_app_private};
            if (app_cfg->fgs_table.head) {
                lookup_film_grain_table(&app_cfg->fgs_table, header_ptr->pts, &app_cfg->config, &grain);
                header_ptr->p_app_private = &grain_node;
            }
            uint8_t* orig_buffer     = header_ptr->p_buffer;
            uint32_t orig_filled_len = header_ptr->n_filled_len;
            if (app_cfg->input_bit_depth != app_cfg->config.encoder_bit_depth) {
                convert_input_bit_depth(app_cfg, (const EbSvtIOFormat*)orig_buffer);
                header_ptr->p_buffer     = (uint8_t*)&app_cfg->conversion_buffer;
                header_ptr->n_filled_len = app_cfg->config.encoder_bit_depth > app_cfg->input_bit_depth
                    ? orig_filled_len * 2
                    : orig_filled_len / 2;
            }
            // Send the picture
            if (svt_av1_enc_send_picture(component_handle, header_ptr) != EB_ErrorNone) {
                return_value = APP_ExitConditionFinished;
            }
            if (app_cfg->live_red) {
                LiveRed *d = app_cfg->live_red_state;
                *(EbSvtIOFormat*)orig_buffer = rd_original;
                if(d->ring) rd_release(d);
                else if ((app_cfg->processed_frame_count % RD_GOP == 0 ||
                          app_cfg->processed_frame_count == (uint64_t)d->n) &&
                         !ReleaseSemaphore(d->room,1,NULL)) rd_fail("release mapping");
            }
            header_ptr->p_buffer     = orig_buffer;
            header_ptr->n_filled_len = orig_filled_len;
            // p_app_private is deep copied so it's safe to free it now
            if (app_cfg->fgs_table.head) {
                header_ptr->p_app_private = grain_node.next;
            }
            free_private_data_list(header_ptr->p_app_private);

            if (app_cfg->mmap.enable) {
                release_memory_mapped_file(app_cfg, is_16bit, header_ptr);
            }
        }
        if ((app_cfg->processed_frame_count == (uint64_t)app_cfg->frames_to_be_encoded) || app_cfg->stop_encoder) {
            header_ptr->flags = EB_BUFFERFLAG_EOS;
            svt_av1_enc_send_picture(component_handle,
                                     &(EbBufferHeaderType){
                                         .flags    = EB_BUFFERFLAG_EOS,
                                         .pic_type = EB_AV1_INVALID_PICTURE,
                                     });
            return_value = APP_ExitConditionFinished;
        }
    }

    channel->exit_cond_input = return_value;
}

#define SPEED_MEASUREMENT_INTERVAL 2000

double get_psnr(double sse, double max) {
    double psnr;
    if (sse == 0) {
        psnr = 10 * log10(max / 0.1);
    } else {
        psnr = 10 * log10(max / sse);
    }

    return psnr;
}

static void mmap_read_input_frames(EbConfig* app_cfg, uint8_t is_16bit, EbBufferHeaderType* header_ptr) {
    const uint32_t input_padded_width  = app_cfg->input_padded_width;
    const uint32_t input_padded_height = app_cfg->input_padded_height;
    EbSvtIOFormat* input_ptr           = (EbSvtIOFormat*)header_ptr->p_buffer;

    const uint8_t  color_format  = app_cfg->config.encoder_color_format;
    const uint8_t  subsampling_x = (color_format == EB_YUV444 ? 0 : 1);
    const uint8_t  subsampling_y = ((color_format == EB_YUV444 || color_format == EB_YUV422) ? 0 : 1);
    const uint32_t chroma_width  = (app_cfg->input_padded_width + subsampling_x) >> subsampling_x;
    const uint32_t chroma_height = (app_cfg->input_padded_height + subsampling_y) >> subsampling_y;

    input_ptr->y_stride  = input_padded_width;
    input_ptr->cr_stride = chroma_width;
    input_ptr->cb_stride = chroma_width;

    header_ptr->n_filled_len = 0;

    /* if input is a y4m file, read next line which contains "FRAME" */
    if (app_cfg->y4m_input && app_cfg->processed_frame_count == 0 && app_cfg->mmap.file_frame_it == 0) {
        app_cfg->mmap.y4m_frm_hdr = read_y4m_frame_delimiter(app_cfg->input_file, app_cfg->error_log_file);
    }
    size_t luma_read_size   = (size_t)input_padded_width * input_padded_height << is_16bit;
    size_t chroma_read_size = ((size_t)chroma_width * chroma_height << is_16bit);
    size_t read_size        = luma_read_size + 2 * chroma_read_size;

    app_cfg->mmap.cur_offset += app_cfg->mmap.y4m_frm_hdr;
    input_ptr->luma = svt_mmap(&app_cfg->mmap, app_cfg->mmap.cur_offset, luma_read_size);
    header_ptr->n_filled_len += (input_ptr->luma ? (uint32_t)luma_read_size : 0);
    app_cfg->mmap.cur_offset += (input_ptr->luma ? (uint32_t)luma_read_size : 0);

    input_ptr->cb = svt_mmap(&app_cfg->mmap, app_cfg->mmap.cur_offset, chroma_read_size);
    header_ptr->n_filled_len += (input_ptr->cb ? (uint32_t)chroma_read_size : 0);
    app_cfg->mmap.cur_offset += (input_ptr->cb ? chroma_read_size : 0);

    input_ptr->cr = svt_mmap(&app_cfg->mmap, app_cfg->mmap.cur_offset, chroma_read_size);
    header_ptr->n_filled_len += (input_ptr->cr ? (uint32_t)chroma_read_size : 0);
    app_cfg->mmap.cur_offset += (input_ptr->cr ? chroma_read_size : 0);

    if (read_size != header_ptr->n_filled_len) {
        app_cfg->mmap.file_frame_it = 0;
        app_cfg->mmap.cur_offset    = app_cfg->mmap.y4m_seq_hdr;
        ;

        app_cfg->mmap.cur_offset += app_cfg->mmap.y4m_frm_hdr;
        input_ptr->luma = svt_mmap(&app_cfg->mmap, app_cfg->mmap.cur_offset, luma_read_size);
        header_ptr->n_filled_len += (input_ptr->luma ? (uint32_t)luma_read_size : 0);
        app_cfg->mmap.cur_offset += (input_ptr->luma ? (uint32_t)luma_read_size : 0);

        input_ptr->cb = svt_mmap(&app_cfg->mmap, app_cfg->mmap.cur_offset, chroma_read_size);
        header_ptr->n_filled_len += (input_ptr->cb ? (uint32_t)chroma_read_size : 0);
        app_cfg->mmap.cur_offset += (input_ptr->cb ? chroma_read_size : 0);

        input_ptr->cr = svt_mmap(&app_cfg->mmap, app_cfg->mmap.cur_offset, chroma_read_size);
        header_ptr->n_filled_len += (input_ptr->cr ? (uint32_t)chroma_read_size : 0);
        app_cfg->mmap.cur_offset += (input_ptr->cr ? chroma_read_size : 0);
    }
}

static void normal_read_input_frames(EbConfig* app_cfg, uint8_t is_16bit, EbBufferHeaderType* header_ptr) {
    const uint32_t input_padded_width  = app_cfg->input_padded_width;
    const uint32_t input_padded_height = app_cfg->input_padded_height;
    FILE*          input_file          = app_cfg->input_file;
    EbSvtIOFormat* input_ptr           = (EbSvtIOFormat*)header_ptr->p_buffer;

    const uint8_t  color_format  = app_cfg->config.encoder_color_format;
    const uint8_t  subsampling_x = (color_format == EB_YUV444 ? 0 : 1);
    const uint8_t  subsampling_y = ((color_format == EB_YUV444 || color_format == EB_YUV422) ? 0 : 1);
    const uint32_t chroma_width  = (app_cfg->input_padded_width + subsampling_x) >> subsampling_x;
    const uint32_t chroma_height = (app_cfg->input_padded_height + subsampling_y) >> subsampling_y;

    input_ptr->y_stride  = input_padded_width;
    input_ptr->cr_stride = chroma_width;
    input_ptr->cb_stride = chroma_width;

    header_ptr->n_filled_len = 0;

#ifdef DW_MEDIA
    if (dw_input()) {
        if (dw_read(input_ptr->luma, input_ptr->cb, input_ptr->cr))
            header_ptr->n_filled_len = input_padded_width * input_padded_height * 3;
        return;
    }
#endif
    if (app_cfg->y4m_input) {
        /* if input is a y4m file, read next line which contains "FRAME" */
        read_y4m_frame_delimiter(app_cfg->input_file, app_cfg->error_log_file);
    }
    uint64_t luma_read_size   = (uint64_t)input_padded_width * input_padded_height << is_16bit;
    size_t   chroma_read_size = (size_t)chroma_width * chroma_height << is_16bit;
    uint64_t read_size        = luma_read_size + 2 * chroma_read_size;

    uint8_t* eb_input_ptr = input_ptr->luma;
    if (!app_cfg->y4m_input && app_cfg->processed_frame_count == 0 &&
        (app_cfg->input_file == stdin || app_cfg->input_file_is_fifo)) {
        /* 9 bytes were already buffered during the the YUV4MPEG2 header probe */
        memcpy(eb_input_ptr, app_cfg->y4m_buf, YUV4MPEG2_IND_SIZE);
        header_ptr->n_filled_len += YUV4MPEG2_IND_SIZE;
        eb_input_ptr += YUV4MPEG2_IND_SIZE;
        header_ptr->n_filled_len += (uint32_t)fread(eb_input_ptr, 1, luma_read_size - YUV4MPEG2_IND_SIZE, input_file);
    } else {
        header_ptr->n_filled_len += (uint32_t)fread(input_ptr->luma, 1, luma_read_size, input_file);
    }

    header_ptr->n_filled_len += (uint32_t)fread(input_ptr->cb, 1, chroma_read_size, input_file);
    header_ptr->n_filled_len += (uint32_t)fread(input_ptr->cr, 1, chroma_read_size, input_file);

    if (read_size != header_ptr->n_filled_len && !app_cfg->input_file_is_fifo) {
        fseek(input_file, 0, SEEK_SET);
        if (app_cfg->y4m_input == true) {
            read_and_skip_y4m_header(app_cfg->input_file);
            read_y4m_frame_delimiter(app_cfg->input_file, app_cfg->error_log_file);
        }
        header_ptr->n_filled_len = (uint32_t)fread(input_ptr->luma, 1, luma_read_size, input_file);
        header_ptr->n_filled_len += (uint32_t)fread(input_ptr->cb, 1, chroma_read_size, input_file);
        header_ptr->n_filled_len += (uint32_t)fread(input_ptr->cr, 1, chroma_read_size, input_file);
    }

    if (feof(input_file) != 0) {
        if ((input_file == stdin) || (app_cfg->input_file_is_fifo)) {
            //for a fifo, we only know this when we reach eof
            app_cfg->frames_to_be_encoded = app_cfg->frames_encoded;
            if (header_ptr->n_filled_len != read_size) {
                // not a completed frame
                header_ptr->n_filled_len = 0;
            }
        } else {
            // If we reached the end of file, loop over again
            fseek(input_file, 0, SEEK_SET);
        }
    }
}

static void buffered_read_input_frames(EbConfig* app_cfg, uint8_t is_16bit, EbBufferHeaderType* header_ptr) {
    const uint32_t input_padded_width  = app_cfg->input_padded_width;
    const uint32_t input_padded_height = app_cfg->input_padded_height;
    EbSvtIOFormat* input_ptr           = (EbSvtIOFormat*)header_ptr->p_buffer;

    const uint8_t  color_format  = app_cfg->config.encoder_color_format;
    const uint8_t  subsampling_x = (color_format == EB_YUV444 ? 0 : 1);
    const uint8_t  subsampling_y = ((color_format == EB_YUV444 || color_format == EB_YUV422) ? 0 : 1);
    const uint32_t chroma_width  = (app_cfg->input_padded_width + subsampling_x) >> subsampling_x;
    const uint32_t chroma_height = (app_cfg->input_padded_height + subsampling_y) >> subsampling_y;

    input_ptr->y_stride  = input_padded_width;
    input_ptr->cr_stride = chroma_width;
    input_ptr->cb_stride = chroma_width;

    //Normal unpacked mode:yuv420p10le yuv422p10le yuv444p10le
    const size_t luma_size   = (input_padded_width * input_padded_height) << is_16bit;
    const size_t chroma_size = chroma_width * chroma_height << is_16bit;

    uint8_t* base   = app_cfg->sequence_buffer[app_cfg->processed_frame_count % app_cfg->buffered_input];
    input_ptr->luma = base;
    input_ptr->cb   = base + luma_size;
    input_ptr->cr   = base + luma_size + chroma_size;

    header_ptr->n_filled_len = (uint32_t)(luma_size + 2 * chroma_size);
}

void init_reader(EbConfig* app_cfg) {
    if (app_cfg->buffered_input != -1) {
        read_input = buffered_read_input_frames;
    } else if (app_cfg->mmap.enable) {
        read_input = mmap_read_input_frames;
    } else {
        read_input = normal_read_input_frames;
    }
}

/***************************************
* Process Output STATISTICS Buffer
***************************************/
void process_output_statistics_buffer(EbBufferHeaderType* header_ptr, EbConfig* app_cfg) {
    double   max_pix_value = (app_cfg->config.encoder_bit_depth == 8) ? 255 : 1023;
    uint32_t source_width  = app_cfg->config.source_width;
    uint32_t source_height = app_cfg->config.source_height;
    uint32_t luma_size     = source_width * source_height;
    uint32_t chroma_size   = source_width / 2 * source_height / 2;

    double max_sse = max_pix_value * max_pix_value * luma_size;

    double luma_psnr = get_psnr((double)header_ptr->luma_sse, max_sse);

    max_sse = max_pix_value * max_pix_value * chroma_size;

    double cb_psnr = get_psnr((double)header_ptr->cb_sse, max_sse);
    double cr_psnr = get_psnr((double)header_ptr->cr_sse, max_sse);

    EbPerformanceContext* ctx = &app_cfg->performance_context;

    ctx->sum_luma_psnr += luma_psnr;
    ctx->sum_cr_psnr += cr_psnr;
    ctx->sum_cb_psnr += cb_psnr;

    ctx->sum_luma_sse += header_ptr->luma_sse;
    ctx->sum_cr_sse += header_ptr->cr_sse;
    ctx->sum_cb_sse += header_ptr->cb_sse;

    ctx->sum_qp += header_ptr->qp;
    ctx->sum_luma_ssim += header_ptr->luma_ssim;
    ctx->sum_cr_ssim += header_ptr->cr_ssim;
    ctx->sum_cb_ssim += header_ptr->cb_ssim;

    // VBV delays computation
    double frame_duration = 1.0 * app_cfg->config.frame_rate_denominator / app_cfg->config.frame_rate_numerator;
    double bits_sent      = frame_duration * app_cfg->config.target_bit_rate;
    ctx->vbv_buffer_bits  = ctx->vbv_buffer_bits + header_ptr->n_filled_len * 8 - bits_sent;
    if (ctx->vbv_buffer_bits < 0) {
        // no underflows
        ctx->vbv_buffer_bits = 0;
    }
    double vbv_delay_s = ctx->vbv_buffer_bits / app_cfg->config.target_bit_rate;
    if (ctx->vbv_delay_max_s < vbv_delay_s) {
        ctx->vbv_delay_max_s = vbv_delay_s;
    }
    ctx->vbv_delay_sum_s += vbv_delay_s;
    if (vbv_delay_s > 0.5) {
        ctx->vbv_delay_violations++;
    }

    // Write statistic Data to file
    if (app_cfg->stat_file) {
        fprintf(app_cfg->stat_file,
                "Picture Number: %4d\tTL: %4d\t QP: %4u\t Average QP: %4u  [ "
                "PSNR-Y: %.2f dB,\tPSNR-U: %.2f dB,\tPSNR-V: %.2f dB,\t"
                "MSE-Y: %.2f,\tMSE-U: %.2f,\tMSE-V: %.2f,\t"
                "SSIM-Y: %.5f,\tSSIM-U: %.5f,\tSSIM-V: %.5f"
                " ]\t %6d bytes\t VBV delay: %.3f s\n",
                (int)header_ptr->pts,
                (int)header_ptr->temporal_layer_index,
                header_ptr->qp,
                header_ptr->avg_qp,
                luma_psnr,
                cb_psnr,
                cr_psnr,
                (double)header_ptr->luma_sse / luma_size,
                (double)header_ptr->cb_sse / chroma_size,
                (double)header_ptr->cr_sse / chroma_size,
                header_ptr->luma_ssim,
                header_ptr->cb_ssim,
                header_ptr->cr_ssim,
                (int)header_ptr->n_filled_len,
                vbv_delay_s);
        fflush(app_cfg->stat_file);
    }
}

void process_output_stream_buffer(EncChannel* channel, EncApp* enc_app, int32_t* frame_count) {
    EbConfig*            app_cfg          = channel->app_cfg;
    AppPortActiveType*   port_state       = &app_cfg->output_stream_port_active;
    EbBufferHeaderType*  header_ptr       = NULL;
    EbComponentType*     component_handle = app_cfg->svt_encoder_handle;
    AppExitConditionType return_value     = APP_ExitConditionNone;
    // Per channel variables
    FILE* stream_file = app_cfg->bitstream_file;

    uint64_t* total_latency = &app_cfg->performance_context.total_latency;
    uint32_t* max_latency   = &app_cfg->performance_context.max_latency;

    // Local variables
    uint64_t finish_s_time = 0;
    uint64_t finish_u_time = 0;
    uint8_t  is_alt_ref    = 1;
    if (channel->exit_cond_output != APP_ExitConditionNone) {
        return;
    }
    uint8_t pic_send_done = (channel->exit_cond_input == APP_ExitConditionNone) ||
            (channel->exit_cond_recon == APP_ExitConditionNone)
        ? 0
        : 1;
    while (is_alt_ref) {
        is_alt_ref = 0;
        // If we are not in low-delay mode, this is a non-blocking call until all input frames are sent
        EbErrorType stream_status = svt_av1_enc_get_packet(component_handle, &header_ptr, pic_send_done);

        if (stream_status == EB_ErrorMax) {
            fprintf(stderr, "\n");
            log_error_output(app_cfg->error_log_file, header_ptr->flags);
            channel->exit_cond_output = APP_ExitConditionError;
            return;
        } else if (stream_status != EB_NoErrorEmptyQueue) {
            uint32_t flags = header_ptr->flags;

            if (flags & EB_BUFFERFLAG_EOS) {
                // Update Output Port Activity State
                *port_state  = APP_PortInactive;
                return_value = APP_ExitConditionFinished;
                // Release the output buffer
                svt_av1_enc_release_out_buffer(&header_ptr);

                if (app_cfg->config.pass == ENC_FIRST_PASS) {
                    SvtAv1FixedBuf first_pass_stat;
                    EbErrorType    ret = svt_av1_enc_get_stream_info(
                        component_handle, SVT_AV1_STREAM_INFO_FIRST_PASS_STATS_OUT, &first_pass_stat);
                    if (ret == EB_ErrorNone) {
                        if (app_cfg->output_stat_file) {
                            fwrite(first_pass_stat.buf, 1, first_pass_stat.sz, app_cfg->output_stat_file);
                        }
                        enc_app->rc_twopasses_stats.buf = realloc(enc_app->rc_twopasses_stats.buf, first_pass_stat.sz);
                        if (enc_app->rc_twopasses_stats.buf) {
                            memcpy(enc_app->rc_twopasses_stats.buf, first_pass_stat.buf, first_pass_stat.sz);
                            enc_app->rc_twopasses_stats.sz = first_pass_stat.sz;
                        }
                    }
                }
            } else {
                is_alt_ref = (flags & EB_BUFFERFLAG_IS_ALT_REF);
                if (!(flags & EB_BUFFERFLAG_IS_ALT_REF)) {
                    ++(app_cfg->performance_context.frame_count);
                }
                *total_latency += (uint64_t)header_ptr->n_tick_count;
                *max_latency = (header_ptr->n_tick_count > *max_latency) ? header_ptr->n_tick_count : *max_latency;
                app_svt_av1_get_time(&finish_s_time, &finish_u_time);

                // total execution time, inc init time
                app_cfg->performance_context.total_execution_time = app_svt_av1_compute_overall_elapsed_time(
                    app_cfg->performance_context.lib_start_time[0],
                    app_cfg->performance_context.lib_start_time[1],
                    finish_s_time,
                    finish_u_time);

                // total encode time
                app_cfg->performance_context.total_encode_time = app_svt_av1_compute_overall_elapsed_time(
                    app_cfg->performance_context.encode_start_time[0],
                    app_cfg->performance_context.encode_start_time[1],
                    finish_s_time,
                    finish_u_time);

                // Write Stream Data to file
#ifdef DW_MEDIA
                if (dw_mkv()) {
                    if (header_ptr->n_filled_len && !dw_packet(header_ptr->p_buffer,
                            header_ptr->n_filled_len, header_ptr->pic_type == EB_AV1_KEY_PICTURE)) {
                        /* Drain and release the remaining pictures. dw_close reports the failure. */
                    }
                } else
#endif
                if (stream_file) {
                    if (app_cfg->output_format == OUTPUT_FORMAT_IVF) {
                        if (app_cfg->performance_context.frame_count == 1 && !(flags & EB_BUFFERFLAG_IS_ALT_REF)) {
                            write_ivf_stream_header(
                                app_cfg,
                                app_cfg->frames_to_be_encoded == -1 ? 0 : (int32_t)app_cfg->frames_to_be_encoded);
                        }
                        write_ivf_frame_header(app_cfg, header_ptr->n_filled_len);
                    }
                    fwrite(header_ptr->p_buffer, 1, header_ptr->n_filled_len, stream_file);
                }

                app_cfg->performance_context.byte_count += header_ptr->n_filled_len;

                if (app_cfg->config.stat_report && !(flags & EB_BUFFERFLAG_IS_ALT_REF)) {
                    process_output_statistics_buffer(header_ptr, app_cfg);
                }

                // Update Output Port Activity State
                return_value = APP_ExitConditionNone;
                // Release the output buffer
                svt_av1_enc_release_out_buffer(&header_ptr);

                ++*frame_count;
            }

            const double fps        = (double)*frame_count / app_cfg->performance_context.total_encode_time;
            const double frame_rate = (double)app_cfg->config.frame_rate_numerator /
                (double)app_cfg->config.frame_rate_denominator;

            switch (app_cfg->progress) {
            case 0:
                break;
            case 1:
                if (!(flags & EB_BUFFERFLAG_IS_ALT_REF)) {
                    fprintf(stderr, "\b\b\b\b\b\b\b\b\b%9d", *frame_count);
                }
                break;
            case 2: {
                // Detailed progress variables
                const double ete         = app_cfg->performance_context.total_encode_time;
                const int    ete_r       = (int)round(ete);
                const int    ete_hours   = ete_r / 3600;
                const int    ete_minutes = (ete_r - (ete_hours * 3600)) / 60;
                const int    ete_seconds = ete_r - (ete_hours * 3600) - (ete_minutes * 60);
                const double size        = ((double)app_cfg->performance_context.byte_count / 1000000);

                if ((int)app_cfg->frames_to_be_encoded == -1) {
                    // Encoder doesn't know how many frames are to be encoded, therefore an ETA can't be calculated
                    fprintf(stderr,
                            "\rEncoding: \x1b[33m%4d Frames\x1b[0m @ \x1b[32m%.2f\x1b[0m fp%c | \x1b[35m%.2f "
                            "kb/s\x1b[0m | Size: \x1b[31m%.2f MB\x1b[0m | Time: \x1b[36m%d:%02d:%02d\x1b[0m ",
                            *frame_count,
                            fps >= 1.0 ? fps : fps * 60,
                            fps >= 1.0 ? 's' : 'm',
                            ((double)(app_cfg->performance_context.byte_count << 3) * frame_rate /
                             (app_cfg->frames_encoded * 1000)),
                            size,
                            ete_hours,
                            ete_minutes,
                            ete_seconds);
                } else {
                    const double eta = (app_cfg->performance_context.total_encode_time / *frame_count) *
                        (app_cfg->frames_to_be_encoded - *frame_count);
                    const int    eta_r       = (int)round(eta);
                    const int    eta_hours   = eta_r / 3600;
                    const int    eta_minutes = (eta_r - (eta_hours * 3600)) / 60;
                    const int    eta_seconds = eta_r - (eta_hours * 3600) - (eta_minutes * 60);
                    const double estsz       = size * app_cfg->frames_to_be_encoded / *frame_count;

                    // Encoder knows how many frames are to be encoded, therefore an ETA can be calculated
                    fprintf(stderr,
                            "\rEncoding: \x1b[33m%4d/%d Frames\x1b[0m @ \x1b[32m%.2f\x1b[0m fp%c | \x1b[35m%.2f "
                            "kb/s\x1b[0m | Size: \x1b[31m%.2f MB\x1b[0m \x1b[38;5;248m[%.2f MB]\x1b[0m | Time: "
                            "\x1b[36m%d:%02d:%02d\x1b[0m \x1b[38;5;248m[-%d:%02d:%02d]\x1b[0m ",
                            *frame_count,
                            (int)app_cfg->frames_to_be_encoded,
                            fps >= 1.0 ? fps : fps * 60,
                            fps >= 1.0 ? 's' : 'm',
                            ((double)(app_cfg->performance_context.byte_count << 3) * frame_rate /
                             (app_cfg->frames_encoded * 1000)),
                            size,
                            estsz,
                            ete_hours,
                            ete_minutes,
                            ete_seconds,
                            eta_hours,
                            eta_minutes,
                            eta_seconds);
                }
            } break;
            default:
                break;
            }

            fflush(stderr);
            app_cfg->performance_context.average_speed = (double)app_cfg->performance_context.frame_count /
                app_cfg->performance_context.total_encode_time;
            app_cfg->performance_context.average_latency = (double)app_cfg->performance_context.total_latency /
                app_cfg->performance_context.frame_count;

            if (app_cfg->progress == 1 && !(*frame_count % SPEED_MEASUREMENT_INTERVAL)) {
                fprintf(stderr,
                        "\nAverage System Encoding Speed:        %.2f\n",
                        (double)*frame_count / app_cfg->performance_context.total_encode_time);
            }
        }
    }
    channel->exit_cond_output = return_value;
}

void process_output_recon_buffer(EncChannel* channel) {
    EbConfig*            app_cfg          = channel->app_cfg;
    EbBufferHeaderType*  header_ptr       = app_cfg->recon_buffer; // needs to change for buffered input
    EbComponentType*     component_handle = (EbComponentType*)app_cfg->svt_encoder_handle;
    AppExitConditionType return_value     = APP_ExitConditionNone;
    if (channel->exit_cond_recon != APP_ExitConditionNone) {
        return;
    }
    // non-blocking call until all input frames are sent
    EbErrorType recon_status = svt_av1_get_recon(component_handle, header_ptr);

    if (recon_status == EB_ErrorMax) {
        fprintf(stderr, "\n");
        log_error_output(app_cfg->error_log_file, header_ptr->flags);
        channel->exit_cond_recon = APP_ExitConditionError;
        return;
    } else if (recon_status != EB_NoErrorEmptyQueue) {
        uint8_t* write_ptr = header_ptr->p_buffer;
        size_t   write_len = header_ptr->n_filled_len;
        uint8_t* packed    = NULL;

        // A resized frame is reconstructed at its coded size in the top-left of a full-resolution
        // buffer; FRAME_SIZE metadata holds the true coded dimensions. Repack it tightly so the recon
        // file is the coded picture rather than a corner of a full-resolution canvas.
        const SvtMetadataFrameSizeT* fs = NULL;
        if (header_ptr->metadata) {
            for (size_t mi = 0; mi < header_ptr->metadata->sz; ++mi) {
                const SvtMetadataT* md = header_ptr->metadata->metadata_array[mi];
                if (md && md->type == EB_AV1_METADATA_TYPE_FRAME_SIZE) {
                    fs = (const SvtMetadataFrameSizeT*)md->payload;
                    break;
                }
            }
        }
        if (fs && (fs->disp_width != fs->width || fs->disp_height != fs->height)) {
            const uint32_t bps           = (app_cfg->config.encoder_bit_depth > 8) ? 2 : 1;
            const uint32_t luma_stride   = (uint32_t)fs->stride * bps;
            const uint32_t chroma_stride = (uint32_t)((fs->stride + fs->subsampling_x) >> fs->subsampling_x) * bps;
            const uint32_t cw            = ((uint32_t)fs->disp_width + fs->subsampling_x) >> fs->subsampling_x;
            const uint32_t ch            = ((uint32_t)fs->disp_height + fs->subsampling_y) >> fs->subsampling_y;
            const uint32_t y_row         = (uint32_t)fs->disp_width * bps;
            const uint32_t c_row         = cw * bps;
            const size_t   packed_len    = (size_t)y_row * fs->disp_height + 2 * (size_t)c_row * ch;
            packed                       = (uint8_t*)malloc(packed_len);
            if (packed) {
                const uint8_t* y_src = header_ptr->p_buffer;
                const uint8_t* u_src = y_src + (size_t)luma_stride * fs->height;
                const uint8_t* v_src = u_src +
                    (size_t)chroma_stride * (((uint32_t)fs->height + fs->subsampling_y) >> fs->subsampling_y);
                uint8_t* dst = packed;
                for (uint32_t r = 0; r < fs->disp_height; ++r, dst += y_row) {
                    memcpy(dst, y_src + (size_t)r * luma_stride, y_row);
                }
                for (uint32_t r = 0; r < ch; ++r, dst += c_row) {
                    memcpy(dst, u_src + (size_t)r * chroma_stride, c_row);
                }
                for (uint32_t r = 0; r < ch; ++r, dst += c_row) {
                    memcpy(dst, v_src + (size_t)r * chroma_stride, c_row);
                }
                write_ptr = packed;
                write_len = packed_len;
            }
        }

        //Sets the File position to the beginning of the file.
        rewind(app_cfg->recon_file);
        uint64_t frame_num = header_ptr->pts;
        while (frame_num > 0) {
            int32_t fseek_return_val = fseeko(app_cfg->recon_file, write_len, SEEK_CUR);

            if (fseek_return_val != 0) {
                fprintf(stderr, "Error in fseeko  returnVal %i\n", fseek_return_val);
                free(packed);
                channel->exit_cond_recon = APP_ExitConditionError;
                return;
            }
            frame_num = frame_num - 1;
        }

        fwrite(write_ptr, 1, write_len, app_cfg->recon_file);
        free(packed);

        // Update Output Port Activity State
        return_value = (header_ptr->flags & EB_BUFFERFLAG_EOS) ? APP_ExitConditionFinished : APP_ExitConditionNone;
    }
    channel->exit_cond_recon = return_value;
}
