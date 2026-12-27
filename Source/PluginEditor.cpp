#include "PluginEditor.h"
#include <BinaryData.h>

namespace
{
float pointFrequency (int i, int total) { return 20.0f * std::pow (1000.0f, (float) i / (float) (total - 1)); }
}

MasterMonitorEditor::MasterMonitorEditor (MasterMonitorProcessor& p)
    : AudioProcessorEditor (p), processor (p), web (makeOptions())
{
    spectrum.fill (-120.0f);
    addAndMakeVisible (web);
    setResizable (true, true);
    applyView (currentView());
    web.goToURL (juce::WebBrowserComponent::getResourceProviderRoot());
    startTimerHz (60);
}

MasterMonitorEditor::~MasterMonitorEditor() { stopTimer(); }

void MasterMonitorEditor::resized() { web.setBounds (getLocalBounds()); }

int MasterMonitorEditor::currentView() const
{
    return juce::jlimit (0, 3, (int) processor.apvts.state.getProperty ("view", 1));
}

void MasterMonitorEditor::applyView (int view)
{
    processor.apvts.state.setProperty ("view", view, nullptr);
    const int w = view == 0 ? 600 : 1280; // tamaño de diseño
    const int h = 720;
    getConstrainer()->setFixedAspectRatio ((double) w / h);
    setResizeLimits (w / 2, h / 2, w * 2, h * 2);
    getConstrainer()->setFixedAspectRatio ((double) w / h);
    setSize (w * 7 / 8, h * 7 / 8);
}

juce::WebBrowserComponent::Options MasterMonitorEditor::makeOptions()
{
    using Options = juce::WebBrowserComponent::Options;

    auto idOf = [] (const juce::var& v) { return v.getProperty ("id", {}).toString(); };

    return Options{}
        .withBackend (Options::Backend::webview2)
        .withWinWebView2Options (Options::WinWebView2{}
            .withUserDataFolder (juce::File::getSpecialLocation (juce::File::tempDirectory)
                                     .getChildFile ("MasterMonitorWebView"))
            .withBackgroundColour (juce::Colour (0xff141413)))
        .withNativeIntegrationEnabled()
        .withResourceProvider ([this] (const juce::String& url) { return getResource (url); })
        // Gestos: permiten que el DAW grabe la automatización correctamente
        .withEventListener ("begin", [this, idOf] (const juce::var& v)
        {
            if (auto* param = processor.apvts.getParameter (idOf (v))) param->beginChangeGesture();
        })
        .withEventListener ("set", [this, idOf] (const juce::var& v)
        {
            if (auto* param = processor.apvts.getParameter (idOf (v)))
                param->setValueNotifyingHost (param->convertTo0to1 ((float) v.getProperty ("value", 0.0)));
        })
        .withEventListener ("end", [this, idOf] (const juce::var& v)
        {
            if (auto* param = processor.apvts.getParameter (idOf (v))) param->endChangeGesture();
        })
        .withEventListener ("reset", [this] (const juce::var&)
        {
            processor.requestReset();
            resonanceHold = 0;
        })
        .withEventListener ("view", [this] (const juce::var& v)
        {
            const int view = juce::jlimit (0, 3, (int) v.getProperty ("value", 1));
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MasterMonitorEditor> (this), view]
            {
                if (safe != nullptr) safe->applyView (view);
            });
        });
}

std::optional<juce::WebBrowserComponent::Resource> MasterMonitorEditor::getResource (const juce::String& url)
{
    if (url != "/" && url != "/index.html")
        return std::nullopt;

    const auto* data = reinterpret_cast<const std::byte*> (BinaryData::index_html);
    return juce::WebBrowserComponent::Resource {
        std::vector<std::byte> (data, data + BinaryData::index_htmlSize), "text/html" };
}

