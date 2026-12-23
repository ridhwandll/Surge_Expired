// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ECS/Scene.hpp"

namespace Surge
{
    struct RendererSettingsComponent;
    struct RenderSettings;

    // Inspector rows of RendererSettingsComponent: a Desktop | Mobile profile switch (also what every viewport previews), then a section per
    // feature with its on/off switch in the title. Every row explains itself in plain words when the mouse rests on it and shows an arrow back
    // to its default once it was changed. Drawn inside the Inspector's two column component table
    class RendererSettingsInspector
    {
    public:
        void Draw(Entity entity, RendererSettingsComponent& component);

        // The settings 'scene' renders with: its active component's, the previewed profile. Null without one (it renders with the defaults)
        static RenderSettings* FindActiveSettings(Scene& scene);

        // Debug views (never saved), the same switches in the Inspector and the Scene view's toolbar. Rows of a property table
        static void DrawDebugRows(RenderSettings& settings);
        static bool HasDebugViewOn(const RenderSettings& settings);
        static void TurnOffDebugViews(RenderSettings& settings);

    private:
        void DrawProfile(RendererSettingsComponent& component);
        // One section each. defaults: the profile's own (RenderSettings::GetDefault)
        void DrawGeneral(RenderSettings& settings, const RenderSettings& defaults);
        void DrawShadows(RenderSettings& settings, const RenderSettings& defaults);
        void DrawLocalShadows(RenderSettings& settings, const RenderSettings& defaults);
        void DrawAmbientOcclusion(RenderSettings& settings, const RenderSettings& defaults);
        void DrawReflections(RenderSettings& settings, const RenderSettings& defaults);
        void DrawBloom(RenderSettings& settings, const RenderSettings& defaults);
        void DrawPostProcess(RenderSettings& settings, const RenderSettings& defaults);
        void DrawColorGrading(RenderSettings& settings, const RenderSettings& defaults);
        void DrawAntiAliasing(RenderSettings& settings, const RenderSettings& defaults);
        void DrawParticlesAnimation(RenderSettings& settings, const RenderSettings& defaults);
        void DrawOcclusion(RenderSettings& settings, const RenderSettings& defaults);
        void DrawLod(RenderSettings& settings, const RenderSettings& defaults);
        void DrawGlobalIllumination(RenderSettings& settings, const RenderSettings& defaults);
        void DrawDebugViews(RenderSettings& settings, const RenderSettings& defaults);

    private:
        bool mShowAdvanced = false; // Fine tuning rows, most of them driven by the quality presets. Saved like the rest

        // Applied on drag release: every change rebuilds the scene targets of all graphs
        float mRenderScale = 1.0f;
        bool mEditingRenderScale = false;
    };

} // namespace Surge
