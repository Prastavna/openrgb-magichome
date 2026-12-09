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
#include <functional>
#include <mutex>
#include <string>
#include <thread>

class AudioAnalyzer
{
public:
    typedef std::function<void(unsigned char, unsigned char, unsigned char)> ColorSink;

    AudioAnalyzer(const std::string& source, float gain, ColorSink sink);
    ~AudioAnalyzer();

    void                    SetGain(float new_gain);

    bool                    IsRunning();
    std::string             GetError();

private:
    void                    Worker();
    void                    Process(const float* samples);

    std::string             source;
    std::atomic<float>      gain;

    ColorSink               sink;

    std::atomic<bool>       running;
    std::thread             thread;

    float                   smooth_level    = 0.0f;

    std::mutex              error_mutex;
    std::string             error;
};
