// Run ahead of the actual luma EC call. Reuse scratch that the real writer
// immediately initializes. No writes to the coded coefficients or decoder CDF.
static void dw_ac_mirror(PictureControlSet* pcs,EntropyCodingContext* ec,FRAME_CONTEXT* fc,
                       AomWriter *writer,int x,int y,TxSize tx,TxType ty,int end,int32_t* q) {
    DwAcFrame *a=&pcs->ac;
    if(!a->history || !end || get_txsize_entropy_ctx(tx)<TX_16X16 ||
       !writer->allow_update_cdf)return;

    int g=AOMMIN(TX_32X32,get_txsize_entropy_ctx(tx))-TX_16X16;
    DwAcEdit *edit=NULL;
    for(int i=0;i<a->count;i++)if(a->edits[i].ready && a->edits[i].x==x && a->edits[i].y==y){edit=&a->edits[i];break;}
    DwAcModel *m=&a->history->model[g];

    if(edit) {
        if(edit->w!=tx_size_wide[tx] || edit->h!=tx_size_high[tx])return;
        end=edit->end;if(!end)return;
        if(!a->history->active[g]) {
            memcpy(m->br,fc->coeff_br_cdf[TX_16X16+g][0],sizeof(m->br));
            memcpy(m->base,fc->coeff_base_cdf[TX_16X16+g][0],sizeof(m->base));
            a->history->active[g]=1;
        }
        q=edit->levels;
    }
    if(!a->history->active[g])return;
    const int bwl=get_txb_bwl(tx),width=get_txb_wide(tx),height=get_txb_high(tx);
    const int16_t *scan=get_scan_order(tx,ty)->scan;
    const TxClass cls=tx_type_to_class[ty];
    uint8_t *levels=set_levels(ec->levels_buf,width,height);
    if(end>1){
        svt_av1_txb_init_levels(q,width,get_levels_rows(scan,end,bwl,height,cls),levels);
        svt_av1_get_nz_map_contexts(levels,scan,end,tx,cls,ec->coeff_contexts);
    }
    for(int c=end-1;c>=0;c--){
        int pos=scan[c],v=abs(q[pos]);
        if(c!=end-1 && get_txsize_entropy_ctx(tx)<=TX_32X32)update_cdf(m->base[ec->coeff_contexts[pos]],AOMMIN(v,3),4);
        if(v>NUM_BASE_LEVELS){
            int br=end==1 ? 0 : get_br_ctx(levels,pos,bwl,cls);
            for(int j=0;j<COEFF_BASE_RANGE;j+=BR_CDF_SIZE-1){
                int k=AOMMIN(v-1-NUM_BASE_LEVELS-j,BR_CDF_SIZE-1);
                update_cdf(m->br[br],k,BR_CDF_SIZE);
                if(k<BR_CDF_SIZE-1)break;
            }
        }
    }
}
