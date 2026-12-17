// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHIFrameContext.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include "Surge/Graphics/Sky/SkyLut.hpp"
#include <array>

namespace Surge
{
    class GraphicsRHI;
    class ShaderManager;

    /*
    * EnvironmentMap: environment lighting of a scene. The Renderer owns one for the scene (main graph + Scene/Game views), isolated
    * Editor views (previews) their own
    *   Sky       : the sky model baked into a small LUT (SkyLut), what SkyPass and the capture below draw. Runs with reflections off too
    *   Source    : RGBA16F cube + full mip chain: the sky + clouds (or the ambient colors' gradient) drawn per face, mips blitted
    *   Specular  : B10G11R11 cube, mip m GGX prefiltered for roughness m / (mips - 1), filtered importance sampling of the source
    *   Irradiance: B10G11R11 IRRADIANCE_SIZE cube, cosine convolved
    * Specular + irradiance are double buffered: a rebuild writes the back pair while the graphs sample the front one, then they swap.
    * A rebuild starts only when its inputs changed (sky, ambient colors, resolution), idle frames record nothing. TimeSliced spreads one
    * over TIME_SLICED_STEPS frames (capture, one prefiltered face per frame, irradiance + swap) so a moving sun costs a slice per frame
    */
    class EnvironmentMap
    {
    public:
        static constexpr Uint TIME_SLICED_STEPS = 8;
        static constexpr Uint IRRADIANCE_SIZE = 16;
        static constexpr Uint SPECULAR_SAMPLES = 32;
        static constexpr Uint IRRADIANCE_SAMPLES = 64;

        EnvironmentMap() = default;
        ~EnvironmentMap() = default;
        SURGE_DISABLE_COPY_AND_MOVE(EnvironmentMap);

        void Initialize(GraphicsRHI* rhi, const ShaderManager& shaders, Uint resolution, const String& debugName);
        void Shutdown();

        // Outside of render passes, before the graphs that sample the maps execute this frame
        void Update(const FrameContext& ctx, const Environnment& env, const ReflectionSettings& settings);

        // The front maps for a graph's GeometryPass (handles, sampler, version, HasEnvironmentMap) and the sky LUT for its SkyPass
        void WriteTo(FrameBlackboard& blackBoard) const;

        Uint GetResolution() const { return mResolution; }
        Uint GetRebuildCount() const { return mRebuildCount; }

    private:
        struct Slot
        {
            ImageHandle Specular;
            ImageHandle Irradiance;
            Vector<FramebufferHandle> SpecularTargets; // [face * mip count + mip]
            std::array<FramebufferHandle, 6> IrradianceTargets = {};
        };

        void BuildTargets(Uint resolution);
        void WriteCaptureSet();
        void WriteFilterSet(); // After BuildTargets: the filter set reads the new source cube
        void DestroyTargets();
        void RunStep(const FrameContext& ctx, Uint step, const Environnment& env);
        void Capture(const FrameContext& ctx, const Environnment& env);
        void Filter(const FrameContext& ctx, FramebufferHandle target, Uint face, int mode, float roughness, Uint sampleCount);
        uint64_t HashInputs(const Environnment& env) const;

    private:
        GraphicsRHI* mRHI = nullptr;
        String mDebugName;

        PipelineHandle mCapturePipeline; // RGBA16F target, every source face
        PipelineHandle mFilterPipeline;  // B10G11R11 target, specular mips + irradiance faces (same render pass)
        SamplerHandle mSampler;          // Trilinear, also what the graphs sample the front maps with
        SkyLut mSky;
        DescriptorSetHandle mCaptureSet; // The sky LUT and the cloud noise
        DescriptorSetHandle mFilterSet;  // The source cube, rewritten (new set) when the targets are rebuilt

        Uint mResolution = 0;
        Uint mSpecularMips = 1;
        Uint mSourceMips = 1;
        ImageHandle mSource;
        std::array<FramebufferHandle, 6> mSourceTargets = {};
        std::array<Slot, 2> mSlots;
        Uint mFront = 0;

        bool mEnabled = false;      // ReflectionSettings::Enable of the last Update
        bool mFrontValid = false;   // The front maps hold a finished bake (mFrontKey)
        bool mFrontSampled = false; // The front maps are in the SAMPLED layout (bound by GeometryPass even when reflections are off)
        bool mBuilding = false;
        Uint mStep = 0;
        uint64_t mFrontKey = 0;
        uint64_t mBuildKey = 0;
        Uint mVersion = 1;
        Uint mRebuildCount = 0;
    };

} // namespace Surge
