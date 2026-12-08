#include "RigSerializer.h"
#include "BundledAssetsData.h"

namespace Fanfare {

namespace {
// Top-level song keys varToSong/songToVar understand; anything else is
// preserved through Song::extra so round-trips never lose foreign data.
bool isKnownSongKey(const juce::Identifier& id) {
    static const juce::Identifier known[] = {
        "version",         "schemaVersion",       "name",
        "fohMasterLevel",  "iemMasterLevel",      "fohOutputOffset",
        "iemOutputOffset", "defaultMidiChannel",  "fohFx",
        "iemFx",           "channels",            "scenes",
        "currentSceneIndex", "notes",             "activeNoteTabIndex",
        "noteFontSize",    "noteIsMonospace",     "freshBuild",
        "onLoadMidi",
        "clickBpm",        "clickBeatsPerBar",
    };
    for (const auto& k : known)
        if (id == k)
            return true;
    return false;
}

juce::StringArray readMidiInputDevices(const juce::var& v) {
    juce::StringArray out;
    auto prop = v.getProperty("midiInputDevices", juce::var());
    if (auto* arr = prop.getArray()) {
        for (const auto& item : *arr) {
            auto s = item.toString().trim();
            if (s.isNotEmpty() && !out.contains(s))
                out.add(s);
        }
    }
    return out;
}

void writeMidiInputDevices(juce::DynamicObject& obj, const juce::StringArray& devs) {
    if (devs.isEmpty())
        return;
    juce::Array<juce::var> arr;
    for (const auto& d : devs)
        if (d.trim().isNotEmpty())
            arr.add(d.trim());
    if (!arr.isEmpty())
        obj.setProperty("midiInputDevices", arr);
}

void readMp3PlayerFromObject(const juce::DynamicObject* mp3Obj, Mp3PlayerSettings& out) {
    if (!mp3Obj) return;
    out.loopMode = mp3Obj->hasProperty("loopMode") ? (int)mp3Obj->getProperty("loopMode") : 0;
    out.shuffle = mp3Obj->hasProperty("shuffle") ? (bool)mp3Obj->getProperty("shuffle") : false;
    out.gain = mp3Obj->hasProperty("gain") ? (float)mp3Obj->getProperty("gain") : 1.0f;
    out.playerMode = mp3Obj->hasProperty("playerMode") ? (int)mp3Obj->getProperty("playerMode") : 0;
    out.splitRouting = mp3Obj->hasProperty("splitRouting") ? (int)mp3Obj->getProperty("splitRouting") : 0;
    out.pitchSemitones = mp3Obj->hasProperty("pitchSemitones") ? (int)mp3Obj->getProperty("pitchSemitones") : 0;
    out.countInBars = mp3Obj->hasProperty("countInBars") ? (int)mp3Obj->getProperty("countInBars") : 0;
    out.quantizeMarkers = mp3Obj->hasProperty("quantizeMarkers") ? (bool)mp3Obj->getProperty("quantizeMarkers") : true;
    out.boundTrackPath = mp3Obj->hasProperty("boundTrackPath") ? mp3Obj->getProperty("boundTrackPath").toString() : "";
    out.boundMarkers.clear();
    if (auto* mArr = mp3Obj->getProperty("boundMarkers").getArray()) {
        for (const auto& mv : *mArr) {
            if (auto* mo = mv.getDynamicObject()) {
                Mp3SectionMarkerSettings mk;
                mk.name = mo->getProperty("name").toString();
                mk.timeSeconds = (double)mo->getProperty("time");
                out.boundMarkers.push_back(mk);
            }
        }
    }
    out.tracks.clear();
    if (auto* arr = mp3Obj->getProperty("tracks").getArray()) {
        for (const auto& tv : *arr) {
            if (auto* to = tv.getDynamicObject()) {
                Mp3TrackSettings ts;
                ts.path = to->hasProperty("path") ? to->getProperty("path").toString() : "";
                ts.title = to->hasProperty("title") ? to->getProperty("title").toString() : "";
                ts.duration = to->hasProperty("duration") ? (double)to->getProperty("duration") : 0.0;
                out.tracks.push_back(ts);
            }
        }
    }
}

juce::DynamicObject* writeMp3PlayerToObject(const Mp3PlayerSettings& mp3) {
    auto* mp3Obj = new juce::DynamicObject();
    mp3Obj->setProperty("loopMode", mp3.loopMode);
    mp3Obj->setProperty("shuffle", mp3.shuffle);
    mp3Obj->setProperty("gain", (double)mp3.gain);
    mp3Obj->setProperty("playerMode", mp3.playerMode);
    mp3Obj->setProperty("splitRouting", mp3.splitRouting);
    mp3Obj->setProperty("pitchSemitones", mp3.pitchSemitones);
    mp3Obj->setProperty("countInBars", mp3.countInBars);
    mp3Obj->setProperty("quantizeMarkers", mp3.quantizeMarkers);
    mp3Obj->setProperty("boundTrackPath", mp3.boundTrackPath);
    juce::Array<juce::var> mArr;
    for (const auto& mk : mp3.boundMarkers) {
        auto* mo = new juce::DynamicObject();
        mo->setProperty("name", mk.name);
        mo->setProperty("time", mk.timeSeconds);
        mArr.add(juce::var(mo));
    }
    mp3Obj->setProperty("boundMarkers", mArr);
    juce::Array<juce::var> mp3Tracks;
    for (const auto& t : mp3.tracks) {
        auto* to = new juce::DynamicObject();
        to->setProperty("path", t.path);
        to->setProperty("title", t.title);
        to->setProperty("duration", t.duration);
        mp3Tracks.add(juce::var(to));
    }
    mp3Obj->setProperty("tracks", mp3Tracks);
    return mp3Obj;
}

void readSlotMidiFilters(const juce::var& v, SongSlot& slot) {
    slot.velocityCurve = (float)(double)v.getProperty("velocityCurve", 0.0);
    slot.velocityMin = (int)v.getProperty("velocityMin", 1);
    slot.velocityMax = (int)v.getProperty("velocityMax", 127);
    slot.allowSustain = (bool)v.getProperty("allowSustain", true);
    slot.allowModWheel = (bool)v.getProperty("allowModWheel", true);
    slot.allowPitchBend = (bool)v.getProperty("allowPitchBend", true);
    slot.allowAftertouch = (bool)v.getProperty("allowAftertouch", true);
    slot.allowProgramChange = (bool)v.getProperty("allowProgramChange", true);
}

void writeSlotMidiFilters(juce::DynamicObject* st, const SongSlot& s) {
    st->setProperty("velocityCurve", (double)s.velocityCurve);
    st->setProperty("velocityMin", s.velocityMin);
    st->setProperty("velocityMax", s.velocityMax);
    st->setProperty("allowSustain", s.allowSustain);
    st->setProperty("allowModWheel", s.allowModWheel);
    st->setProperty("allowPitchBend", s.allowPitchBend);
    st->setProperty("allowAftertouch", s.allowAftertouch);
    st->setProperty("allowProgramChange", s.allowProgramChange);
}
}

bool RigSerializer::readSongFromFile(const juce::File& file, Song& outSong) {
    LoadResult result = load(file);
    if (!result.ok)
        return false;

    if (!varToSong(result.rig, outSong))
        return false;

    if (outSong.name.isEmpty())
        outSong.name = file.getFileNameWithoutExtension();

    return true;
}

bool RigSerializer::writeSongToFile(const juce::File& file, const Song& song) {
    return save(file, serializeSong(song));
}

juce::String RigSerializer::serializeSong(const Song& song) {
    return juce::JSON::toString(songToVar(song));
}

SongClickSettings RigSerializer::readSongClickSettings(const juce::var& rig) {
    SongClickSettings click;
    const auto isNumeric = [](const juce::var& value) {
        return value.isInt() || value.isInt64() || value.isDouble();
    };
    const auto tempo = rig.getProperty("clickBpm", {});
    if (isNumeric(tempo)) {
        const double bpm = tempo;
        if (bpm >= 30.0 && bpm <= 260.0)
            click.bpm = bpm;
    }
    const auto signature = rig.getProperty("clickBeatsPerBar", {});
    if (isNumeric(signature)) {
        const double beats = signature;
        if (beats == 2 || beats == 3 || beats == 4 || beats == 6)
            click.beatsPerBar = static_cast<int>(beats);
    }
    return click;
}

void RigSerializer::writeSongClickSettings(juce::DynamicObject& rig,
                                           const SongClickSettings& click) {
    if (click.bpm)
        rig.setProperty("clickBpm", *click.bpm);
    if (click.beatsPerBar)
        rig.setProperty("clickBeatsPerBar", *click.beatsPerBar);
}

bool RigSerializer::varToSong(const juce::var& rig, Song& out) {
    if (!rig.isObject())
        return false;

    // Stash keys this struct doesn't model (newer schema fields, third-party
    // tools) so the next save writes them back instead of dropping them.
    {
        auto* extras = new juce::DynamicObject();
        if (auto* obj = rig.getDynamicObject()) {
            for (const auto& prop : obj->getProperties())
                if (!isKnownSongKey(prop.name))
                    extras->setProperty(prop.name, prop.value);
        }
        out.extra = juce::var(extras);
    }

    out.fohMasterLevel = (float)rig.getProperty("fohMasterLevel", 1.0);
    out.iemMasterLevel = (float)rig.getProperty("iemMasterLevel", 1.0);
    out.fohOutputOffset = rig.getProperty("fohOutputOffset",
                                          FanfareConstants::kDefaultFohOutputOffset);
    out.iemOutputOffset = rig.getProperty("iemOutputOffset",
                                          FanfareConstants::kDefaultIemOutputOffset);
    out.defaultMidiChannel = rig.getProperty("defaultMidiChannel",
                                             FanfareConstants::kDefaultMidiChannel);
    out.click = readSongClickSettings(rig);

    auto readPluginState = [](const juce::var& v) {
        PluginState ps;
        if (v.isObject()) {
            ps.name = v.getProperty("name", "").toString();
            ps.path = v.getProperty("path", "").toString();
            ps.stateBase64 = v.getProperty("state", "").toString();
            ps.uid = (int)v.getProperty("uid", 0);
            ps.lowNote = (int)v.getProperty("lowNote", 0);
            ps.highNote = (int)v.getProperty("highNote", 127);
            ps.level = (float)v.getProperty("level", 1.0);
            ps.enabled = (bool)v.getProperty("enabled", true);
            ps.midiChannel = (int)v.getProperty("midiChannel", 0);
            ps.parallel = (bool)v.getProperty("parallel", false);
            ps.isMidiOut = v.getProperty("isMidiOut", false);
            ps.midiOutDevice = v.getProperty("midiOutDevice", "").toString();
            ps.midiOutChannel = (int)v.getProperty("midiOutChannel", 1);
            ps.isSynth = (bool)v.getProperty("isSynth", false);
            ps.synthState = v.getProperty("synthState", juce::var());
            ps.isFm = (bool)v.getProperty("isFm", false);
            ps.fmState = v.getProperty("fmState", juce::var());
            ps.isB3 = (bool)v.getProperty("isB3", false);
            ps.b3State = v.getProperty("b3State", juce::var());
            ps.isEp = (bool)v.getProperty("isEp", false);
            ps.epState = v.getProperty("epState", juce::var());
            ps.isPedalboard = (bool)v.getProperty("isPedalboard", false);
            ps.pedalboardState = v.getProperty("pedalboardState", juce::var());
        }
        return ps;
    };

    if (auto* a = rig.getProperty("fohFx", juce::var()).getArray())
        for (int i = 0; i < a->size(); ++i)
            out.fohFx.push_back(readPluginState(a->getReference(i)));

    if (auto* a = rig.getProperty("iemFx", juce::var()).getArray())
        for (int i = 0; i < a->size(); ++i)
            out.iemFx.push_back(readPluginState(a->getReference(i)));

    if (auto* chans = rig.getProperty("channels", juce::var()).getArray()) {
        for (int i = 0; i < chans->size(); ++i) {
            const auto& cv = chans->getReference(i);
            if (!cv.isObject())
                continue;

            SongSlot slot;
            slot.name = cv.getProperty("name", "Slot").toString();
            slot.iconIndex = cv.getProperty("iconIndex", 0);
            slot.channelColor = juce::Colour::fromString(
                cv.getProperty("channelColor", "#ff2a2a2a").toString());
            slot.level = (float)cv.getProperty("level", 0.8);
            slot.fohEnabled = cv.getProperty("foh", true);
            slot.iemEnabled = cv.getProperty("iem", true);
            slot.fadersLinked = cv.getProperty("fadersLinked", true);
            slot.bypassed = cv.getProperty("mute", false);
            slot.inputChannelIndex = cv.getProperty("inputIndex", -1);
            slot.inputStereo = (bool)cv.getProperty("inputStereo", i > 0);
            slot.aux1Send = (float)cv.getProperty("aux1", 0.0);
            slot.aux2Send = (float)cv.getProperty("aux2", 0.0);
            slot.iemOffset = (float)cv.getProperty("iemOffset", 1.0);
            slot.transposeOctaves = cv.getProperty("transposeOctaves", 0);
            slot.transposeSemitones = cv.getProperty("transposeSemitones", 0);
            readSlotMidiFilters(cv, slot);
            slot.lowNote = cv.getProperty("lowNote", 0);
            slot.highNote = cv.getProperty("highNote", 127);
            slot.fohCC = cv.getProperty("fohCC", -1);
            slot.iemCC = cv.getProperty("iemCC", -1);
            slot.muteCC = cv.getProperty("muteCC", -1);
            slot.swapCC = cv.getProperty("swapCC", -1);
            slot.swapA = cv.getProperty("swapA", -1);
            slot.swapB = cv.getProperty("swapB", -1);
            slot.midiChannelOverride = cv.getProperty("midiChannel", -1);
            slot.midiInputDevices = readMidiInputDevices(cv);
            slot.sharedSustain = (bool)cv.getProperty("sharedSustain", false);
            slot.outputTarget = cv.getProperty("outputTarget", -1);
            slot.visibleChainSlots = juce::jlimit(3, 12, (int)cv.getProperty("visibleChainSlots", 3));

            juce::String ccList = cv.getProperty("allowedCCs", "64").toString();
            juce::StringArray toks;
            toks.addTokens(ccList, ",", "");
            for (auto& t : toks)
                if (t.isNotEmpty())
                    slot.allowedCCs.insert(t.getIntValue());


            // Arpeggiator & Harmonizer
            if (auto* av = cv.getProperty("arpeggiator", juce::var()).getDynamicObject())
                readArpFromObject(juce::var(av), slot.arpeggiator, false);
            if (auto* hv = cv.getProperty("harmonizer", juce::var()).getDynamicObject())
                readHarmFromObject(juce::var(hv), slot.harmonizer, false);
            if (auto* sv = cv.getProperty("sampler", juce::var()).getDynamicObject()) {
                slot.sampler.enabled = sv->getProperty("enabled");
                if (auto* sls = sv->getProperty("slots").getArray()) {
                    for (int sIdx = 0; sIdx < juce::jmin(8, sls->size()); ++sIdx) {
                        const auto& slo = sls->getReference(sIdx);
                        if (slo.isObject()) {
                            slot.sampler.slots[sIdx].wavPath = slo.getProperty("wavPath", "").toString();
                            slot.sampler.slots[sIdx].rootNote = slo.getProperty("rootNote", 60);
                            slot.sampler.slots[sIdx].keyLow = slo.getProperty("keyLow", 0);
                            slot.sampler.slots[sIdx].keyHigh = slo.getProperty("keyHigh", 127);
                            slot.sampler.slots[sIdx].pitchOffsetSemitones = (float)slo.getProperty("pitchOffset", 0.0);
                            slot.sampler.slots[sIdx].volume = (float)slo.getProperty("volume", 1.0);
                            slot.sampler.slots[sIdx].startRatio = (float)slo.getProperty("startRatio", 0.0);
                            slot.sampler.slots[sIdx].endRatio = (float)slo.getProperty("endRatio", 1.0);
                            slot.sampler.slots[sIdx].isLooping = slo.getProperty("isLooping", false);
                            slot.sampler.slots[sIdx].volumeCC = slo.getProperty("volumeCC", -1);
                            slot.sampler.slots[sIdx].attackSec = (float)slo.getProperty("attackSec", 0.005);
                            slot.sampler.slots[sIdx].decaySec = (float)slo.getProperty("decaySec", 0.25);
                            slot.sampler.slots[sIdx].sustainLevel = (float)slo.getProperty("sustainLevel", 1.0);
                            slot.sampler.slots[sIdx].releaseSec = (float)slo.getProperty("releaseSec", 0.15);
                        }
                    }
                }
            }
            // Fanfare Synth (native) — whole patch rides as one JSON object
            if (auto* syv = cv.getProperty("synth", juce::var()).getDynamicObject()) {
                slot.synth.enabled = syv->getProperty("enabled");
                slot.synth.state = juce::var(syv);
            }
            if (auto* fmv = cv.getProperty("fm", juce::var()).getDynamicObject()) {
                slot.fm.enabled = fmv->getProperty("enabled");
                slot.fm.state = juce::var(fmv);
            }
            if (auto* mp3Obj = cv.getProperty("mp3Player", juce::var()).getDynamicObject()) {
                readMp3PlayerFromObject(mp3Obj, slot.mp3Player);
            }
            if (auto* so = cv.getProperty("strip", juce::var()).getDynamicObject())
                readStripFromObject(juce::var(so), slot.strip, true);

            if (auto* maps = cv.getProperty("ccMappings", juce::var()).getArray()) {
                for (int m = 0; m < maps->size(); ++m) {
                    const auto& mv = maps->getReference(m);
                    if (!mv.isObject())
                        continue;
                    CCMapping cm;
                    cm.cc = mv.getProperty("cc", -1);
                    cm.chainIndex = mv.getProperty("chainIndex", 0);
                    cm.paramId = mv.getProperty("paramId", "").toString();
                    cm.parameterIndex =
                        mv.getProperty("paramIndex", mv.getProperty("parameterIndex", -1));
                    cm.minValue = (float)mv.getProperty("minValue", 0.0);
                    cm.maxValue = (float)mv.getProperty("maxValue", 1.0);
                    cm.invert = mv.getProperty("invert", false);
                    cm.toggle = mv.getProperty("toggle", false);
                    slot.ccMappings.push_back(cm);
                }
            }

            if (auto* pts = cv.getProperty("ccPassthroughs", juce::var()).getArray()) {
                for (int m = 0; m < pts->size(); ++m) {
                    const auto& pv = pts->getReference(m);
                    if (!pv.isObject())
                        continue;
                    CCPassthrough cp;
                    cp.incomingCC = pv.getProperty("incomingCC", -1);
                    cp.outgoingCC = pv.getProperty("outgoingCC", -1);
                    if (cp.incomingCC >= 0 && cp.outgoingCC >= 0)
                        slot.ccPassthroughs.push_back(cp);
                }
            }

            if (auto* ch = cv.getProperty("chain", juce::var()).getArray())
                for (int p = 0; p < ch->size(); ++p)
                    slot.chain.push_back(readPluginState(ch->getReference(p)));

            out.slots.push_back(slot);
        }
    }

    if (rig.hasProperty("onLoadMidi"))
        out.onLoadMidi = readOnLoadMidiArray(rig.getProperty("onLoadMidi", juce::var()));

    if (auto* scs = rig.getProperty("scenes", juce::var()).getArray()) {
        for (int i = 0; i < scs->size(); ++i) {
            const auto& sv = scs->getReference(i);
            if (!sv.isObject())
                continue;
            Scene sc(sv.getProperty("name", "Scene").toString());
            sc.midiProgramChange = sv.getProperty("midiProgramChange", -1);
            sc.midiChannel = sv.getProperty("midiChannel", 0);
            sc.colorArgb = static_cast<juce::uint32>((juce::int64)sv.getProperty("colorArgb", 0));
            sc.onLoadMidi = readOnLoadMidiArray(sv.getProperty("onLoadMidi", juce::var()));
            if (auto* sts = sv.getProperty("states", juce::var()).getArray()) {
                for (int s = 0; s < sts->size(); ++s) {
                    const auto& stv = sts->getReference(s);
                    SlotState st;
                    st.bypassed = stv.getProperty("bypassed", false);
                    st.fohLevel = (float)stv.getProperty("fohLevel", stv.getProperty("level", 0.8));
                    st.iemLevel = (float)stv.getProperty("iemLevel", st.fohLevel);
                    st.fohEnabled = stv.getProperty("foh", true);
                    st.iemEnabled = stv.getProperty("iem", true);
                    st.fadersLinked = stv.getProperty("fadersLinked", true);
                    st.aux1Send = (float)stv.getProperty("aux1Send", 0.0);
                    st.aux2Send = (float)stv.getProperty("aux2Send", 0.0);
                    st.iemOffset = (float)stv.getProperty("iemOffset", 1.0);
                    st.transposeOctaves = stv.getProperty("transposeOctaves", 0);
                    st.transposeSemitones = stv.getProperty("transposeSemitones", 0);
                    st.lowNote = stv.getProperty("lowNote", 0);
                    st.highNote = stv.getProperty("highNote", 127);

                    auto* stDyn = stv.getDynamicObject();
                    st.hasMusetteAndChannelMode = stDyn != nullptr &&
                                                  (stDyn->hasProperty("musetteEnabled") ||
                                                   stDyn->hasProperty("channelMode"));
                    readStripFromObject(stv, st.strip, st.hasMusetteAndChannelMode);
                    readArpFromObject(stv, st.arp, true);
                    readHarmFromObject(stv, st.harm, true);

                    st.samplerEnabled = stv.getProperty("samplerEnabled", false);
                    if (stDyn != nullptr) {
                        st.hasMidiCcState = stDyn->hasProperty("fohCC") ||
                                            stDyn->hasProperty("iemCC") ||
                                            stDyn->hasProperty("muteCC") ||
                                            stDyn->hasProperty("midiChannel");
                    }
                    if (st.hasMidiCcState) {
                        st.fohCC = stv.getProperty("fohCC", -1);
                        st.iemCC = stv.getProperty("iemCC", -1);
                        st.muteCC = stv.getProperty("muteCC", -1);
                        st.midiChannelOverride = stv.getProperty("midiChannel", -1);
                        st.midiInputDevices = readMidiInputDevices(stv);
                        st.sharedSustain = (bool)stv.getProperty("sharedSustain", false);
                    }

                    sc.slotStates.push_back(st);
                }
            }
            out.scenes.push_back(sc);
        }
    }

    out.currentSceneIndex = rig.getProperty("currentSceneIndex", 0);
    if (out.scenes.empty())
        out.currentSceneIndex = 0;
    else
        out.currentSceneIndex = juce::jlimit(0, (int)out.scenes.size() - 1, out.currentSceneIndex);

    // Notes / Gig Notepad tabs
    if (auto* noteArr = rig.getProperty("notes", juce::var()).getArray()) {
        for (int i = 0; i < noteArr->size(); ++i) {
            const auto& nv = noteArr->getReference(i);
            if (nv.isObject()) {
                NoteTab nt;
                nt.title = nv.getProperty("title", "Notes").toString();
                nt.content = nv.getProperty("content", "").toString();
                nt.pdfPath = nv.getProperty("pdfPath", "").toString();
                nt.pdfPage = (int)nv.getProperty("pdfPage", 0);
                out.notes.push_back(nt);
            }
        }
    }
    out.activeNoteTabIndex = rig.getProperty("activeNoteTabIndex", 0);
    out.noteFontSize = (float)rig.getProperty("noteFontSize", 20.0);
    out.noteIsMonospace = (bool)rig.getProperty("noteIsMonospace", true);
    out.freshBuild = (bool)rig.getProperty("freshBuild", false);

    return true;
}

juce::var RigSerializer::songToVar(const Song& song) {
    auto* rig = new juce::DynamicObject();
    rig->setProperty("version", kCurrentSchemaVersion);
    rig->setProperty("schemaVersion", kCurrentSchemaVersion);
    rig->setProperty("fohMasterLevel", (double)song.fohMasterLevel);
    rig->setProperty("iemMasterLevel", (double)song.iemMasterLevel);
    rig->setProperty("fohOutputOffset", song.fohOutputOffset);
    rig->setProperty("iemOutputOffset", song.iemOutputOffset);
    rig->setProperty("defaultMidiChannel", song.defaultMidiChannel);
    writeSongClickSettings(*rig, song.click);

    auto writePluginState = [](const PluginState& ps) {
        auto* o = new juce::DynamicObject();
        o->setProperty("name", ps.name);
        o->setProperty("state", ps.stateBase64);
        o->setProperty("uid", ps.uid);
        o->setProperty("path", ps.path);
        o->setProperty("lowNote", ps.lowNote);
        o->setProperty("highNote", ps.highNote);
        o->setProperty("level", (double)ps.level);
        o->setProperty("enabled", ps.enabled);
        if (ps.midiChannel != 0)
            o->setProperty("midiChannel", ps.midiChannel);
        if (ps.parallel)
            o->setProperty("parallel", true);
        o->setProperty("isMidiOut", ps.isMidiOut);
        o->setProperty("midiOutDevice", ps.midiOutDevice);
        o->setProperty("midiOutChannel", ps.midiOutChannel);
        o->setProperty("isSynth", ps.isSynth);
        if (ps.synthState.isObject())
            o->setProperty("synthState", ps.synthState);
        o->setProperty("isFm", ps.isFm);
        if (ps.fmState.isObject())
            o->setProperty("fmState", ps.fmState);
        o->setProperty("isB3", ps.isB3);
        if (ps.b3State.isObject())
            o->setProperty("b3State", ps.b3State);
        o->setProperty("isEp", ps.isEp);
        if (ps.epState.isObject())
            o->setProperty("epState", ps.epState);
        o->setProperty("isPedalboard", ps.isPedalboard);
        if (ps.pedalboardState.isObject())
            o->setProperty("pedalboardState", ps.pedalboardState);
        return juce::var(o);
    };

    juce::Array<juce::var> fohNodes;
    for (const auto& ps : song.fohFx) {
        if (ps.path.isNotEmpty())
            fohNodes.add(writePluginState(ps));
        else
            fohNodes.add(juce::var());
    }
    rig->setProperty("fohFx", fohNodes);

    juce::Array<juce::var> iemNodes;
    for (const auto& ps : song.iemFx) {
        if (ps.path.isNotEmpty())
            iemNodes.add(writePluginState(ps));
        else
            iemNodes.add(juce::var());
    }
    rig->setProperty("iemFx", iemNodes);

    juce::Array<juce::var> channelNodes;
    for (const auto& s : song.slots) {
        auto* st = new juce::DynamicObject();
        st->setProperty("name", s.name);
        st->setProperty("iconIndex", s.iconIndex);
        st->setProperty("channelColor", s.channelColor.toString());
        st->setProperty("level", (double)s.level);
        st->setProperty("foh", s.fohEnabled);
        st->setProperty("iem", s.iemEnabled);
        st->setProperty("fadersLinked", s.fadersLinked);
        st->setProperty("mute", s.bypassed);
        st->setProperty("inputIndex", s.inputChannelIndex);
        st->setProperty("inputStereo", s.inputStereo);
        st->setProperty("aux1", (double)s.aux1Send);
        st->setProperty("aux2", (double)s.aux2Send);
        st->setProperty("iemOffset", (double)s.iemOffset);
        st->setProperty("transposeOctaves", s.transposeOctaves);
        st->setProperty("transposeSemitones", s.transposeSemitones);
        writeSlotMidiFilters(st, s);
        st->setProperty("lowNote", s.lowNote);
        st->setProperty("highNote", s.highNote);

        juce::String ccList;
        for (int cc : s.allowedCCs)
            ccList += juce::String(cc) + ",";
        st->setProperty("allowedCCs", ccList);

        st->setProperty("fohCC", s.fohCC);
        st->setProperty("iemCC", s.iemCC);
        st->setProperty("muteCC", s.muteCC);
        st->setProperty("swapCC", s.swapCC);
        st->setProperty("swapA", s.swapA);
        st->setProperty("swapB", s.swapB);
        st->setProperty("midiChannel", s.midiChannelOverride);
        writeMidiInputDevices(*st, s.midiInputDevices);
        if (s.sharedSustain)
            st->setProperty("sharedSustain", true);
        st->setProperty("outputTarget", s.outputTarget);
        if (s.visibleChainSlots != 3)
            st->setProperty("visibleChainSlots", s.visibleChainSlots);

        auto* stripObj = new juce::DynamicObject();
        writeStripToObject(*stripObj, s.strip, true);
        st->setProperty("strip", stripObj);
        auto* arpObj = new juce::DynamicObject();
        writeArpToObject(*arpObj, s.arpeggiator, false);
        st->setProperty("arpeggiator", arpObj);
        auto* harmObj = new juce::DynamicObject();
        writeHarmToObject(*harmObj, s.harmonizer, false);
        st->setProperty("harmonizer", harmObj);

        auto* samplerObj = new juce::DynamicObject();
        samplerObj->setProperty("enabled", s.sampler.enabled);
        juce::Array<juce::var> samplerSlots;
        for (int idx = 0; idx < 8; ++idx) {
            auto* slo = new juce::DynamicObject();
            slo->setProperty("wavPath", s.sampler.slots[idx].wavPath);
            slo->setProperty("rootNote", s.sampler.slots[idx].rootNote);
            slo->setProperty("keyLow", s.sampler.slots[idx].keyLow);
            slo->setProperty("keyHigh", s.sampler.slots[idx].keyHigh);
            slo->setProperty("pitchOffset", (double)s.sampler.slots[idx].pitchOffsetSemitones);
            slo->setProperty("volume", (double)s.sampler.slots[idx].volume);
            slo->setProperty("startRatio", (double)s.sampler.slots[idx].startRatio);
            slo->setProperty("endRatio", (double)s.sampler.slots[idx].endRatio);
            slo->setProperty("isLooping", s.sampler.slots[idx].isLooping);
            slo->setProperty("volumeCC", s.sampler.slots[idx].volumeCC);
            slo->setProperty("attackSec", (double)s.sampler.slots[idx].attackSec);
            slo->setProperty("decaySec", (double)s.sampler.slots[idx].decaySec);
            slo->setProperty("sustainLevel", (double)s.sampler.slots[idx].sustainLevel);
            slo->setProperty("releaseSec", (double)s.sampler.slots[idx].releaseSec);
            samplerSlots.add(juce::var(slo));
        }
        samplerObj->setProperty("slots", samplerSlots);
        st->setProperty("sampler", samplerObj);

        // Fanfare Synth (native) — state var already includes "enabled"
        if (s.synth.state.isObject())
            st->setProperty("synth", s.synth.state);
        if (s.fm.state.isObject())
            st->setProperty("fm", s.fm.state);

        st->setProperty("mp3Player", writeMp3PlayerToObject(s.mp3Player));

        juce::Array<juce::var> ccMappingNodes;
        for (const auto& m : s.ccMappings) {
            auto* mo = new juce::DynamicObject();
            mo->setProperty("cc", m.cc);
            mo->setProperty("chainIndex", m.chainIndex);
            mo->setProperty("paramId", m.paramId);
            mo->setProperty("paramIndex", m.parameterIndex);
            mo->setProperty("minValue", (double)m.minValue);
            mo->setProperty("maxValue", (double)m.maxValue);
            mo->setProperty("invert", m.invert);
            mo->setProperty("toggle", m.toggle);
            ccMappingNodes.add(juce::var(mo));
        }
        st->setProperty("ccMappings", ccMappingNodes);

        juce::Array<juce::var> ccPassthroughNodes;
        for (const auto& pt : s.ccPassthroughs) {
            auto* po = new juce::DynamicObject();
            po->setProperty("incomingCC", pt.incomingCC);
            po->setProperty("outgoingCC", pt.outgoingCC);
            ccPassthroughNodes.add(juce::var(po));
        }
        st->setProperty("ccPassthroughs", ccPassthroughNodes);

        juce::Array<juce::var> chainNodes;
        for (const auto& ps : s.chain) {
            if (ps.path.isNotEmpty() || ps.isMidiOut || ps.isSynth || ps.isFm || ps.isB3 || ps.isEp || ps.isPedalboard)
                chainNodes.add(writePluginState(ps));
            else
                chainNodes.add(juce::var());
        }
        st->setProperty("chain", chainNodes);
        channelNodes.add(juce::var(st));
    }
    rig->setProperty("channels", channelNodes);

    juce::Array<juce::var> sceneNodes;
    for (const auto& scene : song.scenes) {
        auto* so = new juce::DynamicObject();
        so->setProperty("name", scene.name);
        so->setProperty("midiProgramChange", scene.midiProgramChange);
        so->setProperty("midiChannel", scene.midiChannel);
        if (!scene.onLoadMidi.empty())
            so->setProperty("onLoadMidi", writeOnLoadMidiArray(scene.onLoadMidi));
        so->setProperty("colorArgb", (juce::int64)scene.colorArgb);
        juce::Array<juce::var> states;
        for (const auto& ss : scene.slotStates) {
            auto* sso = new juce::DynamicObject();
            sso->setProperty("bypassed", ss.bypassed);
            sso->setProperty("level", (double)ss.fohLevel);
            sso->setProperty("fohLevel", (double)ss.fohLevel);
            sso->setProperty("iemLevel", (double)ss.iemLevel);
            sso->setProperty("foh", ss.fohEnabled);
            sso->setProperty("iem", ss.iemEnabled);
            sso->setProperty("fadersLinked", ss.fadersLinked);
            sso->setProperty("aux1Send", (double)ss.aux1Send);
            sso->setProperty("aux2Send", (double)ss.aux2Send);
            sso->setProperty("iemOffset", (double)ss.iemOffset);
            sso->setProperty("transposeOctaves", ss.transposeOctaves);
            sso->setProperty("transposeSemitones", ss.transposeSemitones);
            sso->setProperty("lowNote", ss.lowNote);
            sso->setProperty("highNote", ss.highNote);

            writeStripToObject(*sso, ss.strip, ss.hasMusetteAndChannelMode);
            writeArpToObject(*sso, ss.arp, true);
            writeHarmToObject(*sso, ss.harm, true);

            sso->setProperty("samplerEnabled", ss.samplerEnabled);
            if (ss.hasMidiCcState) {
                sso->setProperty("fohCC", ss.fohCC);
                sso->setProperty("iemCC", ss.iemCC);
                sso->setProperty("muteCC", ss.muteCC);
                sso->setProperty("midiChannel", ss.midiChannelOverride);
                writeMidiInputDevices(*sso, ss.midiInputDevices);
                if (ss.sharedSustain)
                    sso->setProperty("sharedSustain", true);
            }

            states.add(juce::var(sso));
        }
        so->setProperty("states", states);
        sceneNodes.add(juce::var(so));
    }
    rig->setProperty("scenes", sceneNodes);
    if (!song.onLoadMidi.empty())
        rig->setProperty("onLoadMidi", writeOnLoadMidiArray(song.onLoadMidi));
    rig->setProperty("currentSceneIndex", song.currentSceneIndex);

    juce::Array<juce::var> noteNodes;
    for (const auto& nt : song.notes) {
        auto* no = new juce::DynamicObject();
        no->setProperty("title", nt.title);
        no->setProperty("content", nt.content);
        if (nt.pdfPath.isNotEmpty()) {
            no->setProperty("pdfPath", nt.pdfPath);
            no->setProperty("pdfPage", nt.pdfPage);
        }
        noteNodes.add(juce::var(no));
    }
    rig->setProperty("notes", noteNodes);
    rig->setProperty("activeNoteTabIndex", song.activeNoteTabIndex);
    rig->setProperty("noteFontSize", (double)song.noteFontSize);
    rig->setProperty("noteIsMonospace", song.noteIsMonospace);
    rig->setProperty("freshBuild", song.freshBuild);

    // Re-attach keys captured on load (Song::extra) unless the struct now
    // models them explicitly.
    if (auto* extras = song.extra.getDynamicObject()) {
        for (const auto& prop : extras->getProperties())
            if (!rig->hasProperty(prop.name))
                rig->setProperty(prop.name, prop.value);
    }

    return juce::var(rig);
}

juce::var RigSerializer::serializeStripVar(const SongSlot& slot) {
    auto writePluginState = [](const PluginState& ps) {
        auto* o = new juce::DynamicObject();
        o->setProperty("name", ps.name);
        o->setProperty("state", ps.stateBase64);
        o->setProperty("uid", ps.uid);
        o->setProperty("path", ps.path);
        o->setProperty("lowNote", ps.lowNote);
        o->setProperty("highNote", ps.highNote);
        o->setProperty("level", (double)ps.level);
        o->setProperty("enabled", ps.enabled);
        if (ps.midiChannel != 0)
            o->setProperty("midiChannel", ps.midiChannel);
        if (ps.parallel)
            o->setProperty("parallel", true);
        o->setProperty("isMidiOut", ps.isMidiOut);
        o->setProperty("midiOutDevice", ps.midiOutDevice);
        o->setProperty("midiOutChannel", ps.midiOutChannel);
        o->setProperty("isSynth", ps.isSynth);
        if (ps.synthState.isObject())
            o->setProperty("synthState", ps.synthState);
        o->setProperty("isFm", ps.isFm);
        if (ps.fmState.isObject())
            o->setProperty("fmState", ps.fmState);
        o->setProperty("isB3", ps.isB3);
        if (ps.b3State.isObject())
            o->setProperty("b3State", ps.b3State);
        o->setProperty("isEp", ps.isEp);
        if (ps.epState.isObject())
            o->setProperty("epState", ps.epState);
        o->setProperty("isPedalboard", ps.isPedalboard);
        if (ps.pedalboardState.isObject())
            o->setProperty("pedalboardState", ps.pedalboardState);
        return juce::var(o);
    };

    auto* st = new juce::DynamicObject();
    st->setProperty("stripFormat", 1);
    st->setProperty("name", slot.name);
    st->setProperty("iconIndex", slot.iconIndex);
    st->setProperty("channelColor", slot.channelColor.toString());
    st->setProperty("level", (double)slot.level);
    st->setProperty("foh", slot.fohEnabled);
    st->setProperty("iem", slot.iemEnabled);
    st->setProperty("fadersLinked", slot.fadersLinked);
    st->setProperty("mute", slot.bypassed);
    st->setProperty("inputIndex", slot.inputChannelIndex);
    st->setProperty("inputStereo", slot.inputStereo);
    st->setProperty("aux1", (double)slot.aux1Send);
    st->setProperty("aux2", (double)slot.aux2Send);
    st->setProperty("iemOffset", (double)slot.iemOffset);
    st->setProperty("transposeOctaves", slot.transposeOctaves);
    st->setProperty("transposeSemitones", slot.transposeSemitones);
    writeSlotMidiFilters(st, slot);
    st->setProperty("lowNote", slot.lowNote);
    st->setProperty("highNote", slot.highNote);

    juce::String ccList;
    for (int cc : slot.allowedCCs)
        ccList += juce::String(cc) + ",";
    st->setProperty("allowedCCs", ccList);
    st->setProperty("fohCC", slot.fohCC);
    st->setProperty("iemCC", slot.iemCC);
    st->setProperty("muteCC", slot.muteCC);
    st->setProperty("swapCC", slot.swapCC);
    st->setProperty("swapA", slot.swapA);
    st->setProperty("swapB", slot.swapB);
    st->setProperty("midiChannel", slot.midiChannelOverride);
    writeMidiInputDevices(*st, slot.midiInputDevices);
    if (slot.sharedSustain)
        st->setProperty("sharedSustain", true);
    st->setProperty("outputTarget", slot.outputTarget);
    if (slot.visibleChainSlots != 3)
        st->setProperty("visibleChainSlots", slot.visibleChainSlots);

    auto* stripObj = new juce::DynamicObject();
    writeStripToObject(*stripObj, slot.strip, true);
    st->setProperty("strip", stripObj);
    auto* arpObj = new juce::DynamicObject();
    writeArpToObject(*arpObj, slot.arpeggiator, false);
    st->setProperty("arpeggiator", arpObj);
    auto* harmObj = new juce::DynamicObject();
    writeHarmToObject(*harmObj, slot.harmonizer, false);
    st->setProperty("harmonizer", harmObj);

        auto* samplerObj = new juce::DynamicObject();
        samplerObj->setProperty("enabled", slot.sampler.enabled);
        juce::Array<juce::var> samplerSlots;
        for (int idx = 0; idx < 8; ++idx) {
            auto* slo = new juce::DynamicObject();
            slo->setProperty("wavPath", slot.sampler.slots[idx].wavPath);
            slo->setProperty("rootNote", slot.sampler.slots[idx].rootNote);
            slo->setProperty("keyLow", slot.sampler.slots[idx].keyLow);
            slo->setProperty("keyHigh", slot.sampler.slots[idx].keyHigh);
            slo->setProperty("pitchOffset", (double)slot.sampler.slots[idx].pitchOffsetSemitones);
            slo->setProperty("volume", (double)slot.sampler.slots[idx].volume);
            slo->setProperty("startRatio", (double)slot.sampler.slots[idx].startRatio);
            slo->setProperty("endRatio", (double)slot.sampler.slots[idx].endRatio);
            slo->setProperty("isLooping", slot.sampler.slots[idx].isLooping);
            slo->setProperty("volumeCC", slot.sampler.slots[idx].volumeCC);
            slo->setProperty("attackSec", (double)slot.sampler.slots[idx].attackSec);
            slo->setProperty("decaySec", (double)slot.sampler.slots[idx].decaySec);
            slo->setProperty("sustainLevel", (double)slot.sampler.slots[idx].sustainLevel);
            slo->setProperty("releaseSec", (double)slot.sampler.slots[idx].releaseSec);
            samplerSlots.add(juce::var(slo));
        }
        samplerObj->setProperty("slots", samplerSlots);
        st->setProperty("sampler", samplerObj);

        // Fanfare Synth (native) — state var already includes "enabled"
        if (slot.synth.state.isObject())
            st->setProperty("synth", slot.synth.state);
        if (slot.fm.state.isObject())
            st->setProperty("fm", slot.fm.state);

        st->setProperty("mp3Player", writeMp3PlayerToObject(slot.mp3Player));

    juce::Array<juce::var> ccMappingNodes;
    for (const auto& m : slot.ccMappings) {
        auto* mo = new juce::DynamicObject();
        mo->setProperty("cc", m.cc);
        mo->setProperty("chainIndex", m.chainIndex);
        mo->setProperty("paramId", m.paramId);
        mo->setProperty("paramIndex", m.parameterIndex);
        mo->setProperty("minValue", (double)m.minValue);
        mo->setProperty("maxValue", (double)m.maxValue);
        mo->setProperty("invert", m.invert);
        mo->setProperty("toggle", m.toggle);
        ccMappingNodes.add(juce::var(mo));
    }
    st->setProperty("ccMappings", ccMappingNodes);

    juce::Array<juce::var> ccPassthroughNodes;
    for (const auto& pt : slot.ccPassthroughs) {
        auto* po = new juce::DynamicObject();
        po->setProperty("incomingCC", pt.incomingCC);
        po->setProperty("outgoingCC", pt.outgoingCC);
        ccPassthroughNodes.add(juce::var(po));
    }
    st->setProperty("ccPassthroughs", ccPassthroughNodes);

    juce::Array<juce::var> chainNodes;
    for (const auto& ps : slot.chain) {
        if (ps.path.isNotEmpty() || ps.isMidiOut || ps.isSynth || ps.isFm || ps.isB3 || ps.isEp || ps.isPedalboard)
            chainNodes.add(writePluginState(ps));
        else
            chainNodes.add(juce::var());
    }
    st->setProperty("chain", chainNodes);

    return juce::var(st);
}

juce::String RigSerializer::serializeStrip(const SongSlot& slot) {
    return juce::JSON::toString(serializeStripVar(slot));
}

juce::String RigSerializer::serializeMultiStrip(const std::vector<SongSlot>& slots,
                                                const juce::String& multiName) {
    if (slots.size() == 1)
        return serializeStrip(slots[0]);
    auto* root = new juce::DynamicObject();
    root->setProperty("stripFormat", 2);
    root->setProperty("multiStrip", true);
    if (multiName.isNotEmpty())
        root->setProperty("name", multiName);
    juce::Array<juce::var> arr;
    for (const auto& s : slots)
        arr.add(serializeStripVar(s));
    root->setProperty("strips", arr);
    return juce::JSON::toString(juce::var(root));
}

bool RigSerializer::parseStripVar(const juce::var& cv, SongSlot& outSlot) {
    if (!cv.isObject())
        return false;

    outSlot.name = cv.getProperty("name", "Strip").toString();
    outSlot.iconIndex = cv.getProperty("iconIndex", 0);
    outSlot.channelColor = juce::Colour::fromString(
        cv.getProperty("channelColor", "#ff2a2a2a").toString());
    outSlot.level = (float)cv.getProperty("level", 0.8);
    outSlot.fohEnabled = cv.getProperty("foh", true);
    outSlot.iemEnabled = cv.getProperty("iem", true);
    outSlot.fadersLinked = cv.getProperty("fadersLinked", true);
    outSlot.bypassed = cv.getProperty("mute", false);
    outSlot.inputChannelIndex = cv.getProperty("inputIndex", -1);
    outSlot.inputStereo = (bool)cv.getProperty("inputStereo", true);
    outSlot.aux1Send = (float)cv.getProperty("aux1", 0.0);
    outSlot.aux2Send = (float)cv.getProperty("aux2", 0.0);
    outSlot.iemOffset = (float)cv.getProperty("iemOffset", 1.0);
    outSlot.transposeOctaves = cv.getProperty("transposeOctaves", 0);
    outSlot.transposeSemitones = cv.getProperty("transposeSemitones", 0);
    readSlotMidiFilters(cv, outSlot);
    outSlot.lowNote = cv.getProperty("lowNote", 0);
    outSlot.highNote = cv.getProperty("highNote", 127);
    outSlot.fohCC = cv.getProperty("fohCC", -1);
    outSlot.iemCC = cv.getProperty("iemCC", -1);
    outSlot.muteCC = cv.getProperty("muteCC", -1);
    outSlot.swapCC = cv.getProperty("swapCC", -1);
    outSlot.swapA = cv.getProperty("swapA", -1);
    outSlot.swapB = cv.getProperty("swapB", -1);
    outSlot.midiChannelOverride = cv.getProperty("midiChannel", -1);
    outSlot.midiInputDevices = readMidiInputDevices(cv);
    outSlot.sharedSustain = (bool)cv.getProperty("sharedSustain", false);
    outSlot.outputTarget = cv.getProperty("outputTarget", -1);
    outSlot.visibleChainSlots = juce::jlimit(3, 12, (int)cv.getProperty("visibleChainSlots", 3));

    juce::String ccListStr = cv.getProperty("allowedCCs", "64").toString();
    juce::StringArray toks;
    toks.addTokens(ccListStr, ",", "");
    for (auto& t : toks)
        if (t.isNotEmpty())
            outSlot.allowedCCs.insert(t.getIntValue());

    if (auto* so = cv.getProperty("strip", juce::var()).getDynamicObject())
        readStripFromObject(juce::var(so), outSlot.strip, true);

    if (auto* av = cv.getProperty("arpeggiator", juce::var()).getDynamicObject())
        readArpFromObject(juce::var(av), outSlot.arpeggiator, false);

    if (auto* hv = cv.getProperty("harmonizer", juce::var()).getDynamicObject())
        readHarmFromObject(juce::var(hv), outSlot.harmonizer, false);

    if (auto* sv = cv.getProperty("sampler", juce::var()).getDynamicObject()) {
        outSlot.sampler.enabled = sv->getProperty("enabled");
        if (auto* sls = sv->getProperty("slots").getArray()) {
            for (int sIdx = 0; sIdx < juce::jmin(8, sls->size()); ++sIdx) {
                const auto& slo = sls->getReference(sIdx);
                if (slo.isObject()) {
                    outSlot.sampler.slots[sIdx].wavPath = slo.getProperty("wavPath", "").toString();
                    outSlot.sampler.slots[sIdx].rootNote = slo.getProperty("rootNote", 60);
                    outSlot.sampler.slots[sIdx].keyLow = slo.getProperty("keyLow", 0);
                    outSlot.sampler.slots[sIdx].keyHigh = slo.getProperty("keyHigh", 127);
                    outSlot.sampler.slots[sIdx].pitchOffsetSemitones = (float)slo.getProperty("pitchOffset", 0.0);
                    outSlot.sampler.slots[sIdx].volume = (float)slo.getProperty("volume", 1.0);
                    outSlot.sampler.slots[sIdx].startRatio = (float)slo.getProperty("startRatio", 0.0);
                    outSlot.sampler.slots[sIdx].endRatio = (float)slo.getProperty("endRatio", 1.0);
                    outSlot.sampler.slots[sIdx].isLooping = slo.getProperty("isLooping", false);
                    outSlot.sampler.slots[sIdx].volumeCC = slo.getProperty("volumeCC", -1);
                    outSlot.sampler.slots[sIdx].attackSec = (float)slo.getProperty("attackSec", 0.005);
                    outSlot.sampler.slots[sIdx].decaySec = (float)slo.getProperty("decaySec", 0.25);
                    outSlot.sampler.slots[sIdx].sustainLevel = (float)slo.getProperty("sustainLevel", 1.0);
                    outSlot.sampler.slots[sIdx].releaseSec = (float)slo.getProperty("releaseSec", 0.15);
                }
            }
        }
    }

    if (auto* syv = cv.getProperty("synth", juce::var()).getDynamicObject()) {
        outSlot.synth.enabled = syv->getProperty("enabled");
        outSlot.synth.state = juce::var(syv);
    }

    if (auto* fmv = cv.getProperty("fm", juce::var()).getDynamicObject()) {
        outSlot.fm.enabled = fmv->getProperty("enabled");
        outSlot.fm.state = juce::var(fmv);
    }

    if (auto* mp3Obj = cv.getProperty("mp3Player", juce::var()).getDynamicObject()) {
        readMp3PlayerFromObject(mp3Obj, outSlot.mp3Player);
    }

    if (auto* maps = cv.getProperty("ccMappings", juce::var()).getArray()) {
        for (int m = 0; m < maps->size(); ++m) {
            const auto& mv = maps->getReference(m);
            if (!mv.isObject()) continue;
            CCMapping cm;
            cm.cc = mv.getProperty("cc", -1);
            cm.chainIndex = mv.getProperty("chainIndex", 0);
            cm.paramId = mv.getProperty("paramId", "").toString();
            cm.parameterIndex = mv.getProperty("paramIndex", mv.getProperty("parameterIndex", -1));
            cm.minValue = (float)mv.getProperty("minValue", 0.0);
            cm.maxValue = (float)mv.getProperty("maxValue", 1.0);
            cm.invert = mv.getProperty("invert", false);
            cm.toggle = mv.getProperty("toggle", false);
            outSlot.ccMappings.push_back(cm);
        }
    }

    if (auto* pts = cv.getProperty("ccPassthroughs", juce::var()).getArray()) {
        for (int m = 0; m < pts->size(); ++m) {
            const auto& pv = pts->getReference(m);
            if (!pv.isObject()) continue;
            CCPassthrough cp;
            cp.incomingCC = pv.getProperty("incomingCC", -1);
            cp.outgoingCC = pv.getProperty("outgoingCC", -1);
            if (cp.incomingCC >= 0 && cp.outgoingCC >= 0)
                outSlot.ccPassthroughs.push_back(cp);
        }
    }

    if (auto* ch = cv.getProperty("chain", juce::var()).getArray()) {
        for (int p = 0; p < ch->size(); ++p) {
            const auto& pv = ch->getReference(p);
            PluginState ps;
            if (pv.isObject()) {
                ps.name = pv.getProperty("name", "").toString();
                ps.path = pv.getProperty("path", "").toString();
                ps.stateBase64 = pv.getProperty("state", "").toString();
                ps.uid = (int)pv.getProperty("uid", 0);
                ps.lowNote = (int)pv.getProperty("lowNote", 0);
                ps.highNote = (int)pv.getProperty("highNote", 127);
                ps.level = (float)pv.getProperty("level", 1.0);
                ps.enabled = (bool)pv.getProperty("enabled", true);
                ps.midiChannel = (int)pv.getProperty("midiChannel", 0);
                ps.isMidiOut = pv.getProperty("isMidiOut", false);
                ps.midiOutDevice = pv.getProperty("midiOutDevice", "").toString();
                ps.midiOutChannel = (int)pv.getProperty("midiOutChannel", 1);
                ps.isSynth = (bool)pv.getProperty("isSynth", false);
                ps.synthState = pv.getProperty("synthState", juce::var());
                ps.isFm = (bool)pv.getProperty("isFm", false);
                ps.fmState = pv.getProperty("fmState", juce::var());
                ps.isB3 = (bool)pv.getProperty("isB3", false);
                ps.b3State = pv.getProperty("b3State", juce::var());
                ps.isEp = (bool)pv.getProperty("isEp", false);
                ps.epState = pv.getProperty("epState", juce::var());
                ps.isPedalboard = (bool)pv.getProperty("isPedalboard", false);
                ps.pedalboardState = pv.getProperty("pedalboardState", juce::var());
            }
            outSlot.chain.push_back(ps);
        }
    }

    return true;
}

bool RigSerializer::readStripFromFile(const juce::File& file, SongSlot& outSlot) {
    std::vector<SongSlot> list;
    if (!readStripsFromFile(file, list) || list.empty())
        return false;
    outSlot = std::move(list[0]);
    return true;
}

bool RigSerializer::readStripsFromFile(const juce::File& file, std::vector<SongSlot>& outSlots) {
    outSlots.clear();
    if (!file.existsAsFile())
        return false;

    juce::String text = file.loadFileAsString();
    auto parsed = juce::JSON::parse(text);
    if (!parsed.isObject())
        return false;

    if (auto* arr = parsed.getProperty("strips", juce::var()).getArray()) {
        for (int i = 0; i < arr->size(); ++i) {
            SongSlot s;
            if (parseStripVar(arr->getReference(i), s))
                outSlots.push_back(std::move(s));
        }
        return !outSlots.empty();
    }

    SongSlot single;
    if (!parseStripVar(parsed, single))
        return false;
    outSlots.push_back(std::move(single));
    return true;
}

} // namespace Fanfare
