#include "app.h"
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int emit_ev(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev; memset(&ev,0,sizeof(ev)); ev.type=type; ev.code=code; ev.value=value;
    return write(fd,&ev,sizeof(ev)) == sizeof(ev) ? 0 : -1;
}
static void key_ev(int fd, int code, bool down) { emit_ev(fd,EV_KEY,code,down?1:0); emit_ev(fd,EV_SYN,SYN_REPORT,0); usleep(8000); }
static void tap(int fd, int code, bool shift) { if(shift) key_ev(fd,KEY_LEFTSHIFT,true); key_ev(fd,code,true); key_ev(fd,code,false); if(shift) key_ev(fd,KEY_LEFTSHIFT,false); }

typedef struct { char ch; int key; bool shift; } keymap;
static keymap maps[] = {
 {'a',KEY_A,false},{'b',KEY_B,false},{'c',KEY_C,false},{'d',KEY_D,false},{'e',KEY_E,false},{'f',KEY_F,false},{'g',KEY_G,false},{'h',KEY_H,false},{'i',KEY_I,false},{'j',KEY_J,false},{'k',KEY_K,false},{'l',KEY_L,false},{'m',KEY_M,false},{'n',KEY_N,false},{'o',KEY_O,false},{'p',KEY_P,false},{'q',KEY_Q,false},{'r',KEY_R,false},{'s',KEY_S,false},{'t',KEY_T,false},{'u',KEY_U,false},{'v',KEY_V,false},{'w',KEY_W,false},{'x',KEY_X,false},{'y',KEY_Y,false},{'z',KEY_Z,false},
 {'A',KEY_A,true},{'B',KEY_B,true},{'C',KEY_C,true},{'D',KEY_D,true},{'E',KEY_E,true},{'F',KEY_F,true},{'G',KEY_G,true},{'H',KEY_H,true},{'I',KEY_I,true},{'J',KEY_J,true},{'K',KEY_K,true},{'L',KEY_L,true},{'M',KEY_M,true},{'N',KEY_N,true},{'O',KEY_O,true},{'P',KEY_P,true},{'Q',KEY_Q,true},{'R',KEY_R,true},{'S',KEY_S,true},{'T',KEY_T,true},{'U',KEY_U,true},{'V',KEY_V,true},{'W',KEY_W,true},{'X',KEY_X,true},{'Y',KEY_Y,true},{'Z',KEY_Z,true},
 {'1',KEY_1,false},{'2',KEY_2,false},{'3',KEY_3,false},{'4',KEY_4,false},{'5',KEY_5,false},{'6',KEY_6,false},{'7',KEY_7,false},{'8',KEY_8,false},{'9',KEY_9,false},{'0',KEY_0,false},
 {'!',KEY_1,true},{'@',KEY_2,true},{'#',KEY_3,true},{'$',KEY_4,true},{'%',KEY_5,true},{'^',KEY_6,true},{'&',KEY_7,true},{'*',KEY_8,true},{'(',KEY_9,true},{')',KEY_0,true},
 {' ',KEY_SPACE,false},{'\n',KEY_ENTER,false},{'-',KEY_MINUS,false},{'_',KEY_MINUS,true},{'=',KEY_EQUAL,false},{'+',KEY_EQUAL,true},{'[',KEY_LEFTBRACE,false},{'{',KEY_LEFTBRACE,true},{']',KEY_RIGHTBRACE,false},{'}',KEY_RIGHTBRACE,true},{'\\',KEY_BACKSLASH,false},{'|',KEY_BACKSLASH,true},{';',KEY_SEMICOLON,false},{':',KEY_SEMICOLON,true},{'\'',KEY_APOSTROPHE,false},{'"',KEY_APOSTROPHE,true},{'`',KEY_GRAVE,false},{'~',KEY_GRAVE,true},{',',KEY_COMMA,false},{'<',KEY_COMMA,true},{'.',KEY_DOT,false},{'>',KEY_DOT,true},{'/',KEY_SLASH,false},{'?',KEY_SLASH,true}
};
void type_text(int fd, const char *s) {
    for(const unsigned char *p=(const unsigned char*)s; *p; p++) {
        bool found=false;
        for(size_t i=0;i<sizeof(maps)/sizeof(maps[0]);i++) if(maps[i].ch==(char)*p) { tap(fd,maps[i].key,maps[i].shift); found=true; break; }
        if(!found) fprintf(stderr,"skip char 0x%02x\n", *p);
    }
}

