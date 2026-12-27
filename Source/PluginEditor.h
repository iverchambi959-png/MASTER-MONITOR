#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginProcessor.h"

class MasterMonitorEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MasterMonitorEditor (MasterMonitorProcessor&);
    ~MasterMonitorEditor() override;
    void resized() override;

private:
    static constexpr int fftOrder = 12, fftSize = 1 << fftOrder, points = 240;

    juce::WebBrowserComponent::Options makeOptions();
    std::optional<juce::WebBrowserComponent::Resource> getResource (const juce::String& url);
    void timerCallback() override;
    void analyseSpectrum();
    bool detectResonance() const;
    void applyView (int view);
    int currentView() const;

    MasterMonitorProcessor& processor;

    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, fftSize * 2> fftData {};
    std::array<float, fftSize / 2 + 1> binPower {};
    std::array<float, points> spectrum {};
    int resonanceHold = 0;

    juce::WebBrowserComponent web;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MasterMonitorEditor)
};
