#pragma once

#include <JuceHeader.h>
#include <array>
#include "SizeGlide.h"

// Phase 2 committed topology: Dattorro (1997) plate reverb tank. Input
// diffuser (4x series hand-rolled Schroeder allpass) feeding two
// cross-feeding tank branches with damping, per the corrected
// shimmer-reverb-architecture.md (the diffusion/tank allpass row is a
// hand-rolled delay-line Schroeder allpass, NOT IIR::Filter::makeAllPass() —
// that class is a frequency-domain biquad with no meaningful time delay and
// cannot produce Dattorro's diffusion). Owns its own DelayLine<Lagrange3rd>
// instances; damping is a plain one-pole leaky integrator (see
// defaultDampingCoefficient below), not an IIR::Filter. Exposes tunable
// points as plain setters, not parameters itself — parameter routing lives
// in Phase 5 (see docs/shimmer-reverb-implementation-plan.md).
//
// Mono tank (one set of delay lines), stereo output: Dattorro's separate
// left and right tap sets read the same tank (see outputTapRight*Ms).
// Delay lengths below are Dattorro's published
// values converted from the paper's reference sample rate of 29761 Hz to
// milliseconds (ms = samples / 29761 * 1000); prepare() converts ms to
// actual samples at the live sample rate, same as ScratchSchroederTank.
//
// The tank's own figure-eight recirculating signal (feedbackFromB) always
// contributes to the cross-feed sum (see processSample()), but the
// two-argument overload lets an externally-supplied signal (by default
// 0.0f, via the single-arg overload below) claim a capped SHARE of that
// same fixed recirculation budget instead of adding an independent gain on
// top (see maxShimmerBlendWeight's comment for why an independent additive
// gain was a real stability bug -- combined loop gain could exceed the
// validated-safe decayGain <= 0.85 ceiling). This crossfade is what lets
// ShimmerReverbEngine blend a pitch-shifted cascade into the tank's own
// sustain without ever pushing the total feedback gain past what Phase 4
// already validated as stable -- see
// docs/shimmer-reverb-implementation-plan.md's Phase 8 structural-fix note
// (2026-08-18) for the full history (an initial pure-additive attempt caused
// "oscillating, unnatural, psychedelic" artifacts from the combined loop
// gain exceeding unity).
class DattorroTank
{
public:
    DattorroTank();
    ~DattorroTank();

    void prepare (const juce::dsp::ProcessSpec& spec);
    void reset();

    // Mono-in, stereo-out tank: the input channels are averaged to mono
    // internally; channel 0 gets the left tap set's output, every other
    // channel the right tap set's (see getLastRightOutput()).
    void process (juce::dsp::AudioBlock<float>& block);

    // Per-sample form of the same tank math as process(), for callers (e.g.
    // ShimmerReverbEngine) that need to interleave this tank with another
    // per-sample process (a pitch shifter in the feedback loop) rather than
    // run it as a whole-block operation. Takes one mono input sample and an
    // externally-supplied signal that claims a capped SHARE of the tank's
    // fixed recirculation budget (see maxShimmerBlendWeight and
    // setShimmerAmountGain()), crossfaded against the tank's own natural
    // feedbackFromB -- NOT added independently on top of it. Passing the
    // tank's own shifted feedback here (e.g.
    // shifter.processSample(peekFeedbackSignal())) is what lets
    // ShimmerReverbEngine blend a pitch-shifted cascade into the tank's own
    // sustain while keeping the combined total feedback gain bounded by
    // decayGain alone -- see
    // docs/shimmer-reverb-implementation-plan.md's Phase 8 structural-fix
    // note (2026-08-18).
    float processSample (float input, float externalFeedback);

    // Convenience overload for callers that want no external injection at
    // all (e.g. process() below, or DattorroTankTests.cpp): 0.0f means the
    // externalFeedback term above contributes nothing, leaving only the
    // tank's own natural feedbackFromB recirculation -- identical behavior
    // to the plain (no-shimmer) tank, since shimmerAmountGain * 0.0f is
    // always exactly zero regardless of its value.
    float processSample (float input) { return processSample (input, 0.0f); }

    // Tunable points, exposed as plain setters for empirical tuning by ear.
    // Phase 5 wires these up to real APVTS parameters; this class owns no
    // parameter knowledge itself.
    //
    // newDampingCoefficient is the one-pole coefficient AT A 44.1 kHz
    // REFERENCE RATE (the APVTS range and the ear-tuned default are defined
    // there). The tank applies c_eff = c_ref^(44100 / sampleRate) per sample,
    // so the one-pole's time constant, and hence the cutoff, is the same in
    // seconds at every host rate (a fixed per-sample coefficient would make
    // the cutoff proportional to the sample rate). At 44.1 kHz c_eff == c_ref
    // exactly. Safe to call before prepare() (re-derived there) and from a
    // smoother: one std::pow, no allocation. Non-positive/NaN gives 0; values
    // >= 1 are clamped just below 1 so the filter stays stable.
    void setDamping (float newDampingCoefficient);

    // Slice 2 (docs/reverb-space-research.md section 9.1): Decay as RT60 in
    // seconds, replacing the old raw-gain setDecay(). The gain is applied
    // twice per figure-eight loop (once on each cross-feed, see
    // processSample()), so each application covers half the loop and
    //     g = 10^(-3 * L_half * size / RT60),   clamped to <= maxDecayGain
    // with L_half = halfLoopSeconds (the mean of the two branches'
    // allpass1 + delay1 + allpass2 + delay2 lengths, 362.70 ms at Size 1).
    // Recomputed whenever Decay or the smoothed Size changes, so RT60
    // holds while the tank grows. Not clamped here (same convention as the
    // other setters; ShimmerReverbEngine clamps to [minDecaySeconds,
    // maxDecaySeconds]). Freeze and Infinite still override the resulting
    // gain exactly as before.
    void setDecaySeconds (float newDecaySeconds);

    // Slice 2 (section 9.2): scales the tank allpass/delay lengths of both
    // branches and all 14 output taps by `newSize` (0.5..2), leaving the
    // input diffusers alone. Glided per sample by a log-domain, rate-limited
    // SizeGlide (see defaultSizeGlideMaxRate below and SizeGlide.h), so the tail's
    // pitch bend is bounded however fast or far the knob moves. Every line
    // is allocated for maxSize in prepare(); a Size change only calls
    // setDelay(). Not clamped here; the engine clamps.
    void setSize (float newSize);

    // Size glide (see SizeGlide.h): ln(size) moves at most
    // defaultSizeGlideMaxRate per second, with a critically-damped end shape
    // of time constant defaultSizeGlideTauSeconds.
    //
    // The tradeoff is knob response lag versus pitch bend. Moving Size
    // resamples the audio circulating in the loops, bending the wet tail by
    // 1200 * log2 (1 -/+ d ln(size)/dt) cents. At 0.1 /s that is at most
    // ~+165 / ~-182 cents (shrinking / growing), and a 1 -> 0.5 move
    // (ln 2 = 0.693) takes ~7 s plus the end shape. A faster rate answers the
    // knob sooner and bends the tail harder; a slower one is gentler and
    // laggier. The old 300 ms linear ramp bent a 1 -> 0.5 jump by +413 cents
    // and more. The measured candidate table is in
    // docs/reverb-dev-journal.md.
    static constexpr double defaultSizeGlideMaxRate = 0.1;
    static constexpr double defaultSizeGlideTauSeconds = 0.25;

