#include "MotionStage.h"
#include <cmath>

namespace clarity
{

bool MotionStage::needsBands (const MotionParams& p) noexcept
{
    if (! p.enabled) return false;
    for (auto& b : p.band)
        if (b.on && (b.motion > 0.001f || b.spread > 0.001f || std::abs (b.lean) > 0.001f || std::abs (b.levelDb) > 0.01f))
            return true;
    return false;
}

void MotionStage::prepare (double sampleRate, int maxBlock, int numChannels, int firLength, int firBlock)
{
    numCh = std::max (1, numChannels);
    rate = sampleRate;
    maxBlk = std::max (16, maxBlock);
    split.prepare (sampleRate, numCh, 3, firLength, firBlock);
    chans.assign ((size_t) numCh, Chan {});
    unsigned seed = 0x5eed1234u;
    for (auto& c : chans) { c.rng.seed (seed); seed = seed * 1664525u + 1013904223u; }
    bypassDly.assign ((size_t) numCh, std::vector<float> ((size_t) std::max (1, split.getLatency()), 0.0f));
    for (auto& b : bandBuf) b.assign ((size_t) numCh, std::vector<float> ((size_t) maxBlk, 0.0f));
    reset();
}

void MotionStage::reset()
{
    split.reset();
    for (auto& c : chans) for (auto& b : c.b) { b.apX = b.apY = 0; }
    for (auto& d : bypassDly) std::fill (d.begin(), d.end(), 0.0f);
    dpos = 0; wet = 0.0f;
}

void MotionStage::process (float* const* ch, int numChannels, int numSamples, const MotionParams& p)
{
    const int nc = std::min (numChannels, numCh);
    if (nc <= 0) return;
    BandSplitter::Config cfg;
    cfg.mode = p.filter.mode; cfg.mixHz = p.filter.mixHz; cfg.slope = p.filter.slope;
    for (int i = 0; i < 3; ++i) cfg.hz[(size_t) i] = p.xoverHz[(size_t) i];
    split.setConfig (cfg);
    for (int off = 0; off < numSamples; off += maxBlk)
        processChunk (ch, nc, off, std::min (maxBlk, numSamples - off), p);
}

void MotionStage::processChunk (float* const* chPtr, int nc, int off, int n, const MotionParams& p)
{
    // split always runs (state stays warm); neutral output is a pure delay of equal latency
    const float* in[2] = { chPtr[0] + off, nc > 1 ? chPtr[1] + off : nullptr };
    float* bp[4][2];
    for (int b = 0; b < 4; ++b) for (int c = 0; c < nc; ++c) bp[b][c] = bandBuf[(size_t) b][(size_t) c].data();
    float* const* bpp[4] = { bp[0], bp[1], bp[2], bp[3] };
    split.process (in, nc, n, bpp);

    const bool active = needsBands (p);
    const float target = active ? 1.0f : 0.0f;
    const float step = 1.0f / (0.02f * (float) rate);     // 20 ms crossfade
    const int D = split.getLatency();   // 0 in LIVE (IIR-only split): the dry path is then undelayed

    std::array<float, 4> lvl {}, inc {};
    for (int b = 0; b < 4; ++b)
    {
        lvl[(size_t) b] = std::pow (10.0f, p.band[(size_t) b].levelDb / 20.0f);
        inc[(size_t) b] = p.rateHz * (0.8f + 0.15f * (float) b) / (float) rate;
    }

    float w = wet;
    for (int c = 0; c < nc; ++c)
    {
        auto& st = chans[(size_t) c];
        float* d = chPtr[c] + off;
        const float side = (c == 0) ? -1.0f : 1.0f;
        std::array<float, 4> leanG {};
        for (int b = 0; b < 4; ++b)
        {
            const float lean = p.band[(size_t) b].lean;
            leanG[(size_t) b] = nc < 2 ? 1.0f : (side < 0 ? (lean > 0 ? 1.0f - 0.6f * lean : 1.0f)
                                                           : (lean < 0 ? 1.0f + 0.6f * lean : 1.0f));
        }
        w = wet;
        int dp = dpos;
        auto& dl = bypassDly[(size_t) c];
        for (int i = 0; i < n; ++i)
        {
            float dry = d[i];
            if (D > 0)
            {
                float& slot = dl[(size_t) dp];
                dry = slot; slot = d[i];
                if (++dp >= D) dp = 0;
            }

            w = target > w ? std::min (target, w + step) : std::max (target, w - step);
            if (w <= 0.0f) { d[i] = dry; continue; }

            float sum = 0.0f;
            for (int b = 0; b < 4; ++b)
            {
                const auto& bm = p.band[(size_t) b];
                float s = bandBuf[(size_t) b][(size_t) c][(size_t) i];
                if (bm.on && p.enabled)
                {
                    auto& bs = st.b[(size_t) b];
                    const float pr = bs.phaseRnd.next (inc[(size_t) b], st.rng);
                    const float gr = bs.gainRnd.next (inc[(size_t) b] * 0.7f, st.rng);
                    const float a = std::clamp (side * bm.spread * 0.35f + bm.motion * 0.3f * pr, -0.9f, 0.9f);
                    const float ap = a * s + bs.apX - a * bs.apY;
                    bs.apX = s; bs.apY = ap;
                    s = ap * (1.0f + bm.motion * 0.12f * gr) * lvl[(size_t) b] * leanG[(size_t) b];
                    if ((i & 255) == 0 && c < 2) drift[(size_t) b][(size_t) c].store (pr * bm.motion);
                }
                else if ((i & 255) == 0 && c < 2) drift[(size_t) b][(size_t) c].store (0.0f);
                sum += s;
            }
            d[i] = dry + w * (sum - dry);
        }
        if (c == nc - 1) dpos = dp;
    }
    wet = w;
}

} // namespace clarity
