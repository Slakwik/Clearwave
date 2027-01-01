#pragma once
#include <algorithm>
#include <vector>

namespace clarity
{

// Simple multichannel integer delay (in-place), used for latency alignment.
struct DelayLine
{
    std::vector<std::vector<float>> buf;
    int pos = 0, len = 0;

    void prepare (int channels, int samples)
    {
        len = std::max (0, samples);
        buf.assign ((size_t) std::max (1, channels), std::vector<float> ((size_t) std::max (1, len), 0.0f));
        pos = 0;
    }
    void reset() { for (auto& b : buf) std::fill (b.begin(), b.end(), 0.0f); pos = 0; }

    void process (float* const* ch, int nch, int n) noexcept
    {
        if (len <= 0) return;
        const int c0 = std::min (nch, (int) buf.size());
        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < c0; ++c)
            {
                float& slot = buf[(size_t) c][(size_t) pos];
                const float out = slot; slot = ch[c][i]; ch[c][i] = out;
            }
            if (++pos >= len) pos = 0;
        }
    }
};

} // namespace clarity