    // Slice 2 (section 9.3): 0..1 user modulation depth, mapped linearly to
    // 0..maxModulationDepthMs on both allpass1 lines through the same LFOs
    // and Thiran lines Infinite uses (see modDepthMs). The effective depth
    // is max(user depth, Infinite ramp * modDepthMs), so Infinite behaves as
    // before at 0. Smoothed per sample over modulationRampSeconds. 0 is
    // bit-identical to the unmodulated tank.
    void setModulation (float newModulation);

    // The cross-feed decay gain processSample() is currently using (before
    // the Freeze/Infinite overrides). For tests.
    float getCurrentDecayGain() const noexcept { return decayGain; }
    // The Size the delay lines are currently scaled to (the glided value).
    float getAppliedSize() const noexcept { return appliedSize; }

    // The RT60 -> g mapping above, exposed so tests and callers share one
    // formula. decaySecondsForGain() is its inverse, refined to the float
    // RT60 whose decayGainFor() returns `gain` exactly when one exists
    // (used to reproduce the old fixed g = 0.7f bit-for-bit). Not for the
    // audio thread.
    static float decayGainFor (float decaySeconds, float size) noexcept;
    static float decaySecondsForGain (float gain, float size) noexcept;

    // Ranges/defaults shared with ShimmerReverbEngine and the APVTS
    // layout (Parameters.cpp keeps its own literals in sync by hand).
    // defaultDecaySeconds gives g = 0.6993 at Size 1, i.e. the old fixed
    // 0.7f default to within 0.1% (see the decay-gain history below).
    static constexpr float minDecaySeconds = 0.3f;
    static constexpr float maxDecaySeconds = 20.0f;
    static constexpr float defaultDecaySeconds = 7.0f;
    static constexpr float minSize = 0.5f;
    static constexpr float maxSize = 2.0f;
    static constexpr float defaultSize = 1.0f;
    static constexpr float defaultModulation = 0.1f; // by ear, see Parameters.cpp

    // Stability ceiling on g, unchanged from Phase 4 (the old Feedback
    // parameter's 0.85 maximum, validated with the shifter in the loop).
    // The longest reachable RT60 therefore grows with Size: ~7.7 s at 0.5,
    // ~15.4 s at 1, ~30.8 s at 2 (where the 20 s Decay maximum binds first).
    static constexpr float maxDecayGain = 0.85f;

    // The longest RT60 the decay-gain clamp lets the tank reach at `size`:
    // solving g = 10^(-3 * L_half * size / RT60) for the clamped g =
    // maxDecayGain gives RT60 = -3 * L_half * size / log10 (maxDecayGain),
    // ~15.42 s at Size 1. A Decay above this has no further effect. Used by
    // ShimmerReverbEngine::computeTailSeconds(); not for the audio thread.
    static double maxReachableRt60Seconds (float size) noexcept
    {
        return -3.0 * halfLoopSeconds * (double) size / std::log10 ((double) maxDecayGain);
    }

    // Crossfade weight (0..1) controlling how much of the tank's fixed
    // recirculation budget (see maxShimmerBlendWeight and processSample())
    // goes to the externally-supplied signal vs. the tank's own natural
    // feedbackFromB -- NOT an independent additive gain (see
    // maxShimmerBlendWeight's comment for why that was a real bug). The
    // COMBINED total feedback gain reaching the tank stays bounded by
    // decayGain alone at every setting. Not clamped here (same convention
    // as setDecaySeconds()/setDamping() -- the APVTS parameter range is the source
    // of truth); ShimmerReverbEngine::setShimmerAmount() clamps to [0, 1]
    // before calling this.
    void setShimmerAmountGain (float newShimmerAmountGain);

    // "Shimmer Sustain" task: runtime setter for maxShimmerBlendWeight (see
    // that member's comment above and processSample()'s
    // effectiveMaxShimmerBlendWeight) -- how long the shimmer layer itself
    // sustains, independent of decayGain (Decay) and shimmerAmountGain
    // (Shimmer Amount). Not clamped here, same convention as setDecaySeconds()/
    // setDamping()/setShimmerAmountGain()/setFreezeAmount() -- the APVTS
    // parameter range is the source of truth; ShimmerReverbEngine::
    // setShimmerFeedback() clamps to [0, 1] before calling this, and since
    // 2026-10-24 passes the "Shimmer Feedback" value straight through
    // (no longer inverted, see setShimmerBlendLaw()).
    void setMaxShimmerBlendWeight (float newMaxShimmerBlendWeight);

    // Shimmer cascade slice 1 (2026-10-24, docs/shimmer-character-research.md
    // section 7.1 item 1): how processSample() derives plainWeight from
    // shimmerWeight. 0 = the linear law (plainWeight = 1 - shimmerWeight,
    // amplitudes sum to 1, the only law before this date and still the
    // default, so an untouched tank keeps the old arithmetic bit-for-bit);
    // 1 = equal-power (plainWeight = sqrt (1 - shimmerWeight^2), energies
    // sum to 1, which keeps the loop's energy when the two feeds are
    // uncorrelated, i.e. when the external signal is pitch-shifted by a
    // semitone or more); linear crossfade in between. Not clamped here, same
    // convention as the other setters; ShimmerReverbEngine derives it from
    // the pitch shift and keeps it in [0, 1]. See shimmerEqualPowerAmount and
    // processSample() for why Freeze forces the linear law regardless.
    void setShimmerBlendLaw (float equalPowerAmount);

    // Phase 9 (see docs/shimmer-reverb-implementation-plan.md): 0..1 crossfade
    // between the live, APVTS-driven decayGain (0.0f) and frozenDecayGain
    // (1.0f, near-unity), computed per-sample as effectiveDecayGain inside
    // processSample() -- see that method and frozenDecayGain's comment
    // below. Arrives pre-smoothed from the caller (PluginProcessor's
    // smoothedFreeze), same contract as every other tunable here, so no
    // additional smoothing is needed inside this class. Muting the fresh
    // dry input while frozen is ShimmerReverbEngine's job (it scales the
    // input sample before this class ever sees it); this setter only owns
    // the decay-pinning half of the freeze mechanism.
    void setFreezeAmount (float newFreezeAmount);

    // Infinite mode (see docs/shimmer-reverb-implementation-plan.md's
    // "Infinite mode" section): 0..1 target for a tail that never decays
    // while fresh input keeps layering on top -- unlike Freeze, nothing here
    // (or in ShimmerReverbEngine) mutes the input. Unlike setFreezeAmount(),
    // this arrives RAW (PluginProcessor forwards the bool parameter as a
    // hard 0/1) and is ramped sample-accurately inside this class over
    // infiniteRampSeconds, same "DSP owns its own ramp" pattern as
    // LoopCapture::setLoopFreezeAmount(). Not clamped here (same convention
    // as every other setter in this class); ShimmerReverbEngine clamps.
    // Drives three coordinated mechanisms in processSample(), every one of
    // them gated so infinite == 0.0f is bit-identical to the pre-Infinite
    // tank (DattorroTankTests.cpp's "Infinite OFF is bit-identical" test):
    //   a. decay pin: effectiveDecayGain crossfades toward infiniteDecayGain
    //      (exactly 1.0, i.e. no loss per pass).
    //   b. allpass1 read-delay modulation in both branches -- see modDepthMs.
    //   c. an in-loop level controller on the cross-feed -- see levelCeiling.
    void setInfiniteAmount (float newInfiniteAmount);

