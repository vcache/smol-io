#include <smolio/core/logging.hpp>

#include <atomic>
#include <chrono>
#include <ctime>
#include <string_view>

// <posix-specific>
#include <unistd.h>
#include <sys/time.h>
#include <sys/syscall.h>
#define gettid() syscall(SYS_gettid)
// </posix-specific>

namespace smolio::core
{
    static std::atomic<Level> kMinLevelToPrint = Level::kInfo;

    namespace
    {
        std::string_view toString(Level level)
        {
            switch(level)
            {
                case Level::kDebug:   return "DEBUG";
                case Level::kInfo:    return "INFO";
                case Level::kWarning: return "WARNING";
                case Level::kError:   return "ERROR";
            }
            return "UNKNOWN";
        }
    }

    void setVerbosity(Level minLevelToPrint)
    {
        kMinLevelToPrint.store(minLevelToPrint, std::memory_order_relaxed);
    }

    Level verbosity()
    {
        return kMinLevelToPrint.load(std::memory_order_relaxed);
    }

    std::string prefix(Level level,
                       std::string_view file,
                       int line,
                       std::string_view /* function */)
    {
        auto now = std::chrono::floor<std::chrono::microseconds>(
            std::chrono::system_clock::now());
        return std::format("{:%Y-%m-%dT%H:%M:%SZ} {} {} {}:{} - ",
                           now, gettid(), toString(level), file, line);
    }
}
