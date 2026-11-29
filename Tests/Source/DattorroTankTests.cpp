#include <JuceHeader.h>
#include "../../Source/DSP/DattorroTank.h"
#include "../../Source/DSP/SafetyLimiter.h"

// Phase 7 test-runner target — unit tests for the Phase 2 DattorroTank.
// Unlike ScratchSchroederTankTests (single impulse), this specifically
// reproduces the human-reported bug: sustained, continuous input (as from
// a live mic) rather than a single impulse. See
// docs/shimmer-reverb-implementation-plan.md, Phase 2 and Phase 7.
class DattorroTankTests : public juce::UnitTest
{
public:
    DattorroTankTests() : juce::UnitTest ("DattorroTankTests", "DSP") {}

    void runDampingSampleRateTests()
    {
        // Audit fix 10 (docs/project-audit-2026-11.md): Damping is the one-pole
        // coefficient at a 44.1 kHz reference rate; the tank applies
        // c_eff = c_ref^(44100 / fs) so the time constant is rate-independent.
        static constexpr double rates[] = { 44100.0, 48000.0, 96000.0, 192000.0 };

        beginTest ("Damping at 44.1 kHz: effective coefficient is bit-identical to the raw one");
        for (float c : { 0.0f, 0.0005f, 0.05f, 0.3f })
        {
            DattorroTank tank;
            tank.prepare ({ 44100.0, 512, 2 });
            tank.setDamping (c);
            expect (tank.getEffectiveDampingCoefficientForTesting() == c, "c_eff != c at 44.1k for c=" + juce::String (c));
        }

        beginTest ("Damping time constant is the same in seconds at 44.1k, 48k, 96k and 192k");
        for (double fs : rates)
            for (float c : { 0.0005f, 0.05f, 0.3f })
            {
                DattorroTank tank;
                tank.prepare ({ fs, 512, 2 });
                tank.setDamping (c);
                const double cEff = (double) tank.getEffectiveDampingCoefficientForTesting();
                const double back = std::pow (cEff, fs / 44100.0);
                expectWithinAbsoluteError (back, (double) c, 1.0e-5 * (double) c + 1.0e-9,
                                           "fs=" + juce::String (fs) + " c=" + juce::String (c));
            }

        beginTest ("Damping: setDamping before prepare gives the rate-scaled value after prepare, and survives re-prepare");
        {
            DattorroTank tank;
            tank.setDamping (0.3f);
            tank.prepare ({ 96000.0, 512, 2 });
            const double expected = std::pow (0.3, 44100.0 / 96000.0);
            expectWithinAbsoluteError ((double) tank.getEffectiveDampingCoefficientForTesting(), expected, 1.0e-6, "after prepare 96k");
            tank.prepare ({ 44100.0, 512, 2 });
            expect (tank.getEffectiveDampingCoefficientForTesting() == 0.3f, "re-prepare at 44.1k restores raw value");
        }

        beginTest ("Damping edge values: 0 stays 0, >= 1 and NaN stay finite and stable at 192 kHz");
        {
            DattorroTank tank;
            tank.prepare ({ 192000.0, 512, 2 });
            tank.setDamping (0.0f);
            expect (tank.getEffectiveDampingCoefficientForTesting() == 0.0f, "0 stays 0");
            tank.setDamping (-0.5f);
            expect (tank.getEffectiveDampingCoefficientForTesting() == 0.0f, "negative treated as 0");
            for (float c : { 1.0f, 2.0f, std::numeric_limits<float>::quiet_NaN() })
            {
                tank.setDamping (c);
                const float e = tank.getEffectiveDampingCoefficientForTesting();
                expect (std::isfinite (e) && e >= 0.0f && e < 1.0f, "bad input gives a finite coefficient in [0,1)");
            }
        }

        beginTest ("Damping at 96 kHz darkens the tail like at 44.1 kHz (HF energy ratio within tolerance)");
        {
            // Tail energy in 6-16 kHz relative to 0.5-3 kHz after a noise
            // burst, same seed and Damping at each rate. Both bands sit below
            // 44.1 kHz's Nyquist, so the measure is comparable across rates.
            auto hfShare = [] (double fs, float damping) -> double
            {
                constexpr int blockSize = 512;
                DattorroTank tank;
                tank.prepare ({ fs, (juce::uint32) blockSize, 2 });
                tank.reset();
                tank.setDamping (damping);

                using Filter = juce::dsp::IIR::Filter<float>;
                using Coeffs = juce::dsp::IIR::Coefficients<float>;
                Filter highHp, highLp, lowHp, lowLp;
                highHp.coefficients = Coeffs::makeHighPass (fs, 6000.0f);
                highLp.coefficients = Coeffs::makeLowPass (fs, 16000.0f);
                lowHp.coefficients  = Coeffs::makeHighPass (fs, 500.0f);
                lowLp.coefficients  = Coeffs::makeLowPass (fs, 3000.0f);

                juce::AudioBuffer<float> buffer (2, blockSize);
                juce::Random random (24681357);
                const int burstBlocks = (int) (1.0 * fs / blockSize);
                const int tailBlocks  = (int) (1.0 * fs / blockSize);
                double total = 0.0, high = 0.0;

                for (int b = 0; b < burstBlocks + tailBlocks; ++b)
                {
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < blockSize; ++i)
                            buffer.setSample (ch, i, b < burstBlocks ? random.nextFloat() * 0.6f - 0.3f : 0.0f);

                    juce::dsp::AudioBlock<float> block (buffer);
                    tank.process (block);

                    if (b < burstBlocks)
                        continue;

                    for (int i = 0; i < blockSize; ++i)
                    {
                        const float x = buffer.getSample (0, i);
                        const float yh = highLp.processSample (highHp.processSample (x));
                        const float yl = lowLp.processSample (lowHp.processSample (x));
                        total += (double) yl * yl;
                        high  += (double) yh * yh;
                    }
                }

                return total > 1.0e-12 ? high / total : 0.0;
            };

            const double ref44 = hfShare (44100.0, 0.3f);
            const double at96  = hfShare (96000.0, 0.3f);
            const double bright = hfShare (44100.0, 0.0005f);
            logMessage ("HF share: 44.1k d=0.3: " + juce::String (ref44, 6) + ", 96k d=0.3: " + juce::String (at96, 6)
                        + ", 44.1k d=0.0005: " + juce::String (bright, 6));

            expect (ref44 < 0.85 * bright, "Test is only meaningful if Damping 0.3 clearly darkens the tail at 44.1k");
            expect (std::abs (at96 - ref44) <= 0.15 * ref44, "96k HF share must be within 15% of 44.1k");
        }
    }

    void runHoldTests()
    {
        // Audit fix 8 (docs/project-audit-2026-11.md, 2026-11-15), reworked
        // 2026-11-15 to the HOLD criterion: with Infinite on, the tail must
        // hold the level it was played at (DattorroTank's hold-level rider,
        // see the hold* constants). Worst-case probe of Infinite + equal-power
        // blend: the equal-power law gives a per-pass amplitude plainWeight +
        // shimmerWeight of up to ~1.385 (weight 0.55) if the external copy is
        // COHERENT with feedbackFromB. The coherent copy is built here
        // directly: ext = limiter (rho * peekFeedbackSignal()), rho = 1.0 and
        // 0.7 (rho < 1 models a shifter plus corrector that return less than
        // unity gain). Reference L0 = output RMS over 2.3-3.3 s (the burst
        // ends at 2 s and the rider latches 0.5 s later, at about 2.5 s, inside
        // the window; 3-5 s is still building, which made the old early window
        // an artifact).
        {
            struct HoldRun
            {
                std::vector<float> out;
                double limiterFraction = 0.0;
                int numNonFinite = 0;
            };

            static constexpr double holdSampleRate = 44100.0;

            // burstAmp: uniform noise +-burstAmp for the first 2 s, then
            // silence. releaseAt / reengageAt < 0: never. The limiter
            // fraction is taken over the last 20 s.
            auto runHold = [] (float maxWeight, float rho, float burstAmp, float freeze, double totalSeconds,
                               double releaseAt, double reengageAt)
            {
                constexpr double sampleRate = 44100.0;
                constexpr int blockSize = 512;

                DattorroTank tank;
                tank.prepare ({ sampleRate, (juce::uint32) blockSize, 2 });
                tank.reset();
                tank.setMaxShimmerBlendWeight (maxWeight);
                tank.setShimmerAmountGain (1.0f);
                tank.setShimmerBlendLaw (1.0f);
                tank.setFreezeAmount (freeze);
                tank.setInfiniteAmount (1.0f);

                SafetyLimiter limiter; // default 0.8 threshold, as in ShimmerReverbEngine
                limiter.prepare ({ sampleRate, (juce::uint32) blockSize, 2 });
                limiter.reset();

                HoldRun run;
                const long long totalSamples = (long long) (totalSeconds * sampleRate);
                run.out.reserve ((size_t) totalSamples);
                const long long burstEnd = (long long) (2.0 * sampleRate);
                const long long limiterFrom = totalSamples - (long long) (20.0 * sampleRate);
                const long long releaseSample = releaseAt < 0.0 ? -1 : (long long) (releaseAt * sampleRate);
                const long long reengageSample = reengageAt < 0.0 ? -1 : (long long) (reengageAt * sampleRate);
                long long lateOver = 0, lateTotal = 0;
                juce::Random random (31415926);

                for (long long n = 0; n < totalSamples; ++n)
                {
                    if (n == releaseSample)
                        tank.setInfiniteAmount (0.0f);
                    if (n == reengageSample)
                        tank.setInfiniteAmount (1.0f);

                    const float in = n < burstEnd ? (random.nextFloat() * 2.0f - 1.0f) * burstAmp : 0.0f;
                    const float rawExt = rho * tank.peekFeedbackSignal();
                    const float out = tank.processSample (in, limiter.processSample (rawExt));

                    if (! std::isfinite (out))
                    {
                        ++run.numNonFinite;
                        run.out.push_back (0.0f);
                        continue;
                    }

                    run.out.push_back (out);

                    if (n >= limiterFrom)
                    {
                        ++lateTotal;
                        if (std::abs (rawExt) > 0.8f)
                            ++lateOver;
                    }
                }

                run.limiterFraction = (double) lateOver / (double) juce::jmax (1LL, lateTotal);
                return run;
            };

            auto rmsOf = [] (const std::vector<float>& v, double from, double to)
            {
                const size_t a = (size_t) (from * holdSampleRate), b = juce::jmin (v.size(), (size_t) (to * holdSampleRate));
                double sum = 0.0;
                for (size_t i = a; i < b; ++i)
                    sum += (double) v[i] * (double) v[i];
                return std::sqrt (sum / (double) juce::jmax ((size_t) 1, b - a));
            };

            auto toDb = [] (double rms) { return 20.0 * std::log10 (juce::jmax (1.0e-30, rms)); };

            // Shared HOLD assertions. tolDb is the +-window around L0 for the
            // 10-15, 30-35 and 55-60 s RMS; no 1 s RMS window from 3 s on may
            // exceed L0 + 3 dB.
            auto checkHold = [this, &rmsOf, &toDb] (const juce::String& label, const HoldRun& run, double tolDb)
            {
                const double l0 = toDb (rmsOf (run.out, 2.3, 3.3));
                const double d10 = toDb (rmsOf (run.out, 10.0, 15.0)) - l0;
                const double d30 = toDb (rmsOf (run.out, 30.0, 35.0)) - l0;
                const double d55 = toDb (rmsOf (run.out, 55.0, 60.0)) - l0;
                double maxWindow = -1.0e9;
                for (int s = 3; s + 1 <= 61; ++s)
                    maxWindow = juce::jmax (maxWindow, toDb (rmsOf (run.out, (double) s, (double) s + 1.0)) - l0);

                // The burst itself (input playing, before the latch, regulator
                // inactive) is the pre-existing rider behaviour and is only
                // pinned at 2.2; the 2.0 hold bound applies from 2.3 s on.
                float burstPeak = 0.0f, peak = 0.0f;
                for (size_t i = 0; i < run.out.size(); ++i)
                {
                    const float a = std::abs (run.out[i]);
                    if (i < (size_t) (2.3 * holdSampleRate))
                        burstPeak = juce::jmax (burstPeak, a);
                    else
                        peak = juce::jmax (peak, a);
                }

                logMessage ("MEASURE tank hold " + label + ": L0(2.3-3.3s)=" + juce::String (l0, 2) + " dB, vs L0: 10-15s="
                            + juce::String (d10, 2) + " 30-35s=" + juce::String (d30, 2) + " 55-60s=" + juce::String (d55, 2)
                            + " dB, max 1 s window=" + juce::String (maxWindow, 2) + " dB, peak after 2.3 s=" + juce::String (peak, 4)
                            + ", burst peak=" + juce::String (burstPeak, 4)
                            + ", limiterFrac(last20s)=" + juce::String (run.limiterFraction * 100.0, 3) + "%");

                expectEquals (run.numNonFinite, 0, label + ": non-finite output");
                expect (peak <= 2.0f, label + ": peak after the latch exceeded 2.0: " + juce::String (peak, 4));
                expect (burstPeak <= 2.2f, label + ": burst peak exceeded 2.2: " + juce::String (burstPeak, 4));
                expect (l0 > -60.0, label + ": tail already near-silent at 2.3-3.3 s (" + juce::String (l0, 2) + " dB)");
                expect (std::abs (d10) <= tolDb, label + ": 10-15 s RMS off L0 by " + juce::String (d10, 2) + " dB (bound +-" + juce::String (tolDb, 1) + ")");
                expect (std::abs (d30) <= tolDb, label + ": 30-35 s RMS off L0 by " + juce::String (d30, 2) + " dB (bound +-" + juce::String (tolDb, 1) + ")");
                expect (std::abs (d55) <= tolDb, label + ": 55-60 s RMS off L0 by " + juce::String (d55, 2) + " dB (bound +-" + juce::String (tolDb, 1) + ")");
                expect (maxWindow <= 3.0, label + ": a 1 s RMS window exceeded L0 + 3 dB (" + juce::String (maxWindow, 2) + " dB)");
                expect (run.limiterFraction < 0.01, label + ": SafetyLimiter engaged on " + juce::String (run.limiterFraction * 100.0, 3)
                                                        + "% of the last 20 s (bound 1%)");
            };

            struct WorstCase { float maxWeight; float rho; float burstAmp; };
            const WorstCase cases[] = {
                { 0.55f, 1.0f, 0.05f }, { 0.55f, 0.7f, 0.05f }, { 0.707f, 1.0f, 0.05f }, { 0.707f, 0.7f, 0.05f },
                { 0.55f, 1.0f, 0.3f },  { 0.55f, 0.7f, 0.3f },  { 0.707f, 0.7f, 0.3f },
            };

            for (const auto& wc : cases)
            {
                const auto label = "weight " + juce::String (wc.maxWeight, 3) + ", rho " + juce::String (wc.rho, 1)
                                   + ", burst " + juce::String (wc.burstAmp, 2);
                beginTest ("Infinite holds its level, coherent external feedback (" + label + "): within +-2 dB of L0, no swell, limiter rarely engaged");
                checkHold (label, runHold (wc.maxWeight, wc.rho, wc.burstAmp, 0.0f, 62.0, -1.0, -1.0), 2.0);
            }

            beginTest ("Infinite release mid-hold: the tail decays with no click (no sample step above the held level's own)");
            {
                const auto run = runHold (0.55f, 1.0f, 0.05f, 0.0f, 20.0, 10.0, -1.0);
                auto maxStep = [&run] (double from, double to)
                {
                    float m = 0.0f;
                    for (size_t i = (size_t) (from * holdSampleRate); i < (size_t) (to * holdSampleRate); ++i)
                        m = juce::jmax (m, std::abs (run.out[i] - run.out[i - 1]));
                    return m;
                };

                const float heldStep = maxStep (8.0, 10.0);
                const float releaseStep = maxStep (10.0, 12.0);
                const double heldDb = toDb (rmsOf (run.out, 8.0, 10.0));
                const double decayedDb = toDb (rmsOf (run.out, 18.0, 20.0));

                logMessage ("MEASURE tank release: max step held (8-10 s)=" + juce::String (heldStep, 5) + ", during release (10-12 s)="
                            + juce::String (releaseStep, 5) + "; RMS held=" + juce::String (heldDb, 2) + " dB, 18-20 s="
                            + juce::String (decayedDb, 2) + " dB");
                expectEquals (run.numNonFinite, 0, "Non-finite output");
                expect (releaseStep <= heldStep * 1.25f, "Release produced a click: max step " + juce::String (releaseStep, 5)
                                                             + " vs held " + juce::String (heldStep, 5));
                expect (decayedDb < heldDb - 6.0, "Tail did not decay after release (" + juce::String (decayedDb - heldDb, 2) + " dB)");
            }

            beginTest ("Infinite re-engage captures a NEW target: after a release and decay the tail holds the lower level, not the old one");
            {
                const auto run = runHold (0.55f, 1.0f, 0.05f, 0.0f, 40.0, 5.0, 9.0);
                const double l0 = toDb (rmsOf (run.out, 2.3, 3.3));
                const double l1 = toDb (rmsOf (run.out, 8.8, 9.0)); // the level at the moment of re-engage
                const double l2 = toDb (rmsOf (run.out, 20.0, 25.0));
                const double l3 = toDb (rmsOf (run.out, 30.0, 35.0));

                logMessage ("MEASURE tank re-engage: L0=" + juce::String (l0, 2) + " dB, at re-engage (8.8-9.0 s)=" + juce::String (l1, 2)
                            + " dB, 20-25 s=" + juce::String (l2, 2) + " dB, 30-35 s=" + juce::String (l3, 2) + " dB");
                expectEquals (run.numNonFinite, 0, "Non-finite output");
                expect (l1 < l0 - 3.0, "Tail did not decay between release and re-engage (" + juce::String (l1 - l0, 2) + " dB)");
                expect (std::abs (l3 - l1) <= 2.0, "Re-engaged tail is not at the level captured at re-engage (" + juce::String (l3 - l1, 2) + " dB)");
                expect (std::abs (l3 - l2) <= 1.0, "Re-engaged tail is not holding (" + juce::String (l3 - l2, 2) + " dB from 20-25 s to 30-35 s)");
            }

            beginTest ("Infinite + Freeze (1.0): stays finite and bounded, boost off");
            {
                const auto run = runHold (0.55f, 1.0f, 0.05f, 1.0f, 62.0, -1.0, -1.0);
                float peak = 0.0f;
                for (float v : run.out)
                    peak = juce::jmax (peak, std::abs (v));
                logMessage ("MEASURE tank Infinite+Freeze: peak=" + juce::String (peak, 4) + ", RMS 55-60 s="
                            + juce::String (toDb (rmsOf (run.out, 55.0, 60.0)), 2) + " dB");
                expectEquals (run.numNonFinite, 0, "Non-finite output");
                expect (peak <= 2.0f, "Peak exceeded 2.0: " + juce::String (peak, 4));
            }

            beginTest ("Infinite from dead silence: output stays exactly 0 (no boost of nothing)");
            {
                const auto run = runHold (0.55f, 1.0f, 0.0f, 0.0f, 30.0, -1.0, -1.0);
                size_t nonZero = 0;
                for (float v : run.out)
                    if (v != 0.0f)
                        ++nonZero;
                expectEquals ((int) nonZero, 0, "Dead-silent start produced non-zero output samples");
                expectEquals (run.numNonFinite, 0, "Non-finite output");
            }
        }
    }

    void runTest() override
    {
        beginTest ("Sustained moderate-amplitude noise stays finite and bounded for several seconds");
        {
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            // ~4.6s at 44.1kHz/512 samples per block -- comfortably past the
            // ~2s the human reported before the blowup/crash.
            constexpr int numBlocks = 400;

            DattorroTank tank;
            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
            tank.prepare (spec);
            tank.reset();

            juce::AudioBuffer<float> buffer (numChannels, blockSize);

            // Fixed-seed pseudo-random noise, not real randomness, so the
            // test is deterministic. Scaled to a moderate live-mic-ish
            // amplitude (+-0.3), continuous across every block/sample --
            // this is the key difference from the impulse tests: the tank
            // never gets a chance to settle before the next sample arrives.
            juce::Random random (12345);

            float maxPeak = 0.0f;

            for (int b = 0; b < numBlocks; ++b)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getWritePointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                        data[i] = random.nextFloat() * 0.6f - 0.3f; // uniform in [-0.3, 0.3]
                }

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getReadPointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        expect (std::isfinite (data[i]), "Sample is not finite (NaN/Inf) at block "
                                                              + juce::String (b) + ", sample " + juce::String (i));
                        maxPeak = juce::jmax (maxPeak, std::abs (data[i]));
                    }
                }

                expect (maxPeak <= 10.0f, "Output exceeded safety bound of 10.0 at block " + juce::String (b)
                                               + " (peak so far: " + juce::String (maxPeak) + ")");
            }
        }

        beginTest ("Sustained noise with occasional near-full-scale transients stays finite and bounded");
        {
            // Real mic input isn't a clean, uniformly-bounded signal -- pops
            // and transients can spike well above the "moderate" RMS level.
            // If the previous test passes clean but this one blows up, the
            // bug is amplitude-dependent.
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr int numBlocks = 400; // ~4.6s

            DattorroTank tank;
            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
            tank.prepare (spec);
            tank.reset();

            juce::AudioBuffer<float> buffer (numChannels, blockSize);
            juce::Random random (67890);

            float maxPeak = 0.0f;
            int sampleCounter = 0;

            for (int b = 0; b < numBlocks; ++b)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getWritePointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        float sample = random.nextFloat() * 0.6f - 0.3f;

                        // Every ~1000 samples, inject a near-full-scale
                        // transient spike (deterministic cadence, fixed seed).
                        if ((sampleCounter % 1000) == 0)
                            sample = (random.nextBool() ? 1.0f : -1.0f) * 0.95f;

                        data[i] = sample;
                        ++sampleCounter;
                    }
                }

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getReadPointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        expect (std::isfinite (data[i]), "Sample is not finite (NaN/Inf) at block "
                                                              + juce::String (b) + ", sample " + juce::String (i));
                        maxPeak = juce::jmax (maxPeak, std::abs (data[i]));
                    }
                }

                expect (maxPeak <= 10.0f, "Output exceeded safety bound of 10.0 at block " + juce::String (b)
                                               + " (peak so far: " + juce::String (maxPeak) + ")");
            }
        }

        beginTest ("Impulse response has energy spread across several early time regions, not one sparse repeat");
        {
            // Reproduces the human-reported "sounds like a delay with one
            // repetition" complaint and confirms the multi-tap output fix
            // (branchOutputTaps()/peekTap() in DattorroTank.cpp): the old
            // single-tap design's only arrival inside the first ~200ms was
            // silence followed by one impulse near the diffuser + branch-A
            // full-chain time (~388ms, i.e. nothing at all within 200ms).
            //
            // NB: this deliberately measures occupied time *buckets*, not
            // debounced threshold-crossing "edges". A first attempt at this
            // test counted rising edges above the threshold, gated by a
            // minimum silent gap -- but the fixed tank's tail turns out to
            // ring continuously (bursts every ~1-2ms) once the first tap
            // arrives, with no gap ever long enough to separate "arrivals".
            // That continuous ringing *is* the desired dense-tail behaviour,
            // so an edge counter that requires silence in between actually
            // penalises the fix for working. Bucketing time into windows and
            // counting how many windows have any energy above threshold
            // captures the intended property directly: a sparse single
            // repeat lights up one narrow region near ~388ms (zero buckets
            // inside a 200ms window), while a dense tail lights up many
            // buckets spread across the window.
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;

            constexpr int windowMs = 200;
            constexpr int windowSamples = (int) (sampleRate * windowMs / 1000.0);
            constexpr int numBlocks = (windowSamples / blockSize) + 2; // comfortably cover the window

            constexpr int numBuckets = 8; // 25ms buckets across the 200ms window
            constexpr int bucketSamples = windowSamples / numBuckets;

            DattorroTank tank;
            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
            tank.prepare (spec);
            tank.reset();

            juce::AudioBuffer<float> buffer (numChannels, blockSize);

            constexpr float arrivalThreshold = 1e-4f;

            std::array<float, (size_t) numBuckets> bucketPeaks {};
            int samplesProcessed = 0;

            for (int b = 0; b < numBlocks && samplesProcessed < windowSamples; ++b)
            {
                buffer.clear();

                if (b == 0)
                {
                    buffer.setSample (0, 0, 1.0f);
                    buffer.setSample (1, 0, 1.0f);
                }

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                auto* data = buffer.getReadPointer (0);

                for (int i = 0; i < blockSize && samplesProcessed < windowSamples; ++i, ++samplesProcessed)
                {
                    expect (std::isfinite (data[i]), "Sample is not finite at sample " + juce::String (samplesProcessed));

                    auto bucketIndex = juce::jlimit (0, numBuckets - 1, samplesProcessed / bucketSamples);
                    bucketPeaks[(size_t) bucketIndex] = juce::jmax (bucketPeaks[(size_t) bucketIndex], std::abs (data[i]));
                }
            }

            int numOccupiedBuckets = 0;

            for (auto peak : bucketPeaks)
                if (peak > arrivalThreshold)
                    ++numOccupiedBuckets;

            expect (numOccupiedBuckets >= 3, "Expected energy spread across at least 3 of the " + juce::String (numBuckets)
                                                  + " 25ms buckets in the first " + juce::String (windowMs)
                                                  + "ms, found " + juce::String (numOccupiedBuckets));
        }

        beginTest ("Freeze (near-unity decayGain) stays finite and bounded over several minutes of sustained input");
        {
            // Phase 9 (see docs/shimmer-reverb-implementation-plan.md): every
            // test above this one only ever exercised decayGain < 1.0
            // strictly (max APVTS value 0.85) -- Freeze's mechanism pins the
            // tank's effective decay near unity (frozenDecayGain = 0.999f,
            // see DattorroTank.h) via setFreezeAmount(1.0f), a genuinely new
            // stability case the plan's own pitfall note calls out
            // explicitly, not an assumption that Phase 4's existing coverage
            // already applies. Run long (several minutes, not seconds) since
            // a near-unity feedback loop's own growth/decay behavior can take
            // much longer than a <1.0 loop's to reveal itself.
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr double durationSeconds = 180.0; // 3 minutes
            constexpr int numBlocks = (int) (durationSeconds * sampleRate / blockSize);

            DattorroTank tank;
            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
            tank.prepare (spec);
            tank.reset();
            tank.setFreezeAmount (1.0f);

            juce::AudioBuffer<float> buffer (numChannels, blockSize);
            juce::Random random (24681357);

            float maxPeak = 0.0f;

            for (int b = 0; b < numBlocks; ++b)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getWritePointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                        data[i] = random.nextFloat() * 0.6f - 0.3f; // uniform in [-0.3, 0.3]
                }

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getReadPointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        expect (std::isfinite (data[i]), "Sample is not finite (NaN/Inf) at block "
                                                              + juce::String (b) + ", sample " + juce::String (i)
                                                              + " (Freeze engaged, effectiveDecayGain=0.999f)");
                        maxPeak = juce::jmax (maxPeak, std::abs (data[i]));
                    }
                }

                expect (maxPeak <= 10.0f, "Frozen output exceeded safety bound of 10.0 at block " + juce::String (b)
                                               + " (peak so far: " + juce::String (maxPeak) + ")");
            }
        }

        beginTest ("High setMaxShimmerBlendWeight() (near unclamped ceiling) stays finite and bounded at both partial and full Freeze");
        {
            // "Shimmer Sustain" task (see Source/DSP/DattorroTank.h's comment
            // above maxShimmerBlendWeight): this constant just became a
            // runtime-adjustable, UNCLAMPED (same convention as
            // setDecaySeconds()/setDamping()/setShimmerAmountGain()/
            // setFreezeAmount()) instance member via setMaxShimmerBlendWeight().
            // The header's own safety argument is that shimmerWeight+plainWeight
            // == 1.0 exactly for ANY value in [0, 1], so the combined feedback
            // gain reaching the tank stays bounded by decayGain alone --
            // proven safe at decayGain <= 0.85 (Phase 4) -- regardless of
            // maxShimmerBlendWeight. This test verifies that argument
            // empirically rather than trusting the algebra alone, at a value
            // (0.99f) near the new setter's unclamped ceiling, driven at BOTH
            // a partial freeze amount and full freeze -- same duration (3
            // minutes) and same safety bound (10.0) as the freeze-boundedness
            // test directly above, since effectiveMaxShimmerBlendWeight's
            // formula collapses to exactly frozenMaxShimmerBlendWeight at
            // freezeAmount==1.0 (the new dial's value cancels out
            // algebraically) but linearly interpolates toward it at
            // intermediate freezeAmount -- the partial-freeze case is the one
            // the algebra alone doesn't fully settle.
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr double durationSeconds = 180.0; // 3 minutes, same as the freeze-boundedness test above
            constexpr int numBlocks = (int) (durationSeconds * sampleRate / blockSize);
            constexpr float highMaxShimmerBlendWeight = 0.99f;

            auto runBoundednessCheck = [&] (float freezeAmountToUse, juce::int64 randomSeed) -> float
            {
                DattorroTank tank;
                juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
                tank.prepare (spec);
                tank.reset();
                tank.setMaxShimmerBlendWeight (highMaxShimmerBlendWeight);
                tank.setFreezeAmount (freezeAmountToUse);

                juce::AudioBuffer<float> buffer (numChannels, blockSize);
                juce::Random random (randomSeed);

                float maxPeak = 0.0f;

                for (int b = 0; b < numBlocks; ++b)
                {
                    for (int ch = 0; ch < numChannels; ++ch)
                    {
                        auto* data = buffer.getWritePointer (ch);
                        for (int i = 0; i < blockSize; ++i)
                            data[i] = random.nextFloat() * 0.6f - 0.3f; // uniform in [-0.3, 0.3]
                    }

                    juce::dsp::AudioBlock<float> block (buffer);
                    tank.process (block);

                    for (int ch = 0; ch < numChannels; ++ch)
                    {
                        auto* data = buffer.getReadPointer (ch);
                        for (int i = 0; i < blockSize; ++i)
                        {
                            expect (std::isfinite (data[i]), "Sample is not finite (NaN/Inf) at block "
                                                                  + juce::String (b) + ", sample " + juce::String (i)
                                                                  + " (maxShimmerBlendWeight=" + juce::String (highMaxShimmerBlendWeight)
                                                                  + ", freezeAmount=" + juce::String (freezeAmountToUse) + ")");
                            maxPeak = juce::jmax (maxPeak, std::abs (data[i]));
                        }
                    }

                    expect (maxPeak <= 10.0f, "Output exceeded safety bound of 10.0 at block " + juce::String (b)
                                                   + " (maxShimmerBlendWeight=" + juce::String (highMaxShimmerBlendWeight)
                                                   + ", freezeAmount=" + juce::String (freezeAmountToUse)
                                                   + ", peak so far: " + juce::String (maxPeak) + ")");
                }

                return maxPeak;
            };

            const float partialFreezePeak = runBoundednessCheck (0.5f, 13579246);
            const float fullFreezePeak    = runBoundednessCheck (1.0f, 97531864);

            logMessage ("setMaxShimmerBlendWeight(" + juce::String (highMaxShimmerBlendWeight) + "): "
                            + "partial freeze (0.5) measured peak=" + juce::String (partialFreezePeak)
                            + ", full freeze (1.0) measured peak=" + juce::String (fullFreezePeak));
        }

        //==============================================================================
        // Shimmer cascade slice 1 (2026-10-24, docs/shimmer-character-research.md
        // section 7.1 item 1): setShimmerBlendLaw(). The external feed is the
        // tank's own feedbackFromB delayed by externalDelaySamples (100 ms)
        // through a plain circular buffer -- a stand-in for the engine's
        // shifter path (its grain pool lags ~80 ms) that is broadband and,
        // on a noise tail, nearly uncorrelated with the undelayed copy, like
        // a +12 st shift. Noise burst for burstSeconds, then silence.
        // freezeFromSample (if >= 0) steps setFreezeAmount (1.0f) there.
        auto runBlendLawScenario = [] (float equalPowerAmount, bool setLaw, double seconds, int freezeFromSample) -> std::vector<float>
        {
            constexpr double sampleRate = 44100.0;
            constexpr int externalDelaySamples = 4410;
            constexpr double burstSeconds = 1.0;

            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.reset();
            tank.setMaxShimmerBlendWeight (0.5f);
            if (setLaw)
                tank.setShimmerBlendLaw (equalPowerAmount);

            std::vector<float> delay ((size_t) externalDelaySamples, 0.0f);
            size_t delayIndex = 0;
            juce::Random random (27182818);

            const int numSamples = (int) (seconds * sampleRate);
            const int burstSamples = (int) (burstSeconds * sampleRate);
            std::vector<float> out ((size_t) numSamples, 0.0f);

            for (int n = 0; n < numSamples; ++n)
            {
                if (n == freezeFromSample)
                    tank.setFreezeAmount (1.0f);

                const float input = n < burstSamples ? random.nextFloat() * 0.6f - 0.3f : 0.0f;
                const float external = delay[delayIndex];
                out[(size_t) n] = tank.processSample (input, external);
                delay[delayIndex] = tank.peekFeedbackSignal();
                delayIndex = (delayIndex + 1) % delay.size();
            }

            return out;
        };

        auto rmsDbOver = [] (const std::vector<float>& x, double fromSeconds, double toSeconds) -> double
        {
            const size_t from = (size_t) (fromSeconds * 44100.0), to = juce::jmin (x.size(), (size_t) (toSeconds * 44100.0));
            double sum = 0.0;
            for (size_t i = from; i < to; ++i)
                sum += (double) x[i] * (double) x[i];
            return 10.0 * std::log10 (juce::jmax (1.0e-30, sum / (double) juce::jmax ((size_t) 1, to - from)));
        };

        beginTest ("setShimmerBlendLaw (0.0f) is bit-identical to an untouched tank (linear law), with a live external feed, before and after Freeze");
        {
            const int freezeFrom = (int) (3.0 * 44100.0);
            const auto untouched = runBlendLawScenario (0.0f, false, 6.0, freezeFrom);
            const auto explicitLinear = runBlendLawScenario (0.0f, true, 6.0, freezeFrom);
            expect (untouched == explicitLinear, "setShimmerBlendLaw (0.0f) changed the output -- the linear law must be the old arithmetic exactly");
        }

        beginTest ("At Freeze 1 the equal-power law is inert: setShimmerBlendLaw (1.0f) is bit-identical to the linear law");
        {
            // The (1 - freezeAmount) factor in processSample(): when frozen the
            // engine feeds an UNSHIFTED copy, correlated with feedbackFromB,
            // and equal-power weights on correlated feeds sum above unity. So
            // a fully frozen tank must not use them at all.
            const auto linear = runBlendLawScenario (0.0f, true, 4.0, 0);
            const auto equalPower = runBlendLawScenario (1.0f, true, 4.0, 0);
            expect (linear == equalPower, "setShimmerBlendLaw (1.0f) changed the fully frozen output -- Freeze must force the linear law");
        }

        beginTest ("Equal-power law keeps more loop energy than the linear law when the external feed is uncorrelated");
        {
            // shimmerWeight 0.5 (Amount 1, cap 0.5): linear keeps 0.5^2 +
            // 0.5^2 = 0.5 of the cross-feed energy per pass, equal-power
            // 0.75 + 0.25 = 1.0, so the equal-power tail must be clearly
            // louder a few seconds after the burst. Bounded too.
            const auto linear = runBlendLawScenario (0.0f, true, 6.0, -1);
            const auto equalPower = runBlendLawScenario (1.0f, true, 6.0, -1);
            const double linearDb = rmsDbOver (linear, 3.0, 4.0);
            const double equalPowerDb = rmsDbOver (equalPower, 3.0, 4.0);

            float peak = 0.0f;
            for (float v : equalPower)
            {
                expect (std::isfinite (v), "Non-finite sample with the equal-power law");
                peak = juce::jmax (peak, std::abs (v));
            }

            logMessage ("Blend law, delayed-feedback tank, RMS 3-4 s: linear " + juce::String (linearDb, 2) + " dB, equal-power "
                            + juce::String (equalPowerDb, 2) + " dB (gap " + juce::String (equalPowerDb - linearDb, 2)
                            + " dB), equal-power peak " + juce::String (peak, 4));
            expect (equalPowerDb > linearDb + 3.0, "Equal-power tail is not clearly longer than the linear one: linear "
                                                       + juce::String (linearDb, 2) + " dB, equal-power " + juce::String (equalPowerDb, 2) + " dB");
            expect (peak <= 10.0f, "Equal-power law exceeded the 10.0 bound: " + juce::String (peak, 4));
        }

        beginTest ("Freeze sustains a captured tail indefinitely, unlike normal (non-frozen) processing which decays to silence");
        {
            // Phase 9: a short burst, then silence, run in parallel through
            // two tanks -- one plain (default decayGain=0.7f), one frozen
            // (setFreezeAmount(1.0f), effectiveDecayGain=0.999f) -- proves
            // Freeze actually changes behavior (the tail keeps sustaining)
            // rather than just failing to blow up. Both tanks receive
            // bit-identical input, so any difference in the silence-phase
            // tail is attributable to the freeze mechanism alone.
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;

            constexpr double burstSeconds = 2.0;
            constexpr double silenceSeconds = 15.0;
            constexpr int burstBlocks = (int) (burstSeconds * sampleRate / blockSize);
            constexpr int silenceBlocks = (int) (silenceSeconds * sampleRate / blockSize);

            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };

            // DattorroTank's own class default (shimmerAmountGain = 1.0f,
            // see setShimmerAmountGain()'s comment) would otherwise claim
            // maxShimmerBlendWeight's share (0.85) of the recirculation
            // budget for an externalFeedback that's always 0.0 here (both
            // tanks are driven through the single-arg processSample()/
            // process() convenience overload) -- explicitly zeroing it makes
            // BOTH tanks' comparison isolate decayGain/effectiveDecayGain
            // alone, matching ShimmerReverbEngineTests' identical fix for
            // its own bare-tank comparison test.
            DattorroTank plainTank;
            plainTank.prepare (spec);
            plainTank.reset();
            plainTank.setShimmerAmountGain (0.0f);

            DattorroTank frozenTank;
            frozenTank.prepare (spec);
            frozenTank.reset();
            frozenTank.setShimmerAmountGain (0.0f);
            frozenTank.setFreezeAmount (1.0f);

            juce::AudioBuffer<float> plainBuffer (numChannels, blockSize);
            juce::AudioBuffer<float> frozenBuffer (numChannels, blockSize);
            juce::Random random (975300);

            for (int b = 0; b < burstBlocks; ++b)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* plainData = plainBuffer.getWritePointer (ch);
                    auto* frozenData = frozenBuffer.getWritePointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        float sample = random.nextFloat() * 0.6f - 0.3f;
                        plainData[i] = sample;
                        frozenData[i] = sample;
                    }
                }

                juce::dsp::AudioBlock<float> plainBlock (plainBuffer);
                juce::dsp::AudioBlock<float> frozenBlock (frozenBuffer);
                plainTank.process (plainBlock);
                frozenTank.process (frozenBlock);
            }

            float plainLastSecondPeak = 0.0f;
            float frozenLastSecondPeak = 0.0f;
            constexpr int lastSecondBlocks = (int) (sampleRate / blockSize);

            for (int b = 0; b < silenceBlocks; ++b)
            {
                plainBuffer.clear();
                frozenBuffer.clear();

                juce::dsp::AudioBlock<float> plainBlock (plainBuffer);
                juce::dsp::AudioBlock<float> frozenBlock (frozenBuffer);
                plainTank.process (plainBlock);
                frozenTank.process (frozenBlock);

                if (b >= silenceBlocks - lastSecondBlocks)
                {
                    auto* plainData = plainBuffer.getReadPointer (0);
                    auto* frozenData = frozenBuffer.getReadPointer (0);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        plainLastSecondPeak = juce::jmax (plainLastSecondPeak, std::abs (plainData[i]));
                        frozenLastSecondPeak = juce::jmax (frozenLastSecondPeak, std::abs (frozenData[i]));
                    }
                }
            }

            expect (std::isfinite (plainLastSecondPeak) && std::isfinite (frozenLastSecondPeak),
                    "Non-finite peak measured (plain: " + juce::String (plainLastSecondPeak)
                        + ", frozen: " + juce::String (frozenLastSecondPeak) + ")");

            // decayGain=0.7f's own several-hundred-ms round trip (see
            // DattorroTank.h's branchA/B delay-length constants) means 15s of
            // silence is comfortably past its decay-to-near-silence point --
            // same 1e-3 order-of-magnitude margin ShimmerReverbEngineTests
            // uses for its own decay-to-silence assertion.
            expect (plainLastSecondPeak < 1e-3f, "Plain (non-frozen) tank did not decay to near-silence after "
                                                      + juce::String (silenceSeconds) + "s of silence (peak: "
                                                      + juce::String (plainLastSecondPeak) + ")");

            // effectiveDecayGain=0.999f loses only ~0.1% amplitude per
            // recirculation pass -- over the same 15s window the frozen tail
            // should remain orders of magnitude louder than the plain tank's
            // near-silence floor, demonstrating Freeze actually sustains the
            // captured tail rather than merely failing to blow up.
            expect (frozenLastSecondPeak > 1e-2f, "Frozen tank decayed too much after " + juce::String (silenceSeconds)
                                                       + "s of silence (peak: " + juce::String (frozenLastSecondPeak)
                                                       + ") -- Freeze should sustain the tail, not let it fade like "
                                                         "normal processing");
        }

        beginTest ("DIAGNOSTIC: Damping's APVTS range (0..0.05) produces almost no audible spectral difference");
        {
            // Investigating a by-ear complaint (2026-08-22): "the damping dial
            // seems to not provide any noticeable difference in sound." Checked
            // the math before touching anything (per this project's "verify
            // audible-quality claims against actual runtime values" discipline):
            // the one-pole leaky integrator's actual cutoff frequency from a
            // coefficient a is fc = -(sampleRate / 2*pi) * ln(a) (this is the
            // exact relationship defaultDampingCoefficient's own header comment
            // uses to derive "an 8000Hz cutoff corresponds to a~=0.32"). At
            // a=0.05 (Parameters.cpp's current MAXIMUM), fc ~= 21kHz; at
            // a=0.0005 (the default, and this range's practical minimum), fc is
            // WAY above Nyquist (~53kHz) -- meaning the entire 0..0.05 slider
            // only ever sweeps cutoff from "no filtering at all" to "still only
            // rolling off content above 21kHz," nowhere near the documented
            // ~8kHz ("a~=0.32") reference point where damping actually becomes
            // audible as a "duller wash." Measured directly here instead of
            // trusting the hand math alone: drives the same DattorroTank with
            // identical noise input at several coefficients and compares a
            // simple high-frequency-energy proxy (RMS of the consecutive-sample
            // difference, which emphasizes high-frequency content the way a
            // differentiator/crude highpass would) relative to the raw tail's
            // own RMS -- a real spectral-tilt measurement, not just a level
            // check.
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr int burstBlocks = (int) (2.0 * sampleRate / blockSize);
            constexpr int tailBlocks = (int) (1.0 * sampleRate / blockSize);

            // Returns the ratio of high-frequency-proxy RMS to total RMS over
            // one second of tail, right after a 2-second noise burst -- higher
            // means brighter/less damped.
            auto measureBrightness = [&] (float damping) -> float
            {
                DattorroTank tank;
                juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
                tank.prepare (spec);
                tank.reset();
                tank.setDamping (damping);

                juce::AudioBuffer<float> buffer (numChannels, blockSize);
                juce::Random random (13571113); // same seed for every damping value -- fair comparison

                for (int b = 0; b < burstBlocks; ++b)
                {
                    for (int ch = 0; ch < numChannels; ++ch)
                    {
                        auto* data = buffer.getWritePointer (ch);
                        for (int i = 0; i < blockSize; ++i)
                            data[i] = random.nextFloat() * 0.6f - 0.3f;
                    }

                    juce::dsp::AudioBlock<float> block (buffer);
                    tank.process (block);
                }

                double totalSumSquares = 0.0;
                double diffSumSquares = 0.0;
                float previousSample = 0.0f;

                for (int b = 0; b < tailBlocks; ++b)
                {
                    for (int ch = 0; ch < numChannels; ++ch)
                    {
                        auto* data = buffer.getWritePointer (ch);
                        for (int i = 0; i < blockSize; ++i)
                            data[i] = random.nextFloat() * 0.6f - 0.3f;
                    }

                    juce::dsp::AudioBlock<float> block (buffer);
                    tank.process (block);

                    auto* data = buffer.getReadPointer (0);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        totalSumSquares += (double) data[i] * (double) data[i];
                        float diff = data[i] - previousSample;
                        diffSumSquares += (double) diff * (double) diff;
                        previousSample = data[i];
                    }
                }

                const float totalRms = (float) std::sqrt (totalSumSquares / (double) (tailBlocks * blockSize));
                const float diffRms  = (float) std::sqrt (diffSumSquares / (double) (tailBlocks * blockSize));

                return totalRms > 1.0e-9f ? diffRms / totalRms : 0.0f;
            };

            const float brightnessAtDefault  = measureBrightness (0.0005f); // current default
            const float brightnessAtRangeMax = measureBrightness (0.05f);   // current APVTS maximum
            const float brightnessAtDocumentedDull = measureBrightness (0.32f); // documented "sounds dull" reference

            expect (std::isfinite (brightnessAtDefault) && std::isfinite (brightnessAtRangeMax)
                        && std::isfinite (brightnessAtDocumentedDull), "Non-finite brightness measurement");

            logMessage ("Damping brightness proxy (higher = brighter/less damped): default(0.0005)="
                            + juce::String (brightnessAtDefault, 6) + ", current APVTS max(0.05)="
                            + juce::String (brightnessAtRangeMax, 6) + ", documented-dull reference(0.32)="
                            + juce::String (brightnessAtDocumentedDull, 6));

            // The whole point of this diagnostic: confirm the current range's
            // min-to-max swing is a small fraction of the swing between the
            // default and the documented-dull reference -- i.e. the dial's
            // usable range barely moves the needle compared to what "damping
            // audibly working" actually looks like.
            const float currentRangeSwing = std::abs (brightnessAtDefault - brightnessAtRangeMax);
            const float fullUsefulSwing   = std::abs (brightnessAtDefault - brightnessAtDocumentedDull);

            logMessage ("Current APVTS range covers " + juce::String (fullUsefulSwing > 1.0e-9f
                            ? (currentRangeSwing / fullUsefulSwing) * 100.0f : 0.0f, 1)
                            + "% of the brightness swing between the default and the documented-dull reference");
        }

        //==============================================================================
        // Infinite mode (see docs/shimmer-reverb-implementation-plan.md's
        // "Infinite mode" section and DattorroTank::setInfiniteAmount()):
        // unlike Freeze, Infinite keeps feeding fresh input into a tank that
        // never decays, so new material layers on top of the sustained tail.
        // T2-T4 below zero shimmerAmountGain on purpose: the single-arg
        // processSample() overload always passes externalFeedback=0.0f, so
        // the class default (shimmerAmountGain=1.0f, i.e. shimmerWeight=0.85)
        // would leave only a 0.15 plainWeight share of the loop recirculating
        // -- a tail that dies within a second no matter what Infinite does.
        // Zeroing it gives plainWeight=1.0, the exact "bare tank, unity decay,
        // no limiter" configuration the header documents as unstable without
        // Infinite's modulation + level controller, i.e. the worst case.

        beginTest ("Infinite OFF is bit-identical: an untouched tank matches an explicit setInfiniteAmount(0.0f) sample-for-sample");
        {
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr int numBlocks = (int) (10.0 * sampleRate / blockSize); // 10s

            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };

            DattorroTank untouchedTank;
            untouchedTank.prepare (spec);
            untouchedTank.reset();

            DattorroTank explicitOffTank;
            explicitOffTank.prepare (spec);
            explicitOffTank.reset();
            explicitOffTank.setInfiniteAmount (0.0f);

            juce::AudioBuffer<float> untouchedBuffer (numChannels, blockSize);
            juce::AudioBuffer<float> explicitOffBuffer (numChannels, blockSize);
            juce::Random random (31415926);

            int numMismatches = 0;

            for (int b = 0; b < numBlocks; ++b)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* a = untouchedBuffer.getWritePointer (ch);
                    auto* e = explicitOffBuffer.getWritePointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        const float sample = random.nextFloat() * 0.6f - 0.3f; // uniform in [-0.3, 0.3]
                        a[i] = sample;
                        e[i] = sample;
                    }
                }

                juce::dsp::AudioBlock<float> untouchedBlock (untouchedBuffer);
                juce::dsp::AudioBlock<float> explicitOffBlock (explicitOffBuffer);
                untouchedTank.process (untouchedBlock);
                explicitOffTank.process (explicitOffBlock);

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* a = untouchedBuffer.getReadPointer (ch);
                    auto* e = explicitOffBuffer.getReadPointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                        if (a[i] != e[i])
                            ++numMismatches;
                }
            }

            expectEquals (numMismatches, 0, "setInfiniteAmount(0.0f) changed the output -- Infinite OFF must be bit-identical");
        }

        beginTest ("Infinite: continuous fresh input stays finite and bounded (peak <= 2.0) over several minutes of sustained input");
        {
            // Deliberately a much tighter bound than the 10.0 every other
            // boundedness test in this file uses: unity decay plus fresh input
            // grows slowly, and a 10.0 bound would let several minutes of that
            // growth hide. 2.0 is what the in-loop level controller has to hold.
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr double durationSeconds = 180.0; // 3 minutes, same as the freeze-boundedness test above
            constexpr int numBlocks = (int) (durationSeconds * sampleRate / blockSize);

            DattorroTank tank;
            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
            tank.prepare (spec);
            tank.reset();
            tank.setShimmerAmountGain (0.0f); // plainWeight = 1.0, see the section comment above
            tank.setInfiniteAmount (1.0f);

            juce::AudioBuffer<float> buffer (numChannels, blockSize);
            juce::Random random (27182818);

            float maxPeak = 0.0f;
            int numNonFinite = 0;
            int firstOverBoundBlock = -1;

            for (int b = 0; b < numBlocks; ++b)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getWritePointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                        data[i] = random.nextFloat() * 0.6f - 0.3f;
                }

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    auto* data = buffer.getReadPointer (ch);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        if (! std::isfinite (data[i]))
                            ++numNonFinite;
                        else
                            maxPeak = juce::jmax (maxPeak, std::abs (data[i]));
                    }
                }

                if (firstOverBoundBlock < 0 && maxPeak > 2.0f)
                    firstOverBoundBlock = b;
            }

            logMessage ("Infinite tank, 180s continuous noise: peak=" + juce::String (maxPeak, 4)
                            + (firstOverBoundBlock >= 0 ? ", first exceeded 2.0 at "
                                   + juce::String (firstOverBoundBlock * blockSize / sampleRate, 1) + "s" : juce::String()));

            expectEquals (numNonFinite, 0, "Infinite tank produced non-finite samples");
            expect (maxPeak <= 2.0f, "Infinite tank exceeded the 2.0 bound (peak: " + juce::String (maxPeak, 4) + ")");
        }

        // Shared by the two tail tests below: fills every channel with the
        // same fixed-seed +-0.3 uniform noise the rest of this file uses.
        auto fillNoise = [] (juce::AudioBuffer<float>& buffer, juce::Random& random)
        {
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                auto* data = buffer.getWritePointer (ch);
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    data[i] = random.nextFloat() * 0.6f - 0.3f;
            }
        };

        beginTest ("Infinite: tail does not decay -- last second of 30s silence is within 1dB of seconds 3-4");
        {
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr int blocksPerSecond = (int) (sampleRate / blockSize);
            constexpr int burstBlocks = 2 * blocksPerSecond;
            constexpr int silenceBlocks = 30 * blocksPerSecond;
            constexpr int totalBlocks = burstBlocks + silenceBlocks;

            DattorroTank tank;
            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
            tank.prepare (spec);
            tank.reset();
            tank.setShimmerAmountGain (0.0f);
            tank.setInfiniteAmount (1.0f);

            juce::AudioBuffer<float> buffer (numChannels, blockSize);
            juce::Random random (16180339);

            double earlySumSquares = 0.0, lateSumSquares = 0.0;
            int earlyCount = 0, lateCount = 0;

            for (int b = 0; b < totalBlocks; ++b)
            {
                if (b < burstBlocks)
                    fillNoise (buffer, random);
                else
                    buffer.clear();

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                const bool inEarlyWindow = b >= 3 * blocksPerSecond && b < 4 * blocksPerSecond;
                const bool inLateWindow  = b >= totalBlocks - blocksPerSecond;

                if (inEarlyWindow || inLateWindow)
                {
                    auto* data = buffer.getReadPointer (0);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        const double sq = (double) data[i] * (double) data[i];
                        if (inEarlyWindow) { earlySumSquares += sq; ++earlyCount; }
                        else               { lateSumSquares += sq;  ++lateCount; }
                    }
                }
            }

            const float earlyRms = (float) std::sqrt (earlySumSquares / (double) earlyCount);
            const float lateRms  = (float) std::sqrt (lateSumSquares / (double) lateCount);
            const float changeDb = (earlyRms > 0.0f && lateRms > 0.0f)
                                       ? 20.0f * std::log10 (lateRms / earlyRms) : -999.0f;

            logMessage ("Infinite tail: RMS seconds 3-4=" + juce::String (earlyRms, 5) + ", last second (31-32)="
                            + juce::String (lateRms, 5) + ", change=" + juce::String (changeDb, 2) + "dB");

            expect (std::isfinite (earlyRms) && std::isfinite (lateRms), "Non-finite RMS");
            expect (earlyRms > 1.0e-3f, "Infinite tail was already near-silent at seconds 3-4 (RMS " + juce::String (earlyRms, 6) + ")");
            // Tightened from +-3 dB to +-1 dB (2026-11-15, hold-level rider): the
            // tail now holds, measured +0.19 dB over 28 s (-0.30 dB before it).
            expect (std::abs (changeDb) <= 1.0f, "Infinite tail drifted by " + juce::String (changeDb, 2)
                                                     + "dB over 28s (bound: +-1dB)");
        }

        beginTest ("Infinite: new input layers on top of the sustained tail instead of being muted");
        {
            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            constexpr int numChannels = 2;
            constexpr int blocksPerSecond = (int) (sampleRate / blockSize);

            // 0-2s burst, 2-10s silence (tail sustains), 10-11s second burst,
            // 11-12s silence. Sustained RMS measured 9-10s, "after" RMS 11-12s
            // -- both windows are silence-input, so the only way the second
            // can be louder is if the second burst actually entered the loop.
            constexpr int firstBurstEnd = 2 * blocksPerSecond;
            constexpr int secondBurstStart = 10 * blocksPerSecond;
            constexpr int secondBurstEnd = 11 * blocksPerSecond;
            constexpr int totalBlocks = 12 * blocksPerSecond;

            DattorroTank tank;
            juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, (juce::uint32) numChannels };
            tank.prepare (spec);
            tank.reset();
            tank.setShimmerAmountGain (0.0f);
            tank.setInfiniteAmount (1.0f);

            juce::AudioBuffer<float> buffer (numChannels, blockSize);
            juce::Random random (14142135);

            double beforeSumSquares = 0.0, afterSumSquares = 0.0;
            int beforeCount = 0, afterCount = 0;

            for (int b = 0; b < totalBlocks; ++b)
            {
                if (b < firstBurstEnd || (b >= secondBurstStart && b < secondBurstEnd))
                    fillNoise (buffer, random);
                else
                    buffer.clear();

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                const bool inBefore = b >= secondBurstStart - blocksPerSecond && b < secondBurstStart;
                const bool inAfter  = b >= secondBurstEnd;

                if (inBefore || inAfter)
                {
                    auto* data = buffer.getReadPointer (0);
                    for (int i = 0; i < blockSize; ++i)
                    {
                        const double sq = (double) data[i] * (double) data[i];
                        if (inBefore) { beforeSumSquares += sq; ++beforeCount; }
                        else          { afterSumSquares += sq;  ++afterCount; }
                    }
                }
            }

            const float beforeRms = (float) std::sqrt (beforeSumSquares / (double) beforeCount);
            const float afterRms  = (float) std::sqrt (afterSumSquares / (double) afterCount);

            logMessage ("Infinite layering: sustained RMS before second burst (9-10s)=" + juce::String (beforeRms, 5)
                            + ", RMS just after it (11-12s)=" + juce::String (afterRms, 5)
                            + " (" + juce::String (20.0f * std::log10 (juce::jmax (afterRms, 1.0e-9f) / juce::jmax (beforeRms, 1.0e-9f)), 2) + "dB)");

            expect (std::isfinite (beforeRms) && std::isfinite (afterRms), "Non-finite RMS");
            expect (afterRms > beforeRms, "Second burst did not raise the sustained level (before "
                                              + juce::String (beforeRms, 5) + ", after " + juce::String (afterRms, 5)
                                              + ") -- Infinite must not mute fresh input");
        }

        runHoldTests();
        runDampingSampleRateTests();

        beginTest ("Stereo taps: left output is bit-identical to the pre-stereo (left-only) tap set");
        {
            // Golden FNV-1a hash of processSample()'s return value (impulse,
            // then 3s of +-0.3 noise, then 2s of silence, default settings),
            // RECORDED by running this exact test against the pre-stereo
            // tank (commit dbc784c, Debug x64, MSVC VS2026) before the right
            // tap set was added. Adding output-only right taps must not move
            // a single bit of the left output. Since slice 2 the run pins
            // Modulation 0 and the legacy g = 0.7f (see hashLeftOutput()),
            // so the same value also proves Size/Decay/Modulation are exact
            // no-ops at those settings.
            constexpr juce::uint64 expectedLeftHash = 0x475497026ccf0cebull;
            const auto hash = hashLeftOutput();
            logMessage ("DattorroTank left-output FNV-1a fingerprint: " + juce::String::toHexString ((juce::int64) hash));
            expect (hash == expectedLeftHash, "Left output fingerprint changed: got " + juce::String::toHexString ((juce::int64) hash)
                                                  + ", expected " + juce::String::toHexString ((juce::int64) expectedLeftHash));
        }

        beginTest ("Stereo taps: impulse response L != R, normalized L/R correlation over the first 2s below 0.5");
        {
            constexpr double sampleRate = 44100.0;
            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.reset();

            double sumLL = 0.0, sumRR = 0.0, sumLR = 0.0;
            int numDifferent = 0;
            const int numSamples = (int) (2.0 * sampleRate);

            for (int n = 0; n < numSamples; ++n)
            {
                const float left = tank.processSample (n == 0 ? 1.0f : 0.0f);
                const float right = tank.getLastRightOutput();
                expect (std::isfinite (right), "Right output not finite at sample " + juce::String (n));
                sumLL += (double) left * left;
                sumRR += (double) right * right;
                sumLR += (double) left * right;
                if (left != right)
                    ++numDifferent;
            }

            const double correlation = sumLR / std::sqrt (juce::jmax (1.0e-30, sumLL * sumRR));
            logMessage ("Tank impulse response: normalized L/R correlation over 2s = " + juce::String (correlation, 6)
                            + ", L/R RMS ratio = " + juce::String (std::sqrt (sumLL / juce::jmax (1.0e-30, sumRR)), 3));

            expect (numDifferent > numSamples / 2, "L and R are mostly identical (" + juce::String (numDifferent) + " samples differ)");
            expect (sumRR > 1.0e-3 * sumLL, "Right output is near-silent");
            expect (std::abs (correlation) < 0.5, "L/R correlation too high: " + juce::String (correlation, 4));
        }
    }

    static juce::uint64 hashLeftOutput()
    {
        constexpr double sampleRate = 44100.0;
        DattorroTank tank;
        tank.prepare ({ sampleRate, 512, 2 });

        // Slice 2 (docs/reverb-space-research.md section 9): the tank's
        // defaults now mirror the new APVTS defaults (Decay 7.0 s -> g
        // 0.6993, Modulation 0.3), which move the output by design. The
        // golden hash was recorded at the old fixed g = 0.7f with no
        // modulation, so pin exactly that: Modulation 0 and the RT60 that
        // maps back to 0.7f bit-for-bit at Size 1 (asserted in
        // DattorroTankSpaceTests).
        tank.setModulation (0.0f);
        tank.setDecaySeconds (DattorroTank::decaySecondsForGain (0.7f, 1.0f));
        tank.reset();

        juce::Random random (271828);
        juce::uint64 hash = 1469598103934665603ull;
        const int numSamples = (int) (5.0 * sampleRate);

        for (int n = 0; n < numSamples; ++n)
        {
            float input = 0.0f;
            if (n == 0)
                input = 1.0f;
            else if (n < (int) (3.0 * sampleRate))
                input = random.nextFloat() * 0.6f - 0.3f;

            const float left = tank.processSample (input);
            juce::uint32 bits;
            std::memcpy (&bits, &left, sizeof (bits));
            hash = (hash ^ bits) * 1099511628211ull;
        }

        return hash;
    }
};

