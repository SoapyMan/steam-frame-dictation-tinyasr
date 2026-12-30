#include "app.h"
#include "tinyasr.h"
#include "tinylid.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// With several languages in --lang, tinylid picks one for each phrase. Its pick is right far more often than its
// probability suggests (0.4 to 0.7 is usual for a few words), so only a pick below this one gives way to the language
// of the phrase before. A phrase that gives no text in one of the two is tried in the other.
#define MIN_PROBABILITY 0.3f

// A word said alone ("Shine.") often comes out as nothing, depending on how it falls on the model's frames. A phrase
// that gives no text is tried again with these many samples of silence before it. Not all phrases get them: some
// come out worse that way.
#define MAX_SILENCE 8000
static const size_t silences[] = {0, MAX_SILENCE, 2400, 320};

// Quiet phrases are made louder: the loudest 50 ms get this RMS. Louder ones stay as they are.
#define MIN_LOUDNESS 0.06f
#define LOUDNESS_WINDOW 800 // samples

#define MAX_LANGUAGES 16
#define MAX_MODELS 48

// The languages of --lang, each with the model that recognizes it.
static struct { char code[32]; const tinyasr_models *model; } languages[MAX_LANGUAGES];
static int language_count;
static tinyasr_models *models[MAX_MODELS]; // NULL: not needed for these languages
static int model_count;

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
static void pick_language(app *a, const float *pcm, size_t n, char other[32], bool preview) {
    char found[32]; float p = 0;
    other[0] = 0;
    double t0 = monotonic_s();
    if (tinylid_detect(lid, pcm, n, a->lang, found, sizeof(found), &p) != 1) return;
    bool same = !strcmp(found, language), keep = !same && p < MIN_PROBABILITY;
    if (!preview) fprintf(stderr, "language: %s (%.2f)%s%s in %.3fs\n", found, p, keep ? ", unsure: trying first " : "", keep ? language : "", monotonic_s() - t0);
    if (same) return;
    snprintf(other, 32, "%s", keep ? found : language);
    if (!keep) snprintf(language, sizeof(language), "%s", found);
}

static bool has_language(const tinyasr_models *m, const char *lang, char *err, size_t err_len) {
    tinyasr_file *f = tinyasr_file_new(m, lang, 0, err, err_len);
    tinyasr_file_free(f);
    return f != NULL;
}

static bool load_model(app *a, const char *path) {
    char err[512] = "";
    if (model_count == MAX_MODELS) { fprintf(stderr,"too many models: %s\n", path); return false; }
    tinyasr_models *m = tinyasr_load_file(path, a->vad_model, err, sizeof(err));
    if (!m) { fprintf(stderr,"failed to load tinyasr model: %s: %s\n", path, err); return false; }
    tinyasr_set_threads(m, a->asr_threads > 1 ? (uint32_t)a->asr_threads : 1);
    models[model_count++] = m;
    return true;
}

static int is_model(const struct dirent *e) {
    size_t n = strlen(e->d_name);
    return n > 4 && !strcmp(e->d_name + n - 4, ".tzf");
}

// --asr-model: one model, or a directory of them.
static bool load_models(app *a) {
    struct dirent **found;
    int n = scandir(a->asr_model, &found, is_model, alphasort);
    if (n < 0) return load_model(a, a->asr_model);
    bool ok = n > 0;
    if (!n) fprintf(stderr,"no .tzf models in %s\n", a->asr_model);
    for (int i = 0; i < n; i++) {
        char path[4096];
        snprintf(path, sizeof(path), "%s/%s", a->asr_model, found[i]->d_name);
        ok = ok && load_model(a, path);
        free(found[i]);
    }
    free(found);
    return ok;
}

// Gives each language its model: of several that have it, the one with the most of these languages.
static bool assign_models(void) {
    int score[MAX_MODELS] = {0};
    bool used[MAX_MODELS] = {false};
    char err[512] = "";
    for (int m = 0; m < model_count; m++)
        for (int l = 0; l < language_count; l++) score[m] += has_language(models[m], languages[l].code, err, sizeof(err));
    for (int l = 0; l < language_count; l++) {
        int best = -1;
        for (int m = 0; m < model_count; m++)
            if ((best < 0 || score[m] > score[best]) && has_language(models[m], languages[l].code, err, sizeof(err))) best = m;
        if (best < 0) {
            fprintf(stderr,"no model for the language '%s'; there are:", languages[l].code);
            for (int m = 0; m < model_count; m++)
                for (uint32_t i = 0; i < tinyasr_lang_count(models[m]); i++) fprintf(stderr," %s", tinyasr_lang(models[m], i));
            fprintf(stderr,"\n");
            return false;
        }
        languages[l].model = models[best];
        used[best] = true;
    }
    for (int m = 0; m < model_count; m++) if (!used[m]) { tinyasr_free(models[m]); models[m] = NULL; }
    return true;
}

