#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "UI/MilleniaLookAndFeel.h"

//==============================================================================
class MilleniaAudioProcessorEditor  : public juce::AudioProcessorEditor
{
public:
    MilleniaAudioProcessorEditor (MilleniaAudioProcessor&);
    ~MilleniaAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // A slider plus its caption label, laid out together as one knob cell.
    struct Knob { juce::Slider* slider; juce::Label* label; };

    static constexpr int numHeroes = 4, numGroups = 4;

    // What fills the bottom row of a hero panel, under its knob.
    enum class HeroExtra { presetChips, note, bypass };

    // One hero panel: its title, knob, bottom-row content and the geometry
    // computed in resized() and reused by paint(). `note` is used by
    // HeroExtra::note only. Reordering the table cannot misplace the extras.
    struct HeroPanel
    {
        juce::String title;
        Knob knob;
        HeroExtra extra;
        juce::Label* note;
        juce::Rectangle<int> panelBounds, titleBounds;
    };

    // A toggle in a fine-bar group header, with its width.
    struct HeaderToggle { juce::ToggleButton* button; int width; };

    // One fine-bar group. headerToggles are listed left to right and
    // right-aligned in the header. dividerX is the x of the divider left of
    // the group (0 = none).
    struct FineGroup
    {
        juce::String title;
        std::vector<Knob> knobs;
        std::vector<HeaderToggle> headerToggles;
        juce::Rectangle<int> titleBounds;
        int dividerX = 0;
    };

    void configureRotary (juce::Slider& slider, juce::Label& label, const juce::String& labelText,
                          bool hero = false, juce::Colour accent = MilleniaColours::aqua);
    void configureNote (juce::Label& note, const juce::String& text);
    void layoutKnob (juce::Rectangle<int> cell, const Knob& knob, int knobSize);
    void updatePresetHighlight();

    MilleniaAudioProcessor& audioProcessor;

    MilleniaLookAndFeel milleniaLnf;

    // Layout tables (filled once in the constructor) and the geometry
    // computed in resized() and reused by paint().
    juce::Rectangle<int> headerBounds, finePanelBounds;
    std::array<HeroPanel, numHeroes> heroPanels {};
    std::array<FineGroup, numGroups> fineGroups {};

    // One-line muted notes under the Decay and Size knobs.
    juce::Label decayNote, sizeNote;

    juce::Slider pitchShiftSlider, decaySlider, shimmerAmountSlider, shimmerFeedbackSlider, shimmerToneSlider, dampingSlider, widthSlider, mixSlider, freezeSlider, loopLengthSlider, loopMixSlider;
    juce::Slider preDelaySlider, lowCutSlider, highCutSlider, airSlider, sizeSlider, modulationSlider;
    juce::Label  pitchShiftLabel,  decayLabel,  shimmerAmountLabel,  shimmerFeedbackLabel,  shimmerToneLabel,  dampingLabel,  widthLabel,  mixLabel,  freezeLabel,  loopLengthLabel,  loopMixLabel;
    juce::Label  preDelayLabel,  lowCutLabel,  highCutLabel,  airLabel,  sizeLabel,  modulationLabel;

    // Shows the slider tooltips (e.g. the Decay RT60 ceiling note).
    juce::TooltipWindow tooltipWindow { this };
    juce::ToggleButton bypassButton { "Bypass" };

    // Quick full-freeze toggle in the Hold group header. Not APVTS-attached:
    // like the pitch presets it only drives an attached slider (freezeSlider),
    // never the processor. Checking remembers the dial's value and jumps it to
    // 1.0; unchecking restores the remembered value. Manual drags of
    // freezeSlider are deliberately not tracked afterwards.
    juce::ToggleButton freezeQuickToggle { "Freeze" };
    float freezeValueBeforeQuickToggle = 0.0f;

    // APVTS-attached bool toggles (see ParamIDs::infinite / formantCorrection).
    juce::ToggleButton infiniteToggle { "Infinite" };
    juce::ToggleButton formantCorrectionToggle { "Formant" };

    juce::TextButton presetNeg12Button { "-12" };
    juce::TextButton preset0Button  { "0" };
    juce::TextButton preset7Button  { "+7" };
    juce::TextButton preset12Button { "+12" };
    juce::TextButton preset19Button { "+19" };

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;

    std::unique_ptr<SliderAttachment> pitchShiftAttachment;
    std::unique_ptr<SliderAttachment> decayAttachment;
    std::unique_ptr<SliderAttachment> shimmerAmountAttachment;
    std::unique_ptr<SliderAttachment> shimmerFeedbackAttachment;
    std::unique_ptr<SliderAttachment> shimmerToneAttachment;
    std::unique_ptr<SliderAttachment> dampingAttachment;
    std::unique_ptr<SliderAttachment> widthAttachment;
    std::unique_ptr<SliderAttachment> mixAttachment;
    std::unique_ptr<SliderAttachment> freezeAttachment;
    std::unique_ptr<ButtonAttachment> bypassAttachment;
    std::unique_ptr<ButtonAttachment> infiniteAttachment;
    std::unique_ptr<ButtonAttachment> formantCorrectionAttachment;

    // Phase 10 Loop Freeze / Loop Mix.
    std::unique_ptr<SliderAttachment> loopLengthAttachment;
    std::unique_ptr<SliderAttachment> loopMixAttachment;

    // Slice 1 space controls (docs/reverb-space-research.md section 8.5).
    std::unique_ptr<SliderAttachment> preDelayAttachment;
    std::unique_ptr<SliderAttachment> lowCutAttachment;
    std::unique_ptr<SliderAttachment> highCutAttachment;
    std::unique_ptr<SliderAttachment> airAttachment;

    // Slice 2 (docs/reverb-space-research.md section 9.4).
    std::unique_ptr<SliderAttachment> sizeAttachment;
    std::unique_ptr<SliderAttachment> modulationAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MilleniaAudioProcessorEditor)
};
