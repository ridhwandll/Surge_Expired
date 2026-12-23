// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Picking/ScenePlacement.hpp"
#include "Picking/ScenePicker.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "SurgeMath/Math.hpp"

#include <algorithm>
#include <cmath>

namespace Surge::ScenePlacement
{
    namespace
    {
        // The tree's geometry as world space points: the vertices of static meshes (a box's corners only touch a surface they stand square
        // on: a turned sphere on a slope floated), the boxes of skinned meshes, capsules and meshes without CPU vertices. Placing runs once per
        // click, never per frame
        template <typename Visitor>
        void ForEachGeometryPoint(Entity root, Visitor&& visit)
        {
            auto visitBox = [&visit](const glm::mat4& toWorld, const glm::vec3& min, const glm::vec3& max) {
                for(int corner = 0; corner < 8; corner++)
                {
                    const glm::vec3 local((corner & 1) ? max.x : min.x, (corner & 2) ? max.y : min.y, (corner & 4) ? max.z : min.z);
                    visit(glm::vec3(toWorld * glm::vec4(local, 1.0f)));
                }
            };

            Scene& scene = *root.GetScene();
            entt::registry& registry = scene.GetRegistry();
            Vector<entt::entity> pending;
            pending.push_back(root.Raw());
            while(!pending.empty())
            {
                const entt::entity entity = pending.back();
                pending.pop_back();
                for(Uint child = registry.get<RelationshipComponent>(entity).FirstChild; child != RELATIONSHIP_NULL;
                    child = registry.get<RelationshipComponent>(static_cast<entt::entity>(child)).NextSibling)
                    pending.push_back(static_cast<entt::entity>(child));

                const MeshComponent* meshComponent = registry.try_get<MeshComponent>(entity);
                const Ref<Mesh> mesh = meshComponent && meshComponent->Active && !meshComponent->FirstPerson && meshComponent->MeshAsset ? meshComponent->MeshAsset.As<Mesh>() : nullptr;
                const CharacterControllerComponent* character = registry.try_get<CharacterControllerComponent>(entity);
                const bool hasCapsule = character && character->Active;
                if(!mesh && !hasCapsule)
                    continue;

                const glm::mat4 world = scene.GetWorldMatrix(entity); // From the local transforms: valid right after an edit
                if(mesh && mesh->IsSkinned())
                    visitBox(world, mesh->GetRestBounds().Min, mesh->GetRestBounds().Max);
                else if(mesh)
                {
                    const Vector<Vertex>& vertices = mesh->GetVertices();
                    for(const Submesh& submesh : mesh->GetSubmeshes())
                    {
                        const glm::mat4 toWorld = world * submesh.Transform;
                        const size_t first = submesh.BaseVertex;
                        const size_t last = std::min<size_t>(first + submesh.VertexCount, vertices.size());
                        const AABB& box = submesh.BoundingBox;
                        if(first < last)
                        {
                            for(size_t i = first; i < last; i++)
                                visit(glm::vec3(toWorld * glm::vec4(vertices[i].Position, 1.0f)));
                        }
                        else if(box.Min.x <= box.Max.x && box.Max.x < FLT_MAX * 0.25f) // Empty boxes, and the "infinite" ones of submeshes without vertices
                            visitBox(toWorld, box.Min, box.Max);
                    }
                }
                if(hasCapsule)
                {
                    const glm::vec3 halfExtent(character->Radius, character->Height * 0.5f, character->Radius);
                    visitBox(world, character->Center - halfExtent, character->Center + halfExtent);
                }
            }
        }

        glm::vec3 GetWorldPosition(Entity entity)
        {
            return glm::vec3(entity.GetScene()->GetWorldMatrix(entity.Raw())[3]);
        }

        glm::mat4 GetParentWorldMatrix(Entity entity, bool& outHasParent)
        {
            const Uint parent = entity.GetComponent<RelationshipComponent>().Parent;
            outHasParent = parent != RELATIONSHIP_NULL;
            return outHasParent ? entity.GetScene()->GetWorldMatrix(static_cast<entt::entity>(parent)) : glm::mat4(1.0f);
        }
    } // namespace

