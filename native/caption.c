// The live text: a panel in the headset with what is heard, while it is said. It is a SteamVR overlay, so it shows over
// games, Steam and the Desktop alike. The phrase being said is recognized again and again until it is committed.
// It looks like the closed captions of Half-Life 2, in the game's times and colors: each phrase is a line of its own, and
// the box grows up from its bottom edge to show a new one. The picture is sent only when the text changes, as SteamVR
// may blink when many come quickly; it is the overlay that is cropped, moved and faded.
#include "app.h"
#include "../third_party/openvr/openvr_capi.h"
#include <dlfcn.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define OPENVR_LIBRARY "/opt/steamvr/bin/linuxarm64/libopenvr_api.so"
#define WIDTH 1200
#define HEIGHT 248
#define INSET 14
#define MAX_LINES 4
#define FONT "Tahoma, Noto Sans 30" // the first one is the game's
#define BOX_ALPHA (128 / 255.0)
#define SAID_COLOR 1, 1, 1
#define PLAYER_COLOR 1, 176 / 255.0, 0 // what the player says: here, what is still being said
#define GROW_SECONDS 0.25
#define FADE_SECONDS 0.3
#define FRAME_SECONDS 0.011 // while something moves
// Hangs below the gaze and follows the head, under where FrameBridge puts its messages.
#define METRES_WIDE 0.5f
#define METRES_DOWN 0.25f
#define METRES_AHEAD 0.8f
#define PREVIEW_SECONDS 0.3  // between two previews, or twice the time one takes
#define LINGER_SECONDS 1.0   // after the last text
#define GIVE_UP_SECONDS 5.0  // on a phrase that is still being recognized

static pthread_t thread;
static bool started;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
// All below under mu.
static bool active, quit, want_audio, dirty;
static struct bytes audio;  // the phrase so far, for the next preview
static unsigned phrase;     // counts commits: a preview of an earlier phrase is late
static int pending;         // committed phrases without their final text
static char *said[MAX_LINES], *live; // the last phrases; the preview of a later one
static int said_count;
static unsigned live_phrase; // the one live is of
static double changed;

static void touch(void) { dirty = true; changed = monotonic_s(); }

static void say(const char *text) {
    if (said_count == MAX_LINES) { free(said[0]); memmove(said, said + 1, sizeof(said) - sizeof(said[0])); said_count--; }
    said[said_count++] = strdup(text);
}

void caption_begin(void) {
    pthread_mutex_lock(&mu);
    active = true; want_audio = true; pending = 0; phrase++;
    bytes_clear(&audio);
    while (said_count) free(said[--said_count]);
    free(live); live = NULL;
    touch();
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}

void caption_audio(const struct bytes *segment) {
    pthread_mutex_lock(&mu);
    if (active && want_audio) {
        bytes_clear(&audio);
        bytes_append(&audio, segment->p, segment->n);
        want_audio = false;
        pthread_cond_signal(&cv);
    }
    pthread_mutex_unlock(&mu);
}

void caption_commit(void) {
    pthread_mutex_lock(&mu);
    phrase++; pending++;
    bytes_clear(&audio);
    pthread_mutex_unlock(&mu);
}

// text: of the oldest committed phrase, NULL if nothing was recognized.
void caption_final(const char *text) {
    pthread_mutex_lock(&mu);
    bool previewed = live && live_phrase == phrase - (unsigned)pending;
    if (pending > 0) pending--;
    if (text && *text) say(text);
    if (previewed) { free(live); live = NULL; }
    touch();
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}

void caption_end(void) {
    pthread_mutex_lock(&mu);
    active = false;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}

