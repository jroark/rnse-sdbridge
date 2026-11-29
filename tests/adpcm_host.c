/* aaviewer/adpcm.h on the host: a tone and noise through the encoder and
 * the decoder; the decoder follows the encoder exactly (the same
 * samples), and the error is that of 4-bit ADPCM (the signal to noise
 * ratio above 25 dB for a tone at -6 dB). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../aaviewer/adpcm.h"

int main(void)
{
    struct adpcm e = { 0, 0 }, d;
    unsigned char h[ADPCM_HEADER];
    int i, fails = 0;
    double sig = 0, err = 0;
    enum { N = 48000 };
    static short in[N], out[N];
    for (i = 0; i < N; i++)
        in[i] = (short)(16000 * sin(2 * M_PI * 1000 * i / 48000.0) + (rand() % 201 - 100));
    /* (A message's header in the middle, as the bridge writes one.) */
    adpcm_put_header(&e, h);
    adpcm_get_header(&d, h);
    for (i = 0; i < N; i++) {
        int code;
        if (i == N / 2) { /* (before its first sample, as the bridge) */
            adpcm_put_header(&e, h);
            adpcm_get_header(&d, h);
        }
        code = adpcm_encode(&e, in[i]);
        out[i] = (short)adpcm_decode(&d, code);
        if (out[i] != e.predictor)
            fails++;
    }
    for (i = 100; i < N; i++) {
        sig += (double)in[i] * in[i];
        err += (double)(in[i] - out[i]) * (in[i] - out[i]);
    }
    double snr = 10 * log10(sig / err);
    printf("%s adpcm: decoder follows the encoder (%d differ)\n", fails ? "FAIL" : "ok  ", fails);
    printf("%s adpcm: SNR %.1f dB\n", snr > 25 ? "ok  " : "FAIL", snr);
    printf("%s\n", fails || snr <= 25 ? "adpcm: FAILED" : "adpcm: all passed");
    return fails || snr <= 25;
}
