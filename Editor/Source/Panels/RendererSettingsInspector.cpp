// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Panels/RendererSettingsInspector.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/RenderGraph/Passes/GeometryPass.hpp"
#include "Utility/EditorUI.hpp"

#include <imgui.h>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <array>
#include <format>

namespace Surge
{
    namespace
    {
        constexpr std::array<const char*, 4> QUALITY_NAMES = { "Low", "Medium", "High", "Ultra" };
        constexpr std::array<const char*, 5> OVERALL_QUALITY_NAMES = { "Custom", "Low", "Medium", "High", "Ultra" };
        constexpr std::array<const char*, 2> SHADING_NAMES = { "Mobile", "Full PBR" };            // ShadingModel order
        constexpr std::array<const char*, 3> TONEMAPPER_NAMES = { "ACES", "PBR Neutral", "AgX" }; // Tonemapper order

        bool IsDesktopProfile() { return Core::GetRenderer()->GetRenderProfile() == RenderProfile::DESKTOP; }
        // The Mobile profile always renders the Mobile model (Renderer::SubmitRenderSettings), its saved value is never used
        bool UsesFullPBR(const RenderSettings& settings) { return IsDesktopProfile() && settings.Lighting.Shading == ShadingModel::FULL_PBR; }

        template <typename Quality>
        const char* GetQualityName(Quality quality)
        {
            return QUALITY_NAMES[std::clamp(static_cast<int>(quality), 0, static_cast<int>(QUALITY_NAMES.size()) - 1)];
        }

        template <typename Settings>
        void QualityRow(Settings& settings, const Settings& defaults, const char* help)
        {
            using Quality = decltype(Settings::Quality);
            int quality = static_cast<int>(settings.Quality);
            if(EditorUI::TCombo("Quality", &quality, QUALITY_NAMES.data(), static_cast<int>(QUALITY_NAMES.size())))
                settings.ApplyQualityPreset(static_cast<Quality>(quality));
            if(EditorUI::TRowHelp(help, settings.Quality, defaults.Quality))
                settings.ApplyQualityPreset(settings.Quality);
        }

        // What the rows a quality preset drives are compared with and reset to: the chosen preset, not the profile's default one
        template <typename Settings>
        Settings GetPresetDefaults(const Settings& settings, const Settings& defaults)
        {
            Settings preset = defaults;
            preset.ApplyQualityPreset(settings.Quality);
            return preset;
        }

        // Overall Quality: AO stops at High like the Desktop defaults do, its Ultra takes 5x the samples for a small difference
        constexpr AOQuality GetOverallAOQuality(int level) { return static_cast<AOQuality>(std::min(level, static_cast<int>(AOQuality::HIGH))); }

        // Index into OVERALL_QUALITY_NAMES, 0 = the sections' presets don't match
        int FindOverallQuality(const RenderSettings& settings)
        {
            const int level = std::clamp(static_cast<int>(settings.Shadows.Quality), 0, static_cast<int>(QUALITY_NAMES.size()) - 1);
            return static_cast<int>(settings.Bloom.Quality) == level && settings.AO.Quality == GetOverallAOQuality(level) ? level + 1 : 0;
        }

        void ApplyOverallQuality(RenderSettings& settings, int level)
        {
            SG_ASSERT(level >= 0 && level < static_cast<int>(QUALITY_NAMES.size()), "[RendererSettingsInspector] Unknown quality level");
            settings.Shadows.ApplyQualityPreset(static_cast<ShadowQuality>(level));
            settings.AO.ApplyQualityPreset(GetOverallAOQuality(level));
            settings.Bloom.ApplyQualityPreset(static_cast<BloomQuality>(level));
        }

        void SliderUint(const char* label, Uint& value, Uint min, Uint max)
        {
            int edited = static_cast<int>(value);
            if(EditorUI::TSliderInt(label, &edited, static_cast<int>(min), static_cast<int>(max)))
                value = static_cast<Uint>(edited);
        }
    } // namespace

    void RendererSettingsInspector::Draw(Entity entity, RendererSettingsComponent& component)
    {
        // Same pick as Scene::UpdateRendering: the first active component of the registry
        entt::entity winner = entt::null;
        for(const auto& [other, settings] : entity.GetScene()->GetRegistry().view<RendererSettingsComponent>().each())
        {
            if(settings.Active)
            {
                winner = other;
                break;
            }
        }

        if(!component.Active)
            EditorUI::THint(winner == entt::null ? "Switched off: the scene renders with the default settings" : "Switched off: the scene uses another Renderer Settings component", EditorUI::Colors::Warning);
        else if(winner != static_cast<entt::entity>(entity))
            EditorUI::THint("Not used: another active Renderer Settings component comes first in the scene", EditorUI::Colors::Warning);

        EditorUI::ScopedBoldValues boldValues; // Like the Inspector's other rows
        DrawProfile(component);

        const RenderProfile profile = Core::GetRenderer()->GetRenderProfile();
        RenderSettings& settings = component.GetProfileSettings(profile);
        const RenderSettings& defaults = RenderSettings::GetDefault(profile);
        const auto section = [&](const char* id, auto draw) { // Labels repeat between sections (Quality, Intensity...), they make the widget IDs
            ImGui::PushID(id);
            (this->*draw)(settings, defaults);
            ImGui::PopID();
        };
        section("General", &RendererSettingsInspector::DrawGeneral);
        section("Shadows", &RendererSettingsInspector::DrawShadows);
        section("LocalShadows", &RendererSettingsInspector::DrawLocalShadows);
        section("AmbientOcclusion", &RendererSettingsInspector::DrawAmbientOcclusion);
        section("Reflections", &RendererSettingsInspector::DrawReflections);
        section("GlobalIllumination", &RendererSettingsInspector::DrawGlobalIllumination);
        section("Bloom", &RendererSettingsInspector::DrawBloom);
        section("PostProcess", &RendererSettingsInspector::DrawPostProcess);
        section("ColorGrading", &RendererSettingsInspector::DrawColorGrading);
        section("AntiAliasing", &RendererSettingsInspector::DrawAntiAliasing);
        section("ParticlesAnimation", &RendererSettingsInspector::DrawParticlesAnimation);
        section("Occlusion", &RendererSettingsInspector::DrawOcclusion);
        section("Lod", &RendererSettingsInspector::DrawLod);
        section("DebugViews", &RendererSettingsInspector::DrawDebugViews);
    }

