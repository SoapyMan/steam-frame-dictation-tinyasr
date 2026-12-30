#include "app.h"
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void enable_quiet_mode(void) {
    backend_quiet();
    int fd = open("/dev/null", O_WRONLY);
    if (fd >= 0) {
        dup2(fd, STDERR_FILENO);
        if (fd != STDERR_FILENO) close(fd);
    }
}

static int run_command(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    return (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : -1;
}

static int uninstall_user_service(void) {
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "HOME is not set; cannot uninstall\n");
        return 1;
    }

    char service_path[1024];
    char install_dir[1024];
    snprintf(service_path, sizeof(service_path), "%s/.config/systemd/user/frame-dictation.service", home);
    snprintf(install_dir, sizeof(install_dir), "%s/.local/share/steam-frame-dictation", home);

    char *disable_args[] = {"systemctl", "--user", "disable", "--now", "frame-dictation.service", NULL};
    run_command(disable_args); // ok if service is not installed/running

    unlink(service_path);

    char *reload_args[] = {"systemctl", "--user", "daemon-reload", NULL};
    run_command(reload_args);

    char *rm_args[] = {"rm", "-rf", install_dir, NULL};
    if (run_command(rm_args) != 0) {
        fprintf(stderr, "warning: failed to remove %s\n", install_dir);
        return 1;
    }

    printf("Uninstalled Steam Frame Dictation.\n");
    return 0;
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1]<<8 | p[2]<<16 | (uint32_t)p[3]<<24; }

static int transcribe_wav(app *a) {
    FILE *f=fopen(a->wav,"rb"); if(!f){perror(a->wav); return 1;}
    struct bytes b={0}; uint8_t buf[65536]; size_t r; int rc=1;
    while((r=fread(buf,1,sizeof(buf),f))>0) bytes_append(&b,buf,r);
    fclose(f);
    if(b.n<12 || memcmp(b.p,"RIFF",4) || memcmp(b.p+8,"WAVE",4)) { fprintf(stderr,"not a WAV file\n"); goto out; }
    bool fmt_ok=false;
    for(size_t at=12; at+8<=b.n;) {
        size_t len=le32(b.p+at+4), body=at+8; if(len>b.n-body) len=b.n-body;
        if(!memcmp(b.p+at,"fmt ",4) && len>=16) {
            const uint8_t *q=b.p+body;
            fmt_ok = q[0]==1 && q[1]==0 && q[2]==1 && q[3]==0 && le32(q+4)==16000 && q[14]==16 && q[15]==0;
        } else if(!memcmp(b.p+at,"data",4)) {
            if(!fmt_ok) break;
            double t0=monotonic_s(); char *text=backend_transcribe(a,b.p+body,len&~(size_t)1,false); double dt=monotonic_s()-t0;
            printf("%s\n",text); fprintf(stderr,"%.2fs audio in %.3fs\n",len/32000.0,dt);
            rc=*text?0:1; free(text); goto out;
        }
        at=body+len+(len&1);
    }
    fprintf(stderr,"need 16 kHz mono 16-bit PCM WAV\n");
out:
    bytes_free(&b); return rc;
}

