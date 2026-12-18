// Offline test harness: runs the processor like a host would and checks the results.
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include <cstdio>

struct FakePlayHead : juce::AudioPlayHead
{
    juce::int64 t = 0; bool playing = true;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p; p.setIsPlaying (playing); p.setTimeInSamples (t); return p;
    }
};

static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

static juce::File writeRef (double sr, double secs)
{
    juce::File f ("/tmp/rl_ref.wav");
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), sr, 2, 24, {}, 0));
    os.release();
    const int n = (int) (sr * secs);
    juce::AudioBuffer<float> b (2, n);
    juce::Random rnd (42);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const float s = 0.30f * (float) std::sin (2 * juce::MathConstants<double>::pi * 80.0 * t);   // bass
        b.setSample (0, i, s + 0.08f * (rnd.nextFloat() * 2 - 1));                                     // + air
        b.setSample (1, i, s + 0.08f * (rnd.nextFloat() * 2 - 1));
    }
    w->writeFromAudioSampleBuffer (b, 0, n);
    return f;
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const double sr = 48000; const int block = 512;
    auto refFile = writeRef (44100, 20.0); // different rate on purpose: tests resampling

    ReferenceLabProcessor p;
    FakePlayHead ph;
    p.setPlayHead (&ph);
    p.prepareToPlay (sr, block);
    p.loadReference (refFile);
    for (int i = 0; i < 500 && p.loading.load(); ++i) juce::Thread::sleep (10);
    auto ref = p.getRef();
    check (ref != nullptr, "reference loaded");
    if (ref == nullptr) return 1;
    std::printf ("      ref: %d samples @ %.0f, I=%.2f LUFS peak=%.2f corr=%.2f lowcorr=%.2f\n",
                 ref->audio.getNumSamples(), ref->sampleRate, ref->integrated, ref->peakDb, ref->correlation, ref->lowCorrelation);
    check (std::abs (ref->audio.getNumSamples() - 20.0 * sr) < 10, "resampled 44.1k -> 48k length");
    check (ref->lowCorrelation > 0.95f, "reference bass reads as mono");

    // Mix: 1 kHz sine at -20 dBFS both channels => -20 LUFS
    auto makeMix = [&] (juce::AudioBuffer<float>& buf)
    {
        for (int i = 0; i < block; ++i)
        {
            const float v = 0.1f * (float) std::sin (2 * juce::MathConstants<double>::pi * 997.0 * (double) (ph.t + i) / sr);
            buf.setSample (0, i, v); buf.setSample (1, i, v);
        }
    };
    juce::AudioBuffer<float> buf (2, block), in (2, block);
    juce::MidiBuffer midi;
    float maxDiff = 0;
    for (int k = 0; k < (int) (8 * sr / block); ++k)
    {
        makeMix (buf); in.makeCopyOf (buf);
        p.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) maxDiff = std::max (maxDiff, std::abs (buf.getSample (c, i) - in.getSample (c, i)));
        ph.t += block;
    }
    check (maxDiff < 1.0e-6f, "A (your mix) passes through untouched");
    std::printf ("      mix I=%.2f LUFS, match=%.2f dB ready=%d\n", p.mixMeter.integrated.load(), p.matchDb.load(), (int) p.matchReady.load());
    check (std::abs (p.mixMeter.integrated.load() + 20.0f) < 0.2f, "mix loudness reads -20 LUFS");
    check (p.matchReady.load() && std::abs (p.matchDb.load() - (-20.0f - ref->integrated)) < 0.3f, "match gain = mix - ref loudness");

    // Switch to B and measure what comes out: should be at the mix's loudness
    p.apvts.getParameter ("listenRef")->setValueNotifyingHost (1.0f);
    LoudnessMeter outMeter; outMeter.prepare (sr);
    for (int k = 0; k < (int) (6 * sr / block); ++k)
    {
        makeMix (buf);
        p.processBlock (buf, midi);
        if (k > 20) outMeter.process (buf.getReadPointer (0), buf.getReadPointer (1), block);
        ph.t += block;
    }
    std::printf ("      B output I=%.2f LUFS\n", outMeter.integrated.load());
    check (std::abs (outMeter.integrated.load() + 20.0f) < 0.6f, "B (reference) comes out level-matched to your mix");

    // Follow mode: reference position tracks the timeline
    check (std::abs ((double) p.refPlayPos.load() - (double) (ph.t - 1)) < 2, "reference follows the host playhead");

    // Loop mode with a 2-4 s loop
    p.apvts.getParameter ("mode")->setValueNotifyingHost (1.0f);
    p.setLoop (2.0, 4.0);
    bool inLoop = true;
    for (int k = 0; k < (int) (5 * sr / block); ++k)
    {
        makeMix (buf); p.processBlock (buf, midi); ph.t += block;
        const auto pos = p.refPlayPos.load();
        if (pos < (juce::int64) (2.0 * sr) || pos >= (juce::int64) (4.0 * sr)) inLoop = false;
    }
    check (inLoop, "loop mode stays inside the 2-4 s loop");

    // Stopped transport: reference silent, mix passes
    ph.playing = false;
    p.apvts.getParameter ("listenRef")->setValueNotifyingHost (0.0f);
    for (int k = 0; k < 20; ++k) { makeMix (buf); p.processBlock (buf, midi); }

    // State round trip
    juce::MemoryBlock mb; p.getStateInformation (mb);
    ReferenceLabProcessor p2; p2.prepareToPlay (sr, block);
    p2.setStateInformation (mb.getData(), (int) mb.getSize());
    for (int i = 0; i < 500 && p2.loading.load(); ++i) juce::Thread::sleep (10);
    check (p2.getRef() != nullptr && p2.getRef()->path == refFile.getFullPathName(), "saved session reloads the reference");
    check (std::abs (p2.loopStartSec.load() - 2.0) < 1e-6 && (int) p2.apvts.getRawParameterValue ("mode")->load() == 1, "saved session keeps loop + mode");

    // Bad file
    juce::File bad ("/tmp/rl_bad.wav"); bad.replaceWithText ("not audio");
    p2.loadReference (bad);
    for (int i = 0; i < 500 && p2.loading.load(); ++i) juce::Thread::sleep (10);
    check (p2.getLoadError().isNotEmpty() && p2.getRef() != nullptr, "bad file shows an error and keeps the old reference");

    // Render the UI with data in it
    ph.playing = true;
    p.apvts.getParameter ("mode")->setValueNotifyingHost (0.0f);
    p.clearLoop();
    p.setLoop (6.0, 10.0);
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* e = dynamic_cast<ReferenceLabEditor*> (ed.get());
        for (int k = 0; k < (int) (6 * sr / block); ++k)
        {
            makeMix (buf); p.processBlock (buf, midi); ph.t += block;
            if (k % 16 == 0) e->timerCallback();
        }
        e->timerCallback();
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        juce::File out ("/tmp/rl_ui.png"); out.deleteFile();
        juce::FileOutputStream fos (out);
        juce::PNGImageFormat().writeImageToStream (img, fos);
        check (out.getSize() > 0, "editor renders");
    }
    std::printf ("\n%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
