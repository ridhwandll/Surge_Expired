// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/ECS/Scene.hpp"

namespace Surge
{
    struct EnvironmentComponent;

    // Inspector sections of EnvironmentComponent, drawn inside the Inspector's two column component table. Every row explains itself in plain
    // words when the mouse rests on it and shows an arrow back to its default once it was changed
    namespace EnvironmentInspector
    {
        void Draw(Entity entity, EnvironmentComponent& component);
    } // namespace EnvironmentInspector

} // namespace Surge