static void usage(FILE *out, const char *argv0) {
    fprintf(out, "Steam Frame Dictation — offline voice typing\nUsage: %s [options]\n\n", argv0);
    fputs(
        "Press aux to start; short pauses commit silently, long pauses stop.\n"
        "Press aux again to stop and send Return after pending text.\n\n"
        "General:\n"
        "  -h, --help                    Show this help and exit\n"
        "  -V, --version                 Print build revision and exit\n"
        "  --uninstall                   Stop/disable service and remove the default\n"
        "                                user install (not the source checkout)\n"
        "  --quiet                       Suppress runtime logs, including errors\n"
        "  --dry-run                     Do not create/type through a virtual keyboard;\n"
        "                                still grabs input, records, and transcribes\n\n"
        "Input and capture:\n"
        "  --device PATH                 Trigger evdev device\n"
        "                                default: " DEFAULT_DEVICE "\n"
        "  --key N                       Trigger key code (default: 353)\n"
        "  --uinput PATH                 Virtual keyboard device (default: " DEFAULT_UINPUT ")\n"
        "  --source NAME                 pw-record target (default: system microphone)\n"
        "  --rate N                      Capture sample rate (default: 16000 Hz)\n"
        "                                Keep at 16000: Whisper expects 16 kHz audio\n"
        "  --chunk-bytes N               PCM read size (default: 1600 bytes)\n"
        "  --preroll-seconds N            Audio retained before speech (default: 0.3)\n"
        "  --recorder-warmup-seconds N    Capture warmup before start chime (default: 0.2)\n\n"
        "Segmentation and filtering:\n"
        "  --actionable-pause-seconds N   Silence before segment commit (default: 0.35)\n"
        "  --pause-seconds N              Silence after speech before stop (default: 3.0)\n"
        "  --no-speech-timeout N          Stop if no speech detected (default: 8.0 seconds)\n"
        "  --silence-threshold N          PCM RMS speech threshold (default: 100)\n"
        "  --min-segment-seconds N        Minimum transcribed segment duration (default: 0.6)\n"
        "  --min-transcribe-rms N         Minimum segment PCM RMS (default: 0; Whisper: 150)\n\n"
        "Whisper:\n"
        "  --whisper-model PATH          Model file\n"
        "                                default: " DEFAULT_WHISPER_MODEL "\n"
        "  --whisper-threads N            Inference threads (default: 4)\n"
        "  --whisper-audio-ctx N          Audio context size (default: 0 = full)\n"
        "  --whisper-max-tokens N         Segment token limit (default: 0 = unlimited)\n\n"
        "TinyASR (builds with BACKEND=tinyasr):\n"
        "  --asr-model PATH               Unpacked .tzf model, or a directory of them\n"
        "  --vad-model PATH               Unpacked silero_vad.onnx\n"
        "  --lang CODE[,CODE...]          Language of the model (default: en). Several, such as\n"
        "                                ru,en: detected for each phrase; the first one counts\n"
        "                                until a phrase is clearly in another\n"
        "  --lid-model PATH               Unpacked tinylid.bin, for several languages\n"
        "  --dictionary PATH              Your own words: see dictionary.txt\n"
        "  --dictionary-score N           How strongly to expect them (default: 2; 0: only\n"
        "                                replace the forms heard)\n"
        "  --asr-threads N                Inference threads (default: 2)\n\n"
        "Text output:\n"
        "  --text-output MODE            auto: through Gamescope, or in the KDE Desktop as\n"
        "                                keys and Ctrl+Shift+U codes (default)\n"
        "                                gamescope, desktop: always that way\n"
        "  --text-socket NAME            Gamescope Wayland socket (default: gamescope-0)\n"
        "  --display NAME                Gamescope X display, to see the focus (default: :0)\n\n"
        "Testing:\n"
        "  --type-text TEXT              Type TEXT into the focused window and exit\n"
        "  --transcribe-wav PATH          Print the text of a 16 kHz mono 16-bit WAV and\n"
        "                                exit; no trigger, microphone or typing\n\n"
        "Audio feedback:\n"
        "  --duck-volume N               Playback volume cap while listening\n"
        "                                (default: 0.15; 1.0 = 100%, not a multiplier)\n"
        "  --no-live-text                No panel in VR with the text while you speak\n"
        "  --no-duck                     Disable playback ducking\n"
        "  --start-sound PATH            Start chime (default: " DEFAULT_START_SOUND ")\n"
        "  --end-sound PATH              Stop chime (default: " DEFAULT_END_SOUND ")\n"
        "  --no-sounds                   Disable chimes\n\n"
        "Installed service overrides: threads=2, audio_ctx=768, max_tokens=32,\n"
        "--quiet, and an explicit installed model path. Other defaults are above.\n"
        "Without --quiet, transcripts are logged. Stop the service before running\n"
        "a second instance. Numeric values must be sensible; validation is limited.\n",
        out);
}

