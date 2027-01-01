#pragma once
// Fast real FFT (1.0.4). Drop-in for the real-only transforms of juce::dsp::FFT.
//  JUCE has no vectorised FFT on Windows and Linux without extra libraries: its fallback runs a scalar complex
//  FFT of the full size behind a lock. This one packs the N real samples into N/2 complex ones and runs a
//  Stockham radix-4 FFT on split arrays: SSE2 / NEON always, AVX2 + FMA when the CPU has it (see SimdMath.h).
//  Intrinsics instead of inline assembler: same instructions, but they also compile in 64-bit MSVC and on ARM.
//
//  forward / inverse work on split spectra (N/2 + 1 bins); the perform... functions use JUCE's interleaved layout.
//  Scaling matches JUCE (inverse (forward (x)) == x). One object must not be used by two threads at once.

#include "SimdMath.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <vector>

namespace clarity
{

namespace simd
{
// four floats: SSE2, NEON or plain C++
struct F4
{
#if CLARITY_X86
    __m128 v;
    static F4 load (const float* p) noexcept { return { _mm_loadu_ps (p) }; }
    static F4 set (float x) noexcept { return { _mm_set1_ps (x) }; }
    void store (float* p) const noexcept { _mm_storeu_ps (p, v); }
    F4 operator+ (F4 o) const noexcept { return { _mm_add_ps (v, o.v) }; }
    F4 operator- (F4 o) const noexcept { return { _mm_sub_ps (v, o.v) }; }
    F4 operator* (F4 o) const noexcept { return { _mm_mul_ps (v, o.v) }; }
    F4 reversed() const noexcept { return { _mm_shuffle_ps (v, v, _MM_SHUFFLE (0, 1, 2, 3)) }; }
    static void sort2 (F4& a, F4& b) noexcept { const __m128 t = _mm_min_ps (a.v, b.v); b.v = _mm_max_ps (a.v, b.v); a.v = t; }
    static void transpose (F4& a, F4& b, F4& c, F4& d) noexcept { _MM_TRANSPOSE4_PS (a.v, b.v, c.v, d.v); }
    static void deinterleave (const float* p, F4& even, F4& odd) noexcept
    {
        const __m128 a = _mm_loadu_ps (p), b = _mm_loadu_ps (p + 4);
        even.v = _mm_shuffle_ps (a, b, _MM_SHUFFLE (2, 0, 2, 0)); odd.v = _mm_shuffle_ps (a, b, _MM_SHUFFLE (3, 1, 3, 1));
    }
    static void interleave (float* p, F4 even, F4 odd) noexcept
    {
        _mm_storeu_ps (p, _mm_unpacklo_ps (even.v, odd.v)); _mm_storeu_ps (p + 4, _mm_unpackhi_ps (even.v, odd.v));
    }
#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
    float32x4_t v;
    static F4 load (const float* p) noexcept { return { vld1q_f32 (p) }; }
    static F4 set (float x) noexcept { return { vdupq_n_f32 (x) }; }
    void store (float* p) const noexcept { vst1q_f32 (p, v); }
    F4 operator+ (F4 o) const noexcept { return { vaddq_f32 (v, o.v) }; }
    F4 operator- (F4 o) const noexcept { return { vsubq_f32 (v, o.v) }; }
    F4 operator* (F4 o) const noexcept { return { vmulq_f32 (v, o.v) }; }
    F4 reversed() const noexcept { const float32x4_t r = vrev64q_f32 (v); return { vcombine_f32 (vget_high_f32 (r), vget_low_f32 (r)) }; }
    static void sort2 (F4& a, F4& b) noexcept { const float32x4_t t = vminq_f32 (a.v, b.v); b.v = vmaxq_f32 (a.v, b.v); a.v = t; }
    static void transpose (F4& a, F4& b, F4& c, F4& d) noexcept
    {
        const float32x4x2_t p = vtrnq_f32 (a.v, b.v), q = vtrnq_f32 (c.v, d.v);
        a.v = vcombine_f32 (vget_low_f32 (p.val[0]), vget_low_f32 (q.val[0])); b.v = vcombine_f32 (vget_low_f32 (p.val[1]), vget_low_f32 (q.val[1]));
        c.v = vcombine_f32 (vget_high_f32 (p.val[0]), vget_high_f32 (q.val[0])); d.v = vcombine_f32 (vget_high_f32 (p.val[1]), vget_high_f32 (q.val[1]));
    }
    static void deinterleave (const float* p, F4& even, F4& odd) noexcept { const float32x4x2_t x = vld2q_f32 (p); even.v = x.val[0]; odd.v = x.val[1]; }
    static void interleave (float* p, F4 even, F4 odd) noexcept { float32x4x2_t x; x.val[0] = even.v; x.val[1] = odd.v; vst2q_f32 (p, x); }
#else
    float v[4];
    static F4 load (const float* p) noexcept { return { { p[0], p[1], p[2], p[3] } }; }
    static F4 set (float x) noexcept { return { { x, x, x, x } }; }
    void store (float* p) const noexcept { for (int i = 0; i < 4; ++i) p[i] = v[i]; }
    F4 operator+ (F4 o) const noexcept { return { { v[0] + o.v[0], v[1] + o.v[1], v[2] + o.v[2], v[3] + o.v[3] } }; }
    F4 operator- (F4 o) const noexcept { return { { v[0] - o.v[0], v[1] - o.v[1], v[2] - o.v[2], v[3] - o.v[3] } }; }
    F4 operator* (F4 o) const noexcept { return { { v[0] * o.v[0], v[1] * o.v[1], v[2] * o.v[2], v[3] * o.v[3] } }; }
    F4 reversed() const noexcept { return { { v[3], v[2], v[1], v[0] } }; }
    static void sort2 (F4& a, F4& b) noexcept { for (int i = 0; i < 4; ++i) if (b.v[i] < a.v[i]) std::swap (a.v[i], b.v[i]); }
    static void transpose (F4& a, F4& b, F4& c, F4& d) noexcept
    {
        std::swap (a.v[1], b.v[0]); std::swap (a.v[2], c.v[0]); std::swap (a.v[3], d.v[0]);
        std::swap (b.v[2], c.v[1]); std::swap (b.v[3], d.v[1]); std::swap (c.v[3], d.v[2]);
    }
    static void deinterleave (const float* p, F4& even, F4& odd) noexcept { for (int i = 0; i < 4; ++i) { even.v[i] = p[2 * i]; odd.v[i] = p[2 * i + 1]; } }
    static void interleave (float* p, F4 even, F4 odd) noexcept { for (int i = 0; i < 4; ++i) { p[2 * i] = even.v[i]; p[2 * i + 1] = odd.v[i]; } }
#endif
};

// Median of n (odd, <= 32) values in each of the four lanes: exactly the value a sort would give, without branches.
// "Forgetful selection": of any n/2 + 2 values the smallest and the largest cannot be the median -> drop both, add the next.
inline F4 median (F4* x, int n) noexcept
{
    int m = n / 2 + 2, next = m;
    if (m > n) return x[0];
    for (;; --m)
    {
        // smallest to x[0], largest to x[m - 1]
        for (int i = 0; i < m / 2; ++i) F4::sort2 (x[i], x[m - 1 - i]);
        for (int i = 1; i < (m + 1) / 2; ++i) F4::sort2 (x[0], x[i]);
        for (int i = m / 2; i < m - 1; ++i) F4::sort2 (x[i], x[m - 1]);
        if (next >= n) return x[1];          // three left
        x[0] = x[next++];                    // replaces the smallest; the largest falls off the end
    }
}

#if CLARITY_X86
// one radix-4 butterfly group with constant twiddles over s (a multiple of 8) contiguous elements
CLARITY_TARGET_AVX2
inline void radix4AVX2 (const float* xr, const float* xi, float* yr, float* yi, size_t in, size_t s, const float* w) noexcept
{
    const __m256 w1r = _mm256_set1_ps (w[0]), w1i = _mm256_set1_ps (w[1]), w2r = _mm256_set1_ps (w[2]),
                 w2i = _mm256_set1_ps (w[3]), w3r = _mm256_set1_ps (w[4]), w3i = _mm256_set1_ps (w[5]);
    for (size_t q = 0; q < s; q += 8)
    {
        const __m256 ar = _mm256_loadu_ps (xr + q), ai = _mm256_loadu_ps (xi + q);
        const __m256 br = _mm256_loadu_ps (xr + in + q), bi = _mm256_loadu_ps (xi + in + q);
        const __m256 cr = _mm256_loadu_ps (xr + 2 * in + q), ci = _mm256_loadu_ps (xi + 2 * in + q);
        const __m256 dr = _mm256_loadu_ps (xr + 3 * in + q), di = _mm256_loadu_ps (xi + 3 * in + q);
        const __m256 s0r = _mm256_add_ps (ar, cr), s0i = _mm256_add_ps (ai, ci), d0r = _mm256_sub_ps (ar, cr), d0i = _mm256_sub_ps (ai, ci);
        const __m256 s1r = _mm256_add_ps (br, dr), s1i = _mm256_add_ps (bi, di), d1r = _mm256_sub_ps (br, dr), d1i = _mm256_sub_ps (bi, di);
        const __m256 t1r = _mm256_add_ps (d0r, d1i), t1i = _mm256_sub_ps (d0i, d1r);     // d0 - i d1
        const __m256 t3r = _mm256_sub_ps (d0r, d1i), t3i = _mm256_add_ps (d0i, d1r);     // d0 + i d1
        const __m256 t2r = _mm256_sub_ps (s0r, s1r), t2i = _mm256_sub_ps (s0i, s1i);
        _mm256_storeu_ps (yr + q, _mm256_add_ps (s0r, s1r)); _mm256_storeu_ps (yi + q, _mm256_add_ps (s0i, s1i));
        _mm256_storeu_ps (yr + s + q, _mm256_fmsub_ps (t1r, w1r, _mm256_mul_ps (t1i, w1i)));
        _mm256_storeu_ps (yi + s + q, _mm256_fmadd_ps (t1r, w1i, _mm256_mul_ps (t1i, w1r)));
        _mm256_storeu_ps (yr + 2 * s + q, _mm256_fmsub_ps (t2r, w2r, _mm256_mul_ps (t2i, w2i)));
        _mm256_storeu_ps (yi + 2 * s + q, _mm256_fmadd_ps (t2r, w2i, _mm256_mul_ps (t2i, w2r)));
        _mm256_storeu_ps (yr + 3 * s + q, _mm256_fmsub_ps (t3r, w3r, _mm256_mul_ps (t3i, w3i)));
        _mm256_storeu_ps (yi + 3 * s + q, _mm256_fmadd_ps (t3r, w3i, _mm256_mul_ps (t3i, w3r)));
    }
}
#endif
} // namespace simd

class RealFft
{
public:
    // size = 2^order, order >= 5
    explicit RealFft (int order) : N ((size_t) 1 << order), M (N / 2)
    {
        assert (order >= 5);
        const double pi = 3.14159265358979323846;
        for (size_t n = M, s = 1; n >= 4; n /= 4, s *= 4)
        {
            const size_t m = n / 4;
            Pass p { m, s, tw.size() };
            for (int j = 1; j <= 3; ++j)         // first pass: contiguous per twiddle (vectorised over p)
                if (s == 1) for (int c = 0; c < 2; ++c) for (size_t k = 0; k < m; ++k) tw.push_back (twiddle (pi, j, k, n, c));
            if (s > 1)
                for (size_t k = 0; k < m; ++k) for (int j = 1; j <= 3; ++j) for (int c = 0; c < 2; ++c) tw.push_back (twiddle (pi, j, k, n, c));
            passes.push_back (p);
        }
        odd = (order - 1) % 2 != 0;
        cr.resize (M / 2 + 1); ci.resize (M / 2 + 1);
        for (size_t k = 0; k <= M / 2; ++k) { cr[k] = (float) std::cos (2.0 * pi * (double) k / (double) N); ci[k] = (float) -std::sin (2.0 * pi * (double) k / (double) N); }
        for (auto* v : { &ar, &ai, &br, &bi }) v->assign (M + 1, 0.0f);
       #if CLARITY_X86
        avx2 = simd::cpuHasAvx2Fma();
       #endif
    }

