// Text that does not depend on the keyboard layout. Keys of the virtual keyboard type whatever the active layout has
// on them (Cyrillic for English text under a Russian one) and cannot reach other characters at all, so Gamescope is
// asked to insert the text itself, through its private input-method protocol.
#include "app.h"
#include "gamescope-input-method-client.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include <xcb/xcb.h>

// Gamescope types a string on a temporary keymap of at most 32 characters and resets it 100 ms later. The next
// string, or key of the virtual keyboard, has to wait for that reset.
// A string of a single character is typed on the ordinary keymap instead, so it does depend on the layout; dictated
// phrases always end in a space (segment_thread_main), which makes them longer.
#define CHUNK_CHARS 32
#define KEYMAP_RESET_MS 120

struct ime {
    struct wl_seat *seat;
    struct gamescope_input_method_manager *manager;
    struct gamescope_input_method *input;
    uint32_t serial;
    bool available;
};

static void on_global(void *vp, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version) {
    struct ime *m = vp; (void)version;
    if (!strcmp(iface, "wl_seat") && !m->seat) m->seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
    else if (!strcmp(iface, "gamescope_input_method_manager") && !m->manager)
        m->manager = wl_registry_bind(r, name, &gamescope_input_method_manager_interface, 1);
}
static void on_global_remove(void *vp, struct wl_registry *r, uint32_t name) { (void)vp; (void)r; (void)name; }
static const struct wl_registry_listener registry_listener = {on_global, on_global_remove};

static void on_unavailable(void *vp, struct gamescope_input_method *i) { (void)i; ((struct ime *)vp)->available = false; }
static void on_done(void *vp, struct gamescope_input_method *i, uint32_t serial) {
    struct ime *m = vp; (void)i; m->serial = serial; m->available = true;
}
static const struct gamescope_input_method_listener input_listener = {on_unavailable, on_done};

static size_t char_len(const char *s) {
    size_t n = 1;
    while (((unsigned char)s[n] & 0xC0) == 0x80) n++;
    return n;
}

// Bytes of the next chunk: up to a line break or CHUNK_CHARS characters, ending after a space where there is one.
static size_t chunk_len(const char *s) {
    size_t n = 0, after_space = 0;
    int chars = 0;
    while (s[n] && s[n] != '\n' && chars < CHUNK_CHARS) {
        bool space = s[n] == ' ';
        n += char_len(s + n); chars++;
        if (space) after_space = n;
    }
    return (s[n] && s[n] != '\n' && after_space) ? after_space : n;
}

bool gamescope_type_text(const char *socket, const char *text) {
    struct ime m = {0};
    bool ok = false;
    struct wl_display *d = wl_display_connect(socket);
    if (!d) { fprintf(stderr, "cannot connect to gamescope socket %s\n", socket); return false; }
    struct wl_registry *r = wl_display_get_registry(d);
    wl_registry_add_listener(r, &registry_listener, &m);
    if (wl_display_roundtrip(d) < 0 || !m.seat || !m.manager) { fprintf(stderr, "gamescope text input unsupported\n"); goto out; }
    m.input = gamescope_input_method_manager_create_input_method(m.manager, m.seat);
    gamescope_input_method_add_listener(m.input, &input_listener, &m);
    if (wl_display_roundtrip(d) < 0) goto out;

    ok = true;
    for (const char *p = text; *p;) {
        if (!m.available) { fprintf(stderr, "gamescope text input unavailable\n"); ok = false; break; }
        if (*p == '\n') {
            gamescope_input_method_set_action(m.input, GAMESCOPE_INPUT_METHOD_ACTION_SUBMIT);
            p++;
        } else {
            size_t n = chunk_len(p);
            char *chunk = strndup(p, n);
            if (!chunk) { ok = false; break; }
            gamescope_input_method_set_string(m.input, chunk);
            free(chunk);
            p += n;
        }
        gamescope_input_method_commit(m.input, m.serial);
        if (wl_display_roundtrip(d) < 0) { fprintf(stderr, "gamescope connection lost\n"); ok = false; break; }
        msleep(KEYMAP_RESET_MS);
    }
out:
    if (m.input) gamescope_input_method_destroy(m.input);
    if (m.manager) gamescope_input_method_manager_destroy(m.manager);
    if (m.seat) wl_seat_destroy(m.seat);
    wl_registry_destroy(r);
    wl_display_disconnect(d);
    return ok;
}

static xcb_get_property_reply_t *root_cardinals(xcb_connection_t *c, xcb_window_t root, const char *name) {
    xcb_intern_atom_reply_t *a = xcb_intern_atom_reply(c, xcb_intern_atom(c, 1, (uint16_t)strlen(name), name), NULL);
    if (!a) return NULL;
    xcb_atom_t atom = a->atom; free(a);
    if (atom == XCB_ATOM_NONE) return NULL;
    return xcb_get_property_reply(c, xcb_get_property(c, 0, root, atom, XCB_ATOM_CARDINAL, 0, 3 * 256), NULL);
}

