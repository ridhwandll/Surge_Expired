// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include "Surge/Graphics/RHI/RHIDescs.hpp"
#include "Surge/Graphics/RHI/RHIFrameContext.hpp"
#include <span>

namespace Surge
{
    // What ShadowPass (the sun's cascades) and LocalShadowPass (point and spot lights) share: which submeshes cast a shadow, the pipelines
    // that draw them and the loop that records the draws. Translucent materials cast none
    class GraphicsRHI;
    class ShaderManager;

    // Pipeline variants of a shadow atlas. Solid casters never look at their material, so they merge across materials
    using ShadowVariant = Uint;
    inline constexpr ShadowVariant SHADOW_SKINNED = BIT(0);
    inline constexpr ShadowVariant SHADOW_TWO_SIDED = BIT(1); // Single planes drawn from both sides
    inline constexpr ShadowVariant SHADOW_CUTOUT = BIT(2);    // Samples the material for its holes, always two sided (leaf cards)
    inline constexpr Uint SHADOW_VARIANT_COUNT = BIT(3);

    struct ShadowCaster
    {
        glm::mat4 Transform;
        glm::vec3 Center; // World space AABB
        glm::vec3 Extents;
        const Mesh* Mesh_;
        const Material* Cutout; // The material with the holes, null without SHADOW_CUTOUT
        Uint SubmeshIndex;
        Uint SkinOffset;        // INVALID_SKIN_OFFSET for static casters
        ShadowVariant Variant;
        Uint ClothVertex; // INVALID_CLOTH_VERTEX unless it is cloth: its vertices in the cloth buffer
        Uint ClothVersion;
        Uint Lod; // The level the camera draws (MeshLodPicker): the shadow matches the surface receiving it

        bool IsSkinned() const { return (Variant & SHADOW_SKINNED) != 0; }
    };

    struct ShadowDraw
    {
        const Mesh* Mesh_;
        const Material* Cutout;
        Uint SubmeshIndex;
        Uint FirstInstance;
        Uint InstanceCount;
        ShadowVariant Variant;
        Uint ClothVertex;
        Uint Lod;
    };

    struct ShadowSkinnedInstance // Mirrored in Include/ShadowVertexSkinned.glsli
    {
        glm::mat4 Transform;
        Uint SkinOffset;
        Uint _pad[3];
    };
    static_assert(sizeof(ShadowSkinnedInstance) == 80, "ShadowSkinnedInstance is mirrored by ShadowVertexSkinned.glsli (std430)");

    struct ShadowDepthBias
    {
        float Constant = 0.0f;
        float Clamp = 0.0f;
        float Slope = 0.0f;
    };

    class ShadowPipelines
    {
    public:
        void Setup(GraphicsRHI* rhi, const ShaderManager& shaders, FramebufferHandle atlas, const String& debugName);
        void Shutdown();

        PipelineHandle Get(ShadowVariant variant) const;
        void Require(ShadowVariant variant); // Compiles it the first time a caster needs it. Never while recording

    private:
        GraphicsRHI* mRHI = nullptr;
        const ShaderManager* mShaders = nullptr;
        FramebufferHandle mAtlas;
        String mDebugName;
        std::array<PipelineHandle, SHADOW_VARIANT_COUNT> mPipelines;
    };

    // Every shadow casting submesh of the frame with its world transform and bounds, computed once and shared by all cascades/lights
    void GatherShadowCasters(const FrameBlackboard& blackBoard, ShadowPipelines& pipelines, Vector<ShadowCaster>& casters);

    // Frustum::IntersectsAABB for a world space box
    bool IntersectsBox(const Frustum& frustum, const glm::vec3& center, const glm::vec3& extents);

    // Records shadow draws inside one render pass: pipelines, sets, matrices and buffers are only bound when they change
    class ShadowDrawRecorder
    {
    public:
        ShadowDrawRecorder(GraphicsRHI* rhi, const FrameContext& ctx, const ShadowPipelines& pipelines, DescriptorSetHandle instances, DescriptorSetHandle skinnedInstances, BufferHandle clothBuffer, const ShadowDepthBias& bias)
            : mRHI(rhi), mCtx(ctx), mPipelines(pipelines), mInstances(instances), mSkinnedInstances(skinnedInstances), mClothBuffer(clothBuffer), mBias(bias) {}
        SURGE_DISABLE_COPY_AND_MOVE(ShadowDrawRecorder);

        void Draw(const glm::mat4& viewProjection, std::span<const ShadowDraw> draws); // One cascade or tile, its viewport is set

    private:
        GraphicsRHI* mRHI;
        const FrameContext& mCtx;
        const ShadowPipelines& mPipelines;
        DescriptorSetHandle mInstances;
        DescriptorSetHandle mSkinnedInstances;
        BufferHandle mClothBuffer;
        ShadowDepthBias mBias;

        ShadowVariant mBoundVariant = SHADOW_VARIANT_COUNT; // None
        const Mesh* mBoundMesh = nullptr;
        bool mBoundCloth = false;
        const Material* mBoundCutout = nullptr;
    };

} // namespace Surge
