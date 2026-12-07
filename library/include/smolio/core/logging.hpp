#pragma once

#include <format>
#include <iostream>
#include <string_view>
#include <syncstream>

namespace smolio::core
{
    enum class Level
    {
        kDebug   = 0,
        kInfo    = 1,
        kWarning = 2,
        kError   = 3,
    };

    void setVerbosity(Level minLevelToPrint);
    Level verbosity();

    // TODO: maybe use std::source_location?
    std::string prefix(Level level,
                       std::string_view file,
                       int line,
                       std::string_view function);

    template<typename... FmtArgs>
    void log(Level level,
             std::string_view file,
             int line,
             std::string_view function,
             std::format_string<FmtArgs...> format,
             FmtArgs && ... fmtArgs)
    {
        if (static_cast<int>(verbosity()) <= static_cast<int>(level))
        {
            std::osyncstream(std::cout)
                << prefix(level, file, line, function)
                << std::vformat(format.get(),
                                std::make_format_args(fmtArgs...))
                << std::endl;
        }
    }
}

#ifndef NDEBUG
    #define SMOLIO_DEBUG(...)                               \
        ::smolio::core::log(::smolio::core::Level::kDebug,  \
            __FILE__, __LINE__, __FUNCTION__, __VA_ARGS__)
#else
        #define SMOLIO_DEBUG(...) ((void)0)
#endif


#define SMOLIO_INFO(...)                                \
    ::smolio::core::log(::smolio::core::Level::kInfo,   \
        __FILE__, __LINE__, __FUNCTION__, __VA_ARGS__)

#define SMOLIO_WARNING(...)                             \
    ::smolio::core::log(::smolio::core::Level::kWarning,\
        __FILE__, __LINE__, __FUNCTION__, __VA_ARGS__)

#define SMOLIO_ERROR(...)                               \
    ::smolio::core::log(::smolio::core::Level::kError,  \
        __FILE__, __LINE__, __FUNCTION__, __VA_ARGS__)
