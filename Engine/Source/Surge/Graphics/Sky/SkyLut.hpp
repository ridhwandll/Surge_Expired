// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include "Surge/Graphics/RHI/RHIFrameContext.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include "Surge/Graphics/Sky/SkyAtmosphere.hpp"

namespace Surge
{
    class GraphicsRHI;
    class ShaderManager;
    struct FrameBlackboard;

    /*
    * SkyLut: the sky's color in every direction as one small texture (Hillaire 2020, Unreal's Sky Atmosphere). What draws the sky (SkyPass,
    * EnvironmentMap's capture) pays a texture fetch per pixel, the atmosphere itself only runs when the sun, the moon or the haze moved past Sky::IsSameBake's tolerance
    *   Transmittance   : 256x64, light left after crossing the air from a height toward an angle ) again only when the haze changes
    *   Multi scattering: 32x32, light that bounced more than once                                )
    *   Sky view        : 256x96, again when anything about the sky changes (30 march steps per texel)
    *   Cloud noise     : 512x512 RGBA8 + mips, drawn once, the first time clouds or the night sky show
    * The horizon's color for the fog comes from the same baked sky, computed on the CPU and only while a fog takes its color from it
    * One set of images, not double buffered: the barriers around a bake order it after the last frame's reads. Owned by an EnvironmentMap
    */
    class SkyLut
    {
    public:
        static constexpr Uint VIEW_WIDTH = 256;
        static constexpr Uint VIEW_HEIGHT = 96;
        static constexpr Uint NOISE_SIZE = 512;

        SkyLut() = default;
        ~SkyLut() = default;
        SURGE_DISABLE_COPY_AND_MOVE(SkyLut);

        void Initialize(GraphicsRHI* rhi, const ShaderManager& shaders, const String& debugName);
        void Shutdown();

        // Outside of render passes, before anything samples the images this frame. Records nothing while the sky stays the same
        void Update(const FrameContext& ctx, const Environnment& env);
        void WriteTo(FrameBlackboard& blackBoard) const;

        // What the view LUT holds: lags the environment by IsSameBake's tolerance. Only meaningful once a sky was shown (EnvironmentMap
        // hashes it for its capture, which only reads the LUT then)
        const Sky::ViewParams& GetBakedView() const { return mBakedView; }
        ImageHandle GetView() const { return mView.Image; }
        ImageHandle GetNoise() const { return mNoise.Image; }
        SamplerHandle GetViewSampler() const { return mViewSampler; }
        SamplerHandle GetNoiseSampler() const { return mNoiseSampler; }

    private:
        struct Target
        {
            ImageHandle Image;
            FramebufferHandle Framebuffer;
            PipelineHandle Pipeline;
            DescriptorSetHandle Set; // Null: the shader samples nothing
        };

        void CreateTarget(Target& target, const ShaderManager& shaders, const char* shader, Uint width, Uint height, ImageFormat format, Uint mips, const String& name);
        void DestroyTarget(Target& target);
        void Bake(const FrameContext& ctx, const Sky::ViewParams& params, bool bakeView, bool bakeNoise);
        void Draw(const FrameContext& ctx, const char* label, const Target& target, const void* pushConstants, Uint pushConstantSize);

    private:
        GraphicsRHI* mRHI = nullptr;

        Target mTransmittance;
        Target mMultiScattering;
        Target mView;
        Target mNoise;
        SamplerHandle mLutSampler;   // Clamped
        SamplerHandle mViewSampler;  // Azimuth wraps around
        SamplerHandle mNoiseSampler; // Tiles, trilinear

        Sky::ViewParams mBakedView;
        Sky::Horizon mHorizon;
        float mBakedHaze = -1.0f; // < 0 = never baked
        bool mViewBaked = false;
        bool mHorizonBaked = false; // mHorizon belongs to mBakedView
        bool mNoiseBaked = false;
        bool mSampled = false;    // The images left UNDEFINED: descriptor sets may hold them before their first bake
    };

} // namespace Surge
