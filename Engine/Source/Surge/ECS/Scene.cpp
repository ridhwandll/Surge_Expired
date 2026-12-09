// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/ECS/Prefab.hpp"

#include "Surge/Core/Profiler.hpp"
#include "Surge/Core/Window/Window.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/HighLevel/DefaultMeshes.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Core/Time/Clock.hpp"

#include <algorithm>

namespace Surge
{
    namespace
    {
        // The destroy queue itself: DestroyEntity tags, ProcessPendingEntityDestructions destroys every tagged entity (never saved or
        // copied, gone with the entity)
        struct PendingDestroyComponentXD {};

    } // namespace

    Scene::Scene(const String& name, const SceneContext& context, bool addStartupEntities)
        : mName(name), mContext(context)
    {
        // The UUID map follows every create/destroy (registry.clear() included), FindEntityByUUID only rebuilds it on a miss
        mRegistry.on_construct<IDComponent>().connect<&Scene::OnEntityIDCreated>(this);
        mRegistry.on_destroy<IDComponent>().connect<&Scene::OnEntityIDDestroyed>(this);

        if(addStartupEntities)
            AddStartupEntities();

        // Are these good here?
        mRegistry.on_destroy<ScriptComponent>().connect<&Scene::OnScriptDestroyed>(this);
        mRegistry.on_destroy<UICanvasComponent>().connect<&Scene::OnUICanvasDestroyed>(this);
        mRegistry.on_destroy<AudioSourceComponent>().connect<&Scene::OnAudioSourceDestroyed>(this);
    }

    Scene::~Scene()
    {
        StopPhysics(); // Bodies, characters and joints go before their components (a scene destroyed while running)
        mRegistry.clear();
    }

    void Scene::Reset()
    {
        SURGE_PROFILE_FUNC("Scene::Reset");
        SG_ASSERT(!mIsRunning, "[Scene] Reset() on a running scene: end it first (OnRuntimeEnd)");

        // Like the destructor: bodies before their components, then every entity through the destroy hooks (UUID map, scripts, canvases, sounds)
        StopPhysics();
        mRegistry.clear();
        for(auto&& pool : mRegistry.storage())
            pool.second.shrink_to_fit(); // clear() keeps the pools' memory: the next scene allocates its own

        // Back to a fresh scene's state. Per-frame scratch buffers are cleared after every use
        mName.clear();
        mIsPaused = false;
        mStepFrames = 0;
        mEntityMap = {};
        mEntityMapDirty = true;
        mAppendExisting.clear();
        mAppending = false;
        mCreatedScripts.clear();
        mDeferBodies = false;
        mDeferredBodies.clear();
        mSeenShapeDirtyCount = 0;
        mShapeRebuilds.clear();
        mJointBreaks.clear();
        mDispatchedJointBreaks.clear();
    }

    void Scene::OnRuntimeStart()
    {
        mIsRunning = true;

        LoadScriptAssets();
        StartPhysics();
    }

    void Scene::OnRuntimeEnd()
    {
        mIsRunning = false; // First: an OnDestroy that spawns a prefab must not start new scripts in a scene that is ending
        ReleaseScripts();   // OnDisable + OnDestroy while the scene's bodies, sounds and canvases still exist
        StopPhysics();      // Releases bodies, characters and joints now (the scene may live on a little, Physics settings may resize the world)
        ReleaseAudio();
    }

    void Scene::DestroyEntityImmediate(Entity entity)
    {
        const entt::entity handle = entity.Raw();
        SG_ASSERT(mRegistry.valid(handle), "[Scene] DestroyEntityImmediate() on a destroyed entity");

        // (Rid) The parent's OnDestroy runs first, then its children's in sibling order
        if(entity.HasComponent<ScriptComponent>())
            OnScriptDestroyed(mRegistry, handle);

        while(mRegistry.valid(handle))
        {
            const Uint firstChild = mRegistry.get<RelationshipComponent>(handle).FirstChild;
            if(firstChild == RELATIONSHIP_NULL)
                break;
            DestroyEntityImmediate(Entity(static_cast<entt::entity>(firstChild), this));
        }

        if(!mRegistry.valid(handle))
            return; // Destroyed by a script while its children went

        SetParent(entity, Entity {});
        mRegistry.destroy(handle);
    }

