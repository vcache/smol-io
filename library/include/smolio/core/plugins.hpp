#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/module.hpp>

#include <cassert>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>

namespace YAML { class Node; }

namespace smolio::core
{
    class Dispatcher;
    class ThreadPool;

    // Plugin

    class Plugin
    {
    public:
        Plugin() = default;
        virtual ~Plugin() = default;
        virtual std::unique_ptr<Module> instantiate(ThreadPool &, Dispatcher &,
                                                    YAML::Node const &) const = 0;
    };

    // Plugins

    class Plugins
    {
    public:
        static Plugins & instance()
        {
            static Plugins kInstance;
            return kInstance;
        }

    public:
        std::unique_ptr<Module> instantiate(std::string const & name,
                                            ThreadPool & threadPool,
                                            Dispatcher & dispatcher,
                                            YAML::Node const & args) const
        {
            auto it = _store.find(name);
            SMOLIO_INVARIANT(it != _store.cend(), "no such plugin: \"{}\"", name);
            assert(it->second);
            return it->second->instantiate(threadPool, dispatcher, args);
        }

        void registerPlugin(std::string const & name,
                            std::unique_ptr<Plugin> && plugin)
        {
            SMOLIO_INVARIANT(plugin, "no plugin provided");
            SMOLIO_INVARIANT(!name.empty(), "no plugin name provided");
            auto [_, inserted] = _store.emplace(name, std::move(plugin));
            SMOLIO_INVARIANT(inserted, "failed to register plugin: \"{}\"", name);
        }

    private:
        using Store = std::unordered_map<std::string,
                                         std::unique_ptr<Plugin>>;

        Store _store;
    };

    // PluginRegistrator

    template<typename T>
    class PluginRegistrator
    {
    public:
        static_assert(std::is_base_of_v<Plugin, T>,
                      "a plugin must be inherited from ::smolio::core::Plugin");

        template<typename... Args>
        explicit PluginRegistrator(std::string const & name,
                                   Args && ... args)
        {
            Plugins::instance().registerPlugin(name,
                std::make_unique<T>(std::forward<Args>(args)...));
        }
    };
}

#define SMOLIO_CONCAT_IMPL(a, b) a##b
#define SMOLIO_CONCAT(a, b) SMOLIO_CONCAT_IMPL(a, b)

// NOTE: SMOLIO_REGISTER_PLUGIN will only work if the library is built as .so-lib,
//       or with "--whole-archive" in case of .a-lib:
//          -Wl,--whole-archive smolio -Wl,--no-whole-archive
#define SMOLIO_REGISTER_PLUGIN(name, cls, ...)                                  \
    static __attribute__((used)) const ::smolio::core::PluginRegistrator<cls>   \
    SMOLIO_CONCAT(kSmolioPluginRegistration_, __COUNTER__)(name, ##__VA_ARGS__);
