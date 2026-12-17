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

namespace Surge
{
    namespace
    {
        constexpr std::array<const char*, 4> QUALITY_NAMES = { "Low", "Medium", "High", "Ultra" };
        constexpr std::array<const char*, 4> SHADOW_QUALITY_HINTS = {
            "2 cascades of 2048, 3x3 tent PCF (4 taps), dithered cascade blend. Mobile default",
            "3 cascades of 2048, 5x5 tent PCF (9 taps)",
            "3 cascades of 2048, 7x7 tent PCF (16 taps)",
            "3 cascades of 4096, 7x7 tent PCF (16 taps), 96 MB atlas. Desktop default" };
        constexpr std::array<const char*, 4> AO_QUALITY_HINTS = {
            "Half res, 1 slice x 3 steps, derivative normals. Mobile default",
            "Half res, 2 slices x 3 steps",
            "Half res, 3 slices x 4 steps. Desktop default",
            "Full res, 4 slices x 8 steps, wide blur: ~10x the cost of High" };
        constexpr std::array<const char*, 2> SHADING_NAMES = { "Mobile", "Full PBR" }; // ShadingModel order
        constexpr std::array<const char*, 2> SHADING_HINTS = {
            "Energy conserving Blinn-Phong + analytic environment BRDF, the Android model. Cheapest",
            "GGX + correlated Smith + Fresnel, DFG LUT with multiple scattering, specular anti-aliasing, material AO (packed map red). Desktop only" };
        constexpr std::array<const char*, 3> TONEMAPPER_NAMES = { "ACES", "PBR Neutral", "AgX" }; // Tonemapper order
        constexpr std::array<const char*, 3> TONEMAPPER_HINTS = {
            "Filmic and punchy, shifts saturated colors. What the Mobile shading model uses",
            "Khronos PBR Neutral: base colors stay as authored, only highlights compress. Best for judging materials",
            "Soft rolloff toward white, bright saturated lights keep their hue" };
        constexpr std::array<const char*, 4> BLOOM_QUALITY_HINTS = {
            "Fragment path, 3 mips, dual filter, bilinear composite. Mobile default",
            "Fragment path, 5 mips, 13 tap down + 9 tap tent up, anti flicker",
            "Compute path, 6 mips, 13 tap down + 9 tap tent up, anti flicker",
            "Compute path, 8 mips, 13 tap down + 9 tap tent up, anti flicker. Desktop default" };

        // Quality preset combo, the hint describes what the selected preset costs
        template <typename Q, typename Settings>
        void QualityRow(Settings& settings, const std::array<const char*, 4>& descriptions)
        {
            int quality = static_cast<int>(settings.Quality);
            if(EditorUI::TCombo("Quality", &quality, QUALITY_NAMES.data(), static_cast<int>(QUALITY_NAMES.size())))
                settings.ApplyQualityPreset(static_cast<Q>(quality));
            EditorUI::THint(descriptions[std::clamp(static_cast<int>(settings.Quality), 0, 3)]);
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
            EditorUI::THint(winner == entt::null ? "Inactive: the scene renders with the platform defaults" : "Inactive: another Renderer Settings component is used", EditorUI::Colors::Warning);
        else if(winner != static_cast<entt::entity>(entity))
            EditorUI::THint("Ignored: another active Renderer Settings component comes first in the scene", EditorUI::Colors::Warning);

        EditorUI::ScopedBoldValues boldValues; // Like the Inspector's other rows
        DrawProfileSwitch(component);

        RenderSettings& settings = component.GetProfileSettings(Core::GetRenderer()->GetRenderProfile());
        DrawGeneral(settings);
        DrawAntiAliasing(settings);
        DrawShadows(settings);
        DrawLocalShadows(settings);
        DrawAmbientOcclusion(settings);
        DrawBloom(settings);
        DrawReflections(settings);
        DrawProbes(settings);
        DrawOcclusion(settings);
        DrawPostProcess(settings);
        DrawColorGrading(settings);
    }

