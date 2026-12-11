#include "ControlApi.h"

#include "../Models/Note.h"
#include "../Models/Project.h"
#include "../Plugin/PluginProcessor.h"
#include "../UI/IMainView.h"
#include "../Undo/DragActions.h"
#include "../Undo/PitchUndoManager.h"
#include "../Utils/PitchCurveProcessor.h"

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
        // Port 0 = ephemeral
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

                if (! state->done.wait (10000))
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
ControlApi::ControlApi (PitchNetAudioProcessor& p) : processor (p) {}

ControlApi::~ControlApi()
{
    stop();
}

juce::File ControlApi::discoveryFile() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("PitchNet")
        .getChildFile ("control")
        .getChildFile ("instance.json");
}

void ControlApi::writeDiscovery (int listenPort) const
{
    auto file = discoveryFile();
    file.getParentDirectory().createDirectory();
    auto body = obj();
    setProp (body, "port", listenPort);
    setProp (body, "host", "127.0.0.1");
    setProp (body, "product", JucePlugin_Name);
    setProp (body, "pid", (int) ::getpid());
    file.replaceWithText (juce::JSON::toString (body, true));
}

void ControlApi::clearDiscovery() const
{
    discoveryFile().deleteFile();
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
    DBG ("PitchNet ControlApi listening on 127.0.0.1:" + juce::String (listenPort));
}