bool backend_load(app *a) {
    fprintf(stderr,"provider: tinyasr %u\n", tinyasr_version());
    for (const char *p = a->lang;;) {
        size_t n = strcspn(p, ",");
        if (language_count == MAX_LANGUAGES || n >= sizeof(languages[0].code)) { fprintf(stderr,"bad --lang: %s\n", a->lang); return false; }
        snprintf(languages[language_count++].code, sizeof(languages[0].code), "%.*s", (int)n, p);
        if (!p[n]) break;
        p += n + 1;
    }
    fprintf(stderr,"Loading TinyASR once: %s\n", a->asr_model);
    if (!load_models(a) || !assign_models()) return false;
    snprintf(language, sizeof(language), "%s", languages[0].code);
    if (language_count > 1 && !load_lid(a)) return false;
    fprintf(stderr,"tinyasr settings: lang=%s%s threads=%d\n", a->lang, language_count > 1 ? " (detected per phrase)" : "", a->asr_threads);
    return true;
}

void backend_free(app *a) {
    (void)a;
    for (int m = 0; m < model_count; m++) tinyasr_free(models[m]);
    model_count = language_count = 0;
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
    const tinyasr_models *m = languages[0].model;
    for (int l = 1; l < language_count; l++) if (!strcmp(languages[l].code, lang)) m = languages[l].model;
    tinyasr_file *f = tinyasr_file_new(m, lang, 0, err, sizeof(err));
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

static float gain_for(const int16_t *s, size_t n) {
    float loudest = 0;
    for (size_t i = 0; i + LOUDNESS_WINDOW <= n; i += LOUDNESS_WINDOW) {
        float sum = 0;
        for (size_t k = i; k < i + LOUDNESS_WINDOW; k++) sum += (float)s[k] * (float)s[k];
        if (sum > loudest) loudest = sum;
    }
    float rms = sqrtf(loudest / LOUDNESS_WINDOW) / 32768.0f;
    return rms > 0 && rms < MIN_LOUDNESS ? MIN_LOUDNESS / rms : 1;
}

// pcm has MAX_SILENCE before the n samples of the phrase. A preview is tried once: the next one comes soon.
static char *transcribe_phrase(app *a, const char *lang, const float *pcm, size_t n, bool preview) {
    size_t tries = preview ? 1 : sizeof(silences) / sizeof(silences[0]);
    char *text = NULL;
    for (size_t i = 0; i < tries && (!text || !*text); i++) {
        free(text);
        text = transcribe_in(a, lang, pcm + MAX_SILENCE - silences[i], silences[i] + n);
    }
    return text;
}

char *backend_transcribe(app *a, const uint8_t *pcm, size_t n, bool preview) {
    size_t samples = n / 2;
    float *f32 = calloc(MAX_SILENCE + samples, sizeof(float));
    if (!f32) return strdup("");
    const int16_t *s16 = (const int16_t *)pcm;
    float gain = gain_for(s16, samples) / 32768.0f;
    for (size_t i = 0; i < samples; i++) {
        float x = (float)s16[i] * gain;
        f32[MAX_SILENCE + i] = x > 1 ? 1 : x < -1 ? -1 : x;
    }

    char other[32] = "", before[32];
    memcpy(before, language, sizeof(before));
    if (lid) pick_language(a, f32 + MAX_SILENCE, samples, other, preview);
    char *text = transcribe_phrase(a, language, f32, samples, preview);
    if (!*text && other[0]) {
        free(text);
        text = transcribe_phrase(a, other, f32, samples, preview);
        if (*text) { if (!preview) fprintf(stderr, "language: %s after all\n", other); snprintf(language, sizeof(language), "%s", other); }
    }
    free(f32);
    if (preview) memcpy(language, before, sizeof(language)); // only whole phrases tell the language
    return dictionary_apply(text);
}