static app default_app(void) {
    return (app){.device=DEFAULT_DEVICE,.uinput=DEFAULT_UINPUT,.source=NULL,.start_sound=DEFAULT_START_SOUND,.end_sound=DEFAULT_END_SOUND,.whisper_model=DEFAULT_WHISPER_MODEL,.asr_model=DEFAULT_ASR_MODEL,.vad_model=DEFAULT_VAD_MODEL,.lid_model=DEFAULT_LID_MODEL,.lang="en",.asr_threads=2,.dict_score=2.0,.text_output="auto",.text_socket="gamescope-0",.display=":0",.key=DEFAULT_TRIGGER_KEY,.rate=16000,.chunk_bytes=1600,.whisper_threads=4,.whisper_audio_ctx=0,.whisper_max_tokens=0,.actionable_pause=0.35,.final_pause=3.0,.silence_threshold=100.0,.no_speech_timeout=8.0,.preroll=0.3,.warmup=0.2,.min_segment_seconds=0.6,.min_transcribe_rms=DEFAULT_MIN_TRANSCRIBE_RMS,.duck_volume=0.15,.duck_enabled=true,.live_text=true,.ufd=-1};
}

int main(int argc, char **argv) {
    app a = default_app();
    for(int i=1;i<argc;i++) {
        #define NEEDVAL() if(i+1>=argc){usage(stderr, argv[0]); return 2;}
        if(!strcmp(argv[i],"--whisper-model")){NEEDVAL(); a.whisper_model=argv[++i];}
        else if(!strcmp(argv[i],"--whisper-threads")){NEEDVAL(); a.whisper_threads=atoi(argv[++i]);}
        else if(!strcmp(argv[i],"--whisper-audio-ctx")){NEEDVAL(); a.whisper_audio_ctx=atoi(argv[++i]);}
        else if(!strcmp(argv[i],"--whisper-max-tokens")){NEEDVAL(); a.whisper_max_tokens=atoi(argv[++i]);}
        else if(!strcmp(argv[i],"--asr-model")){NEEDVAL(); a.asr_model=argv[++i];}
        else if(!strcmp(argv[i],"--vad-model")){NEEDVAL(); a.vad_model=argv[++i];}
        else if(!strcmp(argv[i],"--dictionary")){NEEDVAL(); a.dict=argv[++i];}
        else if(!strcmp(argv[i],"--dictionary-score")){NEEDVAL(); a.dict_score=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--lid-model")){NEEDVAL(); a.lid_model=argv[++i];}
        else if(!strcmp(argv[i],"--lang")){NEEDVAL(); a.lang=argv[++i];}
        else if(!strcmp(argv[i],"--asr-threads")){NEEDVAL(); a.asr_threads=atoi(argv[++i]);}
        else if(!strcmp(argv[i],"--text-output")){NEEDVAL(); a.text_output=argv[++i];
            if(strcmp(a.text_output,"auto")&&strcmp(a.text_output,"gamescope")&&strcmp(a.text_output,"desktop")){fprintf(stderr,"--text-output: auto, gamescope or desktop\n"); return 2;}}
        else if(!strcmp(argv[i],"--text-socket")){NEEDVAL(); a.text_socket=argv[++i];}
        else if(!strcmp(argv[i],"--display")){NEEDVAL(); a.display=argv[++i];}
        else if(!strcmp(argv[i],"--type-text")){NEEDVAL(); a.type_text=argv[++i];}
        else if(!strcmp(argv[i],"--transcribe-wav")){NEEDVAL(); a.wav=argv[++i];}
        else if(!strcmp(argv[i],"--device")){NEEDVAL(); a.device=argv[++i];}
        else if(!strcmp(argv[i],"--uinput")){NEEDVAL(); a.uinput=argv[++i];}
        else if(!strcmp(argv[i],"--source")){NEEDVAL(); a.source=argv[++i];}
        else if(!strcmp(argv[i],"--key")){NEEDVAL(); a.key=atoi(argv[++i]);}
        else if(!strcmp(argv[i],"--rate")){NEEDVAL(); a.rate=atoi(argv[++i]);}
        else if(!strcmp(argv[i],"--chunk-bytes")){NEEDVAL(); a.chunk_bytes=atoi(argv[++i]);}
        else if(!strcmp(argv[i],"--actionable-pause-seconds")){NEEDVAL(); a.actionable_pause=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--pause-seconds")){NEEDVAL(); a.final_pause=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--silence-threshold")){NEEDVAL(); a.silence_threshold=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--min-segment-seconds")){NEEDVAL(); a.min_segment_seconds=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--min-transcribe-rms")){NEEDVAL(); a.min_transcribe_rms=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--no-speech-timeout")){NEEDVAL(); a.no_speech_timeout=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--preroll-seconds")){NEEDVAL(); a.preroll=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--recorder-warmup-seconds")){NEEDVAL(); a.warmup=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--start-sound")){NEEDVAL(); a.start_sound=argv[++i];}
        else if(!strcmp(argv[i],"--end-sound")){NEEDVAL(); a.end_sound=argv[++i];}
        else if(!strcmp(argv[i],"--duck-volume")){NEEDVAL(); a.duck_volume=atof(argv[++i]);}
        else if(!strcmp(argv[i],"--no-live-text")) a.live_text=false;
        else if(!strcmp(argv[i],"--no-duck")) a.duck_enabled=false;
        else if(!strcmp(argv[i],"--dry-run")) a.dry_run=true;
        else if(!strcmp(argv[i],"--quiet")) a.quiet=true;
        else if(!strcmp(argv[i],"--no-sounds")) a.no_sounds=true;
        else if(!strcmp(argv[i],"--version")||!strcmp(argv[i],"-V")){printf("steam-frame-dictation %s\n", GIT_REVISION); return 0;}
        else if(!strcmp(argv[i],"--uninstall")){return uninstall_user_service();}
        else if(!strcmp(argv[i],"--help")||!strcmp(argv[i],"-h")){usage(stdout, argv[0]); return 0;}
        else { fprintf(stderr,"unknown option: %s\n",argv[i]); usage(stderr, argv[0]); return 2; }
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    if (a.quiet) enable_quiet_mode();
    if(a.dict && !dictionary_load(a.dict)) return 1;
    if(a.wav) { int rc = backend_load(&a) ? transcribe_wav(&a) : 1; backend_free(&a); return rc; }
    if(!a.dry_run && strcmp(a.text_output,"gamescope")) { a.ufd=setup_uinput(a.uinput); if(a.ufd<0){perror("uinput"); return 1;} }
    if(a.type_text) { bool ok=output_text(&a,a.type_text); if(a.ufd>=0){ioctl(a.ufd, UI_DEV_DESTROY); close(a.ufd);} return ok?0:1; }
    fprintf(stderr,"steam-frame-dictation %s\n", GIT_REVISION);
    if(!backend_load(&a)) return 1;
    fprintf(stderr,"Ready. Press aux/side to start; short pauses commit silently, long pause stops. Press aux while dictating to stop early and send Return.\n");
    if(!a.no_sounds){ fprintf(stderr,"start sound: %s\nend sound:   %s\n",a.start_sound,a.end_sound); }
    fprintf(stderr,"segment filter: min %.2fs, rms %.0f\n", a.min_segment_seconds, a.min_transcribe_rms);
    fprintf(stderr,"text logging: %s\n", a.quiet ? "disabled" : "enabled");
    fprintf(stderr,"playback ducking: %s", a.duck_enabled ? "enabled" : "disabled");
    if (a.duck_enabled) fprintf(stderr," (volume %.2f)", a.duck_volume);
    fprintf(stderr,"\n");
    segq_init(&a.segq); textq_init(&a.textq);
    pthread_t st, tt; pthread_create(&st,NULL,segment_thread_main,&a); pthread_create(&tt,NULL,type_thread_main,&a);
    if(a.live_text) caption_start(&a);
    int efd=open(a.device,O_RDONLY|O_NONBLOCK); if(efd<0){perror("open input"); return 1;}
    int one=1; ioctl(efd, EVIOCGRAB, &one);
    struct input_event ev;
    while(!g_stop) {
        struct pollfd pfd = {.fd = efd, .events = POLLIN};
        int pr = poll(&pfd, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            perror("poll input");
            break;
        }
        if (pr == 0 || !(pfd.revents & POLLIN)) continue;
        while (read(efd,&ev,sizeof(ev))==sizeof(ev)) {
            if(ev.type==EV_KEY && ev.code==a.key && ev.value==1) run_utterance(&a, efd);
            else if(ev.type==EV_KEY && ev.code==KEY_VOLUMEUP && ev.value != 0) audio_policy_volume_up(&a);
            if (g_stop) break;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            perror("read input");
            break;
        }
    }
    one=0; ioctl(efd, EVIOCGRAB, &one); close(efd);
    caption_stop();
    segq_done(&a.segq); pthread_join(st,NULL); pthread_join(tt,NULL);
    if(a.ufd>=0){ ioctl(a.ufd, UI_DEV_DESTROY); close(a.ufd); }
    backend_free(&a);
    return 0;
}