    // Read-only, non-destructive peek at the tank's own recirculating
    // signal (branch B's output from the last processSample() call) without
    // consuming or mutating anything. Callable any time after
    // processSample(); lets ShimmerReverbEngine pitch-shift the tank's own
    // sustain signal before feeding it back in via the two-argument
    // processSample() overload above, instead of running a separate
    // parallel feedback path (see docs/shimmer-reverb-implementation-plan.md
    // Phase 3/4 correction note).
    float peekFeedbackSignal() const noexcept { return feedbackFromB; }

    // Test hook: the per-sample one-pole coefficient actually in use, i.e.
    // the reference-rate Damping coefficient rescaled to the prepared rate.
    float getEffectiveDampingCoefficientForTesting() const noexcept { return dampingCoefficient; }

    // Right-channel output of the last processSample() call (Dattorro's
    // right tap set, see outputTapRight*Ms). processSample() itself keeps
    // returning the LEFT output, so mono callers are unchanged; stereo
    // callers read this right after it. Output-only, like the left taps.
    float getLastRightOutput() const noexcept { return lastRightOutput; }

private:
    // Lagrange3rd (not Linear, unlike Phase 1's scratch tank) is required
    // here: the architecture doc calls out that this interpolation choice
    // must already match what Phase 3's pitch shifter needs (modulation-safe,
    // low coloration), so it's chosen now rather than switched later.
    using DelayLineType = juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd>;

    // Same hand-rolled Schroeder allpass structure as
    // ScratchSchroederTank::processAllpass, but with a per-stage feedback
    // gain field since the diffuser and tank stages here each use different
    // gains (rather than one shared constant).
    template <typename DelayType>
    struct AllpassStageOf
    {
        DelayType delayLine;
        float feedback = 0.0f;
    };

    using AllpassStage = AllpassStageOf<DelayLineType>;

    // Every recirculating tank line (allpass1, delay1, allpass2, delay2)
    // reads through a Thiran line (ModulatedDelayLineType, declared below).
    // Size scales the lengths to fractional values, and Lagrange3rd at a fractional read is a low-pass whose loss
    // compounds on every pass around the loop: measured plain-tank RT60 at
    // 16 kHz was 7.1 s at Size 1 but 3.8 s at 0.75 and 2.4 s at 0.5
    // (docs/dull-tone-research.md section 4.4). Thiran is flat in magnitude,
    // so the high end decays the same at every Size. The output taps are
    // the exception: they read Lagrange3rd mirrors (TankBranch::tapDelay1
    // etc.), see there.
    //
    // Infinite mode (see modDepthMs): each branch's allpass1 is the one
    // stage whose read delay gets modulated, and it uses first-order Thiran
    // (allpass) interpolation instead of Lagrange3rd -- Dattorro's own paper
    // recommends allpass interpolation for exactly these modulated tank
    // allpasses. Measured reason (DattorroTankTests.cpp's "Infinite: tail
    // does not decay" test, 2s burst then 30s silence, RMS of the last
    // second vs seconds 3-4): with Lagrange3rd every fractional read is a
    // mild lowpass (at a 0.5-sample fraction it nulls Nyquist entirely), so
    // a loop that otherwise loses nothing per pass bled high end on every
    // recirculation: -3.01dB at modDepthMs=0.5, and still -2.61dB even at
    // a 0.01ms (~0.44-sample) depth, vs -0.27dB with modulation off --
    // right at the test's 3dB bound regardless of depth. Thiran's magnitude
    // response is exactly flat, so the modulation only moves phase. At an
    // integer delay (Infinite off) JUCE's Thiran read returns
    // value2 + 0*(...) -- the same buffer sample Lagrange3rd's frac==1 read
    // returns -- so the default sound is unchanged (verified bit-for-bit
    // against the pre-Infinite tank during development, see the plan doc).
    // The rate here (<= ~0.0022 samples of delay change per sample) is far
    // below the "fast modulation" regime JUCE's Thiran docs warn about.
    //
    // Slice 2 adds two faster movers on these same lines. User Modulation at
    // 1 ms / 0.7 Hz changes the delay by up to ~0.0044 samples per sample.
    // A Size glide can move it much faster. The old 300 ms linear Size glide
    // (the historical worst case) moved branch B's allpass1 by 1.5 * 30.51 ms
    // in 300 ms, ~0.153 samples of delay per sample at any sample rate, i.e.
    // one integer crossing every ~6.5 samples. The current rate-limited glide
    // (defaultSizeGlideMaxRate) is far slower, but the stability argument
    // below holds for any rate:
    //  - JUCE's Thiran keeps the fractional part of the delay in
    //    [0.618, 1.618), so its one-pole coefficient satisfies |alpha| <= 0.236
    //    whatever the rate. Fast movement therefore cannot destabilise it.
    //  - The only cost of fast movement is a short transient each time the
    //    delay crosses an integer and alpha jumps; that transient decays by
    //    ~12.5 dB per sample (20 * log10 (0.236)).
    // That transient is measured as a click in DattorroTankSpaceTests' "Size
    // glide 1 -> 2 is click-free": the max sample delta during the glide is
    // compared with steady state (logged there, asserted <= 3x).
    using ModulatedDelayLineType = juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Thiran>;
    using ModulatedAllpassStage = AllpassStageOf<ModulatedDelayLineType>;

    // One cross-feeding tank branch: allpass -> delay -> damping -> allpass -> delay.
    // The *BaseSamples are the Size-1 lengths (rounded to whole samples, as
    // before Size existed); the *Samples are those times the applied Size,
    // set by applySize(). allpass1Samples is the unmodulated centre the
    // modulation offset is added to each sample.
    struct TankBranch
    {
        ModulatedAllpassStage allpass1;
        ModulatedDelayLineType delay1;
        float dampState = 0.0f;
        ModulatedAllpassStage allpass2;
        ModulatedDelayLineType delay2;

        // Lagrange3rd mirrors of delay1, allpass2's line and delay2, fed the
        // same samples and advanced in lockstep. Only the 14 output taps
        // read them (peekTap); the recirculating path reads the Thiran
        // lines above. A Thiran read carries one sample of state, so
        // peeking it at tap offsets would corrupt the loop, and the taps
        // stay on Lagrange so their sound is unchanged.
        DelayLineType tapDelay1;
        DelayLineType tapAllpass2;
        DelayLineType tapDelay2;

        float allpass1BaseSamples = 0.0f, delay1BaseSamples = 0.0f, allpass2BaseSamples = 0.0f, delay2BaseSamples = 0.0f;
        float allpass1Samples = 0.0f, delay1Samples = 0.0f, allpass2Samples = 0.0f, delay2Samples = 0.0f;
    };

    template <typename Stage>
    float processAllpass (float input, Stage& stage);
    float processDelay (float input, ModulatedDelayLineType& delay, DelayLineType& tapMirror);
    float processAllpass2 (float input, TankBranch& branch);
    float processBranch (float input, TankBranch& branch);

