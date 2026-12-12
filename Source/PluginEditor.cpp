#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    constexpr int windowWidth  = 1120;
    constexpr int windowHeight = 500;

    // Layout metrics, in pixels.
    constexpr int outerMarginX = 24, outerMarginY = 20;
    constexpr int panelGap       = 14;   // between header, hero panels and fine bar
    constexpr int headerHeight   = 36;
    constexpr int finePanelHeight = 140;
    constexpr float panelCornerRadius = 12.0f;

    // Hero panels.
    constexpr int heroInsetX = 16, heroInsetY = 14;
    constexpr int heroTitleHeight = 14, heroTitleGap = 8;
    constexpr int heroBottomRowHeight = 28;   // chips / note / Bypass under the knob
    constexpr int heroKnobSize = 120, heroCaptionHeight = 18;
    constexpr int chipGap = 5, chipMaxWidth = 44, chipHeight = 26, numChips = 5;
    constexpr int bypassWidth = 84, bypassHeight = 28;

    // Fine bar.
    constexpr int fineInsetX = 18, fineInsetY = 14;
    constexpr int groupDividerGap = 22;      // space right of a group divider
    constexpr int groupHeaderHeight = 20, groupHeaderGap = 4;
    constexpr int headerToggleGap = 5;
    constexpr int fineKnobSize = 52, fineCaptionHeight = 14;
    // Header toggle widths, sized to their label text.
    constexpr int formantToggleWidth = 62, freezeToggleWidth = 52, infiniteToggleWidth = 62;

    juce::Font captionFont (float size, float kerning)
    {
        return juce::Font (juce::FontOptions (size, juce::Font::bold)).withExtraKerningFactor (kerning);
    }

    float textWidth (const juce::Font& font, const juce::String& text)
    {
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (font, text, 0.0f, 0.0f);
        return glyphs.getBoundingBox (0, -1, true).getWidth();
    }
}

