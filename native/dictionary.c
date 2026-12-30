// The user's own words. Each line of the file is "Written | heard | heard ...": any heard form in the
// recognized text becomes the written one. A form after a "+" is also a hint: the recognizer is told to expect it.
// It takes 32 hints at most, so they are for words it gets wrong.
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct entry { char *heard, *written; };
static struct entry *entries;
static size_t count;
static struct bytes hint_text;

// Decodes one character.
static uint32_t next_char(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    uint32_t c = *p++;
    if (c >= 0xC0) {
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
        c &= 0x3F >> more;
        while (more-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
    }
    *s = (const char *)p;
    return c;
}
static uint32_t plain_char(const char *s) { return next_char(&s); }

// The next character in lower case (ASCII and Russian letters); others are returned as they are.
static uint32_t next_lower(const char **s) {
    uint32_t c = next_char(s);
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    return c == 0x401 ? 0x451 : c;
}

static bool is_word(uint32_t c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c < 0x2000);
}

// The end of `heard` at the start of text, whole words only, or NULL. A space in it also stands for a hyphen.
static const char *match(const char *text, const char *heard) {
    while (*heard) {
        uint32_t h = next_lower(&heard);
        if (!*text) return NULL;
        uint32_t t = next_lower(&text);
        if (h == 0x451) h = 0x435; // ё is often written е
        if (t == 0x451) t = 0x435;
        if (h != t && !(h == ' ' && t == '-')) return NULL;
    }
    const char *after = text;
    return *text && is_word(next_lower(&after)) ? NULL : text;
}

static bool starts_lower(const char *s) { const char *p = s; return next_lower(&p) == plain_char(s); }

bool dictionary_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); return false; }
    char line[1024];
    bool first = true;
    while (fgets(line, sizeof(line), f)) {
        char *s = line, *save = NULL;
        if (first && !strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
        first = false;
        if (*s == '#') continue;
        char *written = NULL;
        int field = 0;
        for (char *t = strtok_r(s, "|", &save); t; t = strtok_r(NULL, "|", &save), field++) {
            while (*t == ' ' || *t == '\t') t++;
            bool hint = *t == '+';
            char *form = trim_dup(t + hint);
            if (!*form) { free(form); if (!field) break; continue; }
            if (hint) {
                if (hint_text.n) bytes_append(&hint_text, ", ", 2);
                bytes_append(&hint_text, form, strlen(form));
            }
            if (!field) written = strdup(form); // also a heard form: gives it its capitals, or takes them away
            struct entry *grown = realloc(entries, (count + 1) * sizeof(*entries));
            if (!grown) { free(form); break; }
            entries = grown;
            entries[count++] = (struct entry){form, written};
        }
    }
    fclose(f);
    char nul = 0; bytes_append(&hint_text, &nul, 1);
    fprintf(stderr, "dictionary: %zu forms\n", count);
    return true;
}

static void capitalize(uint8_t *s) {
    if (*s >= 'a' && *s <= 'z') *s -= 32;
    else if (s[0] == 0xD0 && s[1] >= 0xB0 && s[1] <= 0xBF) s[1] -= 0x20;           // а-п
    else if (s[0] == 0xD1 && s[1] == 0x91) { s[0] = 0xD0; s[1] = 0x81; }                    // ё
    else if (s[0] == 0xD1 && s[1] >= 0x80 && s[1] <= 0x8F) { s[0] = 0xD0; s[1] += 0x20; } // р-я
}

const char *dictionary_hints(void) { return hint_text.n > 1 ? (const char *)hint_text.p : NULL; }

// Takes text and returns it, or a replacement, with the heard forms written as wanted; the longest one wins.
char *dictionary_apply(char *text) {
    if (!count) return text;
    struct bytes out = {0};
    bool in_word = false, sentence_start = true;
    for (const char *p = text; *p;) {
        const char *end = NULL, *written = NULL;
        for (size_t i = 0; !in_word && i < count; i++) {
            const char *e = match(p, entries[i].heard);
            if (e && (!end || e > end)) { end = e; written = entries[i].written; }
        }
        if (end) {
            size_t at = out.n;
            bytes_append(&out, written, strlen(written));
            if (sentence_start && !starts_lower(p)) capitalize(out.p + at);
            p = end; in_word = true; sentence_start = false;
        } else {
            const char *start = p;
            uint32_t c = next_lower(&p);
            in_word = is_word(c);
            if (in_word) sentence_start = false;
            else if (c == '.' || c == '!' || c == '?') sentence_start = true;
            bytes_append(&out, start, (size_t)(p - start));
        }
    }
    char nul = 0; bytes_append(&out, &nul, 1);
    free(text);
    return (char *)out.p;
}
