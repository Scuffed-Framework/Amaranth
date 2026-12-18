#pragma once

#include <Engine/Module.hpp>
#include <SDL3/SDL.h>
#include <atomic>
#include "Window.hpp"

namespace SF::Engine
{
    /**
     * @brief Module used for managing a window.
     */
    class WindowManager : public ModuleRegistrar<WindowManager>
    {
        REGISTER_MODULE_EX(WindowManager, ModuleStage::Pre, ModuleStartupStage::PreEngineInitComplete);

    public:
        WindowManager();
        ~WindowManager() override;

        void Update() override;

        Window *AddWindow(bool focus = false);
        const Window *GetWindow(WindowId id) const;
        Window *GetWindow(WindowId id);

        const std::vector<std::unique_ptr<Monitor>> &GetMonitors() const { return monitors; };

        const Monitor *GetPrimaryMonitor() const;

        /**
         * Called when a window has been added or closed.
         * @return The rocket::signal.
         */
        rocket::signal<void(Window *, bool)> &OnAddWindow() { return onAddWindow; }

        /**
         * Called when a monitor has been connected or disconnected.
         * @return The rocket::signal.
         */
        rocket::signal<void(Monitor *, bool)> &OnMonitorConnect() { return onMonitorConnect; }

        /**
         * Called when the app is sent to the background (true) or returns to the foreground (false).
         * Only fires on mobile (Android/iOS). The Vulkan surface is not valid while in the background:
         * stop rendering, and be ready to recreate the swapchain on return.
         * @return The rocket::signal.
         */
        rocket::signal<void(bool)> &OnBackground() { return onBackground; }

        /** True between SDL's WILL_ENTER_BACKGROUND and DID_ENTER_FOREGROUND. Safe to poll from the render loop. */
        bool IsInBackground() const { return inBackground.load(); }

        /** Logs SDL_GetError() and returns false if `result` is false. SDL3 returns bool for most calls. */
        static bool CheckSdl(bool result);

        /**
         * Gets the Vulkan instance extensions SDL needs to create window surfaces.
         * The returned array is owned by SDL; do not free it.
         */
        std::pair<const char *const *, uint32_t> GetInstanceExtensions() const;

        std::vector<std::unique_ptr<Window>> &GetWindows() { return windows; }

        std::vector<std::unique_ptr<Monitor>> &GetMonitors() { return monitors; }

        void WaitEvents(int32_t timeoutMs = 100);

        void SetActiveWindow(Window *window)
        {
            activeWindow = window;
            activeWindow->Focus();
        }
        [[nodiscard]] Window *GetActiveWindow() const { return activeWindow; }

    private:
        void DispatchEvent(const SDL_Event &event);
        void ProcessEvent(const SDL_Event &event);
        void PollEvents();
        void AddMonitor(SDL_DisplayID display);
        void RemoveMonitor(SDL_DisplayID display);

        static bool EventWatch(void *userdata, SDL_Event *event);

        std::vector<std::unique_ptr<Window>> windows;
        // TODO: track this
        Window *activeWindow = nullptr;

        std::vector<std::unique_ptr<Monitor>> monitors;

        std::atomic<bool> inBackground{false};

        rocket::signal<void(Window *, bool)> onAddWindow;
        rocket::signal<void(Monitor *, bool)> onMonitorConnect;
        rocket::signal<void(bool)> onBackground;

        uint32_t initFlags = 0;
    };


    inline void *GetNativeDisplayHandle(SDL_DisplayID displayID, SDL_Window *fallbackWindow)
    {
        SDL_PropertiesID displayProps = SDL_GetDisplayProperties(displayID);

#ifdef _PLATFORM_WINDOWS
        if (displayProps)
        {
            return SDL_GetPointerProperty(displayProps, SDL_PROP_DISPLAY_WINDOWS_HMONITOR_POINTER, NULL);
        }

#elifdef _PLATFORM_LINUX
        if (displayProps)
        {
            // Returns struct wl_output* on Wayland, NULL on X11/KMSDRM
            void *wlOutput = SDL_GetPointerProperty(displayProps, SDL_PROP_DISPLAY_WAYLAND_WL_OUTPUT_POINTER, nullptr);
            if (wlOutput)
            {
                return wlOutput;
            }
        }
        // Optional fallback: X11 Display* connection from window if your API expects a display server handle
        if (fallbackWindow)
        {
            SDL_PropertiesID winProps = SDL_GetWindowProperties(fallbackWindow);
            return SDL_GetPointerProperty(winProps, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        }

#elifdef _PLATFORM_MACOS
        // SDL3 does not expose NSScreen* or CGDirectDisplayID directly.
        // On macOS, you typically bridge via Objective-C: [(__bridge NSWindow*)nsWindow screen]
        (void) displayProps;
        (void) fallbackWindow;

#elifdef _PLATFORM_ANDROID
        // Android uses ANativeWindow* at the window level rather than a monitor handle
        (void) displayProps;
        if (fallbackWindow)
        {
            SDL_PropertiesID winProps = SDL_GetWindowProperties(fallbackWindow);
            return SDL_GetPointerProperty(winProps, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, NULL);
        }

#else
        // Consoles (PlayStation, Xbox, Nintendo Switch) typically expect NULL
        (void) displayProps;
        (void) fallbackWindow;
#endif

        return nullptr;
    }

    inline void *GetNativeWindowHandle(SDL_Window *window)
    {
        if (!window)
            return nullptr;

        SDL_PropertiesID props = SDL_GetWindowProperties(window);
        if (!props)
            return nullptr;

#ifdef _PLATFORM_WINDOWS
        // Returns HWND
        return SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);

#elifdef _PLATFORM_ANDROID
        // Returns ANativeWindow*
        return SDL_GetPointerProperty(props, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);

#elifdef _PLATFORM_MACOS
    #include <TargetConditionals.h>
        // Returns NSWindow* (__unsafe_unretained)
        return SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);

#elifdef _PLATFORM_IOS
    #include <TargetConditionals.h>
        return SDL_GetPointerProperty(props, SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);

#elifdef _PLATFORM_LINUX
        // Check active video driver at runtime (X11 vs Wayland)
        const char *driver = SDL_GetCurrentVideoDriver();
        if (driver && SDL_strcmp(driver, "wayland") == 0)
        {
            // Returns wl_surface* (use SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER for wl_display*)
            return SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        } else
        {
            // Returns X11 Window (unsigned long / XID cast to void*)
            signed long int x11_window = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
            return reinterpret_cast<void *>(static_cast<uintptr_t>(x11_window));
        }

#else
        return nullptr;
#endif
    }
} // namespace SF::Engine
