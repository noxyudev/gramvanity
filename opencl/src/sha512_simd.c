// EN: sha512_simd.c - multi-buffer PBKDF2-HMAC-SHA512 with safe runtime SIMD dispatch.
// EN: AVX2 and AVX-512F functions use per-function target attributes so the Makefile needs no
// EN: global -mavx2 / -mavx512f flags and the binary never SIGILLs on older CPUs or VMs.
// RU: sha512_simd.c - многобуферный PBKDF2-HMAC-SHA512 с безопасной диспетчеризацией SIMD.
// RU: Функции AVX2 и AVX-512F используют пофункциональные атрибуты target, поэтому Makefile не
// RU: требует глобальных флагов -mavx2 / -mavx512f, и бинарник не падает с SIGILL на старых
// RU: CPU и виртуальных машинах.
#include "sv.h"
#include "sha512_simd.h"

#include <string.h>

#include "third_party/monocypher/monocypher.h"

static inline int simd_is_cancelled(const volatile sig_atomic_t *const *cancels, int n_cancels) {
    for (int i = 0; i < n_cancels; i++) {
        if (cancels[i] && *cancels[i]) return 1;
    }
    return 0;
}

#if defined(__x86_64__) || defined(_M_X64)
#define GV_X86_64 1
#if defined(__GNUC__) || defined(__clang__)
#include <cpuid.h>
#include <immintrin.h>
#define GV_X86_INTRIN 1
#endif
#endif

#if (defined(__aarch64__) || defined(_M_ARM64)) && defined(__ARM_NEON)
#include <arm_neon.h>
#define GV_ARM_NEON 1
#endif

static const uint64_t IV512_C[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
};