    size_t getSize() const noexcept { return N; }

    // x[N] real -> re / im [N/2 + 1]
    void forward (const float* x, float* re, float* im) noexcept
    {
        using simd::F4;
        for (size_t k = 0; k < M; k += 4) { F4 e, o; F4::deinterleave (x + 2 * k, e, o); e.store (&ar[k]); o.store (&ai[k]); }
        const bool inB = run (ar.data(), ai.data(), br.data(), bi.data());
        const float* zr = inB ? br.data() : ar.data(); const float* zi = inB ? bi.data() : ai.data();
        re[0] = zr[0] + zi[0]; im[0] = 0.0f; re[M] = zr[0] - zi[0]; im[M] = 0.0f;
        // X[k] = E + W^k O, X[M-k] = conj (E - W^k O)
        const F4 half = F4::set (0.5f);
        size_t k = 1;
        for (; k + 3 < M - k - 3; k += 4)
        {
            const size_t r = M - k - 3;
            const F4 pr = F4::load (zr + k), pi = F4::load (zi + k), qr = F4::load (zr + r).reversed(), qi = F4::load (zi + r).reversed();
            const F4 er = (pr + qr) * half, ei = (pi - qi) * half, orr = (pi + qi) * half, oi = (qr - pr) * half;
            const F4 wr = F4::load (&cr[k]), wi = F4::load (&ci[k]);
            const F4 tr = orr * wr - oi * wi, ti = orr * wi + oi * wr;
            (er + tr).store (re + k); (ei + ti).store (im + k);
            (er - tr).reversed().store (re + r); (ti - ei).reversed().store (im + r);
        }
        for (; k <= M - k; ++k)
        {
            const size_t r = M - k;
            const float er = 0.5f * (zr[k] + zr[r]), ei = 0.5f * (zi[k] - zi[r]), orr = 0.5f * (zi[k] + zi[r]), oi = 0.5f * (zr[r] - zr[k]);
            const float tr = orr * cr[k] - oi * ci[k], ti = orr * ci[k] + oi * cr[k];
            re[k] = er + tr; im[k] = ei + ti; re[r] = er - tr; im[r] = ti - ei;
        }
    }

