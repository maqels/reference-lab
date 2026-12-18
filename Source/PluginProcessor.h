#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "Analysis.h"
#include <memory>

struct RefData
{
    juce::AudioBuffer<float> audio;           // resampled to the host rate, always 2 channels
    double sampleRate = 48000;
    juce::String name, path;
    float integrated = -99, peakDb = -99, maxShortTerm = -99, correlation = 0, lowCorrelation = 0;
    std::vector<float> wave;                  // 1000 peak values, 0..1
};

class ReferenceLabProcessor : public juce::AudioProcessor
{
public:
    ReferenceLabProcessor();
    ~ReferenceLabProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Reference Lab"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // --- reference handling (message thread) ---
    void loadReference (const juce::File& file);
    void clearReference();
    std::shared_ptr<RefData> getRef();
    static bool isAudioFile (const juce::String& path);

    void setLoop (double startSec, double endSec) { loopStartSec = startSec; loopEndSec = endSec; }
    void clearLoop() { loopStartSec = -1.0; loopEndSec = -1.0; }
    void requestReset() { resetRequested = true; }

    juce::AudioProcessorValueTreeState apvts;

    std::atomic<bool> loading { false };
    std::atomic<int> refVersion { 0 }, resetVersion { 0 }, avgMode { 0 };
    std::atomic<double> loopStartSec { -1.0 }, loopEndSec { -1.0 }, hostRate { 48000.0 };
    std::atomic<juce::int64> refPlayPos { -1 };
    std::atomic<bool> hostPlaying { false };
    std::atomic<float> matchDb { 0.0f };
    std::atomic<bool> matchReady { false };
    juce::String getLoadError() const;

    LoudnessMeter mixMeter, refMeter;
    SpectrumFeed mixFeed, refFeed;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout();
    std::shared_ptr<RefData> buildRef (const juce::File&, double sampleRate, juce::String& error);

    juce::CriticalSection errLock;
    juce::String loadError, refPath, pendingPath;

    juce::SpinLock refLock;
    std::shared_ptr<RefData> ref;
    juce::ThreadPool loader { 1 };
    std::atomic<int> loadTicket { 0 };

    juce::AudioBuffer<float> refBlock;
    juce::SmoothedValue<float> abSmooth, gainSmooth;
    juce::int64 loopCounter = 0, freeCounter = 0;
    std::atomic<bool> resetRequested { false };

    std::atomic<float>* pListen = nullptr;
    std::atomic<float>* pMatch = nullptr;
    std::atomic<float>* pTrim = nullptr;
    std::atomic<float>* pMode = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReferenceLabProcessor)
};
