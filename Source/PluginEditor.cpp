#include "PluginEditor.h"

using namespace rl;

static juce::String fmt (float v, int dp = 1, bool sign = false)
{
    if (v <= -98.0f || ! std::isfinite (v)) return juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x94"));
    auto s = juce::String (v, dp);
    return (sign && v >= 0 ? "+" : "") + s;
}

static float logX (float f, float x0, float w)
{
    return x0 + w * std::log10 (juce::jlimit (20.0f, 20000.0f, f) / 20.0f) / 3.0f;
}

// ============================== WaveView ==============================
void WaveView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (r, 10.0f);

    if (ref == nullptr || dragOver)
    {
        juce::Path p;
        p.addRoundedRectangle (r.reduced (6.0f), 8.0f);
        juce::Path dashed;
        const float dashes[] = { 7.0f, 5.0f };
        juce::PathStrokeType (2.0f).createDashedStroke (dashed, p, dashes, 2);
        g.setColour (dragOver ? refCol : line.brighter (0.3f));
        g.fillPath (dashed);
        g.setColour (ink);
        g.setFont (font (18.0f, true));
        auto msg = loading ? juce::String ("Loading reference...")
                 : dragOver ? juce::String ("Drop it")
                 : juce::String ("Drop a reference track here");
        g.drawText (msg, r.withTrimmedBottom (r.getHeight() * 0.35f), juce::Justification::centredBottom);
        g.setColour (error.isNotEmpty() ? mix : mute);
        g.setFont (font (13.0f));
        g.drawText (error.isNotEmpty() ? error : juce::String ("WAV, AIFF, MP3 or FLAC. Or use Load reference above."),
                    r.withTrimmedTop (r.getHeight() * 0.62f), juce::Justification::centredTop);
        return;
    }

    const auto& wv = ref->wave;
    const float x0 = r.getX() + 8.0f, w = r.getWidth() - 16.0f, mid = r.getCentreY(), hh = r.getHeight() * 0.5f - 18.0f;
    const double dur = ref->audio.getNumSamples() / ref->sampleRate;

    const double ls = proc.loopStartSec.load(), le = proc.loopEndSec.load();
    if (ls >= 0 && le > ls)
    {
        g.setColour (refCol.withAlpha (0.20f));
        g.fillRect (juce::Rectangle<float> (x0 + (float) (ls / dur) * w, r.getY() + 4.0f, (float) ((le - ls) / dur) * w, r.getHeight() - 8.0f));
    }

    g.setColour (refCol);
    for (int x = 0; x < (int) w; ++x)
    {
        const float v = wv[(size_t) juce::jlimit (0, (int) wv.size() - 1, (int) ((float) x / w * (float) wv.size()))] * hh;
        g.fillRect (x0 + (float) x, mid - v, 1.0f, std::max (1.0f, v * 2.0f));
    }

    const auto pos = proc.refPlayPos.load();
    if (pos >= 0)
    {
        const float px = x0 + (float) ((double) pos / ref->audio.getNumSamples()) * w;
        g.setColour (ink);
        g.fillRect (px - 1.0f, r.getY() + 4.0f, 2.0f, r.getHeight() - 8.0f);
    }

    g.setFont (font (12.0f));
    g.setColour (ink);
    g.drawText (ref->name, r.reduced (12.0f, 6.0f), juce::Justification::topLeft);
    g.setColour (mute);
    auto mmss = [] (double s) { return juce::String ((int) s / 60) + ":" + juce::String ((int) s % 60).paddedLeft ('0', 2); };
    juce::String info = (ls >= 0 && le > ls) ? "Looping " + mmss (ls) + "-" + mmss (le) + " · double-click to clear"
                                             : juce::String ("Drag across the waveform to loop a section");
    g.drawText (info, r.reduced (12.0f, 6.0f), juce::Justification::bottomRight);
    g.drawText (mmss (dur), r.reduced (12.0f, 6.0f), juce::Justification::topRight);
}

