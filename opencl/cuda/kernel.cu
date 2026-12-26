// EN: gramvanity CUDA kernels (PTX compute_75+): PBKDF2-HMAC-SHA512, SLIP-10 ed25519 and Ed25519
// EN: public-key derivation. Compiled to PTX and embedded into opencl/embedded_cuda.h via
// EN: `make -C opencl embed-cuda` so regular builds need no CUDA SDK.
// RU: Ядра CUDA gramvanity (PTX compute_75+): PBKDF2-HMAC-SHA512, SLIP-10 ed25519 и вывод
// RU: публичного ключа Ed25519. Компилируются в PTX и встраиваются в opencl/embedded_cuda.h через
// RU: `make -C opencl embed-cuda`, чтобы обычная сборка не требовала CUDA SDK.
#include <stdint.h>

__constant__ uint64_t K512[80] = {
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

__constant__ uint64_t IV512[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
};

// EN: Pre-packed constant salts (16 big-endian words each) and SLIP-10 master-key states,
// EN: uploaded once per context via cuModuleGetGlobal + cuMemcpyHtoD.
// RU: Заранее упакованные соли (по 16 big-endian слов) и состояния мастер-ключа SLIP-10,
// RU: загружаются один раз на контекст через cuModuleGetGlobal + cuMemcpyHtoD.
__constant__ uint64_t c_salt_mnemonic[16];
__constant__ uint64_t c_salt_ton_version[16];
__constant__ uint64_t c_salt_ton_default[16];
__constant__ uint64_t c_mkey[16];

// EN: 64-bit right rotation lowered to two hardware SHF.R (funnel shift) instructions.
// RU: 64-битный циклический сдвиг вправо через две аппаратные инструкции SHF.R (funnel shift).
__device__ __forceinline__ uint64_t rotr64(uint64_t x, unsigned int n) {
    uint32_t lo = (uint32_t)x;
    uint32_t hi = (uint32_t)(x >> 32);
    uint32_t rlo, rhi;
    if (n < 32u) {
        rlo = __funnelshift_r(lo, hi, n);
        rhi = __funnelshift_r(hi, lo, n);
    } else {
        unsigned int s = n - 32u;
        rlo = __funnelshift_r(hi, lo, s);
        rhi = __funnelshift_r(lo, hi, s);
    }
    return ((uint64_t)rhi << 32) | (uint64_t)rlo;
}

#define BS0(x) (rotr64((x), 28u) ^ rotr64((x), 34u) ^ rotr64((x), 39u))
#define BS1(x) (rotr64((x), 14u) ^ rotr64((x), 18u) ^ rotr64((x), 41u))
#define SS0(x) (rotr64((x), 1u)  ^ rotr64((x), 8u)  ^ ((x) >> 7))
#define SS1(x) (rotr64((x), 19u) ^ rotr64((x), 61u) ^ ((x) >> 6))
#define CH(x, y, z)  ((z) ^ ((x) & ((y) ^ (z))))
#define MAJ(x, y, z) (((x) & (y)) | ((z) & ((x) | (y))))

#define RND(a, b, c, d, e, f, g, h, wv, i) \
    do { \
        uint64_t t1 = (h) + BS1(e) + CH((e), (f), (g)) + K512[i] + (wv); \
        uint64_t t2 = BS0(a) + MAJ((a), (b), (c)); \
        (d) += t1; \
        (h) = t1 + t2; \
    } while (0)

#define EXP(i) (w[(i) & 15] += SS1(w[((i) - 2) & 15]) + w[((i) - 7) & 15] + SS0(w[((i) - 15) & 15]))

#define R8(i) \
    RND(a, b, c, d, e, f, g, h, w[(i) + 0], (i) + 0); \
    RND(h, a, b, c, d, e, f, g, w[(i) + 1], (i) + 1); \
    RND(g, h, a, b, c, d, e, f, w[(i) + 2], (i) + 2); \
    RND(f, g, h, a, b, c, d, e, w[(i) + 3], (i) + 3); \
    RND(e, f, g, h, a, b, c, d, w[(i) + 4], (i) + 4); \
    RND(d, e, f, g, h, a, b, c, w[(i) + 5], (i) + 5); \
    RND(c, d, e, f, g, h, a, b, w[(i) + 6], (i) + 6); \
    RND(b, c, d, e, f, g, h, a, w[(i) + 7], (i) + 7);

#define R8X(i) \
    RND(a, b, c, d, e, f, g, h, EXP((i) + 0), (i) + 0); \
    RND(h, a, b, c, d, e, f, g, EXP((i) + 1), (i) + 1); \
    RND(g, h, a, b, c, d, e, f, EXP((i) + 2), (i) + 2); \
    RND(f, g, h, a, b, c, d, e, EXP((i) + 3), (i) + 3); \
    RND(e, f, g, h, a, b, c, d, EXP((i) + 4), (i) + 4); \
    RND(d, e, f, g, h, a, b, c, EXP((i) + 5), (i) + 5); \
    RND(c, d, e, f, g, h, a, b, EXP((i) + 6), (i) + 6); \
    RND(b, c, d, e, f, g, h, a, EXP((i) + 7), (i) + 7);

__device__ __forceinline__ static void compress_inline(uint64_t *st, uint64_t *w) {
    uint64_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint64_t e = st[4], f = st[5], g = st[6], h = st[7];
    R8(0) R8(8)
    R8X(16) R8X(24) R8X(32) R8X(40) R8X(48) R8X(56) R8X(64) R8X(72)
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

__device__ __noinline__ static void compress(uint64_t *st, uint64_t *w) {
    compress_inline(st, w);
}

__device__ __forceinline__ void pad64(uint64_t *w) {
    w[8] = 0x8000000000000000ULL;
    w[9] = 0; w[10] = 0; w[11] = 0; w[12] = 0; w[13] = 0; w[14] = 0;
    w[15] = (uint64_t)(128 + 64) * 8;
}

__device__ __forceinline__ static void hmac64(const uint64_t *ist, const uint64_t *ost, uint64_t *msg) {
    uint64_t w[16], s[8];
    #pragma unroll
    for (int j = 0; j < 8; j++) { w[j] = msg[j]; s[j] = ist[j]; }
    pad64(w);
    compress_inline(s, w);
    #pragma unroll
    for (int j = 0; j < 8; j++) { w[j] = s[j]; msg[j] = ost[j]; }
    pad64(w);
    compress_inline(msg, w);
}

__device__ __noinline__ static void hmac_keys(const uint64_t *kb, uint64_t *ist, uint64_t *ost) {
    uint64_t w[16];
    #pragma unroll
    for (int j = 0; j < 8; j++) { ist[j] = IV512[j]; ost[j] = IV512[j]; }
    #pragma unroll
    for (int j = 0; j < 16; j++) w[j] = kb[j] ^ 0x3636363636363636ULL;
    compress(ist, w);
    #pragma unroll
    for (int j = 0; j < 16; j++) w[j] = kb[j] ^ 0x5c5c5c5c5c5c5c5cULL;
    compress(ost, w);
}

typedef struct {
    uint64_t ist[8];
    uint64_t ost[8];
    uint64_t u[8];
    uint64_t t[8];
} PState;

extern "C" __global__ __launch_bounds__(64)
void pbkdf2_init(const uint64_t *keys, int salt_kind, PState *st, uint32_t n) {
    uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= n) return;
    uint64_t kb[16], ist[8], ost[8], w[16], u[8], s[8];
    const uint64_t *salt = salt_kind == 1 ? c_salt_ton_version
                         : salt_kind == 2 ? c_salt_ton_default
                                          : c_salt_mnemonic;
    #pragma unroll
    for (int j = 0; j < 16; j++) kb[j] = keys[(size_t)gid * 16 + j];
    hmac_keys(kb, ist, ost);
    #pragma unroll
    for (int j = 0; j < 8; j++) u[j] = ist[j];
    #pragma unroll
    for (int j = 0; j < 16; j++) w[j] = salt[j];
    compress(u, w);
    #pragma unroll
    for (int j = 0; j < 8; j++) { w[j] = u[j]; s[j] = ost[j]; }
    pad64(w);
    compress(s, w);
    #pragma unroll
    for (int j = 0; j < 8; j++) {
        st[gid].ist[j] = ist[j]; st[gid].ost[j] = ost[j];
        st[gid].u[j] = s[j];     st[gid].t[j] = s[j];
    }
}

extern "C" __global__ __launch_bounds__(64)
void pbkdf2_iter(PState *st, uint32_t iters, uint32_t n) {
    uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= n) return;
    uint64_t ist[8], ost[8], u[8], t[8];
    #pragma unroll
    for (int j = 0; j < 8; j++) {
        ist[j] = st[gid].ist[j]; ost[j] = st[gid].ost[j];
        u[j] = st[gid].u[j];     t[j] = st[gid].t[j];
    }
    for (uint32_t it = 0; it < iters; it++) {
        hmac64(ist, ost, u);
        #pragma unroll
        for (int j = 0; j < 8; j++) t[j] ^= u[j];
    }
    #pragma unroll
    for (int j = 0; j < 8; j++) { st[gid].u[j] = u[j]; st[gid].t[j] = t[j]; }
}

