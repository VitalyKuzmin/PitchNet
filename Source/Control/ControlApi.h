#pragma once

#include "../JuceHeader.h"
#include <atomic>
#include <memory>

class PitchNetAudioProcessor;

/**
 * Minimal localhost JSON-RPC (newline-delimited) for agent control of the
 * active PitchNet project. Message-thread ops only; audio thread never touches this.
 *
 * Methods: ping, list_clips, get_notes, get_pitch_curve, update_notes, undo
 *
 * Enabled when compiled with PITCHNET_CONTROL_API=1 (DEV build default).
 * Discovery (macOS JUCE): ~/Library/PitchNet/control/instance.json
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

private:
    class ServerThread;

    PitchNetAudioProcessor& processor;
    std::unique_ptr<ServerThread> server;
    std::atomic<bool> running { false };
    std::atomic<int> port { 0 };

    juce::var handleOnMessageThread (const juce::String& method, const juce::var& params);
    juce::var makeError (const juce::String& code, const juce::String& message) const;
    juce::File discoveryFile() const;
    void writeDiscovery (int listenPort) const;
    void clearDiscovery() const;
};
