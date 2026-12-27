#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include "Dsp.h"

class MasterMonitorProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int ringSize = 8192;

    // Escrito por el hilo de audio, leído por la interfaz
    struct Meters
    {
        std::atomic<float> shortTerm { -120 }, integrated { -120 };
        std::atomic<float> maxPeak { -120 }, truePeak { -120 };
        std::atomic<float> nowPeakL { -120 }, nowPeakR { -120 };
        std::array<std::atomic<float>, 4> bandDb {}, correlation {};
        std::atomic<float> width { 0 }, reductionDb { 0 };
        std::array<std::atomic<float>, ringSize> ringL {}, ringR {};
        std::atomic<int> ringPos { 0 };
    };

    MasterMonitorProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Master Monitor Analog Edition"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    void requestReset() { resetRequested = true; }

    juce::AudioProcessorValueTreeState apvts;
    Meters meters;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void clearMeters();

    using Filter = juce::dsp::LinkwitzRileyFilter<float>;
    Filter splitMid, splitLow, splitHigh, allpassForLow, allpassForHigh;
    std::array<juce::SmoothedValue<float>, 4> bandGain;
    juce::SmoothedValue<float> driveDb, ceilingDb;

    juce::dsp::Oversampling<float> oversampler {
        2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true };

    mm::Loudness loudness;
    mm::TruePeakLimiter limiter;
    std::array<mm::TruePeak, 2> outputTruePeak;

    std::array<double, 4> ll {}, rr {}, lr {}, power {};
    double midPower = 0, sidePower = 0, smoothing = 0;
    float dcCoeff = 0.999f, dcX[2] {}, dcY[2] {};
    float maxSample = 0, maxTrue = 0;
    std::atomic<bool> resetRequested { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MasterMonitorProcessor)
};
