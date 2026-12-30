/* Single-channel, local-file bridge. Keep the encoder's display ordinal
 * independent of the source clock, including gaps at clip boundaries. */
#include "dw_media.h"
#include "digiworld_version.h"
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
#include <libavutil/sha.h>
#include <libswscale/swscale.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <io.h>

typedef struct {
    AVFormatContext *file;
    AVCodecContext *codec;
    AVFrame *frame;
    AVPacket *pkt;
    SwsContext *sws;
    int drain;
} Reader;
typedef struct {
    int dst;
    int64_t last, anchor_pts;
    unsigned since_anchor;
    int have_anchor;
} CopyStream;
typedef struct {
    const char *src, *dst;
    char source[4096], temp[4096], utf8temp[4096];
    int video, audio, sub, only, failed, stopped, width, height, range, trc, prim, matrix;
    int count, capacity, supplied, written, repairs, opened, copying, limit;
    int64_t *ticks, inferred;
    AVRational fps, tb, sar;
    Reader reader;
    struct AVSHA *sha;
    AVFormatContext *out, *copy;
    AVPacket *pending;
    CopyStream *tracks;
} Media;
static Media m;
static int error(const char *what,int code) {
    char text[128]="";
    if (code < 0) av_strerror(code,text,sizeof text);
    fprintf(stderr,"DigiWorld: %s%s%s\n",what,code<0?" - ":"",text);
    return 0;
}
static int utf8(const char *src,char *dst) {
    wchar_t wide[4096];
    return MultiByteToWideChar(CP_ACP,MB_ERR_INVALID_CHARS,src,-1,wide,4096) &&
           WideCharToMultiByte(CP_UTF8,0,wide,-1,dst,4096,NULL,NULL);
}
static int suffix(const char *p,const char *ext) {
    size_t a=strlen(p),b=strlen(ext);
    return a>=b && !_stricmp(p+a-b,ext);
}
static int container(const char *path) {
    if (!path || !strcmp(path,"-") || !strcmp(path,"stdin")) return 0;
    if (suffix(path,".mkv") || suffix(path,".mp4") || suffix(path,".mov") || suffix(path,".m4v")) return 1;
    if (suffix(path,".yuv") || suffix(path,".y4m") || !strncmp(path,"\\\\.\\",4)) return 0;
    uint8_t sig[12];
    FILE *f=NULL;
    if (fopen_s(&f,path,"rb") || !f) return 0;
    size_t n=fread(sig,1,sizeof sig,f);
    fclose(f);
    return n==sizeof sig && (!memcmp(sig,"\x1a\x45\xdf\xa3",4) || !memcmp(sig+4,"ftyp",4));
}
int dw_input(void) { return m.src != NULL; }
int dw_mkv(void) { return m.dst != NULL; }
int dw_options(int *argc,char **args) {
    int out=1, dest=0, incompatible=0, selected=0, multi=0;
    const char *src=NULL;
    m.video=m.audio=m.sub=-1;
    for(int i=1;i<*argc;i++) {
        char *a=args[i];
        if(!strcmp(a,"--audit-planes")) {
            if(m.sha || !(m.sha=av_sha_alloc())) return 0;
            av_sha_init(m.sha,256); continue;
        }
        if(!strcmp(a,"--video-only")) { m.only=1; continue; }
        int *which=!strcmp(a,"--video-stream")?&m.video:
                   !strcmp(a,"--audio-stream")?&m.audio:
                   !strcmp(a,"--subtitle-stream")?&m.sub:NULL;
        if(which) {
            if(++i>=*argc || *which!=-1) return error("Missing or duplicate stream index",0);
            char *end;
            long x=strtol(args[i],&end,10);
            if(end==args[i] || *end || x<0 || x>65535) return error("Invalid absolute stream index",0);
            *which=(int)x; selected=1; continue;
        }
        if(!strcmp(a,"-nch") || !strcmp(a,"--channels") || !strcmp(a,"-c") || !strcmp(a,"--config") ||
           !strcmp(a,"--pass") || (!strcmp(a,"--passes") && i+1<*argc && strcmp(args[i+1],"1"))) incompatible=1;
        if(i+1<*argc && (!strcmp(a,"-i") || !strcmp(a,"--input"))) {
            if(src) multi=1;
            src=args[i+1];
        }
        if(i+1<*argc && (!strcmp(a,"-b") || !strcmp(a,"--output"))) {
            if(dest) multi=1;
            dest=out+1;
        }
        args[out++]=a;
    }
    args[out]=NULL; *argc=out;
    if(container(src)) {
        m.src=src;
        if(!utf8(src,m.source)) return error("Cannot convert input filename",0);
    }
    if(dest && dest<out && suffix(args[dest],".mkv")) {
        m.dst=args[dest];
        args[dest]="NUL"; // The actual writer opens only a new adjacent staging file.
    }
    if((m.src || m.dst) && (multi || incompatible))
        return error("Use one input, one output and one pass with direct CLI options",0);
    if(m.sha && !m.src) return error("Plane audit requires decoded H.264 input",0);
    if(selected && !m.src) return error("Stream selection needs a media input",0);
    if((m.only || m.audio>=0 || m.sub>=0) && !m.dst)
        return error("Track copy options require MKV output",0);
    if(m.only && (m.audio>=0 || m.sub>=0)) return error("Conflicting track options",0);
    if(m.src && dest && dest<out && !m.dst && strcmp(args[dest],"-") && strcmp(args[dest],"stdout")) {
        if(!suffix(args[dest],".ivf") && !suffix(args[dest],".obu"))
            return error("Choose .mkv, .ivf or .obu output",0);
        if(!_access(args[dest],0)) return error("Choose a new media output filename",0);
    }
    if(m.dst && !_access(m.dst,0)) return error("Output already exists. Choose a new MKV filename",0);
    return 1;
}
static int open_file(AVFormatContext **ctx) {
    AVDictionary *opts=NULL;
    av_dict_set(&opts,"protocol_whitelist","file",0);
    av_dict_set(&opts,"format_whitelist","matroska,webm,mov,mp4,m4a,3gp,3g2,mj2",0);
    int rc=avformat_open_input(ctx,m.source,NULL,&opts);
    av_dict_free(&opts);
    if(rc<0) return error("Cannot open local Matroska or MP4 input",rc);
    rc=avformat_find_stream_info(*ctx,NULL);
    return rc>=0 || error("Cannot read stream information",rc);
}
static int matches(AVFormatContext *file,int i,enum AVMediaType type) {
    return i>=0 && (unsigned)i<file->nb_streams && file->streams[i]->codecpar->codec_type==type;
}
static void end_reader(Reader *r) {
    avformat_close_input(&r->file);
    avcodec_free_context(&r->codec);
    av_frame_free(&r->frame);
    av_packet_free(&r->pkt);
    sws_freeContext(r->sws);
    memset(r,0,sizeof *r);
}
static int start_reader(Reader *r) {
    if(!open_file(&r->file)) return 0;
    if(m.video<0) {
        int best=-1;
        for(unsigned i=0;i<r->file->nb_streams;i++) {
            AVStream *s=r->file->streams[i];
            if(s->codecpar->codec_type!=AVMEDIA_TYPE_VIDEO || (s->disposition&AV_DISPOSITION_ATTACHED_PIC)) continue;
            if(best<0 || ((s->disposition&AV_DISPOSITION_DEFAULT) &&
                !(r->file->streams[best]->disposition&AV_DISPOSITION_DEFAULT))) best=(int)i;
        }
        m.video=best;
    }
    if(!matches(r->file,m.video,AVMEDIA_TYPE_VIDEO) ||
       (r->file->streams[m.video]->disposition&AV_DISPOSITION_ATTACHED_PIC) ||
       (m.audio>=0 && !matches(r->file,m.audio,AVMEDIA_TYPE_AUDIO)) ||
       (m.sub>=0 && !matches(r->file,m.sub,AVMEDIA_TYPE_SUBTITLE)))
        return error("Missing stream or incorrect stream type",0);
    AVStream *s=r->file->streams[m.video];
    if(s->codecpar->codec_id!=AV_CODEC_ID_H264) return error("This build decodes H.264 video only",0);
    const AVCodec *dec=avcodec_find_decoder(AV_CODEC_ID_H264);
    if(!dec || !(r->codec=avcodec_alloc_context3(dec)) || !(r->pkt=av_packet_alloc()) ||
       !(r->frame=av_frame_alloc())) return error("Decoder allocation failed",0);
    int rc=avcodec_parameters_to_context(r->codec,s->codecpar);
    if(rc<0) return error("H.264 parameters",rc);
    r->codec->thread_count=4;
    r->codec->pkt_timebase=s->time_base;
    r->codec->err_recognition=AV_EF_EXPLODE;
    rc=avcodec_open2(r->codec,dec,NULL);
    return rc>=0 || error("H.264 initialization",rc);
}
// Receive first to drain delayed frames. An input EOF sends exactly one flush.
static int next_frame(Reader *r) {
    for(;;) {
        int rc=avcodec_receive_frame(r->codec,r->frame);
        if(!rc) {
            if(r->frame->decode_error_flags || (r->frame->flags&AV_FRAME_FLAG_CORRUPT))
                return AVERROR_INVALIDDATA;
            return 1;
        }
        if(rc==AVERROR_EOF) return 0;
        if(rc!=AVERROR(EAGAIN) || r->drain) return rc;
        do {
            av_packet_unref(r->pkt);
            rc=av_read_frame(r->file,r->pkt);
        } while(rc>=0 && r->pkt->stream_index!=m.video);
        if(rc==AVERROR_EOF) {
            if(r->file->pb && r->file->pb->error<0) return r->file->pb->error;
            r->drain=1;
        } else if(rc<0) return rc;
        else if(r->pkt->flags&AV_PKT_FLAG_CORRUPT) return AVERROR_INVALIDDATA;
        rc=avcodec_send_packet(r->codec,r->drain?NULL:r->pkt);
        av_packet_unref(r->pkt);
        if(rc<0) return rc;
    }
}
static int convert(Reader *r,uint8_t *y,uint8_t *u,uint8_t *v) {
    AVFrame *f=r->frame;
    int size=m.width*m.height*2;
    if(!u) {u=y+size;v=u+size/4;}
    uint8_t *planes[4]={y,u,v,NULL};
    int strides[4]={m.width*2,m.width,m.width,0};
    if(f->width!=m.width || f->height!=m.height || f->color_range!=m.range ||
       f->colorspace!=m.matrix || f->color_primaries!=m.prim || f->color_trc!=m.trc ||
       (f->flags&AV_FRAME_FLAG_INTERLACED) ||
       (f->format!=AV_PIX_FMT_YUV420P && f->format!=AV_PIX_FMT_YUV420P10LE && f->format!=AV_PIX_FMT_YUVJ420P))
        return error("Unsupported or changing video format. Use progressive SDR 4:2:0",0);
    if(f->format==AV_PIX_FMT_YUV420P10LE) {
        for(int p=0;p<3;p++) for(int j=0;j<(p?m.height/2:m.height);j++)
            memcpy(planes[p]+j*strides[p], f->data[p]+j*f->linesize[p],strides[p]);
        return 1;
    }
    r->sws=sws_getCachedContext(r->sws,m.width,m.height,(enum AVPixelFormat)f->format,
        m.width,m.height,AV_PIX_FMT_YUV420P10LE,SWS_BICUBIC,NULL,NULL,NULL);
    if(!r->sws) return error("Pixel conversion setup failed",0);
    const int *coeff=sws_getCoefficients(SWS_CS_DEFAULT);
    int full=m.range==AVCOL_RANGE_JPEG;
    if(sws_setColorspaceDetails(r->sws,coeff,full,coeff,full,0,1<<16,1<<16)<0) return 0;
    return sws_scale(r->sws,(const uint8_t *const *)f->data,f->linesize,0,m.height,planes,strides)==m.height;
}