    bool GetExtent(Entity root, const glm::vec3& direction, float& outExtent)
    {
        SG_ASSERT(root, "[ScenePlacement] GetExtent() of a null entity");
        const glm::vec3 pivot = GetWorldPosition(root);
        float extent = -FLT_MAX;
        ForEachGeometryPoint(root, [&](const glm::vec3& point) { extent = glm::max(extent, glm::dot(pivot - point, direction)); });
        outExtent = extent;
        return extent > -FLT_MAX;
    }

    bool GetWorldBounds(Entity root, glm::vec3& outMin, glm::vec3& outMax)
    {
        SG_ASSERT(root, "[ScenePlacement] GetWorldBounds() of a null entity");
        outMin = glm::vec3(FLT_MAX);
        outMax = glm::vec3(-FLT_MAX);
        ForEachGeometryPoint(root, [&](const glm::vec3& point) {
            outMin = glm::min(outMin, point);
            outMax = glm::max(outMax, point);
        });
        return outMin.x <= outMax.x;
    }

    void RestOnSurface(Entity root, const glm::vec3& point, const glm::vec3& normal)
    {
        SG_ASSERT(root, "[ScenePlacement] RestOnSurface() of a null entity");
        SG_ASSERT(std::abs(glm::length(normal) - 1.0f) < 1e-3f, "[ScenePlacement] RestOnSurface() needs a unit normal");

        float extent;
        const glm::vec3 target = GetExtent(root, normal, extent) ? point + normal * extent : point;
        MoveBy(root, target - GetWorldPosition(root));
    }

    bool RaycastGround(const PickRay& ray, glm::vec3& outPoint)
    {
        if(ray.Direction.y > -1e-4f || ray.Origin.y <= 0.0f)
            return false;
        const glm::vec3 point = ray.Origin + ray.Direction * (-ray.Origin.y / ray.Direction.y);
        const glm::vec2 across(point.x - ray.Origin.x, point.z - ray.Origin.z);
        if(glm::dot(across, across) > MAX_GROUND_DISTANCE * MAX_GROUND_DISTANCE)
            return false;
        outPoint = glm::vec3(point.x, 0.0f, point.z);
        return true;
    }

    void MoveBy(Entity entity, const glm::vec3& offset)
    {
        SG_ASSERT(entity, "[ScenePlacement] MoveBy() of a null entity");
        bool hasParent;
        const glm::mat4 parentWorld = GetParentWorldMatrix(entity, hasParent);

        TransformComponent& transform = entity.GetComponent<TransformComponent>();
        transform.Position += hasParent ? glm::vec3(glm::inverse(parentWorld) * glm::vec4(offset, 0.0f)) : offset;
        transform.MarkDirty();
    }

    void MoveTo(Entity entity, const glm::vec3& position)
    {
        SG_ASSERT(entity, "[ScenePlacement] MoveTo() of a null entity");
        MoveBy(entity, position - GetWorldPosition(entity));
    }

    bool ToLocalPose(Entity entity, const glm::mat4& world, glm::vec3& outPosition, glm::vec3& outRotation)
    {
        SG_ASSERT(entity, "[ScenePlacement] ToLocalPose() of a null entity");
        bool hasParent;
        const glm::mat4 parentWorld = GetParentWorldMatrix(entity, hasParent);

        glm::vec3 scale;
        if(!Math::DecomposeTransform(hasParent ? glm::inverse(parentWorld) * world : world, outPosition, outRotation, scale))
            return false;
        outRotation = glm::degrees(outRotation);

        // Two sets of angles give the same rotation. A view turned more than 90 degrees comes back as the one with a half turn of roll, the
        // other one is the plain pitch and yaw
        if(std::abs(outRotation.z) > 90.0f)
        {
            outRotation.x -= std::copysign(180.0f, outRotation.x);
            outRotation.y = std::copysign(180.0f, outRotation.y) - outRotation.y;
            outRotation.z -= std::copysign(180.0f, outRotation.z);
        }
        return true;
    }

} // namespace Surge::ScenePlacement
