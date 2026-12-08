#pragma once

#include <JuceHeader.h>

// Fanfare's house palette, in a self-contained LookAndFeel so the plugin has
// the same dark-panel / amber-accent identity without dragging in the app's
// ThemeManager, AssetLoader and SVG cache.
class EpB3LookAndFeel : public juce::LookAndFeel_V4 {
public:
  EpB3LookAndFeel() {
    setColour(juce::ResizableWindow::backgroundColourId, background());
    setColour(juce::PopupMenu::backgroundColourId, panel());
    setColour(juce::PopupMenu::textColourId, text());
    setColour(juce::PopupMenu::highlightedBackgroundColourId, accent().withAlpha(0.35f));
    setColour(juce::PopupMenu::highlightedTextColourId, text());
    setColour(juce::ComboBox::backgroundColourId, panelHi());
    setColour(juce::ComboBox::textColourId, text());
    setColour(juce::ComboBox::outlineColourId, accent().withAlpha(0.35f));
    setColour(juce::ComboBox::arrowColourId, dimText());
    setColour(juce::Label::textColourId, text());
  }

  static juce::Colour background() { return juce::Colour(0xff121417); }
  static juce::Colour panel() { return juce::Colour(0xff1c1f24); }
  static juce::Colour panelHi() { return juce::Colour(0xff272b31); }
  static juce::Colour text() { return juce::Colour(0xffe6e1d7); }
  static juce::Colour dimText() { return juce::Colour(0xff8b867d); }
  static juce::Colour accent() { return juce::Colour(0xffc79552); }

  static juce::Font uiFont(float height) {
    return juce::Font(juce::FontOptions(height));
  }

  juce::Font getComboBoxFont(juce::ComboBox &) override { return uiFont(13.0f); }

  void drawRotarySlider(juce::Graphics &g, int x, int y, int width, int height,
                        float pos, float startAngle, float endAngle,
                        juce::Slider &) override {
    const float radius =
        (float) juce::jmin(width, height) * 0.5f - 3.0f;
    const float centreX = (float) x + (float) width * 0.5f;
    const float centreY = (float) y + (float) height * 0.5f;
    const float angle = startAngle + pos * (endAngle - startAngle);

    // Bezel
    g.setColour(panelHi());
    g.fillEllipse(centreX - radius, centreY - radius, radius * 2.0f,
                  radius * 2.0f);

    // Face
    const auto faceArea = juce::Rectangle<float>(
        centreX - radius + 3.0f, centreY - radius + 3.0f,
        (radius - 3.0f) * 2.0f, (radius - 3.0f) * 2.0f);
    g.setGradientFill(juce::ColourGradient(panelHi().brighter(0.10f),
                                           faceArea.getTopLeft(),
                                           background().darker(0.20f),
                                           faceArea.getBottomRight(), false));
    g.fillEllipse(faceArea);

    // Value arc
    const float arcRadius = radius - 1.0f;
    juce::Path arc;
    arc.addCentredArc(centreX, centreY, arcRadius, arcRadius, 0.0f, startAngle,
                      angle, true);
    g.setColour(accent());
    g.strokePath(arc, juce::PathStrokeType(2.6f,
                                           juce::PathStrokeType::curved,
                                           juce::PathStrokeType::rounded));

    // Pointer
    const float inner = radius * 0.34f;
    const float outer = radius * 0.82f;
    g.setColour(text());
    g.drawLine(centreX + inner * std::sin(angle),
               centreY - inner * std::cos(angle),
               centreX + outer * std::sin(angle),
               centreY - outer * std::cos(angle),
               2.0f);
  }

  void drawLinearSlider(juce::Graphics &g, int x, int y, int width, int height,
                        float sliderPos, float minSliderPos, float maxSliderPos,
                        juce::Slider::SliderStyle style,
                        juce::Slider &slider) override {
    if (style != juce::Slider::LinearVertical) {
      juce::LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos,
                                             minSliderPos, maxSliderPos, style,
                                             slider);
      return;
    }

    const float cx = (float) x + (float) width * 0.5f;
    const float top = (float) y + 6.0f;
    const float bottom = (float) (y + height) - 6.0f;

    // Groove
    juce::Rectangle<float> groove(cx - 4.0f, top, 8.0f, bottom - top);
    g.setColour(background().darker(0.35f));
    g.fillRoundedRectangle(groove, 4.0f);

    // Travelled portion
    juce::Rectangle<float> filled(groove.getX(), sliderPos, groove.getWidth(),
                                  bottom - sliderPos);
    g.setColour(accent().withAlpha(0.22f));
    g.fillRoundedRectangle(filled, 4.0f);

    // Cap
    const float capW = juce::jmin((float) width - 4.0f, 30.0f);
    juce::Rectangle<float> cap(cx - capW * 0.5f, sliderPos - 8.0f, capW, 16.0f);
    g.setColour(panelHi());
    g.fillRoundedRectangle(cap, 3.0f);
    g.setColour(accent());
    g.fillRect(cap.getX() + 3.0f, cap.getCentreY() - 1.0f, cap.getWidth() - 6.0f,
               2.0f);
    g.setColour(background().withAlpha(0.6f));
    g.drawRoundedRectangle(cap, 3.0f, 1.0f);
  }

  void drawButtonBackground(juce::Graphics &g, juce::Button &button,
                            const juce::Colour &,
                            bool isMouseOver, bool isButtonDown) override {
    const bool on = button.getToggleState();
    auto r = button.getLocalBounds().toFloat().reduced(0.5f);

    juce::Colour fill = on ? accent().withAlpha(0.85f) : panelHi();
    if (isButtonDown)
      fill = fill.brighter(0.15f);
    else if (isMouseOver)
      fill = fill.brighter(0.07f);

    g.setColour(fill);
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(on ? accent().brighter(0.20f) : background().withAlpha(0.8f));
    g.drawRoundedRectangle(r, 3.0f, 1.0f);
  }

  void drawButtonText(juce::Graphics &g, juce::TextButton &button,
                      bool, bool) override {
    g.setFont(uiFont(12.5f));
    g.setColour(button.getToggleState() ? juce::Colour(0xff1a1409) : text());
    g.drawFittedText(button.getButtonText(), button.getLocalBounds(),
                     juce::Justification::centred, 1);
  }

  void drawComboBox(juce::Graphics &g, int width, int height, bool,
                    int, int, int, int, juce::ComboBox &box) override {
    auto r = juce::Rectangle<float>(0.0f, 0.0f, (float) width, (float) height)
                 .reduced(0.5f);
    g.setColour(panelHi());
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(accent().withAlpha(0.35f));
    g.drawRoundedRectangle(r, 3.0f, 1.0f);

    juce::Path arrow;
    const float ax = (float) width - 14.0f;
    const float ay = (float) height * 0.5f;
    arrow.addTriangle(ax - 4.0f, ay - 2.0f, ax + 4.0f, ay - 2.0f, ax, ay + 3.0f);
    g.setColour(box.isEnabled() ? dimText() : dimText().withAlpha(0.4f));
    g.fillPath(arrow);
  }
};
