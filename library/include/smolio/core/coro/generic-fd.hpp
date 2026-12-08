#pragma once

#include <smolio/core/coro.hpp>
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
                                   size_t count)
                : _genericFd(genericFd)
                , _buffer(buffer)
                , _count(count)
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

            void await_suspend(std::coroutine_handle<> handle)
            {
                _genericFd.setInputHandle(handle);
                _genericFd.setPollMode(PollMode::kEdgeFullDuplex);
                // NOTE: since since this point, `handle` can be resumed by Dispatcher, hereby
                //       no other work (aside from function exit) should be done.
            }

            size_t await_resume()
            {
                assert(_count >= _read);
                while(_count != _read && !_eof && await_ready());
                return _read;
            }

        private:
            GenericFd &  _genericFd;
            uint8_t *    _buffer = nullptr;
            size_t const _count = 0;
            size_t       _read = 0;
            bool         _eof = false;
        };

        class WriteAwaitable
        {
        public:
            explicit WriteAwaitable(GenericFd & genericFd,
                                    uint8_t const * buffer,
                                    size_t count)
                : _genericFd(genericFd)
                , _buffer(buffer)
                , _count(count)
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

            void await_suspend(std::coroutine_handle<> handle)
            {
                _genericFd.setOutputHandle(handle);
                _genericFd.setPollMode(PollMode::kEdgeFullDuplex);
                // NOTE: since since this point, `handle` can be resumed by Dispatcher, hereby
                //       no other work (aside from function exit) should be done.
            }

            size_t await_resume()
            {
                assert(_count >= _written);
                while(_count != _written && !_halt && await_ready());
                return _written;
            }

        private:
            GenericFd &     _genericFd;
            uint8_t const * _buffer = nullptr;
            size_t const    _count = 0;
            size_t          _written = 0;
            bool            _halt = false;
        };

    public:
        using Sptr = std::shared_ptr<GenericFd>;
        using Wptr = std::weak_ptr<GenericFd>;

        using OwnedPollable::OwnedPollable; // NOTE: it will be protected

        std::string describe() const override { return "generic-fd"; }

    public:
        // Read request number of bytes, throw in case of error,
        // return 0 of channel is dead
        ReadAwaitable read(uint8_t * buffer, size_t count)
        {
            return ReadAwaitable(*this, buffer, count);
        }

        // Write request number of bytes, throw in case of error,
        // return 0 of channel is dead
        WriteAwaitable write(uint8_t const * buffer, size_t count)
        {
            return WriteAwaitable(*this, buffer, count);
        }

        // Write all requested bytes or throw
        Task<void> writeAll(uint8_t const * buffer, size_t count)
        {
            size_t written = 0;
            while (written < count)
            {
                size_t const res = co_await write(buffer + written, count - written);
                SMOLIO_INVARIANT(0 != res, "failed to write {} bytes: \"{}\"",
                                 count - written, describe());
                written += res;
            }
        }

        // Read all requested bytes or throw
        Task<void> readAll(uint8_t * buffer, size_t count)
        {
            size_t done = 0;
            while (done < count)
            {
                size_t const res = co_await read(buffer + done, count - done);
                SMOLIO_INVARIANT(0 != res, "failed to read {} bytes: \"{}\"",
                                 count - done, describe());
                done += res;
            }
        }
    };
}
