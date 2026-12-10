/*---------------------------------------------------------*\
| MagicHomeDevice.cpp                                       |
|                                                           |
|   TCP client for Zengge / Magic Home LED controllers.     |
|                                                           |
|   This file is part of the OpenRGB Magic Home Plugin      |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "MagicHomeDevice.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

/*---------------------------------------------------------*\
| Controller pacing. The controller accepts roughly 20 to   |
| 30 updates per second on a LAN. Slower hardware is not    |
| worth the bandwidth, faster floods the module.            |
\*---------------------------------------------------------*/
static const std::chrono::milliseconds  FRAME_INTERVAL(40);
static const int                        CONNECT_TIMEOUT_MS  = 700;
static const int                        SEND_TIMEOUT_S      = 1;
static const int                        SEND_TOTAL_TIMEOUT_MS = 3000;

MagicHomeDevice::MagicHomeDevice(const std::string& host, uint16_t port, const std::string& color_order)
{
    this->host  = host;
    this->port  = port;

    ParseColorOrder(color_order);

    worker      = std::thread(&MagicHomeDevice::Worker, this);
}

bool MagicHomeDevice::ParseColorOrder(const std::string& order)
{
    unsigned char parsed[3] = { 0, 1, 2 };

    if(order.size() != 3)
    {
        color_order_ok = false;
        return(false);
    }

    for(unsigned char channel = 0; channel < 3; channel++)
    {
        switch(order[channel])
        {
            case 'R': case 'r': parsed[channel] = 0; break;
            case 'G': case 'g': parsed[channel] = 1; break;
            case 'B': case 'b': parsed[channel] = 2; break;
            default:
                color_order_ok = false;
                return(false);
        }
    }

    /*-----------------------------------------------------*\
    | Reject duplicates such as "RRG"                       |
    \*-----------------------------------------------------*/
    for(unsigned char channel = 0; channel < 3; channel++)
    {
        for(unsigned char other = channel + 1; other < 3; other++)
        {
            if(parsed[channel] == parsed[other])
            {
                color_order_ok = false;
                return(false);
            }
        }
    }

    for(unsigned char channel = 0; channel < 3; channel++)
    {
        channel_map[channel] = parsed[channel];
    }

    return(true);
}

bool MagicHomeDevice::IsColorOrderValid()
{
    return(color_order_ok);
}

MagicHomeDevice::~MagicHomeDevice()
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        running = false;
    }

    condition.notify_all();

    if(worker.joinable())
    {
        worker.join();
    }

    Disconnect();
}

std::string MagicHomeDevice::GetLocation()
{
    return(host + ":" + std::to_string(port));
}

void MagicHomeDevice::SetColor(unsigned char red, unsigned char green, unsigned char blue)
{
    {
        std::lock_guard<std::mutex> lock(mutex);

        pending[0]      = red;
        pending[1]      = green;
        pending[2]      = blue;
        pending_dirty   = true;
    }

    condition.notify_one();
}

bool MagicHomeDevice::Connect()
{
    int socket_fd = socket(AF_INET, SOCK_STREAM, 0);

    if(socket_fd < 0)
    {
        return(false);
    }

    sockaddr_in address;
    memset(&address, 0, sizeof(address));

    address.sin_family  = AF_INET;
    address.sin_port    = htons(port);

    if(inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1)
    {
        close(socket_fd);
        return(false);
    }

    /*-----------------------------------------------------*\
    | Non blocking connect with a short timeout, so a       |
    | powered off controller cannot stall the worker.       |
    \*-----------------------------------------------------*/
    int flags = fcntl(socket_fd, F_GETFL, 0);
    fcntl(socket_fd, F_SETFL, flags | O_NONBLOCK);

    int result = connect(socket_fd, (sockaddr*)&address, sizeof(address));

    if(result < 0 && errno != EINPROGRESS)
    {
        close(socket_fd);
        return(false);
    }

    if(result < 0)
    {
        pollfd poll_fd;
        poll_fd.fd         = socket_fd;
        poll_fd.events     = POLLOUT;
        poll_fd.revents    = 0;

        if(poll(&poll_fd, 1, CONNECT_TIMEOUT_MS) <= 0)
        {
            close(socket_fd);
            return(false);
        }

        int socket_error = 0;
        socklen_t length = sizeof(socket_error);

        if(getsockopt(socket_fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) < 0 || socket_error != 0)
        {
            close(socket_fd);
            return(false);
        }
    }

    fcntl(socket_fd, F_SETFL, flags);

    timeval send_timeout;
    send_timeout.tv_sec     = SEND_TIMEOUT_S;
    send_timeout.tv_usec    = 0;

    int no_delay = 1;

    setsockopt(socket_fd, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout));
    setsockopt(socket_fd, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof(no_delay));

    fd = socket_fd;

    /*-----------------------------------------------------*\
    | Wake the controller. A module that was switched off   |
    | by its own app still accepts the power on packet.     |
    \*-----------------------------------------------------*/
    const unsigned char power_on[3] = { 0x71, 0x23, 0x0F };
    Send(power_on, sizeof(power_on));

    return(true);
}

