#pragma once

#include <smolio/core/dispatcher.hpp>
#include <smolio/core/module.hpp>

#include <memory>
#include <string>
#include <unordered_map>

namespace YAML { class Node; }

namespace smolio::core
{
    class ThreadPool;

    class Daemon
    {
    public:
        struct Config;

        explicit Daemon(int argc, char *argv[]);
        explicit Daemon(YAML::Node const & config);
        explicit Daemon(Config const & config);
        ~Daemon();

        bool isReady() const;
        std::string const & name() const { return _name; }

    public:
        Module const & module(std::string const &) const;
        Module & module(std::string const &);

        template<typename T>
        T const & moduleAs(std::string const & name) const
        {
            return module(name).as<T>();
        }

        template<typename T>
        T & moduleAs(std::string const & name)
        {
            return module(name).as<T>();
        }

    public:
        ThreadPool const & threadPool(std::string const &) const;
        ThreadPool & threadPool(std::string const &);

        Dispatcher const & dispatcher() const { return *_dispatcher; }
        Dispatcher & dispatcher() { return *_dispatcher; }

    private:
        using ThreadPools = std::unordered_map<std::string,
                                               std::unique_ptr<ThreadPool>>;

        using Modules = std::unordered_map<std::string,
                                           std::unique_ptr<Module>>;

        std::string const _name;
        ThreadPools       _threadPools;
        DispatcherRunner  _dispatcher;
        Modules           _modules;
    };
}