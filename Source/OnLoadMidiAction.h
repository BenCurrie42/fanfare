#pragma once

#include <JuceHeader.h>
#include <vector>

namespace Fanfare {

struct OnLoadMidiAction {
  enum class Type : int { ProgramChange = 0, ControlChange = 1, SysEx = 2 };

  Type type = Type::ProgramChange;
  juce::String deviceName;
  juce::String deviceId;
  int channel = 1;   // 1..16
  int data1 = 0;     // PC number or CC number (0..127)
  int data2 = 0;     // CC value (0..127)
  juce::String sysexHex;

  static std::vector<uint8_t> parseSysExBytes(const juce::String &hexStr) {
    std::vector<uint8_t> bytes;
    juce::String cleaned;
    for (int i = 0; i < hexStr.length(); ++i) {
      const juce::juce_wchar c = hexStr[i];
      if (juce::CharacterFunctions::getHexDigitValue(c) >= 0)
        cleaned << c;
    }
    for (int i = 0; i + 1 < cleaned.length(); i += 2) {
      const int v = cleaned.substring(i, i + 2).getHexValue32();
      bytes.push_back((uint8_t)juce::jlimit(0, 255, v));
    }
    return bytes;
  }

  juce::MidiMessage toMidiMessage(bool &validOut) const {
    validOut = false;
    const int ch = juce::jlimit(1, 16, channel);
    if (type == Type::ProgramChange) {
      validOut = true;
      return juce::MidiMessage::programChange(ch, juce::jlimit(0, 127, data1));
    }
    if (type == Type::ControlChange) {
      validOut = true;
      return juce::MidiMessage::controllerEvent(
          ch, juce::jlimit(0, 127, data1), juce::jlimit(0, 127, data2));
    }
    auto bytes = parseSysExBytes(sysexHex);
    if (bytes.empty())
      return {};
    // Strip outer F0/F7 if user included them; juce::MidiMessage::createSysExMessage adds them.
    if (bytes.front() == 0xF0)
      bytes.erase(bytes.begin());
    if (!bytes.empty() && bytes.back() == 0xF7)
      bytes.pop_back();
    if (bytes.empty())
      return {};
    validOut = true;
    return juce::MidiMessage::createSysExMessage(bytes.data(), (int)bytes.size());
  }

  juce::String summary() const {
    const juce::String dev = deviceName.isNotEmpty() ? deviceName : "(No Device)";
    if (type == Type::ProgramChange)
      return dev + "  |  Ch " + juce::String(channel) + "  PC " + juce::String(data1);
    if (type == Type::ControlChange)
      return dev + "  |  Ch " + juce::String(channel) + "  CC " + juce::String(data1) +
             " = " + juce::String(data2);
    const auto bytes = parseSysExBytes(sysexHex);
    return dev + "  |  SysEx (" + juce::String((int)bytes.size()) + " bytes)";
  }

  juce::var toVar() const {
    auto *o = new juce::DynamicObject();
    o->setProperty("type", (int)type);
    if (deviceName.isNotEmpty()) o->setProperty("deviceName", deviceName);
    if (deviceId.isNotEmpty())   o->setProperty("deviceId", deviceId);
    o->setProperty("channel", juce::jlimit(1, 16, channel));
    o->setProperty("data1", juce::jlimit(0, 127, data1));
    o->setProperty("data2", juce::jlimit(0, 127, data2));
    if (sysexHex.isNotEmpty())   o->setProperty("sysexHex", sysexHex);
    return juce::var(o);
  }

  static OnLoadMidiAction fromVar(const juce::var &v) {
    OnLoadMidiAction a;
    if (auto *o = v.getDynamicObject()) {
      a.type = (Type)juce::jlimit(0, 2, (int)o->getProperty("type"));
      a.deviceName = o->getProperty("deviceName").toString();
      a.deviceId = o->getProperty("deviceId").toString();
      const int storedChannel = o->hasProperty("channel") ? (int)o->getProperty("channel") : 1;
      a.channel = juce::jlimit(1, 16, storedChannel);
      a.data1 = juce::jlimit(0, 127, (int)o->getProperty("data1"));
      a.data2 = juce::jlimit(0, 127, (int)o->getProperty("data2"));
      a.sysexHex = o->getProperty("sysexHex").toString();
    }
    return a;
  }
};

inline std::vector<OnLoadMidiAction> readOnLoadMidiArray(const juce::var &arrVar) {
  std::vector<OnLoadMidiAction> out;
  if (auto *arr = arrVar.getArray()) {
    for (const auto &item : *arr)
      out.push_back(OnLoadMidiAction::fromVar(item));
  }
  return out;
}

inline juce::var writeOnLoadMidiArray(const std::vector<OnLoadMidiAction> &actions) {
  juce::Array<juce::var> arr;
  for (const auto &a : actions)
    arr.add(a.toVar());
  return juce::var(arr);
}

} // namespace Fanfare
