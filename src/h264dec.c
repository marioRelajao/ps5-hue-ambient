#include "h264dec.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>

struct h264dec {
    AVCodecContext *ctx;
    AVPacket *pkt;
    AVFrame *frame;     /* newest picture handed out */
    AVFrame *scratch;   /* receive target: avcodec_receive_frame() clears it first */
    int warned_format;
};

h264dec *h264dec_open(int threads)
{
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
        ha_log("libavcodec was built without the H.264 decoder");
        return NULL;
    }
    h264dec *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->ctx = avcodec_alloc_context3(codec);
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    d->scratch = av_frame_alloc();
    if (!d->ctx || !d->pkt || !d->frame || !d->scratch) goto fail;

    d->ctx->thread_count = threads > 0 ? threads : 1;
    /* Slice threads only: frame threading would hold pictures back. */
    d->ctx->thread_type = FF_THREAD_SLICE;
    d->ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    d->ctx->flags2 |= AV_CODEC_FLAG2_FAST;
    /* Colours averaged over large boxes do not need deblocking. */
    d->ctx->skip_loop_filter = AVDISCARD_ALL;

    if (avcodec_open2(d->ctx, codec, NULL) < 0) goto fail;
    return d;

fail:
    h264dec_close(d);
    return NULL;
}

int h264dec_decode(h264dec *d, const uint8_t *data, size_t len, ha_frame *out)
{
    d->pkt->data = (uint8_t *)data;
    d->pkt->size = (int)len;
    int rc = avcodec_send_packet(d->ctx, d->pkt);
    d->pkt->data = NULL;
    d->pkt->size = 0;
    if (rc < 0 && rc != AVERROR(EAGAIN)) return -1;

    int got = 0;
    for (;;) {
        rc = avcodec_receive_frame(d->ctx, d->scratch);
        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) break;
        if (rc < 0) return -1;
        /* Keep the newest one if several come out. */
        av_frame_unref(d->frame);
        av_frame_move_ref(d->frame, d->scratch);
        got = 1;
    }
    if (!got) return 0;

    enum AVPixelFormat fmt = (enum AVPixelFormat)d->frame->format;
    if (fmt != AV_PIX_FMT_YUV420P && fmt != AV_PIX_FMT_YUVJ420P) {
        if (!d->warned_format) {
            ha_log("decoder gave pixel format %d, expected 8-bit 4:2:0", (int)fmt);
            d->warned_format = 1;
        }
        return 0;
    }
    out->width = d->frame->width;
    out->height = d->frame->height;
    out->y = d->frame->data[0];
    out->u = d->frame->data[1];
    out->v = d->frame->data[2];
    out->y_stride = d->frame->linesize[0];
    out->u_stride = d->frame->linesize[1];
    out->v_stride = d->frame->linesize[2];
    out->full_range = fmt == AV_PIX_FMT_YUVJ420P || d->frame->color_range == AVCOL_RANGE_JPEG;
    out->time_ms = ha_now_ms();
    return 1;
}

void h264dec_close(h264dec *d)
{
    if (!d) return;
    av_frame_free(&d->frame);
    av_frame_free(&d->scratch);
    av_packet_free(&d->pkt);
    avcodec_free_context(&d->ctx);
    free(d);
}
