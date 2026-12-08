// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once

namespace Surge::ScriptBinding
{
    // RigidbodyC, the collider components, CharacterControllerC, JointC + Joint handles, and the Physics table (queries, layers, gravity)
    void BindPhysics(void* luaState);
}