static DattorroTankTests dattorroTankTests;

// Slice 2 of docs/reverb-space-research.md (section 9): Decay as RT60
// seconds, Size, and always-on Modulation, on the bare tank.
class DattorroTankSpaceTests : public juce::UnitTest
{
public:
    DattorroTankSpaceTests() : juce::UnitTest ("DattorroTankSpaceTests", "DSP") {}

    void runTest() override
    {
        beginTest ("decaySecondsForGain (0.7f, 1) maps back to exactly 0.7f (golden-hash runs depend on it)");
        {
            const float legacySeconds = DattorroTank::decaySecondsForGain (0.7f, 1.0f);
            logMessage ("RT60 reproducing g = 0.7f at Size 1: " + juce::String (legacySeconds, 6) + " s; default 7.0 s gives g = "
                            + juce::String (DattorroTank::decayGainFor (7.0f, 1.0f), 6));
            expect (DattorroTank::decayGainFor (legacySeconds, 1.0f) == 0.7f, "Legacy RT60 does not map back to exactly 0.7f");
            expect (std::abs (DattorroTank::decayGainFor (7.0f, 1.0f) - 0.7f) < 0.002f, "Default 7 s should land near the old g = 0.7");
        }

        beginTest ("RT60 mapping: bare tank decay at Size 1 and 2, RT60 2 s and 5 s, within 15%");
        {
            for (float size : { 1.0f, 2.0f })
            {
                for (float rt60 : { 2.0f, 5.0f })
                {
                    const double measured = measureRt60 (size, rt60);
                    logMessage ("Size " + juce::String (size, 1) + ", RT60 " + juce::String (rt60, 1) + " s -> measured "
                                    + juce::String (measured, 3) + " s (" + juce::String (100.0 * (measured / rt60 - 1.0), 1) + "%)");
                    expect (std::abs (measured / rt60 - 1.0) <= 0.15,
                            "Measured RT60 " + juce::String (measured, 3) + " s, expected " + juce::String (rt60, 1)
                                + " s +-15% at Size " + juce::String (size, 1));
                }
            }
        }

        beginTest ("RT60 independent of Size: Size 0.5 vs 2 within 15% at RT60 4 s (below every Size's ceiling)");
        {
            const double small = measureRt60 (0.5f, 4.0f);
            const double large = measureRt60 (2.0f, 4.0f);
            logMessage ("RT60 4 s: Size 0.5 -> " + juce::String (small, 3) + " s, Size 2 -> " + juce::String (large, 3)
                            + " s (ratio " + juce::String (large / small, 3) + ")");
            expect (std::abs (large / small - 1.0) <= 0.15, "RT60 moved with Size: " + juce::String (small, 3) + " vs " + juce::String (large, 3));
        }

        beginTest ("High-band decay does not collapse off Size 1: 16 kHz RT60 at Size 0.5/0.75 >= 80% of Size 1");
        {
            const double reference = measureRt60 (1.0f, 4.0f, 16000.0);
            for (float size : { 0.5f, 0.75f })
            {
                const double measured = measureRt60 (size, 4.0f, 16000.0);
                logMessage ("16 kHz RT60 at RT60 4 s: Size 1 -> " + juce::String (reference, 3) + " s, Size " + juce::String (size, 2)
                                + " -> " + juce::String (measured, 3) + " s (ratio " + juce::String (measured / reference, 3) + ")");
                expect (measured >= 0.8 * reference,
                        "16 kHz RT60 collapsed at Size " + juce::String (size, 2) + ": " + juce::String (measured, 3)
                            + " s vs " + juce::String (reference, 3) + " s at Size 1");
            }
        }

        beginTest ("Damping knob travel is audible: 8 kHz / 16 kHz RT60 fall strictly across default, 0.25, centre 0.5, 0.6, max 0.7");
        {
            // The plugin knob spans raw a = 0..0.7 with its centre at 0.5
            // (Parameters.cpp). Measured at the bare tank, Size 1, RT60 7 s:
            // with the old 0..0.3 range the whole travel moved the 16 kHz
            // RT60 only from 5.7 s to 2.7 s and left 1 kHz alone; at 0.7 the
            // top bands must be clearly damped while the low band keeps most
            // of its decay.
            const float knobPositions[] = { 0.0005f, 0.25f, 0.5f, 0.6f, 0.7f };
            double previous8k = 1.0e9, previous16k = 1.0e9;
            double rt1kDefault = 0.0, rt1kMax = 0.0, rt8kMax = 0.0, rt16kMax = 0.0;

            for (const float a : knobPositions)
            {
                const double rt1k  = measureRt60 (1.0f, 7.0f, 1000.0, a);
                const double rt8k  = measureRt60 (1.0f, 7.0f, 8000.0, a);
                const double rt16k = measureRt60 (1.0f, 7.0f, 16000.0, a);
                logMessage ("Damping a = " + juce::String (a, 4) + ": RT60 1k/8k/16k = " + juce::String (rt1k, 2) + " / "
                                + juce::String (rt8k, 2) + " / " + juce::String (rt16k, 2) + " s");

                expect (rt8k < previous8k - 0.15, "8 kHz RT60 did not fall by 0.15 s at a = " + juce::String (a, 4)
                                                      + " (" + juce::String (rt8k, 3) + " vs " + juce::String (previous8k, 3) + ")");
                expect (rt16k < previous16k - 0.05, "16 kHz RT60 did not fall by 0.05 s at a = " + juce::String (a, 4)
                                                        + " (" + juce::String (rt16k, 3) + " vs " + juce::String (previous16k, 3) + ")");
                previous8k = rt8k;
                previous16k = rt16k;

                if (a == 0.0005f)
                    rt1kDefault = rt1k;
                if (a == 0.7f)
                {
                    rt1kMax = rt1k;
                    rt8kMax = rt8k;
                    rt16kMax = rt16k;
                }
            }

            expect (rt8kMax <= 0.45 * rt1kMax, "At max Damping the 8 kHz RT60 (" + juce::String (rt8kMax, 3)
                                                   + " s) should be <= 45% of the 1 kHz RT60 (" + juce::String (rt1kMax, 3) + " s)");
            expect (rt16kMax <= 1.8, "At max Damping the 16 kHz RT60 should be <= 1.8 s, got " + juce::String (rt16kMax, 3));
            expect (rt1kMax >= 0.7 * rt1kDefault, "Max Damping should not kill the low band: 1 kHz RT60 " + juce::String (rt1kMax, 3)
                                                      + " s vs " + juce::String (rt1kDefault, 3) + " s at the default");
        }

        beginTest ("Decay ceiling: g never exceeds 0.85 for any Decay/Size, statically or while Size glides");
        {
            float maxGain = 0.0f;
            for (int d = 0; d <= 60; ++d)
            {
                const float rt60 = DattorroTank::minDecaySeconds
                                   * std::pow (DattorroTank::maxDecaySeconds / DattorroTank::minDecaySeconds, (float) d / 60.0f);
                for (int s = 0; s <= 30; ++s)
                {
                    const float size = DattorroTank::minSize + (DattorroTank::maxSize - DattorroTank::minSize) * (float) s / 30.0f;
                    maxGain = juce::jmax (maxGain, DattorroTank::decayGainFor (rt60, size));
                }
            }
            maxGain = juce::jmax (maxGain, DattorroTank::decayGainFor (1.0e6f, 0.5f));
            expect (maxGain <= DattorroTank::maxDecayGain, "Static sweep: g reached " + juce::String (maxGain, 6));
            expect (DattorroTank::decayGainFor (DattorroTank::maxDecaySeconds, 1.0f) == DattorroTank::maxDecayGain,
                    "20 s at Size 1 is above the ceiling and must clamp to exactly 0.85");

            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.setDecaySeconds (DattorroTank::maxDecaySeconds);
            tank.reset();
            float runtimeMax = 0.0f;
            for (int n = 0; n < (int) (4.0 * sampleRate); ++n)
            {
                if (n % (int) (0.5 * sampleRate) == 0)
                    tank.setSize ((n / (int) (0.5 * sampleRate)) % 2 == 0 ? DattorroTank::minSize : DattorroTank::maxSize);
                tank.processSample (0.0f);
                runtimeMax = juce::jmax (runtimeMax, tank.getCurrentDecayGain());
            }
            logMessage ("Ceiling: static sweep max g = " + juce::String (maxGain, 6) + ", runtime max g during Size glides = " + juce::String (runtimeMax, 6));
            expect (runtimeMax <= DattorroTank::maxDecayGain, "Runtime g reached " + juce::String (runtimeMax, 6));
        }

        beginTest ("Size scales the space: first output-tap arrival doubles from Size 1 to Size 2");
        {
            const int onset1 = firstOutputSample (1.0f);
            const int onset2 = firstOutputSample (2.0f);
            const double ratio = (double) onset2 / (double) juce::jmax (1, onset1);
            logMessage ("First tap arrival: Size 1 -> sample " + juce::String (onset1) + " (" + juce::String (1000.0 * onset1 / sampleRate, 2)
                            + " ms), Size 2 -> sample " + juce::String (onset2) + " (" + juce::String (1000.0 * onset2 / sampleRate, 2)
                            + " ms), ratio " + juce::String (ratio, 4));
            expect (onset1 > 0 && onset2 > 0, "No onset found");
            expect (std::abs (ratio - 2.0) < 0.05, "Onset ratio " + juce::String (ratio, 4) + ", expected ~2");
        }

        beginTest ("Size automation (0.5 <-> 2 every 0.35 s, Modulation 1, Decay at ceiling) stays finite and bounded");
        {
            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.setShimmerAmountGain (0.0f); // plainWeight = 1.0, the tank's harshest recirculation case
            tank.setModulation (1.0f);
            tank.setDecaySeconds (ceilingDecaySeconds()); // g = 0.85 at every Size
            tank.reset();

            juce::Random random (31415);
            float maxPeak = 0.0f;
            int numNonFinite = 0;
            const int toggleEvery = (int) (0.35 * sampleRate);
            for (int n = 0; n < (int) (20.0 * sampleRate); ++n)
            {
                if (n % toggleEvery == 0)
                    tank.setSize ((n / toggleEvery) % 2 == 0 ? DattorroTank::maxSize : DattorroTank::minSize);
                const float left = tank.processSample (random.nextFloat() * 0.6f - 0.3f);
                const float right = tank.getLastRightOutput();
                if (! std::isfinite (left) || ! std::isfinite (right))
                    ++numNonFinite;
                else
                    maxPeak = juce::jmax (maxPeak, std::abs (left), std::abs (right));
            }
            logMessage ("Size automation sweep, 20 s noise: peak " + juce::String (maxPeak, 4));
            expectEquals (numNonFinite, 0, "Non-finite output during Size automation");
            expect (maxPeak <= 10.0f, "Size automation exceeded the 10.0 bound: " + juce::String (maxPeak, 4));
        }

        beginTest ("Size glide 1 -> 2 is click-free: max sample delta during the first 3 s of the glide stays within 3x steady state");
        {
            // Measures what the Thiran-interpolated allpass1 lines do at the
            // fastest delay change Size can produce (see defaultSizeGlideMaxRate
            // in DattorroTank.h). A 220 Hz tone builds a steady tail at Size 1,
            // then Size jumps to 2 (rate-limited glide; the window below covers
            // its fastest 3 s, where the log-rate is at the limit). A pitch glide
            // raises the sample-to-sample delta only by the glide's
            // frequency ratio; a Thiran state transient at each integer
            // crossing would show up as spikes well above that.
            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.setModulation (0.0f);
            tank.reset();

            std::vector<float> left, right;
            const int switchAt = (int) (3.0 * sampleRate);
            const int total = switchAt + (int) (3.2 * sampleRate);
            const double phaseIncrement = juce::MathConstants<double>::twoPi * 220.0 / sampleRate;
            for (int n = 0; n < total; ++n)
            {
                if (n == switchAt)
                    tank.setSize (2.0f);
                left.push_back (tank.processSample (0.3f * (float) std::sin (phaseIncrement * n)));
                right.push_back (tank.getLastRightOutput());
            }

            auto maxDelta = [&] (int from, int to)
            {
                float m = 0.0f;
                for (int i = from; i < to; ++i)
                    m = juce::jmax (m, std::abs (left[(size_t) i] - left[(size_t) i - 1]), std::abs (right[(size_t) i] - right[(size_t) i - 1]));
                return m;
            };

            const float steady = maxDelta (switchAt - (int) (0.5 * sampleRate), switchAt);
            const float glide = maxDelta (switchAt, switchAt + (int) (3.0 * sampleRate));
            logMessage ("Size glide 1 -> 2: max steady delta " + juce::String (steady, 6) + ", max glide delta " + juce::String (glide, 6)
                            + ", ratio " + juce::String (glide / juce::jmax (1.0e-9f, steady), 3));
            expect (steady > 0.0f, "No steady tail");
            expect (glide <= 3.0f * steady, "Size glide delta " + juce::String (glide, 6) + " exceeds 3x steady " + juce::String (steady, 6));
        }

        beginTest ("Freeze at Size 2 + Modulation 1 + Decay at ceiling stays finite and bounded over 3 minutes of sustained input");
        {
            // Same scenario as DattorroTankTests' 3-minute freeze test, at the
            // longest lines, deepest modulation and the 0.85 decay ceiling
            // (which Freeze then overrides toward 0.999f exactly as before).
            constexpr int blockSize = 512;
            constexpr int numBlocks = (int) (180.0 * sampleRate / blockSize);
            DattorroTank tank;
            tank.prepare ({ sampleRate, (juce::uint32) blockSize, 2 });
            tank.setSize (2.0f);
            tank.setModulation (1.0f);
            tank.setDecaySeconds (ceilingDecaySeconds());
            tank.reset();
            tank.setFreezeAmount (1.0f);

            juce::AudioBuffer<float> buffer (2, blockSize);
            juce::Random random (24681357);
            float maxPeak = 0.0f;
            int numNonFinite = 0;

            for (int b = 0; b < numBlocks; ++b)
            {
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < blockSize; ++i)
                        buffer.setSample (ch, i, random.nextFloat() * 0.6f - 0.3f);

                juce::dsp::AudioBlock<float> block (buffer);
                tank.process (block);

                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < blockSize; ++i)
                    {
                        const float v = buffer.getSample (ch, i);
                        if (! std::isfinite (v)) ++numNonFinite;
                        else maxPeak = juce::jmax (maxPeak, std::abs (v));
                    }
            }