double WaveView::xToSec (float x) const
{
    if (ref == nullptr) return 0;
    const float x0 = 8.0f, w = (float) getWidth() - 16.0f;
    return juce::jlimit (0.0, 1.0, (double) ((x - x0) / w)) * ref->audio.getNumSamples() / ref->sampleRate;
}

void WaveView::mouseDown (const juce::MouseEvent& e) { dragged = false; dragStartSec = ref ? xToSec ((float) e.x) : -1; }

void WaveView::mouseDrag (const juce::MouseEvent& e)
{
    if (ref == nullptr || dragStartSec < 0 || std::abs (e.getDistanceFromDragStartX()) < 4) return;
    dragged = true;
    const double b = xToSec ((float) e.x);
    proc.setLoop (std::min (dragStartSec, b), std::max (dragStartSec, b));
    repaint();
}

void WaveView::mouseUp (const juce::MouseEvent&)
{
    if (dragged && proc.loopEndSec.load() - proc.loopStartSec.load() < 0.25) proc.clearLoop();
    dragStartSec = -1;
    repaint();
}

void WaveView::mouseDoubleClick (const juce::MouseEvent&) { proc.clearLoop(); repaint(); }

// ============================== SpectrumView ==============================
void SpectrumView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (r, 10.0f);

    g.setColour (ink);
    g.setFont (font (15.0f, true));
    g.drawText ("Tonal balance", r.reduced (14.0f, 10.0f), juce::Justification::topLeft);
    g.setFont (font (12.0f));
    g.setColour (mix);  g.drawText ("Your mix", r.reduced (14.0f, 10.0f).withTrimmedRight (90.0f), juce::Justification::topRight);
    g.setColour (refCol); g.drawText ("Reference", r.reduced (14.0f, 10.0f), juce::Justification::topRight);

    auto plot = r.reduced (14.0f).withTrimmedTop (24.0f).withTrimmedBottom (14.0f).withTrimmedLeft (30.0f);
    g.setFont (font (11.0f));
    for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
    {
        const float x = logX (f, plot.getX(), plot.getWidth());
        g.setColour (line);
        g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());
        g.setColour (mute);
        g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f),
                    juce::Rectangle<float> (x - 20, plot.getBottom() + 1, 40, 13), juce::Justification::centred);
    }

    if (! haveMix && ! haveRef)
    {
        g.setColour (mute);
        g.setFont (font (13.0f));
        g.drawText ("Press play in Ableton. Curves appear after a few seconds.", plot, juce::Justification::centred);
        return;
    }

    float hi = -200, lo = 200;
    auto scan = [&] (const std::array<float, SpectrumAnalyser::nPoints>& c) { for (auto v : c) { hi = std::max (hi, v); lo = std::min (lo, v); } };
    if (haveMix) scan (mixCurve);
    if (haveRef) scan (refCurve);
    hi = std::ceil (hi / 6.0f) * 6.0f;
    lo = std::max (hi - 54.0f, std::floor (lo / 6.0f) * 6.0f);
    auto y = [&] (float v) { return plot.getY() + (hi - juce::jlimit (lo, hi, v)) / (hi - lo) * plot.getHeight(); };

    g.setColour (mute);
    for (float v = hi; v >= lo; v -= 12.0f)
    {
        g.setColour (line.withAlpha (0.6f));
        g.drawHorizontalLine ((int) y (v), plot.getX(), plot.getRight());
        g.setColour (mute);
        g.drawText (juce::String ((int) (v - hi)), juce::Rectangle<float> (r.getX() + 4, y (v) - 7, 36, 14), juce::Justification::centredLeft);
    }

    auto drawCurve = [&] (const std::array<float, SpectrumAnalyser::nPoints>& c, juce::Colour col)
    {
        juce::Path p;
        for (size_t k = 0; k < c.size(); ++k)
        {
            const float x = logX (freqs[k], plot.getX(), plot.getWidth());
            if (k == 0) p.startNewSubPath (x, y (c[k])); else p.lineTo (x, y (c[k]));
        }
        g.setColour (col);
        g.strokePath (p, juce::PathStrokeType (2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    if (haveRef) drawCurve (refCurve, refCol);
    if (haveMix) drawCurve (mixCurve, mix);
}

// ============================== BandsView ==============================
void BandsView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (r, 10.0f);
    auto inner = r.reduced (14.0f, 10.0f);
    g.setColour (ink);
    g.setFont (font (15.0f, true));
    g.drawText ("Your mix vs reference", inner.removeFromTop (22.0f), juce::Justification::topLeft);

    auto axis = inner.removeFromBottom (16.0f);
    const float rowH = inner.getHeight() / 7.0f;
    const float labelW = 92.0f, valW = 58.0f;
    const float barX = inner.getX() + labelW, barW = inner.getWidth() - labelW - valW;
    g.setFont (font (11.0f));
    g.setColour (mute);
    g.drawText ("lighter", juce::Rectangle<float> (barX, axis.getY(), barW / 2, 14), juce::Justification::centredLeft);
    g.drawText ("heavier", juce::Rectangle<float> (barX + barW / 2, axis.getY(), barW / 2, 14), juce::Justification::centredRight);

    for (size_t b = 0; b < 7; ++b)
    {
        auto row = juce::Rectangle<float> (inner.getX(), inner.getY() + rowH * (float) b, inner.getWidth(), rowH);
        g.setColour (ink);
        g.setFont (font (13.0f, true));
        g.drawText (bandInfo()[b].name, row.withWidth (labelW).withTrimmedBottom (rowH * 0.42f), juce::Justification::bottomLeft);
        g.setColour (mute);
        g.setFont (font (10.5f));
        g.drawText (bandInfo()[b].range, row.withWidth (labelW).withTrimmedTop (rowH * 0.58f), juce::Justification::topLeft);

        auto track = juce::Rectangle<float> (barX, row.getCentreY() - 8.0f, barW, 16.0f);
        g.setColour (bg);
        g.fillRoundedRectangle (track, 4.0f);
        g.setColour (mute);
        g.fillRect (track.getCentreX() - 1.0f, track.getY() - 3.0f, 2.0f, track.getHeight() + 6.0f);

        if (! valid) continue;
        const float d = diff[b], w = std::min (1.0f, std::abs (d) / 9.0f) * barW * 0.5f;
        g.setColour (mix.withAlpha (std::abs (d) < 1.5f ? 0.35f : 1.0f));
        if (d > 0) g.fillRoundedRectangle (track.getCentreX(), track.getY() + 3, w, track.getHeight() - 6, 3.0f);
        else       g.fillRoundedRectangle (track.getCentreX() - w, track.getY() + 3, w, track.getHeight() - 6, 3.0f);
        g.setColour (std::abs (d) < 1.5f ? mute : ink);
        g.setFont (font (13.0f, true));
        g.drawText (fmt (d, 1, true) + " dB", juce::Rectangle<float> (barX + barW, row.getY(), valW, rowH), juce::Justification::centredRight);
    }
}

// ============================== Editor ==============================
ReferenceLabEditor::ReferenceLabEditor (ReferenceLabProcessor& p)
    : AudioProcessorEditor (&p), proc (p), wave (p), scratch ((size_t) (1 << 17))
{
    lnf.setColourScheme ({ bg, panel, panel, line, ink, mute, ink, refCol, ink });
    lnf.setColour (juce::ComboBox::backgroundColourId, panel);
    lnf.setColour (juce::ComboBox::outlineColourId, line);
    lnf.setColour (juce::PopupMenu::backgroundColourId, panel);
    lnf.setColour (juce::TextButton::buttonColourId, panel);
    lnf.setColour (juce::Slider::thumbColourId, refCol);
    lnf.setColour (juce::Slider::trackColourId, line.brighter (0.2f));
    lnf.setColour (juce::Slider::backgroundColourId, bg);
    lnf.setColour (juce::ToggleButton::tickColourId, refCol);
    setLookAndFeel (&lnf);

    abButton.setClickingTogglesState (true);
    abButton.setColour (juce::TextButton::buttonColourId, mix);
    abButton.setColour (juce::TextButton::buttonOnColourId, refCol);
    abButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    abButton.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    abButton.setTooltip ("Switch between your mix and the reference. Map it to a key in Ableton with Cmd+K.");
    abAttach = std::make_unique<BA> (proc.apvts, "listenRef", abButton);
    matchAttach = std::make_unique<BA> (proc.apvts, "match", matchButton);

    trimSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    trimSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 22);
    trimSlider.setTextValueSuffix (" dB");
    trimAttach = std::make_unique<SA> (proc.apvts, "trim", trimSlider);
    trimLabel.setColour (juce::Label::textColourId, mute);
    trimLabel.setJustificationType (juce::Justification::centredRight);

    modeBox.addItemList ({ "Follow Ableton", "Loop reference" }, 1);
    modeAttach = std::make_unique<CA> (proc.apvts, "mode", modeBox);
    modeBox.setTooltip ("Follow Ableton: the reference plays in time with your arrangement. Loop reference: it loops the section you drag on the waveform.");

    avgBox.addItemList ({ "Compare: last 5 sec", "Compare: whole playback" }, 1);
    avgBox.setSelectedId (proc.avgMode.load() + 1, juce::dontSendNotification);
    avgBox.onChange = [this] { proc.avgMode = avgBox.getSelectedId() - 1; };

    loadButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a reference track", juce::File(), "*.wav;*.aif;*.aiff;*.mp3;*.flac;*.m4a;*.ogg");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f.existsAsFile()) proc.loadReference (f);
                              });
    };
    resetButton.onClick = [this] { proc.requestReset(); };
    resetButton.setTooltip ("Start measuring your mix fresh, e.g. after you change something.");

    for (juce::Component* c : { (juce::Component*) &abButton, (juce::Component*) &loadButton, (juce::Component*) &resetButton,
                                (juce::Component*) &matchButton, (juce::Component*) &trimSlider, (juce::Component*) &trimLabel,
                                (juce::Component*) &modeBox, (juce::Component*) &avgBox, (juce::Component*) &wave,
                                (juce::Component*) &spectrum, (juce::Component*) &bands })
        addAndMakeVisible (c);

    setSize (1000, 680);
    timerCallback();
    startTimerHz (30);
}

