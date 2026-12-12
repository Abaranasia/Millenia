#pragma once

#include <JuceHeader.h>

//==============================================================================
// Shared palette for the editor (dark ground, panel cards, aqua/gold accents).
namespace MilleniaColours
{
    const juce::Colour ground      { 0xff12141a };
    const juce::Colour panel       { 0xff1a1d26 };
    const juce::Colour panelBorder { 0xff262b38 };
    const juce::Colour divider     { 0xff2c3240 };
    const juce::Colour text        { 0xffe8ebf2 };
    const juce::Colour muted       { 0xff9aa3b5 };
    const juce::Colour aqua        { 0xff7fd6c8 };
    const juce::Colour gold        { 0xfff2c27b };
    const juce::Colour knobTrack   { 0xff2c3240 };
    const juce::Colour knobBody    { 0xff242836 };
    const juce::Colour knobRim     { 0xff363c4d };
    const juce::Colour pointer     { 0xfff1f3f8 };
    const juce::Colour pillOff     { 0xff20242f };
    const juce::Colour pillOffText { 0xffc3cad8 };
    const juce::Colour pillOffEdge { 0xff343a4a };
    const juce::Colour pillOnText  { 0xff0f2a27 };
}

//==============================================================================
// One LookAndFeel for the whole editor: 270-degree rotary knobs, pill toggles
// and chip-style preset buttons.
//
// Per-component options are read from component properties so the editor does
// not need several subclasses:
//   Slider  "bipolar" (bool)  value arc grows from the centre (Pitch Shift)
//   Slider  "hero"    (bool)  larger value text
//   Button  "small"   (bool)  compact pill (group-header toggles)
// The value-arc colour comes from the slider's rotarySliderFillColourId.
class MilleniaLookAndFeel : public juce::LookAndFeel_V4
{
public:
    MilleniaLookAndFeel()
    {
        setColour (juce::ResizableWindow::backgroundColourId, MilleniaColours::ground);
        setColour (juce::Slider::rotarySliderFillColourId, MilleniaColours::aqua);
        setColour (juce::Slider::textBoxTextColourId, MilleniaColours::text);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxHighlightColourId, MilleniaColours::aqua.withAlpha (0.35f));
        setColour (juce::Label::textColourId, MilleniaColours::text);
    }

    // Rotary slider angles shared by the editor (12 o'clock = 0, clockwise).
    static constexpr float arcStart = juce::MathConstants<float>::pi * 1.25f;
    static constexpr float arcEnd   = juce::MathConstants<float>::pi * 2.75f;

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider& slider) override
    {
        const auto area   = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height);
        const auto centre = area.getCentre();
        const float d     = juce::jmin (area.getWidth(), area.getHeight());
        const float arcR  = 0.40f * d;
        const float lineW = 0.07f * d;

        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);
        const bool bipolar = (bool) slider.getProperties().getWithDefault ("bipolar", false);

        auto strokeArc = [&] (float from, float to, juce::Colour colour)
        {
            if (std::abs (to - from) < 0.01f)
                return;
            juce::Path p;
            p.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, from, to, true);
            g.setColour (colour);
            g.strokePath (p, juce::PathStrokeType (lineW, juce::PathStrokeType::curved,
                                                   juce::PathStrokeType::rounded));
        };

        strokeArc (rotaryStartAngle, rotaryEndAngle, MilleniaColours::knobTrack);

        if (slider.isEnabled())
        {
            // Bipolar knobs fill from the zero position, unipolar from the minimum.
            float origin = rotaryStartAngle;
            if (bipolar)
                origin = rotaryStartAngle + (float) slider.valueToProportionOfLength (0.0)
                                              * (rotaryEndAngle - rotaryStartAngle);
            strokeArc (juce::jmin (origin, angle), juce::jmax (origin, angle),
                       slider.findColour (juce::Slider::rotarySliderFillColourId));
        }

        const float bodyR = 0.29f * d;
        g.setColour (MilleniaColours::knobBody);
        g.fillEllipse (centre.x - bodyR, centre.y - bodyR, bodyR * 2.0f, bodyR * 2.0f);
        g.setColour (MilleniaColours::knobRim);
        g.drawEllipse (centre.x - bodyR, centre.y - bodyR, bodyR * 2.0f, bodyR * 2.0f, 0.015f * d + 0.5f);

        auto polar = [&] (float r)
        {
            return juce::Point<float> (centre.x + r * std::sin (angle), centre.y - r * std::cos (angle));
        };
        g.setColour (MilleniaColours::pointer);
        g.drawLine (juce::Line<float> (polar (0.11f * d), polar (0.25f * d)), 0.05f * d);
    }

    juce::Label* createSliderTextBox (juce::Slider& slider) override
    {
        auto* label = LookAndFeel_V4::createSliderTextBox (slider);
        const bool hero = (bool) slider.getProperties().getWithDefault ("hero", false);
        label->setFont (juce::Font (juce::FontOptions (hero ? 14.0f : 11.5f, juce::Font::bold)));
        label->setJustificationType (juce::Justification::centred);
        return label;
    }

    // Slider value boxes show plain text: no background fill and no outline.
    // (The default drawLabel always strokes the label bounds, and a slider's
    // box copies its colours when it is created, which can precede this
    // look-and-feel being applied.) While the value is being typed in, the
    // label's own TextEditor draws itself, so editing keeps its affordance.
    void drawLabel (juce::Graphics& g, juce::Label& label) override
    {
        if (dynamic_cast<juce::Slider*> (label.getParentComponent()) == nullptr)
        {
            LookAndFeel_V4::drawLabel (g, label);
            return;
        }

        if (label.isBeingEdited())
            return;

        g.setColour (label.findColour (juce::Label::textColourId).withMultipliedAlpha (label.isEnabled() ? 1.0f : 0.5f));
        g.setFont (getLabelFont (label));
        g.drawFittedText (label.getText(), getLabelBorderSize (label).subtractedFrom (label.getLocalBounds()),
                          label.getJustificationType(), 1, label.getMinimumHorizontalScale());
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool highlighted, bool /*down*/) override
    {
        const bool small = (bool) button.getProperties().getWithDefault ("small", false);
        const bool on    = button.getToggleState();
        const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);

        auto fill = on ? MilleniaColours::aqua : MilleniaColours::pillOff;
        if (highlighted)
            fill = fill.brighter (0.08f);

        g.setColour (fill);
        g.fillRoundedRectangle (bounds, bounds.getHeight() * 0.5f);
        g.setColour (on ? MilleniaColours::aqua : MilleniaColours::pillOffEdge);
        g.drawRoundedRectangle (bounds, bounds.getHeight() * 0.5f, 1.0f);

        g.setColour (on ? MilleniaColours::pillOnText : MilleniaColours::pillOffText);
        g.setFont (juce::Font (juce::FontOptions (small ? 10.0f : 11.0f, on ? juce::Font::bold : juce::Font::plain)));
        g.drawFittedText (button.getButtonText(), button.getLocalBounds(), juce::Justification::centred, 1);
    }

    // Preset chips (TextButtons): "on" state is driven by setToggleState().
    void drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&,
                               bool highlighted, bool /*down*/) override
    {
        const bool on = button.getToggleState();
        const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);

        auto fill = on ? MilleniaColours::aqua : MilleniaColours::pillOff;
        if (highlighted)
            fill = fill.brighter (0.08f);

        g.setColour (fill);
        g.fillRoundedRectangle (bounds, 8.0f);
        g.setColour (on ? MilleniaColours::aqua : MilleniaColours::pillOffEdge);
        g.drawRoundedRectangle (bounds, 8.0f, 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& button, bool, bool) override
    {
        const bool on = button.getToggleState();
        g.setColour (on ? MilleniaColours::pillOnText : MilleniaColours::pillOffText);
        g.setFont (juce::Font (juce::FontOptions (11.0f, on ? juce::Font::bold : juce::Font::plain)));
        g.drawFittedText (button.getButtonText(), button.getLocalBounds(), juce::Justification::centred, 1);
    }
};