static const uint64_t K512_C[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

#define PAD64_MARK 0x8000000000000000ULL
#define PAD64_BITS ((uint64_t)(128 + 64) * 8)

// ---------------------------------------------------------------- scalar SHA-512 & helpers

#define S_ROTR(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
#define S_BS0(x) (S_ROTR(x, 28) ^ S_ROTR(x, 34) ^ S_ROTR(x, 39))
#define S_BS1(x) (S_ROTR(x, 14) ^ S_ROTR(x, 18) ^ S_ROTR(x, 41))
#define S_SS0(x) (S_ROTR(x, 1) ^ S_ROTR(x, 8) ^ ((x) >> 7))
#define S_SS1(x) (S_ROTR(x, 19) ^ S_ROTR(x, 61) ^ ((x) >> 6))
#define S_CH(x, y, z) ((z) ^ ((x) & ((y) ^ (z))))
#define S_MAJ(x, y, z) (((x) & (y)) | ((z) & ((x) | (y))))

static void sha512_compress_scalar(uint64_t st[8], uint64_t w[16]) {
    uint64_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint64_t e = st[4], f = st[5], g = st[6], h = st[7];
#define S_RND(a, b, c, d, e, f, g, h, wv, i) \
    do { \
        uint64_t t1 = h + S_BS1(e) + S_CH(e, f, g) + K512_C[i] + (wv); \
        uint64_t t2 = S_BS0(a) + S_MAJ(a, b, c); \
        d += t1; \
        h = t1 + t2; \
    } while (0)
#define S_EXP(i) (w[(i) & 15] += S_SS1(w[((i) - 2) & 15]) + w[((i) - 7) & 15] + S_SS0(w[((i) - 15) & 15]))
#define S_R8(i) \
    S_RND(a, b, c, d, e, f, g, h, w[(i) + 0], (i) + 0); \
    S_RND(h, a, b, c, d, e, f, g, w[(i) + 1], (i) + 1); \
    S_RND(g, h, a, b, c, d, e, f, w[(i) + 2], (i) + 2); \
    S_RND(f, g, h, a, b, c, d, e, w[(i) + 3], (i) + 3); \
    S_RND(e, f, g, h, a, b, c, d, w[(i) + 4], (i) + 4); \
    S_RND(d, e, f, g, h, a, b, c, w[(i) + 5], (i) + 5); \
    S_RND(c, d, e, f, g, h, a, b, w[(i) + 6], (i) + 6); \
    S_RND(b, c, d, e, f, g, h, a, w[(i) + 7], (i) + 7);
#define S_R8X(i) \
    S_RND(a, b, c, d, e, f, g, h, S_EXP((i) + 0), (i) + 0); \
    S_RND(h, a, b, c, d, e, f, g, S_EXP((i) + 1), (i) + 1); \
    S_RND(g, h, a, b, c, d, e, f, S_EXP((i) + 2), (i) + 2); \
    S_RND(f, g, h, a, b, c, d, e, S_EXP((i) + 3), (i) + 3); \
    S_RND(e, f, g, h, a, b, c, d, S_EXP((i) + 4), (i) + 4); \
    S_RND(d, e, f, g, h, a, b, c, S_EXP((i) + 5), (i) + 5); \
    S_RND(c, d, e, f, g, h, a, b, S_EXP((i) + 6), (i) + 6); \
    S_RND(b, c, d, e, f, g, h, a, S_EXP((i) + 7), (i) + 7);
    S_R8(0) S_R8(8)
    S_R8X(16) S_R8X(24) S_R8X(32) S_R8X(40) S_R8X(48) S_R8X(56) S_R8X(64) S_R8X(72)
#undef S_R8X
#undef S_R8
#undef S_EXP
#undef S_RND
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

static void pad64_scalar(uint64_t w[16]) {
    w[8] = PAD64_MARK;
    w[9] = 0; w[10] = 0; w[11] = 0; w[12] = 0; w[13] = 0; w[14] = 0;
    w[15] = PAD64_BITS;
}

void sha512_hmac_precompute(const uint64_t kb[16], uint64_t st[16]) {
    uint64_t w[16];
    memcpy(st, IV512_C, 64);
    for (int j = 0; j < 16; j++) w[j] = kb[j] ^ 0x3636363636363636ULL;
    sha512_compress_scalar(st, w);
    memcpy(st + 8, IV512_C, 64);
    for (int j = 0; j < 16; j++) w[j] = kb[j] ^ 0x5c5c5c5c5c5c5c5cULL;
    sha512_compress_scalar(st + 8, w);
    crypto_wipe(w, sizeof w);
}

void slip10_words(const uint64_t seed[8], const uint64_t mkey[16], uint64_t out[4]) {
    uint64_t w[16], s[8], I[8];
    for (int j = 0; j < 8; j++) { w[j] = seed[j]; s[j] = mkey[j]; }
    pad64_scalar(w);
    sha512_compress_scalar(s, w);
    for (int j = 0; j < 8; j++) { w[j] = s[j]; I[j] = mkey[8 + j]; }
    pad64_scalar(w);
    sha512_compress_scalar(I, w);

    static const uint32_t path[3] = {44u, 607u, 0u};
    for (int level = 0; level < 3; level++) {
        uint64_t kb[16], st[16];
        for (int j = 0; j < 4; j++) kb[j] = I[4 + j];
        for (int j = 4; j < 16; j++) kb[j] = 0;
        sha512_hmac_precompute(kb, st);
        uint64_t idx = (uint64_t)(path[level] | 0x80000000u);
        w[0] = I[0] >> 8;
        w[1] = (I[0] << 56) | (I[1] >> 8);
        w[2] = (I[1] << 56) | (I[2] >> 8);
        w[3] = (I[2] << 56) | (I[3] >> 8);
        w[4] = (I[3] << 56) | (idx << 24) | (0x80ULL << 16);
        for (int j = 5; j < 15; j++) w[j] = 0;
        w[15] = (uint64_t)(128 + 37) * 8;
        memcpy(s, st, 64);
        sha512_compress_scalar(s, w);
        for (int j = 0; j < 8; j++) { w[j] = s[j]; I[j] = st[8 + j]; }
        pad64_scalar(w);
        sha512_compress_scalar(I, w);
        crypto_wipe(kb, sizeof kb);
        crypto_wipe(st, sizeof st);
    }
    for (int j = 0; j < 4; j++) out[j] = I[j];
    crypto_wipe(w, sizeof w);
    crypto_wipe(s, sizeof s);
    crypto_wipe(I, sizeof I);
}

static int pbkdf2_scalar_one(const uint64_t kb[16], const uint64_t salt[16],
                             uint32_t iters, uint32_t chunk_iters,
                             const volatile sig_atomic_t *const *cancels, int n_cancels,
                             uint64_t out[8]) {
    if (simd_is_cancelled(cancels, n_cancels)) return -2;
    uint64_t st[16], w[16], u[8], t[8], s[8];
    sha512_hmac_precompute(kb, st);
    // EN: U1 = HMAC(key, salt || INT(1)) | RU: U1 = HMAC(key, salt || INT(1))
    memcpy(u, st, 64);
    memcpy(w, salt, 128);
    sha512_compress_scalar(u, w);
    memcpy(t, st + 8, 64);
    memcpy(w, u, 64);
    pad64_scalar(w);
    sha512_compress_scalar(t, w);
    memcpy(u, t, 64);

    int rc = 0;
    uint32_t step = chunk_iters ? chunk_iters : 1;
    for (uint32_t done = 1; done < iters;) {
        if (simd_is_cancelled(cancels, n_cancels)) { rc = -2; break; }
        uint32_t end = iters - done < step ? iters : done + step;
        for (; done < end; done++) {
            memcpy(s, st, 64);
            memcpy(w, u, 64);
            pad64_scalar(w);
            sha512_compress_scalar(s, w);
            memcpy(u, st + 8, 64);
            memcpy(w, s, 64);
            pad64_scalar(w);
            sha512_compress_scalar(u, w);
            for (int j = 0; j < 8; j++) t[j] ^= u[j];
        }
    }
    if (rc == 0) memcpy(out, t, 64);
    crypto_wipe(st, sizeof st);
    crypto_wipe(w, sizeof w);
    crypto_wipe(u, sizeof u);
    crypto_wipe(t, sizeof t);
    crypto_wipe(s, sizeof s);
    return rc;
}

static int pbkdf2_scalar(const uint64_t *keys, uint32_t n, const uint64_t salt[16],
                         uint32_t iters, uint32_t chunk_iters,
                         const volatile sig_atomic_t *const *cancels, int n_cancels,
                         uint64_t *out) {
    for (uint32_t i = 0; i < n; i++) {
        int rc = pbkdf2_scalar_one(keys + (size_t)i * 16, salt, iters, chunk_iters,
                                   cancels, n_cancels, out + (size_t)i * 8);
        if (rc != 0) return rc;
    }
    return 0;
}

// ---------------------------------------------------------------- x86_64 AVX2 (4 lanes)

#if defined(GV_X86_INTRIN)
__attribute__((target("avx2")))
static inline __m256i avx2_rotr(__m256i x, int n) {
    return _mm256_or_si256(_mm256_srli_epi64(x, n), _mm256_slli_epi64(x, 64 - n));
}

__attribute__((target("avx2")))
static void sha512_compress_avx2(__m256i st[8], __m256i w[16]) {
    __m256i a = st[0], b = st[1], c = st[2], d = st[3];
    __m256i e = st[4], f = st[5], g = st[6], h = st[7];
#define A2_BS0(x) _mm256_xor_si256(_mm256_xor_si256(avx2_rotr(x, 28), avx2_rotr(x, 34)), avx2_rotr(x, 39))
#define A2_BS1(x) _mm256_xor_si256(_mm256_xor_si256(avx2_rotr(x, 14), avx2_rotr(x, 18)), avx2_rotr(x, 41))
#define A2_SS0(x) _mm256_xor_si256(_mm256_xor_si256(avx2_rotr(x, 1), avx2_rotr(x, 8)), _mm256_srli_epi64(x, 7))
#define A2_SS1(x) _mm256_xor_si256(_mm256_xor_si256(avx2_rotr(x, 19), avx2_rotr(x, 61)), _mm256_srli_epi64(x, 6))
#define A2_CH(x, y, z) _mm256_xor_si256(z, _mm256_and_si256(x, _mm256_xor_si256(y, z)))
#define A2_MAJ(x, y, z) _mm256_or_si256(_mm256_and_si256(x, y), _mm256_and_si256(z, _mm256_or_si256(x, y)))
#define A2_RND(a, b, c, d, e, f, g, h, wv, i) \
    do { \
        __m256i kv = _mm256_set1_epi64x((long long)K512_C[i]); \
        __m256i t1 = _mm256_add_epi64(_mm256_add_epi64(_mm256_add_epi64(h, A2_BS1(e)), \
                                                       _mm256_add_epi64(A2_CH(e, f, g), kv)), (wv)); \
        __m256i t2 = _mm256_add_epi64(A2_BS0(a), A2_MAJ(a, b, c)); \
        d = _mm256_add_epi64(d, t1); \
        h = _mm256_add_epi64(t1, t2); \
    } while (0)
#define A2_EXP(i) (w[(i) & 15] = _mm256_add_epi64( \
        _mm256_add_epi64(w[(i) & 15], A2_SS1(w[((i) - 2) & 15])), \
        _mm256_add_epi64(w[((i) - 7) & 15], A2_SS0(w[((i) - 15) & 15]))))
#define A2_R8(i) \
    A2_RND(a, b, c, d, e, f, g, h, w[(i) + 0], (i) + 0); \
    A2_RND(h, a, b, c, d, e, f, g, w[(i) + 1], (i) + 1); \
    A2_RND(g, h, a, b, c, d, e, f, w[(i) + 2], (i) + 2); \
    A2_RND(f, g, h, a, b, c, d, e, w[(i) + 3], (i) + 3); \
    A2_RND(e, f, g, h, a, b, c, d, w[(i) + 4], (i) + 4); \
    A2_RND(d, e, f, g, h, a, b, c, w[(i) + 5], (i) + 5); \
    A2_RND(c, d, e, f, g, h, a, b, w[(i) + 6], (i) + 6); \
    A2_RND(b, c, d, e, f, g, h, a, w[(i) + 7], (i) + 7);
#define A2_R8X(i) \
    A2_RND(a, b, c, d, e, f, g, h, A2_EXP((i) + 0), (i) + 0); \
    A2_RND(h, a, b, c, d, e, f, g, A2_EXP((i) + 1), (i) + 1); \
    A2_RND(g, h, a, b, c, d, e, f, A2_EXP((i) + 2), (i) + 2); \
    A2_RND(f, g, h, a, b, c, d, e, A2_EXP((i) + 3), (i) + 3); \
    A2_RND(e, f, g, h, a, b, c, d, A2_EXP((i) + 4), (i) + 4); \
    A2_RND(d, e, f, g, h, a, b, c, A2_EXP((i) + 5), (i) + 5); \
    A2_RND(c, d, e, f, g, h, a, b, A2_EXP((i) + 6), (i) + 6); \
    A2_RND(b, c, d, e, f, g, h, a, A2_EXP((i) + 7), (i) + 7);
    A2_R8(0) A2_R8(8)
    A2_R8X(16) A2_R8X(24) A2_R8X(32) A2_R8X(40) A2_R8X(48) A2_R8X(56) A2_R8X(64) A2_R8X(72)
#undef A2_R8X
#undef A2_R8
#undef A2_EXP
#undef A2_RND
#undef A2_MAJ
#undef A2_CH
#undef A2_SS1
#undef A2_SS0
#undef A2_BS1
#undef A2_BS0
    st[0] = _mm256_add_epi64(st[0], a); st[1] = _mm256_add_epi64(st[1], b);
    st[2] = _mm256_add_epi64(st[2], c); st[3] = _mm256_add_epi64(st[3], d);
    st[4] = _mm256_add_epi64(st[4], e); st[5] = _mm256_add_epi64(st[5], f);
    st[6] = _mm256_add_epi64(st[6], g); st[7] = _mm256_add_epi64(st[7], h);
}

