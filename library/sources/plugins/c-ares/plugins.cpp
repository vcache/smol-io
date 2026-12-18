#include <smolio/plugins/c-ares/resolver.hpp>
#include <plugins/c-ares/config.hpp>

#include <smolio/core/plugins.hpp>
#include <smolio/core/errors.hpp>

#include <ares.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <mutex> // for std::call_once

namespace smolio::plugins::cares
{
    class ResolverPlugin final
        : public core::Plugin
    {
        inline static std::mutex gMutex;

    public:
        // NOTE: calls c-ares' init/cleanup can be nested.  Successive
        //       calls does nothing, although they're not thread-safe.
        ResolverPlugin()
        {
            std::unique_lock<std::mutex> lock(gMutex);
            int const res = ::ares_library_init(ARES_LIB_INIT_ALL);
            SMOLIO_INVARIANT(ARES_SUCCESS == res, "ares_library_init failed: {}",
                             ::ares_strerror(res));
        }

        ~ResolverPlugin()
        {
            std::unique_lock<std::mutex> lock(gMutex);
            ::ares_library_cleanup();
        }

        std::unique_ptr<core::Module> instantiate(core::ThreadPool & threadPool,
                                                  core::Dispatcher & dispatcher,
                                                  YAML::Node const & configNode) const override
        {
            return std::unique_ptr<Resolver>(new Resolver(threadPool, dispatcher,
                                                          parse(configNode)));
        }
    };

    SMOLIO_REGISTER_PLUGIN("c-ares::resolver", ResolverPlugin);
}