ReferenceLabEditor::~ReferenceLabEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void ReferenceLabEditor::resized()
{
    auto r = getLocalBounds().reduced (16);
    auto header = r.removeFromTop (40);
    resetButton.setBounds (header.removeFromRight (120).reduced (0, 4));
    header.removeFromRight (8);
    loadButton.setBounds (header.removeFromRight (140).reduced (0, 4));
    r.removeFromTop (10);

    auto controls = r.removeFromTop (56);
    abButton.setBounds (controls.removeFromLeft (360));
    controls.removeFromLeft (16);
    matchButton.setBounds (controls.removeFromLeft (120).reduced (0, 12));
    trimLabel.setBounds (controls.removeFromLeft (64).reduced (0, 14));
    trimSlider.setBounds (controls.removeFromLeft (160).reduced (0, 14));
    controls.removeFromLeft (12);
    auto boxes = controls.reduced (0, 2);
    modeBox.setBounds (boxes.removeFromTop (24));
    boxes.removeFromTop (4);
    avgBox.setBounds (boxes.removeFromTop (24));
    r.removeFromTop (12);

    wave.setBounds (r.removeFromTop (96));
    r.removeFromTop (12);

    auto mid = r.removeFromTop (250);
    spectrum.setBounds (mid.removeFromLeft ((int) (mid.getWidth() * 0.57f)));
    mid.removeFromLeft (12);
    bands.setBounds (mid);
    r.removeFromTop (12);

    metersArea = r.removeFromLeft (400);
    r.removeFromLeft (12);
    tipsArea = r;
}