    // re / im [N/2 + 1] -> x[N] real, scaled by 1/N (the imaginary parts of DC and Nyquist are ignored)
    void inverse (const float* re, const float* im, float* x) noexcept
    {
        using simd::F4;
        const float g = 1.0f / (float) N;
        const F4 gv = F4::set (g);
        ar[0] = g * (re[0] + re[M]); ai[0] = g * (re[0] - re[M]);
        size_t k = 1;
        for (; k + 3 < M - k - 3; k += 4)
        {
            const size_t r = M - k - 3;
            const F4 pr = F4::load (re + k), pi = F4::load (im + k), qr = F4::load (re + r).reversed(), qi = F4::load (im + r).reversed();
            const F4 er = (pr + qr) * gv, ei = (pi - qi) * gv, dr = (pr - qr) * gv, di = (pi + qi) * gv;
            const F4 wr = F4::load (&cr[k]), wi = F4::load (&ci[k]);
            const F4 orr = dr * wr + di * wi, oi = di * wr - dr * wi;       // times conj (W^k)
            (er - oi).store (&ar[k]); (ei + orr).store (&ai[k]);            // Z = E + i O
            (er + oi).reversed().store (&ar[r]); (orr - ei).reversed().store (&ai[r]);
        }
        for (; k <= M - k; ++k)
        {
            const size_t r = M - k;
            const float er = g * (re[k] + re[r]), ei = g * (im[k] - im[r]), dr = g * (re[k] - re[r]), di = g * (im[k] + im[r]);
            const float orr = dr * cr[k] + di * ci[k], oi = di * cr[k] - dr * ci[k];
            ar[k] = er - oi; ai[k] = ei + orr; ar[r] = er + oi; ai[r] = orr - ei;
        }
        const bool inB = run (ai.data(), ar.data(), bi.data(), br.data());   // re / im swapped = inverse transform
        const float* zr = inB ? br.data() : ar.data(); const float* zi = inB ? bi.data() : ai.data();
        for (size_t i = 0; i < M; i += 4) F4::interleave (x + 2 * i, F4::load (zr + i), F4::load (zi + i));
    }