__attribute__((target("avx2")))
static inline void pad64_avx2(__m256i w[16]) {
    __m256i zero = _mm256_setzero_si256();
    w[8] = _mm256_set1_epi64x((long long)PAD64_MARK);
    w[9] = zero; w[10] = zero; w[11] = zero;
    w[12] = zero; w[13] = zero; w[14] = zero;
    w[15] = _mm256_set1_epi64x((long long)PAD64_BITS);
}

__attribute__((target("avx2")))
static int pbkdf2_avx2(const uint64_t *keys, uint32_t n, const uint64_t salt[16],
                       uint32_t iters, uint32_t chunk_iters,
                       const volatile sig_atomic_t *const *cancels, int n_cancels,
                       uint64_t *out) {
    uint32_t step = chunk_iters ? chunk_iters : 1;
    uint32_t i = 0;
    for (; i + 4 <= n; i += 4) {
        if (simd_is_cancelled(cancels, n_cancels)) return -2;
        __m256i ist[8], ost[8], w[16], u[8], t[8], s[8];
        __m256i ipad = _mm256_set1_epi64x((long long)0x3636363636363636ULL);
        __m256i opad = _mm256_set1_epi64x((long long)0x5c5c5c5c5c5c5c5cULL);
        for (int j = 0; j < 8; j++) {
            ist[j] = _mm256_set1_epi64x((long long)IV512_C[j]);
            ost[j] = ist[j];
        }
        const uint64_t *k0 = keys + (size_t)(i + 0) * 16;
        const uint64_t *k1 = keys + (size_t)(i + 1) * 16;
        const uint64_t *k2 = keys + (size_t)(i + 2) * 16;
        const uint64_t *k3 = keys + (size_t)(i + 3) * 16;
        for (int j = 0; j < 16; j++) {
            __m256i kv = _mm256_set_epi64x((long long)k3[j], (long long)k2[j],
                                           (long long)k1[j], (long long)k0[j]);
            w[j] = _mm256_xor_si256(kv, ipad);
        }
        sha512_compress_avx2(ist, w);
        for (int j = 0; j < 16; j++) {
            __m256i kv = _mm256_set_epi64x((long long)k3[j], (long long)k2[j],
                                           (long long)k1[j], (long long)k0[j]);
            w[j] = _mm256_xor_si256(kv, opad);
        }
        sha512_compress_avx2(ost, w);

        for (int j = 0; j < 8; j++) u[j] = ist[j];
        for (int j = 0; j < 16; j++) w[j] = _mm256_set1_epi64x((long long)salt[j]);
        sha512_compress_avx2(u, w);
        for (int j = 0; j < 8; j++) { t[j] = ost[j]; w[j] = u[j]; }
        pad64_avx2(w);
        sha512_compress_avx2(t, w);
        for (int j = 0; j < 8; j++) u[j] = t[j];

        int cancelled = 0;
        for (uint32_t done = 1; done < iters;) {
            if (simd_is_cancelled(cancels, n_cancels)) { cancelled = 1; break; }
            uint32_t end = iters - done < step ? iters : done + step;
            for (; done < end; done++) {
                for (int j = 0; j < 8; j++) { s[j] = ist[j]; w[j] = u[j]; }
                pad64_avx2(w);
                sha512_compress_avx2(s, w);
                for (int j = 0; j < 8; j++) { u[j] = ost[j]; w[j] = s[j]; }
                pad64_avx2(w);
                sha512_compress_avx2(u, w);
                for (int j = 0; j < 8; j++) t[j] = _mm256_xor_si256(t[j], u[j]);
            }
        }
        if (!cancelled) {
            uint64_t tmp[4];
            for (int j = 0; j < 8; j++) {
                _mm256_storeu_si256((__m256i *)tmp, t[j]);
                out[(size_t)(i + 0) * 8 + j] = tmp[0];
                out[(size_t)(i + 1) * 8 + j] = tmp[1];
                out[(size_t)(i + 2) * 8 + j] = tmp[2];
                out[(size_t)(i + 3) * 8 + j] = tmp[3];
            }
            crypto_wipe(tmp, sizeof tmp);
        }
        crypto_wipe(ist, sizeof ist);
        crypto_wipe(ost, sizeof ost);
        crypto_wipe(w, sizeof w);
        crypto_wipe(u, sizeof u);
        crypto_wipe(t, sizeof t);
        crypto_wipe(s, sizeof s);
        if (cancelled) return -2;
    }
    if (i < n) return pbkdf2_scalar(keys + (size_t)i * 16, n - i, salt, iters, chunk_iters, cancels, n_cancels, out + (size_t)i * 8);
    return 0;
}