extern "C" __global__ __launch_bounds__(64)
void slip10(const PState *st, uint64_t *out, uint32_t n) {
    uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= n) return;
    uint64_t w[16], s[8], I[8];
    #pragma unroll
    for (int j = 0; j < 8; j++) { w[j] = st[gid].t[j]; s[j] = c_mkey[j]; }
    pad64(w);
    compress(s, w);
    #pragma unroll
    for (int j = 0; j < 8; j++) { w[j] = s[j]; I[j] = c_mkey[8 + j]; }
    pad64(w);
    compress(I, w);

    const uint32_t path[3] = {44u, 607u, 0u};
    for (int level = 0; level < 3; level++) {
        uint64_t kb[16], ist[8], ost[8];
        #pragma unroll
        for (int j = 0; j < 4; j++) kb[j] = I[4 + j];
        #pragma unroll
        for (int j = 4; j < 16; j++) kb[j] = 0;
        hmac_keys(kb, ist, ost);
        uint64_t idx = (uint64_t)(path[level] | 0x80000000u);
        w[0] = I[0] >> 8;
        w[1] = (I[0] << 56) | (I[1] >> 8);
        w[2] = (I[1] << 56) | (I[2] >> 8);
        w[3] = (I[2] << 56) | (I[3] >> 8);
        w[4] = (I[3] << 56) | (idx << 24) | (0x80ULL << 16);
        #pragma unroll
        for (int j = 5; j < 15; j++) w[j] = 0;
        w[15] = (uint64_t)(128 + 37) * 8;
        #pragma unroll
        for (int j = 0; j < 8; j++) s[j] = ist[j];
        compress(s, w);
        #pragma unroll
        for (int j = 0; j < 8; j++) { w[j] = s[j]; I[j] = ost[j]; }
        pad64(w);
        compress(I, w);
    }
    #pragma unroll
    for (int j = 0; j < 4; j++) out[(size_t)gid * 4 + j] = I[j];
}

#include "ed25519_gpu.cu"
