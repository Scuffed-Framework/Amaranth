#pragma once
#include <Rendering/Camera/CameraController.hpp>
#include <Scene/Scene.hpp>

namespace Amaranth
{
    struct TemplateScene : Scene
    {
        explicit TemplateScene(const std::string &name) : Scene(name, SceneRendererConfig{}, /*populateDefaults=*/true)
        {
        }
    };

    /**
     * @brief Ready-to-use scene shown when no startup scene is specified.
     *
     * Mirrors the Unity default scene:
     *   - EditorCamera at (0, 1.5, 6) looking toward origin
     *   - Grey metallic cube at the origin
     *   - Directional sun light
     *   - Atmosphere pass
     *   - Sun disc pass
     *
     * Replace it at any time with SceneManager::SetScene().
     */
    class DefaultScene : public Scene
    {
    public:
        DefaultScene() : Scene("Default Scene", SceneRendererConfig{.enableAtmosphere = true}) {}

        explicit DefaultScene(const std::string &name) : Scene(name, SceneRendererConfig{.enableAtmosphere = true}) {}
    };
} // namespace Amaranth