    void RendererSettingsInspector::DrawProfileSwitch(RendererSettingsComponent& component)
    {
        Renderer* renderer = Core::GetRenderer();
        const RenderProfile current = renderer->GetRenderProfile();
        const RenderProfile other = current == RenderProfile::MOBILE ? RenderProfile::DESKTOP : RenderProfile::MOBILE;

        EditorUI::TLabel("Profile");
        const float buttonWidth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        constexpr std::array<std::pair<RenderProfile, const char*>, 2> profiles = { { { RenderProfile::DESKTOP, "Desktop" }, { RenderProfile::MOBILE, "Mobile" } } };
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
        EditorUI::THint("Windows loads Desktop, Android loads Mobile. The profile you edit is the one every viewport previews");

        EditorUI::TLabel("Tools");
        if(ImGui::Button("Reset Profile"))
            component.GetProfileSettings(current) = RenderSettings::Default(current);
        EditorUI::ItemTooltip("Back to the engine defaults of this platform");
        ImGui::SameLine();
        if(ImGui::Button(current == RenderProfile::MOBILE ? "Copy from Desktop" : "Copy from Mobile"))
            component.GetProfileSettings(current) = component.GetProfileSettings(other);
        EditorUI::ItemTooltip("Overwrites this profile with the other one");

        EditorUI::TCheckbox("Show Advanced", &mShowAdvanced);
        EditorUI::THint("Shows the knobs the quality presets set, they are saved with the scene too");
    }

