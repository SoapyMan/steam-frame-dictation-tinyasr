#include "app.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *trim_dup(const char *s) {
    while (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r') s++;
    size_t n = strlen(s);
    while (n && (s[n-1] == ' ' || s[n-1] == '\n' || s[n-1] == '\t' || s[n-1] == '\r')) n--;
    char *out = malloc(n + 1);
    if (!out) return strdup("");
    memcpy(out, s, n); out[n] = 0;
    return out;
}

static bool is_bad_text(const char *text) {
    if (!text) return true;
    int alnum = 0;
    int punct = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p >= 0x80 || isalnum(*p)) alnum++; // non-ASCII: letters such as Cyrillic
        else if (!isspace(*p)) punct++;
    }
    if (alnum == 0) return true;
    if (alnum <= 1 && punct > 0) return true;
    if (!strcmp(text, "[") || !strcmp(text, "]") || !strcmp(text, "(") || !strcmp(text, ")")) return true;
    return false;
}

// The backend takes one call at a time: the live text asks for previews meanwhile.
static pthread_mutex_t backend_mu = PTHREAD_MUTEX_INITIALIZER;

char *transcribe_segment(app *a, const struct bytes *pcm, bool preview) {
    if ((double)pcm->n / 2.0 / (double)a->rate < a->min_segment_seconds || pcm_rms(pcm->p, pcm->n) < a->min_transcribe_rms) return NULL;
    pthread_mutex_lock(&backend_mu);
    char *text = backend_transcribe(a, pcm->p, pcm->n, preview);
    pthread_mutex_unlock(&backend_mu);
    if (preview && text && is_bad_text(text)) { free(text); return NULL; }
    return text;
}

void *segment_thread_main(void *vp) {
    app *a = vp; struct bytes pcm={0}; bool append_return=false;
    while(segq_pop(&a->segq, &pcm, &append_return)) {
        if (pcm.n) {
            double duration = (double)pcm.n / 2.0 / (double)a->rate;
            double rms = pcm_rms(pcm.p, pcm.n);
            if (duration < a->min_segment_seconds || rms < a->min_transcribe_rms) {
                fprintf(stderr,"drop segment: %.2fs rms %.0f\n", duration, rms);
                caption_final(NULL);
                bytes_free(&pcm);
            } else {
                double t0=monotonic_s();
                char *text = transcribe_segment(a, &pcm, false);
                caption_final(text && !is_bad_text(text) ? text : NULL);
                if(text && *text && !is_bad_text(text)) {
                    if (a->quiet) fprintf(stderr,"heard: <redacted> (%.2fs)\n", monotonic_s()-t0);
                    else fprintf(stderr,"heard: '%s' (%.2fs)\n", text, monotonic_s()-t0);
                    size_t len=strlen(text); char *with_space=malloc(len+2);
                    if(with_space) { memcpy(with_space,text,len); with_space[len]=' '; with_space[len+1]=0; textq_push(&a->textq, with_space); }
                } else if (text && *text) {
                    if (a->quiet) fprintf(stderr,"drop transcript: <redacted>\n");
                    else fprintf(stderr,"drop transcript: '%s'\n", text);
                } else fprintf(stderr,"no transcript\n");
                free(text); bytes_free(&pcm);
            }
        }
        if (append_return) textq_push(&a->textq, strdup("\n"));
    }
    textq_done(&a->textq);
    return NULL;
}
