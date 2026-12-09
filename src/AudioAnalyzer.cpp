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
#include <pulse/simple.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

static const unsigned int   SAMPLE_RATE     = 48000;
static const unsigned int   FRAME_SIZE      = 1024;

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

AudioAnalyzer::AudioAnalyzer(const std::string& source, float gain, ColorSink sink)
{
    this->source    = source;
    this->gain      = gain;
    this->sink      = sink;
    this->running   = false;

    pa_sample_spec spec;

    spec.format     = PA_SAMPLE_FLOAT32LE;
    spec.rate       = SAMPLE_RATE;
    spec.channels   = 1;

    pa_simple* stream = nullptr;
    int        pulse_error = 0;

    stream = pa_simple_new(nullptr, "OpenRGB Magic Home", PA_STREAM_RECORD, source.c_str(),
                           "audio reactivity", &spec, nullptr, nullptr, &pulse_error);

    if(stream == nullptr)
    {
        error = std::string("cannot open audio device: ") + pa_strerror(pulse_error);
        return;
    }

    /*-----------------------------------------------------*\
    | Hand the stream to the worker through a small capture |
    | so the constructor stays simple.                      |
    \*-----------------------------------------------------*/
    running = true;

    thread = std::thread([this, stream]()
    {
        std::vector<float> samples(FRAME_SIZE, 0.0f);
        int read_error = 0;

        while(running)
        {
            if(pa_simple_read(stream, samples.data(), samples.size() * sizeof(float), &read_error) < 0)
            {
                std::lock_guard<std::mutex> lock(error_mutex);
                error   = std::string("audio read failed: ") + pa_strerror(read_error);
                running = false;
                break;
            }

            Process(samples.data());
        }

        pa_simple_free(stream);
    });
}

AudioAnalyzer::~AudioAnalyzer()
{
    running = false;

    if(thread.joinable())
    {
        thread.join();
    }
}

bool AudioAnalyzer::IsRunning()
{
    return(running);
}

void AudioAnalyzer::SetGain(float new_gain)
{
    gain = new_gain;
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
