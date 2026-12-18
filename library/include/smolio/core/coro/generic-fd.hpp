#pragma once

#include <smolio/core/dispatcher.hpp>
#include <smolio/core/coro/task.hpp>
#include <smolio/core/errors.hpp>

#include <cassert>
#include <cerrno>
#include <coroutine>
#include <cstring>
#include <memory>

#include <unistd.h> // for read(2) and write(2)

namespace smolio::core::coro
{
    class GenericFd
        : public OwnedPollable
    {
        class ReadAwaitable
        {
        public:
            explicit ReadAwaitable(GenericFd & genericFd,
                                   uint8_t * buffer,
                                   size_t count,
                                   Timepoint deadline)
                : _genericFd(genericFd)
                , _buffer(buffer)
                , _count(count)
                , _deadline(deadline)
            {
                SMOLIO_INVARIANT(_buffer, "no buffer provided: \"{}\"",
                                 genericFd.describe());
                SMOLIO_INVARIANT(0 != _count, "too short buffer: \"{}\"",
                                 genericFd.describe());
            }

        public:
            bool await_ready(int attempts = 10)
            {
                SMOLIO_INVARIANT(attempts > 0, "failed to read (EINTR loop)");

                assert(_buffer);
                assert(_count >= _read);
                if (_count == _read)
                    return true;

                ssize_t const res = ::read(_genericFd.fd(),
                                           _buffer + _read,
                                           _count - _read);
                if (-1 == res)
                {
                    switch(errno)
                    {
#                       if EWOULDBLOCK != EAGAIN
                        case EWOULDBLOCK:
#                       endif
                        case EAGAIN:
                            return false;

                        case ECONNRESET:
                        case EPIPE:
                            _eof = true;
                            return true;

                        case EINTR:
                            return await_ready(attempts - 1);

                        default:
                            SMOLIO_THROW("read failed (\"{}\"): {}",
                                         _genericFd.describe(),
                                         ::strerror(errno));
                    }
                }
                else if (0 == res)
                {
                    _eof = true;
                }
                _read += res;
                return true;
            }

            bool await_suspend(std::coroutine_handle<> handle)
            {
                return _genericFd.setInputHandle(handle, _deadline);
            }

            size_t await_resume()
            {
                assert(_count >= _read);
                SMOLIO_INVARIANT(!_genericFd.inputTimedOut(), "timeout!");
                while(_count != _read && !_eof && await_ready())
                {
                    SMOLIO_INVARIANT(now() < _deadline, "timeout!");
                }
                return _read;
            }

        private:
            GenericFd &     _genericFd;
            uint8_t *       _buffer = nullptr;
            size_t const    _count = 0;
            Timepoint const _deadline = kNever;
            size_t          _read = 0;
            bool            _eof = false;
        };

        class WriteAwaitable
        {
        public:
            explicit WriteAwaitable(GenericFd & genericFd,
                                    uint8_t const * buffer,
                                    size_t count,
                                    Timepoint deadline)
                : _genericFd(genericFd)
                , _buffer(buffer)
                , _count(count)
                , _deadline(deadline)
            {
                SMOLIO_INVARIANT(_buffer, "no buffer provided: \"{}\"",
                                 genericFd.describe());
            }
        public:
            bool await_ready(int attempts = 10)
            {
                SMOLIO_INVARIANT(attempts > 0, "failed to write (EINTR loop)");

                assert(_buffer);
                assert(_count >= _written);
                if (_count == _written)
                    return true;

                ssize_t const res = ::write(_genericFd.fd(),
                                            _buffer + _written,
                                            _count - _written);
                if (-1 == res)
                {
                    switch(errno)
                    {
#                       if EWOULDBLOCK != EAGAIN
                        case EWOULDBLOCK:
#                       endif
                        case EAGAIN:
                            return false;

                        case ECONNRESET:
                        case EPIPE:
                            _halt = true;
                            return true;

                        case EINTR:
                            return await_ready(attempts - 1);

                        default:
                            SMOLIO_THROW("write failed (\"{}\"): {}",
                                         _genericFd.describe(),
                                         ::strerror(errno));
                    }
                }

                _written += res;
                return true;
            }

            bool await_suspend(std::coroutine_handle<> handle)
            {
                return _genericFd.setOutputHandle(handle, _deadline);
            }

            size_t await_resume()
            {
                assert(_count >= _written);
                SMOLIO_INVARIANT(!_genericFd.outputTimedOut(), "timeout!");
                while(_count != _written && !_halt && await_ready())
                {
                    SMOLIO_INVARIANT(now() < _deadline, "timeout!");
                }
                return _written;
            }

        private:
            GenericFd &      _genericFd;
            uint8_t const *  _buffer = nullptr;
            size_t const     _count = 0;
            Timepoint const  _deadline = kNever;
            size_t           _written = 0;
            bool             _halt = false;
        };

    public:
        using Sptr = std::shared_ptr<GenericFd>;
        using Wptr = std::weak_ptr<GenericFd>;

        using OwnedPollable::OwnedPollable; // NOTE: it will be protected

        std::string describe() const override { return "generic-fd"; }

    public:
        // Read request number of bytes, throw in case of error,
        // return 0 of channel is dead
        ReadAwaitable read(uint8_t * buffer, size_t count,
                           Timepoint deadline = kNever)
        {
            clearInputHandle();
            setPollMode(PollMode::kEdgeFullDuplex);
            return ReadAwaitable(*this, buffer, count, deadline);
        }

        ReadAwaitable read(uint8_t * buffer, size_t count,
                           Duration timeout)
        {
            return read(buffer, count, deadlineOf(timeout));
        }

        // Write request number of bytes, throw in case of error,
        // return 0 of channel is dead
        WriteAwaitable write(uint8_t const * buffer, size_t count,
                             Timepoint deadline = kNever)
        {
            clearOutputHandle();
            setPollMode(PollMode::kEdgeFullDuplex);
            return WriteAwaitable(*this, buffer, count, deadline);
        }

        WriteAwaitable write(uint8_t const * buffer, size_t count,
                             Duration timeout)
        {
            return write(buffer, count, deadlineOf(timeout));
        }

    public:
        // Write all requested bytes or throw
        Task<void> writeAll(uint8_t const * buffer, size_t count,
                            Timepoint deadline = kNever)
        {
            size_t written = 0;
            while (written < count && now() < deadline)
            {
                size_t const res = co_await write(buffer + written,
                                                  count - written,
                                                  deadline);
                SMOLIO_INVARIANT(0 != res, "failed to write {} bytes: \"{}\"",
                                 count - written, describe());
                written += res;
            }
            SMOLIO_INVARIANT(written == count || now() < deadline, "timeout!");
        }

        Task<void> writeAll(uint8_t const * buffer, size_t count,
                            Duration timeout)
        {
            return writeAll(buffer, count, deadlineOf(timeout));
        }

        // Read all requested bytes or throw
        Task<void> readAll(uint8_t * buffer, size_t count,
                           Timepoint deadline = kNever)
        {
            size_t done = 0;
            while (done < count && now() < deadline)
            {
                size_t const res = co_await read(buffer + done,
                                                 count - done,
                                                 deadline);
                SMOLIO_INVARIANT(0 != res, "failed to read {} bytes: \"{}\"",
                                 count - done, describe());
                done += res;
            }
            SMOLIO_INVARIANT(done == count || now() < deadline, "timeout!");
        }

        Task<void> readAll(uint8_t * buffer, size_t count,
                           Duration timeout)
        {
            return readAll(buffer, count, deadlineOf(timeout));
        }
    };
}
