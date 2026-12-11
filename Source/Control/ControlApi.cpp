#include "ControlApi.h"

#include "../Models/Note.h"
#include "../Models/Project.h"
#include "../Plugin/PluginProcessor.h"
#include "../UI/IMainView.h"
#include "../Undo/DragActions.h"
#include "../Undo/PitchToolAction.h"
#include "../Undo/PitchUndoManager.h"
#include "../Utils/PitchCurveProcessor.h"
#include "../Utils/ScaleUtils.h"
#include "../Utils/TransformParams.h"

#include <cmath>
#include <limits>
#include <thread>
#include <unistd.h>

namespace
{
juce::var obj()
{
    return juce::var (new juce::DynamicObject());
}

void setProp (juce::var& v, const char* key, const juce::var& value)
{
    if (auto* o = v.getDynamicObject())
        o->setProperty (key, value);
}

juce::String readLine (juce::StreamingSocket& socket, int timeoutMs)
{
    juce::MemoryOutputStream buffer;
    const auto deadline = juce::Time::getMillisecondCounter() + (uint32_t) timeoutMs;
    char ch = 0;
    while (juce::Time::getMillisecondCounter() < deadline)
    {
        if (socket.waitUntilReady (true, 50) <= 0)
            continue;
        if (socket.read (&ch, 1, false) != 1)
            break;
        if (ch == '\n')
            break;
        if (ch != '\r')
            buffer.writeByte ((juce::uint8) ch);
        if (buffer.getDataSize() > 1 << 20)
            break;
    }
    return buffer.toString();
}

bool writeAll (juce::StreamingSocket& socket, const juce::String& text)
{
    auto utf8 = text.toRawUTF8();
    auto remaining = (int) strlen (utf8);
    const char* p = utf8;
    while (remaining > 0)
    {
        if (socket.waitUntilReady (false, 1000) < 0)
            return false;
        const int n = socket.write (p, remaining);
        if (n <= 0)
            return false;
        p += n;
        remaining -= n;
    }
    return true;
}

const char* scaleModeToString (ScaleMode mode)
{
    switch (mode)
    {
        case ScaleMode::None: return "none";
        case ScaleMode::Chromatic: return "chromatic";
        case ScaleMode::Major: return "major";
        case ScaleMode::Minor: return "minor";
        case ScaleMode::Blues: return "blues";
        case ScaleMode::Dorian: return "dorian";
        case ScaleMode::HarmonicMinor: return "harmonic_minor";
        case ScaleMode::Locrian: return "locrian";
        case ScaleMode::Lydian: return "lydian";
        case ScaleMode::MajorPentatonic: return "major_pentatonic";
        case ScaleMode::MelodicMinor: return "melodic_minor";
        case ScaleMode::MinorPentatonic: return "minor_pentatonic";
        case ScaleMode::Mixolydian: return "mixolydian";
        case ScaleMode::Phrygian: return "phrygian";
        case ScaleMode::PhrygianDominant: return "phrygian_dominant";
        case ScaleMode::WholeTone: return "whole_tone";
    }
    return "none";
}

bool scaleModeFromString (const juce::String& s, ScaleMode& out)
{
    const auto k = s.trim().toLowerCase();
    if (k == "none") { out = ScaleMode::None; return true; }
    if (k == "chromatic") { out = ScaleMode::Chromatic; return true; }
    if (k == "major") { out = ScaleMode::Major; return true; }
    if (k == "minor") { out = ScaleMode::Minor; return true; }
    if (k == "blues") { out = ScaleMode::Blues; return true; }
    if (k == "dorian") { out = ScaleMode::Dorian; return true; }
    if (k == "harmonic_minor") { out = ScaleMode::HarmonicMinor; return true; }
    if (k == "locrian") { out = ScaleMode::Locrian; return true; }
    if (k == "lydian") { out = ScaleMode::Lydian; return true; }
    if (k == "major_pentatonic") { out = ScaleMode::MajorPentatonic; return true; }
    if (k == "melodic_minor") { out = ScaleMode::MelodicMinor; return true; }
    if (k == "minor_pentatonic") { out = ScaleMode::MinorPentatonic; return true; }
    if (k == "mixolydian") { out = ScaleMode::Mixolydian; return true; }
    if (k == "phrygian") { out = ScaleMode::Phrygian; return true; }
    if (k == "phrygian_dominant") { out = ScaleMode::PhrygianDominant; return true; }
    if (k == "whole_tone") { out = ScaleMode::WholeTone; return true; }
    return false;
}

juce::Array<juce::var> downsampleCurve (const std::vector<float>& delta, int maxPoints)
{
    juce::Array<juce::var> arr;
    if (delta.empty())
        return arr;
    const int step = juce::jmax (1, (int) delta.size() / juce::jmax (1, maxPoints));
    for (int i = 0; i < (int) delta.size(); i += step)
        arr.add (delta[(size_t) i]);
    return arr;
}

juce::var noteToVar (const Note& n, int index, double sampleRate)
{
    auto note = obj();
    setProp (note, "index", index);
    setProp (note, "start_frame", n.getStartFrame());
    setProp (note, "end_frame", n.getEndFrame());
    setProp (note, "duration_frames", n.getDurationFrames());
    setProp (note, "src_start_frame", n.getSrcStartFrame());
    setProp (note, "src_end_frame", n.getSrcEndFrame());
    setProp (note, "src_duration_frames", n.getSrcDurationFrames());
    if (sampleRate > 0.0)
    {
        setProp (note, "start_seconds", (double) n.getStartFrame() / sampleRate);
        setProp (note, "end_seconds", (double) n.getEndFrame() / sampleRate);
        setProp (note, "duration_seconds", (double) n.getDurationFrames() / sampleRate);
    }
    setProp (note, "midi_note", n.getMidiNote());
    setProp (note, "original_midi_note", n.getOriginalMidiNote());
    setProp (note, "source_midi_note", n.getLastNonMacroMidiNote());
    setProp (note, "pitch_offset", n.getPitchOffset());
    setProp (note, "adjusted_midi", n.getAdjustedMidiNote());
    setProp (note, "macro_pitch_center", n.getMacroPitchCenter());
    setProp (note, "vibrato", n.getVibrato());
    setProp (note, "pitch_drift", n.getPitchDrift());
    setProp (note, "tilt_left", n.getTiltLeft());
    setProp (note, "tilt_right", n.getTiltRight());
    setProp (note, "smooth_left_frames", n.getSmoothLeftFrames());
    setProp (note, "smooth_right_frames", n.getSmoothRightFrames());
    setProp (note, "formant_shift", n.getFormantShift());
    setProp (note, "volume_db", n.getVolumeDb());
    setProp (note, "sibilant_balance", n.getSibilantBalance());
    setProp (note, "delta_scale", n.getDeltaScale());
    setProp (note, "delta_offset", n.getDeltaOffset());
    setProp (note, "is_rest", n.isRest());
    setProp (note, "curve_len", (int) n.getActiveDeltaPitch().size());
    setProp (note, "has_original_curve", n.hasOriginalDeltaPitch());
    setProp (note, "has_baked_curve", n.hasBakedDeltaPitch());
    return note;
}

juce::var projectToVar (const Project& project, const PitchNetAudioProcessor& processor)
{
    auto r = obj();
    setProp (r, "sample_rate", project.getAudioData().sampleRate);
    setProp (r, "note_count", (int) project.getNotes().size());
    setProp (r, "pitch_center", project.getPitchCenter());
    setProp (r, "scale_mode", scaleModeToString (project.getScaleMode()));
    setProp (r, "preferred_scale_mode", scaleModeToString (project.getPreferredScaleMode()));
    setProp (r, "scale_root", project.getScaleRootNote());
    setProp (r, "detected_scale_mode", scaleModeToString (project.getDetectedScaleMode()));
    setProp (r, "detected_scale_root", project.getDetectedScaleRootNote());
    setProp (r, "pitch_reference_hz", project.getPitchReferenceHz());
    setProp (r, "region_key", processor.getActiveAraRegionKey());
    setProp (r, "region_selector", processor.getActiveAraRegionSelector());
    setProp (r, "modified", project.isModified());
    return r;
}

float correctedMidiForCenter (float sourceMidi, float amountPercent, bool snapToScale,
                              ScaleMode mode, int root, int refHz)
{
    const float amount = juce::jlimit (0.0f, 100.0f, amountPercent);
    const float maximumDeviation = (100.0f - amount) * 0.005f;
    const float corrected = snapToScale
        ? ScaleUtils::snapMidiToScale (sourceMidi, mode, root, refHz)
        : std::round (sourceMidi);
    const float signedDeviation = sourceMidi - corrected;
    if (snapToScale)
        return corrected + signedDeviation * ((100.0f - amount) / 100.0f);
    if (std::abs (signedDeviation) > maximumDeviation)
        return corrected + std::copysign (maximumDeviation, signedDeviation);
    return sourceMidi;
}
} // namespace