void ControlApi::stop()
{
    if (server)
    {
        server.reset();
    }
    running.store (false);
    port.store (0);
    clearDiscovery();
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

    if (method == "ping")
    {
        auto r = obj();
        setProp (r, "pong", true);
        setProp (r, "hasProject", project != nullptr);
        setProp (r, "hasEditor", view != nullptr);
        setProp (r, "regionKey", processor.getActiveAraRegionKey());
        return r;
    }

    if (method == "list_clips")
    {
        auto arr = juce::Array<juce::var>();
        auto clip = obj();
        setProp (clip, "region_key", processor.getActiveAraRegionKey());
        setProp (clip, "region_selector", processor.getActiveAraRegionSelector());
        setProp (clip, "active", true);
        setProp (clip, "note_count", project != nullptr ? (int) project->getNotes().size() : 0);
        arr.add (clip);
        auto r = obj();
        setProp (r, "clips", juce::var (arr));
        return r;
    }

    if (project == nullptr)
        return fail ("NO_PROJECT", "No active PitchNet project (open the editor / select an ARA clip)");

    auto& notes = project->getNotes();

    auto undoKey = [&]() -> juce::String
    {
        const auto key = processor.getActiveAraRegionKey();
        return key.isNotEmpty() ? key : juce::String ("default");
    };

    if (method == "get_notes")
    {
        auto arr = juce::Array<juce::var>();
        for (int i = 0; i < (int) notes.size(); ++i)
        {
            const auto& n = notes[(size_t) i];
            auto note = obj();
            setProp (note, "index", i);
            setProp (note, "start_frame", n.getStartFrame());
            setProp (note, "end_frame", n.getEndFrame());
            setProp (note, "src_start_frame", n.getSrcStartFrame());
            setProp (note, "src_end_frame", n.getSrcEndFrame());
            setProp (note, "midi_note", n.getMidiNote());
            setProp (note, "original_midi_note", n.getOriginalMidiNote());
            setProp (note, "pitch_offset", n.getPitchOffset());
            setProp (note, "adjusted_midi", n.getAdjustedMidiNote());
            setProp (note, "vibrato", n.getVibrato());
            setProp (note, "pitch_drift", n.getPitchDrift());
            setProp (note, "formant_shift", n.getFormantShift());
            setProp (note, "volume_db", n.getVolumeDb());
            arr.add (note);
        }
        auto r = obj();
        setProp (r, "notes", juce::var (arr));
        setProp (r, "sample_rate", project->getAudioData().sampleRate);
        setProp (r, "region_key", processor.getActiveAraRegionKey());
        return r;
    }

    if (method == "get_pitch_curve")
    {
        const int noteIndex = (int) params.getProperty ("note_index", -1);
        if (noteIndex < 0 || noteIndex >= (int) notes.size())
            return fail ("BAD_INDEX", "note_index out of range");

        const auto& n = notes[(size_t) noteIndex];
        auto arr = juce::Array<juce::var>();
        const auto& delta = n.getActiveDeltaPitch();
        const int step = juce::jmax (1, (int) delta.size() / 500);
        for (int i = 0; i < (int) delta.size(); i += step)
            arr.add (delta[(size_t) i]);

        auto r = obj();
        setProp (r, "note_index", noteIndex);
        setProp (r, "midi_note", n.getMidiNote());
        setProp (r, "vibrato", n.getVibrato());
        setProp (r, "pitch_drift", n.getPitchDrift());
        setProp (r, "delta_semitones", juce::var (arr));
        setProp (r, "delta_count", (int) delta.size());
        return r;
    }

    if (method == "update_notes")
    {
        const int noteIndex = (int) params.getProperty ("note_index", -1);
        if (noteIndex < 0 || noteIndex >= (int) notes.size())
            return fail ("BAD_INDEX", "note_index out of range");

        auto& note = notes[(size_t) noteIndex];
        const float oldMidi = note.getMidiNote();
        float newMidi = oldMidi;

        if (params.hasProperty ("midi_note"))
            newMidi = (float) params.getProperty ("midi_note", juce::var());
        else if (params.hasProperty ("delta_semitones"))
            newMidi = oldMidi + (float) params.getProperty ("delta_semitones", juce::var());
        else
            return fail ("BAD_PARAMS", "need midi_note or delta_semitones");

        if (std::abs (newMidi - oldMidi) < 1.0e-6f)
        {
            auto r = obj();
            setProp (r, "changed", false);
            setProp (r, "note_index", noteIndex);
            setProp (r, "midi_note", oldMidi);
            return r;
        }

        auto* undoMgr = processor.getTrackUndoManager (undoKey());

        // Keep editor undo in sync when the canvas is showing this region.
        if (view != nullptr)
            view->bindUndoManager (undoMgr);

        Project* projectPtr = project;
        const int dirtyStart = note.getStartFrame();
        const int dirtyEnd = note.getEndFrame();
        std::vector<Note*> notePtrs { &note };
        std::vector<float> oldMidis { oldMidi };
        std::vector<float> newMidis { newMidi };

        auto action = std::make_unique<MultiNoteMidiNudgeAction> (
            notePtrs, oldMidis, newMidis,
            [projectPtr, dirtyStart, dirtyEnd] (const std::vector<Note*>& ns)
            {
                if (projectPtr == nullptr)
                    return;
                PitchCurveProcessor::rebuildBaseFromNotes (*projectPtr);
                for (auto* n : ns)
                    if (n)
                        n->markSynthDirty();
                projectPtr->markNoteEditDirtyRange (dirtyStart, dirtyEnd);
            });

        if (undoMgr != nullptr)
            undoMgr->addAction (std::move (action));

        note.setMidiNote (newMidi);
        note.markDirty();
        note.markSynthDirty();
        PitchCurveProcessor::rebuildBaseFromNotes (*project);
        project->markNoteEditDirtyRange (dirtyStart, dirtyEnd);

        if (view != nullptr)
        {
            // Same hooks as a finished piano-roll nudge.
            if (auto* component = view->getComponent())
                component->repaint();
        }

        processor.updateProjectStateFromEditor (*project);
        processor.requestPluginProjectRender (*project);

        auto r = obj();
        setProp (r, "changed", true);
        setProp (r, "note_index", noteIndex);
        setProp (r, "old_midi_note", oldMidi);
        setProp (r, "midi_note", newMidi);
        return r;
    }

    if (method == "undo")
    {
        auto* undoMgr = processor.getTrackUndoManager (undoKey());
        if (undoMgr == nullptr || ! undoMgr->canUndo())
            return fail ("NO_UNDO", "nothing to undo");

        const bool needsResynth = undoMgr->undo();
        PitchCurveProcessor::rebuildBaseFromNotes (*project);
        if (needsResynth)
        {
            processor.updateProjectStateFromEditor (*project);
            processor.requestPluginProjectRender (*project);
        }
        if (view != nullptr)
            if (auto* component = view->getComponent())
                component->repaint();

        auto r = obj();
        setProp (r, "undone", true);
        setProp (r, "resynth", needsResynth);
        return r;
    }

    return fail ("UNKNOWN_METHOD", "unknown method: " + method);
}
