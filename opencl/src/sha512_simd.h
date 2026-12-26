// EN: sha512_simd.h - multi-buffer PBKDF2-HMAC-SHA512 with runtime SIMD dispatch (AVX-512F,
// EN: AVX2, NEON, scalar fallback). Accepts the exact same pre-packed 128-byte key blocks and
// EN: salt blocks as the GPU kernels. Precomputes ipad/opad states once per candidate so each
// EN: PBKDF2 iteration performs only 2 SHA-512 compressions instead of 4.
// RU: sha512_simd.h - многобуферный PBKDF2-HMAC-SHA512 с диспетчеризацией SIMD во время
// RU: выполнения (AVX-512F, AVX2, NEON, скалярный fallback). Принимает те же упакованные
// RU: 128-байтные блоки ключей и соли, что и GPU-ядра. Предвычисляет состояния ipad/opad один
// RU: раз на кандидата, поэтому каждая итерация PBKDF2 делает 2 сжатия SHA-512 вместо 4.
#ifndef SV_SHA512_SIMD_H
#define SV_SHA512_SIMD_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    SHA512_SIMD_SCALAR = 0,
    SHA512_SIMD_NEON   = 1,
    SHA512_SIMD_AVX2   = 2,
    SHA512_SIMD_AVX512 = 3
} Sha512SimdKind;

// EN: Bitmask (1u << Sha512SimdKind) of paths compiled into this binary and safe to execute
// EN: on the current CPU (verified via CPUID + XGETBV on x86_64).
// RU: Битовая маска (1u << Sha512SimdKind) путей, скомпилированных в бинарник и безопасных
// RU: на текущем CPU (проверено через CPUID + XGETBV на x86_64).
uint32_t sha512_simd_available_mask(void);

// EN: Best available SIMD path on the current CPU.
// RU: Лучший доступный SIMD-путь на текущем CPU.
Sha512SimdKind sha512_simd_best(void);

// EN: Short printable name: "AVX-512F", "AVX2", "NEON" or "scalar".
// RU: Короткое имя для вывода: "AVX-512F", "AVX2", "NEON" или "scalar".
const char *sha512_simd_name(Sha512SimdKind kind);

// EN: Number of candidates processed simultaneously by one invocation of `kind`.
// RU: Число кандидатов, обрабатываемых параллельно одним проходом `kind`.
int sha512_simd_lanes(Sha512SimdKind kind);

// EN: Computes PBKDF2-HMAC-SHA512 (single 64-byte block) for `n` candidates using `kind`.
// EN: keys:   n * 16 big-endian 64-bit words (output of key_block()).
// EN: salt:   16 big-endian 64-bit words (output of salt_block()).
// EN: out:    n * 8 big-endian 64-bit words (PBKDF2 output T).
// EN: cancel: if non-NULL, checked between chunks of `chunk_iters` iterations.
// EN: Returns 0 on success, -2 if cancelled, -1 on invalid arguments or unsupported `kind`.
// RU: Вычисляет PBKDF2-HMAC-SHA512 (один 64-байтный блок) для `n` кандидатов с помощью `kind`.
// RU: keys:   n * 16 big-endian 64-битных слов (вывод key_block()).
// RU: salt:   16 big-endian 64-битных слов (вывод salt_block()).
// RU: out:    n * 8 big-endian 64-битных слов (вывод PBKDF2 T).
// RU: cancel: если не NULL, проверяется между чанками по `chunk_iters` итераций.
// RU: Возвращает 0 при успехе, -2 при отмене, -1 при неверных аргументах или неподдерживаемом `kind`.
int pbkdf2_sha512_dispatch(Sha512SimdKind kind,
                           const uint64_t *keys, uint32_t n,
                           const uint64_t salt[16], uint32_t iters,
                           uint32_t chunk_iters, const volatile sig_atomic_t *cancel,
                           uint64_t *out);

// EN: Same as pbkdf2_sha512_dispatch(), checking an array of cancellation flags (e.g. signal,
// EN: control-file and scheduler stop flags) without referencing process globals in Layer 1/2.
// RU: То же, что pbkdf2_sha512_dispatch(), но проверяет массив флагов отмены (сигнал, control,
// RU: планировщик) без прямого обращения к глобальным переменным в слое криптопримитивов.
int pbkdf2_sha512_dispatch_ex(Sha512SimdKind kind,
                              const uint64_t *keys, uint32_t n,
                              const uint64_t salt[16], uint32_t iters,
                              uint32_t chunk_iters,
                              const volatile sig_atomic_t *const *cancels, int n_cancels,
                              uint64_t *out);

// EN: Computes the SLIP-0010 ed25519 private seed (path m/44'/607'/0') from a 64-byte
// EN: BIP39 seed stored as 8 big-endian 64-bit words, using precomputed master-key states
// EN: mkey[16] ("ed25519 seed" ipad/opad). Writes 4 big-endian 64-bit words to out.
// RU: Вычисляет приватный seed SLIP-0010 ed25519 (путь m/44'/607'/0') из 64-байтного seed
// RU: BIP39 в виде 8 big-endian 64-битных слов, используя предвычисленные состояния
// RU: мастер-ключа mkey[16] (ipad/opad "ed25519 seed"). Пишет 4 big-endian слова в out.
void slip10_words(const uint64_t seed[8], const uint64_t mkey[16], uint64_t out[4]);

// EN: Precomputes the ipad (st[0..7]) and opad (st[8..15]) SHA-512 states for a 128-byte
// EN: key block (16 big-endian 64-bit words).
// RU: Предвычисляет состояния SHA-512 ipad (st[0..7]) и opad (st[8..15]) для 128-байтного
// RU: блока ключа (16 big-endian 64-битных слов).
void sha512_hmac_precompute(const uint64_t kb[16], uint64_t st[16]);

#endif
