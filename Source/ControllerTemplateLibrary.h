#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <vector>

#include "ControllerTemplateLibraryData.h"
#include "FanfareConstants.h"

// ControllerTemplateLibrary - the per-keyboard CC template library.
//
// The factory set ships embedded (generated from
// Source/Resources/controller_templates/*.json by
// tools/generate_template_library.py); players can drop additional .json
// templates into <appdata>/Fanfare/controller_templates/ or a
// controller_templates\ folder next to the exe and they appear in the
// "Start from template" picker on next scan.
//
// Template schema (v1):
//   { id, make, model, kind, mode, channel, match:{ports:[regex...]},
//     controls:[{name, type, cc|note|pitchbend|pc, chan?, buttonMode?}],
//     drawbars9: [9 ccs] | null, drawbars9Alt: [{name, ccs}],
//     invert, verified, sources:[{title,url,note}], notes }
// Only controls that carry a plain "cc" become ControllerProfile rows; the
// rest (notes, program-change pads, pitch-bend faders) are shown in the
// template inspector but are not part of the profile.
namespace Fanfare {

struct ControllerTemplate {
    juce::String id;
    juce::String make;
    juce::String model;
    juce::String mode;          // hardware mode the row applies to
    bool verified = false;
    bool hasDrawbarRow = false;
    std::array<int, 9> drawbars9{{-1, -1, -1, -1, -1, -1, -1, -1, -1}};
    juce::String drawbarRowName;   // e.g. "Section B" on the Yamaha CK family
    struct Ctrl {
        juce::String name;
        int cc = -1;
    };
    std::vector<Ctrl> controls;    // cc-carrying controls only, in board order

    juce::String fullName() const {
        if (make.isEmpty())
            return model;
        if (model.startsWithIgnoreCase(make + " ") ||
            model.equalsIgnoreCase(make))
            return model;
        return make + " " + model;
    }

    juce::String modelOnlyName() const {
        if (make.isNotEmpty() && model.startsWithIgnoreCase(make + " "))
            return model.substring(make.length() + 1).trimStart();
        return model;
    }

    juce::String modelAndModeDisplay() const {
        juce::String s = modelOnlyName();
        if (mode.isNotEmpty() && !mode.startsWithIgnoreCase("Imported from QLC+")) {
            juce::String shortMode = mode.trim();
            if (shortMode.length() > 42) {
                const int sp = shortMode.substring(0, 42).lastIndexOfChar(' ');
                shortMode = shortMode.substring(0, sp > 16 ? sp : 42).trimEnd() + "...";
            }
            s += "  [" + shortMode + "]";
        }
        if (!verified)
            s += "  (unverified)";
        return s;
    }

    juce::String displayName() const {
        juce::String s = fullName();
        if (mode.isNotEmpty() && !mode.startsWithIgnoreCase("Imported from QLC+")) {
            juce::String shortMode = mode.trim();
            if (shortMode.length() > 48) {
                const int sp = shortMode.substring(0, 48).lastIndexOfChar(' ');
                shortMode = shortMode.substring(0, sp > 20 ? sp : 48).trimEnd() + "...";
            }
            s += "  [" + shortMode + "]";
        }
        return s;
    }
};

class ControllerTemplateLibrary {
public:
    // Embedded set + user drop-in folders, sorted by make/model.
    static const std::vector<ControllerTemplate>& all() {
        return mutableCache();
    }

    // Re-scans embedded + user drop-in folders (e.g. after saving a user template).
    static void rescan() {
        mutableCache() = build();
    }

    // Sorted unique manufacturer names present in all().
    static std::vector<juce::String> makers() {
        std::vector<juce::String> out;
        for (const auto& t : all()) {
            const juce::String m = t.make.isNotEmpty() ? t.make : juce::String("Other");
            bool seen = false;
            for (const auto& ex : out) {
                if (ex.equalsIgnoreCase(m)) { seen = true; break; }
            }
            if (!seen)
                out.push_back(m);
        }
        std::sort(out.begin(), out.end(),
                  [](const juce::String& a, const juce::String& b) {
                      return a.compareIgnoreCase(b) < 0;
                  });
        return out;
    }

