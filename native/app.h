#pragma once
#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include <signal.h>

#define DEFAULT_DEVICE "/dev/input/by-path/platform-gpio-keys-event"
#define DEFAULT_UINPUT "/dev/uinput"
#define DEFAULT_START_SOUND "/home/steamos/.local/share/Steam/steamui/sounds/recording_start.wav"
#define DEFAULT_END_SOUND "/home/steamos/.local/share/Steam/steamui/sounds/recording_stop.wav"
#define DEFAULT_WHISPER_MODEL "/home/steamos/voice-dictation/models/whisper/ggml-tiny.en.bin"
#define DEFAULT_ASR_MODEL "/home/steamos/voice-dictation/models/tinyasr/en-ru-uk.tzf"
#define DEFAULT_VAD_MODEL "/home/steamos/voice-dictation/models/tinyasr/silero_vad.onnx"
#define DEFAULT_LID_MODEL "/home/steamos/voice-dictation/models/tinyasr/tinylid.bin"
#define DEFAULT_TRIGGER_KEY 353
#ifndef DEFAULT_MIN_TRANSCRIBE_RMS
#define DEFAULT_MIN_TRANSCRIBE_RMS 150
#endif
#ifndef GIT_REVISION
#define GIT_REVISION "unknown"
#endif

extern volatile sig_atomic_t g_stop;

struct bytes { uint8_t *p; size_t n, cap; };
typedef struct seg_node { struct bytes pcm; bool append_return; struct seg_node *next; } seg_node;
typedef struct text_node { char *text; struct text_node *next; } text_node;
typedef struct { pthread_mutex_t mu; pthread_cond_t cv; seg_node *head, *tail; bool done; } seg_queue;
typedef struct { pthread_mutex_t mu; pthread_cond_t cv; text_node *head, *tail; bool done; } text_queue;

typedef struct app {
    const char *device, *uinput, *source, *start_sound, *end_sound;
    const char *whisper_model;
    const char *asr_model, *vad_model, *lid_model, *dict, *lang, *wav, *type_text;
    const char *text_output, *text_socket, *display;
    int asr_threads;
    double dict_score;
    int key, rate, chunk_bytes, whisper_threads, whisper_audio_ctx, whisper_max_tokens;
    double actionable_pause, final_pause, silence_threshold, no_speech_timeout, preroll, warmup;
    double min_segment_seconds, min_transcribe_rms;
    double duck_volume, saved_volume;
    bool no_sounds, dry_run, quiet, live_text, duck_enabled, has_saved_volume;
    int ufd;
    struct whisper_context *whisper_ctx;
    seg_queue segq;
    text_queue textq;
} app;

// util
void bytes_free(struct bytes *b);
int bytes_append(struct bytes *b, const void *p, size_t n);
void bytes_clear(struct bytes *b);
double monotonic_s(void);
void msleep(int ms);
double pcm_rms(const uint8_t *data, size_t n);

// queues
void segq_init(seg_queue *q);
void textq_init(text_queue *q);
void segq_push(seg_queue *q, struct bytes *pcm, bool append_return);
bool segq_pop(seg_queue *q, struct bytes *out, bool *append_return);
void textq_push(text_queue *q, char *text);
bool textq_pop(text_queue *q, char **out);
void segq_done(seg_queue *q);
void textq_done(text_queue *q);

// feedback
void play_sound(const char *path, bool wait_for_it);

// output
int setup_uinput(const char *path);
void type_text(int fd, const char *s);
bool output_text(app *a, const char *s);
bool gamescope_type_text(const char *socket, const char *text);
uint32_t nested_desktop_pid(const char *display);
// The nested Desktop's keyboard layouts; index: their places in its list, -1 if missing.
enum layout { LAYOUT_US, LAYOUT_RU, LAYOUT_UA, LAYOUTS };
struct desktop_layouts { uint32_t pid; int index[LAYOUTS], original, current; };
void desktop_layouts_read(uint32_t pid, struct desktop_layouts *l);
bool desktop_layout_use(struct desktop_layouts *l, enum layout which);
void desktop_layouts_restore(struct desktop_layouts *l);
void *type_thread_main(void *vp);

// audio capture
int start_pw_record(app *a, int *outfd);
void stop_child(int pid);

// audio policy
void audio_policy_begin(app *a);
void audio_policy_end(app *a);
void audio_policy_volume_up(app *a);

// transcriber
char *trim_dup(const char *s);
void *segment_thread_main(void *vp);
char *transcribe_segment(app *a, const struct bytes *pcm, bool preview); // the text, or NULL if there is none

// live text
void caption_start(app *a);
void caption_stop(void);
void caption_begin(void);                          // a dictation starts
void caption_audio(const struct bytes *segment);   // more of the phrase being said
void caption_commit(void);                         // it goes to the transcriber
void caption_final(const char *text);              // and comes back
void caption_end(void);

// dictionary
bool dictionary_load(const char *path);
const char *dictionary_hints(void);
char *dictionary_apply(char *text);

// speech backend: transcriber_whisper.c or transcriber_tinyasr.c, chosen at build time (make BACKEND=...)
void backend_quiet(void);
bool backend_load(app *a);
char *backend_transcribe(app *a, const uint8_t *pcm, size_t n, bool preview); // preview: of an unfinished phrase
void backend_free(app *a);

// session controller
void run_utterance(app *a, int efd);
