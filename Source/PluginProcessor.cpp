#include "PluginProcessor.h"
#include "PluginEditor.h"

ReferenceLabProcessor::ReferenceLabProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", makeLayout())
{
    pListen = apvts.getRawParameterValue ("listenRef");
    pMatch  = apvts.getRawParameterValue ("match");
    pTrim   = apvts.getRawParameterValue ("trim");
    pMode   = apvts.getRawParameterValue ("mode");
    refBlock.setSize (2, 8192);
    mixMeter.prepare (48000); refMeter.prepare (48000);
}

ReferenceLabProcessor::~ReferenceLabProcessor()
{
    loader.removeAllJobs (true, 20000);
}

juce::AudioProcessorValueTreeState::ParameterLayout ReferenceLabProcessor::makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "listenRef", 1 }, "Listen to reference (A/B)", false));
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "match", 1 }, "Level match", true));
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "trim", 1 }, "Reference trim",
                                                         juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                                                         juce::AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "mode", 1 }, "Playback",
                                                          juce::StringArray { "Follow Ableton", "Loop reference" }, 0));
    return l;
}

bool ReferenceLabProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return layouts.getMainInputChannelSet() == out;
}

void ReferenceLabProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    hostRate = sampleRate;
    refBlock.setSize (2, std::max (8192, samplesPerBlock), false, true, false);
    mixMeter.prepare (sampleRate);
    refMeter.prepare (sampleRate);
    mixFeed.reset(); refFeed.reset();
    abSmooth.reset (sampleRate, 0.012);   abSmooth.setCurrentAndTargetValue (*pListen > 0.5f ? 1.0f : 0.0f);
    gainSmooth.reset (sampleRate, 0.08);  gainSmooth.setCurrentAndTargetValue (1.0f);
    ++resetVersion;

    if (auto r = getRef())
        if (std::abs (r->sampleRate - sampleRate) > 0.5 && r->path.isNotEmpty())
            loadReference (juce::File (r->path)); // re-resample for the new rate
}

std::shared_ptr<RefData> ReferenceLabProcessor::getRef()
{
    const juce::SpinLock::ScopedLockType sl (refLock);
    return ref;
}

bool ReferenceLabProcessor::isAudioFile (const juce::String& path)
{
    return juce::File (path).hasFileExtension ("wav;aif;aiff;mp3;flac;ogg;m4a;aac;caf");
}

void ReferenceLabProcessor::clearReference()
{
    std::shared_ptr<RefData> old;
    { const juce::SpinLock::ScopedLockType sl (refLock); old = std::move (ref); ref.reset(); }
    clearLoop();
    {
        const juce::ScopedLock sl (errLock);
        refPath.clear();
    }
    ++refVersion;
}

void ReferenceLabProcessor::loadReference (const juce::File& file)
{
    const int ticket = ++loadTicket;
    const double sr = hostRate.load();
    loading = true;
    {
        const juce::ScopedLock sl (errLock);
        loadError.clear();
        pendingPath = file.getFullPathName();
    }
    loader.addJob ([this, file, sr, ticket]
    {
        juce::String err;
        auto data = buildRef (file, sr, err);
        if (ticket != loadTicket.load()) return; // a newer load superseded this one
        if (data != nullptr)
        {
            const bool sameFile = [&] { const juce::ScopedLock sl (errLock); return refPath == data->path; }();
            std::shared_ptr<RefData> old;
            { const juce::SpinLock::ScopedLockType sl (refLock); old = std::move (ref); ref = data; }
            if (! sameFile) clearLoop();
            const juce::ScopedLock sl (errLock);
            refPath = data->path;
        }
        else
        {
            const juce::ScopedLock sl (errLock);
            loadError = err;
        }
        loading = false;
        ++refVersion;
    });
}

juce::String ReferenceLabProcessor::getLoadError() const
{
    const juce::ScopedLock sl (errLock);
    return loadError;
}