// ---------------------------------------------------------------- x86_64 AVX-512F (8 lanes)

__attribute__((target("avx512f")))
static void sha512_compress_avx512(__m512i st[8], __m512i w[16]) {
    __m512i a = st[0], b = st[1], c = st[2], d = st[3];
    __m512i e = st[4], f = st[5], g = st[6], h = st[7];
#define A5_BS0(x) _mm512_xor_si512(_mm512_xor_si512(_mm512_ror_epi64(x, 28), _mm512_ror_epi64(x, 34)), _mm512_ror_epi64(x, 39))
#define A5_BS1(x) _mm512_xor_si512(_mm512_xor_si512(_mm512_ror_epi64(x, 14), _mm512_ror_epi64(x, 18)), _mm512_ror_epi64(x, 41))
#define A5_SS0(x) _mm512_xor_si512(_mm512_xor_si512(_mm512_ror_epi64(x, 1), _mm512_ror_epi64(x, 8)), _mm512_srli_epi64(x, 7))
#define A5_SS1(x) _mm512_xor_si512(_mm512_xor_si512(_mm512_ror_epi64(x, 19), _mm512_ror_epi64(x, 61)), _mm512_srli_epi64(x, 6))
#define A5_CH(x, y, z) _mm512_ternarylogic_epi64(x, y, z, 0xca)
#define A5_MAJ(x, y, z) _mm512_ternarylogic_epi64(x, y, z, 0xe8)
#define A5_RND(a, b, c, d, e, f, g, h, wv, i) \
    do { \
        __m512i kv = _mm512_set1_epi64((long long)K512_C[i]); \
        __m512i t1 = _mm512_add_epi64(_mm512_add_epi64(_mm512_add_epi64(h, A5_BS1(e)), \
                                                       _mm512_add_epi64(A5_CH(e, f, g), kv)), (wv)); \
        __m512i t2 = _mm512_add_epi64(A5_BS0(a), A5_MAJ(a, b, c)); \
        d = _mm512_add_epi64(d, t1); \
        h = _mm512_add_epi64(t1, t2); \
    } while (0)
#define A5_EXP(i) (w[(i) & 15] = _mm512_add_epi64( \
        _mm512_add_epi64(w[(i) & 15], A5_SS1(w[((i) - 2) & 15])), \
        _mm512_add_epi64(w[((i) - 7) & 15], A5_SS0(w[((i) - 15) & 15]))))
