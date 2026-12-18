#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"

namespace rl
{
    const juce::Colour bg (0xff141519), panel (0xff1c1e24), line (0xff2e313a), ink (0xffeceae6),
                       mute (0xff9b9ea8), mix (0xffff5a3c), refCol (0xff2f9bff);
    inline juce::Font font (float size, bool bold = false)
    {
        auto o = juce::FontOptions (size);
        return juce::Font (bold ? o.withStyle ("Bold") : o);
    }
}

// Reference waveform: drop zone, playhead, drag to loop.
class WaveView : public juce::Component
{
public:
    explicit WaveView (ReferenceLabProcessor& p) : proc (p) {}
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    std::shared_ptr<RefData> ref;
    bool dragOver = false, loading = false;
    juce::String error;

private:
    double xToSec (float x) const;
    ReferenceLabProcessor& proc;
    double dragStartSec = -1;
    bool dragged = false;
};

// Tonal balance curves: your mix vs the reference.
class SpectrumView : public juce::Component
{
public:
    void paint (juce::Graphics&) override;
    std::array<float, SpectrumAnalyser::nPoints> mixCurve {}, refCurve {}, freqs {};
    bool haveMix = false, haveRef = false;
};

// Seven named bands: how much heavier/lighter your mix is.
class BandsView : public juce::Component
{
public:
    void paint (juce::Graphics&) override;
    std::array<float, 7> diff {};
    bool valid = false;
};

class ReferenceLabEditor : public juce::AudioProcessorEditor,
                           public juce::FileDragAndDropTarget,
                           private juce::Timer
{
public:
    explicit ReferenceLabEditor (ReferenceLabProcessor&);
    ~ReferenceLabEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;

    void timerCallback() override; // public so the test harness can drive it

private:
    struct Tip { float weight; juce::String tag, head, body; };
    void updateTips();
    void drawMeters (juce::Graphics&, juce::Rectangle<int>);
    void drawTips (juce::Graphics&, juce::Rectangle<int>);

    ReferenceLabProcessor& proc;
    juce::LookAndFeel_V4 lnf;

    juce::TextButton abButton, loadButton { "Load reference" }, resetButton { "Reset meters" };
    juce::ToggleButton matchButton { "Level match" };
    juce::Slider trimSlider;
    juce::ComboBox modeBox, avgBox;
    juce::Label trimLabel { {}, "Ref trim" };

    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    std::unique_ptr<BA> abAttach, matchAttach;
    std::unique_ptr<SA> trimAttach;
    std::unique_ptr<CA> modeAttach;

    WaveView wave;
    SpectrumView spectrum;
    BandsView bands;

    SpectrumAnalyser mixAn, refAn;
    std::vector<float> scratch;
    std::unique_ptr<juce::FileChooser> chooser;
    std::shared_ptr<RefData> ref;
    int seenRefVersion = -1, seenResetVersion = -1;
    double seenRate = 0;
    std::vector<Tip> tips;
    juce::Rectangle<int> metersArea, tipsArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReferenceLabEditor)
};
