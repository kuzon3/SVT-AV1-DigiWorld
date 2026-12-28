// Only the native P6 animation profile supplies masks. Each row contains
// eligibility followed by the subset selected by the Follow detector.
#include <intrin.h>
#include "coefficients.h"
#include "cabac_context_model.h"
static inline bool ac_selected(const DwAcFrame *a,int x,int y,int w,int h,int follow_mask) {
    if (!a->mask || x<0 || y<0 || x+w>1920 || y+h>1080) return false;
    int t=((y+h/2)>>4)*120+((x+w/2)>>4);
    return (a->mask[follow_mask*DW_AC_MASK+(t>>3)] & (1u<<(t&7)))!=0;
}
// Bound tracking by live picture, never by the length of the input.
// When the list is full, skip further retries and use normal coding.
static bool ac_remember(DwAcFrame *a,int x,int y,int w,int h,int end,
                        const int32_t *q,const uint16_t *rec,bool paired) {
    long i;
    do {
        i=a->count;
        if(i>=DW_AC_LIMIT)return false;
    } while(_InterlockedCompareExchange(&a->count,i+1,i)!=i);
    DwAcEdit *m=&a->edits[i];
    m->x=x;m->y=y;m->w=w;m->h=h;m->end=end;m->paired=paired;
    memcpy(m->levels,q,w*h*sizeof(*q));
    for(int k=0;k<h;k++)m->right[k]=rec[k*w+w-1];
    memcpy(m->bottom,rec+(h-1)*w,2*w);
    _InterlockedExchange(&m->ready,1);
    return true;
}
static bool ac_shared_edge(DwAcFrame *a,int x,int y,int w,int h){
    for(int j=0;j<a->count;j++){
        DwAcEdit *m=&a->edits[j];
        if(!_InterlockedCompareExchange(&m->ready,1,1)||!m->paired)continue;
        if((x==m->x+m->w && y<m->y+m->h && y+h>m->y) ||
           (y==m->y+m->h && x<m->x+m->w && x+w>m->x))return true;
    }
    return false;
}
static bool ac_outer_ok(const uint16_t *s,int ss,const uint16_t *a,const uint16_t *b,int w,int h){
    int out=0,delta=0,drift=0,halo=0,grad=0;
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int j=y*w+x,k=y*ss+x,e=a[j]-s[k],f=b[j]-s[k];
        if(x==w-1||y==h-1){out+=abs(e)-abs(f);delta+=abs(e-f);drift+=f-e;}
        if(x>=3 && x<w-3 && y>=3 && y<h-3)continue;
        halo+=abs(e)-abs(f);
        if(x)grad+=abs(e-a[j-1]+s[k-1])-abs(f-b[j-1]+s[k-1]);
        if(y)grad+=abs(e-a[j-w]+s[k-ss])-abs(f-b[j-w]+s[k-ss]);
    }
    return out>=0 && halo>=0 && grad>=0 && grad<=halo && abs(drift)*4<=delta;
}
static inline int ac_original_edges(DwAcFrame *a,int x,int y,int nt,int nl,uint16_t *top,uint16_t *left){
    int touched=0;
    for(int j=0;j<a->count;j++){
        DwAcEdit *m=&a->edits[j];if(!_InterlockedCompareExchange(&m->ready,1,1))continue;
        if(m->y+m->h==y)for(int k=0;k<m->w;k++){
            int i=m->x+k-x+1;
            if(i>=0 && i<=nt && top[i]!=m->bottom[k]){
                top[i]=m->bottom[k];if(i==0)left[0]=top[i];touched=1;
            }
        }
        if(m->x+m->w==x)for(int k=0;k<m->h;k++){
            int i=m->y+k-y+1;
            if(i>=0 && i<=nl && left[i]!=m->right[k]){
                left[i]=m->right[k];if(i==0)top[0]=left[i];touched=1;
            }
        }
    }
    return touched;
}

