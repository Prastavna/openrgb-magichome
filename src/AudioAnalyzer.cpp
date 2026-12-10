/*---------------------------------------------------------*\
| AudioAnalyzer.cpp                                         |
|                                                           |
|   Captures audio from PulseAudio / PipeWire and converts  |
|   it into a single colour: pitch becomes hue, volume      |
|   becomes brightness.                                     |
|                                                           |
|   This file is part of the OpenRGB Magic Home Plugin      |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "AudioAnalyzer.h"

#include <pulse/error.h>
#include <pulse/pulseaudio.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

static const unsigned int   SAMPLE_RATE     = 48000;
static const unsigned int   FRAME_SIZE      = 1024;

static_assert(FRAME_SIZE >= 4,              "frame must hold at least two FFT stages");
static_assert((FRAME_SIZE & (FRAME_SIZE - 1)) == 0, "frame must be a power of two for the FFT");
static_assert(FRAME_SIZE <= SAMPLE_RATE,    "frame cannot exceed the sample rate");

static const float          GAIN_MIN        = 0.1f;
static const float          GAIN_MAX        = 5.0f;

/*---------------------------------------------------------*\
| Pitch window, in Hz. Below and above this range the hue   |
| stays at the end of the scale.                            |
\*---------------------------------------------------------*/
static const float          PITCH_LOW_HZ    = 90.0f;
static const float          PITCH_HIGH_HZ   = 2000.0f;

/*---------------------------------------------------------*\
| Volume window, in dBFS. Quieter frames are treated as     |
| silence.                                                  |
\*---------------------------------------------------------*/
static const float          LEVEL_FLOOR_DB  = -60.0f;
static const float          LEVEL_CEIL_DB   = -12.0f;

static void FFT(std::vector<float>& real, std::vector<float>& imag)
{
    std::size_t size = real.size();

    for(std::size_t index = 1, reversed = 0; index < size; index++)
    {
        std::size_t bit = size >> 1;

        for(; reversed & bit; bit >>= 1)
        {
            reversed ^= bit;
        }

        reversed ^= bit;

        if(index < reversed)
        {
            std::swap(real[index], real[reversed]);
            std::swap(imag[index], imag[reversed]);
        }
    }

    for(std::size_t length = 2; length <= size; length <<= 1)
    {
        double angle    = -2.0 * M_PI / (double)length;
        float  step_r   = (float)cos(angle);
        float  step_i   = (float)sin(angle);

        for(std::size_t start = 0; start < size; start += length)
        {
            float weight_r = 1.0f;
            float weight_i = 0.0f;

            for(std::size_t offset = 0; offset < length / 2; offset++)
            {
                float even_r = real[start + offset];
                float even_i = imag[start + offset];

                float odd_r  = real[start + offset + length / 2] * weight_r - imag[start + offset + length / 2] * weight_i;
                float odd_i  = real[start + offset + length / 2] * weight_i + imag[start + offset + length / 2] * weight_r;

                real[start + offset]                = even_r + odd_r;
                imag[start + offset]                = even_i + odd_i;
                real[start + offset + length / 2]   = even_r - odd_r;
                imag[start + offset + length / 2]   = even_i - odd_i;

                float next_r = weight_r * step_r - weight_i * step_i;
                weight_i     = weight_r * step_i + weight_i * step_r;
                weight_r     = next_r;
            }
        }
    }
}

/*---------------------------------------------------------*\
| HSV to RGB, hue in degrees, saturation and value in 0..1  |
\*---------------------------------------------------------*/
static void HSVToRGB(float hue, float saturation, float value,
                     unsigned char& red, unsigned char& green, unsigned char& blue)
{
    float chroma  = value * saturation;
    float section = hue / 60.0f;
    float second  = chroma * (1.0f - std::fabs(std::fmod(section, 2.0f) - 1.0f));
    float offset  = value - chroma;

    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;

    if(section < 1.0f)      { r = chroma; g = second; }
    else if(section < 2.0f) { r = second; g = chroma; }
    else if(section < 3.0f) { g = chroma; b = second; }
    else if(section < 4.0f) { g = second; b = chroma; }
    else if(section < 5.0f) { r = second; b = chroma; }
    else                    { r = chroma; b = second; }

    red   = (unsigned char)std::clamp((r + offset) * 255.0f, 0.0f, 255.0f);
    green = (unsigned char)std::clamp((g + offset) * 255.0f, 0.0f, 255.0f);
    blue  = (unsigned char)std::clamp((b + offset) * 255.0f, 0.0f, 255.0f);
}