static int scan_media(EbConfig *cfg) {
    Reader *r=&m.reader;
    if(cfg->frames_to_be_skipped || cfg->buffered_input!=-1 || cfg->frames_to_be_encoded<0 ||
       cfg->frames_to_be_encoded>INT_MAX || (cfg->output_bit_depth && cfg->output_bit_depth!=10))
        return error("Direct input requires 10-bit output, no skipping and no buffered input",0);
    m.limit=(int)cfg->frames_to_be_encoded;
    if(!start_reader(r)) return 0;
    AVStream *s=r->file->streams[m.video];
    m.fps=av_guess_frame_rate(r->file,s,NULL);
    m.tb=s->time_base;
    if(m.fps.num<=0 || m.fps.den<=0 || av_q2d(m.fps)>240 || m.tb.num<=0 || m.tb.den<=0)
        return error("Invalid frame clock",0);
    int maps=cfg->config.static_background || cfg->config.shade_boost;
    int grain=cfg->grain_preservation;
    uint8_t *pic=NULL;
    int rc=0;
    fprintf(stderr,"DigiWorld: scanning presentation times for stream %d%s.\n",m.video,maps?" and static regions":"");
    while((!m.limit || m.count<m.limit) && (rc=next_frame(r))>0) {
        AVFrame *f=r->frame;
        if(!m.count) {
            m.width=f->width; m.height=f->height;
            m.range=f->color_range; m.matrix=f->colorspace; m.prim=f->color_primaries; m.trc=f->color_trc;
            m.sar=av_guess_sample_aspect_ratio(r->file,s,f);
            if(m.width<64 || m.height<64 || m.width>8192 || m.height>4320 || (m.width&1) || (m.height&1) ||
               m.trc==AVCOL_TRC_SMPTE2084 || m.trc==AVCOL_TRC_ARIB_STD_B67 ||
               av_frame_get_side_data(f,AV_FRAME_DATA_MASTERING_DISPLAY_METADATA) ||
               av_frame_get_side_data(f,AV_FRAME_DATA_CONTENT_LIGHT_LEVEL))
                return error("Unsupported dimensions or HDR metadata",0);
            if(grain && (m.width!=1920 || m.height!=1080 || m.range==AVCOL_RANGE_JPEG))
                return error("Grain preservation requires limited-range 1920x1080 input",0);
            if(maps || grain) {
                if(m.width!=1920 || m.height!=1080 || (maps && !dw_scan_begin(cfg)))
                    return error("Native static and shade modes require 1080p and AVX2",0);
                pic=av_malloc((size_t)m.width*m.height*3+AV_INPUT_BUFFER_PADDING_SIZE);
                if(!pic) return 0;
            }
        }
        int64_t t=f->best_effort_timestamp;
        if(t==AV_NOPTS_VALUE || (m.count && (t<=m.ticks[m.count-1] ||
           (dw_mkv() && av_rescale_q(t,m.tb,(AVRational){1,1000})<=
                         av_rescale_q(m.ticks[m.count-1],m.tb,(AVRational){1,1000})))) ||
           f->width!=m.width || f->height!=m.height || (f->flags&AV_FRAME_FLAG_INTERLACED) ||
           ((maps || grain) && (!convert(r,pic,NULL,NULL) ||
            (maps && !dw_scan_frame((const uint16_t *)pic)) ||
            (grain && !dw_grain_frame(cfg,(const uint16_t *)pic))))) {
            av_free(pic); return error("Invalid presentation clock, interlacing or failed map scan",0);
        }
        if(m.count==m.capacity) {
            if(m.capacity>=16777216) {av_free(pic); return error("Video exceeds timeline limit",0);}
            m.capacity=m.capacity?m.capacity*2:2048;
            int64_t *p=av_realloc_array(m.ticks,m.capacity,sizeof(*p));
            if(!p) {av_free(pic); return 0;}
            m.ticks=p;
        }
        m.ticks[m.count++]=t;
    }
    av_free(pic);
    if(rc<0 || !m.count || (m.limit && m.count!=m.limit) ||
       (!m.limit && s->nb_frames>0 && m.count!=s->nb_frames))
        return error("Damaged video or frame count mismatch",rc);
    if(!m.limit && r->file->duration>0 && r->file->start_time!=AV_NOPTS_VALUE &&
       r->file->duration+r->file->start_time-av_rescale_q(m.ticks[m.count-1],m.tb,AV_TIME_BASE_Q)>2000000)
        return error("Video ends over two seconds before the declared end. Check for truncation",0);
    if(m.limit && m.dst && !m.only) return error("For a frame-limited MKV, add --video-only to avoid untrimmed side tracks",0);
    end_reader(r);
    cfg->config.source_width=m.width; cfg->config.source_height=m.height;
    cfg->config.frame_rate_numerator=m.fps.num; cfg->config.frame_rate_denominator=m.fps.den;
    cfg->config.encoder_bit_depth=cfg->input_bit_depth=10;
    cfg->config.color_range=(EbColorRange)(m.range==AVCOL_RANGE_JPEG);
    if(m.prim!=AVCOL_PRI_UNSPECIFIED) cfg->config.color_primaries=(EbColorPrimaries)m.prim;
    if(m.matrix!=AVCOL_SPC_UNSPECIFIED) cfg->config.matrix_coefficients=(EbMatrixCoefficients)m.matrix;
    if(m.trc!=AVCOL_TRC_UNSPECIFIED) cfg->config.transfer_characteristics=(EbTransferCharacteristics)m.trc;
    cfg->frames_to_be_encoded=m.count;
    cfg->mmap.allow=false;
    fprintf(stderr,"DigiWorld: H.264 %dx%d, %d frames at %d/%d, %s range. %s\n",
        m.width,m.height,m.count,m.fps.num,m.fps.den,
        m.range==AVCOL_RANGE_JPEG?"full":m.range==AVCOL_RANGE_UNSPECIFIED?"assumed limited":"limited",
        m.dst?"Source display times retained.":"IVF/OBU uses a nominal frame clock.");
    return start_reader(r);
}
EbErrorType dw_probe(EbConfig *cfg) {
    return scan_media(cfg)?EB_ErrorNone:EB_ErrorBadParameter;
}
int dw_read(uint8_t *y,uint8_t *u,uint8_t *v) {
    if(m.supplied>=m.count) return 0;
    int rc=next_frame(&m.reader);
    if(rc!=1 || m.reader.frame->best_effort_timestamp!=m.ticks[m.supplied] ||
       !convert(&m.reader,y,u,v)) {
        m.stopped=1;
        return error("Decode changed after scan",rc);
    }
    if(m.sha) {
        size_t bytes=(size_t)m.width*m.height*2;
        av_sha_update(m.sha,y,bytes);
        av_sha_update(m.sha,u?u:y+bytes,bytes/4);
        av_sha_update(m.sha,v?v:y+bytes+bytes/4,bytes/4);
    }
    m.supplied++;
    return 1;
}
static int64_t video_time(int i,AVRational dest) {
    if(m.ticks && i<m.count) return av_rescale_q(m.ticks[i],m.tb,dest);
    if(m.ticks) return av_rescale_q(m.ticks[m.count-1],m.tb,dest)+av_rescale_q(1,av_inv_q(m.fps),dest);
    return av_rescale_q(i,av_inv_q(m.fps),dest);
}
static int side_streams(void) {
    if(!open_file(&m.copy)) return 0;
    AVFormatContext *src=m.copy;
    if(!matches(src,m.video,AVMEDIA_TYPE_VIDEO)) return 0;
    AVStream *v=m.out->streams[0],*old=src->streams[m.video];
    v->disposition=old->disposition;
    av_dict_copy(&v->metadata,old->metadata,0);
    av_dict_set(&v->metadata,"DURATION",NULL,0);
    av_dict_set(&v->metadata,"ENCODER",DIGIWORLD_BANNER,0);
    if(m.only) return 1;
    m.tracks=av_calloc(src->nb_streams,sizeof(*m.tracks));
    m.pending=av_packet_alloc();
    if(!m.tracks || !m.pending) return 0;
    for(unsigned i=0;i<src->nb_streams;i++) {
        AVStream *s=src->streams[i];
        enum AVMediaType kind=s->codecpar->codec_type;
        m.tracks[i].last=AV_NOPTS_VALUE;
        if(i==(unsigned)m.video) continue;
        if((kind==AVMEDIA_TYPE_AUDIO && m.audio>=0 && i!=(unsigned)m.audio) ||
           (kind==AVMEDIA_TYPE_SUBTITLE && m.sub>=0 && i!=(unsigned)m.sub)) continue;
        if(kind!=AVMEDIA_TYPE_AUDIO && kind!=AVMEDIA_TYPE_SUBTITLE && kind!=AVMEDIA_TYPE_ATTACHMENT) {
            fprintf(stderr,"DigiWorld: skipping additional video or data stream %u.\n",i);
            continue;
        }
        if(kind!=AVMEDIA_TYPE_ATTACHMENT &&
           avformat_query_codec(m.out->oformat,s->codecpar->codec_id,FF_COMPLIANCE_NORMAL)<=0) {
            fprintf(stderr,"DigiWorld: unsupported MKV stream %u (%s). Select compatible tracks or --video-only.\n",
                    i,avcodec_get_name(s->codecpar->codec_id)); return 0;
        }
        AVStream *d=avformat_new_stream(m.out,NULL);
        if(!d || avcodec_parameters_copy(d->codecpar,s->codecpar)<0) return 0;
        d->codecpar->codec_tag=0;
        d->time_base=s->time_base;
        d->disposition=s->disposition;
        av_dict_copy(&d->metadata,s->metadata,0);
        av_dict_set(&d->metadata,"DURATION",NULL,0);
        if(kind==AVMEDIA_TYPE_ATTACHMENT) {
            // Some sources store an absolute path in the attachment filename.
            const AVDictionaryEntry *e=av_dict_get(s->metadata,"filename",NULL,0);
            if(!e) return error("Unnamed attachment",0);
            const char *base=e->value;
            for(const char *q=base;*q;++q) if(*q=='/' || *q=='\\' || *q==':') base=q+1;
            if(!*base || !strcmp(base,".") || !strcmp(base,"..")) return error("Invalid attachment filename",0);
            if(av_dict_set(&d->metadata,"filename",base,0)<0) return 0;
        }
        m.tracks[i].dst=d->index;
        fprintf(stderr,"DigiWorld: copy stream %u (%s).\n",i,avcodec_get_name(s->codecpar->codec_id));
    }
    if(src->nb_chapters) {
        m.out->chapters=av_calloc(src->nb_chapters,sizeof(*m.out->chapters));
        if(!m.out->chapters) return 0;
        for(unsigned i=0;i<src->nb_chapters;i++) {
            AVChapter *c=av_mallocz(sizeof(*c));
            if(!c) return 0;
            *c=*src->chapters[i]; c->metadata=NULL;
            av_dict_copy(&c->metadata,src->chapters[i]->metadata,0);
            m.out->chapters[m.out->nb_chapters++]=c;
        }
    }
    m.copying=1;
    return 1;
}
int dw_prepare(EbConfig *cfg) {
    if(cfg->grain_preservation && ((!dw_input() && (!cfg->y4m_input || cfg->input_file_is_fifo)) ||
       cfg->config.source_width!=1920 || cfg->config.source_height!=1080 ||
       cfg->input_bit_depth!=10 || cfg->config.encoder_bit_depth!=10 ||
       cfg->config.encoder_color_format!=EB_YUV420 || cfg->config.color_range ||
       cfg->buffered_input!=-1 || cfg->frames_to_be_skipped || cfg->config.pass ||
       cfg->config.transfer_characteristics==16 || cfg->config.transfer_characteristics==18))
        return error("Grain preservation requires seekable 1080p limited SDR 4:2:0 media or 10-bit Y4M, single pass, no skipping or buffering",0);
    if(!dw_maps_bind(cfg)) return error("Cannot prepare maps for this input",0);
    if(cfg->grain_preservation && !dw_grain_finish(cfg)) return error("Cannot prepare grain events",0);
    if(!m.dst) return 1;
    if(!m.src) {
        m.width=cfg->config.source_width; m.height=cfg->config.source_height;
        m.fps=(AVRational){(int)cfg->config.frame_rate_numerator,(int)cfg->config.frame_rate_denominator};
        m.count=(int)cfg->frames_to_be_encoded;
        m.sar=(AVRational){1,1};
    }
    if(m.count<1 || m.fps.num<=0 || m.fps.den<=0 || cfg->config.pass || cfg->config.resize_mode ||
       cfg->config.superres_mode || cfg->config.encoder_color_format!=EB_YUV420)
        return error("MKV needs a known frame count and single-pass, unscaled 4:2:0 output",0);
    if(avformat_alloc_output_context2(&m.out,NULL,"matroska",NULL)<0) return error("Matroska unavailable",0);
    AVStream *s=avformat_new_stream(m.out,NULL);
    if(!s) return 0;
    s->avg_frame_rate=s->r_frame_rate=m.fps;
    s->time_base=(AVRational){1,1000};
    AVCodecParameters *par=s->codecpar;
    par->codec_id=AV_CODEC_ID_AV1; par->codec_type=AVMEDIA_TYPE_VIDEO;
    par->width=m.width; par->height=m.height;
    par->format=cfg->config.encoder_bit_depth==10?AV_PIX_FMT_YUV420P10LE:AV_PIX_FMT_YUV420P;
    par->sample_aspect_ratio=s->sample_aspect_ratio=m.sar;
    par->color_range=cfg->config.color_range?AVCOL_RANGE_JPEG:AVCOL_RANGE_MPEG;
    par->color_space=(enum AVColorSpace)cfg->config.matrix_coefficients;
    par->color_primaries=(enum AVColorPrimaries)cfg->config.color_primaries;
    par->color_trc=(enum AVColorTransferCharacteristic)cfg->config.transfer_characteristics;
    av_dict_set(&m.out->metadata,"ENCODED_BY",DIGIWORLD_BANNER,0);
    av_dict_set(&s->metadata,"ENCODER",DIGIWORLD_BANNER,0);
    if(m.src && !side_streams()) return 0;
    m.out->avoid_negative_ts=AVFMT_AVOID_NEG_TS_DISABLED;
    m.out->max_interleave_delta=500000;
    return 1;
}