    // JUCE layout: d[2N], real input in d[0..N) -> interleaved bins 0..N/2 (the negative frequencies are not written)
    void performRealOnlyForwardTransform (float* d, bool = true) noexcept
    {
        ensureTmp();
        forward (d, tr.data(), ti.data());
        for (size_t k = 0; k < M; k += 4) simd::F4::interleave (d + 2 * k, simd::F4::load (&tr[k]), simd::F4::load (&ti[k]));
        d[2 * M] = tr[M]; d[2 * M + 1] = ti[M];
    }
    // interleaved bins 0..N/2 -> d[0..N) real (d[N..2N) keeps old data)
    void performRealOnlyInverseTransform (float* d) noexcept
    {
        ensureTmp();
        for (size_t k = 0; k < M; k += 4) { simd::F4 e, o; simd::F4::deinterleave (d + 2 * k, e, o); e.store (&tr[k]); o.store (&ti[k]); }
        tr[M] = d[2 * M]; ti[M] = 0.0f;
        inverse (tr.data(), ti.data(), d);
    }

private:
    struct Pass { size_t m, s, tw; };
    static float twiddle (double pi, int j, size_t k, size_t n, int c)
    {
        const double a = -2.0 * pi * (double) ((size_t) j * k) / (double) n;
        return (float) (c == 0 ? std::cos (a) : std::sin (a));
    }
    void ensureTmp() { if (tr.empty()) { tr.assign (M + 4, 0.0f); ti.assign (M + 4, 0.0f); } }