typedef struct {
    const TranLow *q,*prev;
    int32_t rate,prior;
    uint32_t key,pk;
    uint16_t end,pe;
} PoseCache;
static PoseCache pose_save(const ModeDecisionContext *m) {
    PoseCache s={m->rdoq_rate_qcoeff,m->rdoq_rate_prev_qcoeff,m->rdoq_rate,m->rdoq_rate_prev,
        m->rdoq_rate_key,m->rdoq_rate_prev_key,m->rdoq_rate_eob,m->rdoq_rate_prev_eob};
    return s;
}
static void pose_restore(ModeDecisionContext *m,PoseCache s){
    m->rdoq_rate_qcoeff=s.q;m->rdoq_rate_prev_qcoeff=s.prev;
    m->rdoq_rate=s.rate;m->rdoq_rate_prev=s.prior;
    m->rdoq_rate_key=s.key;m->rdoq_rate_prev_key=s.pk;
    m->rdoq_rate_eob=s.end;m->rdoq_rate_prev_eob=s.pe;
}
static int pose_preview(const uint16_t *p,int ps,int32_t *dq,uint16_t end,TxSize tx,TxType ty,uint16_t *rec) {
    int w=tx_size_wide[tx],h=tx_size_high[tx];
    if(!end){
        for(int y=0;y<h;y++)memcpy(rec+y*w,p+y*ps,w*sizeof(*rec));
        return 1;
    }
    return svt_aom_inv_transform_recon(dq,CONVERT_TO_BYTEPTR((uint16_t*)p),ps,
        CONVERT_TO_BYTEPTR(rec),w,tx,EB_TEN_BIT,ty,PLANE_TYPE_Y,end,0)==EB_ErrorNone;
}
static int pose_step(int d,int v,int l,int r){
    if(abs(d)>8)return 0;
    if(abs(v)>=16 && abs(v-d)>=16)return 2;
    return abs(d)<=4 && abs(v)>=3 && abs(v)>=abs(d)+2 && abs(l)<=2 && abs(r)<=2;
}
// Positive squared-error and line gains are required. Reject new steps,
// larger tail counts and a worse aggregate gradient.
static int pose_check(const uint16_t *s,int ss,const uint16_t *a,const uint16_t *b,int w,int h){
    int64_t gain=0;
    int grad=0,line=0,tail=0;
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int j=y*w+x,k=y*ss+x,ea=a[j]-s[k],eb=b[j]-s[k];
        gain+=ea*ea-eb*eb;
        tail+=(abs(eb)>=16)-(abs(ea)>=16);
        for(int d=0;d<2;d++){
            int t=d?y:x,n=d?h:w,u=d?w:1,q=d?ss:1;
            if(!t)continue;
            int src=s[k]-s[k-q],v=a[j]-a[j-u],z=b[j]-b[j-u];
            int diff=abs(v-src)-abs(z-src);
            grad+=diff;
            if(abs(src)>=32)line+=diff;
            if(abs(src)>8)continue;
            int old=pose_step(src,v,t>1?a[j-u]-a[j-2*u]:0,t+1<n?a[j+u]-a[j]:0);
            int now=pose_step(src,z,t>1?b[j-u]-b[j-2*u]:0,t+1<n?b[j+u]-b[j]:0);
            if(now && (now>old || v*z<0 || abs(z)>abs(v)+1))return 3;
        }
    }
    return gain<=0||grad<0||line<=0||tail>0?2:0;
}
static int ac_gain(const uint16_t *s,int ss,const uint16_t *a,const uint16_t *b,int w,int h){
    if(pose_check(s,ss,a,b,w,h)||!ac_outer_ok(s,ss,a,b,w,h))return 0;
    int gain=0;
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int j=y*w+x,k=y*ss+x,e=a[j]-s[k],f=b[j]-s[k];
        gain+=e*e-f*f;
    }
    return gain;
}
// Keep DC, EOB, the signalled Q and the clipped coefficient context fixed.
static int ac_single(PictureControlSet *pcs,int x,int y,const uint16_t *s,int ss,
                     const uint16_t *pred,int ps,TxSize tx,TxType ty,
                     int32_t *orig,int32_t *deq,int end,const int32_t *alt,const int32_t *adq,int last){
    if(end<2 || last<2 || ty!=DCT_DCT || pcs->ppcs->temporal_layer_index<4)return 0;
    const int w=tx_size_wide[tx],h=tx_size_high[tx];
    const int16_t *scan=get_scan_order(tx,ty)->scan;
    int edits[16],n=0,total=0;
    for(int i=0;i<end;i++){
        int p=scan[i];total+=abs(orig[p]);
        if(!i||i>=last||n>=16||orig[p]==alt[p]||(i==end-1&&!alt[p]))continue;
        if(abs(abs(alt[p])-abs(orig[p]))==1)edits[n++]=p;
    }
    DECLARE_ALIGNED(64,uint16_t,rec[2][256]);
    if(!n||!pose_preview(pred,ps,deq,(uint16_t)end,tx,ty,rec[0]))return 0;
    int best=0,pick=-1,tries=0;
    for(int i=0;i<n && tries<12;i++){
        int u=edits[i],diff=abs(alt[u])-abs(orig[u]);
        if(MIN(total,COEFF_CONTEXT_MASK)!=MIN(total+diff,COEFF_CONTEXT_MASK))continue;
        tries++;
        int old=deq[u];deq[u]=adq[u];
        int ok=pose_preview(pred,ps,deq,(uint16_t)end,tx,ty,rec[1]);
        deq[u]=old;
        if(ok){
            int gain=ac_gain(s,ss,rec[0],rec[1],w,h);
            if(gain>best){best=gain;pick=u;}
        }
    }
    if(pick<0)return 0;
    if(tx==TX_16X16&&!ac_remember(&pcs->ac,x,y,w,h,end,orig,rec[0],false))return 0;
    orig[pick]=alt[pick];deq[pick]=adq[pick];
    return 1;
}
// Follow ranks four alternatives and evaluates up to six pairs.
typedef struct {int p,q,d,err;} AcLevel;
static int ac_pair(PictureControlSet *pcs,int qindex,int ox,int oy,
          const uint16_t *s,int ss,const uint16_t *pred,int ps,TxSize tx,TxType ty,
          int32_t *orig,int32_t *deq,int end,const int32_t *alt,const int32_t *adq,int last,const int32_t *coeff) {
    int w=tx_size_wide[tx],h=tx_size_high[tx];
    if(pcs->ppcs->temporal_layer_index<4 || end<3 || !ac_selected(&pcs->ac,ox,oy,w,h,1))return 0;
    const int16_t *scan=get_scan_order(tx,ty)->scan;
    const QuantizationParams *params=&pcs->ppcs->frm_hdr.quantization_params;
    int index=pcs->ppcs->frm_hdr.delta_q_params.delta_q_present?qindex:params->base_q_idx;
    index=CLIP3(0,255,index+params->delta_q_ac[0]);
    const int step=pcs->scs->enc_ctx->deq_bd.y_dequant_qtx[index][1];
    const QmVal *iq=(params->using_qmatrix && ty<IDTX)?pcs->ppcs->giqmatrix[params->qm[0]][0][tx]:NULL;
    AcLevel lev[4]; int n=0,total=abs(orig[0]);
    for(int j=1;j<end;j++){
        int p=scan[j],a=orig[p],v=0;
        int d=iq?((iq[p]*step+(1<<(AOM_QM_BITS-1)))>>AOM_QM_BITS):step;
        total+=abs(a);
        if(d<=0 || deq[p]!=a*d || (j<last && adq[p]!=alt[p]*d)){return 0;}
        {
            // Include rounding alternatives even where both rate searches kept zero.
            int err=coeff[p]-deq[p];
            if(!err || 10*abs(err)<d)continue;
            v=a+(err>0?1:-1);
        }
        if(abs(v-a)!=1 || (j==end-1 && !v) || abs(v)>=4096 || abs(v*d)>=131072)continue;
        AcLevel item={p,v,v*d,abs(coeff[p]-v*d)-abs(coeff[p]-deq[p])};
        int k=n;
        while(k && item.err<lev[k-1].err){if(k<4)lev[k]=lev[k-1];--k;}
        if(k<4){lev[k]=item;if(n<4)n++;}
    }
    if(n<2)return 0;

    DECLARE_ALIGNED(64,uint16_t,rec[2][256]);
    if(!pose_preview(pred,ps,deq,(uint16_t)end,tx,ty,rec[0]))return 0;
    int best=0,bi=-1,bj=-1;
    for(int i=1;i<n;i++)for(int j=0;j<i;j++){
        int u=lev[i].p,v=lev[j].p;
        int diff=abs(lev[i].q)+abs(lev[j].q)-abs(orig[u])-abs(orig[v]);
        if(MIN(total,COEFF_CONTEXT_MASK)!=MIN(total+diff,COEFF_CONTEXT_MASK))continue;
        int old=deq[u],old2=deq[v];deq[u]=lev[i].d;deq[v]=lev[j].d;
        int ok=pose_preview(pred,ps,deq,(uint16_t)end,tx,ty,rec[1]);
        deq[u]=old;deq[v]=old2;
        if(!ok)continue;
        int gain=ac_gain(s,ss,rec[0],rec[1],w,h);
        if(gain>best){best=gain;bi=i;bj=j;}
    }
    if(bi<0)return 0;
    AcLevel a=lev[bi],b=lev[bj];
    if(tx==TX_16X16&&!ac_remember(&pcs->ac,ox,oy,w,h,end,orig,rec[0],true))return 0;
    orig[a.p]=a.q;deq[a.p]=a.d;orig[b.p]=b.q;deq[b.p]=b.d;
    return 1;
}