    // Non-consuming "peek" read at an absolute sample offset within a delay
    // line's own buffer, used by the output tap formula below. IMPORTANT:
    // DelayLineType::popSample's updateReadPointer=false only skips
    // advancing the line's *read pointer* -- passing an explicit
    // delayInSamples argument still calls setDelay() internally (see
    // juce_DelayLine.cpp), which overwrites the line's *configured* delay
    // used by every subsequent default-argument popSample() call, i.e. the
    // recirculating read in processDelay(). If peekTap() didn't restore the
    // original configured delay afterwards, it would silently corrupt the
    // tank's recirculating path on the very next sample -- exactly the kind
    // of regression this additive feature must not reintroduce.
    // Slice 2: the configured delay to restore is passed in (the branch's
    // current *Samples value) rather than read back with getDelay(). At an
    // integer delay the two are identical, but at the fractional delays
    // Size produces, getDelay()'s frac + int re-sum can round by an ulp and
    // the restore would drift.
    float peekTap (DelayLineType& delay, float offsetSamples, float configuredDelay);

    void prepareBranch (TankBranch& branch, const juce::dsp::ProcessSpec& monoSpec,
                         float allpass1Ms, float delay1Ms, float allpass2Ms, float delay2Ms);
    void resetBranch (TankBranch& branch);

    // Scales every tank line and output tap to `size` (see setSize()).
    // Only setDelay() calls and multiplies -- allocation-free.
    void applySize (float size);

    //==============================================================================
    // Input diffuser: 4 series allpass stages, mono, applied once before the
    // signal splits into the two tank branches.
    static constexpr int numDiffuserStages = 4;
    static constexpr std::array<float, numDiffuserStages> diffuserDelayMs { 4.7714f, 3.5947f, 12.7345f, 9.3081f };
    static constexpr std::array<float, numDiffuserStages> diffuserFeedback { 0.75f, 0.75f, 0.625f, 0.625f };

    // Tank branch A/B delay-length tables (ms), converted from Dattorro's
    // (1997) published sample lengths at the paper's 29761 Hz reference rate.
    static constexpr float branchAAllpass1Ms = 22.5798f;
    static constexpr float branchADelay1Ms   = 149.6259f;
    static constexpr float branchAAllpass2Ms = 60.4879f;
    static constexpr float branchADelay2Ms   = 125.0008f;

    static constexpr float branchBAllpass1Ms = 30.5090f;
    static constexpr float branchBDelay1Ms   = 141.6752f;
    static constexpr float branchBAllpass2Ms = 89.2451f;
    static constexpr float branchBDelay2Ms   = 106.2837f;

    // L_half for the RT60 mapping (see setDecaySeconds()): the gain is
    // applied on the B -> A and on the A -> B cross-feed, so one full loop
    // (branch A + branch B = 725.41 ms at Size 1) sees it twice. Each
    // application covers the mean branch length, A 357.69 ms and B
    // 367.71 ms -> 362.70 ms. Derived from the constants above, so it
    // cannot drift from them.
    static constexpr double halfLoopSeconds = 0.0005 * ((double) branchAAllpass1Ms + (double) branchADelay1Ms
                                                         + (double) branchAAllpass2Ms + (double) branchADelay2Ms
                                                         + (double) branchBAllpass1Ms + (double) branchBDelay1Ms
                                                         + (double) branchBAllpass2Ms + (double) branchBDelay2Ms);


    // User Modulation: full scale 1 ms (section 9.3), twice Infinite's
    // modDepthMs. 50 ms smoothing, the same ramp the processor's block-rate
    // smoothers use, so a knob move cannot step the depth.
    static constexpr float maxModulationDepthMs = 1.0f;
    static constexpr double modulationRampSeconds = 0.05;

    static constexpr float branchAllpass1Feedback = -0.7f;
    static constexpr float branchAllpass2Feedback = 0.5f;

    // Starting points, not final tuning (Phase 2 hasn't done empirical
    // tuning yet) — kept as named constants and exposed via setters above.
    //
    // Corrected from an earlier IIR::Filter::makeFirstOrderLowPass(8000Hz)
    // implementation, which was the wrong primitive entirely: Dattorro's
    // actual damping stage (verified against a reference port whose delay
    // lengths/coefficients match this class exactly -- see
    // louiscouka.com/code/datorro-reverb-implementation) is a plain one-pole
    // leaky integrator applied directly to the delay line's samples,
    // y[k] = damping*y[k-1] + (1-damping)*x[k], with damping ~= 0.0005 -- an
    // extremely light amount of smoothing (the recursive/previous-sample
    // term barely contributes). An 8000Hz IIR::Filter cutoff at 44.1kHz
    // corresponds to a leaky-integrator coefficient of roughly 0.32 -- over
    // 600x more aggressive than the reference value -- which was stripping
    // far more high-frequency content on every pass through the tank than
    // intended, making each recirculation sound like a duller, more
    // discrete "thud" instead of a bright, continuous wash (reported as
    // "sounds like a delay, not a reverb").
    //
    // Sample-rate note (audit fix 10): this value, like every Damping value,
    // is the coefficient at a 44.1 kHz reference rate; setDamping() rescales
    // it to c^(44100/fs) for other rates so the cutoff stays the same in Hz.
    static constexpr float defaultDampingCoefficient = 0.0005f;

    // Decay-gain history (the former fixed defaultDecayGain constant, removed
    // in slice 2): bumped from 0.5f to 0.7f, then walked back down to 0.6f during Phase 2
    // (plain, unshifted tank): a live listening pass after the 0.7f bump
    // reported still hearing distinct spaced-out echoes -- 0.7f means the
    // ~725ms full cross-feed round trip needs ~10 repeats to decay past
    // audibility, i.e. a long, clearly countable train of discrete repeats,
    // which made the discreteness *worse*, not better at the time.
    //
    // Re-raised during Phase 3/4's structural fix (see
    // docs/shimmer-reverb-implementation-plan.md): now that the pitch
    // shifter sits inside this exact recirculation path (ShimmerReverbEngine
    // shifts peekFeedbackSignal() before it re-enters via the two-argument
    // processSample() overload), the Phase 2 concern above doesn't transfer
    // directly -- each of those countable repeats is now progressively
    // pitched up rather than an identical-pitch echo, so more distinct
    // repeats surviving longer is closer to the intended ascending-shimmer
    // character than to Phase 2's "sounds like a delay" complaint.
    //
    // 0.8f was tried first and rejected by ShimmerReverbEngineTests' decay-
    // to-silence test: peak in the final second of an 8s silence window was
    // 0.00245, over the 1e-3 safety margin -- not unbounded runaway (the
    // separate 30s+ boundedness test still passed), but the tail genuinely
    // outlasts that test's window, i.e. real margin was gone. Settled on
    // 0.7f: still inside the architecture doc's documented 0.6-0.85 tuned
    // range, meaningfully higher than Phase 2/3's 0.6f, and re-verified
    // stable (bounded + decays to silence with real margin) with the
    // shifter in the loop via ShimmerReverbEngineTests before shipping.
    //
    // Slice 2 (2026-10-11): the fixed gain became Decay in seconds (see
    // setDecaySeconds()); defaultDecaySeconds = 7.0 s maps to g = 0.6993 at
    // Size 1, i.e. this history's 0.7f to within 0.1%. The golden-hash tests
    // reproduce 0.7f exactly via decaySecondsForGain (0.7f, 1.0f).