// Draws the last lines that fit at the top of rgba (WIDTH x HEIGHT); the last one is the player's if is_live. The box
// is all of it: how much of that shows is up to the overlay. Returns the height that should.
static int draw(char *const *lines, int count, bool is_live, uint8_t *rgba) {
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, WIDTH, HEIGHT);
    cairo_t *c = cairo_create(surface);
    cairo_set_source_rgba(c, 0, 0, 0, BOX_ALPHA);
    cairo_paint(c);
    PangoLayout *layouts[MAX_LINES + 1];
    PangoFontDescription *font = pango_font_description_from_string(FONT);
    int tall[MAX_LINES + 1], first = count, total = 0;
    while (first > 0) {
        int i = first - 1;
        layouts[i] = pango_cairo_create_layout(c);
        pango_layout_set_font_description(layouts[i], font);
        pango_layout_set_width(layouts[i], (WIDTH - 4 * INSET) * PANGO_SCALE);
        pango_layout_set_wrap(layouts[i], PANGO_WRAP_WORD_CHAR);
        pango_layout_set_text(layouts[i], lines[i], -1);
        pango_layout_get_pixel_size(layouts[i], NULL, &tall[i]);
        if (total && total + tall[i] > HEIGHT - 2 * INSET) { g_object_unref(layouts[i]); break; }
        total += tall[i];
        first = i;
    }
    pango_font_description_free(font);

    int height = total < HEIGHT - 2 * INSET ? total : HEIGHT - 2 * INSET;
    int y = INSET + height - total; // of a phrase too long for the box, the end shows
    cairo_rectangle(c, 0, INSET / 2, WIDTH, height + INSET);
    cairo_clip(c);
    for (int i = first; i < count; i++) {
        if (is_live && i == count - 1) cairo_set_source_rgb(c, PLAYER_COLOR);
        else cairo_set_source_rgb(c, SAID_COLOR);
        cairo_move_to(c, 2 * INSET, y);
        pango_cairo_show_layout(c, layouts[i]);
        g_object_unref(layouts[i]);
        y += tall[i];
    }
    cairo_destroy(c);
    cairo_surface_flush(surface);

    const uint8_t *from_row = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    for (int row = 0; row < HEIGHT; row++, from_row += stride) {
        const uint32_t *px = (const uint32_t *)from_row;
        for (int x = 0; x < WIDTH; x++, rgba += 4) { // premultiplied ARGB to plain RGBA
            uint32_t a = px[x] >> 24;
            for (int i = 0; i < 3; i++) rgba[i] = a ? (uint8_t)(((px[x] >> (16 - 8 * i)) & 0xFF) * 255 / a) : 0;
            rgba[3] = (uint8_t)a;
        }
    }
    cairo_surface_destroy(surface);
    return height + 2 * INSET;
}

static struct VR_IVRSystem_FnTable *vr_system;
static struct VR_IVROverlay_FnTable *vr_overlay;
static VROverlayHandle_t panel;
static void (*vr_shutdown)(void);

// Shows the top `height` pixels of the picture, with the bottom edge always in the same place.
static void vr_place(double height, double opacity) {
    struct VRTextureBounds_t part = {0, 0, 1, (float)(height / HEIGHT)};
    float down = METRES_DOWN + METRES_WIDE / WIDTH * (float)(HEIGHT - height) / 2;
    struct HmdMatrix34_t place = {{{1, 0, 0, 0}, {0, 1, 0, -down}, {0, 0, 1, -METRES_AHEAD}}};
    vr_overlay->SetOverlayTextureBounds(panel, &part);
    vr_overlay->SetOverlayTransformTrackedDeviceRelative(panel, k_unTrackedDeviceIndex_Hmd, &place);
    vr_overlay->SetOverlayAlpha(panel, (float)opacity);
}

static bool vr_open(void) {
    static void *library;
    if (!library && !(library = dlopen(OPENVR_LIBRARY, RTLD_NOW | RTLD_LOCAL))) { fprintf(stderr, "no live text: %s\n", dlerror()); return false; }
    uint32_t (*init)(EVRInitError *, EVRApplicationType, const char *) = (uint32_t (*)(EVRInitError *, EVRApplicationType, const char *))dlsym(library, "VR_InitInternal2");
    void *(*interface)(const char *, EVRInitError *) = (void *(*)(const char *, EVRInitError *))dlsym(library, "VR_GetGenericInterface");
    vr_shutdown = (void (*)(void))dlsym(library, "VR_ShutdownInternal");
    if (!init || !interface || !vr_shutdown) { fprintf(stderr, "no live text: unknown OpenVR library\n"); return false; }
    EVRInitError error = EVRInitError_VRInitError_None;
    init(&error, EVRApplicationType_VRApplication_Background, NULL); // never starts SteamVR
    if (error != EVRInitError_VRInitError_None) { fprintf(stderr, "no live text: SteamVR error %d\n", (int)error); return false; }
    char name[64];
    snprintf(name, sizeof(name), "FnTable:%s", IVRSystem_Version);
    vr_system = interface(name, &error);
    snprintf(name, sizeof(name), "FnTable:%s", IVROverlay_Version);
    vr_overlay = interface(name, &error);
    snprintf(name, sizeof(name), "steam-frame-dictation.text.%d", (int)getpid());
    if (!vr_system || !vr_overlay || vr_overlay->CreateOverlay(name, "Dictation", &panel) != EVROverlayError_VROverlayError_None) {
        fprintf(stderr, "no live text: no SteamVR overlay\n");
        vr_shutdown();
        return false;
    }
    vr_overlay->SetOverlayWidthInMeters(panel, METRES_WIDE);
    vr_overlay->SetOverlaySortOrder(panel, 101);
    vr_place(HEIGHT, 0);
    return true;
}

// With the headset off nothing may be sent: SteamVR would read the pixels only when it is put on again, and its
// compositor crashes if this process has gone by then.
static bool vr_worn(void) {
    EDeviceActivityLevel level = vr_system->GetTrackedDeviceActivityLevel(k_unTrackedDeviceIndex_Hmd);
    return level == EDeviceActivityLevel_k_EDeviceActivityLevel_UserInteraction || level == EDeviceActivityLevel_k_EDeviceActivityLevel_UserInteraction_Timeout;
}