//==============================================================================
MilleniaAudioProcessorEditor::MilleniaAudioProcessorEditor (MilleniaAudioProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p)
{
    setLookAndFeel (&milleniaLnf);

    // Layout tables: titles, knobs and per-panel extras live side by side so
    // resized() and paint() never rely on a matching index across arrays.
    heroPanels = {{
        { "Pitch",  { &pitchShiftSlider, &pitchShiftLabel }, HeroExtra::presetChips, nullptr },
        { "Decay",  { &decaySlider,      &decayLabel },      HeroExtra::note,        &decayNote },
        { "Size",   { &sizeSlider,       &sizeLabel },       HeroExtra::note,        &sizeNote },
        { "Output", { &mixSlider,        &mixLabel },        HeroExtra::bypass,      nullptr },
    }};

    fineGroups[0] = { "Shimmer",
                      { { &shimmerAmountSlider, &shimmerAmountLabel }, { &shimmerFeedbackSlider, &shimmerFeedbackLabel },
                        { &shimmerToneSlider, &shimmerToneLabel } },
                      { { &formantCorrectionToggle, formantToggleWidth } } };
    fineGroups[1] = { "Space",
                      { { &preDelaySlider, &preDelayLabel }, { &dampingSlider, &dampingLabel },
                        { &widthSlider, &widthLabel }, { &modulationSlider, &modulationLabel } },
                      {} };
    fineGroups[2] = { "Wet EQ",
                      { { &lowCutSlider, &lowCutLabel }, { &highCutSlider, &highCutLabel }, { &airSlider, &airLabel } },
                      {} };
    fineGroups[3] = { "Hold",
                      { { &freezeSlider, &freezeLabel }, { &loopLengthSlider, &loopLengthLabel }, { &loopMixSlider, &loopMixLabel } },
                      { { &freezeQuickToggle, freezeToggleWidth }, { &infiniteToggle, infiniteToggleWidth } } };

    const auto gold = MilleniaColours::gold;

    // Hero knobs (large, gold).
    configureRotary (pitchShiftSlider, pitchShiftLabel, "Pitch Shift", true, gold);
    pitchShiftSlider.getProperties().set (MilleniaProps::bipolar, true);
    configureRotary (decaySlider, decayLabel, "Decay", true, gold);
    decaySlider.setTextValueSuffix (" s");
    decaySlider.setNumDecimalPlacesToDisplay (2);
    decaySlider.setTooltip ("Reverb time (RT60) in seconds. The tank's loop gain is capped for stability, "
                            "so the longest reachable decay grows with Size: about 7.7 s at Size 0.5, "
                            "15 s at 1 and 20 s (the knob maximum) at 1.3 and above. Longer settings "
                            "clamp to that limit.");
    configureRotary (sizeSlider, sizeLabel, "Size", true, gold);
    sizeSlider.setTextValueSuffix (" x");
    sizeSlider.setNumDecimalPlacesToDisplay (2);
    configureRotary (mixSlider, mixLabel, "Mix", true, gold);
    configureNote (decayNote, "Reverb time. Max grows with Size.");
    configureNote (sizeNote,  "Room scale, 0.5 to 2 x.");

    // Fine-bar knobs (small, aqua) with short captions.
    configureRotary (shimmerAmountSlider,   shimmerAmountLabel,   "Amount");
    configureRotary (shimmerFeedbackSlider, shimmerFeedbackLabel, "Feedback");
    // No text suffix: the parameter's own text already reads "5000 Hz" / "Off".
    configureRotary (shimmerToneSlider, shimmerToneLabel, "Tone");
    shimmerToneSlider.setTooltip ("Low-pass on the signal entering the pitch shifter. Lower settings darken the "
                                  "shimmer and make higher octaves fade sooner. The knob's range is scaled so its "
                                  "top always sits one octave below the shift's aliasing point (about 5.5 kHz at "
                                  "+12 st and 2.8 kHz at +24 st at 44.1 kHz), so large shifts get a lower cutoff "
                                  "for the same setting. Fully clockwise is Off: only that anti-alias limit applies.");

    configureRotary (preDelaySlider,   preDelayLabel,   "Pre-Delay");
    configureRotary (dampingSlider,    dampingLabel,    "Damping");
    configureRotary (widthSlider,      widthLabel,      "Width");
    configureRotary (modulationSlider, modulationLabel, "Mod");
    preDelaySlider.setTextValueSuffix (" ms");
    modulationSlider.setNumDecimalPlacesToDisplay (2);

    configureRotary (lowCutSlider,  lowCutLabel,  "Low Cut");
    configureRotary (highCutSlider, highCutLabel, "High Cut");
    configureRotary (airSlider,     airLabel,     "Air");
    lowCutSlider.setTextValueSuffix (" Hz");
    highCutSlider.setTextValueSuffix (" Hz");
    airSlider.setTextValueSuffix (" dB");
    airSlider.setNumDecimalPlacesToDisplay (1);
    airSlider.setTooltip ("High shelf on the wet signal only (7 kHz corner, 0 to +6 dB). Adds brightness; 0 dB is off.");

    // "Freeze" here is the continuous Freeze Amount parameter; the header
    // toggle of the same name is the quick full-freeze gesture.
    configureRotary (freezeSlider,     freezeLabel,     "Freeze");
    configureRotary (loopLengthSlider, loopLengthLabel, "Loop Len");
    configureRotary (loopMixSlider,    loopMixLabel,    "Loop Mix");

    for (auto* toggle : { &bypassButton, &freezeQuickToggle, &infiniteToggle, &formantCorrectionToggle })
        addAndMakeVisible (toggle);
    for (auto* toggle : { &freezeQuickToggle, &infiniteToggle, &formantCorrectionToggle })
        toggle->getProperties().set (MilleniaProps::smallPill, true);

    // Quick full-freeze: remember the dial's value, jump to 1.0, restore on
    // uncheck. Goes through freezeSlider.setValue(), never the processor.
    freezeQuickToggle.onClick = [this]
    {
        if (freezeQuickToggle.getToggleState())
        {
            freezeValueBeforeQuickToggle = (float) freezeSlider.getValue();
            freezeSlider.setValue (1.0, juce::sendNotificationSync);
        }
        else
        {
            freezeSlider.setValue ((double) freezeValueBeforeQuickToggle, juce::sendNotificationSync);
        }
    };

    for (auto* button : { &presetNeg12Button, &preset0Button, &preset7Button, &preset12Button, &preset19Button })
        addAndMakeVisible (button);

    // Presets set the same pitchShift value the knob controls, routed through
    // the attached slider (never the processor/APVTS directly).
    presetNeg12Button.onClick = [this] { pitchShiftSlider.setValue (-12.0, juce::sendNotificationSync); };
    preset0Button.onClick  = [this] { pitchShiftSlider.setValue (0.0,   juce::sendNotificationSync); };
    preset7Button.onClick  = [this] { pitchShiftSlider.setValue (7.0,  juce::sendNotificationSync); };
    preset12Button.onClick = [this] { pitchShiftSlider.setValue (12.0, juce::sendNotificationSync); };
    preset19Button.onClick = [this] { pitchShiftSlider.setValue (19.0, juce::sendNotificationSync); };

    pitchShiftAttachment = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::pitchShift, pitchShiftSlider);
    decayAttachment      = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::decay,      decaySlider);
    shimmerAmountAttachment = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::shimmerAmount, shimmerAmountSlider);
    shimmerFeedbackAttachment = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::shimmerFeedback, shimmerFeedbackSlider);
    shimmerToneAttachment = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::shimmerTone, shimmerToneSlider);
    dampingAttachment    = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::damping,    dampingSlider);
    widthAttachment       = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::width,      widthSlider);
    mixAttachment        = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::mix,        mixSlider);
    freezeAttachment     = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::freeze,     freezeSlider);
    bypassAttachment     = std::make_unique<ButtonAttachment> (audioProcessor.apvts, ParamIDs::bypass,     bypassButton);
    infiniteAttachment   = std::make_unique<ButtonAttachment> (audioProcessor.apvts, ParamIDs::infinite,   infiniteToggle);
    formantCorrectionAttachment = std::make_unique<ButtonAttachment> (audioProcessor.apvts, ParamIDs::formantCorrection, formantCorrectionToggle);
    loopLengthAttachment = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::loopLength, loopLengthSlider);
    loopMixAttachment    = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::loopMix,    loopMixSlider);
    preDelayAttachment   = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::preDelay,   preDelaySlider);
    lowCutAttachment     = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::lowCut,     lowCutSlider);
    highCutAttachment    = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::highCut,    highCutSlider);
    airAttachment        = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::air,        airSlider);
    sizeAttachment       = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::size,       sizeSlider);
    modulationAttachment = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::modulation, modulationSlider);

    // Highlight the preset chip matching the current pitch value.
    pitchShiftSlider.onValueChange = [this] { updatePresetHighlight(); };
    updatePresetHighlight();

    // Fixed-size editor; layout is computed from the bounds in resized().
    setResizable (false, false);
    setSize (windowWidth, windowHeight);
}

