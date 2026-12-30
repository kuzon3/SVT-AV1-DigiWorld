#pragma once
#include "app_config.h"
int dw_options(int *argc, char **argv);
int dw_input(void);
int dw_mkv(void);
EbErrorType dw_probe(EbConfig *cfg);
int dw_prepare(EbConfig *cfg);
int dw_read(uint8_t *y, uint8_t *u, uint8_t *v);
int dw_packet(const uint8_t *data, uint32_t bytes, int key);
int dw_close(int success);
int dw_grain_frame(EbConfig *cfg, const uint16_t *luma);
int dw_grain_finish(EbConfig *cfg);
int dw_scan_begin(const EbConfig *cfg);
int dw_scan_frame(const uint16_t *pixels);
int dw_scan_ready(void);
int dw_maps_bind(EbConfig *cfg);
void dw_maps_free(void);
void dw_supply_maps(const uint8_t *shade, const uint8_t *fixed, int frames);

void dw_supply_ac(const uint32_t *index, const uint8_t *masks, size_t bytes);