void ReferenceLabEditor::paint (juce::Graphics& g)
{
    g.fillAll (bg);
    auto header = getLocalBounds().reduced (16).removeFromTop (40);
    g.setColour (ink);
    g.setFont (font (24.0f, true));
    g.drawText ("Reference Lab", header, juce::Justification::centredLeft);
    g.setColour (mute);
    g.setFont (font (13.0f));
    juce::String sub;
    if (ref != nullptr && proc.apvts.getRawParameterValue ("match")->load() > 0.5f)
        sub = proc.matchReady.load() ? "Reference " + juce::String (proc.matchDb.load() <= 0 ? "turned down " : "turned up ")
                                         + juce::String (std::abs (proc.matchDb.load()), 1) + " dB to match your mix"
                                     : juce::String ("Level match: measuring your mix, play a few seconds");
    else if (ref != nullptr)
        sub = "Level match is off. The louder track will sound better.";
    g.drawText (sub, header.withTrimmedLeft (190).withTrimmedRight (280), juce::Justification::centredLeft);

    drawMeters (g, metersArea);
    drawTips (g, tipsArea);
}

void ReferenceLabEditor::drawMeters (juce::Graphics& g, juce::Rectangle<int> area)
{
    auto r = area.toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (r, 10.0f);
    auto in = r.reduced (14.0f, 10.0f);
    const float c1 = in.getRight() - 150.0f, c2 = in.getRight() - 72.0f, cw = 72.0f;
    auto head = in.removeFromTop (22.0f);
    g.setFont (font (15.0f, true));
    g.setColour (ink);  g.drawText ("Numbers", head, juce::Justification::centredLeft);
    g.setFont (font (12.0f, true));
    g.setColour (mix);  g.drawText ("Mix", juce::Rectangle<float> (c1, head.getY(), cw, head.getHeight()), juce::Justification::centredRight);
    g.setColour (refCol); g.drawText ("Ref", juce::Rectangle<float> (c2, head.getY(), cw, head.getHeight()), juce::Justification::centredRight);

    const float mI = proc.mixMeter.integrated, mP = proc.mixMeter.peakDb;
    const float rI = ref ? ref->integrated : -99.0f, rP = ref ? ref->peakDb : -99.0f;
    const bool live = proc.hostPlaying.load();
    struct Row { const char* label; juce::String a, b; };
    const Row rows[] = {
        { "Loudness now (LUFS)", fmt (proc.mixMeter.shortTerm), ref && live ? fmt (proc.refMeter.shortTerm) : juce::String ("-") },
        { "Integrated (LUFS)",   fmt (mI), fmt (rI) },
        { "Peak (dBFS)",         fmt (mP), fmt (rP) },
        { "Punch / PLR (dB)",    mI > -70 ? fmt (mP - mI) : fmt (-99), rI > -70 ? fmt (rP - rI) : fmt (-99) },
        { "Stereo correlation",  fmt (proc.mixMeter.correlation, 2, true), ref ? fmt (live ? proc.refMeter.correlation.load() : ref->correlation, 2, true) : fmt (-99) },
        { "Low-end correlation", fmt (proc.mixMeter.lowCorrelation, 2, true), ref ? fmt (live ? proc.refMeter.lowCorrelation.load() : ref->lowCorrelation, 2, true) : fmt (-99) } };

    const float rowH = in.getHeight() / 6.0f;
    for (int i = 0; i < 6; ++i)
    {
        auto row = juce::Rectangle<float> (in.getX(), in.getY() + rowH * (float) i, in.getWidth(), rowH);
        g.setColour (line);
        g.drawHorizontalLine ((int) row.getY(), row.getX(), row.getRight());
        g.setColour (mute);
        g.setFont (font (13.0f));
        g.drawText (rows[i].label, row, juce::Justification::centredLeft);
        g.setColour (ink);
        g.setFont (font (14.0f, true));
        g.drawText (rows[i].a, juce::Rectangle<float> (c1, row.getY(), cw, rowH), juce::Justification::centredRight);
        g.drawText (rows[i].b, juce::Rectangle<float> (c2, row.getY(), cw, rowH), juce::Justification::centredRight);
    }
}

