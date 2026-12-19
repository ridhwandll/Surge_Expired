// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include <glm/glm.hpp>
#include <utility>

namespace Surge
{
    class Mesh;
    struct ClothComponent;
    struct ClothInstance; // Cloth.hpp: the soft body and everything drawn from it

    // Which vertices follow the mesh exactly and hold the rest up. Edges are found in the mesh's own space
    // (a mesh lying flat in XZ, like the built-in plane, has its top at -Z)
    enum class ClothPinMode : uint8_t
    {
        TOP_EDGE,
        BOTTOM_EDGE,
        LEFT_EDGE,
        RIGHT_EDGE,
        VERTEX_COLOR, // Red channel: 0 = pinned, 1 = free, in between scales MaxDistance
        NONE,
        COUNT
    };

    // Everything the shared part of a cloth is built from: the same values share one ClothShape, a change rebuilds the cloth
    struct ClothShapeDesc
    {
        const Mesh* Source = nullptr;
        uint64_t MeshID = 0; // With Source: a freed mesh's address may be another mesh's later
        int MaterialSlot = -1; // -1: the whole mesh
        ClothPinMode PinMode = ClothPinMode::TOP_EDGE;
        float PinAmount = 0.0f;
        float MaxDistance = 0.0f;
        float BackStop = 0.0f;
        float Stretch = 1.0f;
        float Shear = 1.0f;
        float Bend = 0.0f;
        float Mass = 1.0f;
        glm::vec3 Scale = glm::vec3(1.0f); // World scale: constraint lengths are in meters

        static ClothShapeDesc From(const ClothComponent& cloth, const Mesh& mesh, const glm::mat4& world);

        bool operator==(const ClothShapeDesc&) const = default;
        bool Matches(const ClothShapeDesc& other) const; // ==, but the scale read from a rotating matrix is never exactly the same
    };

    // Live state of a ClothComponent. The instance lives on the heap (Jolt's workers read it through the body's user data, entt moves components
    // around). A copy starts empty like CharacterRuntime, a move transfers ownership
    struct ClothRuntime
    {
        ClothRuntime() = default;
        ClothRuntime(const ClothRuntime&) {}
        ClothRuntime& operator=(const ClothRuntime&) { return *this; } // Keeps its own cloth
        ClothRuntime(ClothRuntime&& other) noexcept { MoveFrom(other); }
        ClothRuntime& operator=(ClothRuntime&& other) noexcept
        {
            if(this != &other)
                MoveFrom(other);
            return *this;
        }
        ~ClothRuntime() { SG_ASSERT(!Instance, "[Physics] A cloth was never released: Scene::OnClothDestroyed must run before its component goes"); }

        bool IsValid() const { return Instance != nullptr; }
        bool IsRejected() const { return Rejected.Source != nullptr; } // Drawn as a normal mesh: over the budget or nothing to simulate

        ClothInstance* Instance = nullptr; // Created by Physics::UpdateCloth, freed by Physics::DestroyCloth
        ClothShapeDesc Rejected;           // What could not be simulated, tried again once it changes
        Uint RejectedVertices = 0;         // Over the budget: also tried again once this many fit

    private:
        void MoveFrom(ClothRuntime& other)
        {
            SG_ASSERT(!Instance, "[Physics] Moving a cloth runtime over a live one would leak it");
            Instance = std::exchange(other.Instance, nullptr);
            Rejected = other.Rejected;
            RejectedVertices = other.RejectedVertices;
        }
    };

} // namespace Surge