// SteamOS's Desktop is a nested KWin: one Gamescope window, with a keymap of its own that Gamescope's text insertion
// does not reach. Its process while it has the focus, else 0.
uint32_t nested_desktop_pid(const char *display) {
    uint32_t pid = 0;
    xcb_connection_t *c = xcb_connect(display, NULL);
    if (!xcb_connection_has_error(c)) {
        xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
        xcb_get_property_reply_t *w = root_cardinals(c, root, "GAMESCOPE_FOCUSED_WINDOW");
        xcb_get_property_reply_t *l = root_cardinals(c, root, "GAMESCOPE_FOCUSABLE_WINDOWS"); // (window, app, pid)...
        if (w && l && w->format == 32 && l->format == 32 && xcb_get_property_value_length(w) >= 4) {
            uint32_t win = *(uint32_t *)xcb_get_property_value(w);
            const uint32_t *v = xcb_get_property_value(l);
            int n = xcb_get_property_value_length(l) / 4;
            for (int i = 0; i + 2 < n; i += 3) {
                if (v[i] != win) continue;
                char path[64], comm[64] = "";
                snprintf(path, sizeof(path), "/proc/%u/comm", v[i + 2]);
                FILE *f = fopen(path, "r");
                if (f) { if (fgets(comm, sizeof(comm), f)) if (!strcmp(comm, "kwin_wayland\n")) pid = v[i + 2]; fclose(f); }
                break;
            }
        }
        free(w); free(l);
    }
    xcb_disconnect(c);
    return pid;
}

// The parent process, or 0. /proc/PID/stat is "pid (name) state parent ...", and the name may hold parentheses.
static uint32_t parent_of(uint32_t pid) {
    char path[64], line[1024];
    snprintf(path, sizeof(path), "/proc/%u/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(line, 1, sizeof(line) - 1, f);
    fclose(f); line[n] = 0;
    const char *end = strrchr(line, ')');
    unsigned parent = 0;
    if (!end || sscanf(end + 1, " %*c %u", &parent) != 1) return 0;
    return parent > 1 ? parent : 0;
}

// The reply to a call of the keyboard layout service of the KWin with this pid, as busctl prints it. The Desktop has a
// session bus of its own; KWin's environment is unreadable (it has capabilities), so its parent's names the bus.
static bool layouts_call(uint32_t pid, const char *call, char *reply, size_t cap) {
    char path[64], env[65536], cmd[1024];
    static const char key[] = "DBUS_SESSION_BUS_ADDRESS=";
    snprintf(path, sizeof(path), "/proc/%u/environ", parent_of(pid));
    FILE *f = fopen(path, "r");
    if (!f) return false;
    size_t n = fread(env, 1, sizeof(env) - 1, f);
    fclose(f); env[n] = 0;
    const char *bus = NULL;
    for (size_t i = 0; i < n; i += strlen(env + i) + 1) if (!strncmp(env + i, key, sizeof(key) - 1)) bus = env + i + sizeof(key) - 1;
    if (!bus || strchr(bus, '\'')) return false; // quoted for the shell below
    if (snprintf(cmd, sizeof(cmd), "busctl --address='%s' --timeout=2 call org.kde.keyboard /Layouts org.kde.KeyboardLayouts %s 2>/dev/null", bus, call) >= (int)sizeof(cmd)) return false;
    f = popen(cmd, "r");
    if (!f) return false;
    n = fread(reply, 1, cap - 1, f); reply[n] = 0;
    return pclose(f) == 0;
}

static bool set_layout(uint32_t pid, int index) {
    char call[32], reply[64];
    snprintf(call, sizeof(call), "setLayout u %d", index);
    return layouts_call(pid, call, reply, sizeof(reply)) && !strncmp(reply, "b true", 6);
}

// Finds the Desktop's layouts that this program knows the keys of, in their standard variants.
void desktop_layouts_read(uint32_t pid, struct desktop_layouts *l) {
    static const char *const names[LAYOUTS] = {[LAYOUT_US] = "us", [LAYOUT_RU] = "ru", [LAYOUT_UA] = "ua"};
    char list[4096], now[64];
    unsigned current;
    *l = (struct desktop_layouts){.pid = pid, .index = {-1, -1, -1}, .original = -1, .current = -1};
    if (!pid || !layouts_call(pid, "getLayoutsList", list, sizeof(list)) || !layouts_call(pid, "getLayout", now, sizeof(now)) || sscanf(now, "u %u", &current) != 1) return;
    l->original = l->current = (int)current;
    // Name, variant and description of each: a(sss) 2 "us" "" "English (US)" "ru" "" "Russian"
    int field = 0, known = -1;
    for (const char *p = strchr(list, '"'); p; field++) {
        const char *end = strchr(p + 1, '"');
        if (!end) break;
        size_t n = (size_t)(end - p - 1);
        if (field % 3 == 0) {
            known = -1;
            for (int i = 0; i < LAYOUTS; i++) if (strlen(names[i]) == n && !strncmp(p + 1, names[i], n)) known = i;
        } else if (field % 3 == 1 && !n && known >= 0 && l->index[known] < 0) l->index[known] = field / 3;
        p = strchr(end + 1, '"');
    }
    if (l->index[LAYOUT_US] < 0) fprintf(stderr, "no US layout in the Desktop: text may come out wrong\n");
}

static bool switch_to(struct desktop_layouts *l, int index) {
    if (index < 0 || index == l->current) return index >= 0;
    msleep(100); // the last keys are still on their way
    if (!set_layout(l->pid, index)) return false;
    l->current = index;
    msleep(50);
    return true;
}
bool desktop_layout_use(struct desktop_layouts *l, enum layout which) { return switch_to(l, l->index[which]); }

void desktop_layouts_restore(struct desktop_layouts *l) {
    if (l->original >= 0 && !switch_to(l, l->original)) fprintf(stderr, "Desktop keyboard layout not restored\n");
}
