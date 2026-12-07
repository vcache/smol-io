#pragma once

namespace smolio::core
{
    class Module
    {
    public:
        Module() = default;

        virtual ~Module() = default;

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
    };
}