    // Default for the new independent shimmer-injection gain (see
    // setShimmerAmountGain()). 1.0f matches
    // ShimmerReverbEngine::defaultShimmerAmount's own default so "shimmer at
    // full strength" is the out-of-the-box behavior, same convention as
    // decayGain/dampingCoefficient's defaults mirroring their APVTS
    // parameter defaults.
    static constexpr float defaultShimmerAmountGain = 1.0f;

    // Structural-fix correction (docs/shimmer-reverb-implementation-plan.md's
    // Phase 8 note, 2026-08-18, second pass): caps how much of the tank's
    // recirculating budget the shimmer path can ever claim, so the COMBINED
    // total feedback gain reaching the tank (see processSample()) stays
    // bounded by decayGain alone -- the same ceiling Phase 4 already
    // validated safe (decayGain <= 0.85) -- regardless of shimmerAmountGain's
    // value. The first attempt at this fix (now corrected) let decayGain and
    // shimmerAmountGain add independently, so the EFFECTIVE combined loop
    // gain could reach decayGain + shimmerAmountGain (e.g. ~1.7 at
    // defaults) -- well past the validated-safe ceiling, kept only
    // technically bounded by SafetyLimiter's hard clipping, which is exactly
    // what produced the reported "oscillating, unnatural, psychedelic"
    // character (a feedback loop with gain > 1 constantly getting caught and
    // clipped, not a smooth reverb tail).
    //
    // Raised 0.5f -> 0.85f, 2026-08-21, after an ear pass with the 0.5f cap
    // (plus the by-then-fixed Width leak, see ShimmerReverbEngine.cpp) found
    // the shimmer character sustained noticeably shorter than commercial
    // shimmer reverbs even with Feedback/Shimmer Amount/Mix all at their
    // maximum. The crossfade's gain-safety property (plainWeight +
    // shimmerWeight == 1.0 exactly, always) holds for ANY value up to 1.0,
    // not just 0.5 -- the cap's only real job is reserving *some* budget for
    // the plain path so full geometric pitch-compounding ("chipmunk") can't
    // completely take over at shimmerAmount's maximum, not gain safety
    // itself. 0.85f mirrors decayGain's own validated-safe ceiling
    // (Phase 4's decayGain <= 0.85f) as a reasoned upper bound, still leaving
    // 15% of the budget on the plain path at shimmerAmount's maximum. Not
    // exhaustively ear-tuned beyond this one pass; may need revisiting.
    //
    // "Shimmer Sustain" task: promoted from a compile-time constant to a
    // plain, runtime-adjustable instance member (see setMaxShimmerBlendWeight()
    // below) so the user can directly control how long the shimmer layer
    // itself sustains, independent of decayGain (Decay) and
    // shimmerAmountGain (Shimmer Amount). The safety argument above --
    // shimmerWeight + plainWeight == 1.0 exactly, for ANY value in [0, 1] --
    // holds unchanged regardless of who sets this value or when.
    float maxShimmerBlendWeight = 0.85f;

    // Freeze-time shimmerWeight cap (2026-08-22): crossfades
    // maxShimmerBlendWeight's effective value from 0.85f (freezeAmount=0.0f,
    // bit-identical to the pre-existing formula) toward this smaller target
    // as freezeAmount goes 0->1 -- see processSample()'s
    // effectiveMaxShimmerBlendWeight. NOT the same fix as the first attempt
    // at this (reverted -- see git history / Engram topic
    // architecture/millenia-freeze), which crossfaded the cap all the way to
    // 0.0f (plainWeight->1.0 at full freeze) and broke this file's own
    // 3-minute freeze-boundedness test: that plainWeight=1.0 configuration
    // is provably unstable at frozenDecayGain's near-unity decay (peak
    // exceeded the 10.0 safety bound within ~1 minute), because the
    // shimmerWeight/plainWeight blend turns out to double as what keeps the
    // tank's own two-branch cross-feed resonance detuned/bounded at that
    // decay, not just as the shimmer-character knob. A separate diagnostic
    // (ShimmerReverbEngineTests.cpp's "Freeze = 1.0's actual sustained tail")
    // found the ORIGINAL 0.85f cap causes a different, also-real problem at
    // full freeze: comb filtering between the tank's direct feedbackFromB and
    // the separately-delayed (via PitchShifter's own ~80ms internal delay
    // line) shimmer-path copy measurably bleeds energy every pass, which is
    // invisible at ordinary (<=0.85) decayGain (masked by its own much
    // larger attenuation) but becomes the dominant, audible ("still finishes
    // soon, oscillates, sometimes sounds like a motor") decay mechanism at
    // Freeze's near-unity decay.
    //
    // Swept against both this file's 3-minute freeze-boundedness test AND
    // ShimmerReverbEngineTests.cpp's 15s decay diagnostic (2026-08-22), one
    // value at a time, decay measured in dB over that diagnostic's 15s
    // window (baseline at the unmodified 0.85f cap: -6.7dB):
    //   0.6f  -> -7.69dB (WORSE than baseline -- stable)
    //   0.4f  -> -7.74dB (WORSE than baseline -- stable)
    //   0.2f  -> -7.45dB (worse than baseline -- stable)
    //   0.05f -> -5.19dB (better than baseline -- stable)
    //   0.02f -> -3.11dB (much better -- stable)
    //   0.01f  -> -1.94dB (much better -- stable over the committed 3-minute
    //           test AND a 10-MINUTE extended run)
    //   0.007f -> -1.53dB (marginally better than 0.01f on the SHORT 3-minute
    //           test -- but FAILS the 10-minute extended run: 40055 assertion
    //           failures. This is the important finding: the instability
    //           cliff is not a single sharp point catchable by any fixed-
    //           duration test -- there is a real band (roughly 0.007f-0.01f)
    //           where a SHORT test gives false confidence and only a longer
    //           run reveals the slow-building runaway. Do not trust a
    //           candidate here without re-running at least a 10-minute
    //           boundedness check, not just the committed 3-minute one.
    //   0.005f -> UNSTABLE even on the short test: 8045 assertion failures,
    //           peak blew past the 10.0 safety bound almost immediately.
    // Also tried and found NOT to help (2026-08-22, second investigation):
    // replacing the shifter's grain machinery with a plain fixed-delay tap at
    // ratio==1.0 (sidesteps grain-hop/alignment-search artifacts entirely) --
    // tested at short (0.2-5ms), matched (80ms, i.e. baseDelaySamples), and
    // long (110ms) tap lengths, both alone (shimmerWeight restored to 0.85f)
    // and combined with the 0.01f weight fix above. Short taps made decay
    // WORSE (-9.9dB, worse than doing nothing); matched/long taps reproduced
    // the same numbers as the normal grain machinery (~-6.7dB alone, ~-1.94dB
    // combined with 0.01f) -- i.e. no measurable effect either way. The
    // decay/oscillation is NOT caused by the grain mechanism specifically,
    // only by shimmerWeight itself (see the sweep above) -- this rules out
    // "just bypass the grains" as a free additional win.
    // The weight/decay relationship is NOT monotonic -- decay gets WORSE than
    // the 0.85f baseline through the 0.2f-0.6f range before improving sharply
    // below ~0.05f, consistent with genuine comb-filtering interference
    // (whose depth depends on the specific phase relationship between the two
    // summed paths at a given weight, not simply "more weight = more loss")
    // rather than a simple monotonic gain trade-off. 0.01f is chosen as the
    // most aggressive value verified safe over a 10-minute run, not just a
    // convenient round number -- see the 0.007f row above for why shorter
    // verification would have been misleading here.
    static constexpr float frozenMaxShimmerBlendWeight = 0.01f; // see comment above for the swept numbers behind this value