//==============================================================================
class ControlApi::ServerThread : public juce::Thread
{
public:
    ServerThread (ControlApi& ownerIn)
        : juce::Thread ("PitchNetControlApi"), owner (ownerIn)
    {
    }

    ~ServerThread() override
    {
        signalThreadShouldExit();
        listener.close();
        stopThread (4000);
    }

    bool beginListen()
    {
        if (! listener.createListener (0, "127.0.0.1"))
            return false;
        boundPort = listener.getBoundPort();
        return boundPort > 0;
    }

    int getBoundPort() const { return boundPort; }

    void run() override
    {
        while (! threadShouldExit())
        {
            if (listener.waitUntilReady (true, 200) <= 0)
                continue;

            std::unique_ptr<juce::StreamingSocket> client (listener.waitForNextConnection());
            if (client == nullptr)
                continue;

            serveClient (*client);
        }
    }

private:
    void serveClient (juce::StreamingSocket& client)
    {
        while (! threadShouldExit())
        {
            const auto line = readLine (client, 30000);
            if (line.isEmpty())
                break;

            juce::var request;
            auto parsed = juce::JSON::parse (line, request);
            juce::var response = obj();

            if (parsed.failed() || ! request.isObject())
            {
                setProp (response, "ok", false);
                setProp (response, "error", owner.makeError ("BAD_JSON", parsed.getErrorMessage()));
            }
            else
            {
                const auto id = request.getProperty ("id", juce::var());
                const auto method = request.getProperty ("method", {}).toString();
                const auto params = request.getProperty ("params", juce::var (new juce::DynamicObject()));
                setProp (response, "id", id);

                struct DispatchState
                {
                    juce::var result;
                    juce::WaitableEvent done;
                    std::atomic<bool> ok { true };
                    std::atomic<bool> abandoned { false };
                    juce::String errorCode, errorMessage;
                };
                auto state = std::make_shared<DispatchState>();
                const auto methodCopy = method;
                const auto paramsCopy = params;

                auto work = [this, methodCopy, paramsCopy, state]()
                {
                    if (state->abandoned.load())
                        return;
                    try
                    {
                        state->result = owner.handleOnMessageThread (methodCopy, paramsCopy);
                        if (state->result.isObject() && state->result.hasProperty ("__error_code"))
                        {
                            state->ok = false;
                            state->errorCode = state->result.getProperty ("__error_code", "ERROR").toString();
                            state->errorMessage = state->result.getProperty ("__error_message", "error").toString();
                        }
                    }
                    catch (const std::exception& e)
                    {
                        state->ok = false;
                        state->errorCode = "EXCEPTION";
                        state->errorMessage = e.what();
                    }
                    catch (...)
                    {
                        state->ok = false;
                        state->errorCode = "EXCEPTION";
                        state->errorMessage = "unknown";
                    }
                    state->done.signal();
                };

                if (juce::MessageManager::getInstance()->isThisTheMessageThread())
                    work();
                else
                    juce::MessageManager::callAsync (work);

                if (! state->done.wait (15000))
                {
                    state->abandoned = true;
                    state->ok = false;
                    state->errorCode = "TIMEOUT";
                    state->errorMessage = "message-thread dispatch timed out";
                }

                if (state->ok)
                {
                    setProp (response, "ok", true);
                    setProp (response, "result", state->result);
                }
                else
                {
                    setProp (response, "ok", false);
                    setProp (response, "error",
                             owner.makeError (state->errorCode, state->errorMessage));
                }
            }

            auto payload = juce::JSON::toString (response, false) + "\n";
            if (! writeAll (client, payload))
                break;
        }
    }

