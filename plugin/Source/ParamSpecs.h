#pragma once

#include <JuceHeader.h>
#include <vector>

// Declarative parameter table shared by the processor and the editor.
//
// `stateKey` / `stateIndex` describe how the same control appears in the
// instrument's own getState() var, so loading a Fanfare factory preset can be
// pushed back into host-visible parameters.
namespace epb3 {

enum class Kind { Float, Choice, Bool };

struct ParamSpec {
  const char *id;
  const char *name;
  Kind kind;
  float min;
  float max;
  float def;
  juce::StringArray choices;
  const char *stateKey;  // property name in the instrument's getState() var
  int stateIndex;        // >= 0 for array members (drawbars), else -1
};

inline const std::vector<ParamSpec> &paramSpecs() {
  static const std::vector<ParamSpec> specs = [] {
    std::vector<ParamSpec> s;

    auto knob = [&s](const char *id, const char *name, float def,
                     float lo = 0.0f, float hi = 1.0f, const char *key = "") {
      s.push_back({id, name, Kind::Float, lo, hi, def, {}, key, -1});
    };
    auto choice = [&s](const char *id, const char *name,
                       juce::StringArray items, int def,
                       const char *key = "") {
      s.push_back({id, name, Kind::Choice, 0.0f, (float)(items.size() - 1),
                   (float)def, std::move(items), key, -1});
    };
    auto toggle = [&s](const char *id, const char *name, bool def,
                       const char *key = "") {
      s.push_back({id, name, Kind::Bool, 0.0f, 1.0f, def ? 1.0f : 0.0f, {},
                   key, -1});
    };

    // ---- Which instrument is in the rack slot ----
    choice("instrument", "Instrument", {"E-Piano", "Organ"}, 0);

    // ---- Electric piano (EpPianoProcessor) ----
    choice("ep_mode", "E-Piano Model", {"Rhodes", "Wurli"}, 0, "mode");
    knob("ep_volume", "E-Piano Volume", 0.80f, 0.0f, 1.0f, "volume");
    knob("ep_tone", "E-Piano Tone", 0.58f, 0.0f, 1.0f, "tone");
    knob("ep_bark", "E-Piano Bark", 0.58f, 0.0f, 1.0f, "bark");
    knob("ep_drive", "E-Piano Amp Drive", 0.18f, 0.0f, 1.0f, "drive");
    knob("ep_decay", "E-Piano Decay", 0.62f, 0.0f, 1.0f, "decay");
    knob("ep_tremRate", "E-Piano Trem Rate", 0.35f, 0.0f, 1.0f, "tremRate");
    knob("ep_tremDepth", "E-Piano Trem Depth", 0.0f, 0.0f, 1.0f, "tremDepth");
    knob("ep_velCurve", "E-Piano Velocity", 0.50f, 0.0f, 1.0f, "velCurve");
    knob("ep_width", "E-Piano Width", 0.55f, 0.0f, 1.0f, "width");
    knob("ep_phaser", "E-Piano Phaser", 0.0f, 0.0f, 1.0f, "phaser");
    knob("ep_chorus", "E-Piano Chorus", 0.0f, 0.0f, 1.0f, "chorus");
    knob("ep_leslie", "E-Piano Leslie", 0.0f, 0.0f, 1.0f, "leslie");
    knob("ep_delay", "E-Piano Delay", 0.0f, 0.0f, 1.0f, "delay");
    knob("ep_room", "E-Piano Room", 0.20f, 0.0f, 1.0f, "room");

    // ---- Tonewheel organ (B3OrganProcessor) ----
    // 888000000 is the default registration the app boots with.
    static const char *const kDrawbarIds[9] = {
        "b3_drawbar1", "b3_drawbar2", "b3_drawbar3", "b3_drawbar4",
        "b3_drawbar5", "b3_drawbar6", "b3_drawbar7", "b3_drawbar8",
        "b3_drawbar9"};
    static const char *const kDrawbarNames[9] = {
        "Drawbar 16'", "Drawbar 5 1/3'", "Drawbar 8'", "Drawbar 4'",
        "Drawbar 2 2/3'", "Drawbar 2'", "Drawbar 1 3/5'", "Drawbar 1 1/3'",
        "Drawbar 1'"};
    for (int i = 0; i < 9; ++i) {
      const float def = i < 3 ? 1.0f : 0.0f;
      s.push_back({kDrawbarIds[i], kDrawbarNames[i], Kind::Float, 0.0f, 1.0f,
                   def, {}, "drawbars", i});
    }

    toggle("b3_percOn", "Percussion", true, "percOn");
    toggle("b3_percSoft", "Percussion Soft", true, "percSoft");
    toggle("b3_percFast", "Percussion Fast", true, "percFast");
    toggle("b3_percThird", "Percussion Third", false, "percThird");

    choice("b3_scannerMode", "Scanner Vibrato",
           {"V1", "V2", "V3", "C1", "C2", "C3", "Off"}, 4, "scannerMode");
    knob("b3_scannerDepth", "Scanner Depth", 0.22f, 0.0f, 1.0f, "scannerDepth");

    knob("b3_drive", "Preamp Drive", 0.7224f, 0.0f, 1.72f, "drive");
    knob("b3_tone", "Preamp Tone", 0.88f, 0.0f, 1.0f, "tone");
    knob("b3_swell", "Swell Pedal", 0.92f, 0.0f, 1.0f, "swell");
    knob("b3_volume", "Organ Volume", 0.60f, 0.0f, 1.0f, "volume");
    knob("b3_click", "Key Click", 0.90f, 0.0f, 1.0f, "click");
    knob("b3_leakage", "Leakage", 0.02046f, 0.0f, 0.066f, "leakage");

    choice("b3_leslieMode", "Leslie Speed", {"Slow", "Brake", "Fast"}, 0,
           "leslieMode");
    choice("b3_leslieCab", "Leslie Cabinet",
           {"122 Closed", "122 Open", "147 Closed", "147 Open", "760 Closed",
            "760 Open"},
           2, "leslieCab");
    toggle("b3_leslieBypass", "Leslie Bypass", false, "leslieBypass");
    knob("b3_leslieWarmth", "Leslie Warmth", 0.80f, 0.0f, 1.0f,
         "leslieWarmth");
    knob("b3_leslieChorus", "Leslie Chorus", 0.40f, 0.0f, 1.0f, "leslieChorus");
    knob("b3_micSpread", "Mic Spread", 0.85f, 0.0f, 1.0f, "micSpread");

    knob("b3_eqLow", "EQ Low", 1.5f, -9.0f, 9.0f, "eqLowDb");
    knob("b3_eqMid", "EQ Mid", 0.0f, -9.0f, 9.0f, "eqMidDb");
    knob("b3_eqHigh", "EQ High", -0.5f, -9.0f, 9.0f, "eqHighDb");
    knob("b3_comp", "Compressor", 0.28f, 0.0f, 1.0f, "compAmount");
    knob("b3_roomMix", "Cabinet / Room", 0.84f, 0.0f, 1.0f, "roomMix");
    knob("b3_reverbMix", "Spring Reverb", 0.20f, 0.0f, 1.0f, "reverbMix");
    knob("b3_delayMix", "Delay", 0.22f, 0.0f, 1.0f, "delayMix");

    toggle("b3_invertDrawbars", "Invert Drawbars", false, "invertDrawbars");
    toggle("b3_octaveUp", "Octave Up", false, "octaveUp");

    return s;
  }();
  return specs;
}

}  // namespace epb3