#define A5_R8(i) \
    A5_RND(a, b, c, d, e, f, g, h, w[(i) + 0], (i) + 0); \
    A5_RND(h, a, b, c, d, e, f, g, w[(i) + 1], (i) + 1); \
    A5_RND(g, h, a, b, c, d, e, f, w[(i) + 2], (i) + 2); \
    A5_RND(f, g, h, a, b, c, d, e, w[(i) + 3], (i) + 3); \
    A5_RND(e, f, g, h, a, b, c, d, w[(i) + 4], (i) + 4); \
    A5_RND(d, e, f, g, h, a, b, c, w[(i) + 5], (i) + 5); \
    A5_RND(c, d, e, f, g, h, a, b, w[(i) + 6], (i) + 6); \
    A5_RND(b, c, d, e, f, g, h, a, w[(i) + 7], (i) + 7);
#define A5_R8X(i) \
    A5_RND(a, b, c, d, e, f, g, h, A5_EXP((i) + 0), (i) + 0); \
    A5_RND(h, a, b, c, d, e, f, g, A5_EXP((i) + 1), (i) + 1); \
    A5_RND(g, h, a, b, c, d, e, f, A5_EXP((i) + 2), (i) + 2); \
    A5_RND(f, g, h, a, b, c, d, e, A5_EXP((i) + 3), (i) + 3); \
    A5_RND(e, f, g, h, a, b, c, d, A5_EXP((i) + 4), (i) + 4); \
    A5_RND(d, e, f, g, h, a, b, c, A5_EXP((i) + 5), (i) + 5); \
    A5_RND(c, d, e, f, g, h, a, b, A5_EXP((i) + 6), (i) + 6); \
    A5_RND(b, c, d, e, f, g, h, a, A5_EXP((i) + 7), (i) + 7);
    A5_R8(0) A5_R8(8)
    A5_R8X(16) A5_R8X(24) A5_R8X(32) A5_R8X(40) A5_R8X(48) A5_R8X(56) A5_R8X(64) A5_R8X(72)
#undef A5_R8X
#undef A5_R8
#undef A5_EXP
#undef A5_RND
#undef A5_MAJ
#undef A5_CH
#undef A5_SS1
#undef A5_SS0
#undef A5_BS1
#undef A5_BS0
    st[0] = _mm512_add_epi64(st[0], a); st[1] = _mm512_add_epi64(st[1], b);
    st[2] = _mm512_add_epi64(st[2], c); st[3] = _mm512_add_epi64(st[3], d);
    st[4] = _mm512_add_epi64(st[4], e); st[5] = _mm512_add_epi64(st[5], f);
    st[6] = _mm512_add_epi64(st[6], g); st[7] = _mm512_add_epi64(st[7], h);
}

__attribute__((target("avx512f")))
static inline void pad64_avx512(__m512i w[16]) {
    __m512i zero = _mm512_setzero_si512();
    w[8] = _mm512_set1_epi64((long long)PAD64_MARK);
    w[9] = zero; w[10] = zero; w[11] = zero;
    w[12] = zero; w[13] = zero; w[14] = zero;
    w[15] = _mm512_set1_epi64((long long)PAD64_BITS);
}