void MasterMonitorEditor::analyseSpectrum()
{
    auto& m = processor.meters;
    const int size = MasterMonitorProcessor::ringSize;
    const int start = (m.ringPos.load() - fftSize + size) % size;
    const double fs = processor.getSampleRate() > 0 ? processor.getSampleRate() : 48000.0;

    // Se promedia la potencia de L y R para no perder el contenido en contrafase
    binPower.fill (0.0f);
    for (auto* ring : { &m.ringL, &m.ringR })
    {
        fftData.fill (0.0f);
        for (int i = 0; i < fftSize; ++i)
            fftData[(size_t) i] = (*ring)[(size_t) ((start + i) % size)].load (std::memory_order_relaxed);

        window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
        fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

        for (size_t k = 0; k < binPower.size(); ++k)
        {
            const float amp = fftData[k] * 2.0f / (float) fftSize;
            binPower[k] += 0.5f * amp * amp;
        }
    }

    const float fall = processor.apvts.getRawParameterValue ("decay")->load() / 60.0f;
    const float binHz = (float) fs / (float) fftSize;
    const float halfStep = std::pow (1000.0f, 0.5f / (float) (points - 1));

    for (int i = 0; i < points; ++i)
    {
        const float f = pointFrequency (i, points);
        const float lo = f / halfStep / binHz, hi = f * halfStep / binHz;
        float p = 0.0f;

        if (hi - lo < 1.0f) // graves: interpolar entre bins
        {
            const float exact = juce::jlimit (0.0f, (float) (fftSize / 2 - 1), f / binHz);
            const int k = (int) exact;
            p = juce::jmap (exact - (float) k, binPower[(size_t) k], binPower[(size_t) k + 1]);
        }
        else
        {
            for (int k = (int) lo; k <= juce::jmin ((int) hi, fftSize / 2); ++k)
                p = juce::jmax (p, binPower[(size_t) k]);
        }

        const float db = mm::powerToDb (p);
        auto& s = spectrum[(size_t) i];
        s = db > s ? s + 0.6f * (db - s) : juce::jmax (db, s - fall);
    }
}

// Acumulación resonante cerca de un cruce: pico que sobresale > 9 dB de su entorno
bool MasterMonitorEditor::detectResonance() const
{
    const float perOctave = (float) (points - 1) / std::log2 (1000.0f);
    auto tilted = [this] (int i)
    {
        return spectrum[(size_t) i] + 4.5f * std::log2 (pointFrequency (i, points) / 1000.0f);
    };

    for (float crossover : { 150.0f, 1500.0f, 5000.0f })
    {
        const int centre = (int) (std::log2 (crossover / 20.0f) * perOctave);
        const int near = (int) (perOctave / 6.0f), wide = (int) perOctave;
        float local = 0.0f, around = 0.0f;
        int nl = 0, na = 0;

        for (int i = juce::jmax (0, centre - wide); i <= juce::jmin (points - 1, centre + wide); ++i)
        {
            around += tilted (i);
            ++na;
        }
        for (int c = centre - 2 * near; c <= centre + 2 * near; c += near)
        {
            float v = 0.0f;
            int count = 0;
            for (int i = juce::jmax (0, c - near); i <= juce::jmin (points - 1, c + near); ++i, ++count)
                v += tilted (i);
            v /= (float) juce::jmax (1, count);
            local = nl++ == 0 ? v : juce::jmax (local, v);
        }
        if (local > -55.0f && local - around / (float) na > 9.0f)
            return true;
    }
    return false;
}