// The letters of the Russian and the Ukrainian layout, each on the key that has the letter below it in the US one.
struct letters { const char *lower, *upper, *keys; };
static const struct letters letters[LAYOUTS] = {
    [LAYOUT_RU] = {"йцукенгшщзхъфывапролджэячсмитьбюё", "ЙЦУКЕНГШЩЗХЪФЫВАПРОЛДЖЭЯЧСМИТЬБЮЁ", "qwertyuiop[]asdfghjkl;'zxcvbnm,.`"},
    [LAYOUT_UA] = {"йцукенгшщзхїфівапролджєячсмитьбю", "ЙЦУКЕНГШЩЗХЇФІВАПРОЛДЖЄЯЧСМИТЬБЮ", "qwertyuiop[]asdfghjkl;'zxcvbnm,."},
};
// Their other characters: the character, then the one on that key in the US layout. The rest of ASCII is not on them.
static const char punctuation[][2] = {
    {' ',' '},{'0','0'},{'1','1'},{'2','2'},{'3','3'},{'4','4'},{'5','5'},{'6','6'},{'7','7'},{'8','8'},{'9','9'},
    {'-','-'},{'_','_'},{'=','='},{'+','+'},{'!','!'},{'%','%'},{'*','*'},{'(','('},{')',')'},
    {'.','/'},{',','?'},{'?','&'},{'"','@'},{';','$'},{':','^'},
};

static size_t char_bytes(const char *s) {
    size_t n = 1;
    while (((unsigned char)s[n] & 0xC0) == 0x80) n++;
    return n;
}

// What to type in the US layout's terms for the character at s to appear in this layout, or 0.
static char key_in(enum layout l, const char *s) {
    size_t n = char_bytes(s);
    if (l == LAYOUT_US) return n == 1 && (unsigned char)*s < 0x80 ? *s : 0;
    if (n == 1) {
        for (size_t i = 0; i < sizeof(punctuation) / sizeof(punctuation[0]); i++) if (punctuation[i][0] == *s) return punctuation[i][1];
        return 0;
    }
    const char *lower = letters[l].lower, *upper = letters[l].upper;
    for (const char *k = letters[l].keys; *k; k++, lower += 2, upper += 2) { // all of them take 2 bytes
        if (n == 2 && !strncmp(s, lower, 2)) return *k;
        if (n == 2 && !strncmp(s, upper, 2)) {
            static const char plain[] = "[];',.`", shifted[] = "{}:\"<>~";
            const char *at = strchr(plain, *k);
            return at ? shifted[at - plain] : (char)(*k - 32);
        }
    }
    return 0;
}

// The layout for the text from s on, now that `current` lacks its first character.
static enum layout pick_layout(const struct desktop_layouts *d, const char *s) {
    enum layout best = LAYOUT_US;
    size_t reach = 0;
    for (int l = 0; l < LAYOUTS; l++) {
        if (l != LAYOUT_US && d->index[l] < 0) continue;
        const char *p = s;
        while (*p && key_in(l, p)) p += char_bytes(p);
        if ((size_t)(p - s) > reach) { reach = (size_t)(p - s); best = l; }
    }
    return best;
}