    // Phase 9 Freeze (see docs/shimmer-reverb-implementation-plan.md): the
    // near-unity decayGain target while Freeze is engaged, per the plan's
    // committed mechanism (a) -- "pin decayGain to unity (or just under,
    // e.g. 0.999f, to sidestep an exact-1.0 edge case)". Deliberately NOT
    // 1.0f: at exactly 1.0 the tank's cross-feed sum (see processSample())
    // would recirculate its own past output with zero loss on every single
    // pass, which is an idealized-only case that real floating-point
    // accumulation (denormal-adjacent tiny errors, the diffuser's own
    // allpass gain, damping's leaky-integrator rounding) can push either
    // side of -- 0.999f keeps the loop provably strictly-decaying-toward-
    // its-own-past-energy in the mathematical sense (a genuine, if
    // extremely slow, contraction) while still reading as "indefinitely
    // sustained" on any human timescale (each recirculation loses only
    // 0.1% of its prior amplitude, i.e. a -60dB decay would take thousands
    // of tank round-trips -- see DattorroTankTests.cpp's freeze-specific
    // stability test for the actual measured numbers).
    static constexpr float frozenDecayGain = 0.999f;

    //==============================================================================
    // Infinite mode (see setInfiniteAmount()). Every piece below is scaled
    // by the ramped infinite amount and collapses to an exact no-op at 0.0f,
    // so the default sound stays bit-identical (not merely "close").

    // Ramp time for the raw 0/1 toggle, sample-accurate regardless of host
    // block size (same reasoning as LoopCapture::loopFreezeRampSeconds; long
    // enough here that the decay/modulation/level changes glide instead of
    // stepping).
    static constexpr double infiniteRampSeconds = 0.2;

    // (a) Unlike frozenDecayGain's deliberate 0.999f, Infinite pins decay to
    // EXACTLY 1.0: frozenDecayGain's "strict contraction" argument does not
    // apply here, because energy is bounded by the level controller (c)
    // instead of by the decay gain, and anything below 1.0 would make the
    // tail fade, which is exactly what Infinite must not do.
    static constexpr float infiniteDecayGain = 1.0f;

    // (b) The bare tank at near-unity decay with plainWeight ~1.0 is
    // empirically unstable on long runs (peak > 10 within ~1 minute, see
    // frozenMaxShimmerBlendWeight's comment) -- the suspected cause is an
    // unbroken, perfectly static resonance: with fixed integer delays the
    // figure-eight loop's modes sit at exactly the same frequencies every
    // pass, so any energy that lands on one keeps reinforcing in phase.
    // Dattorro's original design modulates the tank allpasses for exactly
    // this reason (his paper calls for ~16 samples' excursion at 29.8 kHz,
    // i.e. ~0.5 ms), which smears those modes so no single one can build up
    // coherently. Applied to allpass1 of BOTH branches with incommensurate
    // rates and a 90-degree phase offset so the two branches never detune
    // in lockstep. allpass1's line is Thiran (see ModulatedDelayLineType), so
    // the fractional, per-sample-changing read delay keeps a flat magnitude.
    static constexpr float modDepthMs = 0.5f;
    static constexpr float modRateHzA = 0.5f;
    static constexpr float modRateHzB = 0.7f;
    static constexpr float modPhaseOffsetB = juce::MathConstants<float>::halfPi; // 90 degrees

    // (c) Unity decay plus continuous fresh input is a pure integrator of
    // energy -- every new sample adds to a loop that never loses anything,
    // so the level grows without limit (the 10.0-bound tests elsewhere in
    // this file would only catch it minutes late). An envelope follower on
    // |feedbackFromB| (fast-ish attack, slow release, so it reacts to a
    // loud new input but does not pump on the tail's own peaks) drives a
    // target gain min(1, levelCeiling / env), itself one-pole smoothed over
    // levelGainSmoothingSeconds, which multiplies BOTH cross-feed terms.
    // Below the ceiling the gain is exactly 1.0 (truly infinite tail);
    // above it the loop becomes a gentle leveler instead of an integrator.
    // Not the in-loop SafetyLimiter (memoryless soft-clip, which would add
    // distortion every pass at this sustained level); this is a slow
    // automatic gain control, transparent to the waveform.
    //
    // Tuned 2026-10-02 against the Infinite tests (T2 = DattorroTankTests'
    // 180s continuous-noise bound, plainWeight=1.0; T3 = 2s burst then 30s
    // silence, last second vs seconds 3-4; T4 = second burst raises the
    // sustained level; T5 = ShimmerReverbEngineTests' 180s full-engine
    // bound; all at 44.1kHz, 512-sample blocks, +-0.3 uniform noise; both
    // T2 and T5 must stay <= 2.0). Format: ceiling/attack/release/gain-tau,
    // modDepthMs -> T2 peak (first 10s, after 10s) | T3 | T4 | T5 peak.
    // With the allpass1 lines still on Lagrange3rd interpolation:
    //   0.5/0.05/0.5/0.1,  0.5   -> 2.677, 3.143 | -3.01dB | +2.62dB  (FAIL T2, T3 at the bound)
    //   0.5/0.01/0.5/0.02, 0.5   -> 2.120, 2.429 | -3.01dB | +2.62dB  (faster controller: T3 unchanged)
    //   0.5/0.05/0.5/0.1,  0.0   -> 2.662, 2.863 | -0.27dB | +1.77dB  (no modulation: T3 fine -> loss is the interpolation)
    //   0.5/0.05/0.5/0.1,  0.25  -> 2.485, 3.236 | -2.92dB | +2.54dB
    //   0.5/0.05/0.5/0.1,  0.1   -> 2.784, 3.062 | -2.85dB | +2.58dB
    //   0.5/0.05/0.5/0.1,  0.05  -> 2.784, 3.098 | -2.93dB | +2.58dB
    //   0.5/0.05/0.5/0.1,  0.02  -> 2.490, 3.012 | -2.63dB | +2.50dB
    //   0.5/0.05/0.5/0.1,  0.01  -> 2.375, 3.152 | -2.61dB | +2.42dB
    //   0.3/0.05/0.5/0.1,  0.5   -> 1.675, 2.166 | -3.10dB | +2.96dB
    //   0.3/0.01/0.5/0.02, 0.5   -> 1.307, 1.832 | -3.06dB | +3.16dB
    //   0.25/0.01/0.5/0.02, 0.5  -> 1.174, 1.616 | -3.10dB | +3.43dB
    // i.e. no depth or time constant got T3 off the 3dB bound -- fixed
    // structurally instead by switching allpass1 to Thiran (see
    // ModulatedDelayLineType). After that switch:
    //   0.5/0.05/0.5/0.1,  0.5   -> 2.343, 3.037 | -0.23dB | +1.74dB | T5 2.689  (FAIL T2, T5)
    //   0.3/0.05/0.5/0.1,  0.5   -> 1.591, 1.884 | -0.32dB | +1.90dB | T5 1.831  (passes, ~6-9% margin)
    //   0.3/0.01/0.5/0.02, 0.5   -> 1.324, 1.576 | -0.23dB | +1.01dB
    //   0.25/0.01/0.5/0.02, 0.5  -> 1.214, 1.405 | -0.22dB | +1.42dB
    //   0.25/0.05/0.5/0.1, 0.5   -> 1.409, 1.677 | -0.30dB | +2.34dB | T5 1.644  (CHOSEN)
    //   0.2/0.05/0.5/0.1,  0.5   -> 1.299, 1.457 | -0.29dB | +2.70dB | T5 1.378
    // 0.25 keeps the specified time constants and depth, gives ~16-18%
    // margin under 2.0 on both long tests, and is only ~2dB quieter than
    // 0.2 would have been; 0.2 was the safer-but-quieter alternative.
    // Peak-to-ceiling ratio is ~6.5x because levelCeiling bounds the mean
    // |feedbackFromB|, while the output sums seven taps on top of that.
    static constexpr float levelCeiling = 0.25f;
    static constexpr float levelAttackSeconds = 0.05f;
    static constexpr float levelReleaseSeconds = 0.5f;
    static constexpr float levelGainSmoothingSeconds = 0.1f;