__attribute__((target("avx512f")))
static int pbkdf2_avx512(const uint64_t *keys, uint32_t n, const uint64_t salt[16],
                         uint32_t iters, uint32_t chunk_iters,
                         const volatile sig_atomic_t *const *cancels, int n_cancels,
                         uint64_t *out) {
    uint32_t step = chunk_iters ? chunk_iters : 1;
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8) {
        if (simd_is_cancelled(cancels, n_cancels)) return -2;
        __m512i ist[8], ost[8], w[16], u[8], t[8], s[8];
        __m512i ipad = _mm512_set1_epi64((long long)0x3636363636363636ULL);
        __m512i opad = _mm512_set1_epi64((long long)0x5c5c5c5c5c5c5c5cULL);
        for (int j = 0; j < 8; j++) {
            ist[j] = _mm512_set1_epi64((long long)IV512_C[j]);
            ost[j] = ist[j];
        }
        for (int j = 0; j < 16; j++) {
            __m512i kv = _mm512_set_epi64(
                (long long)keys[(size_t)(i + 7) * 16 + j],
                (long long)keys[(size_t)(i + 6) * 16 + j],
                (long long)keys[(size_t)(i + 5) * 16 + j],
                (long long)keys[(size_t)(i + 4) * 16 + j],
                (long long)keys[(size_t)(i + 3) * 16 + j],
                (long long)keys[(size_t)(i + 2) * 16 + j],
                (long long)keys[(size_t)(i + 1) * 16 + j],
                (long long)keys[(size_t)(i + 0) * 16 + j]);
            w[j] = _mm512_xor_si512(kv, ipad);
        }
        sha512_compress_avx512(ist, w);
        for (int j = 0; j < 16; j++) {
            __m512i kv = _mm512_set_epi64(
                (long long)keys[(size_t)(i + 7) * 16 + j],
                (long long)keys[(size_t)(i + 6) * 16 + j],
                (long long)keys[(size_t)(i + 5) * 16 + j],
                (long long)keys[(size_t)(i + 4) * 16 + j],
                (long long)keys[(size_t)(i + 3) * 16 + j],
                (long long)keys[(size_t)(i + 2) * 16 + j],
                (long long)keys[(size_t)(i + 1) * 16 + j],
                (long long)keys[(size_t)(i + 0) * 16 + j]);
            w[j] = _mm512_xor_si512(kv, opad);
        }
        sha512_compress_avx512(ost, w);

        for (int j = 0; j < 8; j++) u[j] = ist[j];
        for (int j = 0; j < 16; j++) w[j] = _mm512_set1_epi64((long long)salt[j]);
        sha512_compress_avx512(u, w);
        for (int j = 0; j < 8; j++) { t[j] = ost[j]; w[j] = u[j]; }
        pad64_avx512(w);
        sha512_compress_avx512(t, w);
        for (int j = 0; j < 8; j++) u[j] = t[j];

        int cancelled = 0;
        for (uint32_t done = 1; done < iters;) {
            if (simd_is_cancelled(cancels, n_cancels)) { cancelled = 1; break; }
            uint32_t end = iters - done < step ? iters : done + step;
            for (; done < end; done++) {
                for (int j = 0; j < 8; j++) { s[j] = ist[j]; w[j] = u[j]; }
                pad64_avx512(w);
                sha512_compress_avx512(s, w);
                for (int j = 0; j < 8; j++) { u[j] = ost[j]; w[j] = s[j]; }
                pad64_avx512(w);
                sha512_compress_avx512(u, w);
                for (int j = 0; j < 8; j++) t[j] = _mm512_xor_si512(t[j], u[j]);
            }
        }
        if (!cancelled) {
            uint64_t tmp[8];
            for (int j = 0; j < 8; j++) {
                _mm512_storeu_si512((__m512i *)tmp, t[j]);
                for (int lane = 0; lane < 8; lane++)
                    out[(size_t)(i + (uint32_t)lane) * 8 + j] = tmp[lane];
            }
            crypto_wipe(tmp, sizeof tmp);
        }
        crypto_wipe(ist, sizeof ist);
        crypto_wipe(ost, sizeof ost);
        crypto_wipe(w, sizeof w);
        crypto_wipe(u, sizeof u);
        crypto_wipe(t, sizeof t);
        crypto_wipe(s, sizeof s);
        if (cancelled) return -2;
    }
    if (i < n) return pbkdf2_avx2(keys + (size_t)i * 16, n - i, salt, iters, chunk_iters, cancels, n_cancels, out + (size_t)i * 8);
    return 0;
}

static uint64_t xgetbv0(void) {
    uint32_t eax = 0, edx = 0;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    return ((uint64_t)edx << 32) | eax;
}
#endif // GV_X86_INTRIN

// ---------------------------------------------------------------- ARM64 NEON (2 lanes)

#if defined(GV_ARM_NEON)
#define NEON_ROTR(x, n) vorrq_u64(vshrq_n_u64((x), (n)), vshlq_n_u64((x), 64 - (n)))

static void sha512_compress_neon(uint64x2_t st[8], uint64x2_t w[16]) {
    uint64x2_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint64x2_t e = st[4], f = st[5], g = st[6], h = st[7];
#define N_BS0(x) veorq_u64(veorq_u64(NEON_ROTR(x, 28), NEON_ROTR(x, 34)), NEON_ROTR(x, 39))
#define N_BS1(x) veorq_u64(veorq_u64(NEON_ROTR(x, 14), NEON_ROTR(x, 18)), NEON_ROTR(x, 41))
#define N_SS0(x) veorq_u64(veorq_u64(NEON_ROTR(x, 1), NEON_ROTR(x, 8)), vshrq_n_u64(x, 7))
#define N_SS1(x) veorq_u64(veorq_u64(NEON_ROTR(x, 19), NEON_ROTR(x, 61)), vshrq_n_u64(x, 6))
#define N_CH(x, y, z) veorq_u64(z, vandq_u64(x, veorq_u64(y, z)))
#define N_MAJ(x, y, z) vorrq_u64(vandq_u64(x, y), vandq_u64(z, vorrq_u64(x, y)))
#define N_RND(a, b, c, d, e, f, g, h, wv, i) \
    do { \
        uint64x2_t kv = vdupq_n_u64(K512_C[i]); \
        uint64x2_t t1 = vaddq_u64(vaddq_u64(vaddq_u64(h, N_BS1(e)), vaddq_u64(N_CH(e, f, g), kv)), (wv)); \
        uint64x2_t t2 = vaddq_u64(N_BS0(a), N_MAJ(a, b, c)); \
        d = vaddq_u64(d, t1); \
        h = vaddq_u64(t1, t2); \
    } while (0)
#define N_EXP(i) (w[(i) & 15] = vaddq_u64( \
        vaddq_u64(w[(i) & 15], N_SS1(w[((i) - 2) & 15])), \
        vaddq_u64(w[((i) - 7) & 15], N_SS0(w[((i) - 15) & 15]))))