void ReferenceLabEditor::drawTips (juce::Graphics& g, juce::Rectangle<int> area)
{
    auto r = area.toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (r, 10.0f);
    auto in = r.reduced (14.0f, 10.0f);
    g.setColour (ink);
    g.setFont (font (15.0f, true));
    g.drawText ("What to work on", in.removeFromTop (22.0f), juce::Justification::centredLeft);
    in.removeFromTop (4.0f);

    const int shown = std::min (2, (int) tips.size());
    const float h = in.getHeight() / (float) std::max (1, shown);
    for (int i = 0; i < shown; ++i)
    {
        auto t = in.removeFromTop (h).reduced (0, 3);
        g.setColour (i == 0 ? mix : mute);
        g.fillRect (t.getX(), t.getY() + 2, 3.0f, t.getHeight() - 4);
        auto body = t.withTrimmedLeft (12.0f);
        juce::AttributedString as;
        as.setWordWrap (juce::AttributedString::byWord);
        if (tips[(size_t) i].tag.isNotEmpty()) as.append (tips[(size_t) i].tag.toUpperCase() + "  ", font (10.5f, true), mute);
        as.append (tips[(size_t) i].head + "\n", font (14.0f, true), ink);
        as.append (tips[(size_t) i].body, font (13.0f), mute);
        as.draw (g, body);
    }
}

