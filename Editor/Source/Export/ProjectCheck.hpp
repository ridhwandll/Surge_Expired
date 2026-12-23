// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/Asset.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"

namespace Surge
{
    // One thing the project check found
    struct ProjectProblem
    {
        Severity Level = Severity::Error; // Error: BUILD stops, Warn: the export goes on
        String Location;                  // "Scenes/Village.srg > Door", an asset path, empty for the whole project
        String Message;
        AssetID Document = AssetID(AssetID::INVALID); // The scene or prefab it is in (a click opens it), INVALID otherwise
        UUID EntityID = UUID(UUID::INVALID);          // The entity of Document it is about, INVALID: the document itself
        bool ScriptProblems = false;                  // The Script Checker's count: the Console lists them
    };

    struct ProjectCheckReport
    {
        Vector<ProjectProblem> Problems; // Errors first, then by document path
        size_t Errors = 0;
        size_t Warnings = 0;
        size_t Scenes = 0;
        size_t Prefabs = 0;
        double Seconds = 0.0;
    };

    // What a build would ship, checked before it is exported. Reads the saved scene and prefab sources (.srg/.sprefab JSON), so no scene,
    // mesh or texture is loaded (only the scripts, for their Properties):
    //   errors   - a component, script slot or script property using a deleted asset, a reference to a deleted entity (script properties,
    //              joints, camera follow/dolly/zone: the fields Prefab.cpp's VisitEntityReferences remaps), a registered asset whose source
    //              file is gone, a scene file that doesn't parse, the Script Checker's problems (they block Play too)
    //   warnings - empty Entity/Asset script properties, empty script slots, meshes/audio sources/particle systems without their asset,
    //              colliders/cloth/animators without a mesh, camera tools pointing nowhere, more than one primary camera, a start scene
    //              without one, a prefab instance whose prefab was deleted, unsaved documents (the export uses the saved files). Prefabs
    //              get no warning for empty references: each instance sets its own
    namespace ProjectCheck
    {
        ProjectCheckReport Run(AssetID startScene);
    }

} // namespace Surge
