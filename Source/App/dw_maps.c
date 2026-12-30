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
typedef struct {uint8_t fixed[S], shade[S+1];uint32_t motion;} Row;
// Follow uses the scanner's existing lookahead and retains only non-empty masks.
enum { QUIET=48, HISTORY=QUIET+HOLD };
typedef struct { uint8_t pose_bits[T/8], small[T/8]; } AcMask;
static unsigned recent[HISTORY];
static AcMask *masks;
static uint32_t masks_used, masks_cap;
static uint32_t *index_map;
static int ac_enabled, ac_error;
static void small_mark(const Scanner *s,AcMask *row,const AcMask *prev,int i,int n,int changed) {
    if(changed<8 || changed>T/20 || i+1>=n)return;
    // Exclude broad changes in the recent past or available lookahead.
    for(int k=i>QUIET?i-QUIET:1;k<n;++k)if(recent[k%HISTORY]>T/20)return;
    const uint16_t *a=s->age[1+i%HOLD], *b=s->age[1+(i+1)%HOLD], *c=i+4<n?s->age[1+(i+4)%HOLD]:NULL;
    uint8_t seen[T]={0};
    uint16_t queue[T];

    for(int t=0;t<T;++t) {
        if(a[t]!=1 || seen[t])continue;
        int size=1,repeat=0,prior=0;
        queue[0]=t;seen[t]=1;
        for(int j=0;j<size;++j){
            int q=queue[j];
            repeat+=b[q]>=2 && c && c[q]<5;
            // A nearby earlier pose remains evidence on the last drawing of a movement.
            if(b[q]>=2 && (prev->pose_bits[q>>3] & (1u<<(q&7))))prior++;
            int neighbors[4]={q%120?q-1:-1,q%120<119?q+1:-1,q-120,q+120};
            for(int m=0;m<4;++m){
                int p=neighbors[m];
                if((unsigned)p<T && !seen[p] && a[p]==1){queue[size++]=p;seen[p]=1;}
            }
        }
        int returning=prior>=3 && prior*5>=size;
        if(size<6 || (!returning && (repeat<3 || repeat*3<size)))continue;

        for(int j=0;j<size;++j) {
            int q=queue[j];
            if(s->kind[i%HOLD][q]!=2 || b[q]<2 || ((!c || c[q]>=5) && !returning))continue;
            int adj=(q%120 && a[q-1]==1)+(q%120<119 && a[q+1]==1)+
                    (q>=120 && a[q-120]==1)+(q<T-120 && a[q+120]==1);
            if(adj<2)continue;
            row->pose_bits[q>>3]|=(uint8_t)(1u<<(q&7));

        }
    }
}
static void mark_motion(const Scanner *s,Row *row,int i,int n) {
    row->motion=0;
    if (!ac_enabled || ac_error || !i) return;
    const uint16_t *age=s->age[1+i%HOLD];
    const AcMask empty={0};
    const AcMask *prev=row[-1].motion ? &masks[row[-1].motion-1] : &empty;
    AcMask next={0};
    int changed=recent[i%HISTORY];
    if(changed<T/8) {
        small_mark(s,&next,prev,i,n,changed);
        memcpy(next.small,next.pose_bits,T/8);
    } else if(changed<=T*45/100 && i+4<n) {
        for(int t=0;t<T;t++){
            if(age[t]!=1 || s->kind[i%HOLD][t]!=2 || s->age[1+(i+1)%HOLD][t]<2 ||
               s->age[1+(i+4)%HOLD][t]>=5)continue;
            int adj=(t%120 && age[t-1]==1)+(t%120<119 && age[t+1]==1)+
                    (t>=120 && age[t-120]==1)+(t<T-120 && age[t+120]==1);
            if(adj>=3)next.pose_bits[t>>3]|=(uint8_t)(1u<<(t&7));
        }
    }
    // A held copy can precede the drawing in coding order.
    if(row[-1].motion)for(int t=0;t<T;t++)if(age[t]>=2 && age[t]<=3 && s->kind[i%HOLD][t]==2){
        next.pose_bits[t>>3]|=prev->pose_bits[t>>3] & (1u<<(t&7));
        next.small[t>>3]|=prev->small[t>>3] & (1u<<(t&7));
    }
    if(!memcmp(next.pose_bits,empty.pose_bits,T/8))return;
    if(masks_used==masks_cap){
        uint32_t cap=masks_cap?masks_cap*2:32;
        AcMask *tmp=realloc(masks,(size_t)cap*sizeof(*tmp));
        if(!tmp){ac_error=1;return;}
        masks=tmp;masks_cap=cap;
    }
    masks[masks_used]=next;
    row->motion=++masks_used;
}
static void classify(const Scanner *s, Row *row, int i, int count) {
    mark_motion(s,row,i,count);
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
int dw_scan_begin(const EbConfig *cfg) {
    if (state || !IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) return 0;
    ac_enabled=cfg->config.tune==6 && cfg->config.enc_mode==6 && cfg->config.static_background==3 &&
               !cfg->config.rate_control_mode && !cfg->config.pass;
    memset(recent,0,sizeof recent);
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
    if(ac_enabled) {
        unsigned changed=0;
        if(i)for(int t=0;t<T;t++)changed+=state->age[slot+1][t]==1;
        recent[i%HISTORY]=changed;
    }
    if (i >= HOLD-1) classify(state, &rows[i-HOLD+1], i-HOLD+1, count);
    return 1;
}
static int from_y4m(EbConfig *cfg) {
    FILE *fp = cfg->input_file;
    if (!cfg->y4m_input || cfg->input_file_is_fifo || cfg->input_bit_depth != 10 ||
        cfg->frames_to_be_encoded < 1 || cfg->frames_to_be_skipped) return 0;
    int64_t start = _ftelli64(fp);
    uint16_t *pic = malloc(SAMPLES*sizeof(*pic));
    int maps = cfg->config.static_background || cfg->config.shade_boost;
    int ok = pic && start >= 0 && (!maps || dw_scan_begin(cfg));
    for (int64_t i=0; ok && i<cfg->frames_to_be_encoded; ++i) {
        char line[64];
        ok = fgets(line,sizeof line,fp) && !strcmp(line,"FRAME\n") &&
             fread(pic,sizeof(*pic),SAMPLES,fp)==SAMPLES && (!maps || dw_scan_frame(pic)) &&
             (!cfg->grain_preservation || dw_grain_frame(cfg,pic));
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
    if (!cfg->config.static_background && !cfg->config.shade_boost)
        return !cfg->grain_preservation || dw_input() || from_y4m(cfg);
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
    if(ac_error)return 0;
    if(ac_enabled && masks_used && static_map){
        index_map=calloc((size_t)count,sizeof(*index_map));
        if(!index_map)return 0;
        for(int i=0;i<count;i++){
            uint32_t id=rows[i].motion;
            if(!id)continue;
            index_map[i]=id;
            // Exclude static and shade cells after temporal gating.
            for(int t=0;t<T;t++){
                int cell=(t/480)*30+(t%120)/4;
                if(static_map[i*S+cell] || shade_map[i*(S+1)+1+cell])
                    masks[id-1].pose_bits[t>>3]&=(uint8_t)~(1u<<(t&7));
            }
        }
        dw_supply_ac(index_map,(const uint8_t*)masks,(size_t)masks_used*sizeof(*masks));
    }
    free(rows); rows=NULL;
    audit("shade",shade_map,S+1);
    if(static_map) audit("static",static_map,S);
    dw_supply_maps(shade_map,static_map,count);
    return 1;
}
void dw_maps_free(void) {
    dw_supply_maps(NULL,NULL,0);
    dw_supply_ac(NULL,NULL,0);
    free(index_map);index_map=NULL;
    free(masks);masks=NULL;masks_used=masks_cap=0;ac_enabled=ac_error=0;
    free(state); free(rows); free(shade_map); free(static_map);
    state=NULL; rows=NULL; shade_map=NULL; static_map=NULL; capacity=count=0;
}
