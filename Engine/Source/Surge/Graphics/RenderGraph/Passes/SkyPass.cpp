// Copyright (c) - SurgeTechnologies - All rights reserved
#include "SkyPass.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/Sky/SkyAtmosphere.hpp"
#include <glm/gtc/matrix_transform.hpp>

namespace Surge
{
    namespace
    {
        struct SkyUBO // Mirrored by Include/SkyUniforms.glsli (std140), documented there
        {
            glm::vec4 RayX;
            glm::vec4 RayY;
            glm::vec4 RayCenter;
            glm::vec4 SunDirection;
            glm::vec4 SunColor;
            glm::vec4 MoonDirection;
            glm::vec4 MoonColor;
            glm::vec4 StarRotation[3];
            glm::vec4 CloudLight;
            glm::vec4 CloudColor;
            glm::vec4 CloudLayer;
        };
        static_assert(sizeof(SkyUBO) == 13 * 16, "'SkyUBO' is mirrored by Include/SkyUniforms.glsli (std140)");

        constexpr float CLOUD_STEPS_MOBILE = 2.0f; // Parallax slices, a texture fetch each
        constexpr float CLOUD_STEPS_DESKTOP = 6.0f;

        bool ShowsSky(const FrameBlackboard& blackBoard) { return blackBoard.Submissions.Env.HasEnvironment && blackBoard.Submissions.Env.ShowSky; }
        bool IsBlack(const glm::vec3& color) { return color.r + color.g + color.b < 0.001f; }

    } // namespace

    void SkyPass::Setup(GraphicsRHI* rhi, FrameBlackboard& blackBoard)
    {
        SG_ASSERT(!blackBoard.Resources.SkyViewLut.IsNull() && !blackBoard.Resources.CloudNoise.IsNull(), "[SkyPass] The EnvironmentMap writes the sky LUT into the blackboard before the passes set up");
        mRHI = rhi;

        PipelineDesc skyDesc = {};
        skyDesc.Shader_ = mContext.Shaders->Get("Sky.glsl");
        skyDesc.TargetFramebuffer = blackBoard.Resources.MainFramebuffer;
        skyDesc.Raster.Cull = CullMode::NONE;
        skyDesc.Depth.TestEnable = true;
        skyDesc.Depth.WriteEnable = false;   // Do not write depth in sky pass

        // (Rid) This will change probably if we reverse Z
        // Reference equal to 1, we set gl_Position.z = 1 in Sky.glsl, which matches the clear value of depth
        // Thus Sky.glsl will only output to the pixels where depth is 1.0(the clear value)
        skyDesc.Depth.Op = CompareOp::EQUAL;

        skyDesc.Blend.Enable = false;
        skyDesc.DebugName = "Sky";
        mSkyPipeline = mRHI->CreatePipeline(skyDesc);

        BufferDesc uboDesc = {};
        uboDesc.Usage = BufferUsage::UNIFORM;
        uboDesc.HostVisible = true;
        uboDesc.Size = sizeof(SkyUBO);
        uboDesc.DebugName = "SkyUBO";

        // The LUT and the noise keep their handles for life: the sets are written once
        mSkySet = mRHI->CreateDescriptorSet(mSkyPipeline, DescriptorSetSlot::ZERO, DescriptorUpdateFrequency::DYNAMIC, "Sky [Set0]");
        for(Uint i = 0; i < RHISettings::FRAMES_IN_FLIGHT; i++)
        {
            mSkyUBOs[i] = mRHI->CreateBuffer(uboDesc);

            DescriptorWrite writes[4] = {};
            writes[0].Binding = 0;
            writes[0].Type = DescriptorType::UNIFORM_BUFFER;
            writes[0].Buffer = mSkyUBOs[i];
            writes[1].Binding = 1;
            writes[1].Type = DescriptorType::TEXTURE;
            writes[1].Texture = blackBoard.Resources.SkyViewLut;
            writes[1].Sampler = blackBoard.Resources.SkyViewSampler;
            writes[2].Binding = 2;
            writes[2].Type = DescriptorType::TEXTURE;
            writes[2].Texture = blackBoard.Resources.CloudNoise;
            writes[2].Sampler = blackBoard.Resources.CloudNoiseSampler;
            writes[3].Binding = 3; // The fog in front of the sky
            writes[3].Type = DescriptorType::UNIFORM_BUFFER;
            writes[3].Buffer = blackBoard.Resources.FrameUBOs[i];
            mRHI->UpdateDescriptorSet(mSkySet, writes, 4, i);
        }
    }