    void Scene::ProcessPendingEntityDestructions()
    {
        auto pending = mRegistry.view<PendingDestroyComponentXD>();
        if(pending.empty())
            return;

        // Snapshot (reused buffer, no allocation once warm): destroying removes tags from the pool being iterated. Entities tagged while these run (OnDestroy) are not in it and go next frame
        mDestroyScratch.assign(pending.begin(), pending.end());
        for(entt::entity raw : mDestroyScratch)
        {
            // Gone already when an earlier entry was its ancestor
            if(mRegistry.valid(raw))
                DestroyEntityImmediate(Entity(raw, this));
        }
        mDestroyScratch.clear();
    }

    void Scene::Update(EditorCamera& camera, const std::function<void(Scene&)>& editorDraw)
    {
        SURGE_PROFILE_FUNC("Scene::Update(Editor)");

        const float scaledDeltaTime = UpdateSimulation();
        UpdateTransforms();
        // No particle culling: the Editor draws the scene through several views with their own cameras
        UpdateRendering(camera.GetViewMatrix(), camera.GetProjectionMatrix(), camera.GetNearAndFarPlane(), scaledDeltaTime, false, &editorDraw);
        ProcessPendingEntityDestructions();
    }

    float Scene::UpdateSimulation()
    {
        if(mIsPaused)
        {
            if(mStepFrames == 0)
            {
                PushPhysicsChanges(); // Entities moved in the Editor while paused take their bodies along
                return 0.0f;
            }
            mStepFrames--;
        }

        // Order matters here: audio last, so what scripts changed this frame (positions, Play) is heard this frame
        UpdatePhysics();
        UpdateScripts();
        PushPhysicsChanges();
        UpdateAudio();

        // Scaled game time while running
        const float deltaTime = mContext.Clock_->GetSeconds();
        if(!mIsRunning)
            return deltaTime;

        const float scaledDeltaTime = deltaTime * mContext.Clock_->GetTimeScale();
        UpdateCameraShake(scaledDeltaTime);
        return scaledDeltaTime;
    }

    void Scene::Update()
    {
        SURGE_PROFILE_FUNC("Scene::Update()");

        const float scaledDeltaTime = UpdateSimulation();
        UpdateTransforms();

        const Entity cameraEntity = GetPrimaryCameraEntity();
        if(cameraEntity)
        {
            const auto& [transform, camera] = mRegistry.get<TransformComponent, CameraComponent>(cameraEntity.Raw());
            const RuntimeCamera& runtimeCamera = camera.Camera;
            UpdateRendering(glm::inverse(camera.GetViewTransform(transform.GetTransform())), runtimeCamera.GetProjectionMatrix(),
                            { runtimeCamera.GetPerspectiveNearClip(), runtimeCamera.GetPerspectiveFarClip() }, scaledDeltaTime, true);
        }
        else
        {
            UpdateParticles(scaledDeltaTime, nullptr, false); // Nothing is drawn, one-shot effects still finish (AutoDestroy)
            UpdateAnimation(scaledDeltaTime, nullptr);
        }

        ProcessPendingEntityDestructions();
    }

    void Scene::OnEntityIDCreated(entt::registry& registry, entt::entity entity)
    {
        // Loaders create entities with a random UUID and write the saved one in place afterwards, which no signal reports: the map stays
        // marked so a miss rebuilds it, while hits (spawned entities, references to existing ones) never do
        mEntityMap.insert_or_assign(registry.get<IDComponent>(entity).ID, entity);
        mEntityMapDirty = true;
    }

    void Scene::OnEntityIDDestroyed(entt::registry& registry, entt::entity entity)
    {
        const auto it = mEntityMap.find(registry.get<IDComponent>(entity).ID);
        if(it != mEntityMap.end() && it->second == entity)
            mEntityMap.erase(it);
    }

    void Scene::SetEntityID(Entity entity, UUID id)
    {
        IDComponent& idComponent = entity.GetComponent<IDComponent>();
        const auto it = mEntityMap.find(idComponent.ID);
        if(it != mEntityMap.end() && it->second == entity.Raw())
            mEntityMap.erase(it);
        idComponent.ID = id;
        mEntityMap.insert_or_assign(id, entity.Raw());
    }

    void Scene::RebuildEntityMap()
    {
        mEntityMap.clear();
        auto view = mRegistry.view<IDComponent>();
        mEntityMap.reserve(view.size());
        for(entt::entity entity : view)
            mEntityMap[view.get<IDComponent>(entity).ID] = entity;
        mEntityMapDirty = false;
    }

