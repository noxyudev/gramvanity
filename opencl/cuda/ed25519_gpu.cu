// EN: Ed25519 public-key derivation kernel for CUDA (port of opencl/ed25519_gpu.cl).
// EN: Uses explicit int64_t (not `long`, which is 32-bit on Windows x64 MSVC/nvcc!).
// RU: Ядро вывода публичного ключа Ed25519 для CUDA (порт opencl/ed25519_gpu.cl).
// RU: Использует явный int64_t (а не `long`, который 32-битный на Windows x64 MSVC/nvcc!).

typedef struct { int32_t v[10]; } fe10;

__device__ __forceinline__ void fe10_copy(fe10 *r, const fe10 *a) { for (int i = 0; i < 10; i++) r->v[i] = a->v[i]; }
__device__ __forceinline__ void fe10_zero(fe10 *r) { for (int i = 0; i < 10; i++) r->v[i] = 0; }
__device__ __forceinline__ void fe10_one(fe10 *r) { r->v[0] = 1; for (int i = 1; i < 10; i++) r->v[i] = 0; }
__device__ __forceinline__ void fe10_add(fe10 *r, const fe10 *a, const fe10 *b) { for (int i = 0; i < 10; i++) r->v[i] = a->v[i] + b->v[i]; }
__device__ __forceinline__ void fe10_sub(fe10 *r, const fe10 *a, const fe10 *b) { for (int i = 0; i < 10; i++) r->v[i] = a->v[i] - b->v[i]; }
__device__ __forceinline__ void fe10_neg(fe10 *r, const fe10 *a) { for (int i = 0; i < 10; i++) r->v[i] = -a->v[i]; }

