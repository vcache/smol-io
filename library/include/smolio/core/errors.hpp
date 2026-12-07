#pragma once

#include <format>
#include <stdexcept>

namespace smolio::core
{
    class Exception : public std::runtime_error
    {
        template<typename... Args>
        static auto safeFormat(std::format_string<Args...> format,
                               Args && ... args) noexcept try
        {
            return std::format(format, std::forward<Args>(args)...);
        }
        catch(...)
        {
            static std::string kFallbackMessage = "(failed to format a message)";
            return kFallbackMessage;
        }

    public:
        template<typename... Args>
        Exception(char const * file,
                  size_t const line,
                  char const * prettyFunction,
                  std::format_string<Args...> format,
                  Args && ... args)
            : runtime_error(safeFormat("Exception from {}:{}: {}", file, line,
                                        safeFormat(format, std::forward<Args>(args)...)))
            , _file(file)
            , _line(line)
            , _prettyFunction(prettyFunction)
        {}

        char const * file() const { return _file; }
        size_t line() const { return _line; }
        char const * prettyFunction() const { return _prettyFunction; }

    private:
        // TODO: maybe use std::source_location instead?
        char const * _file;
        size_t const _line;
        char const * _prettyFunction;
    };
}

#define SMOLIO_INVARIANT(invariant, message, ...)                                   \
    if (invariant) {                                                                \
    } else {                                                                        \
        throw ::smolio::core::Exception(__FILE__, __LINE__, __PRETTY_FUNCTION__,    \
            "invariant failed [{}]: " message, # invariant, ##__VA_ARGS__);         \
    }

#define SMOLIO_THROW(message, ...)                                                  \
    throw ::smolio::core::Exception(__FILE__, __LINE__, __PRETTY_FUNCTION__,        \
                              message, ##__VA_ARGS__);
