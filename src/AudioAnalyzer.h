/*---------------------------------------------------------*\
| AudioAnalyzer.h                                           |
|                                                           |
|   Captures audio from PulseAudio / PipeWire and converts  |
|   it into a single colour: pitch becomes hue, volume      |
|   becomes brightness.                                     |
|                                                           |
|   This file is part of the OpenRGB Magic Home Plugin      |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct pa_context;
struct pa_stream;
struct pa_threaded_mainloop;

class AudioAnalyzer
{
public:
    typedef std::function<void(unsigned char, unsigned char, unsigned char)> ColorSink;
    typedef std::function<void()> FailureCallback;

    AudioAnalyzer(const std::string& source, float gain, ColorSink sink, FailureCallback failure);
    ~AudioAnalyzer();

    void                    SetGain(float new_gain);

    bool                    IsRunning();
    std::string             GetError();

private:
    static void             ContextStateCallback(pa_context* context, void* userdata);
    static void             StreamStateCallback(pa_stream* stream, void* userdata);
    static void             StreamReadCallback(pa_stream* stream, std::size_t length, void* userdata);

    void                    Process(const float* samples);
    void                    Fail(const std::string& message);
    void                    Cleanup();

    std::string             source;
    std::atomic<float>      gain;

    ColorSink               sink;
    FailureCallback         failure;

    std::atomic<bool>       running;
    std::atomic<bool>       setup_failed;

    /*-----------------------------------------------------*\
    | Fragments arrive in arbitrary sizes. Accumulate them   |
    | into one analysis frame on the audio thread.           |
    \*-----------------------------------------------------*/
    std::vector<float>      frame;
    std::size_t             frame_fill      = 0;

    float                   smooth_level    = 0.0f;

    std::mutex              error_mutex;
    std::string             error;

    pa_threaded_mainloop*   mainloop        = nullptr;
    pa_context*             context         = nullptr;
    pa_stream*              stream          = nullptr;
};