    void SkyPass::Prepare(const FrameContext& ctx, FrameBlackboard& blackBoard)
    {
        if(!ShowsSky(blackBoard))
            return;

        const Environnment& env = blackBoard.Submissions.Env;
        SkyUBO ubo = {};

        // The view ray is linear in NDC. From the rotation alone: going through the camera's position would cost precision far from the origin
        const glm::mat4 inverse = glm::inverse(blackBoard.Camera.Projection * glm::mat4(glm::mat3(blackBoard.Camera.View)));
        const glm::vec3 rayX = glm::vec3(inverse[0]);
        const glm::vec3 rayY = glm::vec3(inverse[1]);
        ubo.RayX = glm::vec4(rayX, env.Exposure);
        ubo.RayY = glm::vec4(rayY, env.Time);
        ubo.RayCenter = glm::vec4(glm::vec3(inverse[2]) + glm::vec3(inverse[3]), 0.0f);

        const glm::vec3 sunColor = env.EnableSunDisk ? Sky::GetSunDiskColor(env) : glm::vec3(0.0f);
        ubo.SunDirection = glm::vec4(env.GetSunDirection(), glm::radians(glm::max(env.SunSize, 0.0f)));
        ubo.SunColor = glm::vec4(sunColor, IsBlack(sunColor) ? -1.0f : glm::max(env.SunGlow, 0.0f));

        const glm::vec3 moonColor = Sky::GetMoonDiskColor(env);
        ubo.MoonDirection = glm::vec4(env.GetMoonDirection(), glm::radians(glm::max(env.MoonSize, 0.05f)));
        ubo.MoonColor = glm::vec4(moonColor, IsBlack(moonColor) ? 0.0f : 1.0f);

        // The stars turn with the sun, around the axis it rises over
        const float azimuth = glm::radians(env.Azimuth);
        const glm::vec3 axis = { glm::cos(azimuth), 0.0f, -glm::sin(azimuth) };
        const glm::mat3 starRows = glm::transpose(glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(env.Elevation), axis)));
        for(int i = 0; i < 3; i++)
            ubo.StarRotation[i] = glm::vec4(starRows[i], 0.0f);
        ubo.StarRotation[0].w = Sky::GetStarBrightness(env);

        if(env.Clouds)
        {
            const Sky::CloudLayer clouds = Sky::GetCloudLayer(env);
            const bool fullPBR = ResolveShadingModel(blackBoard.Settings.Lighting.Shading) == ShadingModel::FULL_PBR; // The Mobile profile never is
            ubo.CloudLight = glm::vec4(clouds.LightDirection, clouds.Coverage);
            ubo.CloudColor = glm::vec4(clouds.LightColor, clouds.Density);
            ubo.CloudLayer = glm::vec4(clouds.Wind, clouds.Scale, fullPBR ? CLOUD_STEPS_DESKTOP : CLOUD_STEPS_MOBILE);
        }
        mRHI->UploadBuffer(mSkyUBOs[ctx.FrameIndex], &ubo, sizeof(ubo));
    }

    void SkyPass::Execute(const FrameContext& ctx, const FrameBlackboard& blackBoard)
    {
        if(!ShowsSky(blackBoard))
            return;

        mRHI->CmdBindPipeline(ctx, mSkyPipeline);
        mRHI->CmdBindDescriptorSet(ctx, mSkyPipeline, mSkySet, DescriptorSetSlot::ZERO);
        mRHI->CmdDraw(ctx, 3, 1, 0, 0);
    }

    void SkyPass::Resize(Uint, Uint, FrameBlackboard&) { /*Resize handled by GeometryPass*/ }

    void SkyPass::RenderStatsViaImGui(FrameBlackboard&) {}

    void SkyPass::Shutdown(FrameBlackboard&)
    {
        mRHI->DestroyDescriptorSet(mSkySet);
        for(BufferHandle ubo : mSkyUBOs)
            mRHI->DestroyBuffer(ubo);
        mRHI->DestroyPipeline(mSkyPipeline);
    }
}
