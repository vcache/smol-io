#include <smolio/core/daemon.hpp>

#include <smolio/core/errors.hpp>
#include <smolio/core/logging.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/module.hpp>
#include <smolio/core/plugins.hpp>
#include <smolio/core/thread-pool.hpp>
#include <smolio/core/yaml-helpers.hpp>

#include <boost/program_options.hpp>
#include <yaml-cpp/yaml.h>

#include <cassert>
#include <format>

namespace smolio::core
{
    struct Daemon::Config
    {
        struct ThreadPool
        {
            size_t _threads; // 0 for "auto"
        };
        using ThreadPools = std::unordered_map<std::string, ThreadPool>;

        struct Module
        {
            std::string _plugin;
            std::string _threadPool;
            YAML::Node  _arguments;
        };
        using Modules = std::unordered_map<std::string, Module>;

        std::string _name;
        ThreadPools _threadPools;
        Modules     _modules;
    };

    namespace
    {
        YAML::Node getConfig(int argc, char *argv[])
        {
            namespace po = boost::program_options;

            po::options_description desc("SMOL-IO run options");
            desc.add_options()
                ("config", po::value<std::string>()->required(), "Path to YAML configuration file");

            po::variables_map vm;
            po::store(po::parse_command_line(argc, argv, desc), vm);
            po::notify(vm);

            std::string const configFile = vm["config"].as<std::string>();
            return YAML::LoadFile(configFile);
        }
    }
}

namespace YAML
{
    template<>
    struct convert<::smolio::core::Daemon::Config::Module>
    {
        static bool decode(Node const & node,
                           ::smolio::core::Daemon::Config::Module & rhs)
        {
            std::tie(rhs._plugin, rhs._threadPool, rhs._arguments) =
                ::smolio::core::fetchFields
                    <std::string, std::string, YAML::Node>
                    (node, "plugin", "thread-pool", "arguments");
            return true;
        }
    };

    template<>
    struct convert<::smolio::core::Daemon::Config::ThreadPool>
    {
        static bool decode(Node const & node,
                           ::smolio::core::Daemon::Config::ThreadPool & rhs)
        {
            std::string threads;

            std::tie(threads) =
                ::smolio::core::fetchFields
                    <std::string>
                    (node, "threads");

            rhs._threads = "auto" != threads ? ::smolio::core::toSizeT(threads) : 0;

            return true;
        }
    };

    template<>
    struct convert<::smolio::core::Daemon::Config>
    {
        static bool decode(Node const & node,
                           ::smolio::core::Daemon::Config & rhs)
        {
            using Config = ::smolio::core::Daemon::Config;

            std::tie(rhs._name, rhs._threadPools, rhs._modules) =
                ::smolio::core::fetchFields
                    <std::string, Config::ThreadPools, Config::Modules>
                    (node, "name", "thread-pools", "modules");
            return true;
        }
    };
}

namespace smolio::core
{
    Daemon::Daemon(int argc, char *argv[])
        : Daemon(getConfig(argc, argv))
    {}

    Daemon::Daemon(YAML::Node const & configNode)
        : Daemon(configNode.as<Config>())
    {}

    Daemon::Daemon(Config const & config)
        : _name(config._name)
        , _threadPools()
        , _dispatcher()
    {
        SMOLIO_INFO("daemon started [{}]",
                    kIsDebug ? "DEBUG" : "RELEASE");

        // setup thread pools
        for(auto const & [name, threadPool] : config._threadPools)
        {
            auto threadPoolUptr = std::make_unique<ThreadPool>(threadPool._threads);
            auto [_, inserted] = _threadPools.emplace(name, std::move(threadPoolUptr));
            SMOLIO_INVARIANT(inserted, "failed to insert (a duplicate thread pool?): \"{}\"", name)
        }

        // first pass, instantiate modules
        bool failed = false;
        for(auto const & [name, module] : config._modules) try
        {
            std::unique_ptr<Module> instance = Plugins::instance().instantiate(
                module._plugin, threadPool(module._threadPool), *_dispatcher,
                module._arguments);
            auto [_, inserted] = _modules.emplace(name, std::move(instance));
            SMOLIO_INVARIANT(inserted, "failed to insert (a duplicate module?): \"{}\"", name);
        }
        catch(std::exception const & e)
        {
            SMOLIO_ERROR("failed to instantiate \"{}\": {}", name, e.what());
            failed |= true;
        }
        SMOLIO_INVARIANT(!failed, "instantiation failed");

        // second pass, initialize modules
        failed = false;
        for(auto const & [name, module] : _modules) try
        {
            assert(module);
            module->onInit();
        }
        catch(std::exception const & e)
        {
            SMOLIO_ERROR("failed to init \"{}\": {}", name, e.what());
            failed |= true;
        }
        SMOLIO_INVARIANT(!failed, "initialization failed");
    }

    Daemon::~Daemon()
    {
        for(auto & [_, threadPool] : _threadPools)
        {
            assert(threadPool);
            threadPool->shutdown();
        }

        for (auto const & [name, module] : _modules) try
        {
            assert(module);
            module->onDestroy();
        }
        catch(std::exception const & e)
        {
            SMOLIO_ERROR("graceful destruction of \"{}\" failed: {}", name, e.what());
        }

        _modules.clear();   // explicit call to dtors, since modules
                            // store refs to ThreadPool(s) and Dispatcher
    }

    ThreadPool const & Daemon::threadPool(std::string const & name) const
    {
        auto const it = _threadPools.find(name);
        SMOLIO_INVARIANT(_threadPools.cend() != it,
                         "no such thread pool: \"{}\"", name);
        assert(it->second);
        return *it->second;
    }

    ThreadPool & Daemon::threadPool(std::string const & name)
    {
        ThreadPool const & result = const_cast<Daemon const &>(*this).threadPool(name);
        return const_cast<ThreadPool &>(result);
    }

    bool Daemon::isReady() const
    {
        for(auto const & [_, module] : _modules)
        {
            assert(module);
            if (!module->isReady())
                return false;
        }
        return true;
    }

    Module const & Daemon::module(std::string const & name) const
    {
        auto it = _modules.find(name);
        SMOLIO_INVARIANT(it != _modules.cend(), "no such module: \"{}\"", name);
        assert(it->second);
        return *it->second;
    }

    Module & Daemon::module(std::string const & name)
    {
        Module const & result = const_cast<Daemon const &>(*this).module(name);
        return const_cast<Module &>(result);
    }
}