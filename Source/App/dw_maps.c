/* Retrospective classifier for DigiWorld's 1080p static and shade modes. */
#include "dw_media.h"
#include <stdlib.h>
#include <string.h>
#include <libavutil/sha.h>
#include <libavutil/mem.h>
void dw_tile_step(const uint16_t *,int16_t *,int16_t *,uint16_t *,uint8_t *,int);
enum { T=120*68, S=30*17, HOLD=12, SAMPLES=1920*1080*3/2 };
typedef struct {
    uint16_t age[HOLD+1][T];
    int16_t prev[T*48], anchor[T*48];
    uint8_t kind[HOLD][T];
} Scanner;
typedef struct {uint8_t fixed[S], shade[S+1];} Row;
static void classify(const Scanner *s, Row *row, int i, int count) {
    int faint=0, busy=0, held=0;
    for(int cell=0; cell<S; ++cell) {
        int a=0,b=0,c=0,d=0,area=0;
        for(int offset=0;offset<16;offset++) {
            int y=cell/30*4+offset/4;
            int t=y*120+cell%30*4+offset%4;
            int w=y==67?1:2;
            int k=s->kind[i%HOLD][t];
            int age=s->age[1+i%HOLD][t];
            /* A younger run qualifies only if it reaches 12 without a reset.
             * No reset can reach 12 in the remaining 11 frames. */
            int j=i+HOLD-age;
            int stable=age>=HOLD || (j<count && s->age[1+j%HOLD][t]>=HOLD);
            area+=w; a+=w*stable; b+=w*(stable && k==2);
            c+=w*(k==1); d+=w*(k==2);
            faint+=k==1; busy+=k==2; held+=stable;
        }
        row->fixed[cell]=(a*8>=area*7 && b*2>=area);
        row->shade[cell+1]=(c*2>=area && d*4<=area);
    }
    row->shade[0]=(faint*3>=T && busy*3>=T && held*2>=T);
}

static Scanner *state;
static Row *rows;
static int count, capacity;
static uint8_t *shade_map, *static_map;
int dw_scan_begin(void) {
    if (state || !IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) return 0;
    state = calloc(1, sizeof(*state));
    return state != NULL;
}
int dw_scan_frame(const uint16_t *pixels) {
    if (!state || count >= 1000000) return 0;
    if (count == capacity) {
        int next = capacity ? capacity * 2 : 256;
        Row *tmp = realloc(rows, (size_t)next * sizeof(*rows));
        if (!tmp) return 0;
        rows = tmp;
        capacity = next;
    }
    int i = count++, slot = i % HOLD;
    if (!slot && i) memcpy(state->age[0], state->age[HOLD], sizeof state->age[0]);
    dw_tile_step(pixels, state->prev, state->anchor, state->age[slot+1], state->kind[slot], i == 0);
    // Saturate at the hold threshold to avoid overflow on long stills.
    for (int t = 0; t < T; ++t)
        if (state->age[slot+1][t] > HOLD) state->age[slot+1][t] = HOLD;
    if (i >= HOLD-1) classify(state, &rows[i-HOLD+1], i-HOLD+1, count);
    return 1;
}
static int from_y4m(EbConfig *cfg) {
    FILE *fp = cfg->input_file;
    if (!cfg->y4m_input || cfg->input_file_is_fifo || cfg->input_bit_depth != 10 ||
        cfg->frames_to_be_encoded < 1 || cfg->frames_to_be_skipped) return 0;
    int64_t start = _ftelli64(fp);
    uint16_t *pic = malloc(SAMPLES*sizeof(*pic));
    int ok = pic && start >= 0 && dw_scan_begin();
    for (int64_t i=0; ok && i<cfg->frames_to_be_encoded; ++i) {
        char line[64];
        ok = fgets(line,sizeof line,fp) && !strcmp(line,"FRAME\n") &&
             fread(pic,sizeof(*pic),SAMPLES,fp)==SAMPLES && dw_scan_frame(pic);
    }
    free(pic);
    return ok && !_fseeki64(fp,start,SEEK_SET);
}
static void audit(const char *name,const uint8_t *p,int stride) {
    struct AVSHA *sha=av_sha_alloc();
    if (!sha) return;
    uint8_t digest[32];
    av_sha_init(sha,256);
    av_sha_update(sha,p,(size_t)stride*count);
    av_sha_final(sha,digest);
    av_free(sha);
    fprintf(stderr,"DigiWorld %s map SHA256 ",name);
    for (int i=0;i<32;i++) fprintf(stderr,"%02x",digest[i]);
    fprintf(stderr,"\n");
}
int dw_scan_ready(void) { return shade_map != NULL; }
int dw_maps_bind(EbConfig *cfg) {
    if (!cfg->config.static_background && !cfg->config.shade_boost) return 1;
    if (cfg->config.source_width != 1920 || cfg->config.source_height != 1080) return 0;
    // Raw and stdin retain their external-map path.
    if (!state && (!cfg->y4m_input || cfg->input_file_is_fifo)) return !dw_input();
    if (!state && !from_y4m(cfg)) return 0;
    if (count < 1 || count != cfg->frames_to_be_encoded) return 0;
    for(int i=count>HOLD-1?count-HOLD+1:0;i<count;i++) classify(state,&rows[i],i,count);
    free(state); state=NULL;
    shade_map=malloc((size_t)count*(S+1));
    if (cfg->config.static_background >= 3) static_map=malloc((size_t)count*S);
    if (!shade_map || (cfg->config.static_background>=3 && !static_map)) return 0;
    for (int i=0;i<count;i++) {
        shade_map[i*(S+1)]=rows[i].shade[0];
        for(int j=0;j<S;j++) {
            shade_map[i*(S+1)+1+j]=rows[i].shade[j+1] &&
                ((i && rows[i-1].shade[j+1]) || (i+1<count && rows[i+1].shade[j+1]));
            if(static_map) static_map[i*S+j]=rows[i].fixed[j] &&
                ((i && rows[i-1].fixed[j]) || (i+1<count && rows[i+1].fixed[j]));
        }
    }
    free(rows); rows=NULL;
    audit("shade",shade_map,S+1);
    if(static_map) audit("static",static_map,S);
    dw_supply_maps(shade_map,static_map,count);
    return 1;
}
void dw_maps_free(void) {
    dw_supply_maps(NULL,NULL,0);
    free(state); free(rows); free(shade_map); free(static_map);
    state=NULL; rows=NULL; shade_map=NULL; static_map=NULL; capacity=count=0;
}