    // (c2) Hold-level rider (2026-11-15, audit fix 8). The rider above only
    // CUTS, so a tail below the ceiling was left to whatever the loop did
    // (swell to ~-14 dB from a quiet source, or decay to nothing at small
    // shifts). With Infinite on the tail must hold the level it was played
    // at. While input plays, a target T tracks a mean-|x| envelope of the
    // OUTPUT taps (mean of the left and right sets). Once the INPUT envelope
    // has stayed under holdInputGate for holdLatchSeconds T is latched, and
    // a two-sided regulator steers the envelope back to T:
    //   g = clamp (gI * (T / env)^holdProportionalExponent, holdGainMin, holdGainMax)
    // gI is a slow log-domain integrator (holdIntegralSeconds, clamped to the
    // same bounds = anti-windup, and not integrated upward while the ceiling
    // cut is active) that removes the steady-state error. The proportional
    // exponent stays below 1 because the plant is an integrator in the log
    // domain with a one-pass delay. The boost bound is small on purpose: g
    // scales the loop gain on every pass, a +12 dB cap would run away. Boost
    // is scaled by (1 - freezeAmount); the cut (g < 1) is kept, and the
    // ceiling cut (levelCeiling, on feedbackFromB) always wins over a boost.
    // T is fixed at latch time and never re-tracks a decayed tail, so the
    // noise floor is never amplified: boost is also off when env < T *
    // holdBoostFloorRatio, and a dead-silent start has nothing to latch.
    // Input resuming above the gate unlatches and T re-tracks;
    // infiniteAmount reaching 0 resets everything. Updated every
    // holdUpdateInterval samples (log2/exp2 are not per-sample).
    //
    // Why the OUTPUT taps and not feedbackFromB (which the ceiling cut uses):
    // right after a burst the energy is unevenly spread over the lines, so
    // output/feedbackFromB drifts by ~3 dB while the tail settles. A target
    // captured on feedbackFromB held a tail 3.4 dB below the output level
    // just after the latch (tank probe, weight 0.55, rho 1.0). For the same
    // reason T is NOT clamped to levelCeiling (different units); the cut
    // always wins in processSample()'s min() instead.
    //
    // Tuned 2026-11-15 on the Infinite hold probes (DattorroTankTests: 7
    // coherent-copy cases + release/re-engage/Freeze; ShimmerReverbEngine-
    // CascadeTests: 9 engine cases). L0 = output RMS over 2.3-3.3 s, "dev" =
    // worst RMS deviation from L0 at 10-15/30-35/55-60 s, "win" = worst 1 s
    // RMS window above L0 (bounds: dev 2 dB, win 3 dB):
    //   env 0.5 s on feedbackFromB, k 0.25, latch 0.3 -> tank quiet dev -3.5 dB (see above)
    //   env 0.15 s on output, k 0.25, latch 0.3 -> tank dev -1.7 / win 1.6; engine +0.5 st noise
    //                                              dev +2.2 / win 5.5 (T taken at the transient peak)
    //   same, gMax 1.2 or tau 10 s                  -> engine win still 5.2 / 5.5 (no help; tau 20 s: chord -3.4 dB)
    //   latch 0.5, k 0.25                           -> engine only +0.5 st noise win 4.0
    //   latch 0.8, k 0.25                           -> engine all pass; tank win 3.5 / 3.2 (T taken late, tail still swelling)
    //   latch 0.8, k 0.5                            -> engine dev <= 1.4 / win <= 2.1; tank dev 0.2 / win 2.5
    //   latch 0.5, k 0.5 (CHOSEN)                   -> engine dev <= 1.3 (2.5 on the +12 st chord) / win <= 2.4;
    //                                                  tank dev <= 1.0 / win <= 1.5
    //   latch 0.5, k 0.7                            -> same quality, chord -2.3; not worth the extra loop gain
    static constexpr float holdInputGate = 3.1623e-4f;       // -70 dBFS
    static constexpr float holdInputEnvelopeSeconds = 0.05f; // input follower
    static constexpr float holdLatchSeconds = 0.5f;          // input quiet this long => latch T
    static constexpr float holdEnvelopeSeconds = 0.15f;      // symmetric mean-|x| follower of the output taps
    static constexpr float holdProportionalExponent = 0.5f;  // k
    static constexpr float holdGainMin = 0.5f;
    static constexpr float holdGainMax = 1.41f;              // ~ +3 dB
    static constexpr float holdIntegralSeconds = 5.0f;       // tau of gI
    static constexpr float holdBoostFloorRatio = 1.0e-3f;    // no boost when env < T * this
    static constexpr float holdMinTarget = 1.0e-6f;          // below this there is nothing to latch
    static constexpr int holdUpdateInterval = 32;

    // Real Dattorro (1997) output tap formula -- replaces an earlier
    // ad-hoc scheme (a dominant 0.5f*(tankA_out+tankB_out) "main path" plus
    // small extra peeks) that still let the two full-branch-length taps
    // dominate the output, which is exactly why it kept sounding like
    // discrete echoes no matter how much decay/damping/extra-tap tuning was
    // applied. This is the paper's actual mono-equivalent output mix
    // (its published left-channel formula; the right-channel set follows
    // below), verified against a reference port whose delay lengths and
    // diffusion/decay coefficients already match this class exactly (see
    // louiscouka.com/code/datorro-reverb-implementation): seven taps of
    // roughly equal weight with alternating signs, summed and scaled by
    // outputScale -- no single tap dominates, unlike the old scheme.
    // Offsets converted from the reference's native sample counts to
    // milliseconds (same 29761 Hz convention as every other delay length in
    // this class) so they scale correctly at any runtime sample rate.
    static constexpr float outputTapBDelay1aMs  = 8.9366f;   // dl[5] tap +266
    static constexpr float outputTapBDelay1bMs  = 99.9295f;  // dl[5] tap +2974
    static constexpr float outputTapBAllpass2Ms = 64.2743f;  // dl[6] tap +1913, negative sign
    static constexpr float outputTapBDelay2Ms   = 67.0662f;  // dl[7] tap +1996
    static constexpr float outputTapADelay1Ms   = 66.8646f;  // dl[1] tap +1990, negative sign
    static constexpr float outputTapAAllpass2Ms = 6.2827f;   // dl[2] tap +187, negative sign
    static constexpr float outputTapADelay2Ms   = 35.8180f;  // dl[3] tap +1066, negative sign
    static constexpr float outputScale = 0.6f;