MilleniaAudioProcessorEditor::~MilleniaAudioProcessorEditor()
{
    setLookAndFeel (nullptr);
}

void MilleniaAudioProcessorEditor::configureRotary (juce::Slider& slider, juce::Label& label, const juce::String& labelText,
                                                    bool hero, juce::Colour accent)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setRotaryParameters (MilleniaLookAndFeel::arcStart, MilleniaLookAndFeel::arcEnd, true);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, hero ? 90 : 68, hero ? 22 : 16);
    slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
    slider.getProperties().set (MilleniaProps::hero, hero);
    addAndMakeVisible (slider);

    label.setText (labelText.toUpperCase(), juce::dontSendNotification);
    label.setFont (captionFont (hero ? 12.0f : 10.5f, 0.08f));
    label.setColour (juce::Label::textColourId, MilleniaColours::muted);
    label.setJustificationType (juce::Justification::centred);
    label.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (label);
}

void MilleniaAudioProcessorEditor::configureNote (juce::Label& note, const juce::String& text)
{
    note.setText (text, juce::dontSendNotification);
    note.setFont (juce::Font (juce::FontOptions (11.0f)));
    note.setColour (juce::Label::textColourId, MilleniaColours::muted);
    note.setJustificationType (juce::Justification::centred);
    note.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (note);
}

void MilleniaAudioProcessorEditor::updatePresetHighlight()
{
    const auto pitch = pitchShiftSlider.getValue();
    const std::pair<juce::TextButton*, double> presets[] { { &presetNeg12Button, -12.0 }, { &preset0Button, 0.0 },
                                                           { &preset7Button, 7.0 }, { &preset12Button, 12.0 },
                                                           { &preset19Button, 19.0 } };
    for (auto& [button, value] : presets)
        button->setToggleState (std::abs (pitch - value) < 0.01, juce::dontSendNotification);
}

// Lays out one knob: caption on top, the slider (knob + value box) below,
// with the knob itself capped at knobSize and centred in the cell. The caption
// height follows the slider's "hero" property, the same flag that sizes its text.
void MilleniaAudioProcessorEditor::layoutKnob (juce::Rectangle<int> cell, const Knob& knob, int knobSize)
{
    const int valueBoxHeight = knob.slider->getTextBoxHeight();
    const bool hero = (bool) knob.slider->getProperties().getWithDefault (MilleniaProps::hero, false);
    knob.label->setBounds (cell.removeFromTop (hero ? heroCaptionHeight : fineCaptionHeight));
    knob.slider->setBounds (cell.withSizeKeepingCentre (cell.getWidth(),
                                                        juce::jmin (cell.getHeight(), knobSize + valueBoxHeight)));
}