void MagicHomeDevice::Disconnect()
{
    std::lock_guard<std::mutex> lock(io_mutex);

    if(fd >= 0)
    {
        close(fd);
        fd = -1;
    }
}

bool MagicHomeDevice::Send(const unsigned char* data, std::size_t length)
{
    std::lock_guard<std::mutex> lock(io_mutex);

    if(fd < 0)
    {
        return(false);
    }

    std::size_t sent = 0;

    /*-----------------------------------------------------*\
    | SO_SNDTIMEO bounds one send call. Bound the whole     |
    | retry loop too, so a peer that stops reading cannot   |
    | keep the worker here for ever.                        |
    \*-----------------------------------------------------*/
    std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(SEND_TOTAL_TIMEOUT_MS);

    while(sent < length)
    {
        ssize_t result = ::send(fd, data + sent, length - sent, MSG_NOSIGNAL);

        if(result <= 0)
        {
            bool retryable = (result < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK));

            if(retryable && std::chrono::steady_clock::now() < deadline)
            {
                continue;
            }

            close(fd);
            fd = -1;
            return(false);
        }

        sent += (std::size_t)result;
    }

    return(true);
}

bool MagicHomeDevice::WriteColor(unsigned char red, unsigned char green, unsigned char blue)
{
    /*-----------------------------------------------------*\
    | Only the worker calls this. The worker is also the    |
    | only thread that connects, sends, and disconnects.    |
    \*-----------------------------------------------------*/
    if(fd < 0 && !Connect())
    {
        return(false);
    }

    /*-----------------------------------------------------*\
    | 0x31 R G B W 0x0F 0x0F                                    |
    | W is zero because the controllers addressed here are   |
    | RGB only. The three colour bytes are reordered to the  |
    | wiring of the controller.                              |
    \*-----------------------------------------------------*/
    const unsigned char channel[3] = { red, green, blue };

    const unsigned char packet[7] = { 0x31, channel[channel_map[0]], channel[channel_map[1]], channel[channel_map[2]], 0x00, 0x0F, 0x0F };

    if(!Send(packet, sizeof(packet)))
    {
        return(false);
    }

    return(true);
}

void MagicHomeDevice::Worker()
{
    std::unique_lock<std::mutex> lock(mutex);

    while(running)
    {
        condition.wait_for(lock, FRAME_INTERVAL, [this] { return(!running || pending_dirty); });

        if(!running)
        {
            break;
        }

        /*-------------------------------------------------*\
        | Coalesce bursts. Only the newest colour matters.  |
        \*-------------------------------------------------*/
        unsigned char colour[3] = { pending[0], pending[1], pending[2] };
        pending_dirty           = false;

        lock.unlock();

        if(!WriteColor(colour[0], colour[1], colour[2]))
        {
            /*---------------------------------------------*\
            | Back off before the next attempt.             |
            \*---------------------------------------------*/
            std::this_thread::sleep_for(std::chrono::milliseconds(500));

            lock.lock();
            pending_dirty = true;
            continue;
        }

        lock.lock();
    }
}
