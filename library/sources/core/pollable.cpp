#include <smolio/core/pollable.hpp>

#include <smolio/core/dispatcher.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/logging.hpp>
#include <smolio/core/misc.hpp>

#include <fcntl.h>
#include <sys/epoll.h>

namespace smolio::core
{
    // Pollable

    Pollable::~Pollable()
    {
        forgetFd();
    }

    bool Pollable::nonBlocking() const
    {
        int const flags = posix<::fcntl, ExpectNonNegative>(fd(), F_GETFL, 0);
        return (flags & O_NONBLOCK) != 0;
    }

    void Pollable::setPollMode(PollMode pollMode)
    {
        uint32_t const kMandatory = EPOLLERR | EPOLLHUP;

        switch(pollMode)
        {
            case PollMode::kNone:
                _dispatcher.update(*this, 0);
                break;

            case PollMode::kEdgeFullDuplex:
                _dispatcher.update(*this, kMandatory | EPOLLIN | EPOLLOUT | EPOLLET);
                break;

            case PollMode::kEdgeInput:
                _dispatcher.update(*this, kMandatory | EPOLLIN | EPOLLET);
                break;

            case PollMode::kEdgeOutput:
                _dispatcher.update(*this, kMandatory | EPOLLOUT | EPOLLET);
                break;

            case PollMode::kLevelFullDuplex:
                _dispatcher.update(*this, kMandatory | EPOLLIN | EPOLLOUT);
                break;

            case PollMode::kLevelInput:
                _dispatcher.update(*this, kMandatory | EPOLLIN);
                break;

            case PollMode::kLevelOutput:
                _dispatcher.update(*this, kMandatory | EPOLLOUT);
                break;
        }
    }

    void Pollable::setPollMode(bool level, bool input, bool output)
    {
        if (level)
        {
            if (input && output)
            {
                setPollMode(PollMode::kLevelFullDuplex);
            }
            else if (input)
            {
                setPollMode(PollMode::kLevelInput);
            }
            else if (output)
            {
                setPollMode(PollMode::kLevelOutput);
            }
            else
            {
                setPollMode(PollMode::kNone);
            }
        }
        else
        {
            if (input && output)
            {
                setPollMode(PollMode::kEdgeFullDuplex);
            }
            else if (input)
            {
                setPollMode(PollMode::kEdgeInput);
            }
            else if (output)
            {
                setPollMode(PollMode::kEdgeOutput);
            }
            else
            {
                setPollMode(PollMode::kNone);
            }
        }
    }

    void Pollable::forgetFd()
    {
        _dispatcher.detach(*this);
        _fd = -1;
        _eventsBridge.clear(true);
        _inputBridge.clear(true);
        _outputBridge.clear(true);
    }

    // NOTE: it may set Timer twice/thrice/..., but it should be safe and
    //       pretty rare occassion.
    // NOTE: it may set Timer earlier than existing once, but
    //       it also should be safe.
    void Pollable::maybeSetupTimer()
    {
        if (Timepoint const deadline = this->deadline();
            deadline < kNever)
        {
            _dispatcher.setTimer(deadline, weak_from_this());
        }
    }

    // OwnedPollable

    OwnedPollable::~OwnedPollable()
    {
        if (int const fd = Pollable::fd();
            fd >= 0) // NOTE: copy fd() for forget+close call
        {
            forgetFd();
            if (-1 == ::close(fd))
            {
                // NOTE: don't throw since it is destructor
                SMOLIO_ERROR("failed to ::close({}): {}",
                             fd, ::strerror(errno));
            }
        }
    }
}