    Entity Scene::FindEntityByUUID(UUID id)
    {
        if(!id.IsValid())
            return {};

        // Hits are checked against the IDComponent: a stale one (an ID rewritten in place) rebuilds like a miss in a map that may be stale
        const auto found = mEntityMap.find(id);
        if(found != mEntityMap.end())
        {
            const IDComponent* idComponent = mRegistry.valid(found->second) ? mRegistry.try_get<IDComponent>(found->second) : nullptr;
            if(idComponent && idComponent->ID == id)
                return Entity(found->second, this);
        }
        else if(!mEntityMapDirty)
            return {};

        RebuildEntityMap();
        const auto it = mEntityMap.find(id);
        return it != mEntityMap.end() ? Entity(it->second, this) : Entity {};
    }

    void Scene::CreateEntity(Entity& outEntity, const String& name)
    {
        entt::entity e = mRegistry.create();
        outEntity = Entity(e, this);
        outEntity.AddComponent<IDComponent>();
        outEntity.AddComponent<NameComponent>(name);
        outEntity.AddComponent<TransformComponent>();
        outEntity.AddComponent<RelationshipComponent>();
    }

    void Scene::CreateEntityWithID(Entity& outEntity, const UUID& id, const String& name)
    {
        entt::entity e = mRegistry.create();
        outEntity = Entity(e, this);
        outEntity.AddComponent<IDComponent>(id);
        outEntity.AddComponent<NameComponent>(name);
        outEntity.AddComponent<TransformComponent>();
        outEntity.AddComponent<RelationshipComponent>();
    }

    void Scene::DestroyEntity(Entity entity)
    {
        if(!entity || !mRegistry.valid(entity.Raw()))
            return;

        // Queued once: the tag makes the duplicate check one lookup
        const entt::entity raw = entity.Raw();
        if(mRegistry.all_of<PendingDestroyComponentXD>(raw))
            return;
        mRegistry.emplace<PendingDestroyComponentXD>(raw);
    }

    void Scene::SetParent(Entity entity, Entity newParent)
    {
        if(entity == newParent)
            return;

        // An entity under its own descendant makes a loop: GetWorldMatrix never ends, DestroyEntityImmediate recurses forever and
        // UpdateTransforms never reaches the tree again. Lua calls this directly, the Editor checks it before
        if(newParent)
        {
            for(Uint ancestor = newParent.GetComponent<RelationshipComponent>().Parent; ancestor != RELATIONSHIP_NULL; ancestor = mRegistry.get<RelationshipComponent>(static_cast<entt::entity>(ancestor)).Parent)
            {
                if(static_cast<entt::entity>(ancestor) == entity.Raw())
                {
                    Log<Severity::Warn>("[Scene] IDIOT! SetParent: '{}' can't be parented to its own descendant '{}'", entity.GetComponent<NameComponent>().Name, newParent.GetComponent<NameComponent>().Name);
                    return;
                }
            }
        }

        auto& rel = entity.GetComponent<RelationshipComponent>();

        // Unlink from current parent
        if(rel.Parent != entt::null)
        {
            Entity oldParent((entt::entity)rel.Parent, this);
            auto& oldParentRel = oldParent.GetComponent<RelationshipComponent>();

            // If we are the first child, point the parent to our next sibling
            if((entt::entity)oldParentRel.FirstChild == entity.Raw())
                oldParentRel.FirstChild = rel.NextSibling;

            // Bridge the gap between our previous and next siblings
            if(rel.PreviousSibling != entt::null)
                Entity((entt::entity)rel.PreviousSibling, this).GetComponent<RelationshipComponent>().NextSibling = rel.NextSibling;

            if(rel.NextSibling != entt::null)
                Entity((entt::entity)rel.NextSibling, this).GetComponent<RelationshipComponent>().PreviousSibling = rel.PreviousSibling;

            oldParentRel.ChildrenCount--;
        }

        // Link to new parent
        rel.Parent = newParent ? (Uint)newParent.Raw() : entt::null;
        rel.PreviousSibling = entt::null;
        rel.NextSibling = entt::null;
        if(newParent)
        {
            auto& newParentRel = newParent.GetComponent<RelationshipComponent>();

            if(newParentRel.FirstChild == entt::null)
                newParentRel.FirstChild = (Uint)entity.Raw(); // We are the first and only child
            else
            {
                // Walk the sibling chain to find the end, and attach ourselves
                entt::entity currentSibling = (entt::entity)newParentRel.FirstChild;
                while(true)
                {
                    auto& siblingRel = mRegistry.get<RelationshipComponent>(currentSibling);
                    if(siblingRel.NextSibling == entt::null)
                    {
                        siblingRel.NextSibling = (Uint)entity.Raw();
                        rel.PreviousSibling = (Uint)currentSibling;
                        break;
                    }
                    currentSibling = (entt::entity)siblingRel.NextSibling;
                }
            }
            newParentRel.ChildrenCount++;
        }

        // The world matrix depends on the parent: without this a static child kept its old one until something moved
        if(TransformComponent* transform = mRegistry.try_get<TransformComponent>(entity.Raw()))
            transform->MarkDirty();
    }

