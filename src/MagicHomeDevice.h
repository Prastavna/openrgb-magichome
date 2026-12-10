/*---------------------------------------------------------*\
| MagicHomeDevice.h                                         |
|                                                           |
|   TCP client for Zengge / Magic Home LED controllers.     |
|   Protocol: 3 byte and 7 byte packets on TCP port 5577.    |
|                                                           |
|   This file is part of the OpenRGB Magic Home Plugin      |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

class MagicHomeDevice
{
public:
    MagicHomeDevice(const std::string& host, uint16_t port, const std::string& color_order);
    ~MagicHomeDevice();

    /*-----------------------------------------------------*\
    | Queue a colour for transmission. Never blocks.        |
    \*-----------------------------------------------------*/
    void                    SetColor(unsigned char red, unsigned char green, unsigned char blue);

    std::string             GetLocation();
    bool                    IsColorOrderValid();

private:
    void                    Worker();
    bool                    Connect();
    void                    Disconnect();
    bool                    Send(const unsigned char* data, std::size_t length);
    bool                    ParseColorOrder(const std::string& order);

    /*-----------------------------------------------------*\
    | Blocking single transaction. Only the worker thread    |
    | may call this, because it owns the socket state.       |
    \*-----------------------------------------------------*/
    bool                    WriteColor(unsigned char red, unsigned char green, unsigned char blue);

    std::string             host;
    uint16_t                port;

    /*-----------------------------------------------------*\
    | Channel order. Some controllers wire the first data    |
    | byte to green instead of red.                         |
    \*-----------------------------------------------------*/
    unsigned char           channel_map[3]  = { 0, 1, 2 };
    bool                    color_order_ok  = true;

    std::mutex              mutex;
    std::condition_variable condition;

    unsigned char           pending[3]      = { 0, 0, 0 };
    bool                    pending_dirty   = false;
    bool                    running         = true;

    std::thread             worker;
    int                     fd              = -1;
    std::mutex              io_mutex;
};