    void RendererSettingsInspector::DrawGeneral(RenderSettings& settings)
    {
        ImGui::PushID("General"); // Labels repeat between sections (Enabled, Quality, Intensity...), they make the widget IDs
        if(!EditorUI::TSection("General"))
        {
            ImGui::PopID();
            return;
        }

        // Applied on release: each change rebuilds the scene targets of every graph
        if(!mEditingRenderScale)
            mRenderScale = settings.RenderScale;
        EditorUI::TSliderFloat("Render Scale", &mRenderScale, RenderScaleSettings::MIN_SCALE, RenderScaleSettings::MAX_SCALE, "%.2fx");
        mEditingRenderScale = ImGui::IsItemActive();
        if(ImGui::IsItemDeactivatedAfterEdit())
            settings.RenderScale = mRenderScale;
        EditorUI::THint("Resolution of the 3D scene (main pass, AO, bloom). UI and post-processing stay at full resolution");

        // (Rid) Full PBR clusters its point/spot lights (a pixel pays for the ones reaching it), Mobile loops every light per pixel
        const bool desktop = Core::GetRenderer()->GetRenderProfile() == RenderProfile::DESKTOP;
        const bool clustered = desktop && settings.Lighting.Shading == ShadingModel::FULL_PBR;
        EditorUI::TDragInteger("Max Lights", &settings.Lighting.MaxLights, 0.25f, 1, static_cast<int>(clustered ? GeometryPass::MAX_CLUSTERED_LIGHTS : GeometryPass::MAX_LIGHTS));
        EditorUI::THint(clustered ? "Most relevant lights kept after culling (directional first, then the nearest). Clustered: each pixel only shades the point/spot lights whose range reaches its cluster"
                                  : "Most relevant lights kept after culling, every lit pixel loops over all of them (at most 64)");

        // The Mobile profile always renders the mobile model (Renderer::SubmitRenderSettings), its saved value is never used
        if(desktop)
        {
            int shading = settings.Lighting.Shading == ShadingModel::FULL_PBR ? 1 : 0;
            if(EditorUI::TCombo("Shading", &shading, SHADING_NAMES.data(), static_cast<int>(SHADING_NAMES.size())))
                settings.Lighting.Shading = static_cast<ShadingModel>(shading);
            EditorUI::THint(SHADING_HINTS[shading]);

            ImGui::BeginDisabled(!clustered);
            EditorUI::TDragFloat("Cluster Distance", &settings.Lighting.ClusterDistance, 1.0f, LightingSettings::MIN_CLUSTER_DISTANCE, LightingSettings::MAX_CLUSTER_DISTANCE, "%.0f m");
            EditorUI::THint(clustered ? "Full PBR: the 24 depth slices of the light clusters cover this far, farther pixels share the last slice. Around the distance your lights reach"
                                      : "Needs the Full PBR shading model: Mobile has no light clusters");
            ImGui::EndDisabled();
        }
        else
        {
            EditorUI::TLabel("Shading");
            ImGui::TextUnformatted(SHADING_NAMES[0]);
            EditorUI::THint("Android always renders the Mobile shading model, Full PBR is desktop only");
        }

        ImGui::PopID();

        ImGui::PushID("ParticlesAnimation");
        if(!EditorUI::TSection("Particles & Animation"))
        {
            ImGui::PopID();
            return;
        }
        EditorUI::TDragInteger("Max Particles", &settings.Particles.MaxParticles, 64.0f, 0, 1 << 20);
        EditorUI::THint("Live particles of every particle system together, emission stops at this budget");
        EditorUI::TSliderFloat("Emission Quality", &settings.Particles.EmissionQuality, ParticleSettings::MIN_EMISSION_QUALITY, 1.0f, "%.2f");
        EditorUI::THint("Scales every emission rate and burst, a quality knob for weaker devices");
        EditorUI::TDragInteger("Max Skin Matrices", &settings.Animation.MaxSkinMatrices, 16.0f, 0, 1 << 18);
        EditorUI::THint("Joints of every skinned mesh drawn in a frame together (48 bytes each), animators past it are not drawn");

        EditorUI::TSeparator("Debug", true);
        EditorUI::TCheckbox("Show Cascades", &settings.Shadows.ShowCascades);
        EditorUI::THint("Tints each shadow cascade. Not saved");
        if(Core::GetRenderer()->GetRenderProfile() == RenderProfile::DESKTOP && settings.Lighting.Shading == ShadingModel::FULL_PBR)
        {
            EditorUI::TCheckbox("Show Light Clusters", &settings.Lighting.ShowClusters);
            EditorUI::THint("Tints each pixel by the point/spot lights binned into its cluster: blue 1, green, yellow, red 16+. Not saved");
        }
        ImGui::BeginDisabled(!settings.AO.Enable);
        EditorUI::TCheckbox("Show AO Only", &settings.PostProcess.ShowAOOnly);
        EditorUI::THint("Outputs the upsampled AO buffer. Not saved");
        ImGui::EndDisabled();

        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawShadows(RenderSettings& settings)
    {
        ImGui::PushID("Shadows");
        ShadowSettings& shadows = settings.Shadows;
        if(!EditorUI::TSection("Shadows"))
        {
            ImGui::PopID();
            return;
        }
        EditorUI::TCheckbox("Enabled", &shadows.Enable);
        EditorUI::THint("Cascaded shadow maps of the directional light, one extra render pass");

        ImGui::BeginDisabled(!shadows.Enable);
        QualityRow<ShadowQuality>(shadows, SHADOW_QUALITY_HINTS);
        EditorUI::TDragFloat("Distance", &shadows.Distance, 0.5f, 1.0f, 2000.0f, "%.1f");
        EditorUI::THint("View distance the cascades cover, shorter = sharper shadows");
        EditorUI::TSliderFloat("Fade Range", &shadows.FadeRange, 0.0f, 0.5f, "%.2f");
        EditorUI::THint("Fraction of Distance over which shadows fade out");
        EditorUI::TSliderFloat("Split Lambda", &shadows.CascadeSplitLambda, 0.0f, 1.0f, "%.2f");
        EditorUI::THint("0 = uniform cascade splits, 1 = logarithmic (more resolution near the camera)");
        EditorUI::TSliderFloat("Cascade Blend", &shadows.CascadeBlend, 0.0f, 0.5f, "%.2f");
        EditorUI::THint("Fraction of each cascade blended into the next one, hides the resolution jump");
        EditorUI::TDragFloat("Normal Bias", &shadows.NormalBias, 0.05f, 0.0f, 10.0f, "%.2f");
        EditorUI::THint("Receiver offset along its normal in shadow texels, fixes acne at grazing angles");
        EditorUI::TDragFloat("Bias Constant", &shadows.DepthBiasConstant, 0.05f, 0.0f, 100.0f, "%.2f");
        EditorUI::THint("Constant depth bias of the casters: too low = acne, too high = detached shadows");
        EditorUI::TDragFloat("Bias Slope", &shadows.DepthBiasSlope, 0.05f, 0.0f, 100.0f, "%.2f");
        EditorUI::THint("Depth bias scaled by how steep the caster surface is to the light");

        if(mShowAdvanced)
        {
            EditorUI::TSeparator("Advanced", true);
            EditorUI::TDragFloat("Bias Clamp", &shadows.DepthBiasClamp, 0.05f, 0.0f, 100.0f, "%.2f");
            EditorUI::THint("Upper limit of the depth bias, 0 = no limit");

            constexpr const char* cascadeNames[] = { "1", "2", "3" };
            static_assert(IM_ARRAYSIZE(cascadeNames) == MAX_SHADOW_CASCADE_COUNT);
            int cascadeIndex = std::clamp(shadows.CascadeCount, 1, MAX_SHADOW_CASCADE_COUNT) - 1;
            if(EditorUI::TCombo("Cascades", &cascadeIndex, cascadeNames, IM_ARRAYSIZE(cascadeNames)))
                shadows.CascadeCount = cascadeIndex + 1;
            EditorUI::THint("Every cascade draws its shadow casters again");

            constexpr std::array<Uint, 4> resolutions = { 512, 1024, 2048, 4096 };
            constexpr const char* resolutionNames[] = { "512", "1024", "2048", "4096" };
            static_assert(IM_ARRAYSIZE(resolutionNames) == resolutions.size());
            static_assert(resolutions.front() == ShadowSettings::MIN_RESOLUTION && resolutions.back() == ShadowSettings::MAX_RESOLUTION);
            int resolutionIndex = static_cast<int>(std::lower_bound(resolutions.begin(), resolutions.end(), shadows.Resolution) - resolutions.begin());
            resolutionIndex = std::min(resolutionIndex, static_cast<int>(resolutions.size()) - 1);
            if(EditorUI::TCombo("Resolution", &resolutionIndex, resolutionNames, IM_ARRAYSIZE(resolutionNames)))
                shadows.Resolution = resolutions[resolutionIndex];
            EditorUI::THint("Per cascade, D16: 2048 = 8 MB, 4096 = 32 MB each");

            constexpr const char* filterNames[] = { "3x3 (4 taps)", "5x5 (9 taps)", "7x7 (16 taps)" };
            int filterIndex = std::clamp((shadows.FilterSize - 3) / 2, 0, 2);
            if(EditorUI::TCombo("Filter", &filterIndex, filterNames, IM_ARRAYSIZE(filterNames)))
                shadows.FilterSize = 3 + filterIndex * 2;
            EditorUI::THint("Tent PCF width: wider = softer edges, more taps per lit pixel");

            EditorUI::TCheckbox("Dithered Blend", &shadows.DitheredBlend);
            EditorUI::THint("Picks one cascade per pixel in the blend band (noise) instead of sampling both");
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawAmbientOcclusion(RenderSettings& settings)
    {
        ImGui::PushID("AmbientOcclusion");
        AmbientOcclusionSettings& ao = settings.AO;
        if(!EditorUI::TSection("Ambient Occlusion"))
        {
            ImGui::PopID();
            return;
        }
        EditorUI::TCheckbox("Enabled", &ao.Enable);
        EditorUI::THint("GTAO from depth: 4 extra render passes + a stored depth buffer. Skipped on frames without 3D geometry");

        ImGui::BeginDisabled(!ao.Enable);
        QualityRow<AOQuality>(ao, AO_QUALITY_HINTS);
        EditorUI::TDragFloat("Radius", &ao.Radius, 0.01f, 0.01f, 10.0f, "%.2f");
        EditorUI::THint("World space radius searched for occluders");
        EditorUI::TSliderFloat("Intensity", &ao.Intensity, 0.1f, 4.0f, "%.2f");
        EditorUI::THint("How dark occluded areas get");
        EditorUI::TSliderFloat("Falloff", &ao.FalloffRange, 0.05f, 1.0f, "%.2f");
        EditorUI::THint("Fraction of Radius over which occluders fade out");
        EditorUI::TDragFloat("Max Distance", &ao.MaxDistance, 0.5f, 1.0f, 1000.0f, "%.1f");
        EditorUI::THint("AO fades out completely at this view distance");

        if(mShowAdvanced)
        {
            EditorUI::TSeparator("Advanced", true);
            EditorUI::TSliderFloat("Resolution", &ao.ResolutionScale, 0.25f, 1.0f, "%.2fx");
            EditorUI::THint("AO target size relative to the scene, PostProcess upsamples it edge aware");
            EditorUI::TSliderInt("Slices", &ao.SliceCount, 1, 8);
            EditorUI::THint("Directions searched per pixel");
            EditorUI::TSliderInt("Steps / Slice", &ao.StepsPerSlice, 1, 16);
            EditorUI::THint("Samples along each direction: slices x steps x 2 taps per pixel");
            EditorUI::TSliderInt("Blur Radius", &ao.BlurRadius, 0, 6);
            EditorUI::THint("Bilateral blur radius in AO texels, 0 = no blur passes");
            EditorUI::TSliderFloat("Blur Sharpness", &ao.BlurSharpness, 0.0f, 32.0f, "%.1f");
            EditorUI::THint("How strongly the blur stops at depth edges");
            EditorUI::TCheckbox("Accurate Normals", &ao.AccurateNormals);
            EditorUI::THint("4 tap normal reconstruction instead of screen space derivatives, cleaner edges");
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawBloom(RenderSettings& settings)
    {
        ImGui::PushID("Bloom");
        BloomSettings& bloom = settings.Bloom;
        if(!EditorUI::TSection("Bloom"))
        {
            ImGui::PopID();
            return;
        }
        EditorUI::TCheckbox("Enabled", &bloom.Enable);
        EditorUI::THint("Glow around bright HDR pixels. Skipped when the main pass drew nothing or Intensity is 0");

        ImGui::BeginDisabled(!bloom.Enable);
        QualityRow<BloomQuality>(bloom, BLOOM_QUALITY_HINTS);
        EditorUI::TDragFloat("Threshold", &bloom.Threshold, 0.01f, 0.0f, 20.0f, "%.2f");
        EditorUI::THint("Linear HDR brightness where bloom starts");
        EditorUI::TSliderFloat("Knee", &bloom.Knee, 0.0f, 1.0f, "%.2f");
        EditorUI::THint("Soft threshold: fraction of Threshold faded in smoothly");
        EditorUI::TDragFloat("Intensity", &bloom.Intensity, 0.01f, 0.0f, 10.0f, "%.2f");
        EditorUI::THint("Strength of the glow added back to the scene");
        EditorUI::TSliderFloat("Scatter", &bloom.Scatter, 0.05f, 0.95f, "%.2f");
        EditorUI::THint("How far the glow spreads (mix between mips)");
        EditorUI::TColorEdit3("Tint", glm::value_ptr(bloom.Tint));
        EditorUI::THint("Color multiplied into the glow");

        if(mShowAdvanced)
        {
            EditorUI::TSeparator("Advanced", true);
            const bool supportsCompute = Core::GetRenderer()->GetRHI()->SupportsCompute();
            ImGui::BeginDisabled(!supportsCompute);
            EditorUI::TCheckbox("Use Compute", &bloom.UseCompute);
            EditorUI::THint(supportsCompute ? "Storage image path (desktop). Off: fragment path, tile friendly on mobile"
                                            : "This GPU's queue has no compute support, the fragment path is used");
            ImGui::EndDisabled();
            EditorUI::TSliderInt("Mip Count", &bloom.MipCount, BloomSettings::MIN_MIP_COUNT, BloomSettings::MAX_MIP_COUNT);
            EditorUI::THint("Mips in the chain: more = wider glow, a pass each way per mip");
            EditorUI::TCheckbox("HQ Filter", &bloom.HighQualityFilter);
            EditorUI::THint("13 tap downsample + 9 tap tent upsample, otherwise the cheaper dual filter");
            EditorUI::TCheckbox("Anti Flicker", &bloom.AntiFlicker);
            EditorUI::THint("Karis average on the first downsample, kills fireflies from tiny HDR highlights");
            EditorUI::TCheckbox("HQ Composite", &bloom.HighQualityComposite);
            EditorUI::THint("9 tap tent when PostProcess upscales the bloom, otherwise bilinear");
            EditorUI::TDragFloat("Clamp", &bloom.ClampValue, 10.0f, 1.0f, 65000.0f, "%.0f");
            EditorUI::THint("Max HDR value fed into bloom");
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawReflections(RenderSettings& settings)
    {
        ImGui::PushID("Reflections");
        ReflectionSettings& reflections = settings.Reflections;
        if(!EditorUI::TSection("Reflections"))
        {
            ImGui::PopID();
            return;
        }
        EditorUI::TCheckbox("Enabled", &reflections.Enable);
        EditorUI::THint("The sky captured into a cube map: reflections + the sky's diffuse light. Rebuilt only when the sky changes. Off: the ambient colors light the scene");

        ImGui::BeginDisabled(!reflections.Enable);
        EditorUI::TDragFloat("Intensity", &reflections.Intensity, 0.01f, 0.0f, 4.0f, "%.2f");
        EditorUI::THint("Scales the reflections, not the sky's diffuse light");

        constexpr std::array<Uint, 4> resolutions = { 32, 64, 128, 256 };
        constexpr const char* resolutionNames[] = { "32", "64", "128", "256" };
        static_assert(IM_ARRAYSIZE(resolutionNames) == resolutions.size());
        static_assert(resolutions.front() == ReflectionSettings::MIN_RESOLUTION && resolutions.back() == ReflectionSettings::MAX_RESOLUTION);
        int resolutionIndex = static_cast<int>(std::lower_bound(resolutions.begin(), resolutions.end(), reflections.Resolution) - resolutions.begin());
        resolutionIndex = std::min(resolutionIndex, static_cast<int>(resolutions.size()) - 1);
        if(EditorUI::TCombo("Resolution", &resolutionIndex, resolutionNames, IM_ARRAYSIZE(resolutionNames)))
            reflections.Resolution = resolutions[resolutionIndex];
        EditorUI::THint("Face size of the cube map: sharper mirror reflections, a longer rebuild. GPU memory: 64 = 0.5 MB, 128 = 2 MB, 256 = 8 MB");

        EditorUI::TCheckbox("Time Sliced", &reflections.TimeSliced);
        EditorUI::THint("Spreads a rebuild over 8 frames, so a moving sun costs a slice per frame. Off: rebuilt in the frame the sky changed");
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawAntiAliasing(RenderSettings& settings)
    {
        ImGui::PushID("AntiAliasing");
        if(!EditorUI::TSection("Anti-Aliasing"))
        {
            ImGui::PopID();
            return;
        }

        // (Rid) Desktop only: the Mobile profile shows it greyed out with why, its saved value is never read on a phone
        AntiAliasingSettings& aa = settings.AntiAliasing;
        const bool desktop = Core::GetRenderer()->GetRenderProfile() == RenderProfile::DESKTOP;
        if(!desktop)
            EditorUI::THint("Desktop only: phones never pay for the extra fullscreen passes", EditorUI::Colors::Warning);

        ImGui::BeginDisabled(!desktop);
        constexpr std::array<const char*, 2> modeNames = { "Off", "SMAA" }; // AntiAliasingMode order
        EditorUI::TComboEnum("Mode", aa.Mode, modeNames);
        EditorUI::THint("SMAA: finds the edges of the finished frame and blends them by the shape they make. Only edge pixels change, so textures stay sharp and nothing ghosts in motion");

        ImGui::BeginDisabled(aa.Mode != AntiAliasingMode::SMAA);
        EditorUI::TSliderFloat("Edge Threshold", &aa.EdgeThreshold, AntiAliasingSettings::MIN_EDGE_THRESHOLD, AntiAliasingSettings::MAX_EDGE_THRESHOLD, "%.2f");
        EditorUI::THint("Brightness step on screen that counts as an edge. Lower smooths fainter edges and costs more, higher leaves them alone");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawLocalShadows(RenderSettings& settings)
    {
        ImGui::PushID("LocalShadows");
        if(!EditorUI::TSection("Local Shadows"))
        {
            ImGui::PopID();
            return;
        }

        LocalShadowSettings& local = settings.LocalShadows;
        const bool desktop = Core::GetRenderer()->GetRenderProfile() == RenderProfile::DESKTOP;
        const bool fullPBR = desktop && settings.Lighting.Shading == ShadingModel::FULL_PBR;
        if(!fullPBR)
            EditorUI::THint(desktop ? "Needs the Full PBR shading model (General)" : "Desktop only: point and spot lights stay unshadowed on phones", EditorUI::Colors::Warning);

        ImGui::BeginDisabled(!fullPBR);
        int maxLights = static_cast<int>(local.MaxShadowedLights);
        if(EditorUI::TSliderInt("Max Shadowed Lights", &maxLights, 0, static_cast<int>(LocalShadowSettings::MAX_SHADOWED_LIGHTS)))
            local.MaxShadowedLights = static_cast<Uint>(maxLights);
        EditorUI::THint("Point/spot lights with Cast Shadows get a shadow, the largest on screen first. A spot light takes one atlas tile, a point light six (a cube)");

        ImGui::BeginDisabled(local.MaxShadowedLights == 0);
        constexpr std::array<Uint, 4> atlasSizes = { 1024, 2048, 4096, 8192 };
        constexpr std::array<const char*, 4> atlasNames = { "1024", "2048", "4096", "8192" };
        static_assert(atlasSizes.front() == LocalShadowSettings::MIN_ATLAS_RESOLUTION && atlasSizes.back() == LocalShadowSettings::MAX_ATLAS_RESOLUTION);
        EditorUI::TComboValues("Atlas Resolution", local.AtlasResolution, atlasNames, atlasSizes);
        EditorUI::THint("One D16 atlas for every local shadow: 4096 = 32 MB. Tiles shrink with the light's size on screen");
        int updates = static_cast<int>(local.UpdatesPerFrame);
        if(EditorUI::TSliderInt("Updates Per Frame", &updates, 1, 8))
            local.UpdatesPerFrame = static_cast<Uint>(updates);
        EditorUI::THint("Shadows are cached: only a light that moved or has a moving object in range is redrawn, at most this many a frame");
        constexpr std::array<int, 3> filterSizes = { 1, 3, 5 };
        constexpr std::array<const char*, 3> filterNames = { "Hard (1 tap)", "3x3 tent (4 taps)", "5x5 tent (9 taps)" };
        EditorUI::TComboValues("Filter", local.FilterSize, filterNames, filterSizes);

        EditorUI::TSeparator("Advanced", true);
        EditorUI::TDragFloat("Normal Bias", &local.NormalBias, 0.05f, 0.0f, 8.0f, "%.2f");
        EditorUI::THint("In shadow texels, scaled per light by its Shadow Bias. Raise it when surfaces show acne");
        EditorUI::TDragFloat("Depth Bias", &local.DepthBiasConstant, 0.05f, 0.0f, 8.0f, "%.2f");
        EditorUI::TDragFloat("Slope Bias", &local.DepthBiasSlope, 0.05f, 0.0f, 8.0f, "%.2f");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawOcclusion(RenderSettings& settings)
    {
        ImGui::PushID("Occlusion");
        if(!EditorUI::TSection("Occlusion Culling"))
        {
            ImGui::PopID();
            return;
        }

        OcclusionSettings& occlusion = settings.Occlusion;
        EditorUI::TCheckbox("Enabled", &occlusion.Enable);
        EditorUI::THint("The CPU rasterizes the largest occluders (the low poly proxy cooked for every static mesh up to 1024 triangles) into a small depth buffer and skips what is fully behind them. Pays off in interiors and cities, ~0.3 ms on desktop");

        ImGui::BeginDisabled(!occlusion.Enable);
        constexpr std::array<Uint, 4> widths = { 128, 192, 256, 512 };
        constexpr std::array<const char*, 4> widthNames = { "128", "192", "256", "512" };
        static_assert(widths.front() == OcclusionSettings::MIN_BUFFER_WIDTH && widths.back() == OcclusionSettings::MAX_BUFFER_WIDTH);
        EditorUI::TComboValues("Buffer Width", occlusion.BufferWidth, widthNames, widths);
        EditorUI::THint("Width of the occlusion depth buffer (height follows the aspect). Larger culls thin gaps better, costs more CPU");
        int maxOccluders = static_cast<int>(occlusion.MaxOccluders);
        if(EditorUI::TSliderInt("Max Occluders", &maxOccluders, 8, 256))
            occlusion.MaxOccluders = static_cast<Uint>(maxOccluders);
        EditorUI::THint("The ones covering most of the screen are drawn first");

        EditorUI::TSeparator("Debug", true);
        EditorUI::TCheckbox("Show Buffer", &occlusion.ShowBuffer);
        EditorUI::THint("Shows the occlusion buffer in the Diagnostics panel (Rendering > Stats)");
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawProbes(RenderSettings& settings)
    {
        ImGui::PushID("Probes");
        if(!EditorUI::TSection("Baked Lighting"))
        {
            ImGui::PopID();
            return;
        }

        ProbeSettings& probes = settings.Probes;
        const bool fullPBR = Core::GetRenderer()->GetRenderProfile() == RenderProfile::DESKTOP && settings.Lighting.Shading == ShadingModel::FULL_PBR;
        // (Rid) Full PBR only for now: the Mobile shading model never reads the probes
        ImGui::BeginDisabled(!fullPBR);
        EditorUI::TCheckbox("Probe Lighting", &probes.Enable);
        ImGui::EndDisabled();
        EditorUI::THint(fullPBR ? "Light Probe Volumes (BAKE LIGHTING on the Environment or a volume) light interiors the sky can't reach"
                                : "Full PBR only: this profile lights with the sky");

        ImGui::BeginDisabled(!fullPBR || !probes.Enable);
        EditorUI::TDragFloat("Intensity", &probes.Intensity, 0.01f, 0.0f, 4.0f, "%.2f");
        EditorUI::TSliderFloat("Specular Occlusion", &probes.SpecularOcclusion, 0.0f, 1.0f, "%.2f");
        EditorUI::THint("Dims the sky's reflections where the probes see less light than the sky (indoors)");
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawPostProcess(RenderSettings& settings)
    {
        ImGui::PushID("PostProcess");
        PostProcessSettings& post = settings.PostProcess;
        if(!EditorUI::TSection("Post Process"))
        {
            ImGui::PopID();
            return;
        }
        EditorUI::TSliderFloat("Vignette", &post.VignetteIntensity, 0.0f, 1.0f, "%.2f");
        EditorUI::THint("Darkens the screen edges");
        EditorUI::TSliderFloat("Vignette Softness", &post.VignetteSoftness, 0.01f, 1.0f, "%.2f");
        EditorUI::THint("Width of the vignette falloff");
        EditorUI::TSliderFloat("Grain", &post.Grain, 0.0f, 0.15f, "%.3f");
        EditorUI::THint("Film grain noise strength");

        // PostProcessPBR.glsl only: the Mobile shading model's post process is ACES without exposure
        const bool fullPBR = Core::GetRenderer()->GetRenderProfile() == RenderProfile::DESKTOP && settings.Lighting.Shading == ShadingModel::FULL_PBR;
        EditorUI::TSeparator("Tonemapping (Full PBR)", true);
        ImGui::BeginDisabled(!fullPBR);
        int tonemapper = std::clamp(static_cast<int>(post.Tonemap), 0, static_cast<int>(TONEMAPPER_NAMES.size()) - 1);
        if(EditorUI::TCombo("Tonemapper", &tonemapper, TONEMAPPER_NAMES.data(), static_cast<int>(TONEMAPPER_NAMES.size())))
            post.Tonemap = static_cast<Tonemapper>(tonemapper);
        EditorUI::THint(fullPBR ? TONEMAPPER_HINTS[tonemapper] : "Full PBR only: the Mobile shading model always uses ACES");
        EditorUI::TSliderFloat("Exposure", &post.Exposure, -4.0f, 4.0f, "%+.2f EV");
        EditorUI::THint("Stops applied before tonemapping: +1 doubles the light, -1 halves it");
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void RendererSettingsInspector::DrawColorGrading(RenderSettings& settings)
    {
        ImGui::PushID("ColorGrading");
        ColorGradingSettings& grading = settings.ColorGrading;
        if(!EditorUI::TSection("Color Grading"))
        {
            ImGui::PopID();
            return;
        }

        constexpr ImGuiColorEditFlags COLOR_FLAGS = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR;
        const auto colorRow = [](const char* label, glm::vec3& value, ImGuiColorEditFlags flags) {
            EditorUI::TLabel(label);
            ImGui::PushID(label);
            ImGui::ColorEdit3("##v", &value.x, flags);
            ImGui::PopID();
        };

        EditorUI::TCheckbox("Enable", &grading.Enable);
        EditorUI::THint("The look of the film, over the whole scene but not the UI. Costs a few instructions per pixel");
        ImGui::BeginDisabled(!grading.Enable);
        EditorUI::TSliderFloat("Temperature", &grading.Temperature, -100.0f, 100.0f, "%.0f");
        EditorUI::THint("White balance: negative = cold and blue, positive = warm and orange");
        EditorUI::TSliderFloat("Tint", &grading.Tint, -100.0f, 100.0f, "%.0f");
        EditorUI::THint("White balance: negative = green, positive = magenta");
        colorRow("Filter", grading.Filter, COLOR_FLAGS);
        EditorUI::TSliderFloat("Saturation", &grading.Saturation, 0.0f, 2.0f, "%.2f");
        EditorUI::TSliderFloat("Contrast", &grading.Contrast, 0.5f, 2.0f, "%.2f");

        EditorUI::TSeparator("Shadows, Midtones, Highlights", !grading.Enable);
        colorRow("Lift", grading.Lift, COLOR_FLAGS);
        EditorUI::THint("Added to the shadows: a dark blue gives night its color");
        colorRow("Gamma", grading.Gamma, COLOR_FLAGS);
        EditorUI::THint("Midtones: higher = brighter");
        colorRow("Gain", grading.Gain, COLOR_FLAGS);
        EditorUI::THint("Highlights: scales what is bright");
        ImGui::EndDisabled();
        ImGui::PopID();
    }

} // namespace Surge
