// 1080p 10-bit 4:2:0 only. All cell means share the denominator 64.
#include <stdint.h>
#include <immintrin.h>
#include <string.h>
enum { TILES=120*68, PIX=1920*1080 };
static __forceinline __m256i means(const uint16_t *p, int y) {
    // Each group is four rows of four means. Use each pair of rows twice at the bottom.
    __m128i r[4];
    for(int j=0;j<4;j++) {
        if(y) {
            __m256i a=_mm256_loadu_si256((const __m256i*)p);
            for(int l=1;l<4;l++) a=_mm256_add_epi16(a,_mm256_loadu_si256((const __m256i*)(p+1920*l)));
            __m128i b=_mm_hadd_epi16(_mm256_castsi256_si128(a),_mm256_extracti128_si256(a,1));
            r[j]=_mm_hadd_epi16(b,b);
            p+=4*1920;
        } else {
            __m128i a=_mm_add_epi16(_mm_loadu_si128((const __m128i*)p),_mm_loadu_si128((const __m128i*)(p+960)));
            r[j]=_mm_slli_epi16(_mm_hadd_epi16(a,a),2);
            p+=2*960;
        }
    }
    return _mm256_set_m128i(_mm_unpacklo_epi64(r[2],r[3]),_mm_unpacklo_epi64(r[0],r[1]));
}
static __forceinline int total(__m256i v) {
    __m128i a=_mm_add_epi32(_mm256_castsi256_si128(v),_mm256_extracti128_si256(v,1));
    a=_mm_hadd_epi32(a,a);
    return _mm_cvtsi128_si32(_mm_hadd_epi32(a,a));
}
static __forceinline int match(__m256i a,const int16_t *b) {
    __m256i d=_mm256_sub_epi16(a,_mm256_loadu_si256((const __m256i*)b));
    if(_mm256_movemask_epi8(_mm256_cmpgt_epi16(_mm256_abs_epi16(d),_mm256_set1_epi16(384))))return 0;
    return total(_mm256_madd_epi16(d,d))<=36*4096;
}
void dw_tile_step(const uint16_t *p,int16_t *prev,int16_t *anchor,
                               uint16_t *age,uint8_t *kind,int first) {
    int changed=0;
    for(int i=0;i<TILES;i++) {
        int row=i/120,col=i%120,x=col*16,y=row*16;
        int adj=!first,same=!first,k=0;
        for(int c=0;c<3;c++) {
            const uint16_t *src=c?p+PIX+(c-1)*PIX/4+(y/2)*960+x/2:p+y*1920+x;
            // The last tile starts at y=1072 and duplicates rows 1072..1079.
            __m256i v;
            if(row==67) {
                int stride=c?960:1920,sz=c?8:16;
                uint16_t tmp[256];
                for(int q=0;q<sz;q++) memcpy(tmp+q*sz,src+(q%(sz/2))*stride,sz*2);
                int16_t out[16];
                for(int a=0;a<16;a++) {
                    int s=sz/4,t=0;
                    for(int h=0;h<s;h++)for(int w=0;w<s;w++)t+=tmp[(a/4*s+h)*sz+a%4*s+w];
                    out[a]=(int16_t)(c?t*4:t);
                }
                v=_mm256_loadu_si256((const __m256i*)out);
            } else v=means(src,c==0);
            __m256i u=_mm256_sub_epi16(v,_mm256_set1_epi16(8192));
            int sum=total(_mm256_madd_epi16(u,_mm256_set1_epi16(1)));
            int64_t dev=16LL*total(_mm256_madd_epi16(u,u))-(int64_t)sum*sum;
            int type=dev>=25*1048576?2:dev>=1048576;
            k=k<type?type:k;
            int off=48*i+16*c;
            adj=adj&&match(v,prev+off);
            same=same&&match(v,anchor+off);
            _mm256_storeu_si256((__m256i*)(prev+off),v);
        }
        kind[i]=(uint8_t)k;
        if(!adj)changed+=row==67?1:2;
        if(adj&&same)age[i]=(uint16_t)(age[i-TILES]+1);
        else {age[i]=1;memcpy(anchor+48*i,prev+48*i,96);}
    }
    if(!first && changed*10>=7*120*135) {
        memcpy(anchor,prev,TILES*96);
        for(int i=0;i<TILES;i++)age[i]=1;
    }
}
