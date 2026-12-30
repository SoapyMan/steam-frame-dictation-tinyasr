#include "app.h"
#include "tinyasr.h"
#include "tinylid.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// With several languages in --lang, tinylid picks one for each phrase. Its pick is right far more often than its
// probability suggests (0.4 to 0.7 is usual for a few words), so only a pick below this one gives way to the language
// of the phrase before. A phrase that gives no text in one of the two is tried in the other.
#define MIN_PROBABILITY 0.3f

static TinylidModel *lid;
static char language[32]; // of the last phrase; at first the first one of --lang

void backend_quiet(void) {}

static bool read_file(const char *path, struct bytes *b) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return false; }
    uint8_t buf[65536]; size_t r;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) bytes_append(b, buf, r);
    fclose(f);
    return true;
}

static bool load_lid(app *a) {
    struct bytes model = {0}, vad = {0};
    bool ok = false;
    if (read_file(a->lid_model, &model) && read_file(a->vad_model, &vad)) {
        lid = tinylid_load(model.p, model.n);
        ok = lid && tinylid_set_vad(lid, vad.p, vad.n) == 0;
        if (!ok) fprintf(stderr, "failed to load tinylid model: %s\n", a->lid_model);
        else tinylid_set_threads(lid, a->asr_threads > 1 ? (uint32_t)a->asr_threads : 1);
    }
    bytes_free(&model); bytes_free(&vad);
    return ok;
}

// Sets the language for a phrase. other: the one to try if that gives no text, or "".
static void pick_language(app *a, const float *pcm, size_t n, char other[32]) {
    char found[32]; float p = 0;
    other[0] = 0;
    double t0 = monotonic_s();
    if (tinylid_detect(lid, pcm, n, a->lang, found, sizeof(found), &p) != 1) return;
    bool same = !strcmp(found, language), keep = !same && p < MIN_PROBABILITY;
    fprintf(stderr, "language: %s (%.2f)%s%s in %.3fs\n", found, p, keep ? ", unsure: trying first " : "", keep ? language : "", monotonic_s() - t0);
    if (same) return;
    snprintf(other, 32, "%s", keep ? found : language);
    if (!keep) snprintf(language, sizeof(language), "%s", found);
}

bool backend_load(app *a) {
    char err[512] = "";
    fprintf(stderr,"provider: tinyasr %u\n", tinyasr_version());
    fprintf(stderr,"Loading TinyASR model once: %s\n", a->asr_model);
    a->asr_models = tinyasr_load_file(a->asr_model, a->vad_model, err, sizeof(err));
    if (!a->asr_models) { fprintf(stderr,"failed to load tinyasr model: %s\n", err); return false; }
    tinyasr_set_threads(a->asr_models, a->asr_threads > 1 ? (uint32_t)a->asr_threads : 1);

    // Reject a bad --lang at startup rather than at the first phrase.
    int count = 0;
    for (const char *p = a->lang;; count++) {
        size_t n = strcspn(p, ",");
        char one[32];
        snprintf(one, sizeof(one), "%.*s", (int)n, p);
        tinyasr_file *f = tinyasr_file_new(a->asr_models, one, 0, err, sizeof(err));
        if (!f) { fprintf(stderr,"tinyasr language '%s': %s\n", one, err); return false; }
        tinyasr_file_free(f);
        if (!count) snprintf(language, sizeof(language), "%s", one);
        if (!p[n]) { count++; break; }
        p += n + 1;
    }
    if (count > 1 && !load_lid(a)) return false;
    fprintf(stderr,"tinyasr settings: lang=%s%s threads=%d\n", a->lang, count > 1 ? " (detected per phrase)" : "", a->asr_threads);
    return true;
}

void backend_free(app *a) {
    tinyasr_free(a->asr_models); a->asr_models = NULL;
    tinylid_free(lid); lid = NULL;
}

// Appends the words of [{"text":"..","start":..,"end":..[,"join":true]},..]. tinyasr writes "text" first and
// escapes only quotes, backslashes and control characters (\u00XX).
static void append_words(struct bytes *out, const char *json) {
    static const char key[] = "{\"text\":\"";
    const char *p = json;
    while ((p = strstr(p, key))) {
        p += sizeof(key) - 1;
        const char *end = p;
        while (*end && *end != '"') end += (*end == '\\' && end[1]) ? 2 : 1;
        const char *close = strchr(end, '}');
        const char *join = strstr(end, "\"join\":true");
        if (out->n && !(join && close && join < close)) bytes_append(out, " ", 1);
        while (p < end) {
            char c = *p++;
            if (c == '\\') {
                c = *p++;
                if (c == 'u') { c = ' '; p = end - p >= 4 ? p + 4 : end; }
            }
            bytes_append(out, &c, 1);
        }
    }
}

static char *transcribe_in(app *a, const char *lang, const float *pcm, size_t n) {
    char err[512] = "";
    tinyasr_file *f = tinyasr_file_new(a->asr_models, lang, 0, err, sizeof(err));
    if (!f) { fprintf(stderr,"tinyasr: %s\n", err); return strdup(""); }
    if (dictionary_hints() && a->dict_score > 0) tinyasr_file_set_context(f, dictionary_hints(), NULL, NULL, (float)a->dict_score);
    struct bytes out = {0};
    const char *words;
    tinyasr_file_push(f, pcm, n);
    tinyasr_file_finish(f);
    while ((words = tinyasr_file_next(f))) append_words(&out, words);
    tinyasr_file_free(f);

    char nul = 0; bytes_append(&out, &nul, 1);
    char *trimmed = trim_dup((char *)out.p);
    bytes_free(&out);
    return trimmed;
}

char *backend_transcribe(app *a, const uint8_t *pcm, size_t n) {
    size_t samples = n / 2;
    float *f32 = malloc((samples ? samples : 1) * sizeof(float));
    if (!f32) return strdup("");
    const int16_t *s16 = (const int16_t *)pcm;
    for (size_t i = 0; i < samples; i++) f32[i] = (float)s16[i] / 32768.0f;

    char other[32] = "";
    if (lid) pick_language(a, f32, samples, other);
    char *text = transcribe_in(a, language, f32, samples);
    if (!*text && other[0]) {
        free(text);
        text = transcribe_in(a, other, f32, samples);
        if (*text) { fprintf(stderr, "language: %s after all\n", other); snprintf(language, sizeof(language), "%s", other); }
    }
    free(f32);
    return dictionary_apply(text);
}
