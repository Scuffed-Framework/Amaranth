#pragma once

namespace Amaranth
{
    /**
     * @brief Module functions without being a Module
     */
    class Controller
    {
    public:
        virtual ~Controller()
        {
            if (!shutDown)
                Controller::Shutdown();
        };

        virtual void Update(float /*DeltaTime*/) {}
        virtual void Initialize() {}
        virtual void Shutdown() { shutDown = true; }

        bool shutDown = false;
    };

    /**
     * @brief single instance version of @class Controller
     */
    template<typename T>
    class StaticController : public Controller
    {
    public:
        // Constructed on first use. (The old `inline static T staticInstance{}` member of a class template is only
        // instantiated when something odr-uses it; nothing did, so it was never constructed, `instance` stayed null
        // and Get() handed out a null reference: the SIGSEGV in CameraController::GetActive().)
        static T &Get()
        {
            static T instance;
            return instance;
        }

        StaticController(const StaticController &)            = delete;
        StaticController &operator=(const StaticController &) = delete;

    protected:
        StaticController() = default;
        ~StaticController() override
        {
            if (!shutDown)
                Controller::Shutdown();
        }
    };
} // namespace Amaranth