    void RendererSettingsInspector::DrawProfile(RendererSettingsComponent& component)
    {
        Renderer* renderer = Core::GetRenderer();
        const RenderProfile current = renderer->GetRenderProfile();
        const RenderProfile other = current == RenderProfile::MOBILE ? RenderProfile::DESKTOP : RenderProfile::MOBILE;

        EditorUI::TLabel("Profile");
        const float buttonWidth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        constexpr std::array<std::pair<RenderProfile, const char*>, 2> profiles = { { { RenderProfile::DESKTOP, "DESKTOP" }, { RenderProfile::MOBILE, "MOBILE" } } };
        for(const auto& [profile, name] : profiles)
        {
            const bool selected = profile == current;
            if(selected)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if(ImGui::Button(name, ImVec2(buttonWidth, 0.0f)))
                renderer->SetRenderProfile(profile);
            if(selected)
                ImGui::PopStyleColor();
            if(profile == RenderProfile::DESKTOP)
                ImGui::SameLine();
        }
        EditorUI::TRowHelp("Every scene has two sets of settings: Windows builds use Desktop, Android builds use Mobile.\n\n"
                           "You edit the selected one, and every viewport shows it: pick Mobile to see what a phone will draw.");

        EditorUI::TLabel("Tools");
        if(ImGui::Button("RESET"))
            component.GetProfileSettings(current) = RenderSettings::Default(current);
        EditorUI::ItemHelp("Every setting of this profile back to its default. The other profile stays as it is.\n\nTo reset a single setting, use the arrow next to its name.");
        ImGui::SameLine();
        if(ImGui::Button(current == RenderProfile::MOBILE ? "COPY FROM DESKTOP" : "COPY FROM MOBILE", ImVec2(-FLT_MIN, 0.0f)))
            component.GetProfileSettings(current) = component.GetProfileSettings(other);
        EditorUI::ItemHelp("Replaces every setting of this profile with the other profile's.");

        EditorUI::TCheckbox("Show Advanced", &mShowAdvanced);
        EditorUI::TRowHelp("Shows the fine tuning rows of each section. You rarely need them: the Quality presets set most of them for you.\n\n"
                           "Hiding them keeps their values.");
    }

    void RendererSettingsInspector::DrawGeneral(RenderSettings& settings, const RenderSettings& defaults)
    {
        if(!EditorUI::TSection({ .Title = "General", .Help = "The settings with the biggest effect on looks and speed. Start here when the game runs too slowly.", .DefaultOpen = true }))
            return;

        int overall = FindOverallQuality(settings);
        if(EditorUI::TCombo("Overall Quality", &overall, OVERALL_QUALITY_NAMES.data(), static_cast<int>(OVERALL_QUALITY_NAMES.size())) && overall > 0)
            ApplyOverallQuality(settings, overall - 1);
        EditorUI::TRowHelp("Sets the Quality of Shadows, Ambient Occlusion and Bloom in one go. It doesn't switch them on or off.\n\n"
                           "Low is made for phones, Ultra for gaming PCs. Custom = the three don't match.\n\n"
                           "Ultra keeps Ambient Occlusion at High: its own Ultra costs a lot more for a small difference.");

        // Applied on release: each change rebuilds the scene targets of every graph
        if(!mEditingRenderScale)
            mRenderScale = settings.RenderScale;
        EditorUI::TSliderFloat("Render Scale", &mRenderScale, RenderScaleSettings::MIN_SCALE, RenderScaleSettings::MAX_SCALE, "%.2fx");
        mEditingRenderScale = ImGui::IsItemActive();
        if(ImGui::IsItemDeactivatedAfterEdit())
            settings.RenderScale = mRenderScale;
        EditorUI::TRowHelp("Resolution of the 3D scene. 1.00 = full, 0.50 = half the width and height: a quarter of the pixels.\n\n"
                           "The strongest way to make a slow device faster. Lower looks softer, the game's UI always stays sharp.\n\n"
                           "Applied when you let go of the slider.", settings.RenderScale, defaults.RenderScale);

        const bool desktop = IsDesktopProfile();
        if(desktop)
        {
            EditorUI::TComboEnum("Shading", settings.Lighting.Shading, SHADING_NAMES);
            EditorUI::TRowHelp("How materials react to light.\n\n"
                               "Full PBR: the most realistic. Needed for Local Shadows, Exposure and the Tonemapper.\n"
                               "Mobile: simpler and faster, the same one Android uses.", settings.Lighting.Shading, defaults.Lighting.Shading);
        }
        else
        {
            EditorUI::TLabel("Shading");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(SHADING_NAMES[0]);
            EditorUI::TRowHelp("Phones always use the Mobile shading. Full PBR exists in the Desktop profile only.");
        }

        // Full PBR clusters its point/spot lights (a pixel pays for the ones reaching it), Mobile loops every light per pixel
        const bool fullPBR = UsesFullPBR(settings);
        EditorUI::TDragInteger("Max Lights", &settings.Lighting.MaxLights, 0.25f, 1, static_cast<int>(fullPBR ? GeometryPass::MAX_CLUSTERED_LIGHTS : GeometryPass::MAX_LIGHTS));
        EditorUI::TRowHelp(fullPBR ? "Most lights used at once. With more in view the nearest ones win, the sun always stays.\n\n"
                                     "Hundreds are fine: a pixel only pays for the lights that reach it. Keep the Radius of your lights small to keep it fast."
                                   : "Most lights used at once. With more in view the nearest ones win, the sun always stays.\n\n"
                                     "Every lit pixel pays for every one of them, so keep it low: 8 is a good limit for phones.", settings.Lighting.MaxLights, defaults.Lighting.MaxLights);

        if(mShowAdvanced && desktop)
        {
            ImGui::BeginDisabled(!fullPBR);
            EditorUI::TDragFloat("Cluster Distance", &settings.Lighting.ClusterDistance, 1.0f, LightingSettings::MIN_CLUSTER_DISTANCE, LightingSettings::MAX_CLUSTER_DISTANCE, "%.0f m");
            EditorUI::TRowHelp("How far from the camera lights are sorted into fine groups. Set it to about how far away your lamps are visible. It changes the speed, never the picture.\n\n"
                               "Needs Full PBR.", settings.Lighting.ClusterDistance, defaults.Lighting.ClusterDistance);
            ImGui::EndDisabled();
        }
    }