#define N_R8(i) \
    N_RND(a, b, c, d, e, f, g, h, w[(i) + 0], (i) + 0); \
    N_RND(h, a, b, c, d, e, f, g, w[(i) + 1], (i) + 1); \
    N_RND(g, h, a, b, c, d, e, f, w[(i) + 2], (i) + 2); \
    N_RND(f, g, h, a, b, c, d, e, w[(i) + 3], (i) + 3); \
    N_RND(e, f, g, h, a, b, c, d, w[(i) + 4], (i) + 4); \
    N_RND(d, e, f, g, h, a, b, c, w[(i) + 5], (i) + 5); \
    N_RND(c, d, e, f, g, h, a, b, w[(i) + 6], (i) + 6); \
    N_RND(b, c, d, e, f, g, h, a, w[(i) + 7], (i) + 7);
#define N_R8X(i) \
    N_RND(a, b, c, d, e, f, g, h, N_EXP((i) + 0), (i) + 0); \
    N_RND(h, a, b, c, d, e, f, g, N_EXP((i) + 1), (i) + 1); \
    N_RND(g, h, a, b, c, d, e, f, N_EXP((i) + 2), (i) + 2); \
    N_RND(f, g, h, a, b, c, d, e, N_EXP((i) + 3), (i) + 3); \
    N_RND(e, f, g, h, a, b, c, d, N_EXP((i) + 4), (i) + 4); \
    N_RND(d, e, f, g, h, a, b, c, N_EXP((i) + 5), (i) + 5); \
    N_RND(c, d, e, f, g, h, a, b, N_EXP((i) + 6), (i) + 6); \
    N_RND(b, c, d, e, f, g, h, a, N_EXP((i) + 7), (i) + 7);
    N_R8(0) N_R8(8)
    N_R8X(16) N_R8X(24) N_R8X(32) N_R8X(40) N_R8X(48) N_R8X(56) N_R8X(64) N_R8X(72)
#undef N_R8X
#undef N_R8
#undef N_EXP
#undef N_RND
#undef N_MAJ
#undef N_CH
#undef N_SS1
#undef N_SS0
#undef N_BS1
#undef N_BS0
    st[0] = vaddq_u64(st[0], a); st[1] = vaddq_u64(st[1], b);
    st[2] = vaddq_u64(st[2], c); st[3] = vaddq_u64(st[3], d);
    st[4] = vaddq_u64(st[4], e); st[5] = vaddq_u64(st[5], f);
    st[6] = vaddq_u64(st[6], g); st[7] = vaddq_u64(st[7], h);
}

static inline void pad64_neon(uint64x2_t w[16]) {
    uint64x2_t zero = vdupq_n_u64(0);
    w[8] = vdupq_n_u64(PAD64_MARK);
    w[9] = zero; w[10] = zero; w[11] = zero;
    w[12] = zero; w[13] = zero; w[14] = zero;
    w[15] = vdupq_n_u64(PAD64_BITS);
}

static int pbkdf2_neon(const uint64_t *keys, uint32_t n, const uint64_t salt[16],
                       uint32_t iters, uint32_t chunk_iters,
                       const volatile sig_atomic_t *const *cancels, int n_cancels,
                       uint64_t *out) {
    uint32_t step = chunk_iters ? chunk_iters : 1;
    uint32_t i = 0;
    for (; i + 2 <= n; i += 2) {
        if (simd_is_cancelled(cancels, n_cancels)) return -2;
        uint64x2_t ist[8], ost[8], w[16], u[8], t[8], s[8];
        uint64x2_t ipad = vdupq_n_u64(0x3636363636363636ULL);
        uint64x2_t opad = vdupq_n_u64(0x5c5c5c5c5c5c5c5cULL);
        for (int j = 0; j < 8; j++) { ist[j] = vdupq_n_u64(IV512_C[j]); ost[j] = ist[j]; }
        const uint64_t *k0 = keys + (size_t)(i + 0) * 16;
        const uint64_t *k1 = keys + (size_t)(i + 1) * 16;
        for (int j = 0; j < 16; j++) {
            uint64x2_t kv = vsetq_lane_u64(k1[j], vdupq_n_u64(k0[j]), 1);
            w[j] = veorq_u64(kv, ipad);
        }
        sha512_compress_neon(ist, w);
        for (int j = 0; j < 16; j++) {
            uint64x2_t kv = vsetq_lane_u64(k1[j], vdupq_n_u64(k0[j]), 1);
            w[j] = veorq_u64(kv, opad);
        }
        sha512_compress_neon(ost, w);

        for (int j = 0; j < 8; j++) u[j] = ist[j];
        for (int j = 0; j < 16; j++) w[j] = vdupq_n_u64(salt[j]);
        sha512_compress_neon(u, w);
        for (int j = 0; j < 8; j++) { t[j] = ost[j]; w[j] = u[j]; }
        pad64_neon(w);
        sha512_compress_neon(t, w);
        for (int j = 0; j < 8; j++) u[j] = t[j];

        int cancelled = 0;
        for (uint32_t done = 1; done < iters;) {
            if (simd_is_cancelled(cancels, n_cancels)) { cancelled = 1; break; }
            uint32_t end = iters - done < step ? iters : done + step;
            for (; done < end; done++) {
                for (int j = 0; j < 8; j++) { s[j] = ist[j]; w[j] = u[j]; }
                pad64_neon(w);
                sha512_compress_neon(s, w);
                for (int j = 0; j < 8; j++) { u[j] = ost[j]; w[j] = s[j]; }
                pad64_neon(w);
                sha512_compress_neon(u, w);
                for (int j = 0; j < 8; j++) t[j] = veorq_u64(t[j], u[j]);
            }
        }
        if (!cancelled) {
            for (int j = 0; j < 8; j++) {
                out[(size_t)(i + 0) * 8 + j] = vgetq_lane_u64(t[j], 0);
                out[(size_t)(i + 1) * 8 + j] = vgetq_lane_u64(t[j], 1);
            }
        }
        crypto_wipe(ist, sizeof ist);
        crypto_wipe(ost, sizeof ost);
        crypto_wipe(w, sizeof w);
        crypto_wipe(u, sizeof u);
        crypto_wipe(t, sizeof t);
        crypto_wipe(s, sizeof s);
        if (cancelled) return -2;
    }
    if (i < n) return pbkdf2_scalar(keys + (size_t)i * 16, n - i, salt, iters, chunk_iters, cancels, n_cancels, out + (size_t)i * 8);
    return 0;
}
#endif // GV_ARM_NEON

