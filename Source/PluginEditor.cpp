#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    constexpr int windowWidth  = 1120;
    constexpr int windowHeight = 500;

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

    const auto gold = MilleniaColours::gold;

    // Hero knobs (large, gold).
    configureRotary (pitchShiftSlider, pitchShiftLabel, "Pitch Shift", true, gold);
    pitchShiftSlider.getProperties().set ("bipolar", true);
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
        toggle->getProperties().set ("small", true);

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
    slider.getProperties().set ("hero", hero);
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
// with the knob itself capped at knobSize and centred in the cell.
void MilleniaAudioProcessorEditor::layoutKnob (juce::Rectangle<int> cell, const Knob& knob, int knobSize)
{
    const int valueBoxHeight = knob.slider->getTextBoxHeight();
    knob.label->setBounds (cell.removeFromTop (knobSize >= 100 ? 18 : 14));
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
        g.fillRoundedRectangle (r.toFloat(), 12.0f);
        g.setColour (panelBorder);
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 12.0f, 1.0f);
    };

    const auto titleFont = captionFont (10.5f, 0.14f);
    g.setFont (titleFont);
    g.setColour (aqua);

    for (int i = 0; i < numHeroes; ++i)
    {
        drawPanel (heroPanelBounds[i]);
        g.setColour (aqua);
        g.drawText (heroTitles[i].toUpperCase(), heroTitleBounds[i], juce::Justification::centredLeft, false);
    }

    drawPanel (finePanelBounds);
    for (int i = 0; i < numGroups; ++i)
    {
        g.setColour (aqua);
        g.drawText (groupTitles[i].toUpperCase(), groupTitleBounds[i], juce::Justification::centredLeft, false);

        if (groupDividerX[i] > 0)
        {
            g.setColour (divider);
            g.fillRect (groupDividerX[i], finePanelBounds.getY() + 14, 1, finePanelBounds.getHeight() - 28);
        }
    }
}

void MilleniaAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced (24, 20);
    constexpr int gap = 14;

    headerBounds = area.removeFromTop (36);
    area.removeFromTop (gap);
    finePanelBounds = area.removeFromBottom (140);
    area.removeFromBottom (gap);

    // Hero band: four equal panels filling the space between header and fine bar.
    const int heroWidth = (area.getWidth() - gap * (numHeroes - 1)) / numHeroes;
    const Knob heroKnobs[numHeroes] { { &pitchShiftSlider, &pitchShiftLabel }, { &decaySlider, &decayLabel },
                                      { &sizeSlider, &sizeLabel },             { &mixSlider, &mixLabel } };
    for (int i = 0; i < numHeroes; ++i)
    {
        auto panelArea = area.removeFromLeft (heroWidth);
        area.removeFromLeft (gap);
        heroPanelBounds[i] = panelArea;

        auto inner = panelArea.reduced (16, 14);
        heroTitleBounds[i] = inner.removeFromTop (14);
        inner.removeFromTop (8);

        auto bottomRow = inner.removeFromBottom (28);
        layoutKnob (inner, heroKnobs[i], 120);

        if (i == 0) // preset chips under Pitch Shift
        {
            constexpr int chipGap = 5;
            const int chipWidth = juce::jmin (44, (bottomRow.getWidth() - 4 * chipGap) / 5);
            auto chips = bottomRow.withSizeKeepingCentre (5 * chipWidth + 4 * chipGap, 26);
            for (auto* chip : { &presetNeg12Button, &preset0Button, &preset7Button, &preset12Button, &preset19Button })
            {
                chip->setBounds (chips.removeFromLeft (chipWidth));
                chips.removeFromLeft (chipGap);
            }
        }
        else if (i == 1)
            decayNote.setBounds (bottomRow);
        else if (i == 2)
            sizeNote.setBounds (bottomRow);
        else
            bypassButton.setBounds (bottomRow.withSizeKeepingCentre (84, 28));
    }

    // Fine bar: four groups sized in proportion to their knob count.
    struct Group { std::vector<Knob> knobs; juce::ToggleButton* headerToggles[2]; int toggleWidths[2]; };
    const Group groups[numGroups]
    {
        { { { &shimmerAmountSlider, &shimmerAmountLabel }, { &shimmerFeedbackSlider, &shimmerFeedbackLabel },
            { &shimmerToneSlider, &shimmerToneLabel } },                        { &formantCorrectionToggle, nullptr }, { 62, 0 } },
        { { { &preDelaySlider, &preDelayLabel }, { &dampingSlider, &dampingLabel },
            { &widthSlider, &widthLabel }, { &modulationSlider, &modulationLabel } }, { nullptr, nullptr },            { 0, 0 } },
        { { { &lowCutSlider, &lowCutLabel }, { &highCutSlider, &highCutLabel }, { &airSlider, &airLabel } },
                                                                                { nullptr, nullptr },                  { 0, 0 } },
        { { { &freezeSlider, &freezeLabel }, { &loopLengthSlider, &loopLengthLabel }, { &loopMixSlider, &loopMixLabel } },
                                                                                { &freezeQuickToggle, &infiniteToggle }, { 52, 62 } },
    };

    auto fineInner = finePanelBounds.reduced (18, 14);
    int totalKnobs = 0;
    for (auto& group : groups)
        totalKnobs += (int) group.knobs.size();

    const int fineWidth = fineInner.getWidth();
    for (int i = 0; i < numGroups; ++i)
    {
        const int knobCount = (int) groups[i].knobs.size();
        auto slice = fineInner.removeFromLeft (i == numGroups - 1 ? fineInner.getWidth()
                                                                  : fineWidth * knobCount / totalKnobs);
        groupDividerX[i] = i == 0 ? 0 : slice.getX();
        if (i > 0)
            slice.removeFromLeft (22); // space right of the divider

        auto header = slice.removeFromTop (20);
        slice.removeFromTop (4);
        groupTitleBounds[i] = header;

        // Header toggles are right-aligned, rightmost first.
        for (int t = 1; t >= 0; --t)
            if (auto* toggle = groups[i].headerToggles[t])
            {
                toggle->setBounds (header.removeFromRight (groups[i].toggleWidths[t]));
                header.removeFromRight (5);
            }
        groupTitleBounds[i] = groupTitleBounds[i].withRight (header.getRight());

        const int cellWidth = slice.getWidth() / knobCount;
        for (auto& knob : groups[i].knobs)
            layoutKnob (slice.removeFromLeft (cellWidth), knob, 52);
    }
}
