#include "app.h"
#include "whisper.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void quiet_log_callback(enum ggml_log_level level, const char *text, void *user_data) {
    (void)level; (void)text; (void)user_data;
}

void backend_quiet(void) { whisper_log_set(quiet_log_callback, NULL); }

bool backend_load(app *a) {
    fprintf(stderr,"provider: libwhisper\n");
    fprintf(stderr,"Loading Whisper model once: %s\n", a->whisper_model);
    fprintf(stderr,"whisper settings: threads=%d audio_ctx=%d max_tokens=%d\n", a->whisper_threads, a->whisper_audio_ctx, a->whisper_max_tokens);
    struct whisper_context_params cparams = whisper_context_default_params();
    a->whisper_ctx = whisper_init_from_file_with_params(a->whisper_model, cparams);
    if(!a->whisper_ctx){fprintf(stderr,"failed to load whisper model\n"); return false;}
    return true;
}

void backend_free(app *a) { if(a->whisper_ctx) whisper_free(a->whisper_ctx); a->whisper_ctx=NULL; }

char *backend_transcribe(app *a, const uint8_t *pcm, size_t n, bool preview) {
    if (preview) return NULL; // too slow for that
    if (!a->whisper_ctx) return strdup("");
    size_t samples = n / 2;
    float *f32 = malloc(samples * sizeof(float));
    if (!f32) return strdup("");
    const int16_t *s16 = (const int16_t *)pcm;
    for (size_t i = 0; i < samples; i++) f32[i] = (float)s16[i] / 32768.0f;

    struct whisper_full_params p = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    p.n_threads = a->whisper_threads;
    p.language = a->lang;
    p.translate = false;
    p.no_context = true;
    p.no_timestamps = true;
    p.single_segment = true;
    p.audio_ctx = a->whisper_audio_ctx;
    p.max_tokens = a->whisper_max_tokens;
    p.print_special = false;
    p.print_progress = false;
    p.print_realtime = false;
    p.print_timestamps = false;
    p.suppress_blank = true;
    p.temperature = 0.0f;
    p.temperature_inc = 0.0f;

    int rc = whisper_full(a->whisper_ctx, p, f32, (int)samples);
    free(f32);
    if (rc != 0) return strdup("");

    struct bytes out = {0};
    int nseg = whisper_full_n_segments(a->whisper_ctx);
    for (int i = 0; i < nseg; i++) {
        const char *t = whisper_full_get_segment_text(a->whisper_ctx, i);
        if (t && *t) {
            if (out.n) bytes_append(&out, " ", 1);
            bytes_append(&out, t, strlen(t));
        }
    }
    char nul = 0; bytes_append(&out, &nul, 1);
    char *trimmed = trim_dup((char *)out.p);
    bytes_free(&out);
    return trimmed;
}
