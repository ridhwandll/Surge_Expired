// Copyright (c) - SurgeTechnologies - All rights reserved
// Scene <-> cloth: which entities have one, where their meshes are this frame and which of them are worth simulating. The simulation and the
// vertices drawn are Physics' (Physics/Cloth.cpp), SceneRendering.cpp submits them
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Physics/Cloth.hpp"
#include "Surge/Physics/Physics.hpp"
#include "SurgeMath/Frustum.hpp"

namespace Surge
{
    static constexpr float FREEZE_AFTER_SECONDS = 0.5f; // Out of view this long: the cloth stops simulating

    // The character an entity belongs to (itself or the nearest parent): its cape must not be pushed away by its own capsule
    static uint64_t FindOwningCharacter(const entt::registry& registry, entt::entity entity)
    {
        while(true)
        {
            if(registry.any_of<CharacterControllerComponent>(entity))
                return static_cast<uint64_t>(entt::to_integral(entity));
            const Uint parent = registry.get<RelationshipComponent>(entity).Parent;
            if(parent == RELATIONSHIP_NULL)
                return NO_PHYSICS_ENTITY;
            entity = static_cast<entt::entity>(parent);
        }
    }

    // The pose a skinned mesh is drawn with: the animator's, the rest pose without one (like SubmitMeshes)
    static std::span<const SkinMatrix> GetPalette(const entt::registry& registry, entt::entity entity, const Mesh& mesh)
    {
        if(!mesh.IsSkinned())
            return {};
        const AnimatorComponent* animator = registry.try_get<AnimatorComponent>(entity);
        return animator && animator->Active && animator->Runtime.HasPose() && animator->Runtime.GetMesh() == &mesh ? animator->Runtime.GetPalette() : mesh.GetRestPalette();
    }

    void Scene::UpdateCloth(float deltaTime, const Frustum* frustum)
    {
        if(!mPhysicsRunning)
            return; // Edit mode shows the mesh as it is

        SURGE_PROFILE_FUNC("Scene::UpdateCloth");
        Physics* physics = mContext.Physics_;
        for(auto [entity, cloth, transform] : mRegistry.view<ClothComponent, TransformComponent>().each())
        {
            const MeshComponent* meshComponent = mRegistry.try_get<MeshComponent>(entity);
            if(!cloth.Active || !meshComponent || !meshComponent->Active || !meshComponent->MeshAsset)
            {
                physics->DestroyCloth(cloth.Runtime);
                continue;
            }

            const Mesh& mesh = *static_cast<const Mesh*>(meshComponent->MeshAsset.Raw());
            const glm::mat4& world = transform.GetTransform();
            const std::span<const SkinMatrix> palette = GetPalette(mRegistry, entity, mesh);
            if(!physics->UpdateCloth(cloth, mesh, world, palette, static_cast<uint64_t>(entt::to_integral(entity)), mRegistry.get<NameComponent>(entity).Name))
                continue;

            ClothInstance& instance = *cloth.Runtime.Instance;
            instance.Character = FindOwningCharacter(mRegistry, entity);

            const bool visible = !frustum || meshComponent->FirstPerson || instance.Version == 0 || frustum->IntersectsAABB(physics->GetClothCullBounds(instance), glm::mat4(1.0f));
            instance.OffscreenTime = visible ? 0.0f : instance.OffscreenTime + deltaTime;
            physics->SetClothFrozen(instance, instance.OffscreenTime > FREEZE_AFTER_SECONDS);

            // Out of view it may still throw a shadow into it
            instance.Drawn = visible || meshComponent->DropShadow;
            if(instance.Drawn)
                physics->BuildClothVertices(instance);
        }
    }

    void Scene::ReleaseCloth()
    {
        for(auto [entity, cloth] : mRegistry.view<ClothComponent>().each())
            mContext.Physics_->DestroyCloth(cloth.Runtime);
    }

    void Scene::OnClothDestroyed(entt::registry& registry, entt::entity entity)
    {
        mContext.Physics_->DestroyCloth(registry.get<ClothComponent>(entity).Runtime);
    }

} // namespace Surge
