#pragma once

#include <smolio/core/errors.hpp>

#include <cassert>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>

namespace YAML { class Node; }

namespace smolio::core
{
    class Module;

    // Plugin

    class Plugin
    {
    public:
        Plugin() = default;
        virtual ~Plugin() = default;
        virtual std::unique_ptr<Module> instantiate(YAML::Node const &) const = 0;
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
                                            YAML::Node const & args) const
        {
            auto it = _store.find(name);
            SMOLIO_INVARIANT(it != _store.cend(), "no such plugin: \"{}\"", name);
            assert(it->second);
            return it->second->instantiate(args);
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

#define SMOLIO_REGISTER_PLUGIN(name, cls, ...)          \
    static const ::smolio::core::PluginRegistrator<cls> \
    kSmolioPluginRegistration_##__COUNTER__(name, ##__VA_ARGS__);