            logMessage ("Frozen tank, Size 2 + Modulation 1, 180 s noise: peak " + juce::String (maxPeak, 4));
            expectEquals (numNonFinite, 0, "Non-finite frozen output");
            expect (maxPeak <= 10.0f, "Frozen output exceeded the 10.0 bound: " + juce::String (maxPeak, 4));
        }

        beginTest ("Modulation > 0 actually changes the output");
        {
            auto runImpulse = [] (float modulation)
            {
                DattorroTank tank;
                tank.prepare ({ sampleRate, 512, 2 });
                tank.setModulation (modulation);
                tank.reset();
                std::vector<float> out;
                for (int n = 0; n < (int) (2.0 * sampleRate); ++n)
                    out.push_back (tank.processSample (n == 0 ? 1.0f : 0.0f));
                return out;
            };
            const auto off = runImpulse (0.0f);
            const auto on = runImpulse (1.0f);
            int differing = 0;
            for (size_t i = 0; i < off.size(); ++i)
                differing += off[i] != on[i] ? 1 : 0;
            expect (differing > 0, "Modulation 1 did not change the output");
        }
    }

private:
    static constexpr double sampleRate = 44100.0;

    // An RT60 long enough that g sits at the 0.85 ceiling at every Size,
    // Size 2 included (~30.8 s there -- beyond the Decay parameter's 20 s
    // maximum, which the bare tank does not clamp).
    static float ceilingDecaySeconds()
    {
        return DattorroTank::decaySecondsForGain (DattorroTank::maxDecayGain, DattorroTank::maxSize);
    }

    // RT60 of the bare tank (no shimmer path, no modulation) from its
    // impulse response, by Schroeder backward integration: E(t) = sum of
    // h^2 from t to the end, in dB, with a least-squares line fitted over
    // -5..-35 dB (a T30-style fit) and extrapolated to -60 dB. The IR runs
    // 2 * RT60 + 1 s, so truncation sits ~120 dB down and cannot bend the
    // fitted range. L and R energies are summed.
    // bandHz > 0 band-passes the output around that frequency (Q 2) before
    // the integration, giving the decay of that band alone.
    static double measureRt60 (float size, float rt60, double bandHz = 0.0,
                               float damping = 0.0005f)
    {
        DattorroTank tank;
        tank.prepare ({ sampleRate, 512, 2 });
        tank.setDamping (damping);
        tank.setShimmerAmountGain (0.0f); // plainWeight = 1.0: the loop gain is exactly g
        tank.setModulation (0.0f);
        tank.setSize (size);
        tank.setDecaySeconds (rt60);
        tank.reset();

        juce::dsp::IIR::Filter<float> bandL, bandR;
        if (bandHz > 0.0)
        {
            bandL.coefficients = juce::dsp::IIR::Coefficients<float>::makeBandPass (sampleRate, (float) bandHz, 2.0f);
            bandR.coefficients = bandL.coefficients;
        }

        const int numSamples = (int) ((2.0 * rt60 + 1.0) * sampleRate);
        std::vector<double> energy ((size_t) numSamples);
        for (int n = 0; n < numSamples; ++n)
        {
            float lf = tank.processSample (n == 0 ? 1.0f : 0.0f);
            float rf = tank.getLastRightOutput();
            if (bandHz > 0.0)
            {
                lf = bandL.processSample (lf);
                rf = bandR.processSample (rf);
            }
            const double l = lf;
            const double r = rf;
            energy[(size_t) n] = l * l + r * r;
        }

        for (int n = numSamples - 2; n >= 0; --n)
            energy[(size_t) n] += energy[(size_t) n + 1];

        const double total = energy[0];
        double sumT = 0.0, sumY = 0.0, sumTT = 0.0, sumTY = 0.0;
        int count = 0;
        for (int n = 0; n < numSamples; n += 16)
        {
            const double db = 10.0 * std::log10 (juce::jmax (1.0e-300, energy[(size_t) n] / total));
            if (db > -5.0 || db < -35.0)
                continue;
            const double t = n / sampleRate;
            sumT += t; sumY += db; sumTT += t * t; sumTY += t * db;
            ++count;
        }

        const double slope = (count * sumTY - sumT * sumY) / juce::jmax (1.0e-30, count * sumTT - sumT * sumT);
        return slope < 0.0 ? -60.0 / slope : 1.0e9;
    }

    static int firstOutputSample (float size)
    {
        DattorroTank tank;
        tank.prepare ({ sampleRate, 512, 2 });
        tank.setModulation (0.0f);
        tank.setSize (size);
        tank.reset();
        for (int n = 0; n < (int) sampleRate; ++n)
        {
            const float left = tank.processSample (n == 0 ? 1.0f : 0.0f);
            if (std::abs (left) > 1.0e-7f || std::abs (tank.getLastRightOutput()) > 1.0e-7f)
                return n;
        }
        return -1;
    }
};