    ControlApi& owner;
    juce::StreamingSocket listener;
    int boundPort = 0;
};

//==============================================================================
ControlApi::ControlApi (PitchNetAudioProcessor& p) : processor (p)
{
    instanceId = juce::String::toHexString ((juce::pointer_sized_int) &processor);
}

ControlApi::~ControlApi()
{
    stop();
}

juce::File ControlApi::controlDir() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("PitchNet")
        .getChildFile ("control");
}

juce::File ControlApi::primaryDiscoveryFile() const
{
    return controlDir().getChildFile ("instance.json");
}

juce::File ControlApi::registryFile() const
{
    return controlDir().getChildFile ("instances.json");
}

void ControlApi::upsertRegistry (int listenPort) const
{
    auto file = registryFile();
    file.getParentDirectory().createDirectory();

    juce::Array<juce::var> items;
    if (file.existsAsFile())
    {
        auto parsed = juce::JSON::parse (file.loadFileAsString());
        // File is written as { "instances": [...] }; also accept a bare array.
        if (auto* arr = parsed.getProperty ("instances", juce::var()).getArray())
            items = *arr;
        else if (auto* arr = parsed.getArray())
            items = *arr;
    }

    juce::Array<juce::var> kept;
    for (auto& it : items)
    {
        if (it.getProperty ("instance_id", {}).toString() != instanceId)
            kept.add (it);
    }

    auto entry = obj();
    setProp (entry, "instance_id", instanceId);
    setProp (entry, "port", listenPort);
    setProp (entry, "host", "127.0.0.1");
    setProp (entry, "product", JucePlugin_Name);
    setProp (entry, "pid", (int) ::getpid());
    setProp (entry, "region_key", processor.getActiveAraRegionKey());
    setProp (entry, "region_selector", processor.getActiveAraRegionSelector());
    setProp (entry, "updated_ms", (juce::int64) juce::Time::currentTimeMillis());
    kept.add (entry);

    auto root = obj();
    setProp (root, "instances", juce::var (kept));
    file.replaceWithText (juce::JSON::toString (root, true));
}

