/* IMA ADPCM, 4 bits a sample, for the phone's sound between the bridge
 * and the viewer (aalink.h, AALINK_SOUND_*_ADPCM): the bridge encodes,
 * the viewer decodes.  One header for both (plain C, no library), so
 * that the two can never disagree.
 *
 * A message: for each channel its state before its first sample (the
 * predictor, 16 bits little-endian, then the step index, then a zero),
 * then the samples' codes.  Stereo: a byte a frame, the left channel's
 * code in the low four bits, the right's in the high.  Mono: two
 * samples a byte, the first in the low four bits (a message of an odd
 * number of samples ends with a code that is no sample's). */
#ifndef ADPCM_H
#define ADPCM_H

#define ADPCM_HEADER 4                       /* bytes a channel */

static const short adpcm_steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
};
static const signed char adpcm_index_step[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

struct adpcm {
    int predictor;                           /* the last sample made */
    int index;                               /* into adpcm_steps */
};

/* A code's sample, the state moved on: the same arithmetic for both
 * sides (the encoder takes this to follow what the decoder makes). */
static inline int adpcm_decode(struct adpcm *s, int code)
{
    int step = adpcm_steps[s->index], diff = step >> 3;
    if (code & 4)
        diff += step;
    if (code & 2)
        diff += step >> 1;
    if (code & 1)
        diff += step >> 2;
    if (code & 8)
        s->predictor -= diff;
    else
        s->predictor += diff;
    if (s->predictor > 32767)
        s->predictor = 32767;
    else if (s->predictor < -32768)
        s->predictor = -32768;
    s->index += adpcm_index_step[code & 15];
    if (s->index < 0)
        s->index = 0;
    else if (s->index > 88)
        s->index = 88;
    return s->predictor;
}

/* A sample's code (the state moved on as the decoder will move it). */
static inline int adpcm_encode(struct adpcm *s, int sample)
{
    int step = adpcm_steps[s->index], diff = sample - s->predictor, code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }
    if (diff >= step) {
        code |= 4;
        diff -= step;
    }
    step >>= 1;
    if (diff >= step) {
        code |= 2;
        diff -= step;
    }
    step >>= 1;
    if (diff >= step)
        code |= 1;
    (void)adpcm_decode(s, code);
    return code;
}

/* A channel's header (ADPCM_HEADER bytes) from its state, and back. */
static inline void adpcm_put_header(const struct adpcm *s, unsigned char *b)
{
    b[0] = (unsigned char)(s->predictor & 0xff);
    b[1] = (unsigned char)((s->predictor >> 8) & 0xff);
    b[2] = (unsigned char)s->index;
    b[3] = 0;
}

static inline void adpcm_get_header(struct adpcm *s, const unsigned char *b)
{
    s->predictor = (short)(b[0] | b[1] << 8);
    s->index = b[2] > 88 ? 88 : b[2];
}

#endif
