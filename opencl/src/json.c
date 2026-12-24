// EN: json.c - the growable JSON text builder (see json.h). Writers are no-ops after an
// EN: allocation failure; callers format their numbers with jb_printf and escape their
// EN: strings with jb_string, so a well-formed document only requires jb_ok() at the end.
// RU: json.c - растущий сборщик JSON-текста (см. json.h). После отказа выделения записи
// RU: становятся no-op; числа вызывающий форматирует через jb_printf, а строки экранирует
// RU: через jb_string, поэтому для корректного документа достаточно jb_ok() в конце.
#include "sv.h"
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// EN: Grows the buffer so that at least need bytes plus one NUL byte fit; doubling keeps
// EN: the amortized cost linear. On failure the sticky oom flag is set and 0 is returned.
// RU: Увеличивает буфер так, чтобы помещались минимум need байт и один NUL; удвоение держит
// RU: амортизированную стоимость линейной. При отказе ставится постоянный oom и возвращается 0.
static int jb_grow(JsonBuf *jb, size_t need) {
    if (jb->oom) return 0;
    if (need + 1 <= jb->cap) return 1;
    size_t cap = jb->cap ? jb->cap : 256;
    while (cap < need + 1) cap *= 2;
    char *p = realloc(jb->buf, cap);
    if (!p) {
        jb->oom = 1;
        return 0;
    }
    jb->buf = p;
    jb->cap = cap;
    return 1;
}

void jb_init(JsonBuf *jb) {
    jb->buf = NULL;
    jb->len = 0;
    jb->cap = 0;
    jb->oom = 0;
    // EN: a 256-byte start covers most status fragments without a second allocation
    // RU: старт в 256 байт покрывает большинство фрагментов статуса без второго выделения
    jb_grow(jb, 0);
    if (jb->buf) jb->buf[0] = 0;
}

void jb_reserve(JsonBuf *jb, size_t need) {
    jb_grow(jb, need);
}

void jb_free(JsonBuf *jb) {
    free(jb->buf);
    jb->buf = NULL;
    jb->len = 0;
    jb->cap = 0;
    // EN: oom stays as it is: jb_free does not pretend a failed builder recovered
    // RU: oom не трогаем: jb_free не делает вид, что отказавший сборщик восстановился
}

int jb_ok(const JsonBuf *jb) {
    return !jb->oom;
}

const char *jb_text(JsonBuf *jb) {
    if (jb->buf) jb->buf[jb->len] = 0;
    return jb->buf ? jb->buf : "";
}

void jb_vprintf(JsonBuf *jb, const char *fmt, va_list ap) {
    if (jb->oom) return;
    // EN: measure first, then write once: vsnprintf(NULL, 0) is the portable size query
    // RU: сначала измеряем, потом пишем один раз: vsnprintf(NULL, 0) - переносимый запрос размера
    va_list ap2;
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap2);
    va_end(ap2);
    if (need < 0 || !jb_grow(jb, jb->len + (size_t)need)) {
        if (need < 0) jb->oom = 1;
        return;
    }
    int w = vsnprintf(jb->buf + jb->len, jb->cap - jb->len, fmt, ap);
    if (w < 0) {
        jb->oom = 1;
        return;
    }
    jb->len += (size_t)w;
}

void jb_printf(JsonBuf *jb, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    jb_vprintf(jb, fmt, ap);
    va_end(ap);
}

void jb_string(JsonBuf *jb, const char *s) {
    if (jb->oom) return;
    if (!jb_grow(jb, jb->len + 1)) return;
    jb->buf[jb->len++] = '"';
    static const char hexd[] = "0123456789abcdef";
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        // EN: the two-character escapes first; every other byte >= 0x20 is copied as-is
        // RU: сначала двухсимвольные экранирования; каждый прочий байт >= 0x20 копируется как есть
        const char *esc = NULL;
        switch (c) {
            case '"': esc = "\\\""; break;
            case '\\': esc = "\\\\"; break;
            case '\b': esc = "\\b"; break;
            case '\f': esc = "\\f"; break;
            case '\n': esc = "\\n"; break;
            case '\r': esc = "\\r"; break;
            case '\t': esc = "\\t"; break;
            default: break;
        }
        if (esc) {
            if (!jb_grow(jb, jb->len + 2)) return;
            jb->buf[jb->len++] = esc[0];
            jb->buf[jb->len++] = esc[1];
        } else if (c < 0x20) {
            if (!jb_grow(jb, jb->len + 6)) return;
            jb->buf[jb->len++] = '\\';
            jb->buf[jb->len++] = 'u';
            jb->buf[jb->len++] = '0';
            jb->buf[jb->len++] = '0';
            jb->buf[jb->len++] = hexd[c >> 4];
            jb->buf[jb->len++] = hexd[c & 15];
        } else {
            if (!jb_grow(jb, jb->len + 1)) return;
            jb->buf[jb->len++] = (char)c;
        }
    }
    if (!jb_grow(jb, jb->len + 1)) return;
    jb->buf[jb->len++] = '"';
}