// SVT emits one low-overhead temporal unit per displayed picture. Copy just
// the sequence header OBU into CodecPrivate. Keep the temporal unit intact.
static int sequence(AVCodecParameters *par,const uint8_t *p,size_t bytes) {
    size_t i=0;
    while(i<bytes) {
        size_t start=i;
        int h=p[i++];
        if((h&0x81) || !(h&2)) return 0;
        if(h&4) ++i;
        uint64_t len=0;
        for(unsigned j=0;;j++) {
            if(i>=bytes || j==8) return 0;
            unsigned x=p[i++];
            len|=(uint64_t)(x&127)<<(7*j);
            if(!(x&128)) break;
        }
        if(i>bytes || len>bytes-i) return 0;
        i+=(size_t)len;
        if(((h>>3)&15)==1) {
            if(i-start>INT_MAX) return 0;
            par->extradata=av_mallocz(i-start+AV_INPUT_BUFFER_PADDING_SIZE);
            if(!par->extradata) return 0;
            memcpy(par->extradata,p+start,i-start);
            par->extradata_size=(int)(i-start);
            return 1;
        }
    }
    return 0;
}
static int start_mux(const uint8_t *data,uint32_t bytes) {
    if(!sequence(m.out->streams[0]->codecpar,data,bytes)) return error("No AV1 sequence header",0);
    char name[4096];
    if(snprintf(name,sizeof name,"%s.%lu.part",m.dst,(unsigned long)GetCurrentProcessId())>=(int)sizeof name ||
       !utf8(name,m.utf8temp)) return error("Invalid output path",0);
    HANDLE h=CreateFileA(name,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(h==INVALID_HANDLE_VALUE) return error("Cannot reserve new output file",0);
    CloseHandle(h);
    strcpy_s(m.temp,sizeof m.temp,name);
    int rc=avio_open(&m.out->pb,m.utf8temp,AVIO_FLAG_WRITE);
    if(rc<0) return error("Cannot open Matroska output",rc);
    AVDictionary *opts=NULL;
    av_dict_set(&opts,"default_mode","passthrough",0);
    av_dict_set(&opts,"cluster_time_limit","1000",0);
    rc=avformat_write_header(m.out,&opts);
    av_dict_free(&opts);
    if(rc<0) return error("Matroska header",rc);
    m.opened=1;
    return 1;
}
// Keep one pending side packet. Feed packets by media time instead of
// buffering an entire soundtrack while waiting for the next video packet.
static int copy_until(int64_t ms) {
    while(m.copying) {
        AVPacket *p=m.pending;
        if(!p->buf && !p->size) {
            int rc=av_read_frame(m.copy,p);
            if(rc==AVERROR_EOF) {
                m.copying=0;
                return !m.copy->pb || m.copy->pb->error>=0;
            }
            if(rc<0) return error("Side track read",rc);
        }
        int input=p->stream_index;
        if(input<0 || (unsigned)input>=m.copy->nb_streams) return 0;
        CopyStream *t=&m.tracks[input];
        if(!t->dst) {av_packet_unref(p);continue;}
        AVRational tb=m.copy->streams[input]->time_base;
        const int missing=p->pts==AV_NOPTS_VALUE;
        int64_t due=p->pts;
        if(missing) {
            // Laced Matroska TrueHD can timestamp only the first access unit.
            // At 48 kHz each unit is 40 samples. Round once from that anchor.
            const AVCodecParameters *par=m.copy->streams[input]->codecpar;
            if(par->codec_id!=AV_CODEC_ID_TRUEHD || par->sample_rate!=48000 ||
               !t->have_anchor || t->since_anchor>=255 || strcmp(m.copy->iformat->name,"matroska,webm"))
                return error("Missing side track PTS",0);
            int64_t offset=av_rescale_q((t->since_anchor+1)*40,(AVRational){1,48000},tb);
            if(offset<0 || t->anchor_pts>INT64_MAX-offset) return error("Invalid TrueHD clock",0);
            due=t->anchor_pts+offset;
        }
        if(av_rescale_q(due,tb,(AVRational){1,1000})>ms) break;
        // A pending packet can be examined repeatedly before it becomes due.
        if(missing) {
            p->pts=due;
            ++t->since_anchor;
            ++m.inferred;
        } else {
            t->anchor_pts=due;
            t->have_anchor=1;
            t->since_anchor=0;
        }
        av_packet_rescale_ts(p,tb,m.out->streams[t->dst]->time_base);
        if(p->dts==AV_NOPTS_VALUE) p->dts=p->pts;
        if(t->last!=AV_NOPTS_VALUE && p->dts<t->last) {
            if(t->last-p->dts!=1 || m.copy->streams[input]->codecpar->codec_id!=AV_CODEC_ID_TRUEHD)
                return error("Unexpected timestamp reversal",0);
            fprintf(stderr,"DigiWorld: TrueHD stream %d held at %lld ms (1 ms reversal).\n",input,(long long)t->last);
            p->dts=t->last;
            if(p->pts<p->dts) p->pts=p->dts;
            m.repairs++;
        }
        t->last=p->dts;
        p->stream_index=t->dst;
        p->pos=-1;
        int rc=av_interleaved_write_frame(m.out,p);
        if(rc<0) return error("Copying audio or subtitle packet",rc);
    }
    return 1;
}
int dw_packet(const uint8_t *data,uint32_t bytes,int key) {
    if(m.failed) return 0;
    m.failed=1;
    if(!m.out || m.written>=m.count || bytes>INT_MAX) return error("Unexpected AV1 packet count",0);
    if(!m.opened && !start_mux(data,bytes)) return 0;
    AVRational tb=m.out->streams[0]->time_base;
    int64_t now=video_time(m.written,tb);
    if(!copy_until(now)) return 0;
    AVPacket *p=av_packet_alloc();
    if(!p || av_new_packet(p,(int)bytes)<0) { av_packet_free(&p); return error("Packet allocation",0); }
    memcpy(p->data,data,bytes);
    p->pts=p->dts=now;
    p->duration=video_time(m.written+1,tb)-now;
    p->stream_index=0;
    if(key || !m.written) p->flags|=AV_PKT_FLAG_KEY;
    int rc=av_interleaved_write_frame(m.out,p);
    av_packet_free(&p);
    if(rc<0) return error("Writing AV1 packet",rc);
    ++m.written;
    m.failed=0;
    return 1;
}
int dw_close(int success) {
    int ok=success && !m.stopped && !m.failed && (!m.src || (m.count && m.supplied==m.count));
    if(m.dst) {
        if(ok) ok=m.opened && m.written==m.count && copy_until(INT64_MAX) && av_write_trailer(m.out)>=0;
        if(m.out && m.out->pb) {
            if(m.out->pb->error<0) ok=0;
            if(avio_closep(&m.out->pb)<0) ok=0;
        }
        if(ok && m.inferred) fprintf(stderr,"DigiWorld: %lld grouped TrueHD timestamps filled.\n",(long long)m.inferred);
        if(ok) ok=MoveFileA(m.temp,m.dst)!=0;
        if(!ok) {
            if(*m.temp) DeleteFileA(m.temp);
            error("MKV was not finalized",0);
        } else fprintf(stderr,"DigiWorld: %d video packets muxed, %d TrueHD timestamp repairs.\n",m.written,m.repairs);
    }
    if(m.sha && ok) {
        uint8_t hash[32];
        av_sha_final(m.sha,hash);
        fprintf(stderr,"DigiWorld decoded SHA256 ");
        for(int j=0;j<32;j++) fprintf(stderr,"%02x",hash[j]);
        fprintf(stderr,"\n");
    }
    av_free(m.sha);
    end_reader(&m.reader);
    avformat_close_input(&m.copy);
    avformat_free_context(m.out);
    av_packet_free(&m.pending);
    av_free(m.tracks);
    av_free(m.ticks);
    dw_maps_free();
    return ok;
}