// Sends the lines as they are now. With mu held, but not while it draws. Returns the height to show.
static int vr_show(void) {
    // SteamVR reads the pixels from this process when it draws next, so they have to stay for a while.
    static uint8_t frames[4][WIDTH * HEIGHT * 4];
    static int next;
    uint8_t *frame = frames[next++ % 4];
    char *lines[MAX_LINES + 1];
    int count = 0;
    for (int i = 0; i < said_count; i++) lines[count++] = strdup(said[i]);
    bool is_live = live || !count;
    if (is_live) lines[count++] = strdup(live ? live : "…"); // that: it listens
    dirty = false;
    pthread_mutex_unlock(&mu);
    int height = draw(lines, count, is_live, frame);
    while (count) free(lines[--count]);
    EVROverlayError error = vr_overlay->SetOverlayRaw(panel, frame, WIDTH, HEIGHT, 4);
    if (error == EVROverlayError_VROverlayError_None) error = vr_overlay->ShowOverlay(panel);
    if (error != EVROverlayError_VROverlayError_None) fprintf(stderr, "live text not shown: SteamVR overlay error %d\n", (int)error);
    pthread_mutex_lock(&mu);
    return height;
}

// False when SteamVR is closing: it waits for its applications.
static bool vr_running(void) {
    struct VREvent_t event;
    while (vr_system->PollNextEvent(&event, sizeof(event)))
        if (event.eventType == EVREventType_VREvent_Quit) { vr_system->AcknowledgeQuit_Exiting(); return false; }
    return true;
}

static void vr_close(void) {
    vr_overlay->HideOverlay(panel);
    vr_overlay->DestroyOverlay(panel);
    msleep(100); // for a frame that still uses the pixels
    vr_shutdown();
}

static void wait_ms(int ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += ms * 1000000L;
    t.tv_sec += t.tv_nsec / 1000000000L; t.tv_nsec %= 1000000000L;
    pthread_cond_timedwait(&cv, &mu, &t);
}

// One dictation, from its start until the panel is gone. With mu held.
static void show_dictation(app *a) {
    double next_preview = 0, closing = 0, opacity = 0, height = 0, goal = 0, step = 0;
    bool moving = false;
    while (!quit) {
        double now = monotonic_s();
        if (active) closing = 0;
        else if (!closing && now - changed > (pending ? GIVE_UP_SECONDS : LINGER_SECONDS)) closing = now;
        if (closing && opacity <= 0) break;
        if (audio.n && !moving) {
            struct bytes pcm = audio;
            unsigned of = phrase;
            audio = (struct bytes){0};
            pthread_mutex_unlock(&mu);
            char *text = transcribe_segment(a, &pcm, true);
            bytes_free(&pcm);
            pthread_mutex_lock(&mu);
            double cost = monotonic_s() - now;
            now = monotonic_s();
            next_preview = now + (2 * cost > PREVIEW_SECONDS ? 2 * cost : PREVIEW_SECONDS);
            if (text && *text && of == phrase) {
                if (!a->quiet) fprintf(stderr, "live: '%s' (%.2fs)\n", text, cost);
                if (!live || strcmp(live, text)) touch(); // the same again needs no new picture
                changed = now;
                free(live); live = text; live_phrase = of;
            } else free(text);
        } else if (now >= next_preview) want_audio = true;
        if (!vr_worn()) { if (closing) break; moving = false; }
        else {
            if (dirty) {
                goal = vr_show();
                if (!height) height = goal; // the first line only fades in
                step = fabs(goal - height) * FRAME_SECONDS / GROW_SECONDS;
            }
            double fade = FRAME_SECONDS / (closing ? FADE_SECONDS : GROW_SECONDS);
            moving = height != goal || (closing ? opacity > 0 : opacity < 1);
            if (moving) {
                height = height < goal ? fmin(height + step, goal) : fmax(height - step, goal);
                opacity = closing ? fmax(opacity - fade, 0) : fmin(opacity + fade, 1);
                vr_place(height, opacity);
            }
        }
        if (!vr_running()) break;
        wait_ms(moving ? (int)(FRAME_SECONDS * 1000) : 50);
    }
}

static void *caption_thread_main(void *vp) {
    pthread_mutex_lock(&mu);
    while (!quit) {
        if (!active) { pthread_cond_wait(&cv, &mu); continue; }
        pthread_mutex_unlock(&mu);
        bool open = vr_open();
        pthread_mutex_lock(&mu);
        if (open) {
            show_dictation(vp);
            pthread_mutex_unlock(&mu);
            vr_close();
            pthread_mutex_lock(&mu);
        } else while (active && !quit) pthread_cond_wait(&cv, &mu); // not again before the next dictation
    }
    pthread_mutex_unlock(&mu);
    return NULL;
}

void caption_start(app *a) { started = pthread_create(&thread, NULL, caption_thread_main, a) == 0; }

void caption_stop(void) {
    if (!started) return;
    pthread_mutex_lock(&mu);
    quit = true;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
    pthread_join(thread, NULL);
}
