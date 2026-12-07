#pragma once

#include <smolio/core/coro.hpp>

#include <memory>
#include <string>
#include <unordered_map>

namespace YAML { class Node; }

namespace smolio::core
{
    class Module;
    class ThreadPool;

    class Daemon
    {
    public:
        struct Config;

        explicit Daemon(int argc, char *argv[]);
        explicit Daemon(YAML::Node const & config);
        explicit Daemon(Config const & config);
        ~Daemon();

    public:
        bool isReady() const;
        void run();

    public:
        std::string const & name() const { return _name; }

        ThreadPool & threadPool(std::string const &) const;

    private:
        using ThreadPools = std::unordered_map<std::string,
                                               std::unique_ptr<ThreadPool>>;

        using Modules = std::unordered_map<std::string,
                                           std::unique_ptr<Module>>;

        std::string const _name;
        ThreadPools       _threadPools;
        Modules           _modules;
        Dispatcher        _dispatcher;
    };
}