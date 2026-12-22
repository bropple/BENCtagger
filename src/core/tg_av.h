/*
 * BENCtagger - libav handles that let go of themselves
 */

#ifndef TG_AV_H
#define TG_AV_H

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <memory>
#include <string>

namespace tg {

struct AvFree {
    void operator()(AVFormatContext *c) const { avformat_close_input(&c); }
    void operator()(AVCodecContext *c) const { avcodec_free_context(&c); }
    void operator()(AVFrame *f) const { av_frame_free(&f); }
    void operator()(AVPacket *p) const { av_packet_free(&p); }
    void operator()(SwsContext *s) const { sws_freeContext(s); }
    void operator()(SwrContext *s) const { swr_free(&s); }
    void operator()(AVAudioFifo *f) const { av_audio_fifo_free(f); }
};
template <class T> using Av = std::unique_ptr<T, AvFree>;

/* Not av_err2str, which is a C compound literal and not C++. */
inline std::string avError(int rc)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(rc, buf, sizeof buf);
    return buf;
}

} /* namespace tg */

#endif /* TG_AV_H */