    void RendererSettingsInspector::DrawShadows(RenderSettings& settings, const RenderSettings& defaults)
    {
        ShadowSettings& shadows = settings.Shadows;
        if(!EditorUI::TSection({ .Title = "Shadows",
                                 .Help = "Shadows of the sun (the Directional Light). Lamps have their own: Local Shadows.\n\nCost: objects that cast a shadow are drawn again, up to 3 times.",
                                 .Summary = GetQualityName(shadows.Quality),
                                 .Enabled = &shadows.Enable }))
            return;

        ImGui::BeginDisabled(!shadows.Enable);
        QualityRow(shadows, defaults.Shadows,
                   "How sharp and smooth the shadows are.\n\n"
                   "Low: crisp edges, the fastest. For phones\nMedium: softer edges, more detail in the distance\nHigh: the softest edges\n"
                   "Ultra: High with 4 times the detail, takes 96 MB of GPU memory. For PCs\n\nPicking one also resets the rows it drives under Advanced.");
        EditorUI::TDragFloat("Distance", &shadows.Distance, 0.5f, 1.0f, 2000.0f, "%.1f m");
        EditorUI::TRowHelp("How far from the camera shadows are visible.\n\nShadows look blurry or blocky? Lower this first: the same detail is then spread over a smaller area.",
                           shadows.Distance, defaults.Shadows.Distance);

        if(mShowAdvanced)
        {
            const ShadowSettings preset = GetPresetDefaults(shadows, defaults.Shadows);
            EditorUI::TSeparator("Advanced", true);
            EditorUI::TSliderFloat("Fade Range", &shadows.FadeRange, 0.0f, 0.5f, "%.2f");
            EditorUI::TRowHelp("The last part of Distance, over which shadows fade out. 0 = they end in a hard line.", shadows.FadeRange, preset.FadeRange);

            constexpr std::array<int, 3> cascadeCounts = { 1, 2, 3 };
            constexpr std::array<const char*, 3> cascadeNames = { "1", "2", "3" };
            static_assert(cascadeCounts.back() == MAX_SHADOW_CASCADE_COUNT);
            EditorUI::TComboValues("Cascades", shadows.CascadeCount, cascadeNames, cascadeCounts);
            EditorUI::TRowHelp("The view is cut into this many zones, each with its own shadow map: sharp near the camera, coarser far away.\n\n"
                               "More = sharper shadows near you, but every zone draws its shadow casters again. Debug Views > Show Cascades colors them.\n\nIn scripts: CascadeCount",
                               shadows.CascadeCount, preset.CascadeCount);

            constexpr std::array<Uint, 4> resolutions = { 512, 1024, 2048, 4096 };
            constexpr std::array<const char*, 4> resolutionNames = { "512", "1024", "2048", "4096" };
            static_assert(resolutions.front() == ShadowSettings::MIN_RESOLUTION && resolutions.back() == ShadowSettings::MAX_RESOLUTION);
            EditorUI::TComboValues("Resolution", shadows.Resolution, resolutionNames, resolutions);
            EditorUI::TRowHelp("Detail of each cascade's shadow map. GPU memory for each one: 1024 = 2 MB, 2048 = 8 MB, 4096 = 32 MB.", shadows.Resolution, preset.Resolution);

            constexpr std::array<int, 3> filterSizes = { 3, 5, 7 };
            constexpr std::array<const char*, 3> filterNames = { "Small (3x3)", "Medium (5x5)", "Large (7x7)" };
            EditorUI::TComboValues("Softness", shadows.FilterSize, filterNames, filterSizes);
            EditorUI::TRowHelp("How wide the edges of the shadows are blurred. Every lit pixel reads the shadow map 4, 9 or 16 times for it.\n\nIn scripts: FilterSize", shadows.FilterSize, preset.FilterSize);

            EditorUI::TSliderFloat("Split Lambda", &shadows.CascadeSplitLambda, 0.0f, 1.0f, "%.2f");
            EditorUI::TRowHelp("How the cascades share Distance. 1 = most detail close to the camera, 0 = spread evenly.\n\nIn scripts: CascadeSplitLambda", shadows.CascadeSplitLambda, preset.CascadeSplitLambda);
            EditorUI::TSliderFloat("Cascade Blend", &shadows.CascadeBlend, 0.0f, 0.5f, "%.2f");
            EditorUI::TRowHelp("Mixes neighboring cascades where they meet. Raise it when you see a line on the ground where shadows suddenly get blurrier.", shadows.CascadeBlend, preset.CascadeBlend);
            EditorUI::TCheckbox("Dithered Blend", &shadows.DitheredBlend);
            EditorUI::TRowHelp("Blends the cascades with a fine noise instead of reading both. Faster, slightly grainy where they meet.", shadows.DitheredBlend, preset.DitheredBlend);

            EditorUI::TDragFloat("Normal Bias", &shadows.NormalBias, 0.05f, 0.0f, 10.0f, "%.2f");
            EditorUI::TRowHelp("Raise it when lit surfaces show dark stripes or dots (\"shadow acne\"). Too high and thin shadows disappear.", shadows.NormalBias, preset.NormalBias);
            EditorUI::TDragFloat("Depth Bias", &shadows.DepthBiasConstant, 0.05f, 0.0f, 100.0f, "%.2f");
            EditorUI::TRowHelp("The second cure for dark stripes, try Normal Bias first. Lower it when shadows look detached from their objects.\n\nIn scripts: DepthBiasConstant",
                               shadows.DepthBiasConstant, preset.DepthBiasConstant);
            EditorUI::TDragFloat("Slope Bias", &shadows.DepthBiasSlope, 0.05f, 0.0f, 100.0f, "%.2f");
            EditorUI::TRowHelp("Like Depth Bias, but stronger the lower the angle the sun hits a surface at.\n\nIn scripts: DepthBiasSlope", shadows.DepthBiasSlope, preset.DepthBiasSlope);
            EditorUI::TDragFloat("Bias Limit", &shadows.DepthBiasClamp, 0.05f, 0.0f, 100.0f, "%.2f");
            EditorUI::TRowHelp("The most the two depth biases may add up to. 0 = no limit.\n\nIn scripts: DepthBiasClamp", shadows.DepthBiasClamp, preset.DepthBiasClamp);
        }
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawLocalShadows(RenderSettings& settings, const RenderSettings& defaults)
    {
        LocalShadowSettings& local = settings.LocalShadows;
        const bool fullPBR = UsesFullPBR(settings);
        String summary = "Not available";
        if(fullPBR)
            summary = local.MaxShadowedLights == 0 ? String("Off") : std::format("Up to {} light{}", local.MaxShadowedLights, local.MaxShadowedLights == 1 ? "" : "s");
        if(!EditorUI::TSection({ .Title = "Local Shadows",
                                 .Help = "Shadows of Point and Spot lights. Also turn on Cast Shadows on the light itself.\n\n"
                                         "Cost: a shadow is kept and only drawn again when its light or something near it moves, so still lamps are cheap.\n\nDesktop with Full PBR only.",
                                 .Summary = summary.c_str() }))
            return;

        if(!fullPBR)
            EditorUI::THint(IsDesktopProfile() ? "Needs General > Shading: Full PBR" : "Desktop only: Point and Spot lights cast no shadows on phones", EditorUI::Colors::Warning);

        ImGui::BeginDisabled(!fullPBR);
        SliderUint("Max Lights", local.MaxShadowedLights, 0, LocalShadowSettings::MAX_SHADOWED_LIGHTS);
        EditorUI::TRowHelp("How many lights may cast shadows at the same time, the ones largest on screen win. 0 = no local shadows.\n\n"
                           "A Spot light is cheap. A Point light shines in every direction and needs six times as much.\n\nIn scripts: MaxShadowedLights",
                           local.MaxShadowedLights, defaults.LocalShadows.MaxShadowedLights);

        ImGui::BeginDisabled(local.MaxShadowedLights == 0);
        constexpr std::array<int, 3> filterSizes = { 1, 3, 5 };
        constexpr std::array<const char*, 3> filterNames = { "Hard", "Small (3x3)", "Medium (5x5)" };
        EditorUI::TComboValues("Softness", local.FilterSize, filterNames, filterSizes);
        EditorUI::TRowHelp("How wide the edges of the shadows are blurred. Softer costs more for every pixel these lights reach.\n\nIn scripts: FilterSize",
                           local.FilterSize, defaults.LocalShadows.FilterSize);

        if(mShowAdvanced)
        {
            EditorUI::TSeparator("Advanced", true);
            constexpr std::array<Uint, 4> atlasSizes = { 1024, 2048, 4096, 8192 };
            constexpr std::array<const char*, 4> atlasNames = { "1024", "2048", "4096", "8192" };
            static_assert(atlasSizes.front() == LocalShadowSettings::MIN_ATLAS_RESOLUTION && atlasSizes.back() == LocalShadowSettings::MAX_ATLAS_RESOLUTION);
            EditorUI::TComboValues("Atlas Resolution", local.AtlasResolution, atlasNames, atlasSizes);
            EditorUI::TRowHelp("Size of the one texture all local shadows share. Higher = sharper. GPU memory: 2048 = 8 MB, 4096 = 32 MB, 8192 = 128 MB.",
                               local.AtlasResolution, defaults.LocalShadows.AtlasResolution);
            SliderUint("Updates Per Frame", local.UpdatesPerFrame, 1, 8);
            EditorUI::TRowHelp("How many lights may redraw their shadow in one frame, the others wait. Raise it when the shadows of moving objects lag behind.",
                               local.UpdatesPerFrame, defaults.LocalShadows.UpdatesPerFrame);
            EditorUI::TDragFloat("Normal Bias", &local.NormalBias, 0.05f, 0.0f, 8.0f, "%.2f");
            EditorUI::TRowHelp("Raise it when surfaces near a lamp show dark stripes or dots. To fix a single light, use its own Shadow Bias.", local.NormalBias, defaults.LocalShadows.NormalBias);
            EditorUI::TDragFloat("Depth Bias", &local.DepthBiasConstant, 0.05f, 0.0f, 8.0f, "%.2f");
            EditorUI::TRowHelp("The second cure for dark stripes, try Normal Bias first. Lower it when shadows look detached from their objects.\n\nIn scripts: DepthBiasConstant",
                               local.DepthBiasConstant, defaults.LocalShadows.DepthBiasConstant);
            EditorUI::TDragFloat("Slope Bias", &local.DepthBiasSlope, 0.05f, 0.0f, 8.0f, "%.2f");
            EditorUI::TRowHelp("Like Depth Bias, but stronger the lower the angle the lamp hits a surface at.\n\nIn scripts: DepthBiasSlope", local.DepthBiasSlope, defaults.LocalShadows.DepthBiasSlope);
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawAmbientOcclusion(RenderSettings& settings, const RenderSettings& defaults)
    {
        AmbientOcclusionSettings& ao = settings.AO;
        if(!EditorUI::TSection({ .Title = "Ambient Occlusion",
                                 .Help = "Darkens corners, creases and the ground under objects, where little light gets in. Makes things look like they stand on the floor instead of floating.\n\n"
                                         "Cost: several extra passes over the screen. High for phones, small for a PC.",
                                 .Summary = GetQualityName(ao.Quality),
                                 .Enabled = &ao.Enable }))
            return;

        ImGui::BeginDisabled(!ao.Enable);
        QualityRow(ao, defaults.AO,
                   "How clean the effect is, and how still it stays while the camera moves.\n\nLow: the fastest, can look a little noisy. For phones\n"
                   "Medium: cleaner, but thin things like railings and chair legs can shimmer. For slower PCs\n"
                   "High: full resolution, steady. The best choice for PCs\nUltra: slightly steadier and more exact, costs a lot more\n\nPicking one also resets the rows it drives under Advanced.");
        EditorUI::TSliderFloat("Intensity", &ao.Intensity, 0.1f, 4.0f, "%.2f");
        EditorUI::TRowHelp("How dark the corners get. 1 = natural, high values soon look dirty.", ao.Intensity, defaults.AO.Intensity);
        EditorUI::TDragFloat("Radius", &ao.Radius, 0.01f, 0.01f, 10.0f, "%.2f m");
        EditorUI::TRowHelp("How far the darkening reaches out of a corner. Small = fine creases, large = soft shade under tables and cars.", ao.Radius, defaults.AO.Radius);

        if(mShowAdvanced)
        {
            const AmbientOcclusionSettings preset = GetPresetDefaults(ao, defaults.AO);
            EditorUI::TSeparator("Advanced", true);
            EditorUI::TSliderFloat("Falloff", &ao.FalloffRange, 0.05f, 1.0f, "%.2f");
            EditorUI::TRowHelp("The part of Radius over which the effect fades out. Higher = softer.\n\nIn scripts: FalloffRange", ao.FalloffRange, preset.FalloffRange);
            EditorUI::TDragFloat("Max Distance", &ao.MaxDistance, 0.5f, 1.0f, 1000.0f, "%.1f m");
            EditorUI::TRowHelp("Objects farther from the camera than this don't get the effect.", ao.MaxDistance, preset.MaxDistance);
            EditorUI::TSliderFloat("Resolution", &ao.ResolutionScale, 0.25f, 1.0f, "%.2fx");
            EditorUI::TRowHelp("Resolution the effect is calculated at. 0.50 = a quarter of the pixels: a lot faster, but thin things like railings can shimmer when the camera moves.\n\n"
                               "In scripts: ResolutionScale", ao.ResolutionScale, preset.ResolutionScale);
            EditorUI::TSliderInt("Directions", &ao.SliceCount, 1, 8);
            EditorUI::TRowHelp("In how many directions each pixel looks for nearby surfaces. More = less noise, and the cost grows with it.\n\nIn scripts: SliceCount", ao.SliceCount, preset.SliceCount);
            EditorUI::TSliderInt("Steps", &ao.StepsPerSlice, 1, 16);
            EditorUI::TRowHelp("How many points are checked along each direction. Raise it together with a large Radius.\n\nIn scripts: StepsPerSlice", ao.StepsPerSlice, preset.StepsPerSlice);
            EditorUI::TSliderInt("Blur Radius", &ao.BlurRadius, 0, 6);
            EditorUI::TRowHelp("Smooths the noise away and keeps the effect still while the camera moves. High values soften fine creases. 0 = no blur.", ao.BlurRadius, preset.BlurRadius);
            EditorUI::TSliderFloat("Blur Sharpness", &ao.BlurSharpness, 0.0f, 32.0f, "%.1f");
            EditorUI::TRowHelp("Keeps the blur from running over the edges of objects. Raise it when you see a soft rim around them.", ao.BlurSharpness, preset.BlurSharpness);
            EditorUI::TCheckbox("Accurate Normals", &ao.AccurateNormals);
            EditorUI::TRowHelp("Cleaner results along the edges of objects, for a few more texture reads.", ao.AccurateNormals, preset.AccurateNormals);
        }
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawReflections(RenderSettings& settings, const RenderSettings& defaults)
    {
        ReflectionSettings& reflections = settings.Reflections;
        if(!EditorUI::TSection({ .Title = "Reflections",
                                 .Help = "Objects mirror the sky and take their ambient light from it. Metals need it to look like metal. They mirror the sky only, not other objects.\n\n"
                                         "Off: the Environment's ambient colors light the scene.\n\nCost: small, the sky is only captured again when it changes.",
                                 .Enabled = &reflections.Enable }))
            return;

        ImGui::BeginDisabled(!reflections.Enable);
        EditorUI::TDragFloat("Intensity", &reflections.Intensity, 0.01f, 0.0f, 4.0f, "%.2f");
        EditorUI::TRowHelp("Strength of the reflections. 1 = realistic.\n\nThe soft ambient light has its own control: Environment > Ambient Light > Strength.",
                           reflections.Intensity, defaults.Reflections.Intensity);

        constexpr std::array<Uint, 4> resolutions = { 32, 64, 128, 256 };
        constexpr std::array<const char*, 4> resolutionNames = { "32", "64", "128", "256" };
        static_assert(resolutions.front() == ReflectionSettings::MIN_RESOLUTION && resolutions.back() == ReflectionSettings::MAX_RESOLUTION);
        EditorUI::TComboValues("Resolution", reflections.Resolution, resolutionNames, resolutions);
        EditorUI::TRowHelp("How sharp the sky looks in polished surfaces. Rough ones hardly change.\n\nGPU memory: 64 = 0.5 MB, 128 = 2 MB, 256 = 8 MB.",
                           reflections.Resolution, defaults.Reflections.Resolution);
        EditorUI::TCheckbox("Time Sliced", &reflections.TimeSliced);
        EditorUI::TRowHelp("For games with a moving sun: spreads the work of capturing a changed sky over 8 frames, so no single frame gets slow. Reflections then lag a few frames behind the sky.",
                           reflections.TimeSliced, defaults.Reflections.TimeSliced);
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawBloom(RenderSettings& settings, const RenderSettings& defaults)
    {
        BloomSettings& bloom = settings.Bloom;
        if(!EditorUI::TSection({ .Title = "Bloom",
                                 .Help = "Very bright things glow: lamps, fire, the sun, emissive materials.\n\nCost: several extra passes over the screen. High for phones, small for a PC.",
                                 .Summary = GetQualityName(bloom.Quality),
                                 .Enabled = &bloom.Enable }))
            return;

        ImGui::BeginDisabled(!bloom.Enable);
        QualityRow(bloom, defaults.Bloom,
                   "How wide and smooth the glow is.\n\nLow: a small glow, the fastest. For phones\nMedium: wider and smoother\nHigh: wide, made for PCs\n"
                   "Ultra: the widest glow, made for PCs\n\nPicking one also resets the rows it drives under Advanced.");
        EditorUI::TDragFloat("Intensity", &bloom.Intensity, 0.01f, 0.0f, 10.0f, "%.2f");
        EditorUI::TRowHelp("Strength of the glow. 0 = none.", bloom.Intensity, defaults.Bloom.Intensity);
        EditorUI::TDragFloat("Threshold", &bloom.Threshold, 0.01f, 0.0f, 20.0f, "%.2f");
        EditorUI::TRowHelp("How bright something has to be before it glows. 1 = about the brightness of white.\n\n"
                           "The whole picture glows? Raise it. Your lamps don't? Lower it, or raise the emission Intensity of their material.", bloom.Threshold, defaults.Bloom.Threshold);
        EditorUI::TSliderFloat("Scatter", &bloom.Scatter, 0.05f, 0.95f, "%.2f");
        EditorUI::TRowHelp("How far the glow spreads. Low = tight around the light, high = a soft haze.", bloom.Scatter, defaults.Bloom.Scatter);
        EditorUI::TColorEdit3("Tint", glm::value_ptr(bloom.Tint));
        EditorUI::TRowHelp("Color of the glow. White keeps the light's own color.", bloom.Tint, defaults.Bloom.Tint);

        if(mShowAdvanced)
        {
            const BloomSettings preset = GetPresetDefaults(bloom, defaults.Bloom);
            EditorUI::TSeparator("Advanced", true);
            EditorUI::TSliderFloat("Knee", &bloom.Knee, 0.0f, 1.0f, "%.2f");
            EditorUI::TRowHelp("How gently the glow sets in around the Threshold. 0 = suddenly, 1 = very gradually.", bloom.Knee, preset.Knee);
            EditorUI::TSliderInt("Mip Count", &bloom.MipCount, BloomSettings::MIN_MIP_COUNT, BloomSettings::MAX_MIP_COUNT);
            EditorUI::TRowHelp("How many blur steps the glow is made of. Each one makes it wider and costs two more passes.", bloom.MipCount, preset.MipCount);
            EditorUI::TCheckbox("HQ Filter", &bloom.HighQualityFilter);
            EditorUI::TRowHelp("A smoother blur. Off: faster, can look blocky around small lights.\n\nIn scripts: HighQualityFilter", bloom.HighQualityFilter, preset.HighQualityFilter);
            EditorUI::TCheckbox("HQ Composite", &bloom.HighQualityComposite);
            EditorUI::TRowHelp("Smooths the glow once more while it is added to the picture.\n\nIn scripts: HighQualityComposite", bloom.HighQualityComposite, preset.HighQualityComposite);
            EditorUI::TCheckbox("Anti Flicker", &bloom.AntiFlicker);
            EditorUI::TRowHelp("Stops tiny bright spots from flashing when the camera moves.", bloom.AntiFlicker, preset.AntiFlicker);
            EditorUI::TDragFloat("Brightness Limit", &bloom.ClampValue, 10.0f, 1.0f, 65000.0f, "%.0f");
            EditorUI::TRowHelp("Anything brighter counts as this bright. Lower it when a single extreme highlight glows too much.\n\nIn scripts: ClampValue", bloom.ClampValue, preset.ClampValue);

            const bool supportsCompute = Core::GetRenderer()->GetRHI()->SupportsCompute();
            ImGui::BeginDisabled(!supportsCompute);
            EditorUI::TCheckbox("Use Compute", &bloom.UseCompute);
            EditorUI::TRowHelp(supportsCompute ? "Another way to calculate the same glow, made for PCs. Leave it off in the Mobile profile: phones are faster without it."
                                               : "This GPU doesn't support it, the glow is calculated the other way.", bloom.UseCompute, preset.UseCompute);
            ImGui::EndDisabled();
        }
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawPostProcess(RenderSettings& settings, const RenderSettings& defaults)
    {
        PostProcessSettings& post = settings.PostProcess;
        if(!EditorUI::TSection({ .Title = "Post Process", .Help = "Final touches on the finished picture: overall brightness, darker screen edges, film grain. The game's UI is not affected." }))
            return;

        // PostProcessPBR.glsl only: the Mobile shading model's post process is ACES without exposure
        ImGui::BeginDisabled(!UsesFullPBR(settings));
        EditorUI::TSliderFloat("Exposure", &post.Exposure, -4.0f, 4.0f, "%+.2f EV");
        EditorUI::TRowHelp("Brightness of the whole picture, like on a camera. +1 = twice as bright, -1 = half.\n\nNeeds Full PBR.", post.Exposure, defaults.PostProcess.Exposure);
        EditorUI::TComboEnum("Tonemapper", post.Tonemap, TONEMAPPER_NAMES);
        EditorUI::TRowHelp("How very bright light is turned into colors a screen can show.\n\n"
                           "ACES: strong contrast, like a movie. What phones always use\n"
                           "PBR Neutral: colors stay as you picked them, best for judging materials\n"
                           "AgX: soft, strong colored lights fade to white\n\nNeeds Full PBR.", post.Tonemap, defaults.PostProcess.Tonemap);
        ImGui::EndDisabled();

        EditorUI::TSliderFloat("Vignette", &post.VignetteIntensity, 0.0f, 1.0f, "%.2f");
        EditorUI::TRowHelp("Darkens the edges of the screen, which draws the eye to the middle. 0 = off.\n\nIn scripts: VignetteIntensity", post.VignetteIntensity, defaults.PostProcess.VignetteIntensity);
        ImGui::BeginDisabled(post.VignetteIntensity <= 0.0f);
        EditorUI::TSliderFloat("Vignette Softness", &post.VignetteSoftness, 0.01f, 1.0f, "%.2f");
        EditorUI::TRowHelp("Low = a hard dark frame, high = a gradual shade.", post.VignetteSoftness, defaults.PostProcess.VignetteSoftness);
        ImGui::EndDisabled();
        EditorUI::TSliderFloat("Grain", &post.Grain, 0.0f, 0.15f, "%.3f");
        EditorUI::TRowHelp("Noise like on old film. 0 = off, 0.03 = subtle.", post.Grain, defaults.PostProcess.Grain);
    }

    void RendererSettingsInspector::DrawColorGrading(RenderSettings& settings, const RenderSettings& defaults)
    {
        ColorGradingSettings& grading = settings.ColorGrading;
        if(!EditorUI::TSection({ .Title = "Color Grading",
                                 .Help = "Gives the game its mood: cold and grey, warm and rich. Works on the whole scene, not on the UI.\n\nCost: very small, also on phones.",
                                 .Enabled = &grading.Enable }))
            return;

        constexpr ImGuiColorEditFlags COLOR_FLAGS = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR;
        const ColorGradingSettings& neutral = defaults.ColorGrading;

        ImGui::BeginDisabled(!grading.Enable);
        EditorUI::TSliderFloat("Temperature", &grading.Temperature, -100.0f, 100.0f, "%.0f");
        EditorUI::TRowHelp("Left = cold and blue (winter, night), right = warm and orange (summer, candle light).", grading.Temperature, neutral.Temperature);
        EditorUI::TSliderFloat("Tint", &grading.Tint, -100.0f, 100.0f, "%.0f");
        EditorUI::TRowHelp("Left = green, right = magenta. Removes a color cast or adds an uneasy one.", grading.Tint, neutral.Tint);
        EditorUI::TSliderFloat("Saturation", &grading.Saturation, 0.0f, 2.0f, "%.2f");
        EditorUI::TRowHelp("How strong the colors are. 0 = black and white, 1 = unchanged, 2 = very colorful.", grading.Saturation, neutral.Saturation);
        EditorUI::TSliderFloat("Contrast", &grading.Contrast, 0.5f, 2.0f, "%.2f");
        EditorUI::TRowHelp("Difference between dark and bright. Below 1 = flat and pale, above 1 = punchy.", grading.Contrast, neutral.Contrast);
        EditorUI::TColorEdit3("Filter", glm::value_ptr(grading.Filter), COLOR_FLAGS);
        EditorUI::TRowHelp("The picture is seen through glass of this color. White = unchanged.", grading.Filter, neutral.Filter);

        EditorUI::TSeparator("By Brightness", true);
        EditorUI::TColorEdit3("Shadows", glm::value_ptr(grading.Lift), COLOR_FLAGS);
        EditorUI::TRowHelp("Added to the dark parts. Black = unchanged, a very dark blue gives nights their color.\n\nIn scripts: Lift", grading.Lift, neutral.Lift);
        EditorUI::TColorEdit3("Midtones", glm::value_ptr(grading.Gamma), COLOR_FLAGS);
        EditorUI::TRowHelp("Brightens or colors everything between dark and bright. White = unchanged, values above 1 are brighter.\n\nIn scripts: Gamma", grading.Gamma, neutral.Gamma);
        EditorUI::TColorEdit3("Highlights", glm::value_ptr(grading.Gain), COLOR_FLAGS);
        EditorUI::TRowHelp("Multiplies the picture, so the bright parts change the most. White = unchanged.\n\nIn scripts: Gain", grading.Gain, neutral.Gain);
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawAntiAliasing(RenderSettings& settings, const RenderSettings& defaults)
    {
        // Desktop only: the Mobile profile shows it greyed out with why, its saved value is never read on a phone
        AntiAliasingSettings& aa = settings.AntiAliasing;
        const bool desktop = IsDesktopProfile();
        const bool wasEnabled = desktop && aa.Mode == AntiAliasingMode::SMAA;
        bool enabled = wasEnabled;
        const bool open = EditorUI::TSection({ .Title = "Anti-Aliasing",
                                               .Help = "Smooths the jagged edges of 3D objects (SMAA). Textures stay sharp and nothing smears when the camera moves.\n\n"
                                                       "Cost: three passes over the screen, small for a PC. Desktop only.",
                                               .Summary = "SMAA",
                                               .Enabled = &enabled,
                                               .Available = desktop });
        if(enabled != wasEnabled)
            aa.Mode = enabled ? AntiAliasingMode::SMAA : AntiAliasingMode::OFF;
        if(!open)
            return;

        if(!desktop)
            EditorUI::THint("Desktop only: it would cost phones too much", EditorUI::Colors::Warning);
        ImGui::BeginDisabled(!enabled);
        EditorUI::TSliderFloat("Edge Threshold", &aa.EdgeThreshold, AntiAliasingSettings::MIN_EDGE_THRESHOLD, AntiAliasingSettings::MAX_EDGE_THRESHOLD, "%.2f");
        EditorUI::TRowHelp("How much an edge has to stand out before it is smoothed. Lower it when you still see jagged edges, that costs a little more.",
                           aa.EdgeThreshold, defaults.AntiAliasing.EdgeThreshold);
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawParticlesAnimation(RenderSettings& settings, const RenderSettings& defaults)
    {
        if(!EditorUI::TSection({ .Title = "Particles & Animation", .Help = "Upper limits that keep big fights and crowds from slowing the game down." }))
            return;

        EditorUI::TDragInteger("Max Particles", &settings.Particles.MaxParticles, 64.0f, 0, 1 << 20);
        EditorUI::TRowHelp("Most particles alive at once, all effects together. Once it is reached no new ones appear until others are gone.",
                           settings.Particles.MaxParticles, defaults.Particles.MaxParticles);
        EditorUI::TSliderFloat("Particle Amount", &settings.Particles.EmissionQuality, ParticleSettings::MIN_EMISSION_QUALITY, 1.0f, "%.2f");
        EditorUI::TRowHelp("Thins out every effect at once. 1 = as designed, 0.5 = half the particles. Good for weak phones.\n\nIn scripts: EmissionQuality",
                           settings.Particles.EmissionQuality, defaults.Particles.EmissionQuality);
        EditorUI::TDragInteger("Max Joints", &settings.Animation.MaxSkinMatrices, 16.0f, 0, 1 << 18);
        EditorUI::TRowHelp("Most bones drawn in a frame, all animated characters together. A typical character has 50 to 100.\n\nCharacters are missing in a crowd? Raise it.\n\nIn scripts: MaxSkinMatrices",
                           settings.Animation.MaxSkinMatrices, defaults.Animation.MaxSkinMatrices);
    }

    void RendererSettingsInspector::DrawOcclusion(RenderSettings& settings, const RenderSettings& defaults)
    {
        OcclusionSettings& occlusion = settings.Occlusion;
        if(!EditorUI::TSection({ .Title = "Occlusion Culling",
                                 .Help = "Skips objects that are completely hidden behind others. It changes the speed, never the picture.\n\n"
                                         "Helps in buildings and cities. In open landscapes little is hidden, switch it off there: it costs some CPU time.",
                                 .Enabled = &occlusion.Enable }))
            return;

        ImGui::BeginDisabled(!occlusion.Enable);
        SliderUint("Max Occluders", occlusion.MaxOccluders, 8, 256);
        EditorUI::TRowHelp("How many objects are used to hide others, the largest on screen first. More finds more hidden objects for more CPU time.",
                           occlusion.MaxOccluders, defaults.Occlusion.MaxOccluders);

        if(mShowAdvanced)
        {
            constexpr std::array<Uint, 5> widths = { 128, 160, 192, 256, 512 }; // 160: the Mobile default
            constexpr std::array<const char*, 5> widthNames = { "128", "160", "192", "256", "512" };
            static_assert(widths.front() == OcclusionSettings::MIN_BUFFER_WIDTH && widths.back() == OcclusionSettings::MAX_BUFFER_WIDTH);
            EditorUI::TComboValues("Buffer Width", occlusion.BufferWidth, widthNames, widths);
            EditorUI::TRowHelp("How precisely hidden objects are found. Higher finds more of them, for more CPU time.", occlusion.BufferWidth, defaults.Occlusion.BufferWidth);
        }
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawLod(RenderSettings& settings, const RenderSettings& defaults)
    {
        LodSettings& lod = settings.Lod;
        if(!EditorUI::TSection({ .Title = "Level of Detail",
                                 .Help = "Far away objects draw simpler copies of themselves: fewer triangles for the graphics card, no visible change. "
                                         "The copies are made when a model is imported (its Generate LODs switch, under the Mesh component, turns them off). "
                                         "Shadows use the same copy as the object.\n\n"
                                         "Costs almost nothing on the CPU and saves GPU time in big levels: forests, cities, crowds.",
                                 .Enabled = &lod.Enable }))
            return;

        ImGui::BeginDisabled(!lod.Enable);
        EditorUI::TSliderFloat("Max Pixel Error", &lod.MaxPixelError, LodSettings::MIN_PIXEL_ERROR, LodSettings::MAX_PIXEL_ERROR, "%.2f px", ImGuiSliderFlags_Logarithmic);
        EditorUI::TRowHelp("How many pixels on screen a simpler copy may differ from the full model before it is used. Smaller keeps full detail "
                           "longer, larger switches sooner and saves more.\n\n1 is invisible in practice. Raise it on weak devices, lower it if you "
                           "see objects change shape as you walk.\n\nIn scripts: Lod.MaxPixelError",
                           lod.MaxPixelError, defaults.Lod.MaxPixelError);
        EditorUI::TSliderFloat("Hide Smaller Than", &lod.MinPixelSize, 0.0f, LodSettings::MAX_MIN_PIXEL_SIZE, lod.MinPixelSize > 0.0f ? "%.1f px" : "Off");
        EditorUI::TRowHelp("Parts of models that cover fewer pixels than this on screen are not drawn at all, nor their shadows: far pebbles, "
                           "bolts, leaves. They would only flicker as single pixels. Measured across the part's bounding sphere, so a long thin "
                           "pole stays.\n\n0 turns it off. Raise it for cluttered outdoor levels.\n\nIn scripts: Lod.MinPixelSize",
                           lod.MinPixelSize, defaults.Lod.MinPixelSize);
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawGlobalIllumination(RenderSettings& settings, const RenderSettings&)
    {
        GISettings& gi = settings.GI;
        Renderer* renderer = Core::GetRenderer();
        const bool fullPBR = UsesFullPBR(settings);
        const GIStats& stats = renderer->GetGIStats();
        constexpr std::array<const char*, 5> qualityNames = { "Off", "Low", "Medium", "High", "Ultra" };
        constexpr std::array<GIQuality, 5> qualities = { GIQuality::OFF, GIQuality::LOW, GIQuality::MEDIUM, GIQuality::HIGH, GIQuality::ULTRA };
        const GIQuality quality = renderer->GetGIQuality();

        String summary = "Not available";
        if(fullPBR)
        {
            if(!gi.Enable)
                summary = "Off";
            else if(quality == GIQuality::OFF)
                summary = "Off on this computer";
            else
                summary = stats.Active ? std::format("{}, {} probes", qualityNames[static_cast<size_t>(quality)], stats.ProbeCount) : String("No GI Volume");
        }
        if(!EditorUI::TSection({ .Title = "Global Illumination",
                                 .Help = "Real-time bounced light. Light probes inside the scene's GI Volume learn how sunlight, sky light and lamps (Point and Spot lights) "
                                         "bounce off walls and floors: rooms the sky can't see go dark, sunlit floors and lamps light the walls around them, and doors "
                                         "block light as soon as they move. Up to 64 lamps reaching the volume count, the brightest first. Glowing materials (Emission) "
                                         "light their surroundings too: a screen, a sign, lava.\n\n"
                                         "Cost: a fraction of a millisecond to a few on the GPU, set per computer by Quality below (never saved in the scene). "
                                         "Changes in the light take a moment to settle.\n\nDesktop with Full PBR only.",
                                 .Summary = summary.c_str(),
                                 .Enabled = &gi.Enable,
                                 .Available = fullPBR }))
            return;

        if(!fullPBR)
            EditorUI::THint(IsDesktopProfile() ? "Needs General > Shading: Full PBR" : "Desktop only: phones keep the sky's flat light", EditorUI::Colors::Warning);
        else if(gi.Enable && quality != GIQuality::OFF && !stats.Active)
            EditorUI::THint("No active GI Volume in this scene: add one (Create > GI Volume) and fit it around the level", EditorUI::Colors::Warning);

        ImGui::BeginDisabled(!fullPBR || !gi.Enable);
        GIQuality edited = quality;
        if(EditorUI::TComboValues("Quality", edited, qualityNames, qualities))
            renderer->SetGIQuality(edited);
        const GIQuality defaultQuality = renderer->GetDefaultGIQuality();
        if(EditorUI::TRowHelp("How dense the probes are and how many rays each casts: more is finer bounced light that reacts faster, for more GPU time. "
                              "This is a setting of this computer, not of the scene: the game picks one from the graphics card at startup (Off on integrated GPUs) "
                              "and a settings menu can change it with Renderer.SetGIQuality.\n\n"
                              "Low: 2 m apart, 96 rays. Medium: 1.5 m, 128. High: 1 m, 192. Ultra: 0.75 m, 256.",
                              edited, defaultQuality))
            renderer->SetGIQuality(defaultQuality);

        if(stats.Active)
        {
            const String emissive = stats.EmissiveMaterials > 0 ? std::format(", {} glowing material{}", stats.EmissiveMaterials, stats.EmissiveMaterials == 1 ? "" : "s") : String();
            const String text = std::format("{} x {} x {} probes {:.2f} m apart, {} rays each, {} refreshed this frame{}{}", stats.ProbeCounts.x, stats.ProbeCounts.y, stats.ProbeCounts.z,
                                            std::min(stats.ProbeSpacing.x, std::min(stats.ProbeSpacing.y, stats.ProbeSpacing.z)), stats.RaysPerProbe, stats.ProbesUpdated,
                                            emissive, stats.Changing ? " (light changing)" : (stats.Paused ? " (settled: the rays pause until something changes)" : ""));
            EditorUI::THint(text.c_str());
        }
        ImGui::EndDisabled();
    }

    void RendererSettingsInspector::DrawDebugViews(RenderSettings& settings, const RenderSettings&)
    {
        if(EditorUI::TSection({ .Title = "Debug Views",
                                .Help = "Pictures that show how the renderer works, to find out why something looks wrong or runs slowly. They are never saved with the scene.\n\n"
                                        "The Debug button over the Scene view has the same switches.",
                                .Summary = HasDebugViewOn(settings) ? "On" : nullptr }))
            DrawDebugRows(settings);
    }

    RenderSettings* RendererSettingsInspector::FindActiveSettings(Scene& scene)
    {
        auto view = scene.GetRegistry().view<RendererSettingsComponent>();
        const entt::entity entity = scene.FindSceneWide(view, [&view](entt::entity e) { return view.get<RendererSettingsComponent>(e).Active; }); // Like Scene::UpdateRendering
        return entity != entt::null ? &view.get<RendererSettingsComponent>(entity).GetProfileSettings(Core::GetRenderer()->GetRenderProfile()) : nullptr;
    }

    bool RendererSettingsInspector::HasDebugViewOn(const RenderSettings& settings)
    {
        return settings.Shadows.ShowCascades || settings.PostProcess.ShowAOOnly || settings.Occlusion.ShowBuffer || settings.Lod.ForceLod >= 0 ||
               (UsesFullPBR(settings) && (settings.Lighting.ShowClusters || settings.GI.ShowIrradiance || settings.GI.ShowProbes));
    }

    void RendererSettingsInspector::TurnOffDebugViews(RenderSettings& settings)
    {
        settings.Shadows.ShowCascades = false;
        settings.PostProcess.ShowAOOnly = false;
        settings.Lighting.ShowClusters = false;
        settings.Occlusion.ShowBuffer = false;
        settings.Lod.ForceLod = -1;
        settings.GI.ShowIrradiance = false;
        settings.GI.ShowProbes = false;
    }

    // A new debug view also goes into HasDebugViewOn and TurnOffDebugViews
    void RendererSettingsInspector::DrawDebugRows(RenderSettings& settings)
    {
        const bool fullPBR = UsesFullPBR(settings);

        ImGui::BeginDisabled(!settings.Shadows.Enable);
        EditorUI::TCheckbox("Show Cascades", &settings.Shadows.ShowCascades);
        EditorUI::TRowHelp("Colors the scene by shadow cascade: you see where each one ends, and where Shadows > Distance does.");
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!settings.AO.Enable);
        EditorUI::TCheckbox("Show AO Only", &settings.PostProcess.ShowAOOnly);
        EditorUI::TRowHelp("Shows nothing but the Ambient Occlusion. Handy while tuning its Radius.");
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!fullPBR);
        EditorUI::TCheckbox("Show Light Clusters", &settings.Lighting.ShowClusters);
        EditorUI::TRowHelp("Colors the screen by how many lamps each area has to calculate: blue = 1, then green and yellow, red = 16 or more. Red areas are slow, make the Radius of those lights smaller.\n\n"
                           "Needs Full PBR.");
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!settings.Occlusion.Enable);
        EditorUI::TCheckbox("Show Occlusion", &settings.Occlusion.ShowBuffer);
        EditorUI::TRowHelp("Shows what Occlusion Culling sees, in the Diagnostics panel: Rendering > Stats.");
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!settings.Lod.Enable);
        constexpr std::array<const char*, 5> lodNames = { "By Distance", "Full Detail", "Level 1 (1/2)", "Level 2 (1/4)", "Level 3 (1/8)" };
        constexpr std::array<int, 5> lods = { -1, 0, 1, 2, 3 };
        static_assert(SubmeshLods::MAX == 3, "Force LOD lists every level");
        EditorUI::TComboValues("Force LOD", settings.Lod.ForceLod, lodNames, lods);
        EditorUI::TRowHelp("Draws every object with one copy, wherever it is, to see what the simpler copies look like up close. Level 1 has about half "
                           "the triangles, 2 a quarter, 3 an eighth; a part that has fewer copies shows its simplest. Small parts have none.\n\n"
                           "The Diagnostics panel (Rendering > Stats) counts the parts drawn with each level. In scripts: Lod.ForceLod");
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!fullPBR);
        EditorUI::TCheckbox("Show Indirect Light", &settings.GI.ShowIrradiance);
        EditorUI::TRowHelp("Paints every surface white and lit only by its ambient light: the GI probes inside the GI Volume, the sky outside it. "
                           "Shows where bounced light reaches, where it leaks and how the probes settle.\n\nNeeds Full PBR. In scripts: GI.ShowIrradiance");
        ImGui::EndDisabled();

        ImGui::BeginDisabled(!fullPBR);
        EditorUI::TCheckbox("Show GI Probes", &settings.GI.ShowProbes);
        EditorUI::TRowHelp("Draws the GI Volume's light probes as small balls. Each side of a ball shows the light its probe learned arrives from that direction: "
                           "a probe next to a red wall is red on that side, one in a dark room is black. Pink balls are inside walls or floors (surfaces ignore "
                           "them), black ones haven't been traced yet. Shows where the probes moved to get out of walls and why a corner is too dark or too bright.\n\n"
                           "Needs Full PBR. In scripts: GI.ShowProbes");
        ImGui::EndDisabled();
    }

} // namespace Surge