    // Stockham radix-4 (+ one radix-2) complex FFT of size M, ping-pong between a and b; true = result is in b
    bool run (float* xr, float* xi, float* yr, float* yi) noexcept
    {
        using simd::F4;
        bool inB = false;
        for (const auto& p : passes)
        {
            const size_t in = p.m * p.s, s = p.s;
            const float* w = &tw[p.tw];
            if (s == 1)   // vectorised over the butterflies, results transposed into place
            {
                const size_t m = p.m;
                for (size_t k = 0; k < m; k += 4)
                {
                    F4 r0, i0, r1, i1, r2, i2, r3, i3;
                    core (xr + k, xi + k, in, r0, i0, r1, i1, r2, i2, r3, i3);
                    mul (r1, i1, F4::load (w + k), F4::load (w + m + k));
                    mul (r2, i2, F4::load (w + 2 * m + k), F4::load (w + 3 * m + k));
                    mul (r3, i3, F4::load (w + 4 * m + k), F4::load (w + 5 * m + k));
                    F4::transpose (r0, r1, r2, r3); F4::transpose (i0, i1, i2, i3);
                    float* a = yr + 4 * k; float* b = yi + 4 * k;
                    r0.store (a); r1.store (a + 4); r2.store (a + 8); r3.store (a + 12);
                    i0.store (b); i1.store (b + 4); i2.store (b + 8); i3.store (b + 12);
                }
            }
            else
                for (size_t k = 0; k < p.m; ++k, w += 6)
                {
                    const float* ur = xr + s * k; const float* ui = xi + s * k;
                    float* vr = yr + 4 * s * k; float* vi = yi + 4 * s * k;
                   #if CLARITY_X86
                    if (avx2 && s >= 8) { simd::radix4AVX2 (ur, ui, vr, vi, in, s, w); continue; }
                   #endif
                    for (size_t q = 0; q < s; q += 4)
                    {
                        F4 r0, i0, r1, i1, r2, i2, r3, i3;
                        core (ur + q, ui + q, in, r0, i0, r1, i1, r2, i2, r3, i3);
                        mul (r1, i1, F4::set (w[0]), F4::set (w[1]));
                        mul (r2, i2, F4::set (w[2]), F4::set (w[3]));
                        mul (r3, i3, F4::set (w[4]), F4::set (w[5]));
                        r0.store (vr + q); r1.store (vr + s + q); r2.store (vr + 2 * s + q); r3.store (vr + 3 * s + q);
                        i0.store (vi + q); i1.store (vi + s + q); i2.store (vi + 2 * s + q); i3.store (vi + 3 * s + q);
                    }
                }
            std::swap (xr, yr); std::swap (xi, yi); inB = ! inB;
        }
        if (odd)
        {
            const size_t h = M / 2;
            for (size_t q = 0; q < h; q += 4)
            {
                const F4 a = F4::load (xr + q), b = F4::load (xi + q), c = F4::load (xr + h + q), d = F4::load (xi + h + q);
                (a + c).store (yr + q); (b + d).store (yi + q); (a - c).store (yr + h + q); (b - d).store (yi + h + q);
            }
            inB = ! inB;
        }
        return inB;
    }
    static inline void core (const float* xr, const float* xi, size_t in, simd::F4& r0, simd::F4& i0, simd::F4& r1, simd::F4& i1,
                             simd::F4& r2, simd::F4& i2, simd::F4& r3, simd::F4& i3) noexcept
    {
        using simd::F4;
        const F4 a = F4::load (xr), ai_ = F4::load (xi), b = F4::load (xr + in), bi_ = F4::load (xi + in);
        const F4 c = F4::load (xr + 2 * in), ci_ = F4::load (xi + 2 * in), d = F4::load (xr + 3 * in), di = F4::load (xi + 3 * in);
        const F4 s0r = a + c, s0i = ai_ + ci_, d0r = a - c, d0i = ai_ - ci_, s1r = b + d, s1i = bi_ + di, d1r = b - d, d1i = bi_ - di;
        r0 = s0r + s1r; i0 = s0i + s1i; r1 = d0r + d1i; i1 = d0i - d1r; r2 = s0r - s1r; i2 = s0i - s1i; r3 = d0r - d1i; i3 = d0i + d1r;
    }
    static inline void mul (simd::F4& r, simd::F4& i, simd::F4 wr, simd::F4 wi) noexcept
    {
        const simd::F4 t = r * wr - i * wi; i = r * wi + i * wr; r = t;
    }

    size_t N, M;
    bool odd = false, avx2 = false;
    std::vector<Pass> passes;
    std::vector<float> tw, cr, ci, ar, ai, br, bi, tr, ti;
};

} // namespace clarity