// The nested Desktop: keys, in whichever of its layouts has the character. For one that none has, IBus Unicode entry:
// Ctrl+Shift+U, the hex code, Space. That shows the code meanwhile, and is slower.
static void type_in_desktop(int fd, uint32_t pid, const char *s) {
    struct desktop_layouts d;
    desktop_layouts_read(pid, &d);
    enum layout now = pick_layout(&d, s);
    if (!desktop_layout_use(&d, now) && now != LAYOUT_US) { now = LAYOUT_US; desktop_layout_use(&d, now); }
    for (const char *p = s; *p; p += char_bytes(p)) {
        if (!key_in(now, p)) {
            enum layout next = pick_layout(&d, p);
            if (next != now && (desktop_layout_use(&d, next) || next == LAYOUT_US)) now = next;
        }
        char key[2] = {key_in(now, p), 0};
        if (key[0]) { type_text(fd, key); continue; }
        const unsigned char *b = (const unsigned char *)p;
        size_t n = char_bytes(p);
        uint32_t cp = n == 1 ? *b : *b & (0x7F >> n);
        for (size_t i = 1; i < n; i++) cp = cp << 6 | (b[i] & 0x3F);
        char hex[16]; snprintf(hex, sizeof(hex), "%x", cp);
        if (now != LAYOUT_US) { desktop_layout_use(&d, LAYOUT_US); now = LAYOUT_US; }
        key_ev(fd,KEY_LEFTCTRL,true); tap(fd,KEY_U,true); key_ev(fd,KEY_LEFTCTRL,false);
        type_text(fd,hex); tap(fd,KEY_SPACE,false);
    }
    desktop_layouts_restore(&d);
}
bool output_text(app *a, const char *s) {
    if (!strcmp(a->text_output,"gamescope")) return gamescope_type_text(a->text_socket, s);
    if (a->ufd<0) return false;
    if (!strcmp(s,"\n")) { type_text(a->ufd, s); return true; } // Enter is the same key in every layout
    uint32_t desktop = nested_desktop_pid(a->display);
    if (!desktop && strcmp(a->text_output,"desktop")) return gamescope_type_text(a->text_socket, s);
    type_in_desktop(a->ufd, desktop, s);
    return true;
}
void *type_thread_main(void *vp) {
    app *a=vp; char *text=NULL;
    while(textq_pop(&a->textq, &text)) {
        if (a->quiet) fprintf(stderr,"type: <redacted>\n");
        else fprintf(stderr,"type: '%s'\n", text);
        if(!a->dry_run && !output_text(a, text)) fprintf(stderr,"text not typed\n");
        free(text);
    }
    return NULL;
}
int setup_uinput(const char *path) {
    int fd=open(path,O_WRONLY|O_NONBLOCK); if(fd<0) return -1;
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    int keys[] = {KEY_LEFTSHIFT,KEY_LEFTCTRL,KEY_SPACE,KEY_ENTER,KEY_MINUS,KEY_EQUAL,KEY_LEFTBRACE,KEY_RIGHTBRACE,KEY_BACKSLASH,KEY_SEMICOLON,KEY_APOSTROPHE,KEY_GRAVE,KEY_COMMA,KEY_DOT,KEY_SLASH,KEY_1,KEY_2,KEY_3,KEY_4,KEY_5,KEY_6,KEY_7,KEY_8,KEY_9,KEY_0,KEY_A,KEY_B,KEY_C,KEY_D,KEY_E,KEY_F,KEY_G,KEY_H,KEY_I,KEY_J,KEY_K,KEY_L,KEY_M,KEY_N,KEY_O,KEY_P,KEY_Q,KEY_R,KEY_S,KEY_T,KEY_U,KEY_V,KEY_W,KEY_X,KEY_Y,KEY_Z};
    for(size_t i=0;i<sizeof(keys)/sizeof(keys[0]);i++) ioctl(fd, UI_SET_KEYBIT, keys[i]);
    struct uinput_setup us; memset(&us,0,sizeof(us)); snprintf(us.name,sizeof(us.name),"steam-frame-dictation"); us.id.bustype=BUS_USB; us.id.vendor=0x28de; us.id.product=0xd1c7; us.id.version=1;
    if(ioctl(fd, UI_DEV_SETUP, &us)<0 || ioctl(fd, UI_DEV_CREATE)<0) { close(fd); return -1; }
    msleep(200); return fd;
}
