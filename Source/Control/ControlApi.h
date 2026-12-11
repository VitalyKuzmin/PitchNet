#pragma once

#include "../JuceHeader.h"
#include <atomic>
#include <memory>

class PitchNetAudioProcessor;

/**
 * Localhost JSON-RPC (newline-delimited) for agent control of PitchNet.
 * Message-thread ops only; audio thread never touches this.
 *
 * Methods:
 *   ping, get_project, list_clips,
 *   get_notes, get_pitch_curve,
 *   update_notes, preview_update_notes,
 *   apply_pitch_center,
 *   set_project, undo, redo
 *
 * Enabled when compiled with PITCHNET_CONTROL_API=1 (DEV build default).
 *
 * Discovery (macOS JUCE → ~/Library):
 *   PitchNet/control/instance.json          — last / primary instance
 *   PitchNet/control/instances/<id>.json    — per-instance
 *   PitchNet/control/instances.json         — registry of live instances
 */
class ControlApi
{
public:
    explicit ControlApi (PitchNetAudioProcessor& processor);
    ~ControlApi();

    void start();
    void stop();

    bool isRunning() const { return running.load(); }
    int getPort() const { return port.load(); }
    juce::String getInstanceId() const { return instanceId; }

private:
    class ServerThread;

    PitchNetAudioProcessor& processor;
    std::unique_ptr<ServerThread> server;
    std::atomic<bool> running { false };
    std::atomic<int> port { 0 };
    juce::String instanceId;
    juce::File instanceFile;

    juce::var handleOnMessageThread (const juce::String& method, const juce::var& params);
    juce::var makeError (const juce::String& code, const juce::String& message) const;
    juce::File controlDir() const;
    juce::File primaryDiscoveryFile() const;
    juce::File registryFile() const;
    void writeDiscovery (int listenPort);
    void clearDiscovery();
    void upsertRegistry (int listenPort) const;
    void removeRegistryEntry() const;
};