void MasterMonitorEditor::timerCallback()
{
    analyseSpectrum();

    auto& m = processor.meters;
    auto value = [this] (const char* id) { return processor.apvts.getRawParameterValue (id)->load(); };
    const int view = currentView();
    const int preset = juce::jlimit (0, 3, (int) value ("preset"));

    // Curvas objetivo: dB de cada banda respecto al total (puntos de partida orientativos)
    static constexpr float curves[4][4] = { { -3.5f, -5.0f, -11.0f, -13.0f },
                                            { -5.0f, -4.5f, -10.0f, -12.0f },
                                            { -3.0f, -6.0f, -10.0f, -12.0f },
                                            { -5.5f, -4.0f, -10.5f, -13.0f } };
    static constexpr float targets[4] = { -8.0f, -9.0f, -7.0f, -14.0f };

    double total = 0.0;
    for (auto& b : m.bandDb) total += std::pow (10.0, b.load() / 10.0);
    const float totalDb = mm::powerToDb (total);
    const bool signal = totalDb > -60.0f;

    juce::Array<juce::var> bands, relative, targetCurve, correlation, gains;
    bool balanceOk = signal, monoOk = true, phaseClash = false, build = false;
    int previousExcess = 0;

    for (size_t i = 0; i < 4; ++i)
    {
        const float db = m.bandDb[i].load(), rel = db - totalDb, corr = m.correlation[i].load();
        const float delta = rel - curves[preset][i];
        bands.add (db);
        relative.add (rel);
        targetCurve.add (curves[preset][i]);
        correlation.add (corr);
        gains.add (processor.apvts.getRawParameterValue ("gain" + juce::String ((int) i))->load());

        if (signal && std::abs (delta) > 3.0f) balanceOk = false;
        const int excess = signal && delta > 2.5f ? 1 : 0;
        build = build || (excess == 1 && previousExcess == 1);
        previousExcess = excess;

        if (db > -60.0f)
        {
            if (corr < 0.2f) monoOk = false;
            if (corr < 0.2f && (i == 0 || i == 3)) phaseClash = true;
        }
    }

    if (signal && (build || detectResonance())) resonanceHold = 45; // ~0.75 s visible
    else if (resonanceHold > 0) --resonanceHold;

    const float lufs = m.integrated.load() > -100.0f ? m.integrated.load() : m.shortTerm.load();

    auto* o = new juce::DynamicObject();
    o->setProperty ("st", m.shortTerm.load());
    o->setProperty ("integ", m.integrated.load());
    o->setProperty ("maxPeak", m.maxPeak.load());
    o->setProperty ("truePeak", m.truePeak.load());
    o->setProperty ("peakL", m.nowPeakL.load());
    o->setProperty ("peakR", m.nowPeakR.load());
    o->setProperty ("bands", bands);
    o->setProperty ("rel", relative);
    o->setProperty ("curve", targetCurve);
    o->setProperty ("corr", correlation);
    o->setProperty ("gains", gains);
    o->setProperty ("width", m.width.load());
    o->setProperty ("gr", m.reductionDb.load());
    o->setProperty ("drive", value ("drive"));
    o->setProperty ("ceiling", value ("ceiling"));
    o->setProperty ("hard", value ("hard") > 0.5f);
    o->setProperty ("preset", preset);
    o->setProperty ("decay", value ("decay"));
    o->setProperty ("view", view);
    o->setProperty ("tpOk", m.truePeak.load() <= -0.05f);
    o->setProperty ("loudOk", std::abs (lufs - targets[preset]) <= 1.0f);
    o->setProperty ("balOk", balanceOk);
    o->setProperty ("monoOk", monoOk);
    o->setProperty ("clash", phaseClash || resonanceHold > 0);
    o->setProperty ("signal", signal);

    const int size = MasterMonitorProcessor::ringSize;
    const int end = m.ringPos.load();
    juce::Array<juce::var> scope;
    for (int i = 0; i < 384; ++i)
    {
        const auto k = (size_t) ((end - 768 + i * 2 + size) % size);
        scope.add (m.ringL[k].load (std::memory_order_relaxed));
        scope.add (m.ringR[k].load (std::memory_order_relaxed));
    }
    o->setProperty ("scope", scope);

    if (view == 3)
    {
        juce::Array<juce::var> s;
        for (float v : spectrum) s.add (v);
        o->setProperty ("spec", s);
    }

    web.emitEventIfBrowserIsVisible ("frame", juce::var (o));
}