void ControlApi::removeRegistryEntry() const
{
    auto file = registryFile();
    if (! file.existsAsFile())
        return;

    auto parsed = juce::JSON::parse (file.loadFileAsString());
    juce::Array<juce::var> kept;
    if (auto* arr = parsed.getProperty ("instances", juce::var()).getArray())
    {
        for (auto& it : *arr)
            if (it.getProperty ("instance_id", {}).toString() != instanceId)
                kept.add (it);
    }
    else if (auto* arr = parsed.getArray())
    {
        for (auto& it : *arr)
            if (it.getProperty ("instance_id", {}).toString() != instanceId)
                kept.add (it);
    }

    auto root = obj();
    setProp (root, "instances", juce::var (kept));
    file.replaceWithText (juce::JSON::toString (root, true));
}

void ControlApi::writeDiscovery (int listenPort)
{
    auto dir = controlDir();
    dir.createDirectory();
    dir.getChildFile ("instances").createDirectory();

    auto body = obj();
    setProp (body, "instance_id", instanceId);
    setProp (body, "port", listenPort);
    setProp (body, "host", "127.0.0.1");
    setProp (body, "product", JucePlugin_Name);
    setProp (body, "pid", (int) ::getpid());
    setProp (body, "region_key", processor.getActiveAraRegionKey());
    setProp (body, "region_selector", processor.getActiveAraRegionSelector());
    setProp (body, "updated_ms", (juce::int64) juce::Time::currentTimeMillis());

    const auto text = juce::JSON::toString (body, true);
    primaryDiscoveryFile().replaceWithText (text);
    instanceFile = dir.getChildFile ("instances").getChildFile (instanceId + ".json");
    instanceFile.replaceWithText (text);
    upsertRegistry (listenPort);
}

void ControlApi::clearDiscovery()
{
    if (instanceFile.existsAsFile())
        instanceFile.deleteFile();
    // Only clear primary pointer if it still points at us.
    auto primary = primaryDiscoveryFile();
    if (primary.existsAsFile())
    {
        auto parsed = juce::JSON::parse (primary.loadFileAsString());
        if (parsed.getProperty ("instance_id", {}).toString() == instanceId
            || (int) parsed.getProperty ("port", 0) == port.load())
            primary.deleteFile();
    }
    removeRegistryEntry();
}

void ControlApi::start()
{
    if (running.load())
        return;

    auto thread = std::make_unique<ServerThread> (*this);
    if (! thread->beginListen())
        return;

    const int listenPort = thread->getBoundPort();
    port.store (listenPort);
    writeDiscovery (listenPort);
    thread->startThread (juce::Thread::Priority::background);
    server = std::move (thread);
    running.store (true);
}

void ControlApi::stop()
{
    if (server)
        server.reset();
    running.store (false);
    clearDiscovery();
    port.store (0);
}

juce::var ControlApi::makeError (const juce::String& code, const juce::String& message) const
{
    auto e = obj();
    setProp (e, "code", code);
    setProp (e, "message", message);
    return e;
}

