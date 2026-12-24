// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Surge::ScriptBinding
{
    // Rotation of a world matrix in degrees, like TransformC.Rotation (its scale taken out)
    inline glm::vec3 GetRotationDegrees(const glm::mat4& matrix)
    {
        glm::mat3 basis(matrix);
        for(int axis = 0; axis < 3; axis++)
            basis[axis] /= glm::max(glm::length(basis[axis]), 1e-8f);
        return glm::degrees(glm::eulerAngles(glm::quat_cast(basis)));
    }
} // namespace Surge::ScriptBinding

#define BIND_PROP(STRUCTT, PROP) \
        sol::property( \
            [](STRUCTT& c) -> decltype(STRUCTT::PROP) { return c.PROP; }, \
            [](STRUCTT& c, const decltype(STRUCTT::PROP)& val) { c.PROP = val; } \
        )

#define STRICT_READ(STRUCTT) \
        sol::meta_function::index, [](STRUCTT&, sol::stack_object key, sol::this_state s) -> sol::object { \
            String keyStr = key.is<String>() ? key.as<String>() : "<non-string-key>"; \
            Log<Severity::Warn>("Script accessed invalid field {} on {}. Returning nil.", keyStr, #STRUCTT); \
            return sol::make_object(s, sol::lua_nil); \
        }