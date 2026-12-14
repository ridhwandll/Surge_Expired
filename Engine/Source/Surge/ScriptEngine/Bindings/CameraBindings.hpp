// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once

namespace Surge::ScriptBinding
{
    // Camera.* (switches, blends, dialogue framing, world <-> screen), Screen.* (fades, letterbox), the camera tool components
    // (CameraFollowC, CameraPathC, CameraDollyC, CameraZoneC) and UICanvasC:WorldToCanvas
    void BindCamera(void* luaState);
}