void ReferenceLabEditor::updateTips()
{
    tips.clear();
    if (ref == nullptr)
    {
        tips.push_back ({ 1, {}, "Drop in a song you want to sound like",
                          "Drag a reference onto the plugin. Keep this plugin last on your Master, after any limiter." });
        return;
    }
    const long mf = mixAn.frameCount(), rf = refAn.frameCount();
    if (mf < 20 || rf < 20)
    {
        tips.push_back ({ 1, {}, proc.hostPlaying.load() ? "Listening..." : "Press play in Ableton",
                          "Let both tracks play for a few seconds. Best: loop the same kind of section (hook vs hook)." });
        return;
    }
    const int mode = proc.avgMode.load();
    std::array<float, 7> mb {}, rb {};
    if (mixAn.bandsDb (mode, mb) && refAn.bandsDb (mode, rb))
        for (size_t b = 0; b < 7; ++b)
        {
            const float d = mb[b] - rb[b];
            if (std::abs (d) >= 1.5f)
                tips.push_back ({ std::abs (d), "Tone",
                                  juce::String (bandInfo()[b].name) + ": " + juce::String (std::abs (d), 1) + " dB " + (d > 0 ? "more" : "less") + " than the reference",
                                  d > 0 ? bandInfo()[b].more : bandInfo()[b].less });
        }

    const float mI = proc.mixMeter.integrated, mP = proc.mixMeter.peakDb;
    if (mI > -70 && ref->integrated > -70)
    {
        const float d = (mP - mI) - (ref->peakDb - ref->integrated);
        if (std::abs (d) >= 2.0f)
            tips.push_back ({ std::abs (d) * 0.7f, "Dynamics",
                              d > 0 ? "More dynamic than the reference (" + fmt (d, 1, true) + " dB PLR)"
                                    : "More squashed than the reference (" + fmt (d, 1, true) + " dB PLR)",
                              d > 0 ? "Normal before mastering. A limiter (plus maybe gentle bus compression) closes this gap when you master."
                                    : "You've lost more punch than the finished record. Ease off bus compression/limiting and leave loudness for mastering." });
    }
    const float mc = proc.mixMeter.correlation, rc = ref->correlation;
    if (mc - rc <= -0.12f)
        tips.push_back ({ (rc - mc) * 14.0f, "Stereo", "Wider or phasier than the reference",
                          "Check in mono (Utility > Mono). If parts vanish, back off wideners and chorus on them." });
    else if (mc - rc >= 0.12f)
        tips.push_back ({ (mc - rc) * 14.0f, "Stereo", "Narrower than the reference",
                          "Pan doubles, hats, keys and backing vocals further out. Keep vocal, kick, snare and bass centered." });
    if (proc.mixMeter.lowCorrelation < 0.85f)
        tips.push_back ({ 6.0f, "Low end", "Your bass isn't mono (" + fmt (proc.mixMeter.lowCorrelation, 2, true) + ")",
                          "Put Utility on the bass or master and turn on Bass Mono around 120 Hz." });
    if (mP > -0.3f)
        tips.push_back ({ 5.0f, "Peaks", "Peaks are hitting " + fmt (mP) + " dBFS",
                          "Possible clipping. Mix with peaks around -6 to -3 dBFS. When mastering, set the limiter ceiling near -1 dB." });

    std::sort (tips.begin(), tips.end(), [] (const Tip& a, const Tip& b) { return a.weight > b.weight; });
    if (tips.empty())
        tips.push_back ({ 1, {}, "Really close",
                          "No band is off by 1.5 dB or more, and punch and stereo match. Try another reference or a different section." });
}