    // Dattorro's right-channel tap set (2026-10-11, docs/reverb-space-
    // research.md section 8.1): the paper's mirror of the left set above,
    // reading the opposite branch's nodes, converted the same way (paper
    // samples @ 29761 Hz -> ms) and scaled by the same outputScale. Without
    // it the tail was mono (L == R), the main "sounds small" cause found by
    // that research. Signs follow the paper; every offset fits inside its
    // line (e.g. 121.87 ms < branchADelay1Ms).
    static constexpr float outputTapRightADelay1aMs  = 11.8612f;  // node 24_30 +353
    static constexpr float outputTapRightADelay1bMs  = 121.8709f; // node 24_30 +3627
    static constexpr float outputTapRightAAllpass2Ms = 41.2620f;  // node 31_33 -1228
    static constexpr float outputTapRightADelay2Ms   = 89.8155f;  // node 33_39 +2673
    static constexpr float outputTapRightBDelay1Ms   = 70.9318f;  // node 48_54 -2111
    static constexpr float outputTapRightBAllpass2Ms = 11.2563f;  // node 55_59 -335
    static constexpr float outputTapRightBDelay2Ms   = 4.0657f;   // node 59_63 -121

    // Slice 2: the 14 tap offsets as one table, so applySize() can scale
    // them in a loop. Order = the order processSample() sums them in.
    enum OutputTap
    {
        tapBDelay1a, tapBDelay1b, tapBAllpass2, tapBDelay2, tapADelay1, tapAAllpass2, tapADelay2,
        tapRightADelay1a, tapRightADelay1b, tapRightAAllpass2, tapRightADelay2, tapRightBDelay1, tapRightBAllpass2, tapRightBDelay2,
        numOutputTaps
    };

    static constexpr std::array<float, numOutputTaps> outputTapMs {
        outputTapBDelay1aMs, outputTapBDelay1bMs, outputTapBAllpass2Ms, outputTapBDelay2Ms,
        outputTapADelay1Ms, outputTapAAllpass2Ms, outputTapADelay2Ms,
        outputTapRightADelay1aMs, outputTapRightADelay1bMs, outputTapRightAAllpass2Ms, outputTapRightADelay2Ms,
        outputTapRightBDelay1Ms, outputTapRightBAllpass2Ms, outputTapRightBDelay2Ms
    };

    std::array<AllpassStage, numDiffuserStages> diffuserStages;
    TankBranch branchA, branchB;

    // dampingReference is what setDamping() was given (coefficient at
    // dampingReferenceRate); dampingCoefficient is the per-sample pole
    // processBranch() actually uses, derived by updateEffectiveDamping().
    static constexpr double dampingReferenceRate = 44100.0;
    float dampingReference = defaultDampingCoefficient;
    double dampingSampleRate = dampingReferenceRate;
    float dampingCoefficient = defaultDampingCoefficient;
    void updateEffectiveDamping() noexcept;
    float shimmerAmountGain = defaultShimmerAmountGain;

    // Blend law (see setShimmerBlendLaw()). 0.0f default = the linear law,
    // bit-identical to the pre-2026-10-24 tank.
    float shimmerEqualPowerAmount = 0.0f;

    // Decay (see setDecaySeconds()). decayGain is derived, recomputed at the
    // top of processSample() whenever decayGainDirty is set (a new Decay, or
    // a Size step -- every sample while Size glides, one std::pow each,
    // only while Size glides). Per sample rather than per block so g
    // tracks the line lengths exactly and RT60 cannot wobble mid-glide.
    float decaySeconds = defaultDecaySeconds;
    float decayGain = decayGainFor (defaultDecaySeconds, defaultSize);
    bool decayGainDirty = true;

    // Size (see setSize()): sizeGlide is the per-sample rate-limited glide,
    // appliedSize the value the lines were last scaled to.
    SizeGlide sizeGlide;
    float appliedSize = defaultSize;

    // Modulation (see setModulation()): 0..1, ramped per sample;
    // userModDepthSamples is maxModulationDepthMs at the live sample rate.
    juce::SmoothedValue<float> smoothedModulation { defaultModulation };
    float userModDepthSamples = 0.0f;

    // Phase 9 Freeze crossfade weight (see setFreezeAmount() and
    // frozenDecayGain above); 0.0f default means processSample()'s
    // effectiveDecayGain equals the live decayGain exactly, i.e. no
    // behavior change until a caller actually engages Freeze.
    float freezeAmount = 0.0f;

    // Infinite mode state (see setInfiniteAmount() and the infinite*/mod*/
    // level* constants above). All reset in prepare()/reset().
    juce::SmoothedValue<float> smoothedInfiniteAmount;
    float modDepthSamples = 0.0f;
    float modPhaseA = 0.0f;                  // radians; B starts at modPhaseOffsetB
    float modPhaseB = 0.0f;
    float modPhaseIncrementA = 0.0f;
    float modPhaseIncrementB = 0.0f;
    float levelEnvelope = 0.0f;
    float levelGain = 1.0f;
    float levelAttackCoeff = 0.0f;
    float levelReleaseCoeff = 0.0f;
    float levelGainCoeff = 0.0f;

    // Hold-level rider state (see the hold* constants). holdRegulatorGain is
    // exactly 1.0f whenever the rider is inactive.
    void updateHoldRegulator (float infiniteAmount);
    float inputEnvelope = 0.0f;
    float holdEnvelope = 0.0f;
    float lastOutputAbs = 0.0f;          // 0.5 * (|left| + |right|) of the previous sample
    float holdInputCoeff = 0.0f;
    float holdEnvelopeCoeff = 0.0f;
    float holdIntegralStep = 0.0f;       // holdUpdateInterval / (fs * tau)
    int holdLatchSamples = 0;
    int holdQuietSamples = 0;
    int holdCounter = 0;
    bool holdLatched = false;
    float holdTarget = 0.0f;
    float holdLog2Target = 0.0f;
    float holdLog2Integral = 0.0f;
    float holdRegulatorGain = 1.0f;

    // Figure-eight cross-feed: branch B's output from the previous sample,
    // fed back into branch A's input this sample by default (via the
    // single-arg processSample() overload above). Also readable externally
    // via peekFeedbackSignal() so ShimmerReverbEngine can pitch-shift this
    // exact signal before it's fed back in through the two-argument
    // processSample() overload, instead of running a separate, weaker
    // parallel feedback path (see
    // docs/shimmer-reverb-implementation-plan.md's Phase 3/4 correction
    // note).
    float feedbackFromB = 0.0f;

    // Output tap offsets in samples at the live sample rate: the Size-1
    // values from prepare(), and those times the applied Size.
    std::array<float, numOutputTaps> outputTapBaseSamples {};
    std::array<float, numOutputTaps> outputTapSamples {};

    // See getLastRightOutput().
    float lastRightOutput = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DattorroTank)
};
