#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
const char* const gainIds[4] = { "gain0", "gain1", "gain2", "gain3" };
}

MasterMonitorProcessor::MasterMonitorProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
}

juce::AudioProcessorValueTreeState::ParameterLayout MasterMonitorProcessor::createLayout()
{
    using Float = juce::AudioParameterFloat;
    using Range = juce::NormalisableRange<float>;
    juce::AudioProcessorValueTreeState::ParameterLayout p;
    const char* names[4] = { "Graves", "Medios", "Medios Altos", "Brillo" };

    for (int i = 0; i < 4; ++i)
        p.add (std::make_unique<Float> (juce::ParameterID { gainIds[i], 1 }, names[i],
                                        Range (-6.0f, 6.0f, 0.1f), 0.0f));

    p.add (std::make_unique<Float> (juce::ParameterID { "drive", 1 }, "Drive / Sat", Range (0.0f, 12.0f, 0.1f), 0.0f));
    p.add (std::make_unique<Float> (juce::ParameterID { "ceiling", 1 }, "Ceiling", Range (-2.0f, -0.1f, 0.1f), -0.3f));
    p.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "hard", 1 }, "Clip Hard", false));
    p.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "preset", 1 }, "Preset",
        juce::StringArray { "Urbano / Streaming -8", "Pop / Modern -9", "Club / EDM -7", "Mastering -14" }, 0));
    p.add (std::make_unique<Float> (juce::ParameterID { "decay", 1 }, "Caida espectro", Range (6.0f, 60.0f, 1.0f), 24.0f));
    return p;
}

bool MasterMonitorProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void MasterMonitorProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) samplesPerBlock, 2 };
    using Type = juce::dsp::LinkwitzRileyFilterType;

    auto setup = [&spec] (Filter& f, float hz, Type type)
    {
        f.prepare (spec);
        f.setType (type);
        f.setCutoffFrequency (hz);
        f.reset();
    };
    setup (splitMid, 1500.0f, Type::lowpass);
    setup (splitLow, 150.0f, Type::lowpass);
    setup (splitHigh, 5000.0f, Type::lowpass);
    setup (allpassForLow, 5000.0f, Type::allpass);  // compensación de fase
    setup (allpassForHigh, 150.0f, Type::allpass);

    for (int i = 0; i < 4; ++i)
    {
        bandGain[(size_t) i].reset (sampleRate, 0.02);
        bandGain[(size_t) i].setCurrentAndTargetValue (
            juce::Decibels::decibelsToGain (apvts.getRawParameterValue (gainIds[i])->load()));
    }
    driveDb.reset (sampleRate, 0.02);
    ceilingDb.reset (sampleRate, 0.02);
    driveDb.setCurrentAndTargetValue (apvts.getRawParameterValue ("drive")->load());
    ceilingDb.setCurrentAndTargetValue (apvts.getRawParameterValue ("ceiling")->load());

    oversampler.initProcessing ((size_t) samplesPerBlock);
    oversampler.reset();
    limiter.prepare (sampleRate);
    loudness.prepare (sampleRate);
    smoothing = 1.0 - std::exp (-1.0 / (0.3 * sampleRate));
    dcCoeff = (float) std::exp (-juce::MathConstants<double>::twoPi * 5.0 / sampleRate);
    dcX[0] = dcX[1] = dcY[0] = dcY[1] = 0.0f;
    setLatencySamples ((int) std::lround (oversampler.getLatencyInSamples()) + limiter.getLatency());
    clearMeters();
}

void MasterMonitorProcessor::clearMeters()
{
    loudness.reset();
    for (auto& t : outputTruePeak) t.reset();
    ll.fill (0); rr.fill (0); lr.fill (0); power.fill (0);
    midPower = sidePower = 0;
    maxSample = maxTrue = 0;
}

void MasterMonitorProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (buffer.getNumChannels() < 2 || n == 0) return;
    if (resetRequested.exchange (false)) clearMeters();

    for (int i = 0; i < 4; ++i)
        bandGain[(size_t) i].setTargetValue (
            juce::Decibels::decibelsToGain (apvts.getRawParameterValue (gainIds[i])->load()));
    driveDb.setTargetValue (apvts.getRawParameterValue ("drive")->load());
    ceilingDb.setTargetValue (apvts.getRawParameterValue ("ceiling")->load());
    const bool hard = apvts.getRawParameterValue ("hard")->load() > 0.5f;

    float* left = buffer.getWritePointer (0);
    float* right = buffer.getWritePointer (1);

    // 1) Cuatro bandas Linkwitz-Riley con ganancia, medidas después del EQ
    for (int s = 0; s < n; ++s)
    {
        float band[2][4];
        for (int ch = 0; ch < 2; ++ch)
        {
            const float x = ch == 0 ? left[s] : right[s];
            float low, high;
            splitMid.processSample (ch, x, low, high);
            low = allpassForLow.processSample (ch, low);
            high = allpassForHigh.processSample (ch, high);
            splitLow.processSample (ch, low, band[ch][0], band[ch][1]);
            splitHigh.processSample (ch, high, band[ch][2], band[ch][3]);
        }

        float outL = 0, outR = 0;
        for (size_t b = 0; b < 4; ++b)
        {
            const float g = bandGain[b].getNextValue();
            const float l = band[0][b] * g, r = band[1][b] * g;
            outL += l;
            outR += r;
            ll[b] += smoothing * ((double) l * l - ll[b]);
            rr[b] += smoothing * ((double) r * r - rr[b]);
            lr[b] += smoothing * ((double) l * r - lr[b]);
            power[b] = 0.5 * (ll[b] + rr[b]);
        }
        left[s] = outL;
        right[s] = outR;
    }

    // 2) Saturación y clipper a 4x
    juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), 2, (size_t) n);
    auto up = oversampler.processSamplesUp (block);
    float drive = 0, ceilingGain = 1, driveGain = 1, clipDb = 0;

    for (size_t s = 0; s < up.getNumSamples(); ++s)
    {
        if ((s & 3) == 0)
        {
            const float db = driveDb.getNextValue();
            drive = db / 12.0f;
            driveGain = juce::Decibels::decibelsToGain (db);
            ceilingGain = juce::Decibels::decibelsToGain (ceilingDb.getNextValue());
        }
        for (size_t ch = 0; ch < 2; ++ch)
        {
            float* data = up.getChannelPointer (ch);
            const float driven = std::abs (data[s] * driveGain);
            data[s] = mm::saturateAndClip (data[s], driveGain, drive, ceilingGain, hard);
            if (driven > ceilingGain * (hard ? 1.0f : 0.7f))
                clipDb = juce::jmax (clipDb, mm::toDb (driven) - mm::toDb (std::abs (data[s])));
        }
    }
    oversampler.processSamplesDown (block);

    // 3) Filtro DC, limitador true-peak y medición de la salida real
    const float ceiling = juce::Decibels::decibelsToGain (ceilingDb.getCurrentValue());
    float minGain = 1.0f, peakL = 0, peakR = 0;
    int pos = meters.ringPos.load (std::memory_order_relaxed);

    for (int s = 0; s < n; ++s)
    {
        float v[2] = { left[s], right[s] };
        for (int ch = 0; ch < 2; ++ch)
        {
            const float y = v[ch] - dcX[ch] + dcCoeff * dcY[ch];
            dcX[ch] = v[ch];
            dcY[ch] = v[ch] = y;
        }
        minGain = juce::jmin (minGain, limiter.process (v[0], v[1], ceiling));
        const float l = left[s] = v[0];
        const float r = right[s] = v[1];

        peakL = juce::jmax (peakL, std::abs (l));
        peakR = juce::jmax (peakR, std::abs (r));
        maxTrue = juce::jmax (maxTrue, outputTruePeak[0].push (l), outputTruePeak[1].push (r));
        loudness.push (l, r);

        const double mid = 0.5 * (l + r), side = 0.5 * (l - r);
        midPower += smoothing * (mid * mid - midPower);
        sidePower += smoothing * (side * side - sidePower);

        meters.ringL[(size_t) pos].store (l, std::memory_order_relaxed);
        meters.ringR[(size_t) pos].store (r, std::memory_order_relaxed);
        pos = (pos + 1) % ringSize;
    }
    meters.ringPos.store (pos);

    maxSample = juce::jmax (maxSample, peakL, peakR);
    meters.shortTerm = loudness.shortTerm;
    meters.integrated = loudness.integrated;
    meters.maxPeak = mm::toDb (maxSample);
    meters.truePeak = mm::toDb (maxTrue);
    meters.nowPeakL = mm::toDb (peakL);
    meters.nowPeakR = mm::toDb (peakR);
    meters.reductionDb = clipDb - mm::toDb (minGain);

    for (size_t b = 0; b < 4; ++b)
    {
        meters.bandDb[b] = mm::powerToDb (power[b]);
        const double denom = std::sqrt (ll[b] * rr[b]);
        meters.correlation[b] = denom > 1.0e-9 ? (float) juce::jlimit (-1.0, 1.0, lr[b] / denom)
                                               : (power[b] > 1.0e-7 ? 0.0f : 1.0f);
    }
    meters.width = midPower + sidePower > 1.0e-9
                       ? (float) juce::jmin (200.0, 100.0 * std::sqrt (sidePower / juce::jmax (midPower, 1.0e-12)))
                       : 0.0f;
}

void MasterMonitorProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void MasterMonitorProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* MasterMonitorProcessor::createEditor() { return new MasterMonitorEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MasterMonitorProcessor(); }
