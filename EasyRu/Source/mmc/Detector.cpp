// Taken from mmCompressor (same author, AGPL-3.0): https://github.com/lichess12345/mmCompressor
#include "Detector.h"

namespace mmc
{
void LevelDetector::prepare (double sr) noexcept
{
    sampleRate = (float) (sr > 1.0 ? sr : 48000.0);
    rmsCoeff = makeCoeff (kRmsTimeMs, sampleRate);
    sustainCoeff = makeCoeff (400.0f, sampleRate);
    configure (CompressorType::Digital, 5.0f, 80.0f);
    reset();
}

void LevelDetector::reset() noexcept
{
    rmsPower = 0.0f;
    env = kMinDb;
    sustain = 0.0f;
    optoStage = optoFast = optoSlow = kMinDb;
    dualSlow = kMinDb;
}

void LevelDetector::configure (CompressorType type, float attackMs, float releaseMs, bool autoRelease, float fastReleaseMs) noexcept
{
    const auto& p = models::profile (type);
    if (p.ballistics != ballistics)
    {
        // Model change: align the helper states with the running envelope (no jump)
        optoStage = optoFast = optoSlow = env;
        ballistics = p.ballistics;
    }
    // Auto release (Clarity-XL 1.5.1): classic dual release for every model except Opto (which has its own
    // two-stage release). A fast envelope (release x 0.25) and a slow one (attack >= 30 ms, release x 2.5) run in
    // parallel, the higher one wins: short peaks hardly charge the slow one and recover fast, sustained loud
    // material charges it and releases slowly.
    const bool dual = autoRelease && p.ballistics != models::Ballistics::OptoTwoStage;
    if (dual && ! autoRel) dualSlow = env;   // switching on: start from the running envelope
    autoRel = dual;

    attackMs  = std::clamp (sanitize (attackMs, 5.0f), kMinTimeMs, 100.0f);
    releaseMs = std::clamp (sanitize (releaseMs, 80.0f), 1.0f, 2000.0f);

    const float att = attackMs * p.attackScale;
    const float rel = releaseMs * p.releaseScale;

    attCoeff = makeCoeff (att, sampleRate);
    relCoeff = makeCoeff (rel, sampleRate);
    relFastCoeff = makeCoeff (rel * p.programFastScale, sampleRate);
    relSlowCoeff = makeCoeff (rel * p.programSlowScale, sampleRate);
    dualFastRelCoeff = makeCoeff (fastReleaseMs > 0.0f ? fastReleaseMs : rel * 0.25f, sampleRate);
    dualSlowAttCoeff = makeCoeff (std::max (att * 10.0f, 30.0f), sampleRate);
    dualSlowRelCoeff = makeCoeff (rel * 2.5f, sampleRate);

    // VCA: linear release, 20 dB per set release time
    linearReleaseDbPerSample = 20.0f / (std::max (rel, 1.0f) * 0.001f * sampleRate);

    // Opto: S-curve attack via two cascaded stages with half the time each
    optoAttCoeff  = makeCoeff (std::max (att * 0.5f, kMinTimeMs), sampleRate);
    optoFastCoeff = makeCoeff (models::optoFastMs (releaseMs), sampleRate);
    optoSlowCoeff = makeCoeff (models::optoSlowMs (releaseMs), sampleRate);
}

float LevelDetector::process (float x, float blend) noexcept
{
    x = sanitize (x, 0.0f);
    blend = std::clamp (sanitize (blend, 0.0f), 0.0f, 1.0f);

    // 5.1 Peak/RMS blend, RMS on signal power with a 10 ms time constant
    const float power = x * x;
    rmsPower = flushDenormal (rmsCoeff * rmsPower + (1.0f - rmsCoeff) * power);
    if (! std::isfinite (rmsPower)) rmsPower = 0.0f;
    const float rmsLevel = std::sqrt (std::max (rmsPower, 0.0f));
    const float level = lerp (std::abs (x), rmsLevel, blend);
    const float inDb = linToDb (level);

    using models::Ballistics;
    if (autoRel)
    {
        const float cf = inDb > env ? attCoeff : dualFastRelCoeff;
        env = cf * env + (1.0f - cf) * inDb;
        const float cs = inDb > dualSlow ? dualSlowAttCoeff : dualSlowRelCoeff;
        dualSlow = cs * dualSlow + (1.0f - cs) * inDb;
        if (! std::isfinite (dualSlow)) dualSlow = kMinDb;
        dualSlow = std::clamp (dualSlow, kMinDb, kMaxDb);
        const float out = std::clamp (std::max (env, dualSlow), kMinDb, kMaxDb);
        if (! std::isfinite (env)) reset();
        env = std::clamp (env, kMinDb, kMaxDb);
        return out;
    }
    switch (ballistics)
    {
        case Ballistics::Exponential:
        {
            const float c = inDb > env ? attCoeff : relCoeff;
            env = c * env + (1.0f - c) * inDb;
            break;
        }
        case Ballistics::LinearRelease:
        {
            if (inDb > env)
                env = attCoeff * env + (1.0f - attCoeff) * inDb;
            else
                env = std::max (inDb, env - linearReleaseDbPerSample);
            break;
        }
        case Ballistics::ProgramDependent:
        case Ballistics::ProgramSoft:
        {
            // Share of time the signal stays close to the envelope:
            // short transients -> fast release, sustained signal -> slow release.
            const float near = inDb >= env - 3.0f ? 1.0f : 0.0f;
            sustain = sustainCoeff * sustain + (1.0f - sustainCoeff) * near;
            if (inDb > env)
            {
                env = attCoeff * env + (1.0f - attCoeff) * inDb;
            }
            else
            {
                const float c = lerp (relFastCoeff, relSlowCoeff, sustain);
                env = c * env + (1.0f - c) * inDb;
            }
            break;
        }
        case Ballistics::OptoTwoStage:
        {
            if (inDb > env)
            {
                optoStage = optoAttCoeff * optoStage + (1.0f - optoAttCoeff) * inDb;
                if (optoStage > env)
                    env = optoAttCoeff * env + (1.0f - optoAttCoeff) * optoStage;
                optoFast = optoSlow = env;
            }
            else
            {
                optoFast = optoFastCoeff * optoFast + (1.0f - optoFastCoeff) * inDb;
                optoSlow = optoSlowCoeff * optoSlow + (1.0f - optoSlowCoeff) * inDb;
                env = models::kOptoFastWeight * optoFast + (1.0f - models::kOptoFastWeight) * optoSlow;
                optoStage = env;
            }
            break;
        }
    }

    if (! std::isfinite (env)) reset();
    env = std::clamp (env, kMinDb, kMaxDb);
    return env;
}
} // namespace mmc