void ReferenceLabEditor::timerCallback()
{
    const double rate = proc.hostRate.load();
    if (std::abs (rate - seenRate) > 0.5) { seenRate = rate; mixAn.setSampleRate (rate); refAn.setSampleRate (rate); }

    const int rv = proc.resetVersion.load();
    if (rv != seenResetVersion) { seenResetVersion = rv; mixAn.reset(); refAn.reset(); }

    const int v = proc.refVersion.load();
    if (v != seenRefVersion)
    {
        seenRefVersion = v;
        auto newRef = proc.getRef();
        if (newRef != ref) refAn.reset();
        ref = newRef;
        wave.ref = ref;
        wave.error = proc.getLoadError();
    }
    wave.loading = proc.loading.load();

    int got;
    while ((got = proc.mixFeed.pull (scratch.data(), (int) scratch.size())) > 0) mixAn.feed (scratch.data(), got);
    while ((got = proc.refFeed.pull (scratch.data(), (int) scratch.size())) > 0) refAn.feed (scratch.data(), got);

    const int mode = proc.avgMode.load();
    spectrum.freqs = mixAn.frequencies();
    spectrum.haveMix = mixAn.curveDb (mode, spectrum.mixCurve);
    spectrum.haveRef = ref != nullptr && refAn.curveDb (mode, spectrum.refCurve);

    std::array<float, 7> mb {}, rb {};
    bands.valid = ref != nullptr && mixAn.bandsDb (mode, mb) && refAn.bandsDb (mode, rb) && mixAn.frameCount() >= 20 && refAn.frameCount() >= 20;
    if (bands.valid) for (size_t b = 0; b < 7; ++b) bands.diff[b] = mb[b] - rb[b];

    const bool onRef = abButton.getToggleState();
    abButton.setButtonText (onRef ? juce::String ("Hearing: REFERENCE  -  click for your mix")
                                  : juce::String ("Hearing: YOUR MIX  -  click for reference"));
    updateTips();
    repaint();
}

// ---- drag & drop ----
bool ReferenceLabEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files) if (ReferenceLabProcessor::isAudioFile (f)) return true;
    return false;
}
void ReferenceLabEditor::fileDragEnter (const juce::StringArray&, int, int) { wave.dragOver = true; wave.repaint(); }
void ReferenceLabEditor::fileDragExit (const juce::StringArray&) { wave.dragOver = false; wave.repaint(); }
void ReferenceLabEditor::filesDropped (const juce::StringArray& files, int, int)
{
    wave.dragOver = false;
    for (auto& f : files)
        if (ReferenceLabProcessor::isAudioFile (f)) { proc.loadReference (juce::File (f)); break; }
    wave.repaint();
}
