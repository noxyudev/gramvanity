// EN: json.h - a growable UTF-8 JSON text builder for the Control Center contracts
// EN: (status.json, run.lock, --pattern-info and the JSON modes). It only ever produces
// EN: text: numbers are formatted by the caller through jb_printf, strings go through
// EN: jb_string, which applies the mandatory JSON escaping. No parsing, no DOM.
// RU: json.h - растущий сборщик JSON-текста в UTF-8 для контрактов Control Center
// RU: (status.json, run.lock, --pattern-info и JSON-режимы). Он производит только текст:
// RU: числа форматирует вызывающий через jb_printf, строки идут через jb_string, которая
// RU: применяет обязательное JSON-экранирование. Ни разбора, ни DOM-дерева.
#ifndef SV_JSON_H
#define SV_JSON_H

#include <stddef.h>
#include <stdarg.h>

typedef struct {
    char *buf;   // EN: heap buffer, always NUL-terminated at buf[len] | RU: куча, всегда NUL на buf[len]
    size_t len;  // EN: bytes used, without the NUL | RU: занято байт, без NUL
    size_t cap;  // EN: allocated bytes | RU: выделено байт
    int oom;     // EN: sticky allocation failure; every writer becomes a no-op once set
                 // RU: постоянный отказ выделения; после него все записи становятся no-op
} JsonBuf;

// EN: Initializes the builder with a small preallocated buffer; never returns NULL state.
// RU: Инициализирует сборщик небольшим заранее выделенным буфером; NULL-состояния не бывает.
void jb_init(JsonBuf *jb);
// EN: Pre-allocates room for at least need bytes plus the trailing NUL, so later writes up
// EN: to that size cannot trigger realloc (used by status_init for the die() fatal path).
// RU: Заранее выделяет место минимум под need байт и завершающий NUL, чтобы дальнейшие записи
// RU: до этого размера не вызывали realloc (используется status_init для пути die()).
void jb_reserve(JsonBuf *jb, size_t need);
// EN: Releases the buffer; the builder must be re-initialized before reuse.
// RU: Освобождает буфер; перед повторным использованием нужен jb_init.
void jb_free(JsonBuf *jb);
// EN: 1 while the builder is usable (no allocation failure happened yet).
// RU: 1, пока сборщик работоспособен (отказа выделения ещё не было).
int jb_ok(const JsonBuf *jb);
// EN: NUL-terminates and returns the text. After an allocation failure this is an
// EN: incomplete string: callers must check jb_ok() before using it.
// RU: Завершает строку NUL и возвращает текст. После отказа выделения это неполная строка:
// RU: вызывающий обязан проверить jb_ok() перед использованием.
const char *jb_text(JsonBuf *jb);

// EN: Appends one printf-formatted fragment. Conversions are emitted verbatim, so the
// EN: caller is responsible for using JSON-safe number formats (%d, %u, %llu, %g, %.1f).
// RU: Добавляет фрагмент, отформатированный printf. Преобразования попадают в текст как есть,
// RU: поэтому вызывающий отвечает за JSON-безопасные форматы чисел (%d, %u, %llu, %g, %.1f).
void jb_printf(JsonBuf *jb, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void jb_vprintf(JsonBuf *jb, const char *fmt, va_list ap);

// EN: Appends one JSON string literal with the surrounding quotes: escapes \" \\ \b \f
// EN: \n \r \t, writes other control bytes (< 0x20) as \u00XX (lower-case hex) and passes
// EN: every byte >= 0x20 through unchanged, including UTF-8 multi-byte sequences and DEL.
// EN: The input is a NUL-terminated UTF-8 byte string; it is not validated here.
// RU: Добавляет JSON-строку с кавычками: экранирует \" \\ \b \f \n \r \t, прочие управляющие
// RU: байты (< 0x20) пишет как \u00XX (строчные hex), а каждый байт >= 0x20 пропускает без
// RU: изменений, включая многобайтовые последовательности UTF-8 и DEL. Вход — NUL-терминированная
// RU: UTF-8-байтовая строка; её корректность здесь не проверяется.
void jb_string(JsonBuf *jb, const char *s);

#endif
