// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/EnvironmentInspector.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Utility/EditorUI.hpp"

#include <imgui.h>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace Surge
{
    namespace
    {
        // Sun positions of the Time of Day dropdown (degrees). Azimuth 90 = sunrise side, 270 = sunset side
        struct SunPreset
        {
            const char* Name;
            float Elevation;
            float Azimuth;
        };
        constexpr std::array<SunPreset, 8> SUN_PRESETS = { {
            { "Sunrise", 4.0f, 90.0f },
            { "Morning", 25.0f, 115.0f },
            { "Noon", 70.0f, 180.0f },
            { "Afternoon", 40.0f, 235.0f },
            { "Golden Hour", 10.0f, 255.0f },
            { "Sunset", 2.0f, 270.0f },
            { "Dusk", -4.0f, 278.0f },
            { "Night", -32.0f, 320.0f }, // The moon stands opposite
        } };

        // The dropdown's entries: "Custom" (the sun was placed by hand), then SUN_PRESETS
        constexpr std::array<const char*, SUN_PRESETS.size() + 1> PRESET_NAMES = []() {
            std::array<const char*, SUN_PRESETS.size() + 1> names = { "Custom" };
            for(size_t i = 0; i < SUN_PRESETS.size(); i++)
                names[i + 1] = SUN_PRESETS[i].Name;
            return names;
        }();

        // Index into PRESET_NAMES
        int FindSunPreset(float elevation, float azimuth)
        {
            for(size_t i = 0; i < SUN_PRESETS.size(); i++)
            {
                if(std::abs(SUN_PRESETS[i].Elevation - elevation) < 0.01f && std::abs(SUN_PRESETS[i].Azimuth - azimuth) < 0.01f)
                    return static_cast<int>(i) + 1;
            }
            return 0;
        }

        // Values of a fresh component, what the rows' reset arrows bring back
        const EnvironmentComponent& GetDefaults()
        {
            static const EnvironmentComponent sDefaults = {};
            return sDefaults;
        }

        bool HasFollowSunLight(Scene& scene)
        {
            for(const auto& [entity, light] : scene.GetRegistry().view<LightComponent>().each())
            {
                if(light.Active && light.Type == LightType::DIRECTIONAL && light.FollowSun)
                    return true;
            }
            return false;
        }

        void DrawUsedHint(Entity entity, const EnvironmentComponent& component)
        {
            // Same pick as the scene's rendering: the first active one
            Scene& scene = *entity.GetScene();
            const auto view = scene.GetRegistry().view<EnvironmentComponent>();
            const entt::entity used = scene.FindSceneWide(view, [&view](entt::entity e) { return view.get<EnvironmentComponent>(e).Active; });

            if(!component.Active)
                EditorUI::THint(used == entt::null ? "Switched off: the scene has no sky, fog or ambient light" : "Switched off: the scene uses another Environment", EditorUI::Colors::Warning);
            else if(used != static_cast<entt::entity>(entity))
                EditorUI::THint("Not used: a scene shows one Environment, another active one comes first", EditorUI::Colors::Warning);
        }

        void DrawSun(Entity entity, EnvironmentComponent& component)
        {
            const EnvironmentComponent& defaults = GetDefaults();
            int preset = FindSunPreset(component.Elevation, component.Azimuth);
            const String summary = preset > 0 ? String(PRESET_NAMES[preset]) : std::format("{:.0f} deg high", component.Elevation);
            if(!EditorUI::TSection({ .Title = "Sun & Time of Day",
                                     .Help = "Where the sun stands. The sky, the fog, the ambient light and every Directional Light with Follow Sun on change with it.",
                                     .Summary = summary.c_str(),
                                     .DefaultOpen = true }))
                return;

            if(EditorUI::TCombo("Time of Day", &preset, PRESET_NAMES.data(), static_cast<int>(PRESET_NAMES.size())) && preset > 0)
            {
                component.Elevation = SUN_PRESETS[preset - 1].Elevation;
                component.Azimuth = SUN_PRESETS[preset - 1].Azimuth;
            }
            EditorUI::TRowHelp("Moves the sun to where it stands at that time. Start here, then fine tune with the two sliders below (it shows Custom then).");

            EditorUI::TSliderFloat("Sun Height", &component.Elevation, -90.0f, 90.0f, "%.1f deg");
            EditorUI::TRowHelp("How high the sun stands. 90 = straight above, 0 = on the horizon, below 0 it has set: the sky gets dark, the moon and the stars come out.\n\n"
                               "A low sun gives long shadows and warm light.\n\nIn scripts: Elevation", component.Elevation, defaults.Elevation);
            EditorUI::TSliderFloat("Sun Direction", &component.Azimuth, 0.0f, 360.0f, "%.1f deg");
            EditorUI::TRowHelp("Which side of the world the sun is on: 0 = +Z, 90 = +X, 180 = -Z, 270 = -X. Turns the shadows without changing the color of the light.\n\n"
                               "In scripts: Azimuth", component.Azimuth, defaults.Azimuth);
            EditorUI::TCheckbox("Lights From Sky", &component.SunLightFromSky);
            EditorUI::TRowHelp("Directional Lights with Follow Sun take the color of the sunlight: white at noon, orange when the sun is low. At night they shine from the moon.\n\n"
                               "Off: they keep their own color all day.", component.SunLightFromSky, defaults.SunLightFromSky);

            if(!HasFollowSunLight(*entity.GetScene()))
                EditorUI::THint("No light follows this sun. Turn on Follow Sun on a Directional Light to get matching sunlight and shadows");
        }

        void DrawSky(EnvironmentComponent& component)
        {
            const EnvironmentComponent& defaults = GetDefaults();
            if(!EditorUI::TSection({ .Title = "Sky", .Help = "The color of the air: how clear it is and how bright the sky looks.", .DefaultOpen = true }))
                return;

            EditorUI::TSliderFloat("Haze", &component.Haze, 0.2f, 9.0f, "%.2f");
            EditorUI::TRowHelp("Dust and moisture in the air. 1 = a clear day. Higher = a paler sky, a wide glow around the sun and a more orange sunset.", component.Haze, defaults.Haze);
            EditorUI::TSliderFloat("Exposure", &component.Exposure, 0.001f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic);
            EditorUI::TRowHelp("Brightness of the sky, the clouds and the light they cast on objects.\n\n"
                               "Sky looks right but objects are too bright? Leave this and lower Ambient Light > Strength.", component.Exposure, defaults.Exposure);
        }

        void DrawSunDisk(EnvironmentComponent& component)
        {
            const EnvironmentComponent& defaults = GetDefaults();
            if(!EditorUI::TSection({ .Title = "Sun Disk",
                                     .Help = "The sun you see in the sky and the glow around it. Only the picture: switching it off doesn't darken the scene.",
                                     .Enabled = &component.EnableSunDisk }))
                return;

            ImGui::BeginDisabled(!component.EnableSunDisk);
            EditorUI::TSliderFloat("Intensity", &component.SunIntensity, 0.01f, 10.0f, "%.2f");
            EditorUI::TRowHelp("Brightness of the disk and its glow. With Bloom on (Renderer Settings) a bright sun shines over what is in front of it.\n\n"
                               "It doesn't light the scene: that is the Intensity of your Directional Light.", component.SunIntensity, defaults.SunIntensity);
            EditorUI::TSliderFloat("Size", &component.SunSize, 0.0f, 5.0f, "%.2f deg");
            EditorUI::TRowHelp("Radius of the disk. The real sun is 0.27, most games draw it larger. 0 = no disk, only the glow.", component.SunSize, defaults.SunSize);
            EditorUI::TSliderFloat("Glow", &component.SunGlow, 0.0f, 4.0f, "%.2f");
            EditorUI::TRowHelp("How strong the air around the sun lights up. 0 = a bare disk.", component.SunGlow, defaults.SunGlow);
            ImGui::EndDisabled();
        }

        void DrawClouds(EnvironmentComponent& component)
        {
            const EnvironmentComponent& defaults = GetDefaults();
            const String summary = std::format("{:.0f}% covered", component.CloudCoverage * 100.0f);
            if(!EditorUI::TSection({ .Title = "Clouds",
                                     .Help = "A layer of clouds lit by the sun or the moon, drifting with the wind. Reflections show them too. They cast no shadows on the ground.\n\n"
                                             "Cost: a few texture reads for every pixel of sky.",
                                     .Summary = summary.c_str(),
                                     .Enabled = &component.Clouds }))
                return;

            ImGui::BeginDisabled(!component.Clouds);
            EditorUI::TSliderFloat("Coverage", &component.CloudCoverage, 0.0f, 1.0f, "%.2f");
            EditorUI::TRowHelp("How much of the sky they cover. 0 = clear, 0.5 = scattered clouds, 1 = overcast.", component.CloudCoverage, defaults.CloudCoverage);
            EditorUI::TSliderFloat("Density", &component.CloudDensity, 0.0f, 3.0f, "%.2f");
            EditorUI::TRowHelp("How thick they are. Low = thin and see-through, high = solid with dark undersides.", component.CloudDensity, defaults.CloudDensity);
            EditorUI::TSliderFloat("Size", &component.CloudSize, 0.25f, 4.0f, "%.2f");
            EditorUI::TRowHelp("Size of a single cloud. Small = many little puffs, large = a few big banks.", component.CloudSize, defaults.CloudSize);
            EditorUI::TSliderFloat("Wind Speed", &component.CloudSpeed, 0.0f, 10.0f, "%.2f");
            EditorUI::TRowHelp("How fast they drift, 0 = they stand still. Moving clouds cost nothing extra.", component.CloudSpeed, defaults.CloudSpeed);
            EditorUI::TSliderFloat("Wind Direction", &component.CloudDirection, 0.0f, 360.0f, "%.0f deg");
            EditorUI::TRowHelp("Where the wind blows them to: 0 = +Z, 90 = +X, like Sun Direction. Cloth has its own wind.", component.CloudDirection, defaults.CloudDirection);
            ImGui::EndDisabled();
        }

        void DrawFog(EnvironmentComponent& component)
        {
            const EnvironmentComponent& defaults = GetDefaults();
            const float halfDistance = std::log(2.0f) / std::max(component.FogDensity, 1e-4f); // Where half of the light is left, at FogHeight
            const String summary = component.FogDensity > 0.0f ? std::format("Half hidden at {:.0f} m", halfDistance) : String("No density");
            if(!EditorUI::TSection({ .Title = "Fog",
                                     .Help = "Fades 3D objects, the sky and particles into one color with distance. Adds depth and hides where the world ends.",
                                     .Summary = summary.c_str(),
                                     .Enabled = &component.Fog }))
                return;

            ImGui::BeginDisabled(!component.Fog);
            EditorUI::TSliderFloat("Density", &component.FogDensity, 0.0f, 0.2f, "%.4f", ImGuiSliderFlags_Logarithmic);
            EditorUI::TRowHelp("How thick the fog is. The section's title shows from which distance half of everything is hidden.\n\n"
                               "0.002 = haze over a landscape, 0.02 = a foggy day, 0.1 = you barely see across a room.", component.FogDensity, defaults.FogDensity);
            EditorUI::TDragFloat("Base Height", &component.FogHeight, 0.1f, 0.0f, 0.0f, "%.1f m");
            EditorUI::TRowHelp("World height (Y) where the fog has the Density above. Set it to the height of your ground or water.\n\nIn scripts: FogHeight", component.FogHeight, defaults.FogHeight);
            EditorUI::TSliderFloat("Height Falloff", &component.FogHeightFalloff, 0.0f, 1.0f, "%.3f");
            EditorUI::TRowHelp("How fast it thins out above Base Height.\n\n0 = equally thick at every height, it hides the sky too\n0.15 = normal fog\n0.5 and more = a layer lying on the ground",
                               component.FogHeightFalloff, defaults.FogHeightFalloff);
            EditorUI::TSliderFloat("Start Distance", &component.FogStart, 0.0f, 100.0f, "%.1f m");
            EditorUI::TRowHelp("Everything closer to the camera than this stays clear. Raise it to keep the area around the player readable.\n\nIn scripts: FogStart", component.FogStart, defaults.FogStart);
            EditorUI::TSliderFloat("Max Opacity", &component.FogMaxOpacity, 0.0f, 1.0f, "%.2f");
            EditorUI::TRowHelp("The most the fog may hide. At 0.8, even the farthest mountain stays visible by 20%.", component.FogMaxOpacity, defaults.FogMaxOpacity);
            EditorUI::TCheckbox("Color From Sky", &component.FogColorFromSky);
            EditorUI::TRowHelp("The fog takes the color of the horizon, so it fits every time of day. Off: the Color below.", component.FogColorFromSky, defaults.FogColorFromSky);
            ImGui::BeginDisabled(component.FogColorFromSky);
            EditorUI::TColorEdit3("Color", glm::value_ptr(component.FogColor));
            EditorUI::TRowHelp("Used while Color From Sky is off. It stays the same day and night.", component.FogColor, defaults.FogColor);
            ImGui::EndDisabled();
            EditorUI::TSliderFloat("Sun Glow", &component.FogSunGlow, 0.0f, 4.0f, "%.2f");
            EditorUI::TRowHelp("How much the fog lights up when you look toward the sun. 0 = the same color all around.", component.FogSunGlow, defaults.FogSunGlow);
            ImGui::EndDisabled();
        }

        void DrawNight(EnvironmentComponent& component)
        {
            const EnvironmentComponent& defaults = GetDefaults();
            if(!EditorUI::TSection({ .Title = "Moon & Stars", .Help = "The night sky. It fades in as the sun sets: pick the Night preset above to see your changes." }))
                return;

            EditorUI::TSliderFloat("Stars", &component.StarIntensity, 0.0f, 4.0f, "%.2f");
            EditorUI::TRowHelp("Brightness of the stars and the milky way. 0 = none.", component.StarIntensity, defaults.StarIntensity);
            EditorUI::TSliderFloat("Moonlight", &component.MoonIntensity, 0.0f, 4.0f, "%.2f");
            EditorUI::TRowHelp("Brightness of the moon and of the light it casts at night. Raise it when the night is too dark to play.\n\nIn scripts: MoonIntensity", component.MoonIntensity, defaults.MoonIntensity);
            EditorUI::TSliderFloat("Moon Size", &component.MoonSize, 0.1f, 8.0f, "%.2f deg");
            EditorUI::TRowHelp("Radius of the moon. The real one is 0.26, larger looks more dramatic. The light it casts stays the same.", component.MoonSize, defaults.MoonSize);
            EditorUI::TCheckbox("Opposite Sun", &component.MoonOppositeSun);
            EditorUI::TRowHelp("A full moon that rises as the sun sets.\n\nOff: place it yourself below. Its phase (crescent, half, full) follows from where the sun is.\n\n"
                               "In scripts: MoonOppositeSun", component.MoonOppositeSun, defaults.MoonOppositeSun);

            ImGui::BeginDisabled(component.MoonOppositeSun);
            EditorUI::TSliderFloat("Moon Height", &component.MoonElevation, -90.0f, 90.0f, "%.1f deg");
            EditorUI::TRowHelp("How high the moon stands: 90 = straight above, 0 = on the horizon. Needs Opposite Sun off.\n\nIn scripts: MoonElevation", component.MoonElevation, defaults.MoonElevation);
            EditorUI::TSliderFloat("Moon Direction", &component.MoonAzimuth, 0.0f, 360.0f, "%.1f deg");
            EditorUI::TRowHelp("Which side of the world the moon is on, like Sun Direction. Needs Opposite Sun off.\n\nIn scripts: MoonAzimuth", component.MoonAzimuth, defaults.MoonAzimuth);
            ImGui::EndDisabled();
        }

        void DrawAmbient(EnvironmentComponent& component)
        {
            const EnvironmentComponent& defaults = GetDefaults();
            // Without reflections there is no environment map to take the sky's light from, the colors light the scene then
            const bool hasSkyLight = Core::GetRenderer()->GetRenderGraphBlackBoard().Settings.Reflections.Enable;
            const bool fromSky = component.AmbientFromSky && hasSkyLight;
            if(!EditorUI::TSection({ .Title = "Ambient Light",
                                     .Help = "The soft light that comes from all around. It is what you see in the shadows, where no lamp and no sun reaches.",
                                     .Summary = fromSky ? "From sky" : "From colors" }))
                return;

            EditorUI::TCheckbox("From Sky", &component.AmbientFromSky);
            EditorUI::TRowHelp("Objects are lit by the sky around them, so the shadows always match the time of day.\n\nOff: by the three colors below.\n\nIn scripts: AmbientFromSky",
                               component.AmbientFromSky, defaults.AmbientFromSky);
            if(component.AmbientFromSky && !hasSkyLight)
                EditorUI::THint("Needs Reflections (Renderer Settings), which are off: the colors below light the scene", EditorUI::Colors::Warning);

            ImGui::BeginDisabled(!fromSky);
            EditorUI::TSliderFloat("Strength", &component.SkyLightIntensity, 0.0f, 2.0f, "%.2f");
            EditorUI::TRowHelp("How strongly the sky lights objects. Lower it when the scene looks washed out, raise it when the shadows are too dark.\n\n"
                               "The sky itself and the reflections stay as they are.\n\nIn scripts: SkyLightIntensity", component.SkyLightIntensity, defaults.SkyLightIntensity);
            ImGui::EndDisabled();

            ImGui::BeginDisabled(fromSky);
            EditorUI::TColorEdit3("Sky Color", glm::value_ptr(component.SkyAmbient));
            EditorUI::TRowHelp("Light from above. Only used while the light doesn't come from the sky.\n\nIn scripts: SkyAmbient", component.SkyAmbient, defaults.SkyAmbient);
            EditorUI::TColorEdit3("Horizon Color", glm::value_ptr(component.HorizonAmbient));
            EditorUI::TRowHelp("Light from the sides. Only used while the light doesn't come from the sky.\n\nIn scripts: HorizonAmbient", component.HorizonAmbient, defaults.HorizonAmbient);
            ImGui::EndDisabled();
            EditorUI::TColorEdit3("Ground Color", glm::value_ptr(component.GroundAmbient));
            EditorUI::TRowHelp("Light from below and the ground you see in reflections. Pick the color of your terrain: green for grass, yellow for sand.\n\nIn scripts: GroundAmbient",
                               component.GroundAmbient, defaults.GroundAmbient);
        }
    } // namespace

    void EnvironmentInspector::Draw(Entity entity, EnvironmentComponent& component)
    {
        SG_ASSERT(entity, "[EnvironmentInspector] Draws the component of a live entity");
        DrawUsedHint(entity, component);

        EditorUI::ScopedBoldValues boldValues; // Like the Inspector's other rows
        const auto section = [](const char* id, auto&& draw) { // Labels repeat between sections (Size, Density...), they make the widget IDs
            ImGui::PushID(id);
            draw();
            ImGui::PopID();
        };
        section("Sun", [&]() { DrawSun(entity, component); });
        section("Sky", [&]() { DrawSky(component); });
        section("SunDisk", [&]() { DrawSunDisk(component); });
        section("Clouds", [&]() { DrawClouds(component); });
        section("Fog", [&]() { DrawFog(component); });
        section("Night", [&]() { DrawNight(component); });
        section("Ambient", [&]() { DrawAmbient(component); });
    }

} // namespace Surge