std::shared_ptr<RefData> ReferenceLabProcessor::buildRef (const juce::File& file, double sr, juce::String& error)
{
    if (! file.existsAsFile()) { error = "Couldn't find " + file.getFileName() + "."; return {}; }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (file));
    if (rd == nullptr) { error = "Couldn't read " + file.getFileName() + ". Try WAV, AIFF, MP3 or FLAC."; return {}; }

    const double srcRate = rd->sampleRate;
    const juce::int64 maxLen = (juce::int64) (srcRate * 60.0 * 20.0);
    const int len = (int) std::min (rd->lengthInSamples, maxLen);
    if (len <= 0 || srcRate <= 0) { error = file.getFileName() + " looks empty."; return {}; }

    const int pad = 512;
    juce::AudioBuffer<float> src (2, len + pad);
    src.clear();
    rd->read (&src, 0, len, 0, true, true);
    if (rd->numChannels == 1) src.copyFrom (1, 0, src, 0, 0, len);

    auto d = std::make_shared<RefData>();
    d->sampleRate = sr;
    d->name = file.getFileNameWithoutExtension();
    d->path = file.getFullPathName();

    if (std::abs (srcRate - sr) > 0.5)
    {
        const double ratio = srcRate / sr;
        const int outLen = std::max (1, (int) std::floor (len / ratio));
        d->audio.setSize (2, outLen);
        for (int ch = 0; ch < 2; ++ch)
        {
            juce::WindowedSincInterpolator interp;
            interp.process (ratio, src.getReadPointer (ch), d->audio.getWritePointer (ch), outLen);
        }
    }
    else
    {
        d->audio.setSize (2, len);
        for (int ch = 0; ch < 2; ++ch) d->audio.copyFrom (ch, 0, src, ch, 0, len);
    }

    // Offline analysis of the whole reference
    const int n = d->audio.getNumSamples();
    const float* L = d->audio.getReadPointer (0);
    const float* R = d->audio.getReadPointer (1);
    auto meter = std::make_unique<LoudnessMeter>();
    meter->prepare (sr);
    for (int i = 0; i < n; i += 4096) meter->process (L + i, R + i, std::min (4096, n - i));
    d->integrated = meter->integrated;
    d->peakDb = meter->peakDb;
    d->maxShortTerm = meter->maxShortTerm;

    const double a = std::exp (-2.0 * juce::MathConstants<double>::pi * 120.0 / sr);
    double ll = 0, rr = 0, lr = 0, lll = 0, lrr = 0, llr = 0, pl = 0, ql = 0, pr = 0, qr = 0;
    for (int i = 0; i < n; ++i)
    {
        const double l = L[i], r = R[i];
        ll += l * l; rr += r * r; lr += l * r;
        pl = (1 - a) * l + a * pl; ql = (1 - a) * pl + a * ql;
        pr = (1 - a) * r + a * pr; qr = (1 - a) * pr + a * qr;
        lll += ql * ql; lrr += qr * qr; llr += ql * qr;
    }
    d->correlation = (float) (ll * rr > 0 ? lr / std::sqrt (ll * rr) : 1.0);
    d->lowCorrelation = (float) (lll * lrr > 0 ? llr / std::sqrt (lll * lrr) : 1.0);

    d->wave.assign (1000, 0.0f);
    float mx = 1.0e-6f;
    for (int w = 0; w < 1000; ++w)
    {
        const int s = (int) ((juce::int64) w * n / 1000), e = std::max (s + 1, (int) ((juce::int64) (w + 1) * n / 1000));
        float m = 0;
        for (int i = s; i < std::min (e, n); ++i) m = std::max (m, std::abs (0.5f * (L[i] + R[i])));
        d->wave[(size_t) w] = m; mx = std::max (mx, m);
    }
    for (auto& v : d->wave) v /= mx;
    return d;
}

void ReferenceLabProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int nch = std::min (buffer.getNumChannels(), getTotalNumOutputChannels());
    if (n <= 0 || nch <= 0) return;

    if (resetRequested.exchange (false)) { mixMeter.reset(); refMeter.reset(); ++resetVersion; }

    if (refBlock.getNumSamples() < n) refBlock.setSize (2, n, false, false, true); // rare: host block bigger than expected

    float* outL = buffer.getWritePointer (0);
    float* outR = nch > 1 ? buffer.getWritePointer (1) : outL;

    // Transport
    bool playing = true, haveTime = false;
    juce::int64 t = 0;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            playing = pos->getIsPlaying();
            if (auto ts = pos->getTimeInSamples()) { t = *ts; haveTime = true; }
        }
    hostPlaying = playing;
    if (! haveTime) t = freeCounter;
    freeCounter += n;

    // 1) Measure your mix (input) while the song is playing
    if (playing)
    {
        mixMeter.process (outL, outR, n);
        mixFeed.push (outL, outR, n);
    }

    // 2) Render the reference
    float* rL = refBlock.getWritePointer (0);
    float* rR = refBlock.getWritePointer (1);
    std::fill (rL, rL + n, 0.0f);
    std::fill (rR, rR + n, 0.0f);

    float refIntegrated = 0.0f;
    bool haveRef = false;
    {
        const juce::SpinLock::ScopedTryLockType tl (refLock);
        RefData* r = tl.isLocked() ? ref.get() : nullptr;
        if (r != nullptr && r->audio.getNumSamples() > 0)
        {
            haveRef = true;
            refIntegrated = r->integrated;
            if (playing)
            {
                const juce::int64 len = r->audio.getNumSamples();
                const double ls = loopStartSec.load(), le = loopEndSec.load();
                juce::int64 a = 0, b = len;
                const bool looped = ls >= 0.0 && le > ls;
                if (looped)
                {
                    a = juce::jlimit<juce::int64> (0, len - 1, (juce::int64) (ls * r->sampleRate));
                    b = juce::jlimit<juce::int64> (a + 1, len, (juce::int64) (le * r->sampleRate));
                }
                const juce::int64 span = b - a;
                const float* sL = r->audio.getReadPointer (0);
                const float* sR = r->audio.getReadPointer (1);
                const bool follow = pMode->load() < 0.5f;
                juce::int64 p = -1;

                if (follow)
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const juce::int64 tt = t + i;
                        p = looped ? a + ((tt % span) + span) % span : tt;
                        if (p >= 0 && p < len) { rL[i] = sL[p]; rR[i] = sR[p]; }
                    }
                }
                else
                {
                    if (loopCounter < a || loopCounter >= b) loopCounter = a;
                    for (int i = 0; i < n; ++i)
                    {
                        p = loopCounter;
                        rL[i] = sL[p]; rR[i] = sR[p];
                        if (++loopCounter >= b) loopCounter = a;
                    }
                }
                refPlayPos = (p >= 0 && p < len) ? p : (juce::int64) -1;
                refMeter.process (rL, rR, n);
                refFeed.push (rL, rR, n);
            }
        }
    }
    if (! haveRef) refPlayPos = -1;

    // 3) Level match: bring the reference to your mix's loudness
    float gainDb = 0.0f;
    bool ready = false;
    if (haveRef && *pMatch > 0.5f)
    {
        const float mixI = mixMeter.integrated.load();
        if (mixMeter.gatedBlocks.load() >= 20 && mixI > -70.0f && refIntegrated > -70.0f)
        {
            gainDb = juce::jlimit (-36.0f, 12.0f, mixI - refIntegrated);
            ready = true;
        }
    }
    matchDb = gainDb;
    matchReady = ready;
    gainSmooth.setTargetValue (juce::Decibels::decibelsToGain (gainDb + pTrim->load()));
    abSmooth.setTargetValue (*pListen > 0.5f ? 1.0f : 0.0f);

    // 4) Output: your mix or the reference
    for (int i = 0; i < n; ++i)
    {
        const float x = abSmooth.getNextValue();
        const float g = gainSmooth.getNextValue() * x;
        const float y = 1.0f - x;
        if (nch > 1)
        {
            outL[i] = outL[i] * y + rL[i] * g;
            outR[i] = outR[i] * y + rR[i] * g;
        }
        else
        {
            outL[i] = outL[i] * y + 0.5f * (rL[i] + rR[i]) * g;
        }
    }
    for (int ch = nch; ch < buffer.getNumChannels(); ++ch) buffer.clear (ch, 0, n);
}

void ReferenceLabProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto st = apvts.copyState();
    juce::String path;
    {
        const juce::ScopedLock sl (errLock);
        path = refPath.isNotEmpty() ? refPath : pendingPath;
    }
    st.setProperty ("refPath", path, nullptr);
    st.setProperty ("loopStart", loopStartSec.load(), nullptr);
    st.setProperty ("loopEnd", loopEndSec.load(), nullptr);
    st.setProperty ("avgMode", avgMode.load(), nullptr);
    if (auto xml = st.createXml()) copyXmlToBinary (*xml, dest);
}

void ReferenceLabProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType())) return;
    auto st = juce::ValueTree::fromXml (*xml);
    apvts.replaceState (st);
    avgMode = (int) st.getProperty ("avgMode", 0);
    const juce::String path = st.getProperty ("refPath", "").toString();
    const double ls = st.getProperty ("loopStart", -1.0), le = st.getProperty ("loopEnd", -1.0);
    if (path.isNotEmpty() && juce::File (path).existsAsFile())
    {
        {
            const juce::ScopedLock sl (errLock);
            refPath = path; // so restoring the same file keeps its loop
        }
        loadReference (juce::File (path));
        loopStartSec = ls; loopEndSec = le;
    }
}

juce::AudioProcessorEditor* ReferenceLabProcessor::createEditor()
{
    return new ReferenceLabEditor (*this);
}

#if ! RL_TEST
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ReferenceLabProcessor();
}
#endif