//==============================================================================
void MilleniaAudioProcessorEditor::paint (juce::Graphics& g)
{
    using namespace MilleniaColours;
    g.fillAll (ground);

    // Header: wordmark with the subtitle on the same baseline.
    const auto wordFont = captionFont (22.0f, 0.2f);
    const auto wordWidth = (int) std::ceil (textWidth (wordFont, "MILLENIA")) + 4;
    g.setColour (text);
    g.setFont (wordFont);
    g.drawText ("MILLENIA", headerBounds.withWidth (wordWidth), juce::Justification::bottomLeft, false);
    g.setColour (muted);
    g.setFont (juce::Font (juce::FontOptions (12.0f)).withExtraKerningFactor (0.08f));
    g.drawText ("Shimmer reverb", headerBounds.withTrimmedLeft (wordWidth + 12).withTrimmedBottom (3),
                juce::Justification::bottomLeft, false);

    auto drawPanel = [&] (juce::Rectangle<int> r)
    {
        g.setColour (panel);
        g.fillRoundedRectangle (r.toFloat(), panelCornerRadius);
        g.setColour (panelBorder);
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), panelCornerRadius, 1.0f);
    };

    g.setFont (captionFont (10.5f, 0.14f));

    for (auto& hero : heroPanels)
    {
        drawPanel (hero.panelBounds);
        g.setColour (aqua);
        g.drawText (hero.title.toUpperCase(), hero.titleBounds, juce::Justification::centredLeft, false);
    }

    drawPanel (finePanelBounds);
    for (auto& group : fineGroups)
    {
        g.setColour (aqua);
        g.drawText (group.title.toUpperCase(), group.titleBounds, juce::Justification::centredLeft, false);

        if (group.dividerX > 0)
        {
            // Same vertical inset as the fine panel's content, so the divider mirrors it.
            g.setColour (divider);
            g.fillRect (group.dividerX, finePanelBounds.getY() + fineInsetY, 1, finePanelBounds.getHeight() - 2 * fineInsetY);
        }
    }
}

void MilleniaAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced (outerMarginX, outerMarginY);

    headerBounds = area.removeFromTop (headerHeight);
    area.removeFromTop (panelGap);
    finePanelBounds = area.removeFromBottom (finePanelHeight);
    area.removeFromBottom (panelGap);

    // Hero band: four equal panels filling the space between header and fine bar.
    const int heroWidth = (area.getWidth() - panelGap * (numHeroes - 1)) / numHeroes;
    for (auto& hero : heroPanels)
    {
        auto panelArea = area.removeFromLeft (heroWidth);
        area.removeFromLeft (panelGap);
        hero.panelBounds = panelArea;

        auto inner = panelArea.reduced (heroInsetX, heroInsetY);
        hero.titleBounds = inner.removeFromTop (heroTitleHeight);
        inner.removeFromTop (heroTitleGap);

        auto bottomRow = inner.removeFromBottom (heroBottomRowHeight);
        layoutKnob (inner, hero.knob, heroKnobSize);

        switch (hero.extra)
        {
            case HeroExtra::presetChips:
            {
                const int chipWidth = juce::jmin (chipMaxWidth, (bottomRow.getWidth() - (numChips - 1) * chipGap) / numChips);
                auto chips = bottomRow.withSizeKeepingCentre (numChips * chipWidth + (numChips - 1) * chipGap, chipHeight);
                for (auto* chip : { &presetNeg12Button, &preset0Button, &preset7Button, &preset12Button, &preset19Button })
                {
                    chip->setBounds (chips.removeFromLeft (chipWidth));
                    chips.removeFromLeft (chipGap);
                }
                break;
            }
            case HeroExtra::note:
                hero.note->setBounds (bottomRow);
                break;
            case HeroExtra::bypass:
                bypassButton.setBounds (bottomRow.withSizeKeepingCentre (bypassWidth, bypassHeight));
                break;
        }
    }

    // Fine bar: four groups sized in proportion to their knob count.
    auto fineInner = finePanelBounds.reduced (fineInsetX, fineInsetY);
    int totalKnobs = 0;
    for (auto& group : fineGroups)
        totalKnobs += (int) group.knobs.size();

    const int fineWidth = fineInner.getWidth();
    for (int i = 0; i < numGroups; ++i)
    {
        auto& group = fineGroups[(size_t) i];
        const int knobCount = (int) group.knobs.size();
        auto slice = fineInner.removeFromLeft (i == numGroups - 1 ? fineInner.getWidth()
                                                                  : fineWidth * knobCount / totalKnobs);
        group.dividerX = i == 0 ? 0 : slice.getX();
        if (i > 0)
            slice.removeFromLeft (groupDividerGap);

        // The title takes what is left of the header after the right-aligned
        // toggles (listed left to right, so placed from the rightmost).
        group.titleBounds = slice.removeFromTop (groupHeaderHeight);
        slice.removeFromTop (groupHeaderGap);
        for (auto it = group.headerToggles.rbegin(); it != group.headerToggles.rend(); ++it)
        {
            it->button->setBounds (group.titleBounds.removeFromRight (it->width));
            group.titleBounds.removeFromRight (headerToggleGap);
        }

        const int cellWidth = slice.getWidth() / knobCount;
        for (auto& knob : group.knobs)
            layoutKnob (slice.removeFromLeft (cellWidth), knob, fineKnobSize);
    }
}