    glm::vec3 Scene::GetWorldPosition(entt::entity entity) const
    {
        // Root entities (most sources) read their transform as is
        if(mRegistry.get<RelationshipComponent>(entity).Parent == RELATIONSHIP_NULL)
            return mRegistry.get<TransformComponent>(entity).Position;

        return glm::vec3(GetWorldMatrix(entity)[3]);
    }

    void Scene::OnResize(float width, float height)
    {
        if (width <= 0 || height <= 0)
            return;

        auto view = mRegistry.view<CameraComponent>();
        for(auto entity : view)
        {
            auto& cameraComponent = view.get<CameraComponent>(entity);
            if(!cameraComponent.FixedAspectRatio)
                cameraComponent.Camera.SetViewportSize(width, height);
        }
    }

    Entity Scene::GetEntityByName(const String& name)
    {
        auto view = mRegistry.view<NameComponent>();
        for(auto entityID : view)
        {
            if(view.get<NameComponent>(entityID).Name == name)
                return Entity { entityID, this };
        }

        return Entity { entt::null, nullptr };
    }

    Entity Scene::GetPrimaryCameraEntity()
    {
        auto view = mRegistry.view<TransformComponent, CameraComponent>();
        const entt::entity entity = FindSceneWide(view, [&view](entt::entity e) {
            const CameraComponent& camera = view.get<CameraComponent>(e);
            return camera.Primary && camera.Active;
        });
        return entity != entt::null ? Entity(entity, this) : Entity {};
    }

    Pair<RuntimeCamera*, glm::mat4> Scene::GetMainCameraEntity()
    {
        const Entity entity = GetPrimaryCameraEntity();
        if(!entity)
            return { nullptr, glm::mat4(1.0f) };

        const auto& [transform, camera] = mRegistry.get<TransformComponent, CameraComponent>(entity.Raw());
        return { &camera.Camera, transform.GetTransform() };
    }

    bool Scene::HasPersistentEntities()
    {
        return !mRegistry.storage<DontDestroyOnLoadComponent>().empty();
    }

    bool Scene::IsPersistent(entt::entity entity) const
    {
        // Only a root's component counts: up to the root first (hierarchies are shallow)
        Uint parent = mRegistry.get<RelationshipComponent>(entity).Parent;
        while(parent != RELATIONSHIP_NULL)
        {
            entity = static_cast<entt::entity>(parent);
            parent = mRegistry.get<RelationshipComponent>(entity).Parent;
        }
        const DontDestroyOnLoadComponent* persistent = mRegistry.try_get<DontDestroyOnLoadComponent>(entity);
        return persistent && persistent->Active;
    }

    void Scene::DestroyNonPersistent()
    {
        SURGE_PROFILE_FUNC("Scene::DestroyNonPersistent");
        SG_ASSERT(!mAppending, "[Scene] DestroyNonPersistent() between BeginAppend() and EndAppend()");

        // Roots snapshotted first: destroying rewrites the hierarchy. An OnDestroy may spawn new roots while this runs, the next pass takes them
        constexpr Uint MAX_PASSES = 4;
        for(Uint pass = 0; pass < MAX_PASSES; pass++)
        {
            mDestroyScratch.clear();
            for(const auto [entity, relationship] : mRegistry.view<RelationshipComponent>().each())
            {
                if(relationship.Parent != RELATIONSHIP_NULL)
                    continue;
                const DontDestroyOnLoadComponent* persistent = mRegistry.try_get<DontDestroyOnLoadComponent>(entity);
                if(!persistent || !persistent->Active)
                    mDestroyScratch.push_back(entity);
            }
            if(mDestroyScratch.empty())
                return;

            for(const entt::entity entity : mDestroyScratch)
            {
                if(mRegistry.valid(entity)) // An earlier OnDestroy may have destroyed it already
                    DestroyEntityImmediate(Entity(entity, this));
            }
        }
        mDestroyScratch.clear();
        Log<Severity::Warn>("[Scene] Scene.Load: OnDestroy callbacks kept creating entities, the ones created last are carried over to the next scene");
    }

