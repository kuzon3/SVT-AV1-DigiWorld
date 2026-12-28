// DigiWorld Animation. Only the standalone media path supplies AC maps.
#pragma once
#include "cabac_context_model.h"

// Keep state with the owning picture and reference, including reordered frames.
enum { DW_AC_LIMIT = 12, DW_AC_MASK = 120 * 68 / 8 };
typedef struct {
    AomCdfProb br[LEVEL_CONTEXTS][CDF_SIZE(BR_CDF_SIZE)];
    AomCdfProb base[SIG_COEF_CONTEXTS][CDF_SIZE(4)];
} DwAcModel;
typedef struct {
    DwAcModel model[2];
    bool active[2];
} DwAcHistory;
typedef struct {
    volatile long ready;
    int x, y, w, h, end;
    bool paired;
    uint16_t right[32], bottom[32];
    int32_t levels[1024];
} DwAcEdit;
typedef struct {
    const uint8_t *mask;
    DwAcHistory *history;
    volatile long count;
    DwAcEdit edits[DW_AC_LIMIT];
} DwAcFrame;