juce::var ControlApi::handleOnMessageThread (const juce::String& method, const juce::var& params)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());

    auto fail = [] (const juce::String& code, const juce::String& msg)
    {
        auto e = obj();
        setProp (e, "__error_code", code);
        setProp (e, "__error_message", msg);
        return e;
    };

    auto* view = processor.getMainComponent();
    Project* project = processor.getActiveEditableProject();

    auto undoKey = [&]() -> juce::String
    {
        const auto key = processor.getActiveAraRegionKey();
        return key.isNotEmpty() ? key : juce::String ("default");
    };

    auto* undoMgr = processor.getTrackUndoManager (undoKey());

    auto refreshAfterEdit = [&] (Project& proj)
    {
        if (view != nullptr)
            if (auto* component = view->getComponent())
                component->repaint();
        processor.updateProjectStateFromEditor (proj);
        processor.requestPluginProjectRender (proj);
        // Keep discovery metadata fresh (region keys change with ARA focus).
        if (running.load())
            writeDiscovery (port.load());
    };

    if (method == "ping")
    {
        auto r = obj();
        setProp (r, "pong", true);
        setProp (r, "instance_id", instanceId);
        setProp (r, "port", port.load());
        setProp (r, "hasProject", project != nullptr);
        setProp (r, "hasEditor", view != nullptr);
        setProp (r, "regionKey", processor.getActiveAraRegionKey());
        setProp (r, "regionSelector", processor.getActiveAraRegionSelector());
        setProp (r, "canUndo", undoMgr != nullptr && undoMgr->canUndo());
        setProp (r, "canRedo", undoMgr != nullptr && undoMgr->canRedo());
        setProp (r, "note_count", project != nullptr ? (int) project->getNotes().size() : 0);
        return r;
    }

    if (method == "get_project")
    {
        if (project == nullptr)
            return fail ("NO_PROJECT", "No active PitchNet project");
        auto r = projectToVar (*project, processor);
        setProp (r, "instance_id", instanceId);
        return r;
    }

    if (method == "list_clips")
    {
        auto arr = juce::Array<juce::var>();
        auto clip = obj();
        setProp (clip, "instance_id", instanceId);
        setProp (clip, "region_key", processor.getActiveAraRegionKey());
        setProp (clip, "region_selector", processor.getActiveAraRegionSelector());
        setProp (clip, "active", true);
        setProp (clip, "note_count", project != nullptr ? (int) project->getNotes().size() : 0);
        arr.add (clip);
        auto r = obj();
        setProp (r, "clips", juce::var (arr));
        setProp (r, "instance_id", instanceId);
        return r;
    }

    if (method == "set_project")
    {
        if (project == nullptr)
            return fail ("NO_PROJECT", "No active PitchNet project");

        bool changed = false;
        if (params.hasProperty ("pitch_center"))
        {
            project->setPitchCenter ((float) params.getProperty ("pitch_center", 0.0));
            changed = true;
        }
        if (params.hasProperty ("scale_root"))
        {
            project->setScaleRootNote ((int) params.getProperty ("scale_root", 0));
            changed = true;
        }
        if (params.hasProperty ("scale_mode"))
        {
            ScaleMode mode = ScaleMode::None;
            if (! scaleModeFromString (params.getProperty ("scale_mode", "").toString(), mode))
                return fail ("BAD_PARAMS", "unknown scale_mode");
            project->setScaleMode (mode);
            project->setPreferredScaleMode (mode);
            changed = true;
        }
        if (params.hasProperty ("pitch_reference_hz"))
        {
            project->setPitchReferenceHz ((int) params.getProperty ("pitch_reference_hz", 440));
            changed = true;
        }

        if (changed)
        {
            project->setModified (true);
            if (view != nullptr)
                if (auto* component = view->getComponent())
                    component->repaint();
            processor.updateProjectStateFromEditor (*project);
        }

        return projectToVar (*project, processor);
    }

    if (project == nullptr)
        return fail ("NO_PROJECT", "No active PitchNet project (open the editor / select an ARA clip)");

    auto& notes = project->getNotes();
    const double sampleRate = project->getAudioData().sampleRate;

    if (method == "get_notes")
    {
        auto arr = juce::Array<juce::var>();
        for (int i = 0; i < (int) notes.size(); ++i)
            arr.add (noteToVar (notes[(size_t) i], i, sampleRate));
        auto r = obj();
        setProp (r, "notes", juce::var (arr));
        setProp (r, "sample_rate", sampleRate);
        setProp (r, "instance_id", instanceId);
        setProp (r, "region_key", processor.getActiveAraRegionKey());
        setProp (r, "project", projectToVar (*project, processor));
        return r;
    }

    if (method == "get_pitch_curve")
    {
        const int noteIndex = (int) params.getProperty ("note_index", -1);
        if (noteIndex < 0 || noteIndex >= (int) notes.size())
            return fail ("BAD_INDEX", "note_index out of range");

        const auto& n = notes[(size_t) noteIndex];
        const int maxPoints = juce::jlimit (50, 2000, (int) params.getProperty ("max_points", 500));

        auto r = obj();
        setProp (r, "note_index", noteIndex);
        setProp (r, "midi_note", n.getMidiNote());
        setProp (r, "original_midi_note", n.getOriginalMidiNote());
        setProp (r, "source_midi_note", n.getLastNonMacroMidiNote());
        setProp (r, "vibrato", n.getVibrato());
        setProp (r, "pitch_drift", n.getPitchDrift());
        setProp (r, "tilt_left", n.getTiltLeft());
        setProp (r, "tilt_right", n.getTiltRight());
        setProp (r, "active_delta_semitones", juce::var (downsampleCurve (n.getActiveDeltaPitch(), maxPoints)));
        setProp (r, "active_delta_count", (int) n.getActiveDeltaPitch().size());
        setProp (r, "original_delta_semitones", juce::var (downsampleCurve (n.getOriginalDeltaPitch(), maxPoints)));
        setProp (r, "original_delta_count", (int) n.getOriginalDeltaPitch().size());
        if (n.hasBakedDeltaPitch())
        {
            setProp (r, "baked_delta_semitones", juce::var (downsampleCurve (n.getBakedDeltaPitch(), maxPoints)));
            setProp (r, "baked_delta_count", (int) n.getBakedDeltaPitch().size());
        }
        return r;
    }

    auto parseNoteEdits = [&] (bool apply, juce::var& outResult) -> juce::var
    {
        // Accept either a single note edit or params.notes = [ {...}, ... ]
        juce::Array<juce::var> editList;
        if (params.hasProperty ("notes"))
        {
            auto notesParam = params.getProperty ("notes", juce::var());
            if (auto* arr = notesParam.getArray())
                editList = *arr;
            else
                return fail ("BAD_PARAMS", "notes must be an array");
        }
        else if (params.hasProperty ("note_index"))
        {
            editList.add (params);
        }
        else
        {
            return fail ("BAD_PARAMS", "need note_index or notes[]");
        }

        if (editList.isEmpty())
            return fail ("BAD_PARAMS", "empty edit list");

        std::vector<Note*> notePtrs;
        std::vector<TransformParams> oldParams, newParams;
        int dirtyStart = std::numeric_limits<int>::max();
        int dirtyEnd = std::numeric_limits<int>::min();
        juce::Array<juce::var> preview;

        for (auto& editVar : editList)
        {
            const int noteIndex = (int) editVar.getProperty ("note_index", -1);
            if (noteIndex < 0 || noteIndex >= (int) notes.size())
                return fail ("BAD_INDEX", "note_index out of range: " + juce::String (noteIndex));

            auto& note = notes[(size_t) noteIndex];
            auto oldP = TransformParams::fromNote (note);
            auto newP = oldP;

            float midi = note.getMidiNote();
            if (editVar.hasProperty ("midi_note"))
                midi = (float) editVar.getProperty ("midi_note", midi);
            else if (editVar.hasProperty ("delta_semitones"))
                midi = midi + (float) editVar.getProperty ("delta_semitones", 0.0);
            newP.midiNote = midi;

            if (editVar.hasProperty ("vibrato"))
                newP.vibrato = (float) editVar.getProperty ("vibrato", newP.vibrato);
            if (editVar.hasProperty ("pitch_drift"))
                newP.pitchDrift = (float) editVar.getProperty ("pitch_drift", newP.pitchDrift);
            if (editVar.hasProperty ("tilt_left"))
                newP.tiltLeft = (float) editVar.getProperty ("tilt_left", newP.tiltLeft);
            if (editVar.hasProperty ("tilt_right"))
                newP.tiltRight = (float) editVar.getProperty ("tilt_right", newP.tiltRight);
            if (editVar.hasProperty ("smooth_left_frames"))
                newP.smoothLeftFrames = (int) editVar.getProperty ("smooth_left_frames", newP.smoothLeftFrames);
            if (editVar.hasProperty ("smooth_right_frames"))
                newP.smoothRightFrames = (int) editVar.getProperty ("smooth_right_frames", newP.smoothRightFrames);
            if (editVar.hasProperty ("formant_shift"))
                newP.formantShift = (float) editVar.getProperty ("formant_shift", newP.formantShift);
            if (editVar.hasProperty ("volume_db"))
                newP.volumeDb = (float) editVar.getProperty ("volume_db", newP.volumeDb);
            if (editVar.hasProperty ("sibilant_balance"))
                newP.sibilantBalance = (float) editVar.getProperty ("sibilant_balance", newP.sibilantBalance);
            if (editVar.hasProperty ("delta_scale"))
                newP.deltaScale = (float) editVar.getProperty ("delta_scale", newP.deltaScale);
            if (editVar.hasProperty ("delta_offset"))
                newP.deltaOffset = (float) editVar.getProperty ("delta_offset", newP.deltaOffset);

            if (newP == oldP)
                continue;

            auto previewNote = obj();
            setProp (previewNote, "index", noteIndex);
            setProp (previewNote, "old_midi_note", oldP.midiNote);
            setProp (previewNote, "midi_note", newP.midiNote);
            setProp (previewNote, "vibrato", newP.vibrato);
            setProp (previewNote, "pitch_drift", newP.pitchDrift);
            setProp (previewNote, "tilt_left", newP.tiltLeft);
            setProp (previewNote, "tilt_right", newP.tiltRight);
            setProp (previewNote, "smooth_left_frames", newP.smoothLeftFrames);
            setProp (previewNote, "smooth_right_frames", newP.smoothRightFrames);
            preview.add (previewNote);

            notePtrs.push_back (&note);
            oldParams.push_back (oldP);
            newParams.push_back (newP);
            dirtyStart = std::min (dirtyStart, note.getStartFrame());
            dirtyEnd = std::max (dirtyEnd, note.getEndFrame());
        }

        auto r = obj();
        setProp (r, "changed", ! notePtrs.empty());
        setProp (r, "edits", juce::var (preview));
        setProp (r, "applied", false);

        if (! apply || notePtrs.empty())
        {
            outResult = r;
            return juce::var();
        }

        if (view != nullptr)
            view->bindUndoManager (undoMgr);

        Project* projectPtr = project;
        auto action = std::make_unique<PitchToolAction> (
            projectPtr, notePtrs, oldParams, newParams,
            [projectPtr] (int a, int b)
            {
                if (projectPtr != nullptr)
                    projectPtr->markNoteEditDirtyRange (a, b);
            });

        if (undoMgr != nullptr)
            undoMgr->addAction (std::move (action));

        for (size_t i = 0; i < notePtrs.size(); ++i)
        {
            newParams[i].applyToNote (*notePtrs[i]);
            notePtrs[i]->markDirty();
            notePtrs[i]->markSynthDirty();
        }
        PitchCurveProcessor::rebuildBaseFromNotes (*project);
        project->markNoteEditDirtyRange (dirtyStart, dirtyEnd);
        refreshAfterEdit (*project);

        setProp (r, "applied", true);
        outResult = r;
        return juce::var();
    };

    if (method == "preview_update_notes")
    {
        juce::var result;
        auto err = parseNoteEdits (false, result);
        if (err.isObject())
            return err;
        return result;
    }

    if (method == "update_notes")
    {
        juce::var result;
        auto err = parseNoteEdits (true, result);
        if (err.isObject())
            return err;
        return result;
    }

    if (method == "apply_pitch_center")
    {
        const float amount = (float) params.getProperty ("amount", project->getPitchCenter());
        const bool snapToScale = (bool) params.getProperty ("snap_to_scale", false);
        const bool driftEdited = params.hasProperty ("drift_percent");
        const float driftPercent = (float) params.getProperty ("drift_percent", 0.0);

        juce::Array<int> indices;
        if (params.hasProperty ("note_indices"))
        {
            if (auto* arr = params.getProperty ("note_indices", juce::var()).getArray())
                for (auto& v : *arr)
                    indices.add ((int) v);
        }
        else
        {
            for (int i = 0; i < (int) notes.size(); ++i)
                indices.add (i);
        }

        if (indices.isEmpty())
            return fail ("BAD_PARAMS", "no notes");

        auto scaleMode = project->getScaleMode();
        if (scaleMode == ScaleMode::None || scaleMode == ScaleMode::Chromatic)
            scaleMode = project->getPreferredScaleMode();
        const int root = project->getScaleRootNote();
        const int refHz = project->getPitchReferenceHz();

        std::vector<Note*> notePtrs;
        std::vector<float> oldMidis, newMidis, oldDrifts, newDrifts;
        int dirtyStart = std::numeric_limits<int>::max();
        int dirtyEnd = std::numeric_limits<int>::min();

        for (auto idx : indices)
        {
            if (idx < 0 || idx >= (int) notes.size())
                return fail ("BAD_INDEX", "note_indices out of range");
            auto& note = notes[(size_t) idx];
            const float sourceMidi = note.getLastNonMacroMidiNote();
            const float newMidi = correctedMidiForCenter (sourceMidi, amount, snapToScale,
                                                          scaleMode, root, refHz);
            const float newDrift = driftEdited
                ? juce::jlimit (-10.0f, 10.0f, 1.0f - driftPercent / 100.0f)
                : note.getPitchDrift();

            notePtrs.push_back (&note);
            oldMidis.push_back (note.getMidiNote());
            newMidis.push_back (newMidi);
            oldDrifts.push_back (note.getPitchDrift());
            newDrifts.push_back (newDrift);
            dirtyStart = std::min (dirtyStart, note.getStartFrame());
            dirtyEnd = std::max (dirtyEnd, note.getEndFrame());
        }

        const float oldCenter = project->getPitchCenter();
        if (view != nullptr)
            view->bindUndoManager (undoMgr);

        Project* projectPtr = project;
        auto action = std::make_unique<PitchCenterCorrectionAction> (
            notePtrs, oldMidis, newMidis, oldDrifts, newDrifts, oldCenter, amount,
            [projectPtr, dirtyStart, dirtyEnd] (float center, const std::vector<Note*>& ns)
            {
                if (projectPtr == nullptr)
                    return;
                projectPtr->setPitchCenter (center);
                PitchCurveProcessor::rebuildBaseFromNotes (*projectPtr);
                for (auto* n : ns)
                    if (n)
                        n->markSynthDirty();
                projectPtr->markNoteEditDirtyRange (dirtyStart, dirtyEnd);
            });

        if (undoMgr != nullptr)
            undoMgr->addAction (std::move (action));

        for (size_t i = 0; i < notePtrs.size(); ++i)
        {
            notePtrs[i]->setMidiNoteFromPitchCorrection (newMidis[i]);
            notePtrs[i]->setMacroPitchCenter (amount);
            notePtrs[i]->setPitchDrift (newDrifts[i]);
            notePtrs[i]->markDirty();
            notePtrs[i]->markSynthDirty();
        }
        project->setPitchCenter (amount);
        PitchCurveProcessor::rebuildBaseFromNotes (*project);
        project->markNoteEditDirtyRange (dirtyStart, dirtyEnd);
        refreshAfterEdit (*project);

        auto r = obj();
        setProp (r, "changed", true);
        setProp (r, "amount", amount);
        setProp (r, "snap_to_scale", snapToScale);
        setProp (r, "note_count", (int) notePtrs.size());
        return r;
    }

    if (method == "undo")
    {
        if (undoMgr == nullptr || ! undoMgr->canUndo())
            return fail ("NO_UNDO", "nothing to undo");

        const bool needsResynth = undoMgr->undo();
        PitchCurveProcessor::rebuildBaseFromNotes (*project);
        if (needsResynth)
            refreshAfterEdit (*project);
        else if (view != nullptr)
            if (auto* component = view->getComponent())
                component->repaint();

        auto r = obj();
        setProp (r, "undone", true);
        setProp (r, "resynth", needsResynth);
        setProp (r, "canUndo", undoMgr->canUndo());
        setProp (r, "canRedo", undoMgr->canRedo());
        return r;
    }

    if (method == "redo")
    {
        if (undoMgr == nullptr || ! undoMgr->canRedo())
            return fail ("NO_REDO", "nothing to redo");

        const bool needsResynth = undoMgr->redo();
        PitchCurveProcessor::rebuildBaseFromNotes (*project);
        if (needsResynth)
            refreshAfterEdit (*project);
        else if (view != nullptr)
            if (auto* component = view->getComponent())
                component->repaint();

        auto r = obj();
        setProp (r, "redone", true);
        setProp (r, "resynth", needsResynth);
        setProp (r, "canUndo", undoMgr->canUndo());
        setProp (r, "canRedo", undoMgr->canRedo());
        return r;
    }

    return fail ("UNKNOWN_METHOD", "unknown method: " + method);
}