    // Indices into all() matching a given manufacturer name.
    static std::vector<size_t> indicesForMaker(const juce::String& maker) {
        std::vector<size_t> out;
        const auto& list = all();
        for (size_t i = 0; i < list.size(); ++i) {
            const juce::String m =
                list[i].make.isNotEmpty() ? list[i].make : juce::String("Other");
            if (m.equalsIgnoreCase(maker))
                out.push_back(i);
        }
        return out;
    }

    static juce::File userTemplatesDirectory() {
        return FanfareConstants::getAppDirectory()
            .getChildFile("controller_templates");
    }

private:
    static std::vector<ControllerTemplate>& mutableCache() {
        static std::vector<ControllerTemplate> cached = build();
        return cached;
    }

    static bool parseOne(const juce::var& v, ControllerTemplate& t) {
        const auto* o = v.getDynamicObject();
        if (o == nullptr)
            return false;
        t.id = o->getProperty("id").toString();
        t.make = o->getProperty("make").toString();
        t.model = o->getProperty("model").toString();
        t.mode = o->getProperty("mode").toString();
        t.verified = (bool) o->getProperty("verified");
        if (t.id.isEmpty() || t.model.isEmpty())
            return false;
        if (auto* row = o->getProperty("drawbars9").getArray()) {
            if (row->size() == 9) {
                bool ok = true;
                for (int i = 0; i < 9; ++i) {
                    const auto& cell = row->getUnchecked(i);
                    if (!cell.isInt() && !cell.isInt64()) { ok = false; break; }
                    const int cc = (int) cell;
                    if (cc < 0 || cc > 127) { ok = false; break; }
                    t.drawbars9[(size_t) i] = cc;
                }
                t.hasDrawbarRow = ok;
                t.drawbarRowName = o->getProperty("drawbarRowName").toString();
            }
        }
        if (auto* controls = o->getProperty("controls").getArray()) {
            for (const auto& c : *controls) {
                const auto* co = c.getDynamicObject();
                if (co == nullptr)
                    continue;
                const juce::String name = co->getProperty("name").toString();
                const auto ccVar = co->getProperty("cc");
                if (!ccVar.isInt() && !ccVar.isInt64())
                    continue;   // notes / PC / pitch-bend rows stay out
                const int cc = (int) ccVar;
                if (name.isEmpty() || cc < 0 || cc > 127)
                    continue;
                t.controls.push_back({name, cc});
            }
        }
        return !t.controls.empty() || t.hasDrawbarRow;
    }

    static void parseInto(const juce::String& json,
                          std::vector<ControllerTemplate>& out,
                          bool replaceOnIdCollision = false) {
        auto parsed = juce::JSON::parse(json);
        auto ingest = [&](const juce::var& v) {
            ControllerTemplate t;
            if (!parseOne(v, t))
                return;
            if (replaceOnIdCollision) {
                for (auto& existing : out) {
                    if (existing.id == t.id) {
                        existing = std::move(t);
                        return;
                    }
                }
            }
            out.push_back(std::move(t));
        };
        if (const auto* arr = parsed.getArray()) {
            for (const auto& v : *arr)
                ingest(v);
        } else if (parsed.isObject()) {
            ingest(parsed);
        }
    }

    static std::vector<ControllerTemplate> build() {
        std::vector<ControllerTemplate> out;
        parseInto(juce::String::fromUTF8(
                      controllerTemplateLibraryJson(),
                      (int) controllerTemplateLibraryJsonSize()),
                  out, false);

        // User drop-in folders (win over embedded on id collisions).
        std::vector<juce::File> dirs {
            userTemplatesDirectory(),
            juce::File::getSpecialLocation(
                    juce::File::currentExecutableFile)
                .getParentDirectory().getChildFile("controller_templates")
        };
        for (const auto& dir : dirs) {
            if (!dir.isDirectory())
                continue;
            for (const auto& f : dir.findChildFiles(
                     juce::File::findFiles, false, "*.json")) {
                parseInto(f.loadFileAsString(), out, true);
            }
        }

        std::stable_sort(out.begin(), out.end(),
                         [](const ControllerTemplate& a,
                            const ControllerTemplate& b) {
                             if (a.make != b.make)
                                 return a.make.compareIgnoreCase(b.make) < 0;
                             return a.model.compareIgnoreCase(b.model) < 0;
                         });
        return out;
    }
};

} // namespace Fanfare
