/* 中文：解码器及工作区都由内存账本分配。/ English: Account for the decoder and its scratch buffer in the memory ledger. */
#include "tts_decoder.h"
#include "memory_manager.h"
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3/minimp3.h"

struct tts_decoder {
    mp3dec_t decoder;
    mp3dec_scratch_t scratch;
    int16_t source[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int16_t output[2304];
    unsigned phase, previous_rate;
    int previous_sample;
};

_Static_assert(sizeof(tts_decoder_t) <= 32 * 1024, "TTS decoder exceeds its PSRAM budget");

tts_decoder_t *tts_decoder_create(void) {
    tts_decoder_t *decoder = mm_alloc(MM_OWNER_NETWORK, MM_POOL_PSRAM, sizeof(*decoder), 0, 768 * 1024);
    if (decoder) tts_decoder_reset(decoder);
    return decoder;
}
void tts_decoder_destroy(tts_decoder_t *decoder) { if (decoder) mm_free(decoder); }
void tts_decoder_reset(tts_decoder_t *decoder) {
    mp3dec_init(&decoder->decoder);
    decoder->phase = decoder->previous_rate = 0;
    decoder->previous_sample = 0;
}

size_t tts_decoder_frame(tts_decoder_t *decoder, const uint8_t *source, size_t len,
                         const int16_t **pcm, size_t *count) {
    mp3dec_frame_info_t frame = {0};
    int samples = mp3dec_decode_frame(&decoder->decoder, source, (int)len, decoder->source, &frame, &decoder->scratch);
    *pcm = decoder->output;
    *count = 0;
    if (samples <= 0 || frame.hz < 8000 || (frame.channels != 1 && frame.channels != 2)) return frame.frame_bytes;
    if ((size_t)samples > sizeof(decoder->source) / sizeof(decoder->source[0]) / (unsigned)frame.channels)
        return frame.frame_bytes;
    if (decoder->previous_rate != (unsigned)frame.hz) {
        decoder->phase = 0;
        decoder->previous_rate = frame.hz;
        decoder->previous_sample = decoder->source[0];
    }
    for (int i = 0; i < samples; ++i) {
        int sample = decoder->source[i * frame.channels];
        if (frame.channels == 2) sample = (sample + decoder->source[i * 2 + 1]) / 2;
        while (decoder->phase < 16000) {
            if (*count >= sizeof(decoder->output) / sizeof(decoder->output[0])) {
                *count = 0;
                tts_decoder_reset(decoder);
                return frame.frame_bytes;
            }
            decoder->output[(*count)++] = decoder->previous_sample +
                (sample - decoder->previous_sample) * (int)decoder->phase / 16000;
            decoder->phase += frame.hz;
        }
        decoder->phase -= 16000;
        decoder->previous_sample = sample;
    }
    return frame.frame_bytes;
}