__device__ __noinline__ static void fe10_mul(fe10 *h, const fe10 *f, const fe10 *g) {
    int64_t f0 = f->v[0], f1 = f->v[1], f2 = f->v[2], f3 = f->v[3], f4 = f->v[4];
    int64_t f5 = f->v[5], f6 = f->v[6], f7 = f->v[7], f8 = f->v[8], f9 = f->v[9];
    int64_t g0 = g->v[0], g1 = g->v[1], g2 = g->v[2], g3 = g->v[3], g4 = g->v[4];
    int64_t g5 = g->v[5], g6 = g->v[6], g7 = g->v[7], g8 = g->v[8], g9 = g->v[9];
    int64_t g1_19 = 19 * g1, g2_19 = 19 * g2, g3_19 = 19 * g3, g4_19 = 19 * g4, g5_19 = 19 * g5;
    int64_t g6_19 = 19 * g6, g7_19 = 19 * g7, g8_19 = 19 * g8, g9_19 = 19 * g9;
    int64_t f1_2 = 2 * f1, f3_2 = 2 * f3, f5_2 = 2 * f5, f7_2 = 2 * f7, f9_2 = 2 * f9;

    int64_t h0 = f0*g0 + f1_2*g9_19 + f2*g8_19 + f3_2*g7_19 + f4*g6_19 + f5_2*g5_19 + f6*g4_19 + f7_2*g3_19 + f8*g2_19 + f9_2*g1_19;
    int64_t h1 = f0*g1 + f1*g0 + f2*g9_19 + f3*g8_19 + f4*g7_19 + f5*g6_19 + f6*g5_19 + f7*g4_19 + f8*g3_19 + f9*g2_19;
    int64_t h2 = f0*g2 + f1_2*g1 + f2*g0 + f3_2*g9_19 + f4*g8_19 + f5_2*g7_19 + f6*g6_19 + f7_2*g5_19 + f8*g4_19 + f9_2*g3_19;
    int64_t h3 = f0*g3 + f1*g2 + f2*g1 + f3*g0 + f4*g9_19 + f5*g8_19 + f6*g7_19 + f7*g6_19 + f8*g5_19 + f9*g4_19;
    int64_t h4 = f0*g4 + f1_2*g3 + f2*g2 + f3_2*g1 + f4*g0 + f5_2*g9_19 + f6*g8_19 + f7_2*g7_19 + f8*g6_19 + f9_2*g5_19;
    int64_t h5 = f0*g5 + f1*g4 + f2*g3 + f3*g2 + f4*g1 + f5*g0 + f6*g9_19 + f7*g8_19 + f8*g7_19 + f9*g6_19;
    int64_t h6 = f0*g6 + f1_2*g5 + f2*g4 + f3_2*g3 + f4*g2 + f5_2*g1 + f6*g0 + f7_2*g9_19 + f8*g8_19 + f9_2*g7_19;
    int64_t h7 = f0*g7 + f1*g6 + f2*g5 + f3*g4 + f4*g3 + f5*g2 + f6*g1 + f7*g0 + f8*g9_19 + f9*g8_19;
    int64_t h8 = f0*g8 + f1_2*g7 + f2*g6 + f3_2*g5 + f4*g4 + f5_2*g3 + f6*g2 + f7_2*g1 + f8*g0 + f9_2*g9_19;
    int64_t h9 = f0*g9 + f1*g8 + f2*g7 + f3*g6 + f4*g5 + f5*g4 + f6*g3 + f7*g2 + f8*g1 + f9*g0;

    int64_t c;
    c = (h0 + (1LL << 25)) >> 26; h1 += c; h0 -= c << 26;
    c = (h4 + (1LL << 25)) >> 26; h5 += c; h4 -= c << 26;
    c = (h1 + (1LL << 24)) >> 25; h2 += c; h1 -= c << 25;
    c = (h5 + (1LL << 24)) >> 25; h6 += c; h5 -= c << 25;
    c = (h2 + (1LL << 25)) >> 26; h3 += c; h2 -= c << 26;
    c = (h6 + (1LL << 25)) >> 26; h7 += c; h6 -= c << 26;
    c = (h3 + (1LL << 24)) >> 25; h4 += c; h3 -= c << 25;
    c = (h7 + (1LL << 24)) >> 25; h8 += c; h7 -= c << 25;
    c = (h4 + (1LL << 25)) >> 26; h5 += c; h4 -= c << 26;
    c = (h8 + (1LL << 25)) >> 26; h9 += c; h8 -= c << 26;
    c = (h9 + (1LL << 24)) >> 25; h0 += 19 * c; h9 -= c << 25;
    c = (h0 + (1LL << 25)) >> 26; h1 += c; h0 -= c << 26;

    h->v[0] = (int32_t)h0; h->v[1] = (int32_t)h1; h->v[2] = (int32_t)h2; h->v[3] = (int32_t)h3; h->v[4] = (int32_t)h4;
    h->v[5] = (int32_t)h5; h->v[6] = (int32_t)h6; h->v[7] = (int32_t)h7; h->v[8] = (int32_t)h8; h->v[9] = (int32_t)h9;
}

__device__ static void fe10_sq(fe10 *h, const fe10 *f) { fe10_mul(h, f, f); }