    void Scene::UpdateTransforms()
    {
        SURGE_PROFILE_FUNC("Scene::UpdateTransforms");

        auto UpdateTransformHierarchy = [&](auto&& self, entt::entity entity, const glm::mat4& parentWorldTransform, bool parentDirty) -> void {
            auto& transform = mRegistry.get<TransformComponent>(entity);
            auto& rel = mRegistry.get<RelationshipComponent>(entity);
            bool isDirty = transform.IsDirty() || parentDirty;

            if(isDirty)
            {
                const glm::mat4& local = transform.GetLocalTransform();
                transform.SetWorldTransform(parentWorldTransform * local, rel.Parent != RELATIONSHIP_NULL);
            }

            // Recursively propagate down to all children
            entt::entity currentChild = (entt::entity)rel.FirstChild;
            while(currentChild != entt::null)
            {
                self(self, currentChild, transform.GetTransform(), isDirty);
                currentChild = (entt::entity)mRegistry.get<RelationshipComponent>(currentChild).NextSibling;
            }
        };

        auto view = mRegistry.view<TransformComponent, RelationshipComponent>();
        for(auto entity : view)
        {
            const auto& rel = view.get<RelationshipComponent>(entity);
            if(rel.Parent == entt::null)
                UpdateTransformHierarchy(UpdateTransformHierarchy, entity, glm::mat4(1.0f), false);
        }
    }

    void Scene::AddStartupEntities()
    {
        Entity runtimeCamera;
        CreateEntity(runtimeCamera, "RuntimeCamera");
        CameraComponent& cam = runtimeCamera.AddComponent<CameraComponent>();
        cam.Primary = true;
        cam.FixedAspectRatio = false;
        cam.Camera.SetProjectionType(RuntimeCamera::ProjectionType::Perspective);
        TransformComponent& transform = runtimeCamera.GetComponent<TransformComponent>();
        transform.Position = glm::vec3(-10, 6, 10);
        transform.Rotation = glm::vec3(-30, -45, 0);

        glm::vec2 windowSize = mContext.Window_->GetSize();
        OnResize(windowSize.x, windowSize.y);

        AssetManager* assetManager = mContext.AssetManager_;
        {
            Entity e;
            CreateEntity(e, "Cube");
            MeshComponent& meshComp = e.AddComponent<MeshComponent>();
            AssetID kek = assetManager->GetBuiltin(DefaultMesh::CUBE, AssetType::MESH);
            meshComp.MeshAsset = assetManager->Load<Mesh>(kek);

            TransformComponent& t = e.GetComponent<TransformComponent>();
            t.Position = glm::vec3(0.0f, 2.5f, 0.0f);
            t.Rotation = glm::vec3(45.0f, 60.0f, 20.0f);
            t.Scale = glm::vec3(1.0f, 1.0f, 1.0f);
            t.MarkDirty();
        }
        {
            Entity floor;
            CreateEntity(floor, "Floor");
            MeshComponent& meshComp = floor.AddComponent<MeshComponent>();
            AssetID kek = assetManager->GetBuiltin(DefaultMesh::CYLINDER, AssetType::MESH);
            meshComp.MeshAsset = assetManager->Load<Mesh>(kek);

            TransformComponent& t = floor.GetComponent<TransformComponent>();
            t.Position = glm::vec3(0.0f, 0.0f, 0.0f);
            t.Scale = glm::vec3(15.0f, 1.0f, 15.0f);
            t.MarkDirty();
        }
        {
            Entity directionalLight;
            CreateEntity(directionalLight, "Directional Light");
            LightComponent& lightComp = directionalLight.AddComponent<LightComponent>();
            lightComp.Type = LightType::DIRECTIONAL;
            lightComp.Intensity = 5.5f;
            lightComp.Radius = 1.0f;
            TransformComponent& t = directionalLight.GetComponent<TransformComponent>();
            t.Position = glm::vec3(0.0f, 0.0f, 0.0f);
            t.Rotation = glm::vec3(30.0f, -30.0f, 30.0f);
            t.MarkDirty();
        }
        {
            Entity env;
            CreateEntity(env, "Environment");
            env.AddComponent<EnvironmentComponent>();
            env.AddComponent<RendererSettingsComponent>();
        }
    }

} // namespace Surge