static DattorroTankSpaceTests dattorroTankSpaceTests;

// Rate-limited, log-domain Size glide (SizeGlide.h, DattorroTank::setSize()).
// Replaces the old 300 ms linear ramp, which bent a 1 -> 0.5 jump's wet tail
// by +413 cents (measured on the old build with a 440 Hz sine, 44.1 kHz).
class DattorroTankSizeGlideTests : public juce::UnitTest
{
public:
    DattorroTankSizeGlideTests() : juce::UnitTest ("DattorroTankSizeGlideTests", "DSP") {}

    void runTest() override
    {
        constexpr double maxRate = DattorroTank::defaultSizeGlideMaxRate;
        constexpr double tau = DattorroTank::defaultSizeGlideTauSeconds;
        constexpr double floatStepRate = 2.0 * 1.2e-7 * sampleRate; // two float ulps of a Size per sample, in 1/s

        beginTest ("SizeGlide: constant target is returned exactly (bit-identical to a plain value)");
        {
            SizeGlide glide;
            glide.prepare (sampleRate, maxRate, tau);
            glide.snapTo (1.37f);
            bool identical = true;
            for (int n = 0; n < 1000; ++n)
            {
                if (n % 10 == 0)
                    glide.setTarget (1.37f); // re-asserting the same target must not start a glide
                identical = identical && glide.next() == 1.37f && ! glide.isMoving();
            }
            expect (identical, "A constant Size drifted");
        }

        beginTest ("SizeGlide: monotonic, never overshoots, reaches the exact target, rate never above the limit");
        {
            for (const float target : { 0.5f, 2.0f, 1.1f, 0.9f, 1.0f })
            {
                const float start = target == 1.0f ? 2.0f : 1.0f;
                SizeGlide glide;
                glide.prepare (sampleRate, maxRate, tau);
                glide.snapTo (start);
                glide.setTarget (target);

                float previous = start;
                double worstRate = 0.0;
                bool monotonic = true, overshoot = false;
                int samples = 0;
                while (glide.isMoving() && samples < (int) (60.0 * sampleRate))
                {
                    const float value = glide.next();
                    ++samples;
                    monotonic = monotonic && (target > start ? value >= previous : value <= previous);
                    overshoot = overshoot || (target > start ? value > target : value < target);
                    worstRate = juce::jmax (worstRate, std::abs (std::log ((double) value / (double) previous)) * sampleRate);
                    previous = value;
                }

                logMessage ("1 -> " + juce::String (target, 2) + ": " + juce::String ((double) samples / sampleRate, 2) + " s to land, worst log-rate "
                                + juce::String (worstRate, 4) + " /s");
                expect (! glide.isMoving(), "Glide to " + juce::String (target) + " never finished");
                expectEquals (previous, target, "Glide did not land exactly on " + juce::String (target));
                expect (monotonic, "Glide to " + juce::String (target) + " was not monotonic");
                expect (! overshoot, "Glide to " + juce::String (target) + " overshot");
                // Float quantisation: one ulp of a Size in [1, 2) is 1.2e-7 relative, i.e. 5.3e-3 /s at 44.1 kHz; allow two.
                expect (worstRate <= maxRate * 1.001 + floatStepRate, "Log-rate " + juce::String (worstRate, 5) + " exceeds the limit " + juce::String (maxRate));
            }
        }

        beginTest ("SizeGlide: starts and stops without a rate step (the log-rate itself is smooth)");
        {
            SizeGlide glide;
            glide.prepare (sampleRate, maxRate, tau);
            glide.snapTo (1.0f);
            glide.setTarget (0.5f);

            double previousRate = 0.0, worstStep = 0.0;
            while (glide.isMoving())
            {
                glide.next();
                worstStep = juce::jmax (worstStep, std::abs (glide.getLogRate() - previousRate));
                previousRate = glide.getLogRate();
            }
            // One-pole on the rate: the largest per-sample step is about maxRate * dt / tau.
            const double limit = maxRate / (tau * sampleRate) * 1.01;
            logMessage ("Largest per-sample log-rate step: " + juce::String (worstStep, 9) + " /s per sample (limit " + juce::String (limit, 9) + ")");
            expect (worstStep <= limit, "The log-rate stepped by " + juce::String (worstStep, 9));
        }

        beginTest ("SizeGlide: settle time to within 1 percent matches the rate limit (1 -> 0.5, 1 -> 2, 1 -> 1.1)");
        {
            for (const float target : { 0.5f, 2.0f, 1.1f })
            {
                SizeGlide glide;
                glide.prepare (sampleRate, maxRate, tau);
                glide.snapTo (1.0f);
                glide.setTarget (target);

                double lastOutside = 0.0;
                int n = 0;
                while (glide.isMoving() && n < (int) (60.0 * sampleRate))
                {
                    const float value = glide.next();
                    ++n;
                    if (std::abs (std::log ((double) value / (double) target)) >= 0.01)
                        lastOutside = (double) n / sampleRate;
                }

                const double distance = std::abs (std::log ((double) target));
                const double fastest = (distance - 0.01) / maxRate; // the rate limit alone
                const double allowed = distance / maxRate + 6.0 * tau; // rate limit + start lag + end shape
                logMessage ("1 -> " + juce::String (target, 2) + ": within 1% after " + juce::String (lastOutside, 2) + " s (window "
                                + juce::String (fastest, 2) + " .. " + juce::String (allowed, 2) + " s)");
                expect (lastOutside >= fastest * 0.99, "Settled faster than the rate limit allows: " + juce::String (lastOutside, 3));
                expect (lastOutside <= allowed, "Too slow to settle: " + juce::String (lastOutside, 3) + " s > " + juce::String (allowed, 3));
            }
        }

        beginTest ("SizeGlide: random target every 512-sample block stays within [0.5, 2] and respects the rate limit");
        {
            SizeGlide glide;
            glide.prepare (sampleRate, maxRate, tau);
            glide.snapTo (1.0f);

            juce::Random random (20261128);
            float previous = 1.0f, lo = 1.0f, hi = 1.0f;
            double worstRate = 0.0;
            int numNonFinite = 0;
            for (int n = 0; n < (int) (120.0 * sampleRate); ++n)
            {
                if (n % 512 == 0)
                    glide.setTarget (0.5f * std::pow (4.0f, random.nextFloat())); // log-uniform 0.5..2
                const float value = glide.next();
                if (! std::isfinite (value))
                    ++numNonFinite;
                lo = juce::jmin (lo, value);
                hi = juce::jmax (hi, value);
                worstRate = juce::jmax (worstRate, std::abs (std::log ((double) value / (double) previous)) * sampleRate);
                previous = value;
            }
            logMessage ("Jitter: size range " + juce::String (lo, 4) + " .. " + juce::String (hi, 4) + ", worst log-rate " + juce::String (worstRate, 4) + " /s");
            expectEquals (numNonFinite, 0, "Non-finite Size under knob jitter");
            expect (lo >= 0.5f - 1.0e-6f && hi <= 2.0f + 1.0e-6f, "Size left [0.5, 2]");
            expect (worstRate <= maxRate * 1.001 + floatStepRate, "Jitter log-rate " + juce::String (worstRate, 5) + " exceeds the limit");
        }

        beginTest ("SizeGlide: a non-finite or non-positive target is ignored (no NaN poisoning)");
        {
            const float invalidTargets[] = { std::numeric_limits<float>::quiet_NaN(),
                                             std::numeric_limits<float>::infinity(),
                                             -std::numeric_limits<float>::infinity(),
                                             0.0f,
                                             -1.0f };

            for (const float invalid : invalidTargets)
            {
                SizeGlide glide;
                glide.prepare (sampleRate, maxRate, tau);
                glide.snapTo (1.0f);
                glide.setTarget (invalid);

                expect (! glide.isMoving(), "An invalid target started a glide: " + juce::String (invalid));
                expectEquals (glide.getTarget(), 1.0f, "An invalid target replaced the stored target: " + juce::String (invalid));

                bool allFinite = true;
                for (int n = 0; n < 1000; ++n)
                    allFinite = allFinite && std::isfinite (glide.next());
                expect (allFinite, "Non-finite Size after an invalid target: " + juce::String (invalid));

                // The glide must still work afterwards.
                glide.setTarget (0.5f);
                expect (glide.isMoving(), "A valid target after an invalid one did not start a glide");
            }
        }

        beginTest ("Tank: a constant Size is bit-identical whether or not it is re-asserted every sample");
        {
            std::vector<float> a, b;
            for (int run = 0; run < 2; ++run)
            {
                DattorroTank tank;
                tank.prepare ({ sampleRate, 512, 2 });
                tank.setModulation (0.0f);
                tank.setSize (0.8f);
                tank.reset();
                juce::Random random (5);
                auto& out = run == 0 ? a : b;
                for (int n = 0; n < (int) (2.0 * sampleRate); ++n)
                {
                    if (run == 1)
                        tank.setSize (0.8f);
                    out.push_back (tank.processSample (random.nextFloat() * 0.6f - 0.3f));
                }
                expectEquals (tank.getAppliedSize(), 0.8f, "Applied Size is not exactly the snapped value");
            }
            expect (a == b, "Re-asserting an unchanged Size changed the output");
        }

        beginTest ("Tank: the first Size is snapped by reset() (no glide from the default)");
        {
            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.setSize (0.6f);
            tank.reset();
            expectEquals (tank.getAppliedSize(), 0.6f);
            tank.processSample (0.0f);
            expectEquals (tank.getAppliedSize(), 0.6f);
        }

        beginTest ("Tank: decay gain follows the glided Size sample by sample (RT60 stays consistent)");
        {
            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.setDecaySeconds (7.0f);
            tank.reset();
            tank.setSize (0.5f);
            int mismatches = 0;
            float lastApplied = 1.0f;
            int moved = 0;
            for (int n = 0; n < (int) (20.0 * sampleRate); ++n)
            {
                tank.processSample (0.0f);
                if (tank.getCurrentDecayGain() != DattorroTank::decayGainFor (7.0f, tank.getAppliedSize()))
                    ++mismatches;
                if (tank.getAppliedSize() != lastApplied)
                    ++moved;
                lastApplied = tank.getAppliedSize();
            }
            logMessage ("Size changed on " + juce::String (moved) + " samples; gain mismatches " + juce::String (mismatches));
            expectEquals (mismatches, 0, "decayGain lagged the applied Size");
            expect (moved > (int) (3.0 * sampleRate), "Size did not glide over several seconds");
            expectEquals (tank.getAppliedSize(), 0.5f);
        }

        beginTest ("Tank: the wet tail's pitch bend stays within the bound implied by the rate limit (old build: +413 cents)");
        {
            // 440 Hz sine feeding the plain tank; Size jumps 1 -> 0.5 and 1 -> 2 at t = 3 s. The
            // old 300 ms ramp bent the tail by +413 / -438 cents. The bound is the per-pass limit
            // 1200 * log2 (1 +/- maxRate) plus 25% for the passes accumulating inside the window.
            const double upBound = 1200.0 * std::log2 (1.0 + maxRate) * 1.25;
            const double downBound = 1200.0 * std::abs (std::log2 (1.0 - maxRate)) * 1.25;

            for (const float target : { 0.5f, 2.0f })
            {
                const auto bend = measureBendCents (target, 10.0);
                logMessage ("Size 1 -> " + juce::String (target, 1) + ": peak bend +" + juce::String (bend.up, 1) + " / " + juce::String (bend.down, 1)
                                + " cents (bounds +" + juce::String (upBound, 1) + " / -" + juce::String (downBound, 1) + ")");
                expect (bend.up <= upBound, "Upward bend " + juce::String (bend.up, 1) + " cents exceeds " + juce::String (upBound, 1));
                expect (-bend.down <= downBound, "Downward bend " + juce::String (-bend.down, 1) + " cents exceeds " + juce::String (downBound, 1));
            }
        }

        beginTest ("Tank: no click during the glide (HF residual above 6 kHz under -70 dBFS, 440 Hz sine)");
        {
            for (const float target : { 0.5f, 2.0f })
            {
                DattorroTank tank;
                tank.prepare ({ sampleRate, 512, 2 });
                tank.setShimmerAmountGain (0.0f);
                tank.setModulation (0.0f);
                tank.reset();

                Highpass hp1 (6000.0), hp2 (6000.0);
                const int jumpAt = (int) (3.0 * sampleRate);
                const int total = jumpAt + (int) (12.0 * sampleRate);
                double steadyMax = 0.0, glideMax = 0.0, frameSum = 0.0;
                int frameCount = 0;
                for (int n = 0; n < total; ++n)
                {
                    if (n == jumpAt)
                        tank.setSize (target);
                    const float out = tank.processSample (0.3f * (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * n / sampleRate));
                    const double y = hp2.process (hp1.process ((double) out));
                    frameSum += y * y;
                    if (++frameCount == 64)
                    {
                        const double rms = std::sqrt (frameSum / 64.0);
                        if (n > (int) sampleRate && n < jumpAt)
                            steadyMax = juce::jmax (steadyMax, rms);
                        else if (n >= jumpAt)
                            glideMax = juce::jmax (glideMax, rms);
                        frameSum = 0.0;
                        frameCount = 0;
                    }
                }
                const double steadyDb = juce::Decibels::gainToDecibels (steadyMax, -200.0);
                const double glideDb = juce::Decibels::gainToDecibels (glideMax, -200.0);
                logMessage ("1 -> " + juce::String (target, 1) + ": HF frame-rms steady max " + juce::String (steadyDb, 1) + " dBFS, glide max " + juce::String (glideDb, 1) + " dBFS");
                expect (glideDb < -70.0, "HF residual during the glide is " + juce::String (glideDb, 1) + " dBFS");
            }
        }

        beginTest ("Tank: random Size every 512-sample block (Modulation 1, Decay at the ceiling) stays finite, bounded and rate-limited");
        {
            DattorroTank tank;
            tank.prepare ({ sampleRate, 512, 2 });
            tank.setShimmerAmountGain (0.0f);
            tank.setModulation (1.0f);
            tank.setDecaySeconds (1.0e6f); // g at its ceiling for every Size
            tank.reset();

            juce::Random random (777);
            float previous = 1.0f, maxPeak = 0.0f;
            double worstRate = 0.0;
            int numNonFinite = 0;
            for (int n = 0; n < (int) (60.0 * sampleRate); ++n)
            {
                if (n % 512 == 0)
                    tank.setSize (0.5f * std::pow (4.0f, random.nextFloat()));
                const float left = tank.processSample (random.nextFloat() * 0.6f - 0.3f);
                const float right = tank.getLastRightOutput();
                if (! std::isfinite (left) || ! std::isfinite (right))
                    ++numNonFinite;
                else
                    maxPeak = juce::jmax (maxPeak, std::abs (left), std::abs (right));
                const float applied = tank.getAppliedSize();
                worstRate = juce::jmax (worstRate, std::abs (std::log ((double) applied / (double) previous)) * sampleRate);
                previous = applied;
            }
            logMessage ("Jittered Size, 60 s noise: peak " + juce::String (maxPeak, 4) + ", worst applied log-rate " + juce::String (worstRate, 4) + " /s");
            expectEquals (numNonFinite, 0, "Non-finite output under Size jitter");
            expect (maxPeak <= 10.0f, "Size jitter exceeded the 10.0 bound: " + juce::String (maxPeak, 4));
            expect (worstRate <= maxRate * 1.001 + floatStepRate, "Applied Size log-rate " + juce::String (worstRate, 5) + " exceeds the limit");
        }
    }

private:
    static constexpr double sampleRate = 44100.0;