__device__ static void fe10_tobytes(uint8_t *s, const fe10 *h) {
    int64_t h0 = h->v[0], h1 = h->v[1], h2 = h->v[2], h3 = h->v[3], h4 = h->v[4];
    int64_t h5 = h->v[5], h6 = h->v[6], h7 = h->v[7], h8 = h->v[8], h9 = h->v[9];
    int64_t q, c;
    q = (19 * h9 + (1LL << 24)) >> 25;
    q = (h0 + q) >> 26;
    q = (h1 + q) >> 25;
    q = (h2 + q) >> 26;
    q = (h3 + q) >> 25;
    q = (h4 + q) >> 26;
    q = (h5 + q) >> 25;
    q = (h6 + q) >> 26;
    q = (h7 + q) >> 25;
    q = (h8 + q) >> 26;
    q = (h9 + q) >> 25;
    h0 += 19 * q;

    c = h0 >> 26; h1 += c; h0 -= c << 26;
    c = h1 >> 25; h2 += c; h1 -= c << 25;
    c = h2 >> 26; h3 += c; h2 -= c << 26;
    c = h3 >> 25; h4 += c; h3 -= c << 25;
    c = h4 >> 26; h5 += c; h4 -= c << 26;
    c = h5 >> 25; h6 += c; h5 -= c << 25;
    c = h6 >> 26; h7 += c; h6 -= c << 26;
    c = h7 >> 25; h8 += c; h7 -= c << 25;
    c = h8 >> 26; h9 += c; h8 -= c << 26;
    c = h9 >> 25;         h9 -= c << 25;

    s[0]  = (uint8_t)h0;
    s[1]  = (uint8_t)(h0 >> 8);
    s[2]  = (uint8_t)(h0 >> 16);
    s[3]  = (uint8_t)((h0 >> 24) | (h1 << 2));
    s[4]  = (uint8_t)(h1 >> 6);
    s[5]  = (uint8_t)(h1 >> 14);
    s[6]  = (uint8_t)((h1 >> 22) | (h2 << 3));
    s[7]  = (uint8_t)(h2 >> 5);
    s[8]  = (uint8_t)(h2 >> 13);
    s[9]  = (uint8_t)((h2 >> 21) | (h3 << 5));
    s[10] = (uint8_t)(h3 >> 3);
    s[11] = (uint8_t)(h3 >> 11);
    s[12] = (uint8_t)((h3 >> 19) | (h4 << 6));
    s[13] = (uint8_t)(h4 >> 2);
    s[14] = (uint8_t)(h4 >> 10);
    s[15] = (uint8_t)(h4 >> 18);
    s[16] = (uint8_t)h5;
    s[17] = (uint8_t)(h5 >> 8);
    s[18] = (uint8_t)(h5 >> 16);
    s[19] = (uint8_t)((h5 >> 24) | (h6 << 1));
    s[20] = (uint8_t)(h6 >> 7);
    s[21] = (uint8_t)(h6 >> 15);
    s[22] = (uint8_t)((h6 >> 23) | (h7 << 3));
    s[23] = (uint8_t)(h7 >> 5);
    s[24] = (uint8_t)(h7 >> 13);
    s[25] = (uint8_t)((h7 >> 21) | (h8 << 4));
    s[26] = (uint8_t)(h8 >> 4);
    s[27] = (uint8_t)(h8 >> 12);
    s[28] = (uint8_t)((h8 >> 20) | (h9 << 6));
    s[29] = (uint8_t)(h9 >> 2);
    s[30] = (uint8_t)(h9 >> 10);
    s[31] = (uint8_t)(h9 >> 18);
}

__device__ __forceinline__ int fe10_isnegative(const fe10 *f) {
    uint8_t s[32];
    fe10_tobytes(s, f);
    return s[0] & 1;
}

__device__ static void fe10_invert(fe10 *out, const fe10 *z) {
    fe10 t0, t1, t2, t3;
    fe10_sq(&t0, z);
    fe10_sq(&t1, &t0);
    fe10_sq(&t1, &t1);
    fe10_mul(&t1, z, &t1);
    fe10_mul(&t0, &t0, &t1);
    fe10_sq(&t2, &t0);
    fe10_mul(&t1, &t1, &t2);
    fe10_sq(&t2, &t1);
    for (int i = 1; i < 5; i++) fe10_sq(&t2, &t2);
    fe10_mul(&t1, &t2, &t1);
    fe10_sq(&t2, &t1);
    for (int i = 1; i < 10; i++) fe10_sq(&t2, &t2);
    fe10_mul(&t2, &t2, &t1);
    fe10_sq(&t3, &t2);
    for (int i = 1; i < 20; i++) fe10_sq(&t3, &t3);
    fe10_mul(&t2, &t3, &t2);
    fe10_sq(&t2, &t2);
    for (int i = 1; i < 10; i++) fe10_sq(&t2, &t2);
    fe10_mul(&t1, &t2, &t1);
    fe10_sq(&t2, &t1);
    for (int i = 1; i < 50; i++) fe10_sq(&t2, &t2);
    fe10_mul(&t2, &t2, &t1);
    fe10_sq(&t3, &t2);
    for (int i = 1; i < 100; i++) fe10_sq(&t3, &t3);
    fe10_mul(&t2, &t3, &t2);
    fe10_sq(&t2, &t2);
    for (int i = 1; i < 50; i++) fe10_sq(&t2, &t2);
    fe10_mul(&t1, &t2, &t1);
    fe10_sq(&t1, &t1);
    for (int i = 1; i < 5; i++) fe10_sq(&t1, &t1);
    fe10_mul(out, &t1, &t0);
}