AudioAnalyzer::AudioAnalyzer(const std::string& source, float gain, ColorSink sink, FailureCallback failure)
{
    this->source        = source;
    this->gain          = std::clamp(gain, GAIN_MIN, GAIN_MAX);
    this->sink          = sink;
    this->failure       = failure;
    this->running       = false;
    this->setup_failed  = false;
    this->frame.assign(FRAME_SIZE, 0.0f);

    mainloop = pa_threaded_mainloop_new();

    if(mainloop == nullptr)
    {
        error = "cannot create audio mainloop";
        return;
    }

    if(pa_threaded_mainloop_start(mainloop) < 0)
    {
        error = "cannot start audio mainloop";
        pa_threaded_mainloop_free(mainloop);
        mainloop = nullptr;
        return;
    }

    pa_threaded_mainloop_lock(mainloop);

    pa_context* new_context = pa_context_new(pa_threaded_mainloop_get_api(mainloop), "OpenRGB Magic Home");

    if(new_context == nullptr)
    {
        error = "cannot create audio context";
        pa_threaded_mainloop_unlock(mainloop);
        Cleanup();
        return;
    }

    context = new_context;

    pa_context_set_state_callback(context, &AudioAnalyzer::ContextStateCallback, this);

    if(pa_context_connect(context, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0)
    {
        error = std::string("cannot connect to audio server: ") + pa_strerror(pa_context_errno(context));
        pa_threaded_mainloop_unlock(mainloop);
        Cleanup();
        return;
    }

    while(!setup_failed)
    {
        pa_context_state_t state = pa_context_get_state(context);

        if(state == PA_CONTEXT_READY)
        {
            break;
        }

        if(state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED)
        {
            setup_failed = true;
            break;
        }

        pa_threaded_mainloop_wait(mainloop);
    }

    if(setup_failed)
    {
        if(error.empty())
        {
            error = std::string("audio server unavailable: ") + pa_strerror(pa_context_errno(context));
        }

        pa_threaded_mainloop_unlock(mainloop);
        Cleanup();
        return;
    }

    pa_sample_spec spec;

    spec.format     = PA_SAMPLE_FLOAT32LE;
    spec.rate       = SAMPLE_RATE;
    spec.channels   = 1;

    stream = pa_stream_new(context, "audio reactivity", &spec, nullptr);

    if(stream == nullptr)
    {
        error = std::string("cannot create audio stream: ") + pa_strerror(pa_context_errno(context));
        pa_threaded_mainloop_unlock(mainloop);
        Cleanup();
        return;
    }

    pa_stream_set_state_callback(stream, &AudioAnalyzer::StreamStateCallback, this);
    pa_stream_set_read_callback(stream, &AudioAnalyzer::StreamReadCallback, this);

    pa_buffer_attr attributes;

    attributes.maxlength = (std::uint32_t)-1;
    attributes.tlength   = (std::uint32_t)-1;
    attributes.prebuf    = (std::uint32_t)-1;
    attributes.minreq    = (std::uint32_t)-1;
    attributes.fragsize  = (std::uint32_t)(FRAME_SIZE * sizeof(float));

    if(pa_stream_connect_record(stream, source.c_str(), &attributes, PA_STREAM_ADJUST_LATENCY) < 0)
    {
        error = std::string("cannot open audio device: ") + pa_strerror(pa_context_errno(context));
        pa_threaded_mainloop_unlock(mainloop);
        Cleanup();
        return;
    }

    while(!setup_failed)
    {
        pa_stream_state_t state = pa_stream_get_state(stream);

        if(state == PA_STREAM_READY)
        {
            break;
        }

        if(state == PA_STREAM_FAILED || state == PA_STREAM_TERMINATED)
        {
            setup_failed = true;
            break;
        }

        pa_threaded_mainloop_wait(mainloop);
    }

    if(setup_failed || pa_stream_get_state(stream) != PA_STREAM_READY)
    {
        if(error.empty())
        {
            error = std::string("cannot open audio device: ") + pa_strerror(pa_context_errno(context));
        }

        pa_threaded_mainloop_unlock(mainloop);
        Cleanup();
        return;
    }

    running = true;

    pa_threaded_mainloop_unlock(mainloop);
}

AudioAnalyzer::~AudioAnalyzer()
{
    Cleanup();
}

void AudioAnalyzer::ContextStateCallback(pa_context* context, void* userdata)
{
    AudioAnalyzer* analyzer = (AudioAnalyzer*)userdata;

    if(analyzer == nullptr)
    {
        return;
    }

    pa_context_state_t state = pa_context_get_state(context);

    if(state == PA_CONTEXT_READY)
    {
        pa_threaded_mainloop_signal(analyzer->mainloop, 0);
    }
    else if(state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED)
    {
        analyzer->setup_failed = true;

        {
            std::lock_guard<std::mutex> lock(analyzer->error_mutex);

            if(analyzer->error.empty())
            {
                analyzer->error = std::string("audio server unavailable: ") + pa_strerror(pa_context_errno(context));
            }
        }

        pa_threaded_mainloop_signal(analyzer->mainloop, 0);
    }
}

void AudioAnalyzer::StreamStateCallback(pa_stream* stream, void* userdata)
{
    AudioAnalyzer* analyzer = (AudioAnalyzer*)userdata;

    if(analyzer == nullptr)
    {
        return;
    }

    pa_stream_state_t state = pa_stream_get_state(stream);

    if(state == PA_STREAM_READY)
    {
        pa_threaded_mainloop_signal(analyzer->mainloop, 0);
    }
    else if(state == PA_STREAM_FAILED)
    {
        analyzer->setup_failed = true;

        {
            std::lock_guard<std::mutex> lock(analyzer->error_mutex);

            if(analyzer->error.empty())
            {
                analyzer->error = std::string("audio read failed: ") + pa_strerror(pa_context_errno(pa_stream_get_context(stream)));
            }
        }

        pa_threaded_mainloop_signal(analyzer->mainloop, 0);

        analyzer->Fail(analyzer->GetError());
    }
}

void AudioAnalyzer::StreamReadCallback(pa_stream* stream, std::size_t length, void* userdata)
{
    (void)length;

    AudioAnalyzer* analyzer = (AudioAnalyzer*)userdata;

    if(analyzer == nullptr)
    {
        return;
    }

    while(pa_stream_readable_size(stream) > 0)
    {
        const void* data    = nullptr;
        std::size_t bytes   = 0;

        if(pa_stream_peek(stream, &data, &bytes) < 0)
        {
            analyzer->Fail(std::string("audio read failed: ") + pa_strerror(pa_context_errno(pa_stream_get_context(stream))));
            return;
        }

        if(data == nullptr || bytes == 0)
        {
            /*---------------------------------------------*\
            | A hole in the stream. Drop it and continue.   |
            \*---------------------------------------------*/
            pa_stream_drop(stream);
            continue;
        }

        const float* samples = (const float*)data;
        std::size_t  count   = bytes / sizeof(float);

        for(std::size_t index = 0; index < count; index++)
        {
            analyzer->frame[analyzer->frame_fill++] = samples[index];

            if(analyzer->frame_fill == FRAME_SIZE)
            {
                analyzer->Process(analyzer->frame.data());
                analyzer->frame_fill = 0;
            }
        }

        pa_stream_drop(stream);
    }
}

void AudioAnalyzer::Fail(const std::string& message)
{
    {
        std::lock_guard<std::mutex> lock(error_mutex);

        if(error.empty())
        {
            error = message;
        }
    }

    bool was_running = running.exchange(false);

    if(mainloop != nullptr)
    {
        pa_threaded_mainloop_signal(mainloop, 0);
    }

    if(was_running && failure)
    {
        failure();
    }
}

void AudioAnalyzer::Cleanup()
{
    running = false;

    if(mainloop == nullptr)
    {
        return;
    }

    pa_threaded_mainloop_lock(mainloop);

    if(stream != nullptr)
    {
        pa_stream_set_read_callback(stream, nullptr, nullptr);
        pa_stream_set_state_callback(stream, nullptr, nullptr);
        pa_stream_disconnect(stream);
        pa_stream_unref(stream);
        stream = nullptr;
    }

    if(context != nullptr)
    {
        pa_context_set_state_callback(context, nullptr, nullptr);
        pa_context_disconnect(context);
        pa_context_unref(context);
        context = nullptr;
    }

    pa_threaded_mainloop_unlock(mainloop);

    /*-----------------------------------------------------*\
    | The mainloop thread polls instead of blocking in a     |
    | read, so this stop returns promptly even when the      |
    | source is suspended.                                   |
    \*-----------------------------------------------------*/
    pa_threaded_mainloop_stop(mainloop);
    pa_threaded_mainloop_free(mainloop);

    mainloop    = nullptr;
    frame_fill  = 0;
}

bool AudioAnalyzer::IsRunning()
{
    return(running);
}

void AudioAnalyzer::SetGain(float new_gain)
{
    gain = std::clamp(new_gain, GAIN_MIN, GAIN_MAX);
}

std::string AudioAnalyzer::GetError()
{
    std::lock_guard<std::mutex> lock(error_mutex);

    return(error);
}

void AudioAnalyzer::Process(const float* samples)
{
    /*-----------------------------------------------------*\
    | Volume first, from the raw signal                     |
    \*-----------------------------------------------------*/
    double energy = 0.0;

    for(unsigned int index = 0; index < FRAME_SIZE; index++)
    {
        energy += (double)samples[index] * (double)samples[index];
    }

    float rms  = (float)sqrt(energy / FRAME_SIZE);
    float dbfs = 20.0f * log10f(rms + 1e-7f);

    float level = (dbfs - LEVEL_FLOOR_DB) / (LEVEL_CEIL_DB - LEVEL_FLOOR_DB);
    level = std::clamp(level, 0.0f, 1.0f) * gain.load();

    if(!std::isfinite(level))
    {
        /*-------------------------------------------------*\
        | Discard a non-finite frame. Otherwise one frame   |
        | would poison the smoothed level for ever.         |
        \*-------------------------------------------------*/
        level       = 0.0f;
        smooth_level = 0.0f;
    }

    level = std::clamp(level, 0.0f, 1.0f);

    /*-----------------------------------------------------*\
    | Fast attack, slow release, so the bulb does not       |
    | flicker on every frame                                |
    \*-----------------------------------------------------*/
    if(level > smooth_level)
    {
        smooth_level = level;
    }
    else
    {
        smooth_level = smooth_level * 0.82f + level * 0.18f;
    }

    /*-----------------------------------------------------*\
    | Dominant frequency                                    |
    \*-----------------------------------------------------*/
    std::vector<float> real(FRAME_SIZE);
    std::vector<float> imag(FRAME_SIZE, 0.0f);

    for(unsigned int index = 0; index < FRAME_SIZE; index++)
    {
        float window = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * index / (FRAME_SIZE - 1));

        real[index]  = samples[index] * window;
    }

    FFT(real, imag);

    unsigned int bin_width   = SAMPLE_RATE / FRAME_SIZE;
    unsigned int low_bin     = (unsigned int)(PITCH_LOW_HZ / bin_width);
    unsigned int high_bin    = std::min((unsigned int)(PITCH_HIGH_HZ / bin_width), FRAME_SIZE / 2 - 2);

    unsigned int peak_bin    = low_bin;
    float        peak_power  = 0.0f;

    for(unsigned int bin = low_bin; bin <= high_bin; bin++)
    {
        float power = real[bin] * real[bin] + imag[bin] * imag[bin];

        if(power > peak_power)
        {
            peak_power = power;
            peak_bin   = bin;
        }
    }

    float frequency = (float)peak_bin * (float)bin_width;

    /*-----------------------------------------------------*\
    | Parabolic interpolation around the peak for a smoother |
    | pitch estimate                                        |
    \*-----------------------------------------------------*/
    if(peak_bin > low_bin && peak_bin < high_bin)
    {
        float left   = real[peak_bin - 1] * real[peak_bin - 1] + imag[peak_bin - 1] * imag[peak_bin - 1];
        float centre = peak_power;
        float right  = real[peak_bin + 1] * real[peak_bin + 1] + imag[peak_bin + 1] * imag[peak_bin + 1];

        float denominator = left - 2.0f * centre + right;

        if(std::fabs(denominator) > 1e-9f)
        {
            float shift = 0.5f * (left - right) / denominator;

            shift = std::clamp(shift, -0.5f, 0.5f);
            frequency = ((float)peak_bin + shift) * (float)bin_width;
        }
    }

    /*-----------------------------------------------------*\
    | Pitch to hue, logarithmic so low notes get room       |
    \*-----------------------------------------------------*/
    float ratio = logf(std::max(frequency, PITCH_LOW_HZ) / PITCH_LOW_HZ) /
                  logf(PITCH_HIGH_HZ / PITCH_LOW_HZ);

    ratio = std::clamp(ratio, 0.0f, 1.0f);

    float hue = ratio * 300.0f;
    float value = smooth_level;

    unsigned char red   = 0;
    unsigned char green = 0;
    unsigned char blue  = 0;

    if(value > 0.02f)
    {
        HSVToRGB(hue, 1.0f, value, red, green, blue);
    }

    if(sink)
    {
        sink(red, green, blue);
    }
}
