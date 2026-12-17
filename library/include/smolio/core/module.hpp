#pragma once

#include <smolio/core/misc.hpp>

#include <type_traits>
#include <typeindex>

namespace smolio::core
{
    class Daemon;
    class Dispatcher;
    class ThreadPool;

    class Module
    {
    public:
        // This call is supposed to be used by a user.

        virtual ~Module() = default;

        template<typename T>
        T const & as() const { validate<T>(); return static_cast<T const &>(*this); }

        template<typename T>
        T & as() { validate<T>(); return static_cast<T &>(*this); }

    protected:
        // These calls are supposed to be used by Daemon (or
        // any other plugin manager).

        // Called once after all modules are created.
        // Can be both sync and async. Async is preferable.
        // In case of async init, isReady() indicates completion.
        virtual void onInit() = 0;

        // Called once just before daemon destruction.
        // It COULD block execution until destruction is done (sync stop); or
        // it COULD be considered as stop request (async stop), but in that case,
        // dtor MUST block execution until full destruction.
        virtual void onDestroy() = 0;

        // Health-check of the module.
        virtual bool isReady() const = 0;

    protected:
        explicit Module(ThreadPool & threadPool,
                        Dispatcher & dispatcher,
                        std::type_index derived)
            : _threadPool(threadPool)
            , _dispatcher(dispatcher)
            , _derived(derived)
        {}

        ThreadPool const & threadPool() const { return _threadPool; }
        ThreadPool & threadPool() { return _threadPool; }

        Dispatcher const & dispatcher() const { return _dispatcher; }
        Dispatcher & dispatcher() { return _dispatcher; }

    private:
        template<typename T>
        void validate() const
        {
            SMOLIO_INVARIANT(_derived == typeid(T),
                             "type error: expected {}, actual is {}",
                             demangle<T>(), boost::core::demangle(_derived.name()));
        }

    private:
        ThreadPool    & _threadPool;
        Dispatcher    & _dispatcher;
        std::type_index _derived;

        friend class Daemon;
    };

    // Helpers

    template<typename T>
    class ModuleMaker
        : public Module
    {
    public:
        explicit ModuleMaker(ThreadPool & threadPool,
                             Dispatcher & dispatcher)
            : Module(threadPool, dispatcher, typeid(T))
        {}
    };
}