// ---------------------------------------------------------------- runtime detection & dispatch

uint32_t sha512_simd_available_mask(void) {
    static uint32_t cached;
    uint32_t got = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
    if (got != 0) return got;
    uint32_t mask = (1u << SHA512_SIMD_SCALAR);
#if defined(GV_X86_INTRIN)
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (__get_cpuid(1, &eax, &ebx, &ecx, &edx)) {
        int has_osxsave = (ecx & (1u << 27)) != 0;
        int has_avx     = (ecx & (1u << 28)) != 0;
        if (has_osxsave && has_avx) {
            uint64_t xcr0 = xgetbv0();
            if (__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx)) {
                if ((xcr0 & 0x06u) == 0x06u && (ebx & (1u << 5)))
                    mask |= (1u << SHA512_SIMD_AVX2);
                // EN: Gate AVX-512F on AVX2 as well because pbkdf2_avx512() tail-calls pbkdf2_avx2().
                // RU: AVX-512F также требует AVX2, поскольку хвост pbkdf2_avx512() вызывает pbkdf2_avx2().
                if ((mask & (1u << SHA512_SIMD_AVX2)) && (xcr0 & 0xE6u) == 0xE6u && (ebx & (1u << 16)))
                    mask |= (1u << SHA512_SIMD_AVX512);
            }
        }
    }
#endif
#if defined(GV_ARM_NEON)
    mask |= (1u << SHA512_SIMD_NEON);
#endif
    __atomic_store_n(&cached, mask, __ATOMIC_RELEASE);
    return mask;
}

Sha512SimdKind sha512_simd_best(void) {
    uint32_t mask = sha512_simd_available_mask();
    if (mask & (1u << SHA512_SIMD_AVX512)) return SHA512_SIMD_AVX512;
    if (mask & (1u << SHA512_SIMD_AVX2))   return SHA512_SIMD_AVX2;
    if (mask & (1u << SHA512_SIMD_NEON))   return SHA512_SIMD_NEON;
    return SHA512_SIMD_SCALAR;
}

const char *sha512_simd_name(Sha512SimdKind kind) {
    switch (kind) {
    case SHA512_SIMD_AVX512: return "AVX-512F";
    case SHA512_SIMD_AVX2:   return "AVX2";
    case SHA512_SIMD_NEON:   return "NEON";
    case SHA512_SIMD_SCALAR: return "scalar";
    }
    return "unknown";
}

int sha512_simd_lanes(Sha512SimdKind kind) {
    switch (kind) {
    case SHA512_SIMD_AVX512: return 8;
    case SHA512_SIMD_AVX2:   return 4;
    case SHA512_SIMD_NEON:   return 2;
    case SHA512_SIMD_SCALAR: return 1;
    }
    return 1;
}

int pbkdf2_sha512_dispatch_ex(Sha512SimdKind kind,
                              const uint64_t *keys, uint32_t n,
                              const uint64_t salt[16], uint32_t iters,
                              uint32_t chunk_iters,
                              const volatile sig_atomic_t *const *cancels, int n_cancels,
                              uint64_t *out) {
    if (!keys || !salt || !out) return -1;
    if (n == 0) return 0;
    if (iters == 0) return -1;
    if ((sha512_simd_available_mask() & (1u << (unsigned)kind)) == 0) return -1;
    switch (kind) {
    case SHA512_SIMD_SCALAR:
        return pbkdf2_scalar(keys, n, salt, iters, chunk_iters, cancels, n_cancels, out);
#if defined(GV_X86_INTRIN)
    case SHA512_SIMD_AVX2:
        return pbkdf2_avx2(keys, n, salt, iters, chunk_iters, cancels, n_cancels, out);
    case SHA512_SIMD_AVX512:
        return pbkdf2_avx512(keys, n, salt, iters, chunk_iters, cancels, n_cancels, out);
#endif
#if defined(GV_ARM_NEON)
    case SHA512_SIMD_NEON:
        return pbkdf2_neon(keys, n, salt, iters, chunk_iters, cancels, n_cancels, out);
#endif
    default:
        return -1;
    }
}

int pbkdf2_sha512_dispatch(Sha512SimdKind kind,
                           const uint64_t *keys, uint32_t n,
                           const uint64_t salt[16], uint32_t iters,
                           uint32_t chunk_iters, const volatile sig_atomic_t *cancel,
                           uint64_t *out) {
    const volatile sig_atomic_t *arr[1] = { cancel };
    return pbkdf2_sha512_dispatch_ex(kind, keys, n, salt, iters, chunk_iters,
                                     cancel ? arr : NULL, cancel ? 1 : 0, out);
}