__device__ __noinline__ static void ed10_add_mixed(fe10 *X, fe10 *Y, fe10 *Z, fe10 *T,
                                      const fe10 *x2, const fe10 *y2, const fe10 *c2, int neg) {
    fe10 yx, yy, cc;
    if (neg) {
        fe10_sub(&yx, y2, x2);
        fe10_add(&yy, y2, x2);
        fe10_neg(&cc, c2);
    } else {
        fe10_add(&yx, y2, x2);
        fe10_sub(&yy, y2, x2);
        fe10_copy(&cc, c2);
    }
    fe10 t1, t2, A, B, C, D, E, F, G, H;
    fe10_sub(&t1, Y, X);
    fe10_add(&t2, Y, X);
    fe10_mul(&A, &t1, &yy);
    fe10_mul(&B, &t2, &yx);
    fe10_mul(&C, T, &cc);
    fe10_add(&D, Z, Z);
    fe10_sub(&E, &B, &A);
    fe10_sub(&F, &D, &C);
    fe10_add(&G, &D, &C);
    fe10_add(&H, &B, &A);
    fe10_mul(X, &E, &F);
    fe10_mul(Y, &G, &H);
    fe10_mul(T, &E, &H);
    fe10_mul(Z, &F, &G);
}

__device__ static void ed10_public(uint64_t *H, const int32_t *tab, uint8_t out[32]) {
    H[0] &= 0xF8FFFFFFFFFFFFFFULL;
    H[3] = (H[3] & ~0xFFULL) | ((H[3] & 0x3FULL) | 0x40ULL);

    fe10 X, Y, Z, T;
    fe10_zero(&X); fe10_one(&Y); fe10_one(&Z); fe10_zero(&T);
    int carry = 0;
    for (int i = 0; i < 64; i++) {
        uint32_t by = (uint32_t)(H[i >> 4] >> (56 - 8 * ((i >> 1) & 7))) & 0xFFu;
        uint32_t nib = (i & 1) ? (by >> 4) : (by & 15u);
        int t = (int)nib + carry, dd;
        if (i == 63) {
            dd = t;
        } else {
            carry = (t + 8) >> 4;
            dd = t - (carry << 4);
        }
        if (!dd) continue;
        int neg = dd < 0, j = neg ? -dd : dd;
        const int32_t *p = tab + 10 + (i * 8 + (j - 1)) * 30;
        fe10 x2, y2, c2;
        for (int k = 0; k < 10; k++) {
            x2.v[k] = p[k];
            y2.v[k] = p[10 + k];
            c2.v[k] = p[20 + k];
        }
        ed10_add_mixed(&X, &Y, &Z, &T, &x2, &y2, &c2, neg);
    }

    fe10 zi, ax, ay;
    fe10_invert(&zi, &Z);
    fe10_mul(&ax, &X, &zi);
    fe10_mul(&ay, &Y, &zi);
    fe10_tobytes(out, &ay);
    out[31] ^= (uint8_t)(fe10_isnegative(&ax) << 7);
}

extern "C" __global__ __launch_bounds__(64)
void edpub(const uint64_t *priv, uint32_t stride, uint32_t offset,
           const int32_t *tab, uint8_t *pub, uint32_t n) {
    uint32_t gid = blockIdx.x * blockDim.x + threadIdx.x;
    if (gid >= n) return;
    size_t base = (size_t)gid * stride + offset;
    uint64_t w[16], H[8];
    w[0] = priv[base + 0];
    w[1] = priv[base + 1];
    w[2] = priv[base + 2];
    w[3] = priv[base + 3];
    w[4] = 0x8000000000000000ULL;
    #pragma unroll
    for (int j = 5; j < 15; j++) w[j] = 0;
    w[15] = 256;
    #pragma unroll
    for (int j = 0; j < 8; j++) H[j] = IV512[j];
    compress(H, w);

    uint8_t out[32];
    ed10_public(H, tab, out);
    #pragma unroll
    for (int k = 0; k < 32; k++) pub[(size_t)gid * 32 + k] = out[k];
}