    struct Highpass
    {
        explicit Highpass (double cutoffHz)
        {
            const double w = juce::MathConstants<double>::twoPi * cutoffHz / sampleRate;
            const double c = std::cos (w), alpha = std::sin (w) / (2.0 * 0.7071);
            const double a0 = 1.0 + alpha;
            b0 = (1.0 + c) / 2.0 / a0;
            b1 = -(1.0 + c) / a0;
            b2 = b0;
            a1 = -2.0 * c / a0;
            a2 = (1.0 - alpha) / a0;
        }

        double process (double x)
        {
            const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }

        double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    };

    // Peak frequency of x[start .. start + window) within [lo, hi] Hz: Hann window, direct DFT in
    // 1 Hz steps, parabolic refinement on the log magnitude.
    static double peakFrequency (const std::vector<float>& x, int start, int window, double lo, double hi)
    {
        std::vector<double> magnitude;
        const int steps = (int) (hi - lo) + 1;
        for (int k = 0; k < steps; ++k)
        {
            const double w = juce::MathConstants<double>::twoPi * (lo + k) / sampleRate;
            double re = 0.0, im = 0.0;
            for (int i = 0; i < window; ++i)
            {
                const double hann = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / window);
                const double v = hann * x[(size_t) (start + i)];
                re += v * std::cos (w * i);
                im -= v * std::sin (w * i);
            }
            magnitude.push_back (std::log (re * re + im * im + 1.0e-30));
        }
        const int best = (int) (std::max_element (magnitude.begin(), magnitude.end()) - magnitude.begin());
        double offset = 0.0;
        if (best > 0 && best + 1 < steps)
        {
            const double l = magnitude[(size_t) best - 1], c = magnitude[(size_t) best], r = magnitude[(size_t) best + 1];
            offset = 0.5 * (l - r) / (l - 2.0 * c + r);
        }
        return lo + best + offset;
    }

    struct Bend { double up = 0.0, down = 0.0; };

    // Steady 440 Hz sine into the plain tank (no shimmer path, no modulation); Size jumps from 1 to
    // `target` at 3 s. Returns the largest upward / downward deviation of the wet spectral peak.
    static Bend measureBendCents (float target, double durationSeconds)
    {
        DattorroTank tank;
        tank.prepare ({ sampleRate, 512, 2 });
        tank.setShimmerAmountGain (0.0f);
        tank.setModulation (0.0f);
        tank.reset();

        constexpr double f0 = 440.0;
        const int jumpAt = (int) (3.0 * sampleRate);
        const int total = jumpAt + (int) (durationSeconds * sampleRate);
        std::vector<float> out;
        out.reserve ((size_t) total);
        for (int n = 0; n < total; ++n)
        {
            if (n == jumpAt)
                tank.setSize (target);
            out.push_back (tank.processSample (0.3f * (float) std::sin (juce::MathConstants<double>::twoPi * f0 * n / sampleRate)));
        }

        Bend bend;
        constexpr int window = 8192;
        for (int start = jumpAt; start + window < total; start += (int) (0.5 * sampleRate))
        {
            const double cents = 1200.0 * std::log2 (peakFrequency (out, start, window, 0.7 * f0, 1.4 * f0) / f0);
            bend.up = juce::jmax (bend.up, cents);
            bend.down = juce::jmin (bend.down, cents);
        }
        return bend;
    }
};

static DattorroTankSizeGlideTests dattorroTankSizeGlideTests;
