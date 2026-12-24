---@meta SurgeAPI

-- ==============================================================================
-- SURGE ENGINE: MASTER INTELLISENSE FILE
-- The Editor's Script Editor reads this file (Editor/Source/Scripting/LuaApi): autocomplete, parameter info,
-- quick info on hover, Surge type coloring and Alt+G into the API all come from the annotations below
-- (---@class / ---@field / ---@param / ---@return and the --- doc comments above each definition).
-- Nothing needs to be copied into a project. It is read once per Editor session: restart the Editor
-- after changing it. Never add it to a ScriptComponent: it only declares, nothing here runs
-- ==============================================================================

-- ==============================================================================
-- SCRIPT STRUCTURE, MODULES & PROPERTIES
-- ==============================================================================
-- An entity script defines any of these (all optional), each runs with the owning entity:
--   function OnCreate(entity) end                    -- once, the frame the script starts
--   function OnEnable(entity) end                    -- after OnCreate, and whenever it is enabled again
--   function OnDisable(entity) end                   -- when disabled, and before OnDestroy
--   function OnFixedUpdate(entity, fixedDt) end      -- before every physics step (1/60 s), forces go here
--   function OnUpdate(entity, deltaTime) end         -- every frame
--   function OnLateUpdate(entity, deltaTime) end     -- every frame, after every OnUpdate (cameras, follow logic)
--   function OnDestroy(entity) end                   -- entity destroyed, scene unloaded or Play stopped
--   function OnCollisionEnter(entity, other, hit) end -- physics contact begins / ends (hit: ContactHit)
--   function OnCollisionExit(entity, other, hit) end
--   function OnTriggerEnter(entity, other, hit) end   -- same, when one of the bodies is a sensor (IsSensor)
--   function OnTriggerExit(entity, other, hit) end    -- 'other' may be destroyed already: check other:IsValid()
--   function OnControllerHit(entity, other, hit) end  -- a Character Controller touched something (runs on both)
--   function OnJointBreak(entity, jointName, other) end -- one of the entity's joints broke ('other' nil for the world)
--   function OnAnimationEvent(entity, event, clip) end -- the playing clip passed an event (Animator > Events in the Inspector)
-- Frame order: fixed steps (OnFixedUpdate) -> contact, character and joint events -> animation events -> OnUpdate -> new scripts' OnCreate/OnEnable
--              -> UI canvas scripts -> OnLateUpdate.
-- An entity can have any number of scripts (Script Component), each with its own globals and Properties;
-- they never leak into other scripts. Toggle one with entity.ScriptC:SetScriptActive("Name", false).
--
-- MODULES (share code and state without _G)
--   local State = require("Scripts.Game.State")  -- Assets/Scripts/Game/State.lua
--   "Scripts/Game/State" and "Scripts/Game/State.lua" work too, and a unique file name alone
--   ("State") is found anywhere in the project. A module runs once per play session and every
--   script that requires it gets the same value, so a table returned by a module is shared state.
--   A module that returns nothing exports its globals. Only script assets can be required
--   (no files, no native modules), so it works the same in the Editor and on Android.
--   The Editor resets modules and _G whenever Play starts or stops.
--
-- PROPERTIES (edited per entity in the Inspector)
--   Properties = {
--       Speed  = 6.5,                                   -- FLOAT (plain values work: number, boolean,
--       Lives  = 3,                                     -- INT    string, Math.Vec2/Vec3/Vec4)
--       Jump   = Property.Float(2.0, 0, 10, "Jump height in meters"), -- range + tooltip
--       Tint   = Property.Color(1, 0.5, 0, 1),
--       Target = Property.Entity("Who to follow"),     -- picked by dropping an entity from the Hierarchy
--   }
--   function OnUpdate(entity, dt) local speed = Properties.Speed end
-- Properties holds plain values at runtime: the Inspector values are written into it once, before
-- OnCreate, so reading Properties.X costs the same as any table field. Top level code runs before
-- that, so read Properties inside the callbacks. An Entity property is nil when nothing is assigned.

--- Typed declarations for the Properties table. At runtime they just return the value, the extra
--- arguments (range, tooltip) are only read by the Editor.
---@class Property
Property = {}

--- A number edited with a drag field, or a slider when min < max.
---   Speed = Property.Float(6.5, 0, 20, "Meters per second")
---@param value number|nil Default (0)
---@param min number|nil Range minimum, used when min < max
---@param max number|nil Range maximum
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return number
function Property.Float(value, min, max, tooltip) end

--- A whole number edited with a drag field, or a slider when min < max.
---@param value integer|nil Default (0)
---@param min integer|nil Range minimum, used when min < max
---@param max integer|nil Range maximum
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return integer
function Property.Int(value, min, max, tooltip) end

--- A checkbox.
---@param value boolean|nil Default (false)
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return boolean
function Property.Bool(value, tooltip) end

--- A single line text field.
---@param value string|nil Default ("")
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return string
function Property.String(value, tooltip) end

--- A Vec2 edited as two numbers.
---@param x number|nil Default (0)
---@param y number|nil Default (0)
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return Vec2
function Property.Vec2(x, y, tooltip) end

--- A Vec3 edited as three numbers (positions, directions, Euler angles in degrees).
---@param x number|nil Default (0)
---@param y number|nil Default (0)
---@param z number|nil Default (0)
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return Vec3
function Property.Vec3(x, y, z, tooltip) end

--- A Vec4 edited as four numbers. Use Property.Color for colors.
---@param x number|nil Default (0)
---@param y number|nil Default (0)
---@param z number|nil Default (0)
---@param w number|nil Default (0)
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return Vec4
function Property.Vec4(x, y, z, w, tooltip) end

--- A Vec4 edited with a color picker (defaults to white). Components are 0..1 (x, y, z, w = r, g, b, a).
---@param r number|nil Default (1)
---@param g number|nil Default (1)
---@param b number|nil Default (1)
---@param a number|nil Default (1)
---@param tooltip string|nil Shown when hovering the field in the Inspector
---@return Vec4
function Property.Color(r, g, b, a, tooltip) end

--- Reference to another entity of the scene, nil when none is assigned.
---@param tooltip string|nil
---@return Entity|nil
function Property.Entity(tooltip) end

--- Reference to an asset, picked by dropping it from the Content Browser. The script gets the asset's path
--- (Assets-relative, e.g. "Meshes/Rock.glb"), ready for MeshC:SetMesh, AudioSourceC:SetAudioClip, Scene.Load...
--- Saved by ID: renaming or moving the asset keeps the reference. nil when none is assigned.
---@param kind string|nil Accepted asset type: "MESH", "TEXTURE2D", "AUDIO", "MATERIAL", "SCRIPT", "FONT", "SCENE", "UI_LAYOUT", "PARTICLE_EFFECT", "PREFAB" (nil = any)
---@param path string|nil Default asset path
---@param tooltip string|nil
---@return string|nil
function Property.Asset(kind, path, tooltip) end

--- One string out of a fixed list, edited with a dropdown.
---   Difficulty = Property.Enum("Normal", { "Easy", "Normal", "Hard" })
---@param value string|nil Default (the first option when nil)
---@param options string[]
---@param tooltip string|nil
---@return string
function Property.Enum(value, options, tooltip) end

--- A Lua array of one element type, edited as a list (+ / - buttons).
---   Waypoints = Property.Array("Entity"), Speeds = Property.Array("Float", { 1, 2.5 }), Props = Property.Array("Asset:MESH")
---@param elementType string "Float", "Int", "Bool", "String", "Vec2", "Vec3", "Vec4", "Color", "Entity", "Asset" or "Asset:<KIND>"
---@param values table|nil Default elements
---@param tooltip string|nil
---@return table
function Property.Array(elementType, values, tooltip) end

-- ==============================================================================
-- TIME, SCENE, PHYSICS QUERIES & SAVE DATA
-- ==============================================================================
---@class Time
Time = {}
--- Seconds since the last frame, scaled by the time scale (also the deltaTime OnUpdate receives).
---@return number
function Time.GetDeltaTime() end
--- Real seconds since the last frame, ignoring the time scale. Use it for UI animations and pause menus.
---@return number
function Time.GetUnscaledDeltaTime() end
--- Scaled seconds since the play session started.
---@return number
function Time.GetTime() end
--- Real seconds since the play session started, ignoring the time scale.
---@return number
function Time.GetUnscaledTime() end
--- Frames since the play session started.
---@return integer
function Time.GetFrameCount() end
--- The fixed physics step (1 / the project's physics Fixed Rate, 1/60 s by default), what OnFixedUpdate receives.
---@return number
function Time.GetFixedDeltaTime() end
--- The current time scale (1 = normal speed), see SetTimeScale.
---@return number
function Time.GetTimeScale() end
--- 0 freezes the game (physics and script delta time), 0.5 is slow motion, 1 is normal. Rendering, input and audio keep running.
---@param scale number
function Time.SetTimeScale(scale) end

---@class Scene
Scene = {}
--- First entity with this name in the running scene, nil if there is none.
---@param name string
---@return Entity|nil
function Scene.FindEntity(name) end
--- The camera the game renders from (the first active Primary CameraC, a DontDestroyOnLoad one only when the loaded scene has
--- none), nil when there is none. Handy for triggers that shake or move the camera without owning it.
---   local cam = Scene.GetPrimaryCamera()
---   if cam then cam.CameraC:Shake(0.6, 0.4) end
---@return Entity|nil
function Scene.GetPrimaryCamera() end
--- Creates an empty entity (with a Name and Transform) in the running scene. Add components with entity:AddMeshC() & co.
--- nil when no scene is running.
---@param name string
---@return Entity|nil
function Scene.CreateEntity(name) end
--- Spawns a copy of a prefab asset (.sprefab) in the running scene and returns its root entity, nil if the path is not a prefab.
--- position/rotation (degrees) replace the prefab root's, parent attaches it to an entity. The copy's physics bodies start at that pose and
--- its scripts already ran OnCreate + OnEnable, so you can configure them on the next line. Cheap after the first call (the prefab stays loaded).
---   local enemy = Scene.Instantiate(Properties.EnemyPrefab, Math.Vec3.new(0, 1, 5))   -- Property.Asset("PREFAB")
---   enemy:GetScript("Enemy").Target = entity   -- the callback's entity (scripts have no Self global)
---@param prefabPath string
---@param position Vec3|nil
---@param rotation Vec3|nil
---@param parent Entity|nil
---@return Entity|nil
function Scene.Instantiate(prefabPath, position, rotation, parent) end
--- Switches to a fresh copy of a scene asset at the end of the frame. Modules, _G and Storage survive the switch,
--- the old scene's entities are destroyed (OnDisable/OnDestroy) except DontDestroyOnLoad ones (entity:DontDestroyOnLoad()),
--- which keep running. Entities you kept from the old scene turn invalid (check :IsValid()). A scene file that can't be read
--- leaves the current scene running. Returns false if the path is not a scene asset.
---   Scene.Load("Scenes/Level2.srg")   -- or a Property.Asset("SCENE") value
---@param scenePath string
---@return boolean
function Scene.Load(scenePath) end

--- Result of Physics.Raycast, RaycastAll and the shape casts. A table passed as 'out' is refilled in place, its Point/Normal
--- vectors too: copy the vectors you keep past the next query (Math.Vec3.new(hit.Point.x, hit.Point.y, hit.Point.z)).
---@class RaycastHit
---@field Entity Entity|nil The entity owning the hit body (a character's inner body reports the character), nil if it no longer exists
---@field Point Vec3 World position of the hit
---@field Normal Vec3 Surface normal at the hit point
---@field Distance number From the origin to the hit (along the cast for shape casts)

--- Third parameter of OnCollisionEnter/Exit, OnTriggerEnter/Exit and OnControllerHit. One table shared by every call:
--- read it inside the callback, copy the vectors you keep (Math.Vec3.new(hit.Point.x, hit.Point.y, hit.Point.z)).
---@class ContactHit
---@field Point Vec3 World position of the contact
---@field Normal Vec3 Contact normal pointing toward this entity (away from 'other')
---@field Speed number Closing speed along the normal (m/s) when the contact began, 0 on exits: impact sounds, damage

--- Sounds without an entity (one-shots, music) and the project's mixer (Audio Mixer panel: buses, ducking, snapshots).
--- Clips are Assets-relative paths ("Audio/Jump.wav"), resolved through a small cache: calling these every frame costs no allocation.
--- A sound handle is an integer; a stale one (the sound ended, its slot was reused) is ignored by every function taking it.
---   Audio.PlayOneShot("Audio/Coin.wav")                                      -- 2D, on the SFX bus
---   Audio.PlayOneShot("Audio/Hit.wav", entity.TransformC.Position, HitOpts)  -- 3D at a position, reused options table
---   Audio.PlayMusic("Audio/Theme.ogg", 2)                                    -- crossfades from the current track over 2 s
---   Audio.SetSnapshot("Underwater", 0.5)                                     -- blend the mixer to a saved snapshot
---@class Audio
Audio = {}

--- Options of Audio.PlayOneShot. Keep the table and reuse it: reading it allocates nothing.
---@class AudioOneShotOptions
---@field Bus? string Mixer bus name, "SFX" by default
---@field Volume? number 1 = the clip's own volume
---@field Pitch? number 1 = normal
---@field VolumeVariance? number 0..1, each shot picks a volume in Volume * (1 +- VolumeVariance)
---@field PitchVariance? number 0..1, each shot picks a pitch in Pitch * (1 +- PitchVariance): footsteps that don't repeat
---@field Priority? integer 0..255, 128 default. At the voice limit the lowest priority (then the quietest) sound gives its voice up
---@field MinDistance? number 3D: full volume closer than this
---@field MaxDistance? number 3D: no further attenuation beyond this
---@field Attenuation? integer AttenuationModel value, INVERSE_DISTANCE default
---@field Clips? string[] One of these clips at random per shot (the path argument is the fallback)

--- Options of Audio.PlayMusic.
---@class AudioMusicOptions
---@field Volume? number
---@field Loop? boolean true by default
---@field StartTime? number Seconds into the track
---@field Bus? string "Music" by default

--- Plays a clip once, fire and forget. With a position it is a 3D sound there, without one a 2D sound.
--- At most "Instances per Clip" shots of one clip play at once (the oldest is replaced) and a shot of a clip that started less than
--- "Repeat Guard" ago is dropped (Project Settings > Audio). Finished shots keep their sound for the clip's next shot: no allocation.
---@param path string Assets-relative audio clip
---@param position? Vec3|AudioOneShotOptions World position (3D), or the options of a 2D shot
---@param options? AudioOneShotOptions
---@return integer|nil handle nil when the shot was dropped or the clip could not be loaded
function Audio.PlayOneShot(path, position, options) end
--- Stops a one-shot.
---@param handle integer
---@param fadeSeconds? number 0 = at once
function Audio.Stop(handle, fadeSeconds) end
--- True while the one-shot plays (false once it ended, was stopped or lost its voice).
---@param handle integer
---@return boolean
function Audio.IsPlaying(handle) end
--- Changes a one-shot's volume, over fadeSeconds.
---@param handle integer
---@param volume number
---@param fadeSeconds? number
function Audio.SetVolume(handle, volume, fadeSeconds) end
--- Loads and decodes a clip now (a loading screen), so its first PlayOneShot doesn't decode on the spot.
---@param path string
---@return boolean loaded
function Audio.Preload(path) end

--- Plays a music track (streamed, on the Music bus), crossfading from the current one. The same track already playing keeps playing.
--- Music takes no voice and survives Scene.Load.
---@param path string
---@param fadeSeconds? number Crossfade, 1 s by default
---@param options? AudioMusicOptions
function Audio.PlayMusic(path, fadeSeconds, options) end
--- Fades the music out.
---@param fadeSeconds? number 1 s by default
function Audio.StopMusic(fadeSeconds) end
--- Path of the track playing (or fading in), nil without one.
---@return string|nil
function Audio.GetMusic() end

--- Sets a bus' runtime volume (on top of the mixer's saved volume, not saved): settings menu sliders.
---   Audio.SetBusVolume("Music", 0.5)
---@param bus string Bus name: Master, Music, SFX, UI, Voice or one added in the Audio Mixer
---@param volume number Linear, 1 = the mixer's volume
---@param fadeSeconds? number
function Audio.SetBusVolume(bus, volume, fadeSeconds) end
---@param bus string
---@return number
function Audio.GetBusVolume(bus) end
---@param bus string
---@param muted boolean
function Audio.SetBusMuted(bus, muted) end
---@param bus string
---@return boolean
function Audio.IsBusMuted(bus) end
--- Pauses everything on a bus and the buses under it (sounds resume where they stopped).
---@param bus string
---@param paused? boolean true by default
function Audio.PauseBus(bus, paused) end
--- True when the bus or a bus above it is paused (by a script, the game pause or the Editor).
---@param bus string
---@return boolean
function Audio.IsBusPaused(bus) end
--- Game pause: pauses every bus flagged "Game pause" in the mixer (SFX and Voice by default), so the UI and music keep playing.
---@param paused boolean
function Audio.SetPaused(paused) end
---@return boolean
function Audio.IsPaused() end
--- Blends the mixer to a snapshot (saved volumes + low-pass per bus): "Underwater", "PauseMenu". "Default" = the mixer's own settings.
---@param name string
---@param seconds? number 0.5 s by default
---@return boolean found false (and a warning) for an unknown name
function Audio.SetSnapshot(name, seconds) end
--- Name of the snapshot the mixer is at or blending to.
---@return string
function Audio.GetSnapshot() end
--- Sounds mixing now.
---@return integer
function Audio.GetVoiceCount() end
--- The project's voice limit on this platform.
---@return integer
function Audio.GetMaxVoices() end

--- Queries see the bodies of the running scene (Play mode). layerMask: only bodies on these layers (Physics.GetLayerMask), every
--- layer when omitted or nil. ignore: an entity whose body (or character) is skipped, e.g. the caster itself.
--- Functions taking 'out' fill that table instead of creating one: reuse it in per-frame queries (no garbage for the GC).
---@class Physics
Physics = {}
--- Closest body along a ray (sensors included).
---   local hit = Physics.Raycast(eye, forward, 50, nil, entity, hitCache)
---@param origin Vec3
---@param direction Vec3 Does not need to be normalized
---@param maxDistance number
---@param layerMask? integer
---@param ignore? Entity
---@param out? table Filled and returned on a hit (untouched on a miss)
---@return RaycastHit|nil
function Physics.Raycast(origin, direction, maxDistance, layerMask, ignore, out) end
--- Every body along a ray, nearest first, one hit per body.
---   local hits = Physics.RaycastAll(eye, forward, 50, nil, entity, hitsCache)
---@param origin Vec3
---@param direction Vec3
---@param maxDistance number
---@param layerMask? integer
---@param ignore? Entity
---@param out? table Filled and returned instead of a new table: its hit tables are reused, entries past the hits removed
---@return RaycastHit[]
function Physics.RaycastAll(origin, direction, maxDistance, layerMask, ignore, out) end
--- Sweeps a sphere along a direction: the first body it would touch (thick rays: aim assist, ground probes).
---@param origin Vec3 Sphere center at the start
---@param radius number
---@param direction Vec3
---@param maxDistance number
---@param layerMask? integer
---@param ignore? Entity
---@param out? table Filled and returned on a hit (untouched on a miss)
---@return RaycastHit|nil
function Physics.SphereCast(origin, radius, direction, maxDistance, layerMask, ignore, out) end
--- Sweeps a box along a direction.
---@param origin Vec3 Box center at the start
---@param halfExtents Vec3
---@param rotation Vec3 Euler degrees
---@param direction Vec3
---@param maxDistance number
---@param layerMask? integer
---@param ignore? Entity
---@param out? table Filled and returned on a hit (untouched on a miss)
---@return RaycastHit|nil
function Physics.BoxCast(origin, halfExtents, rotation, direction, maxDistance, layerMask, ignore, out) end
--- Sweeps a capsule (standing along Y before rotation) along a direction: will a character fit through there?
---@param origin Vec3 Capsule center at the start
---@param radius number
---@param height number Total height, caps included
---@param rotation Vec3 Euler degrees
---@param direction Vec3
---@param maxDistance number
---@param layerMask? integer
---@param ignore? Entity
---@param out? table Filled and returned on a hit (untouched on a miss)
---@return RaycastHit|nil
function Physics.CapsuleCast(origin, radius, height, rotation, direction, maxDistance, layerMask, ignore, out) end
--- Every entity whose body overlaps a sphere (explosions, pickups in range).
---@param center Vec3
---@param radius number
---@param layerMask? integer
---@param ignore? Entity
---@param out? table Filled and returned instead of a new table
---@return Entity[]
function Physics.OverlapSphere(center, radius, layerMask, ignore, out) end
--- Every entity whose body overlaps a box.
---@param center Vec3
---@param halfExtents Vec3
---@param rotation Vec3 Euler degrees
---@param layerMask? integer
---@param ignore? Entity
---@param out? table
---@return Entity[]
function Physics.OverlapBox(center, halfExtents, rotation, layerMask, ignore, out) end
--- Every entity whose body overlaps a capsule (standing along Y before rotation).
---@param center Vec3
---@param radius number
---@param height number Total height, caps included
---@param rotation Vec3 Euler degrees
---@param layerMask? integer
---@param ignore? Entity
---@param out? table
---@return Entity[]
function Physics.OverlapCapsule(center, radius, height, rotation, layerMask, ignore, out) end
--- World gravity in m/s^2.
---@return Vec3
function Physics.GetGravity() end
--- Changes the world gravity for this play session (Project Settings' value comes back when Play stops). Sleeping bodies stay asleep until touched.
---@param gravity Vec3
function Physics.SetGravity(gravity) end
--- Index (0-15) of the layer named in Project Settings > Physics, -1 when no layer has that name.
---@param name string
---@return integer
function Physics.GetLayer(name) end
--- Name of a layer, "" when it is unused.
---@param layer integer
---@return string
function Physics.GetLayerName(layer) end
--- Query mask of the named layers, e.g. Physics.GetLayerMask("Default", "Ground"). Cache it, it does not change at runtime.
---@param ... string
---@return integer
function Physics.GetLayerMask(...) end
--- Whether the collision matrix lets bodies on these two layers collide.
---@param layerA integer
---@param layerB integer
---@return boolean
function Physics.ShouldCollide(layerA, layerB) end

--- Persistent save data, survives app restarts (Android internal storage, %APPDATA%/SurgeEngine/<Project> on Windows).
--- Values: nil, boolean, number, string, Math.Vec2/Vec3/Vec4 and tables of those. Keys: 1-64 of a-z A-Z 0-9 _ - .
--- File IO: save on events (level done, settings changed), not every frame.
---@class Storage
Storage = {}
--- Writes a value under key (one JSON file per key), replacing what was saved before. False on an invalid key or value, or a write error.
---   Storage.Save("progress", { level = 3, coins = 120 })
---@param key string
---@param value any
---@return boolean ok
function Storage.Save(key, value) end
--- Reads the value saved under key, or default when nothing is saved (or the file is unreadable).
---   local progress = Storage.Load("progress", { level = 1, coins = 0 })
---@param key string
---@param default any Returned when nothing is saved under key
---@return any
function Storage.Load(key, default) end
--- Whether something is saved under key.
---@param key string
---@return boolean
function Storage.Has(key) end
--- Removes the value saved under key. False when the key is invalid or the file could not be removed.
---@param key string
---@return boolean ok
function Storage.Delete(key) end

--- Diagnostics: live performance numbers, the frame pacing profiling switch and the performance overlay (Ctrl+F3, or a two finger
--- triple tap on a touch screen: Off -> Compact -> Detailed -> Off). Timings are averaged over 0.5 s. Measuring runs only while
--- something reads it: each GetStats call keeps it (and the GPU timestamps) running for a second, otherwise it costs nothing.
---@class DiagnosticsGroup
---@field Name string Render graph group (MainScene, Shadow, PostProcess...)
---@field Ms number Average GPU milliseconds

---@class DiagnosticsStats
---@field FPS number
---@field FrameMs number Frame time: CPU work plus every wait (GPU, swapchain, frame pacing, frame cap)
---@field FrameMaxMs number
---@field CPUWorkMs number The frame's own CPU time, without those waits
---@field CPUWorkMaxMs number
---@field GPUWorkMs number GPU work (sum of the timed scopes, not the swapchain wait)
---@field GPUWorkMaxMs number
---@field GPUCommandBufferMs number Whole GPU command buffer, includes the swapchain wait
---@field GPUDisplayWaitMs number GPU idle until the display released the swapchain image (vsync), not part of GPUWorkMs
---@field LastFrameMs number Last frame, not averaged
---@field LastGPUWorkMs number Last resolved GPU frame, not averaged
---@field GPUTiming boolean The GPU fields are valid
---@field TargetMs number 1000 / frame cap (60 Hz when uncapped)
---@field DrawCalls integer
---@field Triangles integer Triangles drawn by every pass of the frame (shadow casters count again)
---@field Meshes integer Submitted meshes (before culling)
---@field Lights integer
---@field MaxLights integer
---@field Sprites integer
---@field Texts integer
---@field UIItems integer UI sprites + text blocks
---@field Particles integer Alive particles
---@field MaxParticles integer
---@field Animators integer
---@field Entities integer Entities in the running scene
---@field GPUMemoryMB integer
---@field GPUMemoryBudgetMB integer
---@field GPUName string
---@field CPUName string CPU model without vendor marks and clock ("Intel Core i7-10750H", Android 12+: "QTI SM6115"), "" when unknown
---@field CPUThreads integer Logical CPU cores
---@field CPUUsage number Percent of every CPU thread the game used over the last second (0-100), -1 until the first second passed
---@field ScriptMs number Lua callbacks (OnUpdate & co) per frame, including the garbage collection steps their allocations trigger
---@field ScriptMaxMs number
---@field LuaAllocKB number KB Lua allocated per frame: the garbage the GC has to collect again, keep it low on phones
---@field LuaAllocs number Lua allocations per frame (tables, strings, closures, vectors...)
---@field LuaMemoryMB number Lua heap in use (live data + garbage not collected yet)
---@field ScreenWidth integer
---@field ScreenHeight integer
---@field RenderWidth integer 3D scene resolution (render scale applied)
---@field RenderHeight integer
---@field RenderScale number
---@field Thermal string None, Light, Moderate, Severe, Critical, Emergency, Shutdown ("" when unknown: Windows, Android < 11)
---@field NetRole string Network session: "none", "server" or "client"
---@field NetPeers integer
---@field NetPingMs number
---@field NetKBIn number KB/s received over the last second (ENet wire bytes)
---@field NetKBOut number KB/s sent
---@field NetMs number Network Poll + Flush per frame (ENet, discovery, HTTP callbacks, message handlers)
---@field PhysicsMs number Physics steps per frame (Jolt), without OnFixedUpdate (that is in ScriptMs)
---@field PhysicsMaxMs number
---@field PhysicsSteps number Fixed steps per frame (averaged: 0.5 at 30 Hz physics in a 60 fps game)
---@field PhysicsBodies integer
---@field PhysicsActiveBodies integer Awake bodies, the rest sleep and cost nothing
---@field PhysicsQueries number Raycasts, shape casts and overlaps per frame
---@field PhysicsCharacters integer Live character controllers
---@field PhysicsJoints integer Live joints
---@field PhysicsCloths integer Live cloths
---@field PhysicsClothVertices integer Their simulated vertices, against the cloth budget
---@field RenderMs number Renderer CPU time per frame (render graph prepare/record, submit), without waiting on the GPU or display
---@field RenderMaxMs number
---@field AudioSounds integer Live sound instances
---@field AudioMemoryMB number Decoded (non streaming) audio clips in memory
---@field AudioVoices integer Sounds mixing now (music and Editor previews take no voice)
---@field AudioMaxVoices integer The project's voice limit on this platform (Project Settings > Audio)
---@field AudioVirtualVoices integer Sounds that lost their voice and keep their time until one frees
---@field AudioOneShots integer One-shots playing
---@field AudioStolen integer Voices taken by more important sounds, last second
---@field AudioDropped integer One-shots refused (no voice for their priority, repeat guard), last second
---@field ProcessMemoryMB number Physical memory the game uses (0 when unknown), updated once a second
---@field LoadedAssets integer Assets in memory, updated once a second
---@field ScriptInstances integer Running entity scripts in the scene, updated once a second
---@field Groups DiagnosticsGroup[] Slowest first
---@field GroupCount integer
---@class Diagnostics
Diagnostics = {}
--- Fills and returns `stats` (a new table without), reuse one table to create no garbage per frame.
---@param stats table|nil
---@return DiagnosticsStats
function Diagnostics.GetStats(stats) end
--- Profiling switch, on by default. Off presents every frame as soon as it is ready (no frame pacing, no frame cap): the GPU stays
--- fully loaded, so GPUWorkMs shows the real cost. Paced, phones lower the GPU clock until the work fills the frame interval.
---@param enabled boolean
function Diagnostics.SetFramePacing(enabled) end
--- Whether frame pacing (and the frame cap) is on, see SetFramePacing.
---@return boolean
function Diagnostics.IsFramePacingEnabled() end
--- Off -> Compact -> Detailed -> Off. Bind it to a button where there is no keyboard.
function Diagnostics.ToggleOverlay() end
--- Shows the performance overlay in a given mode.
---@param mode string "Off" | "Compact" | "Detailed"
function Diagnostics.SetOverlay(mode) end
--- The performance overlay's current mode.
---@return string "Off" | "Compact" | "Detailed"
function Diagnostics.GetOverlay() end
--- Ctrl+F3 and the two finger triple tap, on by default. Lock them in a shipped game, ToggleOverlay/SetOverlay keep working.
---@param enabled boolean
function Diagnostics.SetHotkeyEnabled(enabled) end
--- Whether Ctrl+F3 / the two finger triple tap toggle the overlay.
---@return boolean
function Diagnostics.IsHotkeyEnabled() end

-- ==============================================================================
-- NETWORK (Http, Json, Network)
-- ==============================================================================
--- Async HTTP(S) on the platform's own stack (WinHTTP, Android HttpsURLConnection). Requests run one at a time on a worker thread,
--- the callback runs on the main thread from a later frame (never inside the call). Android allows https:// only.
---@class HttpResponse
---@field Ok boolean Status 200-299 and no Error
---@field Status integer HTTP status, 0 when no response arrived
---@field Body string
---@field Error string|nil "timeout", "dns", "connect", "tls", "cleartext", "too_large", "bad_url", "queue_full", "network"

---@class HttpOptions
---@field Url string
---@field Method string|nil "GET" (default), "POST", "PUT", "DELETE"
---@field Headers table<string, string>|nil
---@field Body string|nil
---@field Timeout number|nil Seconds, 15 by default (1-120)
---@field MaxBytes integer|nil Largest accepted response, 4 MB by default

---@class Http
Http = {}
--- Sends a GET request. The callback runs on a later frame with the response.
---   Http.Get("https://example.com/news.json", function(r) if r.Ok then local news = Json.Decode(r.Body) end end)
---@param url string
---@param callback fun(response: HttpResponse)|nil
---@param headers table<string, string>|nil
---@return integer requestID 0 when refused (the callback still runs, with Error set)
function Http.Get(url, callback, headers) end
--- Sends a POST request with a body. The callback runs on a later frame with the response.
---   Http.Post(url, Json.Encode(score), onDone, { ["Content-Type"] = "application/json" })
---@param url string
---@param body string Json.Encode a table first to post JSON (and set a Content-Type header)
---@param callback fun(response: HttpResponse)|nil
---@param headers table<string, string>|nil
---@return integer requestID 0 when refused (the callback still runs, with Error set)
function Http.Post(url, body, callback, headers) end
--- Sends a request with every option (method, headers, body, timeout, size limit).
---@param options HttpOptions
---@param callback fun(response: HttpResponse)|nil
---@return integer requestID 0 when refused (the callback still runs, with Error set)
function Http.Request(options, callback) end
--- The request may still run, its callback never does.
---@param requestID integer
function Http.Cancel(requestID) end

--- JSON <-> Lua values: sequences 1..n are arrays, other tables objects with string keys, Math.Vec2/3/4 {"$vec3": [x, y, z]}.
---@class Json
Json = {}
--- Lua value -> JSON text. Returns nil and an error naming the bad field for values JSON cannot hold
--- (functions, entities and other userdata except vectors, boolean/table keys, cyclic tables).
---@param value any
---@param pretty boolean|nil Indented output
---@return string|nil text
---@return string|nil error
function Json.Encode(value, pretty) end
--- JSON text -> Lua value. Returns nil and an error for invalid JSON. Never raises an error, safe on server responses.
---@param text string
---@return any value
---@return string|nil error
function Json.Decode(text) end

--- Real-time multiplayer over UDP (ENet): one session per app, as a host (server) or a client. Messages are named and carry one Lua value
--- (nil, boolean, number, string, Math.Vec2/Vec3/Vec4/Quat and tables of those, 64 KB at most). Reliable messages arrive once and in order,
--- unreliable ones (positions, input) may be dropped and a newer one replaces an older one. Everything sent in a frame leaves together at its end.
--- A client sees the server as peer 0 (Network.SERVER), a server numbers its clients 1..N. Only builds of the same project and protocol connect.
--- Handlers are global: register them in a module (or in OnCreate) and Network.Off them when their entity goes. They are cleared when Play stops.
--- The session survives Scene.Load. On Android the app is suspended in the background, peers time out after 10 s: handle "timeout" and reconnect.
--- A LAN host found by Network.StartDiscovery.
---@class NetServerInfo
---@field Name string The name the host passed to Network.Advertise
---@field Address string IPv4, pass it to Network.Connect
---@field Port integer Game port, pass it to Network.Connect
---@field Players integer Connected clients
---@field MaxPlayers integer

--- Live session numbers, see Network.GetStats.
---@class NetStats
---@field Role string "none", "server", "client"
---@field Peers integer Connected peers
---@field PingMs number Client: to the server, server: average over the clients
---@field KBIn number KB/s received over the last second
---@field KBOut number KB/s sent over the last second

---@class Network
---@field DEFAULT_PORT integer 47777
---@field SERVER integer 0, the server's peer ID on a client
Network = {}
--- Starts hosting on a UDP port (Windows asks for firewall access the first time).
---@param port integer|nil Network.DEFAULT_PORT
---@param maxPeers integer|nil 8 on Android, 32 on desktop
---@return boolean ok
---@return string|nil error
function Network.Host(port, maxPeers) end
--- Starts connecting (closes any current session). Success arrives as OnConnected(0), failure as OnDisconnected(0, "failed"/"wrong_game"/"full").
---@param address string IPv4 ("192.168.1.20", "127.0.0.1") or a host name
---@param port integer|nil Network.DEFAULT_PORT
---@return boolean ok
---@return string|nil error
function Network.Connect(address, port) end
--- Client: leaves the server. Server: kicks the peer (it gets "kicked"). OnDisconnected runs for it right away.
---@param peer integer|nil
function Network.Disconnect(peer) end
--- Closes the session (and stops advertising) without callbacks.
function Network.Stop() end
--- What this app is in the current session.
---@return string "none" | "server" | "client"
function Network.GetRole() end
--- This app is hosting a session.
---@return boolean
function Network.IsServer() end
--- This app is connected or connecting to a server.
---@return boolean
function Network.IsClient() end
--- Client: accepted by the server. Server: hosting.
---@return boolean
function Network.IsConnected() end
--- Client: Connect was called and the server has not answered yet.
---@return boolean
function Network.IsConnecting() end
--- Number of connected peers (server: clients the server accepted).
---@return integer
function Network.GetPeerCount() end
--- IDs of the connected peers (server: its clients 1..N, client: { Network.SERVER }). A new table each call.
---@return integer[]
function Network.GetPeers() end
--- Round trip time in milliseconds.
---@param peer integer|nil Network.SERVER by default
---@return integer
function Network.GetPing(peer) end
--- Fills and returns `stats` (a new table without).
---@param stats table|nil
---@return NetStats
function Network.GetStats(stats) end

--- Calls `handler(peer, data)` for every `name` message. Several handlers per name are allowed.
---@param name string
---@param handler fun(peer: integer, data: any)
---@return integer handle For Network.Off
function Network.On(name, handler) end
--- Removes a handler registered with On, OnConnected or OnDisconnected.
---@param handle integer
function Network.Off(handle) end
--- Calls handler(peer) when a peer joins. Server: a client connected. Client: the server accepted us (peer = Network.SERVER).
---@param handler fun(peer: integer)
---@return integer handle For Network.Off
function Network.OnConnected(handler) end
--- Calls handler(peer, reason) when a peer leaves or a connection attempt fails.
---@param handler fun(peer: integer, reason: string) reason: "closed", "timeout", "kicked", "wrong_game", "full", "failed"
---@return integer handle For Network.Off
function Network.OnDisconnected(handler) end
--- Sends a named message to one peer (it leaves at the end of the frame).
---   Network.Send(peer, "Chat", { from = "Ana", text = "hi" })
---@param peer integer
---@param name string
---@param data any
---@param reliable boolean|nil true by default
---@return boolean ok
---@return string|nil error
function Network.Send(peer, name, data, reliable) end
--- Client: sends a named message to the server, same as Network.Send(Network.SERVER, ...).
---@param name string
---@param data any
---@param reliable boolean|nil true by default
---@return boolean ok
---@return string|nil error
function Network.SendToServer(name, data, reliable) end
--- Server: to every client (but exceptPeer). Client: to the server.
---@param name string
---@param data any
---@param reliable boolean|nil true by default
---@param exceptPeer integer|nil
---@return boolean ok
---@return string|nil error
function Network.Broadcast(name, data, reliable, exceptPeer) end

--- Host only: answers LAN discovery probes with this name, the game port and the player count.
---@param serverName string Up to 64 bytes
---@return boolean ok
---@return string|nil error
function Network.Advertise(serverName) end
--- Stops answering LAN discovery probes (the session keeps running).
function Network.StopAdvertising() end
--- Broadcasts a probe once a second on the local network until StopDiscovery.
---@return boolean ok
---@return string|nil error
function Network.StartDiscovery() end
--- Stops probing and forgets the discovered servers.
function Network.StopDiscovery() end
--- StartDiscovery is running.
---@return boolean
function Network.IsDiscovering() end
--- Hosts that answered in the last 3 seconds. A new table each call: read it when the list is shown, not every frame.
---@return NetServerInfo[]
function Network.GetDiscoveredServers() end

-- ==============================================================================
-- LOGGING
-- ==============================================================================
--- Writes to the Editor Console (and logcat on Android, the "SurgeEngine" tag), prefixed with "Lua:".
--- Each function takes one string: format first, e.g. Log.Info(string.format("Score %d", score)) or Log.Info("Hit " .. tostring(other)).
--- print(...) also works: it accepts any values, joins them with tabs and logs them as Info.
---@class Log
Log = {}

--- Logs a trace message (the most verbose level).
---@param message string
function Log.Trace(message) end

--- Logs an info message.
---@param message string
function Log.Info(message) end

--- Logs a debug message.
---@param message string
function Log.Debug(message) end

--- Logs a warning message (yellow in the Console).
---@param message string
function Log.Warn(message) end

--- Logs an error message (red in the Console). Does not stop the script: use error() for that.
---@param message string
function Log.Error(message) end

--- Logs a fatal error message. Only logs: the game keeps running.
---@param message string
function Log.Fatal(message) end

-- ==============================================================================
-- INPUT
-- ==============================================================================
--- Keyboard, mouse, touch and gamepads. "Is...Pressed" = held down this frame, "Was...Pressed/Released" = changed this frame.
--- Read input in OnUpdate: OnFixedUpdate can run zero or several times a frame, so a Was... edge can be missed or seen twice there.
---@class Input
Input = {}

--- True while the key is held down.
---   if Input.IsKeyPressed(Key.W) then ... end
---@param key number Key
---@return boolean
function Input.IsKeyPressed(key) end

--- True while the mouse button is held down (the primary touch also holds Mouse.ButtonLeft).
---@param button number Mouse
---@return boolean
function Input.IsMouseButtonPressed(button) end

--- Cursor position in window pixels, (0, 0) = top left. On a touch screen: the primary touch.
---@return Vec2
function Input.GetMousePosition() end

--- Cursor X in window pixels (no Vec2 allocated).
---@return number
function Input.GetMouseX() end

--- Cursor Y in window pixels, from the top (no Vec2 allocated).
---@return number
function Input.GetMouseY() end

--- Sets the cursor mode: CursorMode.Locked hides the cursor and keeps it inside the window, CursorMode.Normal releases it.
---@param cursorMode number CursorMode
function Input.SetCursorMode(cursorMode) end

--- Moves the OS cursor (window client pixels, the same space as GetMousePosition). No-op without a cursor (Android).
--- Mouse look: with the cursor locked, read the offset from a point every frame and move the cursor back to it.
---@param x number
---@param y number
function Input.SetMousePosition(x, y) end

--- True only in the frame the key went down (jump, open a menu).
---@param key number Key
---@return boolean
function Input.WasKeyPressed(key) end
--- True only in the frame the key went up.
---@param key number Key
---@return boolean
function Input.WasKeyReleased(key) end

--- True only in the frame the mouse button went down (the primary touch also drives Mouse.ButtonLeft).
---@param button number Mouse
---@return boolean
function Input.WasMouseButtonPressed(button) end
--- True only in the frame the mouse button went up.
---@param button number Mouse
---@return boolean
function Input.WasMouseButtonReleased(button) end

--- Mouse wheel notches scrolled this frame (+ = away from the user).
---@return number
function Input.GetMouseScrollDelta() end

-- Touch -----------------------------------------------------------------------
-- Positions are window pixels (same space as Input.GetMousePosition), convert them with
-- UICanvasComponent:ScreenToCanvas() to place UI. On desktop the left mouse button is a touch
-- (IsMouse = true) unless Input.SetMouseTouchEmulation(false).

--- Number of touches this frame (including the ones that ENDED/CANCELED this frame).
---@return number
function Input.GetTouchCount() end

--- Touch by 1-based index (1 .. Input.GetTouchCount()), nil if out of range. Returns a copy.
---@param index number
---@return Touch|nil
function Input.GetTouch(index) end

--- Touch by its ID (stable while the finger is down), nil if there is none this frame.
---@param id number
---@return Touch|nil
function Input.GetTouchByID(id) end

--- All touches of this frame as an array.
---@return Touch[]
function Input.GetTouches() end

--- The device has a touch screen.
---@return boolean
function Input.IsTouchSupported() end

--- Left mouse button acts as a touch (default true), so touch controls can be tested on desktop.
---@param enabled boolean
function Input.SetMouseTouchEmulation(enabled) end
--- Whether the left mouse button acts as a touch.
---@return boolean
function Input.IsMouseTouchEmulationEnabled() end

-- Gamepads (XInput on Windows, USB/Bluetooth controllers on Android) ---------------
-- index is 1-based (1 .. Input.MaxGamepads). Sticks: -1..1, +X right, +Y down. Triggers: 0..1.

--- Number of gamepad slots (gamepad indices are 1 .. Input.MaxGamepads).
---@type number
Input.MaxGamepads = 4

--- Whether a gamepad is connected in this slot. A disconnected slot reads as released buttons and centered axes.
---@param index number 1-based
---@return boolean
function Input.IsGamepadConnected(index) end
--- True while the gamepad button is held down.
---@param index number 1-based
---@param button number GamepadButton
---@return boolean
function Input.IsGamepadButtonPressed(index, button) end
--- True only in the frame the gamepad button went down.
---@param index number 1-based
---@param button number GamepadButton
---@return boolean
function Input.WasGamepadButtonPressed(index, button) end
--- True only in the frame the gamepad button went up.
---@param index number 1-based
---@param button number GamepadButton
---@return boolean
function Input.WasGamepadButtonReleased(index, button) end
--- Stick (-1..1, +Y down) or trigger (0..1) value, dead zones applied.
---   local moveX = Input.GetGamepadAxis(1, GamepadAxis.LeftX)
---@param index number 1-based
---@param axis number GamepadAxis
---@return number
function Input.GetGamepadAxis(index, axis) end

--- Android back button: always reported as Key.Escape. true (default) = it also closes the app,
--- false = the game handles it (e.g. pause / go back a screen).
---@param exits boolean
function Input.SetBackButtonExitsApp(exits) end
--- Whether the Android back button closes the app, see SetBackButtonExitsApp.
---@return boolean
function Input.DoesBackButtonExitApp() end

--- One finger (or the emulating mouse) in a frame. A copy: read it again next frame, it does not update.
---@class Touch
---@field ID number Stable while the contact lasts (smallest free index: 0, 1, 2...)
---@field Phase number TouchPhase
---@field Position Vec2 Window pixels
---@field StartPosition Vec2 Where the finger landed (swipe distance = Position - StartPosition)
---@field Delta Vec2 Movement since the previous frame
---@field X number Position.x without allocating a Vec2
---@field Y number Position.y without allocating a Vec2
---@field Pressure number As the device reports it (usually 0..1, some phones go above 1), 1 for the mouse
---@field Duration number Seconds since the touch began
---@field IsMouse boolean Emulated by the left mouse button
local Touch = {}

--- BEGAN in the first frame, ENDED/CANCELED in the last one (a tap shorter than a frame still gets both).
TouchPhase = {
    BEGAN = 0,
    MOVED = 1,
    STATIONARY = 2,
    ENDED = 3,
    CANCELED = 4
}

--- Xbox layout names (A = bottom face button). Android controllers map to the same positions.
GamepadButton = {
    A = 0, B = 1, X = 2, Y = 3,
    LeftShoulder = 4, RightShoulder = 5,
    Back = 6, Start = 7, Guide = 8,
    LeftThumb = 9, RightThumb = 10,
    DPadUp = 11, DPadDown = 12, DPadLeft = 13, DPadRight = 14
}

--- Sticks -1..1 (+X right, +Y down), triggers 0..1.
GamepadAxis = {
    LeftX = 0, LeftY = 1,
    RightX = 2, RightY = 3,
    LeftTrigger = 4, RightTrigger = 5
}

-- ==============================================================================
-- ENUMS & CODES
-- ==============================================================================
--- Keyboard keys for Input.IsKeyPressed & co. Android hardware keys use the same codes, the back button is Key.Escape.
Key = {
    Space = 32, Comma = 188, Minus = 189, Period = 190,
    D0 = 48, D1 = 49, D2 = 50, D3 = 51, D4 = 52, D5 = 53, D6 = 54, D7 = 55, D8 = 56, D9 = 57,
    Semicolon = 186,
    A = 65, B = 66, C = 67, D = 68, E = 69, F = 70, G = 71, H = 72, I = 73, J = 74, K = 75, L = 76, M = 77, N = 78, O = 79, P = 80, Q = 81, R = 82, S = 83, T = 84, U = 85, V = 86, W = 87, X = 88, Y = 89, Z = 90,
    LeftBracket = 219, BackSlash = 220, RightBracket = 221, GraveAccent = 222,
    Backspace = 8, Enter = 13, Tab = 9, Pause = 19, NumLock = 144, ScrollLock = 145, CapsLock = 20, Escape = 27,
    PageUp = 33, PageDown = 34, End = 35, Home = 36, Left = 37, Up = 38, Right = 39, Down = 40,
    PrintScreen = 44, Insert = 45, Delete = 46,
    F1 = 112, F2 = 113, F3 = 114, F4 = 115, F5 = 116, F6 = 117, F7 = 118, F8 = 119, F9 = 120, F10 = 121, F11 = 122, F12 = 123, F13 = 124, F14 = 125, F15 = 126, F16 = 127, F17 = 128, F18 = 129, F19 = 130, F20 = 131, F21 = 132, F22 = 133, F23 = 134, F24 = 135,
    KP0 = 96, KP1 = 97, KP2 = 98, KP3 = 99, KP4 = 100, KP5 = 101, KP6 = 102, KP7 = 103, KP8 = 104, KP9 = 105,
    KPMultiply = 106, KPAdd = 107, KPEqual = 108, KPSubtract = 109, KPDecimal = 110, KPDivide = 111,
    LeftShift = 160, RightShift = 161, LeftControl = 162, RightControl = 163, LeftAlt = 164, RightAlt = 165
}

--- For Input.SetCursorMode.
CursorMode = {
    Normal = 0, -- Visible, moves freely
    Locked = 1  -- Hidden and kept inside the window (mouse look)
}

--- Mouse buttons for Input.IsMouseButtonPressed & co.
Mouse = {
    ButtonLeft = 1,
    ButtonRight = 2,
    ButtonMiddle = 4
}

--- RigidbodyComponent.Type.
RigidbodyType = {
    STATIC = 0,   -- Never moves (ground, walls)
    DYNAMIC = 1,  -- Moved by forces, gravity and collisions
    KINEMATIC = 2 -- Moved by its velocity or MovePosition/MoveRotation, pushes dynamic bodies but is not pushed back
}

--- Joint:GetType() values.
JointType = {
    FIXED = 0,    -- Welds the two bodies together
    HINGE = 1,    -- Turns around Axis through Anchor (doors, wheels)
    DISTANCE = 2, -- Keeps the two anchors between a min and max length (ropes, springs)
    POINT = 3,    -- Ball and socket at Anchor (ragdoll shoulders, chains)
    SLIDER = 4    -- Slides along Axis (elevators, pistons)
}

--- Joint:SetMotor modes.
JointMotorMode = {
    OFF = 0,
    VELOCITY = 1, -- Drives toward a speed (deg/s or m/s)
    POSITION = 2  -- Drives toward an angle/position (degrees or meters)
}

--- What holds a cloth (ClothComponent.PinMode). The edges are the mesh's own: left is -X, top is +Y (or -Z for a plane lying on the ground).
ClothPinMode = {
    TOP_EDGE = 0,
    BOTTOM_EDGE = 1,
    LEFT_EDGE = 2,
    RIGHT_EDGE = 3,
    VERTEX_COLOR = 4, -- Red of the mesh's vertex colors: 0 = pinned, 1 = free
    NONE = 5          -- Falls freely
}

--- CharacterControllerComponent:GetGroundState() values.
CharacterGroundState = {
    GROUNDED = 0, -- Standing on walkable ground: Jump works
    STEEP = 1,    -- On ground steeper than MaxSlopeAngle: slides down
    AIR = 2       -- Not supported
}

--- LightComponent.Type.
LightType = {
    DIRECTIONAL = 0, -- Sun-like: parallel rays set by the entity's rotation (or the sun with FollowSun), casts the cascaded shadows
    POINT = 1,       -- Shines in every direction from the entity's position, up to Radius
    SPOT = 2         -- A cone along the entity's +Z from its position, up to Radius (InnerAngle/OuterAngle)
}

--- The two profiles of a RendererSettingsComponent (Windows renders DESKTOP, Android MOBILE).
RenderProfile = {
    DESKTOP = 0,
    MOBILE = 1
}

--- ShadowSettings:ApplyQualityPreset values.
ShadowQuality = {
    LOW = 0,
    MEDIUM = 1,
    HIGH = 2,
    ULTRA = 3
}

--- AmbientOcclusionSettings:ApplyQualityPreset values.
AOQuality = {
    LOW = 0,
    MEDIUM = 1,
    HIGH = 2,
    ULTRA = 3
}

--- BloomSettings:ApplyQualityPreset values.
BloomQuality = {
    LOW = 0,
    MEDIUM = 1,
    HIGH = 2,
    ULTRA = 3
}

--- Renderer.SetGIQuality values: the device's real-time GI budget (probe spacing, rays per probe, probes refreshed per frame).
GIQuality = {
    OFF = 0,    -- No probes: the sky light alone (integrated GPUs, phones)
    LOW = 1,    -- 2 m probes, 96 rays (GTX 1650 / RX 550 class)
    MEDIUM = 2, -- 1.5 m probes, 128 rays
    HIGH = 3,   -- 1 m probes, 192 rays
    ULTRA = 4   -- 0.75 m probes, 256 rays
}

--- RenderSettings.Shading values. Full PBR exists only on desktop: the Mobile profile and Android always render MOBILE.
ShadingModel = {
    MOBILE = 0,
    FULL_PBR = 1
}

--- AntiAliasingSettings.Mode values (SMAA renders on desktop only).
AntiAliasingMode = {
    OFF = 0,
    SMAA = 1
}

--- Material.Surface values: how light gets through it.
SurfaceType = {
    SOLID = 0,
    CUTOUT = 1,     -- Holes where the opacity is below AlphaCutoff: leaves, hair, fences
    TRANSLUCENT = 2 -- See-through, blended by Opacity: glass, water, ghosts
}

--- PostProcessSettings.Tonemapper values (Full PBR only, the Mobile shading model always uses ACES).
Tonemapper = {
    ACES = 0,
    PBR_NEUTRAL = 1,
    AGX = 2
}

--- Horizontal text alignment (TextComponent.Alignment, UIText.TextAlignment).
TextAlignment = {
    LEFT = 0,
    CENTER = 1,
    RIGHT = 2
}

--- Vertical text alignment (TextComponent.VerticalAlignment, UIText.TextVAlignment).
TextVerticalAlignment = {
    TOP = 0,
    CENTER = 1,
    BOTTOM = 2
}

--- How a spatialized AudioSourceComponent fades between MinDistance and MaxDistance.
AttenuationModel = {
    NONE = 0,                -- Same volume at any distance
    INVERSE_DISTANCE = 1,    -- Realistic: fast drop close by, long tail
    LINEAR_DISTANCE = 2,     -- Straight fade to silence at MaxDistance
    EXPONENTIAL_DISTANCE = 3
}

--- What a particle system does while it is outside the camera (it is never drawn then).
ParticleCullingMode = {
    ALWAYS_SIMULATE = 0,
    PAUSE_OFFSCREEN = 1,   -- Looping effects freeze, one-shots keep running so they finish
    PAUSE_AND_CATCH_UP = 2 -- Like PAUSE_OFFSCREEN, then simulates the missed time (up to 1 s) when visible again
}

-- ==============================================================================
-- MATH (VECTORS, QUATERNIONS & MATRICES)
-- ==============================================================================
-- Vectors are userdata: every operator and every method returning a vector allocates a new one (GC).
-- In hot loops prefer plain numbers, v:Unpack() and v:Set(...) on a reused vector. No method mutates except Set.

---@class Vec2
---@field x number
---@field y number
---@operator add(Vec2): Vec2
---@operator sub(Vec2): Vec2
---@operator mul(number|Vec2): Vec2
---@operator div(number|Vec2): Vec2
---@operator unm: Vec2
local Vec2 = {}
--- Overwrites the components in place (no allocation). Operators and the other methods return a new vector (garbage the
--- GC has to collect): in per frame code reuse vectors through Set, SetFrom and the *InPlace methods.
---@param x number
---@param y number
function Vec2:Set(x, y) end
--- The components as plain numbers: local x, y = v:Unpack()
---@return number x, number y
function Vec2:Unpack() end
--- A new vector with the same components. Assignment (b = a) shares one vector, use Clone before calling Set on a copy.
---@return Vec2
function Vec2:Clone() end
--- Copies `other` into this vector and returns it (no allocation). Unlike `b = a`, the two stay separate vectors.
---@param other Vec2
---@return Vec2
function Vec2:SetFrom(other) end
--- this = this + other, returns this (no allocation): the in place methods chain, v:AddInPlace(a):MulInPlace(2)
---@param other Vec2
---@return Vec2
function Vec2:AddInPlace(other) end
--- this = this - other, returns this (no allocation).
---@param other Vec2
---@return Vec2
function Vec2:SubInPlace(other) end
--- this = this * other (a number scales, a vector multiplies per component), returns this (no allocation).
---@param other number|Vec2
---@return Vec2
function Vec2:MulInPlace(other) end
--- this = this + other * scale, returns this (no allocation): pos:AddScaledInPlace(velocity, dt) instead of pos + velocity * dt.
---@param other Vec2
---@param scale number
---@return Vec2
function Vec2:AddScaledInPlace(other, scale) end
--- this = Lerp(this, target, t), returns this (no allocation).
---@param target Vec2
---@param t number
---@return Vec2
function Vec2:LerpInPlace(target, t) end
--- Normalizes this vector (zero stays zero), returns this (no allocation).
---@return Vec2
function Vec2:NormalizeInPlace() end
--- Length (magnitude).
---@return number
function Vec2:Length() end
--- Squared length, cheaper than Length: compare it with a squared distance.
---@return number
function Vec2:LengthSquared() end
--- Unit length copy, zero vector stays zero
---@return Vec2
function Vec2:Normalize() end
--- Dot product: > 0 when both point the same way, 0 when perpendicular.
---@param other Vec2
---@return number
function Vec2:Dot(other) end
--- 2D cross product (z of the 3D cross)
---@param other Vec2
---@return number
function Vec2:Cross(other) end
--- Distance between the two points.
---@param other Vec2
---@return number
function Vec2:Distance(other) end
--- Squared distance, cheaper than Distance for range checks: a:DistanceSquared(b) < r * r
---@param other Vec2
---@return number
function Vec2:DistanceSquared(other) end
--- Unsigned angle in radians [0, pi]
---@param other Vec2
---@return number
function Vec2:Angle(other) end
--- Signed angle in radians [-pi, pi], positive counter-clockwise
---@param other Vec2
---@return number
function Vec2:SignedAngle(other) end
--- Rotated counter-clockwise by an angle in radians.
---@param angleRad number
---@return Vec2
function Vec2:Rotate(angleRad) end
--- Rotated 90 degrees counter-clockwise (-y, x)
---@return Vec2
function Vec2:Perpendicular() end
--- Linear interpolation to target (t = 0: self, 1: target, unclamped).
---@param target Vec2
---@param t number
---@return Vec2
function Vec2:Lerp(target, t) end
--- Moves towards target by at most maxDistance, never overshoots: pos = pos:MoveTowards(goal, speed * dt)
---@param target Vec2
---@param maxDistance number
---@return Vec2
function Vec2:MoveTowards(target, maxDistance) end
--- Same direction, length capped at maxLength.
---@param maxLength number
---@return Vec2
function Vec2:ClampLength(maxLength) end
--- The part of self along onto (zero when onto is zero).
---@param onto Vec2
---@return Vec2
function Vec2:Project(onto) end
--- Bounces self (a direction) off a surface with normal n (n must be normalized).
---@param n Vec2
---@return Vec2
function Vec2:Reflect(n) end
--- Refracts self (normalized direction) through a surface with normal n, eta = ratio of refraction indices. Zero on total internal reflection.
---@param n Vec2
---@param eta number
---@return Vec2
function Vec2:Refract(n, eta) end
--- Per component minimum.
---@param other Vec2
---@return Vec2
function Vec2:Min(other) end
--- Per component maximum.
---@param other Vec2
---@return Vec2
function Vec2:Max(other) end
--- Per component clamp between min and max.
---@param min Vec2
---@param max Vec2
---@return Vec2
function Vec2:Clamp(min, max) end
--- Per component absolute value.
---@return Vec2
function Vec2:Abs() end
--- Per component floor.
---@return Vec2
function Vec2:Floor() end
--- Per component ceil.
---@return Vec2
function Vec2:Ceil() end
--- Per component round (halves away from zero).
---@return Vec2
function Vec2:Round() end
--- Per component |a - b| <= epsilon (default 1e-6)
---@param other Vec2
---@param epsilon number|nil
---@return boolean
function Vec2:Approximately(other, epsilon) end

---@class Vec3
---@field x number
---@field y number
---@field z number
---@operator add(Vec3): Vec3
---@operator sub(Vec3): Vec3
---@operator mul(number|Vec3): Vec3
---@operator div(number|Vec3): Vec3
---@operator unm: Vec3
local Vec3 = {}
--- Overwrites the components in place (no allocation). Operators and the other methods return a new vector (garbage the
--- GC has to collect): in per frame code reuse vectors through Set, SetFrom and the *InPlace methods.
---@param x number
---@param y number
---@param z number
function Vec3:Set(x, y, z) end
--- The components as plain numbers: local x, y, z = v:Unpack()
---@return number x, number y, number z
function Vec3:Unpack() end
--- A new vector with the same components. Assignment (b = a) shares one vector, use Clone before calling Set on a copy.
---@return Vec3
function Vec3:Clone() end
--- Copies `other` into this vector and returns it (no allocation). Unlike `b = a`, the two stay separate vectors.
---@param other Vec3
---@return Vec3
function Vec3:SetFrom(other) end
--- this = this + other, returns this (no allocation): the in place methods chain, v:AddInPlace(a):MulInPlace(2)
---@param other Vec3
---@return Vec3
function Vec3:AddInPlace(other) end
--- this = this - other, returns this (no allocation).
---@param other Vec3
---@return Vec3
function Vec3:SubInPlace(other) end
--- this = this * other (a number scales, a vector multiplies per component), returns this (no allocation).
---@param other number|Vec3
---@return Vec3
function Vec3:MulInPlace(other) end
--- this = this + other * scale, returns this (no allocation): pos:AddScaledInPlace(velocity, dt) instead of pos + velocity * dt.
---@param other Vec3
---@param scale number
---@return Vec3
function Vec3:AddScaledInPlace(other, scale) end
--- this = Lerp(this, target, t), returns this (no allocation).
---@param target Vec3
---@param t number
---@return Vec3
function Vec3:LerpInPlace(target, t) end
--- Normalizes this vector (zero stays zero), returns this (no allocation).
---@return Vec3
function Vec3:NormalizeInPlace() end
--- A Vec2 of x and y.
---@return Vec2
function Vec3:XY() end
--- Length (magnitude).
---@return number
function Vec3:Length() end
--- Squared length, cheaper than Length: compare it with a squared distance.
---@return number
function Vec3:LengthSquared() end
--- Unit length copy, zero vector stays zero
---@return Vec3
function Vec3:Normalize() end
--- Dot product: > 0 when both point the same way, 0 when perpendicular.
---@param other Vec3
---@return number
function Vec3:Dot(other) end
--- Cross product: perpendicular to both (right-handed).
---@param other Vec3
---@return Vec3
function Vec3:Cross(other) end
--- Distance between the two points.
---@param other Vec3
---@return number
function Vec3:Distance(other) end
--- Squared distance, cheaper than Distance for range checks: a:DistanceSquared(b) < r * r
---@param other Vec3
---@return number
function Vec3:DistanceSquared(other) end
--- Unsigned angle in radians [0, pi]
---@param other Vec3
---@return number
function Vec3:Angle(other) end
--- Angle in radians, negative when the rotation from self to other goes clockwise around axis
---@param other Vec3
---@param axis Vec3
---@return number
function Vec3:SignedAngle(other, axis) end
--- Linear interpolation to target (t = 0: self, 1: target, unclamped).
---@param target Vec3
---@param t number
---@return Vec3
function Vec3:Lerp(target, t) end
--- Moves towards target by at most maxDistance, never overshoots: pos = pos:MoveTowards(goal, speed * dt)
---@param target Vec3
---@param maxDistance number
---@return Vec3
function Vec3:MoveTowards(target, maxDistance) end
--- Same direction, length capped at maxLength.
---@param maxLength number
---@return Vec3
function Vec3:ClampLength(maxLength) end
--- The part of self along onto (zero when onto is zero).
---@param onto Vec3
---@return Vec3
function Vec3:Project(onto) end
--- Self with the part along normal removed: slides a movement along a surface.
---@param normal Vec3
---@return Vec3
function Vec3:ProjectOnPlane(normal) end
--- Bounces self (a direction) off a surface with normal n (n must be normalized).
---@param n Vec3
---@return Vec3
function Vec3:Reflect(n) end
--- Refracts self (normalized direction) through a surface with normal n, eta = ratio of refraction indices. Zero on total internal reflection.
---@param n Vec3
---@param eta number
---@return Vec3
function Vec3:Refract(n, eta) end
--- Per component minimum.
---@param other Vec3
---@return Vec3
function Vec3:Min(other) end
--- Per component maximum.
---@param other Vec3
---@return Vec3
function Vec3:Max(other) end
--- Per component clamp between min and max.
---@param min Vec3
---@param max Vec3
---@return Vec3
function Vec3:Clamp(min, max) end
--- Per component absolute value.
---@return Vec3
function Vec3:Abs() end
--- Per component floor.
---@return Vec3
function Vec3:Floor() end
--- Per component ceil.
---@return Vec3
function Vec3:Ceil() end
--- Per component round (halves away from zero).
---@return Vec3
function Vec3:Round() end
--- Per component |a - b| <= epsilon (default 1e-6)
---@param other Vec3
---@param epsilon number|nil
---@return boolean
function Vec3:Approximately(other, epsilon) end

--- Also used for colors (x, y, z, w = r, g, b, a)
---@class Vec4
---@field x number
---@field y number
---@field z number
---@field w number
---@operator add(Vec4): Vec4
---@operator sub(Vec4): Vec4
---@operator mul(number|Vec4): Vec4
---@operator div(number|Vec4): Vec4
---@operator unm: Vec4
local Vec4 = {}
--- Overwrites the components in place (no allocation). Operators and the other methods return a new vector (garbage the
--- GC has to collect): in per frame code reuse vectors through Set, SetFrom and the *InPlace methods.
---@param x number
---@param y number
---@param z number
---@param w number
function Vec4:Set(x, y, z, w) end
--- The components as plain numbers: local r, g, b, a = color:Unpack()
---@return number x, number y, number z, number w
function Vec4:Unpack() end
--- A new vector with the same components. Assignment (b = a) shares one vector, use Clone before calling Set on a copy.
---@return Vec4
function Vec4:Clone() end
--- Copies `other` into this vector and returns it (no allocation). Unlike `b = a`, the two stay separate vectors.
---@param other Vec4
---@return Vec4
function Vec4:SetFrom(other) end
--- this = this + other, returns this (no allocation): the in place methods chain, v:AddInPlace(a):MulInPlace(2)
---@param other Vec4
---@return Vec4
function Vec4:AddInPlace(other) end
--- this = this - other, returns this (no allocation).
---@param other Vec4
---@return Vec4
function Vec4:SubInPlace(other) end
--- this = this * other (a number scales, a vector multiplies per component), returns this (no allocation).
---@param other number|Vec4
---@return Vec4
function Vec4:MulInPlace(other) end
--- this = this + other * scale, returns this (no allocation): pos:AddScaledInPlace(velocity, dt) instead of pos + velocity * dt.
---@param other Vec4
---@param scale number
---@return Vec4
function Vec4:AddScaledInPlace(other, scale) end
--- this = Lerp(this, target, t), returns this (no allocation).
---@param target Vec4
---@param t number
---@return Vec4
function Vec4:LerpInPlace(target, t) end
--- Normalizes this vector (zero stays zero), returns this (no allocation).
---@return Vec4
function Vec4:NormalizeInPlace() end
--- A Vec2 of x and y.
---@return Vec2
function Vec4:XY() end
--- A Vec3 of x, y and z (a color without alpha).
---@return Vec3
function Vec4:XYZ() end
--- Length (magnitude).
---@return number
function Vec4:Length() end
--- Squared length, cheaper than Length.
---@return number
function Vec4:LengthSquared() end
--- Unit length copy, zero vector stays zero
---@return Vec4
function Vec4:Normalize() end
--- Dot product.
---@param other Vec4
---@return number
function Vec4:Dot(other) end
--- Distance between the two points.
---@param other Vec4
---@return number
function Vec4:Distance(other) end
--- Squared distance, cheaper than Distance.
---@param other Vec4
---@return number
function Vec4:DistanceSquared(other) end
--- Unsigned angle in radians [0, pi]
---@param other Vec4
---@return number
function Vec4:Angle(other) end
--- Linear interpolation to target (t = 0: self, 1: target, unclamped). Blends colors.
---@param target Vec4
---@param t number
---@return Vec4
function Vec4:Lerp(target, t) end
--- Moves towards target by at most maxDistance, never overshoots.
---@param target Vec4
---@param maxDistance number
---@return Vec4
function Vec4:MoveTowards(target, maxDistance) end
--- Same direction, length capped at maxLength.
---@param maxLength number
---@return Vec4
function Vec4:ClampLength(maxLength) end
--- The part of self along onto (zero when onto is zero).
---@param onto Vec4
---@return Vec4
function Vec4:Project(onto) end
--- Reflects self off a surface with normal n (n must be normalized).
---@param n Vec4
---@return Vec4
function Vec4:Reflect(n) end
--- Refracts self through a surface with normal n, eta = ratio of refraction indices.
---@param n Vec4
---@param eta number
---@return Vec4
function Vec4:Refract(n, eta) end
--- Per component minimum.
---@param other Vec4
---@return Vec4
function Vec4:Min(other) end
--- Per component maximum.
---@param other Vec4
---@return Vec4
function Vec4:Max(other) end
--- Per component clamp between min and max.
---@param min Vec4
---@param max Vec4
---@return Vec4
function Vec4:Clamp(min, max) end
--- Per component absolute value.
---@return Vec4
function Vec4:Abs() end
--- Per component floor.
---@return Vec4
function Vec4:Floor() end
--- Per component ceil.
---@return Vec4
function Vec4:Ceil() end
--- Per component round (halves away from zero).
---@return Vec4
function Vec4:Round() end
--- Per component |a - b| <= epsilon (default 1e-6)
---@param other Vec4
---@param epsilon number|nil
---@return boolean
function Vec4:Approximately(other, epsilon) end

--- A rotation. Combine with a * b (b first, then a), rotate a vector with q * v.
--- Transforms store Euler angles in degrees: Math.Quat.FromEuler(Math.Vec3.new(x, y, z) * Math.Deg2Rad) converts.
---@class Quat
---@field x number
---@field y number
---@field z number
---@field w number
---@operator mul(Quat): Quat
---@operator mul(Vec3): Vec3
local Quat = {}
--- Overwrites the components in place (raw quaternion components, not angles).
---@param x number
---@param y number
---@param z number
---@param w number
function Quat:Set(x, y, z, w) end
--- The components as plain numbers.
---@return number x, number y, number z, number w
function Quat:Unpack() end
--- A new quaternion with the same components.
---@return Quat
function Quat:Clone() end
--- Euler angles in radians (x = pitch, y = yaw, z = roll). Multiply by Math.Rad2Deg for a TransformC.Rotation.
---@return Vec3
function Quat:Euler() end
--- The rotation as an angle (radians) around an axis.
---@return number angleRad, Vec3 axis
function Quat:ToAngleAxis() end
--- The rotation matrix.
---@return Mat4
function Quat:ToMat4() end
--- Unit length copy. Re-normalize after many multiplications to stop drift.
---@return Quat
function Quat:Normalize() end
--- The opposite rotation.
---@return Quat
function Quat:Inverse() end
--- Conjugate (the inverse for a unit quaternion, cheaper).
---@return Quat
function Quat:Conjugate() end
--- Dot product of the components (1 or -1 = same rotation).
---@param other Quat
---@return number
function Quat:Dot(other) end
--- Angle in radians between the two rotations
---@param other Quat
---@return number
function Quat:Angle(other) end
--- Spherical interpolation to b (constant angular speed, t = 0: self, 1: b).
---@param b Quat
---@param t number
---@return Quat
function Quat:Slerp(b, t) end
--- Normalized linear interpolation (cheaper than Slerp, shortest path)
---@param b Quat
---@param t number
---@return Quat
function Quat:Lerp(b, t) end
--- Turns towards target by at most maxAngleRad, never overshoots: rot = rot:RotateTowards(goal, turnSpeed * dt)
---@param target Quat
---@param maxAngleRad number
---@return Quat
function Quat:RotateTowards(target, maxAngleRad) end
--- Same as q * v
---@param v Vec3
---@return Vec3
function Quat:Rotate(v) end
--- Rotated -Z (the engine's forward)
---@return Vec3
function Quat:Forward() end
--- Rotated +X.
---@return Vec3
function Quat:Right() end
--- Rotated +Y.
---@return Vec3
function Quat:Up() end

--- Column major like GLSL: Get(column, row), indices 0-3, translation is column 3.
--- a * b applies b first. Methods return new matrices (only Set/SetColumn mutate).
---@class Mat4
---@operator mul(Mat4): Mat4
---@operator mul(Vec4): Vec4
local Mat4 = {}
--- One element, nil when out of range
---@param column integer 0-3
---@param row integer 0-3
---@return number|nil
function Mat4:Get(column, row) end
--- Writes one element in place, ignored when out of range
---@param column integer 0-3
---@param row integer 0-3
---@param value number
function Mat4:Set(column, row, value) end
--- One column (column 3 holds the translation), nil when out of range.
---@param column integer 0-3
---@return Vec4|nil
function Mat4:GetColumn(column) end
--- Writes one column in place, ignored when out of range.
---@param column integer 0-3
---@param value Vec4
function Mat4:SetColumn(column, value) end
--- self * translation(v): the translation applies before self.
---@param v Vec3
---@return Mat4
function Mat4:Translate(v) end
--- self * rotation(angleRad around axis): the rotation applies before self.
---@param angleRad number
---@param axis Vec3 Must be normalized
---@return Mat4
function Mat4:Rotate(angleRad, axis) end
--- self * scale(v): the scale applies before self.
---@param v Vec3
---@return Mat4
function Mat4:Scale(v) end
--- The inverse matrix (world -> local for a transform).
---@return Mat4
function Mat4:Inverse() end
--- Rows and columns swapped.
---@return Mat4
function Mat4:Transpose() end
--- Determinant (0 = not invertible, negative = mirrored).
---@return number
function Mat4:Determinant() end
--- A new matrix with the same elements.
---@return Mat4
function Mat4:Clone() end
--- Position (w = 1, divided by w for projections)
---@param p Vec3
---@return Vec3
function Mat4:TransformPoint(p) end
--- Direction (w = 0, translation ignored)
---@param d Vec3
---@return Vec3
function Mat4:TransformDirection(d) end
--- Splits a transform matrix into position, rotation and scale.
---@return Vec3 position, Quat rotation, Vec3 scale
function Mat4:Decompose() end

-- ==============================================================================
-- MATH (FUNCTIONS)
-- ==============================================================================
-- Scalar functions are plain C functions on doubles, exactly as fast as Lua's own math library (which stays available).
-- Floor/Ceil/Round/Trunc/Min/Max/Clamp return integers for integer input like math.floor/math.min.
-- Calling through a local (local sin = Math.Sin) skips two table lookups per call.

---@class Math
Math = {
    Pi = 3.141592653589793,
    Tau = 6.283185307179586,
    Epsilon = 1.1920929e-07, -- float epsilon
    Infinity = math.huge,
    Deg2Rad = 0.017453292519943295,
    Rad2Deg = 57.29577951308232,
    MaxInteger = math.maxinteger,
    MinInteger = math.mininteger,
    Vec2 = {},
    Vec3 = {},
    Vec4 = {},
    Quat = {},
    Mat4 = {},
    Easing = {}
}

--- Creates a Vec2: no args = (0, 0), one number = both components.
---@overload fun(): Vec2
---@overload fun(scalar: number): Vec2
---@param x number
---@param y number
---@return Vec2
function Math.Vec2.new(x, y) end

--- Creates a Vec3: no args = (0, 0, 0), one number = every component, or a Vec2 + z.
---   local up = Math.Vec3.new(0, 1, 0)
---@overload fun(): Vec3
---@overload fun(scalar: number): Vec3
---@overload fun(xy: Vec2, z: number): Vec3
---@param x number
---@param y number
---@param z number
---@return Vec3
function Math.Vec3.new(x, y, z) end

--- Creates a Vec4: no args = (0, 0, 0, 0), one number = every component, or a Vec3 + w. Colors: Math.Vec4.new(r, g, b, a).
---@overload fun(): Vec4
---@overload fun(scalar: number): Vec4
---@overload fun(xyz: Vec3, w: number): Vec4
---@param x number
---@param y number
---@param z number
---@param w number
---@return Vec4
function Math.Vec4.new(x, y, z, w) end

--- Constructs a matrix. No args for a zero matrix, or a single number for
--- a diagonal matrix (e.g. Math.Mat4.new(1.0) for identity).
---@overload fun(): Mat4
---@overload fun(diagonal: number): Mat4
function Math.Mat4.new() end

--- Returns the identity matrix.
---@return Mat4
function Math.Mat4.Identity() end

--- Translation * Rotation * Scale
---@param position Vec3
---@param rotation Quat
---@param scale Vec3
---@return Mat4
function Math.Mat4.TRS(position, rotation, scale) end

--- Perspective projection matrix.
---@param fovYRad number Vertical field of view in radians
---@param aspect number Width / height
---@param near number
---@param far number
---@return Mat4
function Math.Mat4.Perspective(fovYRad, aspect, near, far) end

--- Orthographic projection matrix.
---@param left number
---@param right number
---@param bottom number
---@param top number
---@param near number
---@param far number
---@return Mat4
function Math.Mat4.Orthographic(left, right, bottom, top, near, far) end

--- View matrix of a camera at eye looking at target (the inverse of the camera's transform).
---@param eye Vec3
---@param target Vec3
---@param up Vec3
---@return Mat4
function Math.Mat4.LookAt(eye, target, up) end

--- Constructs a quaternion. No args for identity, (x, y, z, w) components,
--- or a single Vec3 of euler angles (radians).
---@overload fun(): Quat
---@overload fun(x: number, y: number, z: number, w: number): Quat
---@overload fun(euler: Vec3): Quat
function Math.Quat.new() end

--- No rotation.
---@return Quat
function Math.Quat.Identity() end

--- Rotation from Euler angles in radians (x = pitch, y = yaw, z = roll), the same conversion transforms use.
---@param eulerRad Vec3
---@return Quat
function Math.Quat.FromEuler(eulerRad) end

--- Rotation of angleRad around axis (normalized for you).
---   local spin = Math.Quat.AngleAxis(Math.Pi * dt, Math.Up())
---@param angleRad number
---@param axis Vec3
---@return Quat
function Math.Quat.AngleAxis(angleRad, axis) end

--- Shortest rotation turning from into to
---@param from Vec3
---@param to Vec3
---@return Quat
function Math.Quat.FromToRotation(from, to) end

--- Rotation whose Forward() (-Z) points along dir. up defaults to Math.Up()
---@param dir Vec3
---@param up Vec3|nil
---@return Quat
function Math.Quat.LookRotation(dir, up) end

-- Easing (t in [0, 1], all return 0 at 0 and 1 at 1)
-- "In" starts slow, "Out" ends slow, "InOut" both. Feed the result to a Lerp:
--   local k = Math.Easing.CubicOut(Math.Clamp01(elapsed / duration)); pos = from:Lerp(to, k)
--- No easing, returns t.
---@param t number
---@return number
function Math.Easing.Linear(t) end
--- t^2: starts slow, speeds up.
---@param t number
---@return number
function Math.Easing.QuadIn(t) end
--- Starts fast, slows down (quadratic).
---@param t number
---@return number
function Math.Easing.QuadOut(t) end
--- Slow at both ends (quadratic).
---@param t number
---@return number
function Math.Easing.QuadInOut(t) end
--- t^3: starts slower than QuadIn.
---@param t number
---@return number
function Math.Easing.CubicIn(t) end
--- Starts fast, slows down (cubic). A good default for UI motion.
---@param t number
---@return number
function Math.Easing.CubicOut(t) end
--- Slow at both ends (cubic).
---@param t number
---@return number
function Math.Easing.CubicInOut(t) end
--- Starts slow, gentle (sine).
---@param t number
---@return number
function Math.Easing.SineIn(t) end
--- Ends slow, gentle (sine).
---@param t number
---@return number
function Math.Easing.SineOut(t) end
--- Slow at both ends, gentle (sine).
---@param t number
---@return number
function Math.Easing.SineInOut(t) end
--- Starts very slow, ends very fast (exponential).
---@param t number
---@return number
function Math.Easing.ExpoIn(t) end
--- Starts very fast, ends very slow (exponential).
---@param t number
---@return number
function Math.Easing.ExpoOut(t) end
--- Pulls back below 0 before going to 1
---@param t number
---@return number
function Math.Easing.BackIn(t) end
--- Overshoots 1 then settles
---@param t number
---@return number
function Math.Easing.BackOut(t) end
--- Overshoots and wobbles like a spring before settling at 1.
---@param t number
---@return number
function Math.Easing.ElasticOut(t) end
--- Bounces at the start (BounceOut reversed).
---@param t number
---@return number
function Math.Easing.BounceIn(t) end
--- Lands on 1 and bounces like a dropped ball.
---@param t number
---@return number
function Math.Easing.BounceOut(t) end

-- Trigonometry (radians)
--- Sine of an angle in radians.
---@param rad number
---@return number
function Math.Sin(rad) end
--- Cosine of an angle in radians.
---@param rad number
---@return number
function Math.Cos(rad) end
--- Tangent of an angle in radians.
---@param rad number
---@return number
function Math.Tan(rad) end
--- Arc sine in radians [-pi/2, pi/2], x in [-1, 1].
---@param x number
---@return number
function Math.Asin(x) end
--- Arc cosine in radians [0, pi], x in [-1, 1].
---@param x number
---@return number
function Math.Acos(x) end
--- Atan(y) or Atan(y, x) like math.atan
---@param y number
---@param x number|nil
---@return number
function Math.Atan(y, x) end
--- Angle in radians [-pi, pi] of the point (x, y): the heading of a 2D direction.
---@param y number
---@param x number
---@return number
function Math.Atan2(y, x) end
--- Degrees -> radians.
---@param deg number
---@return number
function Math.ToRadians(deg) end
--- Radians -> degrees.
---@param rad number
---@return number
function Math.ToDegrees(rad) end

-- Exponents
--- Square root.
---@param val number
---@return number
function Math.Sqrt(val) end
--- base raised to exp.
---@param base number
---@param exp number
---@return number
function Math.Pow(base, exp) end
--- e raised to x.
---@param x number
---@return number
function Math.Exp(x) end
--- Natural log, or log in the given base
---@param x number
---@param base number|nil
---@return number
function Math.Log(x, base) end

-- Rounding
--- Absolute value (an integer stays an integer).
---@param val number
---@return number
function Math.Abs(val) end
--- -1, 0 or 1
---@param val number
---@return integer
function Math.Sign(val) end
--- Largest whole number <= val.
---@param val number
---@return integer|number
function Math.Floor(val) end
--- Smallest whole number >= val.
---@param val number
---@return integer|number
function Math.Ceil(val) end
--- Halves round away from zero
---@param val number
---@return integer|number
function Math.Round(val) end
--- Towards zero
---@param val number
---@return integer|number
function Math.Trunc(val) end
--- val - Floor(val)
---@param val number
---@return number
function Math.Fract(val) end

-- Min / Max / Clamp
--- Smallest of the arguments.
---@param ... number
---@return number
function Math.Min(...) end
--- Largest of the arguments.
---@param ... number
---@return number
function Math.Max(...) end
--- val limited to [min, max].
---@param val number
---@param min number
---@param max number
---@return number
function Math.Clamp(val, min, max) end
--- val limited to [0, 1].
---@param val number
---@return number
function Math.Clamp01(val) end

-- Interpolation
--- a + (b - a) * t, unclamped (t outside 0..1 extrapolates).
---@param a number
---@param b number
---@param t number
---@return number
function Math.Lerp(a, b, t) end
--- Where value sits between a and b (unclamped, 0 when a == b)
---@param a number
---@param b number
---@param value number
---@return number
function Math.InverseLerp(a, b, value) end
--- Maps value from [inMin, inMax] to [outMin, outMax] (unclamped)
---   local volume = Math.Remap(distance, 0, 50, 1, 0)
---@param value number
---@param inMin number
---@param inMax number
---@param outMin number
---@param outMax number
---@return number
function Math.Remap(value, inMin, inMax, outMin, outMax) end
--- 0 below edge0, 1 above edge1, a smooth S curve between (like GLSL smoothstep).
---@param edge0 number
---@param edge1 number
---@param x number
---@return number
function Math.SmoothStep(edge0, edge1, x) end
--- 0 when x < edge, else 1
---@param edge number
---@param x number
---@return number
function Math.Step(edge, x) end
--- Wraps t into [0, length)
---@param t number
---@param length number
---@return number
function Math.Repeat(t, length) end
--- Bounces t between 0 and length
---@param t number
---@param length number
---@return number
function Math.PingPong(t, length) end
--- Moves current towards target by at most maxDelta, never overshoots: hp = Math.MoveTowards(hp, targetHp, 20 * dt)
---@param current number
---@param target number
---@param maxDelta number
---@return number
function Math.MoveTowards(current, target, maxDelta) end
--- Shortest signed difference between two angles (radians)
---@param fromRad number
---@param toRad number
---@return number
function Math.DeltaAngle(fromRad, toRad) end
--- Lerp along the shortest way around the circle (radians)
---@param aRad number
---@param bRad number
---@param t number
---@return number
function Math.LerpAngle(aRad, bRad, t) end
--- Critically damped spring towards target. Keep the returned velocity and pass it back next frame:
--- x, vel = Math.SmoothDamp(x, target, vel, 0.3, dt)
---@param current number
---@param target number
---@param velocity number
---@param smoothTime number
---@param deltaTime number
---@param maxSpeed number|nil
---@return number value, number velocity
function Math.SmoothDamp(current, target, velocity, smoothTime, deltaTime, maxSpeed) end
--- |a - b| <= epsilon * max(1, |a|, |b|), epsilon defaults to 1e-6
---@param a number
---@param b number
---@param epsilon number|nil
---@return boolean
function Math.Approximately(a, b, epsilon) end

-- Random (own generator: Math.SetSeed makes runs reproducible without touching math.random)
--- [0, 1)
---@return number
function Math.Random() end
--- [min, max)
---@param min number
---@param max number
---@return number
function Math.RandomRange(min, max) end
--- Integer in [min, max], both inclusive
---@param min integer
---@param max integer
---@return integer
function Math.RandomInt(min, max) end
--- Restarts Math's random sequence: the same seed gives the same numbers (replays, procedural levels).
---@param seed integer
function Math.SetSeed(seed) end
--- Uniform random point inside a circle of radius 1.
---@return Vec2
function Math.RandomInsideUnitCircle() end
--- Uniform random direction (a point on a sphere of radius 1).
---@return Vec3
function Math.RandomOnUnitSphere() end
--- Uniform random point inside a sphere of radius 1.
---@return Vec3
function Math.RandomInsideUnitSphere() end

-- Vector Math
--- Same as a:Lerp(b, t).
---@param a Vec3
---@param b Vec3
---@param t number
---@return Vec3
function Math.LerpVec3(a, b, t) end

-- Directional Vectors (forward is -Z). Each call returns a new Vec3: cache them in a local outside hot loops.
--- (0, 1, 0)
---@return Vec3
function Math.Up() end
--- (0, -1, 0)
---@return Vec3
function Math.Down() end
--- (1, 0, 0)
---@return Vec3
function Math.Right() end
--- (-1, 0, 0)
---@return Vec3
function Math.Left() end
--- (0, 0, -1), the engine's forward
---@return Vec3
function Math.Forward() end
--- (0, 0, 1)
---@return Vec3
function Math.Back() end

-- Colors
--- hsv.x = hue in degrees (0-360), y = saturation, z = value
---@param hsv Vec3
---@return Vec3
function Math.HSVToRGB(hsv) end

--- Returns hue in degrees (0-360), saturation, value
---@param rgb Vec3
---@return Vec3
function Math.RGBToHSV(rgb) end

--- "#RRGGBB" / "RRGGBB" (alpha digits ignored). White when invalid
---@param hex string
---@return Vec3
function Math.HexToRGB(hex) end

--- "#RRGGBB" or "#RRGGBBAA" (# optional). White when invalid
---@param hex string
---@return Vec4
function Math.HexToRGBA(hex) end

--- "#RRGGBBAA"
---@param color Vec4
---@return string
function Math.ColorToHex(color) end

-- ==============================================================================
-- UI SYSTEM
-- ==============================================================================

---@class UI
UI = {}

--- Is there an interactable widget (button, ...) of any visible canvas under this window position?
---@param x number
---@param y number
---@return boolean
function UI.IsPointerOverUI(x, y) end

--- Topmost interactable widget of any visible canvas at this window position, or nil.
---@param x number
---@param y number
---@return UIWidget|UIButton|UIText|UIImage|UIImageButton|UIProgressBar|UIToggle|UISlider|UIJoystick|UIScrollView|UIListView|UILayoutGroup|UIInputField|UIDropdown|UIModal|UITabView|UISpinner|UISafeArea|nil
function UI.WidgetAt(x, y) end

--- Sets the root widget of the UI built in code. Pass nil to clear.
--- Called from a UICanvasComponent script it attaches to that canvas (drawn above its layout), otherwise to a global canvas.
---@param root UIWidget|nil
function SetUIRoot(root) end

--- Rect transform (UI units, scaled by the canvas): AnchorMin/AnchorMax are normalized points in the parent rect,
--- equal = point anchor, different = stretch with the parent on that axis (Size is then added to the stretched size).
--- Every vector property returns a copy: change it and assign it back (w.Offset = Math.Vec2.new(10, 20)), w.Offset:Set() changes nothing.
--- Each event setter (OnClick...) keeps one callback per widget, a second call replaces the first.
---@class UIWidget
---@field Name string Used by FindWidget / FindChild
---@field Visible boolean Hidden widgets (and their children) are not drawn and receive no input
---@field Interactable boolean Receives clicks/hover (set automatically by OnClick/OnHoverEnter/OnHoverExit)
---@field Anchor Vec2 Point anchor (sets AnchorMin and AnchorMax)
---@field AnchorMin Vec2 Normalized point in the parent rect, (0, 0) = top left, (1, 1) = bottom right
---@field AnchorMax Vec2
---@field Pivot Vec2 Normalized point of the widget placed at the anchor, (0.5, 0.5) = center
---@field Offset Vec2 UI units from the anchor to the pivot (+Y down)
---@field Size Vec2 UI units (added to the stretched size on a stretched axis)
---@field Color Vec4 Tint (r, g, b, a), multiplied with the texture
UIWidget = {}

--- Creates a new UIWidget (empty container).
---@return UIWidget
function UIWidget.new() end
--- Adds (or re-parents) a child. Adding the same child twice does nothing.
---@param child UIWidget
function UIWidget:AddChild(child) end
--- Detaches a child (and its subtree). Nothing happens if it is not a child of this widget.
---@param child UIWidget
function UIWidget:RemoveChild(child) end
--- Finds a descendant by name (depth first), returns the concrete type (UIButton, UIText...) or nil.
---@param name string
---@return UIWidget|UIButton|UIText|UIImage|UIImageButton|UIProgressBar|UIToggle|UISlider|UIJoystick|UIScrollView|UIListView|UILayoutGroup|UIInputField|UIDropdown|UIModal|UITabView|UISpinner|UISafeArea|nil
function UIWidget:FindChild(name) end
--- callback(self) when the widget is tapped / clicked (pressed and released on it). Makes the widget Interactable.
---   button:OnClick(function(self) Log.Info(self.Name .. " clicked") end)
---@param callback fun(self: UIWidget)
function UIWidget:OnClick(callback) end
--- callback(self) when the cursor enters the widget (desktop mouse, no hover on touch screens). Makes the widget Interactable.
---@param callback fun(self: UIWidget)
function UIWidget:OnHoverEnter(callback) end
--- callback(self) when the cursor leaves the widget. Makes the widget Interactable.
---@param callback fun(self: UIWidget)
function UIWidget:OnHoverExit(callback) end
--- callback(self) when the value of a Toggle, Slider, InputField, Dropdown, TabView changes
---@param callback fun(self: UIWidget)
function UIWidget:OnValueChanged(callback) end

---@class UIImage : UIWidget
---@field ImageMode UIImageMode SIMPLE, SLICED (9-slice), FILLED
---@field FillAmount number FILLED: 0..1
---@field FillOrigin UIFillOrigin FILLED
---@field PreserveAspect boolean
---@field SliceBorder Vec4 SLICED: left, top, right, bottom in texture pixels
---@field SliceScale number
---@field CornerRadius number UI units, rounded corners without a texture
---@field BorderWidth number UI units
---@field BorderColor Vec4
UIImage = {}
--- Replaces the texture (Assets-relative path, "" = plain color). Loads the texture: call it on changes, not every frame.
---@param textureRelPath string
function UIImage:SetTexture(textureRelPath) end

--- Creates a new UIImage from an Assets-relative texture path ("" = a plain Color rectangle, rounded with CornerRadius).
---@param textureRelPath string
---@return UIImage
function UIImage.new(textureRelPath) end

--- Text is aligned inside its rect. The default Size of (0, 0) aligns it around the anchor point,
--- a non zero width enables word wrapping at that width.
---@class UIText : UIWidget
---@field Text string Set it when the value changes: building a string ("Score " .. n) every frame creates garbage
---@field FontSize number UI units
---@field TextAlignment number TextAlignment
---@field TextVAlignment number TextVerticalAlignment
---@field WordWrap boolean Shorthand for Overflow: true = WRAP, false = NO_WRAP
---@field Overflow UITextOverflow WRAP, TRUNCATE ("..."), NO_WRAP
UIText = {}

--- Creates a new UIText. Without a font (or with ""), it uses the engine UI font (Roboto SemiCondensed Bold, ASCII).
---@param text string
---@param fontRelPath string|nil
---@return UIText
function UIText.new(text, fontRelPath) end

--- A clickable image with a text label. Handle clicks with OnClick.
---@class UIButton : UIImage
---@field NormalColor Vec4 Tint at rest
---@field HoverColor Vec4 Tint under the cursor
---@field PressedColor Vec4 Tint while held down
UIButton = {}

--- Creates a new UIButton.
---   local play = UIButton.new("Play", "", "")
---   play:OnClick(function() Scene.Load("Scenes/Level1.srg") end)
---@param text string
---@param fontRelPath string Assets-relative font path, "" = the engine UI font
---@param textureRelPath string Assets-relative texture path, "" = a plain colored rectangle
---@return UIButton
function UIButton.new(text, fontRelPath, textureRelPath) end

--- Gets the button's label widget (change its Text, FontSize, Color).
---@return UIText
function UIButton:GetText() end

--- A clickable image without a label (icons). Handle clicks with OnClick.
---@class UIImageButton : UIImage
---@field NormalColor Vec4 Tint at rest
---@field HoverColor Vec4 Tint under the cursor
---@field PressedColor Vec4 Tint while held down
UIImageButton = {}

--- Creates a new UIImageButton.
---@param textureRelPath string Assets-relative texture path, "" = a plain colored rectangle
---@return UIImageButton
function UIImageButton.new(textureRelPath) end

---@enum UIImageMode
UIImageMode = { SIMPLE = 0, SLICED = 1, FILLED = 2 }
---@enum UIFillOrigin
UIFillOrigin = { LEFT = 0, RIGHT = 1, TOP = 2, BOTTOM = 3 }
---@enum UITextOverflow
UITextOverflow = { WRAP = 0, TRUNCATE = 1, NO_WRAP = 2 }
---@enum UIToggleStyle
UIToggleStyle = { CHECKBOX = 0, SWITCH = 1 }
---@enum UIJoystickMode
UIJoystickMode = { FIXED = 0, FLOATING = 1 }
---@enum UILayoutDirection
UILayoutDirection = { HORIZONTAL = 0, VERTICAL = 1, GRID = 2 }
---@enum UIContentType
UIContentType = { STANDARD = 0, INTEGER = 1, DECIMAL = 2, EMAIL = 3, PHONE = 4, PASSWORD = 5 }

--- The focused text field, or nil.
---@return UIInputField|nil
function UI.GetFocused() end
--- Ends text editing (blurs the focused field, hides the soft keyboard).
function UI.ClearFocus() end
--- Device safe area in UI pixels (x = left, y = top, z = right, w = bottom): notch, status and navigation bars.
---@return Vec4
function UI.GetSafeAreaInsets() end

---@class UIProgressBar : UIWidget
---@field Value number In Min..Max
---@field NormalizedValue number 0..1 (read only)
---@field Min number
---@field Max number
---@field Direction UIFillOrigin Edge the fill grows from
---@field FillPadding number UI units
---@field BackgroundColor Vec4
---@field FillColor Vec4
UIProgressBar = {}
--- Creates a progress bar (Min 0, Max 1). Health bars, loading bars: set Value every change.
---@return UIProgressBar
function UIProgressBar.new() end

--- Checkbox or switch. Toggles under the same parent with the same Group are radio buttons.
--- OnValueChanged(function(self) ... self.IsOn ... end)
---@class UIToggle : UIWidget
---@field IsOn boolean Setting it fires OnValueChanged
---@field Group string Radio group name, "" = independent toggle
---@field AllowSwitchOff boolean Grouped toggles: tapping the active one turns it off
---@field Style UIToggleStyle
---@field BoxColor Vec4 Checkbox box / switch track
---@field CheckColor Vec4 Check mark / track when on
---@field KnobColor Vec4 Switch knob
UIToggle = {}
--- Creates a toggle with a text label.
---@param label string
---@param fontRelPath string Assets-relative font path, "" = the engine UI font
---@return UIToggle
function UIToggle.new(label, fontRelPath) end
--- The label widget (change its Text, FontSize, Color).
---@return UIText
function UIToggle:GetLabel() end

--- OnValueChanged(function(self) ... self.Value ... end) fires while dragging.
---@class UISlider : UIWidget
---@field Value number Setting it fires OnValueChanged
---@field NormalizedValue number 0..1 (read only)
---@field Min number
---@field Max number
---@field WholeNumbers boolean Snaps Value to integers
---@field Direction UIFillOrigin Edge the fill grows from (LEFT = a left-to-right slider)
---@field HandleSize number UI units
---@field TrackThickness number UI units, 0 = whole rect
---@field TrackColor Vec4
---@field FillColor Vec4
---@field HandleColor Vec4
UISlider = {}
--- Creates a slider (Min 0, Max 1). Volume, sensitivity settings: read Value in OnValueChanged.
---@return UISlider
function UISlider.new() end

--- Virtual stick, read it every frame. Two sticks work at once (each finger presses its own widget).
---@class UIJoystick : UIWidget
---@field Direction Vec2 -1..1 per axis, +Y up, dead zone removed (read only)
---@field Magnitude number 0..1 (read only)
---@field IsActive boolean A finger is on it (read only)
---@field Mode UIJoystickMode FLOATING centers where the finger lands
---@field BaseSize number UI units, 0 = fit the rect
---@field HandleSize number UI units, 0 = 45% of the base
---@field DeadZone number 0..1
---@field HandleRange number Max knob travel in base radii
---@field HideWhenIdle boolean Invisible until touched (with FLOATING: appears under the finger)
---@field BaseColor Vec4
---@field KnobColor Vec4
UIJoystick = {}
--- Creates a virtual joystick. Give it a large rect (e.g. the left half of the screen) with Mode = FLOATING.
---   local move = stick.Direction * stick.Magnitude
---@return UIJoystick
function UIJoystick.new() end

--- Busy indicator, Color = dot color.
---@class UISpinner : UIWidget
---@field DotCount number
---@field DotSize number Fraction of the diameter
---@field Speed number Revolutions per second
UISpinner = {}
--- Creates a busy indicator (show it while an Http request runs).
---@return UISpinner
function UISpinner.new() end

--- Insets its children by the device safe area.
---@class UISafeArea : UIWidget
---@field Edges number Bits: 1 left, 2 top, 4 right, 8 bottom (15 = all)
UISafeArea = {}
--- Creates a safe area container. Stretch it over the canvas and put the HUD inside, so nothing sits under a notch or the navigation bar.
---@return UISafeArea
function UISafeArea.new() end

--- Arranges its visible children in a row, column or grid (their Size is used, anchors ignored).
---@class UILayoutGroup : UIWidget
---@field Direction UILayoutDirection
---@field Padding Vec4 left, top, right, bottom
---@field Spacing Vec2
---@field CellSize Vec2 GRID
---@field Columns number GRID, 0 = as many as fit
---@field ChildAlignment Vec2 0 = left/top, 0.5 = center, 1 = right/bottom
---@field ControlChildWidth boolean Children take the full width (VERTICAL) or share it equally (HORIZONTAL)
---@field ControlChildHeight boolean Children take the full height (HORIZONTAL) or share it equally (VERTICAL)
---@field FitContent boolean Resize to the content
UILayoutGroup = {}
--- Creates a layout group (VERTICAL by default lists, menus; GRID for inventories). Add children with AddChild.
---@return UILayoutGroup
function UILayoutGroup.new() end

--- Tab bar + one page per child (the child name is the tab label). OnValueChanged fires on tab switches.
---@class UITabView : UIWidget
---@field ActiveTab number 1 based
---@field TabsAtBottom boolean
---@field TabBarHeight number
---@field FontSize number
---@field BarColor Vec4
---@field ActiveTabColor Vec4
---@field TextColor Vec4
---@field ActiveTextColor Vec4
UITabView = {}
--- Creates a tab view. Add one child per page, named after its tab.
---@param fontRelPath string Assets-relative font path for the tab labels, "" = the engine UI font
---@return UITabView
function UITabView.new(fontRelPath) end

--- Clips and scrolls its children (drag with inertia, mouse wheel).
---@class UIScrollView : UIWidget
---@field ScrollPosition Vec2 Normalized 0..1, 0 = top/left
---@field ScrollOffset Vec2 UI units (read only)
---@field ContentSize Vec2 UI units (read only)
---@field Horizontal boolean
---@field Vertical boolean
---@field DecelerationRate number Velocity kept after 1 s of coasting, 0 = no inertia
---@field ShowScrollbars boolean
---@field ScrollbarColor Vec4
UIScrollView = {}
--- Creates a scroll view. Its children are the content: anything outside its rect is clipped.
---@return UIScrollView
function UIScrollView.new() end

--- Recycling list: only the visible items exist. The layout's first child is the item template (or use OnCreateItem).
--- Items are reused while scrolling: keep per-item state in your data table, not in the item widgets.
---   list:OnBindItem(function(item, i) item:FindChild("Label").Text = names[i] end)
---   list.ItemCount = #names
---@class UIListView : UIScrollView
---@field ItemCount number Number of data rows. Setting it rebinds the visible items
---@field ItemSize Vec2 0 = template size (width 0 = full width)
---@field Spacing Vec2 UI units between items
---@field Padding Vec4 left, top, right, bottom
---@field Columns number More than 1 makes a grid
UIListView = {}
--- Creates an empty list view, for lists built from code (set OnCreateItem and OnBindItem).
---@return UIListView
function UIListView.new() end
--- callback(item, index): fill an item for data index (1 based). Called when items scroll into view.
---@param callback fun(item: UIWidget, index: integer)
function UIListView:OnBindItem(callback) end
--- callback() returns a new item widget, for lists built from code (no layout template).
---@param callback fun(): UIWidget
function UIListView:OnCreateItem(callback) end
--- Rebinds the visible items (the data changed).
function UIListView:Refresh() end
--- Scrolls so that the item at index is visible.
---@param index number 1 based
function UIListView:ScrollToIndex(index) end

--- Text entry, opens the soft keyboard on Android. OnValueChanged fires on every edit.
---@class UIInputField : UIWidget
---@field Text string Setting it fires OnValueChanged
---@field Placeholder string Grey hint shown while Text is empty
---@field IsFocused boolean (read only)
---@field ContentType UIContentType Picks the soft keyboard and filters input (PASSWORD shows dots)
---@field MultiLine boolean Enter adds a line instead of submitting
---@field MaxLength number 0 = unlimited
---@field FontSize number
---@field TextColor Vec4
---@field PlaceholderColor Vec4
---@field BackgroundColor Vec4
UIInputField = {}
--- Creates a text field.
---@param fontRelPath string Assets-relative font path, "" = the engine UI font
---@return UIInputField
function UIInputField.new(fontRelPath) end
--- Starts editing: takes the keyboard focus and opens the soft keyboard on Android.
function UIInputField:Focus() end
--- Ends editing: drops the focus and hides the soft keyboard.
function UIInputField:Blur() end
--- Enter / keyboard Done. A single line field loses the focus first.
---@param callback fun(self: UIInputField)
function UIInputField:OnSubmit(callback) end
--- callback(self) when the field gains the focus.
---@param callback fun(self: UIInputField)
function UIInputField:OnFocus(callback) end
--- callback(self) when the field loses the focus.
---@param callback fun(self: UIInputField)
function UIInputField:OnBlur(callback) end

--- Picks one option, the open list is drawn above everything. OnValueChanged fires on selection.
---@class UIDropdown : UIWidget
---@field Options string[] Reading it returns a new table, assigning one replaces the list: dropdown.Options = { "Low", "High" }
---@field SelectedIndex number 1 based, 0 = nothing. Setting it fires OnValueChanged
---@field SelectedText string (read only) "" when nothing is selected
---@field IsOpen boolean (read only)
---@field Placeholder string Shown while nothing is selected
---@field MaxVisibleItems number Rows of the open list before it scrolls
---@field FontSize number
---@field TextColor Vec4
---@field BackgroundColor Vec4
UIDropdown = {}
--- Creates a dropdown.
---@param fontRelPath string Assets-relative font path, "" = the engine UI font
---@return UIDropdown
function UIDropdown.new(fontRelPath) end
--- Opens the option list (as if tapped).
function UIDropdown:Open() end
--- Closes the option list without changing the selection.
function UIDropdown:Close() end

--- Popup above every canvas with a dimmed backdrop that blocks the input below. Its children are its content.
---@class UIModal : UIWidget
---@field IsOpen boolean (read only)
---@field BackdropColor Vec4
---@field CloseOnBackdrop boolean
---@field CloseOnBack boolean Back / Escape closes it
---@field PanelColor Vec4
UIModal = {}
--- Creates a hidden modal. Add its content with AddChild, then Show() it.
---@return UIModal
function UIModal.new() end
--- Opens the modal above every canvas.
function UIModal:Show() end
--- Closes the modal (fires OnClose).
function UIModal:Hide() end
--- callback(self) when the modal closes: Hide(), a backdrop tap (CloseOnBackdrop) or Back / Escape (CloseOnBack).
---@param callback fun(self: UIModal)
function UIModal:OnClose(callback) end

-- ==============================================================================
-- RENDERER & APPLICATION
-- ==============================================================================

--- Immediate drawing: submissions last one frame, call them every frame (from OnUpdate) to keep something visible.
---@class Renderer
Renderer = {}

--- Draws a world space line this frame (debugging: rays, paths, ranges).
---   Renderer.DrawLine(origin, origin + dir * 10, Math.Vec4.new(1, 0, 0, 1))
---@param point0 Vec3
---@param point1 Vec3
---@param color Vec4 r, g, b, a
function Renderer.DrawLine(point0, point1, color) end

--- Draws a flat, colored 1x1 quad this frame, scaled by Scale.
---@param Position Vec3 World position of the quad's center
---@param Rotation Vec3 Euler angles in degrees
---@param Scale Vec3
---@param color Vec4 r, g, b, a
function Renderer.DrawQuad(Position, Rotation, Scale, color) end

--- Sets the device's real-time GI budget (a settings menu's choice: store it with Storage and set it again on start). Not saved in scenes.
--- Phones never run GI, whatever is set.
---   Renderer.SetGIQuality(GIQuality.HIGH)
---@param quality GIQuality
function Renderer.SetGIQuality(quality) end

--- The GI budget in use.
---@return GIQuality
function Renderer.GetGIQuality() end

--- The GI budget picked from the GPU at startup (OFF on integrated GPUs, then by video memory): a settings menu's "Default".
---@return GIQuality
function Renderer.GetDefaultGIQuality() end

--- True on a GPU that shares the system's memory (laptops' integrated graphics): a good reason for RenderProfile.MOBILE.
---@return boolean
function Renderer.IsIntegratedGPU() end

--- Which profile of the scene's RendererSettingsC renders. A Windows game on a weak GPU can switch to MOBILE (Mobile shading, no GI,
--- the Mobile profile's settings). Phones always render MOBILE. In the Editor it switches the previewed profile.
---   if Renderer.IsIntegratedGPU() then Renderer.SetRenderProfile(RenderProfile.MOBILE) end
---@param profile RenderProfile
function Renderer.SetRenderProfile(profile) end

---@return RenderProfile
function Renderer.GetRenderProfile() end

---@class Application
Application = {}

--- Closes the app (Android: finishes the activity). Careful: in Play mode it closes the Editor itself, without a save prompt.
function Application.RequestExit() end

--- Windows: switches between borderless fullscreen and a window at the end of the frame (Alt+Enter toggles it too).
--- The exported game starts the way the Windows export's "Start in fullscreen" says; save the player's choice with Storage
--- and apply it at startup to remember it. No-op on Android (always fullscreen). In the Editor's Play mode the request is
--- only remembered (IsFullscreen returns it), the Editor window doesn't change.
---@param fullscreen boolean
function Application.SetFullscreen(fullscreen) end

--- True while fullscreen, or after SetFullscreen(true) earlier in the same frame. Always true on Android.
---@return boolean
function Application.IsFullscreen() end

-- ==============================================================================
-- ECS COMPONENTS
-- ==============================================================================

--- Property names (Renderer3D): Albedo (Vec3), Metallic, Roughness, Reflectance, Emission (Vec3), EmissionIntensity (floats),
--- Opacity (float, times the albedo map's alpha), AlphaCutoff (float, CUTOUT surfaces),
--- UseAlbedoMap, UseNormalMap, UseMetallicMap, UseRoughnessMap, UseEmissionMap (ints). UseRoughnessMap: 1 = the map's green is
--- roughness (glTF), 2 = it is smoothness (Unity style palettes such as Imphenzia PixPal)
--- A material is a shared asset: editing one (from MeshC:GetMaterial) changes every mesh that uses it.
--- The name must exist in the material's shader: a wrong name asserts in Debug builds and crashes Release builds.
---@class Material
---@field Surface number SurfaceType: SOLID ignores Opacity, CUTOUT cuts holes, TRANSLUCENT blends (no shadow, drawn after everything solid)
---@field DoubleSided boolean Draws the back of its triangles too: leaves, curtains, paper
local Material = {}
--- Re-uploads the material's values to the GPU. Not needed after the Set* functions, they do it themselves.
function Material:MarkDirty() end
--- Sets a float property.
---   mat:SetFloat("Roughness", 0.2)
---@param name string
---@param val number
function Material:SetFloat(name, val) end
--- Reads a float property.
---@param name string
---@return number
function Material:GetFloat(name) end
--- Sets an int property (the Use...Map switches).
---@param name string
---@param val number
function Material:SetInt(name, val) end
--- Reads an int property.
---@param name string
---@return number
function Material:GetInt(name) end
--- Sets a Vec2 property.
---@param name string
---@param val Vec2
function Material:SetVec2(name, val) end
--- Reads a Vec2 property.
---@param name string
---@return Vec2
function Material:GetVec2(name) end
--- Sets a Vec3 property (Albedo, Emission colors).
---   mat:SetVec3("Albedo", Math.Vec3.new(1, 0.2, 0.2))
---@param name string
---@param val Vec3
function Material:SetVec3(name, val) end
--- Reads a Vec3 property.
---@param name string
---@return Vec3
function Material:GetVec3(name) end
--- Sets a Vec4 property.
---@param name string
---@param val Vec4
function Material:SetVec4(name, val) end
--- Reads a Vec4 property.
---@param name string
---@return Vec4
function Material:GetVec4(name) end

--- Component fields hand out copies of vectors: change a copy and assign it back.
---   local p = entity.TransformC.Position; p.y = p.y + 1; entity.TransformC.Position = p
---   entity.TransformC.Position:Set(0, 1, 0) -- does nothing: it edits a copy
---@class NameComponent
---@field Name string The entity's name (Scene.FindEntity, entity:FindEntityByName)
local NameComponent = {}

--- Position, rotation and scale relative to the parent entity (the world when it has none).
--- On an entity with a running Rigidbody the physics body writes Position/Rotation every frame: move it with
--- velocities, forces and impulses instead.
---@class TransformComponent
---@field Position Vec3
---@field Rotation Vec3 Euler angles in degrees (x = pitch, y = yaw, z = roll)
---@field Scale Vec3
local TransformComponent = {}
--- Position = Position + offset (parent space, not along the entity's own axes).
---@param offset Vec3
function TransformComponent:Translate(offset) end
--- Position = Position + direction * amount, no Vec3 created: entity.TransformC:TranslateScaled(velocity, dt)
---@param direction Vec3
---@param amount number
function TransformComponent:TranslateScaled(direction, amount) end
--- Copies Position into `out` and returns it (no allocation; reading .Position creates a new Vec3 each time).
--- Without `out`, a new Vec3 like .Position.
---   local pos = Math.Vec3.new() -- once, e.g. at the top of the script
---   t:GetPosition(pos):AddScaledInPlace(velocity, dt); t.Position = pos
---@param out Vec3|nil
---@return Vec3
function TransformComponent:GetPosition(out) end
--- Copies Rotation (Euler degrees) into `out` and returns it (no allocation). Without `out`, a new Vec3.
---@param out Vec3|nil
---@return Vec3
function TransformComponent:GetRotation(out) end
--- Copies Scale into `out` and returns it (no allocation). Without `out`, a new Vec3.
---@param out Vec3|nil
---@return Vec3
function TransformComponent:GetScale(out) end
--- Rotation = Rotation + offset (Euler degrees).
---   entity.TransformC:Rotate(Math.Vec3.new(0, 90 * dt, 0)) -- spins 90 degrees a second around Y
---@param offset Vec3
function TransformComponent:Rotate(offset) end
--- Scale = Scale * multi (per component).
---@param multi Vec3
function TransformComponent:ScaleBy(multi) end
--- Flags the transform for a matrix rebuild. The setters and Translate/Rotate/ScaleBy already do it.
function TransformComponent:MarkDirty() end
--- Whether the matrix has changed since it was last rebuilt (this frame's edits not yet applied).
---@return boolean
function TransformComponent:IsDirty() end

--- A flat colored quad drawn at the entity's transform (2D games, simple markers).
---@class SpriteRendererComponent
---@field Active boolean Inactive sprites are not drawn
---@field Color Vec4 r, g, b, a
local SpriteRendererComponent = {}

--- A camera. The first active Primary camera renders the game.
---@class CameraComponent
---@field Active boolean
---@field Primary boolean The camera the game renders from (keep one Primary camera per scene)
---@field FixedAspectRatio boolean Keeps its aspect ratio when the window is resized
---@field FieldOfView number Perspective vertical field of view in degrees (clamped to 1-170)
---@field FirstPersonFieldOfView number The same for meshes with MeshC.FirstPerson (hands, weapon), 55 by default. FieldOfView can zoom without stretching them
local CameraComponent = {}

--- Options of CameraComponent:Shake. Every field is optional, other keys are ignored. Read once when Shake is called (the shake
--- keeps its own copy), so one table can be kept and reused: reading it allocates nothing.
---@class CameraShakeOptions
---@field Frequency? number Noise speed in Hz, 14 by default, clamped to 0.1..60. Low (2-5) sways like a boat or a giant's step, high (15-30) rattles like an explosion or an engine
---@field Angle? number Max yaw/pitch in degrees at strength 1, 3 by default (roll gets 2/3 of it), at least 0. Perspective cameras only: orthographic ones keep roll and drop yaw/pitch
---@field Offset? number Max sideways/vertical slide at strength 1, 0.08 by default, at least 0. World units for perspective cameras, a share of the orthographic size for orthographic ones (0.08 = 8% of the view height)
---@field FadeIn? number Seconds to ramp up from 0 before the shake starts decaying, 0 by default. A one-shot then lasts FadeIn + duration
---@field Loop? boolean false by default. true holds the strength (after FadeIn) until CameraC:StopShake fades it out; duration is ignored

--- Shakes the rendered view on top of the camera's transform. The transform itself never moves: scripts, physics and the audio
--- listener keep the steady pose. A one-shot decays with a soft tail over 'duration' seconds. Shakes add up (at most 4 at once,
--- a 5th replaces the weakest). Follows the time scale: slow motion slows it, pause freezes it. Only runs while the game runs.
--- Nothing happens with strength <= 0, or with duration <= 0 without Loop.
--- Accepted options (CameraShakeOptions, all optional):
---   Frequency  number   Hz, 14 (0.1..60)         low sways, high rattles
---   Angle      number   degrees, 3 (>= 0)        max yaw/pitch at strength 1, roll 2/3 of it (perspective only)
---   Offset     number   0.08 (>= 0)              max slide at strength 1: units (perspective), share of ortho size (orthographic)
---   FadeIn     number   seconds, 0 (>= 0)        ramp up before the decay
---   Loop       boolean  false                    hold until StopShake, duration ignored
--- Examples:
---   cam.CameraC:Shake(0.8, 0.5)                                -- explosion nearby
---   cam.CameraC:Shake(0.3, 1.2, { Frequency = 4 })             -- heavy footstep
---   cam.CameraC:Shake(0.25, 0, { Loop = true, FadeIn = 2 })    -- earthquake until StopShake
---@param strength number 1 = a hard hit, higher values are allowed
---@param duration? number Seconds of decay, 0.5 by default, ignored with Loop
---@param options? CameraShakeOptions
function CameraComponent:Shake(strength, duration, options) end

--- Fades every running shake out over 'fadeOut' seconds (default 0 = stops at once).
---@param fadeOut? number Seconds, 0 by default
function CameraComponent:StopShake(fadeOut) end

--- True while any shake is running (looping ones until StopShake has faded them out).
---@return boolean
function CameraComponent:IsShaking() end

--- True while this camera is easing in from the previous one (Camera.Switch with a blend time, a zone, Camera.FrameDialogue).
---@return boolean
function CameraComponent:IsBlending() end

--- Easing curves of camera blends, dolly moves and screen fades (the shapes of Math.Easing).
---@enum CameraEasing
CameraEasing = { LINEAR = 0, SINE_IN_OUT = 1, QUAD_IN_OUT = 2, CUBIC_IN_OUT = 3, CUBIC_IN = 4, CUBIC_OUT = 5, EXPO_OUT = 6 }

--- Where a dolly camera looks (CameraDollyComponent.LookMode).
--- PATH: the rotations of the path's points, blended along the curve. TARGET: at LookAt (+ LookAtOffset). ALONG_PATH: down the curve, like a ride.
---@enum CameraLookMode
CameraLookMode = { PATH = 0, TARGET = 1, ALONG_PATH = 2 }

--- Shots of Camera.FrameDialogue.
--- OVER_SHOULDER: behind the listener's shoulder at the speaker's face. CLOSE_UP: the speaker alone. TWO_SHOT: both, side on.
---@enum DialogueShot
DialogueShot = { OVER_SHOULDER = 0, CLOSE_UP = 1, TWO_SHOT = 2 }

--- Options of Camera.FrameDialogue, every field optional. Read once per call.
---@class DialogueFramingOptions
---@field Shot? DialogueShot OVER_SHOULDER by default
---@field Side? number 1 (default) or -1: the side of the line between the two characters the camera stays on. Keep it for a whole conversation (180 degree rule): reverse shots then cut naturally
---@field EyeHeight? number Eyes above each character's origin (feet), 1.6 by default
---@field Distance? number From the framed face (two shot: from the pair's middle), 0 = the shot's default (0.8 / 1.3 / grows with their distance)
---@field ShoulderOffset? number OVER_SHOULDER: how far beside the listener's head, 0.45 by default
---@field FieldOfView? number Degrees, sets the camera's lens when > 0
---@field BlendTime? number Seconds of eased move from the current view, 0 (default) cuts
---@field Easing? CameraEasing SINE_IN_OUT by default

--- Camera direction: which camera the game shows, blends between them, dialogue framing and world <-> screen conversions. Every
--- function works on what the player sees (the primary camera with its blend and shake, at the game view's size).
Camera = {}

--- Makes 'camera' the game's camera (the only Primary one, Active). blendTime > 0 eases from the view on screen now into the
--- new camera's live pose (it may keep moving: a follow rig is caught up with), 0 (default) cuts.
--- Blends follow the time scale. Switching mid blend starts the new one from the mixed view: no pop.
---   Camera.Switch(Scene.FindEntity("BalconyCam"), 1.5, CameraEasing.SINE_IN_OUT)
---@param camera Entity An entity with a CameraC
---@param blendTime? number Seconds, 0 by default (cut)
---@param easing? CameraEasing SINE_IN_OUT by default
function Camera.Switch(camera, blendTime, easing) end

--- True while the primary camera is blending in.
---@return boolean
function Camera.IsBlending() end

--- Places 'camera' for a dialogue shot of 'speaker' talking to 'listener' and switches to it. The side of the line comes from
--- the pair (not who speaks), so alternating speakers gives proper reverse shots. Character origins are their feet; they
--- don't need to face each other. A follow rig or dolly on the camera would move it again: use a dedicated dialogue camera.
---   local opts = { Shot = DialogueShot.OVER_SHOULDER, BlendTime = 0 }
---   Camera.FrameDialogue(dialogueCam, npc, player, opts)     -- npc speaks
---   Camera.FrameDialogue(dialogueCam, player, npc, opts)     -- reverse shot, same side
---@param camera Entity
---@param speaker Entity
---@param listener Entity
---@param options? DialogueFramingOptions
---@return boolean framed false when an entity is invalid or the camera has no CameraC
function Camera.FrameDialogue(camera, speaker, listener, options) end

--- World position -> window coordinates (the space of Input.GetMousePosition and touches) and whether it is on screen. Behind
--- the camera the point is mirrored back so it still gives the direction (clamp it to the edge for off-screen markers).
--- nil, false without a camera. For widget positions use entity.UICanvasC:WorldToCanvas.
---@param position Vec3
---@return Vec2|nil screen
---@return boolean visible
function Camera.WorldToScreen(position) end

--- Window coordinates (a touch, the mouse) -> world ray from the near plane, for Physics.Raycast (tap to select, point and click).
---   local mouse = Input.GetMousePosition()
---   local origin, dir = Camera.ScreenToRay(mouse.x, mouse.y)
---   local hit = Physics.Raycast(origin, dir, 100)
---@param x number
---@param y number
---@return Vec3|nil origin
---@return Vec3|nil direction Unit length
function Camera.ScreenToRay(x, y) end

--- Full screen fades and cinematic letterbox bars, drawn by the UI pass (no extra render pass, nothing while idle). They run on
--- real time (a fade finishes while the game is paused) and reset when the session ends (Editor Play stop). Scene.Load keeps them:
--- fade out, load, fade in.
Screen = {}

--- Fades to an opaque color (black by default) over 'duration' seconds (1 by default), from the current fade.
---@param duration? number Seconds, 1 by default, 0 = at once
---@param color? Vec3|Vec4 Black by default (alpha ignored)
---@param easing? CameraEasing SINE_IN_OUT by default
function Screen.FadeOut(duration, color, easing) end

--- Fades the cover away over 'duration' seconds (1 by default), keeping its color.
---@param duration? number
---@param easing? CameraEasing
function Screen.FadeIn(duration, easing) end

--- Fades the cover to 'alpha' (0 clear .. 1 opaque): a dim behind a menu, a red flash with a short FadeTo + FadeIn.
---@param alpha number
---@param duration? number Seconds, 1 by default
---@param color? Vec3|Vec4 Black by default
---@param easing? CameraEasing
function Screen.FadeTo(alpha, duration, color, easing) end

---@return boolean
function Screen.IsFading() end

--- Current cover opacity, 0..1.
---@return number
function Screen.GetFadeAlpha() end

--- true (default): the fade covers the game UI too. false: it sits under the canvases, so a chapter title on a canvas shows over black.
---@param above boolean
function Screen.SetFadeAboveUI(above) end

--- Slides black bars in at the top and bottom, each 'amount' of the screen height (0.12 by default, at most 0.45), over
--- 'duration' seconds (0.6 by default). Drawn under the canvases: subtitles stay on top.
---@param amount? number
---@param duration? number
function Screen.Letterbox(amount, duration) end

--- Slides the bars out over 'duration' seconds (0.6 by default).
---@param duration? number
function Screen.HideLetterbox(duration) end

--- Current bar height, share of the screen height.
---@return number
function Screen.GetLetterbox() end

--- Third person / orbit rig on a camera entity: follows Target with damping, orbits it by Yaw/Pitch (feed player input with
--- Orbit) and pulls in front of walls (a sphere cast). It writes the camera's transform every frame while the game runs; a
--- playing CameraDollyC on the same camera wins.
---@class CameraFollowComponent
---@field Active boolean
---@field Target Entity|nil The followed entity, nil = off
---@field Distance number Orbit radius, 4.5 by default
---@field Yaw number Degrees around world up. With FollowTargetYaw: added to the target's heading (0 = behind it)
---@field Pitch number Degrees, positive looks down, clamped to MinPitch..MaxPitch
---@field MinPitch number
---@field MaxPitch number
---@field PivotOffset Vec3 World space offset from the target's origin to the orbited point (roughly the head)
---@field FramingOffset Vec3 Camera space shift of the orbit, the view stays parallel: x 0.6 = over the right shoulder
---@field FollowTargetYaw boolean Swings behind the target as it turns
---@field PositionSmoothTime number Seconds the pivot lags behind the target, 0 = rigid
---@field RotationSmoothTime number Seconds the yaw lags behind the target's heading (FollowTargetYaw)
---@field AvoidObstacles boolean Pull in front of colliders between the pivot and the camera
---@field CollisionRadius number
---@field CollisionLayers integer Physics layer bit mask the cast hits, -1 = all
---@field MinDistance number Closest pull-in
local CameraFollowComponent = {}

--- Adds orbit input in degrees (mouse delta, right stick): yaw wraps, pitch is clamped.
---@param yawDegrees number
---@param pitchDegrees number
function CameraFollowComponent:Orbit(yawDegrees, pitchDegrees) end

--- Jumps to the target on the next update instead of easing (after a teleport, or switching back to this camera).
function CameraFollowComponent:SnapToTarget() end

--- A camera track: the entity's children are its control points in hierarchy order (move them with the gizmos, their rotations
--- are the shot directions for CameraLookMode.PATH). A smooth curve runs through them, travelled at even speed.
---@class CameraPathComponent
---@field Active boolean
---@field Closed boolean The last point runs back into the first (3+ points)
---@field ShowPath boolean Editor: drawn when not selected too
local CameraPathComponent = {}

--- Moves its camera along a CameraPathC over Duration seconds (scaled time). Overrides a CameraFollowC on the same camera while playing.
---@class CameraDollyComponent
---@field Active boolean
---@field Path Entity|nil The entity with the CameraPathC
---@field Duration number Seconds for the whole path
---@field Easing CameraEasing
---@field PlayOnStart boolean
---@field Loop boolean
---@field LookMode CameraLookMode
---@field LookAt Entity|nil CameraLookMode.TARGET: what the camera looks at
---@field LookAtOffset Vec3 Added to LookAt's origin (aim at a face, not the feet)
local CameraDollyComponent = {}

--- Plays from the start, or from 'fromProgress' (0..1).
---@param fromProgress? number
function CameraDollyComponent:Play(fromProgress) end
--- Holds where it is.
function CameraDollyComponent:Stop() end
--- Plays on from where Stop left it.
function CameraDollyComponent:Resume() end
---@return boolean
function CameraDollyComponent:IsPlaying() end
--- 0..1 of the duration (before easing).
---@return number
function CameraDollyComponent:GetProgress() end
--- Places the camera at 'progress' (0..1) now, playing or not: scrubbing, scroll or trigger driven shots.
---@param progress number
function CameraDollyComponent:SetProgress(progress) end

--- Real-time GI (desktop, Full PBR): a box of light probes centered on the entity, axis aligned (its rotation and scale are ignored).
--- Inside it, surfaces get the light that bounced off walls and floors instead of the flat sky light, and rooms the sky can't see go dark.
--- One at a time: the scene's first active one. Fit it to the level, a little bigger than the playable space. To move the GI along with
--- the player area by area, give each area a volume and turn on only the one the player is in: the new box's probes start over and
--- settle in a second or two (do it behind a door or a Screen.FadeOut).
---@class GIVolumeComponent
---@field Active boolean
---@field Size Vec3 Meters, the box the probes fill. Probe spacing comes from the device's GIQuality
---@field Intensity number Scales the probes' light on surfaces (1 = physically right)
local GIVolumeComponent = {}

--- A box (Size, in the entity's local space, scaled by it) that switches the game to its Camera while the activator is inside,
--- and back to the previous camera when it leaves. Overlapping zones: the highest Priority wins.
---@class CameraZoneComponent
---@field Active boolean
---@field Camera Entity|nil The camera shown inside
---@field Size Vec3
---@field BlendTime number Seconds, 0 = cut
---@field Easing CameraEasing
---@field Priority integer
---@field Activator Entity|nil Who triggers it, nil = the first entity with a CharacterControllerC (the player)
local CameraZoneComponent = {}

--- The activator is inside the box (as of this frame).
---@return boolean
function CameraZoneComponent:IsInside() end
--- This zone's camera is the one zones switched to.
---@return boolean
function CameraZoneComponent:IsCurrent() end

--- Draws a mesh asset at the entity's transform. Skinned meshes need an AnimatorC to move.
---@class MeshComponent
---@field Active boolean Inactive meshes are not drawn
---@field DropShadow boolean Casts shadows from directional lights
---@field FirstPerson boolean The player's own hands and weapon: drawn in front of the world with the camera's FirstPersonFieldOfView, steady during a camera shake, never culled, no shadow. Set Active = false while another camera is on screen
---@field AffectsGI boolean Blocks and bounces real-time GI light (true by default). Turn it off for small clutter. Skinned, cloth and first person meshes never do
local MeshComponent = {}
--- Loads and assigns a mesh asset from an Assets-relative path ("Meshes/Rock.glb"). Logs a warning and keeps the old mesh on a bad path.
--- It loads synchronously: preload meshes with a Property.Asset or swap between a few, do not call it every frame.
---@param meshAssetPath string
function MeshComponent:SetMesh(meshAssetPath) end
--- The material of a submesh (the override when one is set), nil without a mesh. 0-based index.
--- The Material is shared: editing it changes every entity drawing this mesh (and every mesh using that material).
---@param index number 0-based submesh index
---@return Material|nil
function MeshComponent:GetMaterial(index) end
--- Overrides the material at the given submesh index. Accepts either an
--- Assets-relative path to a material asset, or an existing Material.
--- The override is stored on the mesh asset: every entity using this mesh gets it.
---@param index number 0-based submesh index
---@param materialPathOrMaterial string|Material
function MeshComponent:SetMaterialOverride(index, materialPathOrMaterial) end
--- Removes the override of a submesh, back to the mesh's own material.
---@param index number 0-based submesh index
function MeshComponent:ClearMaterialOverride(index) end
--- Whether a submesh has a material override.
---@param index number 0-based submesh index
---@return boolean
function MeshComponent:HasOverride(index) end

--- A light. Each frame the Renderer uses every directional light, then the nearest point lights touching the view,
--- up to MaxLights (8 on Android, 256 on desktop). Mobile: every pixel pays for every used light, keep point lights few.
--- Full PBR (desktop) clusters point/spot lights: a pixel only pays for the lights whose range reaches it.
---@class LightComponent
---@field Active boolean
---@field Color Vec3 Linear r, g, b
---@field Intensity number Brightness multiplier
---@field Radius number Point: range in meters, no light beyond it
---@field Falloff number Point: how fast the light fades towards Radius (higher = faster)
---@field Type number LightType
---@field FollowSun boolean Directional: shines from the active Environment's sun instead of the entity's rotation
---@field InnerAngle number Spot: half angle in degrees of the full intensity core
---@field OuterAngle number Spot: half angle in degrees where the light reaches 0
---@field CastShadows boolean Point/spot: may get a local shadow (desktop Full PBR, RenderSettings.LocalShadows.MaxShadowedLights)
---@field ShadowBias number Scales the local shadow normal bias of this light
---@field AffectsGI boolean Point/spot: the real-time GI bounces its light (true by default). Turn it off for short lived lights like muzzle flashes, they keep the GI's rays busy
local LightComponent = {}

--- Sky (sun, moon, stars, clouds), sun position and ambient light of the scene. The first active one is used.
--- Animating Elevation/Azimuth is cheap: a day and night cycle is one line in OnUpdate.
---@class EnvironmentComponent
---@field Active boolean
---@field Elevation number Sun height above the horizon in degrees (0 = sunset, 90 = noon, below 0 = night)
---@field Azimuth number Sun compass direction in degrees
---@field Haze number 1 = clear sky, higher = hazier: a wider glow around the sun, a more orange low sun
---@field Exposure number Brightness of the visible sky
---@field SunIntensity number Brightness of the sun disk
---@field EnableSunDisk boolean Draws the sun in the sky
---@field SunSize number Radius of the sun's disk in degrees
---@field SunGlow number Strength of the glare around the sun
---@field SunLightFromSky boolean FollowSun lights take the sunlight's color, and shine from the moon at night
---@field StarIntensity number Brightness of the stars (at night)
---@field MoonIntensity number Brightness of the moon and its light (at night)
---@field MoonSize number Radius of the moon in degrees
---@field MoonOppositeSun boolean A full moon opposite the sun. Off: placed by MoonElevation/MoonAzimuth
---@field MoonElevation number Moon height above the horizon in degrees (MoonOppositeSun off)
---@field MoonAzimuth number Moon compass direction in degrees (MoonOppositeSun off)
---@field Clouds boolean Draws clouds
---@field CloudCoverage number 0 = clear sky, 1 = overcast
---@field CloudDensity number How thick and opaque the clouds are
---@field CloudSize number Higher = bigger clouds
---@field CloudSpeed number Wind speed (0 = still)
---@field CloudDirection number Compass direction the wind blows to, in degrees
---@field Fog boolean Hides the distance, on 3D geometry, the sky and particles (world space sprites and text stay clear)
---@field FogDensity number Per meter at FogHeight: at 0.02 half of what is 35 meters away is gone
---@field FogHeight number World height FogDensity is measured at
---@field FogHeightFalloff number How fast it thins out above FogHeight (0 = the same everywhere, the sky is gone too)
---@field FogStart number Meters around the camera without fog
---@field FogMaxOpacity number 0 - 1, below 1 the sky and far mountains stay visible
---@field FogColorFromSky boolean The color of the horizon, following the time of day
---@field FogColor Vec3 Its color when FogColorFromSky is off
---@field FogSunGlow number How much brighter the fog is toward the sun
---@field AmbientFromSky boolean Diffuse ambient from the sky instead of SkyAmbient/HorizonAmbient (needs Reflections enabled)
---@field SkyLightIntensity number Scales the sky's diffuse light (AmbientFromSky), apart from the visible sky's Exposure
---@field SkyAmbient Vec3 Ambient color from above (when AmbientFromSky is off)
---@field HorizonAmbient Vec3 Ambient color from the sides
---@field GroundAmbient Vec3 Ambient color from below
local EnvironmentComponent = {}

--- Directional light shadows (cascaded shadow maps). The most expensive feature on phones: fewer cascades first.
---@class ShadowSettings
---@field Enable boolean
---@field Quality number Read-only, ShadowQuality. Use ApplyQualityPreset() to change it.
---@field CascadeCount integer 1 - 3, every cascade draws its casters again
---@field Resolution integer Per cascade: 512, 1024, 2048 or 4096
---@field FilterSize integer Tent PCF width: 3, 5 or 7
---@field DitheredBlend boolean Cascade blend picks one cascade per pixel (noise) instead of sampling both (cheaper)
---@field Distance number View distance the cascades cover
---@field FadeRange number Fraction of Distance over which shadows fade out
---@field CascadeSplitLambda number 0 = uniform splits, 1 = logarithmic
---@field CascadeBlend number Fraction of each cascade blended into the next one, hides the resolution jump
---@field ShowCascades boolean Debug tint, not saved
---@field NormalBias number Receiver offset along its normal in shadow texels: raise it against shadow acne
---@field DepthBiasConstant number Caster depth bias: raise it against acne, lower it if shadows detach from objects
---@field DepthBiasClamp number
---@field DepthBiasSlope number Extra depth bias on surfaces at grazing angles to the light
local ShadowSettings = {}
--- Sets Quality and the knobs it drives (cascades, resolution, filter, dithered blend)
---@param quality number ShadowQuality
function ShadowSettings:ApplyQualityPreset(quality) end

--- Screen space ambient occlusion (darkens creases and contact areas).
---@class AmbientOcclusionSettings
---@field Enable boolean
---@field Quality number Read-only, AOQuality. Use ApplyQualityPreset() to change it.
---@field ResolutionScale number 0.25 - 1, AO target size relative to the scene
---@field SliceCount integer Directions sampled per pixel (cost scales with SliceCount * StepsPerSlice)
---@field StepsPerSlice integer Samples per direction
---@field BlurRadius integer In AO texels, 0 = no blur
---@field AccurateNormals boolean 4 tap normal reconstruction instead of screen space derivatives
---@field Radius number World space
---@field Intensity number Final visibility power (higher = darker)
---@field FalloffRange number Fraction of Radius over which occluders fade out
---@field MaxDistance number AO fades out completely at this view distance
---@field BlurSharpness number Higher keeps edges sharper
local AmbientOcclusionSettings = {}
--- Sets Quality and the knobs it drives (resolution, slices, steps, blur, normals)
---@param quality number AOQuality
function AmbientOcclusionSettings:ApplyQualityPreset(quality) end

--- Glow around bright (HDR) pixels.
---@class BloomSettings
---@field Enable boolean
---@field Quality number Read-only, BloomQuality. Use ApplyQualityPreset() to change it.
---@field UseCompute boolean Compute shader path, falls back to fragment shaders without compute support
---@field MipCount integer 2 - 8, more = a wider glow
---@field HighQualityFilter boolean 13 tap downsample + 9 tap tent upsample, otherwise the cheaper dual filter
---@field AntiFlicker boolean Stops tiny bright highlights from flickering
---@field HighQualityComposite boolean 9 tap tent when upscaling the bloom in post-processing
---@field Threshold number Linear HDR brightness where bloom starts
---@field Knee number Soft threshold, fraction of Threshold
---@field Intensity number 0 skips bloom entirely
---@field Scatter number How far the glow spreads (0..1)
---@field ClampValue number Max HDR value fed into bloom
---@field Tint Vec3 Color multiplier of the glow
local BloomSettings = {}
--- Sets Quality and the knobs it drives (compute path, mip count, filters)
---@param quality number BloomQuality
function BloomSettings:ApplyQualityPreset(quality) end

--- Full screen effects applied after the scene (at full resolution).
---@class PostProcessSettings
---@field VignetteIntensity number Darkening towards the screen edges, 0 = off
---@field VignetteSoftness number Width of the vignette's gradient
---@field Grain number Film grain amount, 0 = off
---@field Tonemapper number Tonemapper: HDR -> display curve. Full PBR only (the Mobile shading model always uses ACES)
---@field Exposure number Stops (EV) applied before tonemapping, +1 doubles the light. Full PBR only
---@field ShowAOOnly boolean Debug view, not saved
local PostProcessSettings = {}

--- The look of the film over the finished scene (not the UI), works with both shading models. Cheap to animate from a script.
---@class ColorGradingSettings
---@field Enable boolean
---@field Temperature number -100 (blue, cold) to 100 (orange, warm)
---@field Tint number -100 (green) to 100 (magenta)
---@field Filter Vec3 Multiplies the colors, 1, 1, 1 = unchanged
---@field Saturation number 0 = black and white, 1 = unchanged
---@field Contrast number Around mid grey, 1 = unchanged
---@field Lift Vec3 Added to the shadows, 0, 0, 0 = unchanged
---@field Gamma Vec3 Midtones, higher = brighter, 1, 1, 1 = unchanged
---@field Gain Vec3 Scales the highlights, 1, 1, 1 = unchanged
local ColorGradingSettings = {}

--- Environment lighting: the sky captured into a cube map, prefiltered for reflections and convolved for the sky's diffuse light.
--- Rebuilt only when the sky or the ambient colors change
---@class ReflectionSettings
---@field Enable boolean Off: the ambient colors light the scene, no environment map
---@field Resolution integer Face size of the environment map: 32, 64, 128 or 256
---@field Intensity number Scales the reflections (not the sky's diffuse light)
---@field TimeSliced boolean Spreads a rebuild over 8 frames (a moving sun costs a slice per frame) instead of one
local ReflectionSettings = {}

--- Anti-aliasing of the 3D scene (desktop only, ignored on phones).
---@class AntiAliasingSettings
---@field Mode number AntiAliasingMode
---@field EdgeThreshold number 0.05 - 0.2, brightness step that counts as an edge (lower smooths fainter edges, costs more)
local AntiAliasingSettings = {}

--- Shadows of point and spot lights with CastShadows (desktop + Full PBR only).
---@class LocalShadowSettings
---@field MaxShadowedLights integer 0 - 8, the largest lights on screen first
---@field AtlasResolution integer 1024, 2048, 4096 or 8192
---@field UpdatesPerFrame integer Cached shadows redrawn per frame at most (only lights that moved or have moving objects in range)
---@field FilterSize integer 1 (hard), 3 or 5 (tent PCF)
---@field NormalBias number In shadow texels
---@field DepthBiasConstant number
---@field DepthBiasSlope number
local LocalShadowSettings = {}

--- CPU occlusion culling against the meshes marked Occluder.
---@class OcclusionSettings
---@field Enable boolean
---@field BufferWidth integer 128 - 512, width of the occlusion depth buffer
---@field MaxOccluders integer Occluders rasterized per frame, the largest on screen first
---@field ShowBuffer boolean Debug: shows the buffer in the Editor's Diagnostics panel (not saved)
local OcclusionSettings = {}

--- Real-time global illumination (desktop, Full PBR): the scene's GIVolumeC fills with light probes that learn the bounced light.
--- How many probes and rays is the device's budget, Renderer.SetGIQuality.
---@class GISettings
---@field Enable boolean
---@field ShowIrradiance boolean Debug: surfaces show only their ambient light (probes, or the sky outside the volume), not saved
---@field ShowProbes boolean Debug: draws the probes as balls lit by what they learned (pink = inside geometry), not saved
local GISettings = {}

--- Mesh LODs: cooked meshes carry simpler copies of their parts, each part draws the simplest one whose difference to full detail
--- covers at most MaxPixelError pixels on screen (shadows draw the same one).
---@class LodSettings
---@field Enable boolean
---@field MaxPixelError number 0.25 - 8 pixels (Desktop 1, Mobile 2): larger switches to simpler copies sooner
---@field MinPixelSize number 0 - 16 pixels (Desktop 1, Mobile 2): parts narrower than this on screen are not drawn, nor their shadows. 0 = off
---@field ForceLod integer Debug: -1 = picked by distance, 0 = always full detail, 1 - 3 = always that copy (or the simplest a part has), not saved
local LodSettings = {}

--- One profile of a RendererSettingsComponent. Nested settings are references: profile.Bloom.Intensity = 2 edits the component,
--- the Renderer applies the change the next frame
---@class RenderSettings
---@field RenderScale number 0.5 - 1, resolution of the 3D scene (UI and post-processing stay at full resolution)
---@field MaxLights integer Lights used per frame (directional first, then the nearest point/spot lights): at most 64 under Mobile shading, 1024 under Full PBR (clustered)
---@field ClusterDistance number Full PBR: meters the light clusters' depth slices cover (10 - 2000, default 150), farther pixels share the last slice
---@field ShowClusters boolean Debug: a heat map of the lights per cluster (Full PBR), not saved
---@field Shading number ShadingModel of the main pass. FULL_PBR (Desktop default) only renders on desktop, the Mobile profile always uses MOBILE
---@field MaxParticles integer Live particle budget of the whole scene
---@field EmissionQuality number 0.1 - 1, scales every emission rate and burst count (fewer particles on weak devices)
---@field MaxSkinMatrices integer Joint budget of every animated mesh in a frame
---@field Shadows ShadowSettings
---@field AO AmbientOcclusionSettings
---@field Bloom BloomSettings
---@field PostProcess PostProcessSettings
---@field ColorGrading ColorGradingSettings
---@field AntiAliasing AntiAliasingSettings
---@field LocalShadows LocalShadowSettings
---@field Occlusion OcclusionSettings
---@field Reflections ReflectionSettings
---@field GI GISettings
---@field Lod LodSettings
local RenderSettings = {}

--- Render settings of the scene, one profile per platform (Android: Mobile, Windows: Desktop). The first active one in the scene is used
---   local s = Scene.FindEntity("Environment").RendererSettingsC:GetCurrentProfile()
---   s.Shadows:ApplyQualityPreset(ShadowQuality.LOW); s.RenderScale = 0.7
--- Changes made at runtime are not saved: store the player's choice with Storage and apply it on start.
---@class RendererSettingsComponent
---@field Active boolean
---@field Desktop RenderSettings Used on Windows
---@field Mobile RenderSettings Used on Android
local RendererSettingsComponent = {}
--- The profile this platform renders with (in the Editor: the one being previewed). Use it for in-game graphics options
---@return RenderSettings
function RendererSettingsComponent:GetCurrentProfile() end
--- Puts a profile back to the engine defaults of that platform
---@param profile number RenderProfile
function RendererSettingsComponent:ResetProfile(profile) end

--- A physics body (Jolt). Needs a collider component on the same entity. Only exists while the scene runs (Play mode):
--- in edit mode the functions do nothing and the getters return zero.
--- Settings apply to the live body when written (a STATIC body turned DYNAMIC/KINEMATIC is recreated at the end of the frame).
--- Moving the entity's Transform moves the body too (a teleport for dynamic bodies, a kinematic move for kinematic ones).
--- Apply forces in OnFixedUpdate, impulses and velocity changes anywhere.
---@class RigidbodyComponent
---@field Active boolean Off destroys the body (and its joints), on creates it again
---@field Type number RigidbodyType
---@field Layer integer Physics layer (0-15, Physics.GetLayer)
---@field Mass number Kilograms (dynamic bodies)
---@field Interpolate boolean Smooths the drawn position between physics steps (players, cameras follow targets)
---@field UseGravity boolean
---@field GravityScale number Multiplies the world gravity for this body (0.5 = floaty, -1 = falls up)
---@field IsSensor boolean Detects overlaps (OnTriggerEnter/Exit) without colliding
---@field ContinuousCollision boolean Stops fast bodies (bullets) from passing through thin colliders, costs more
---@field AllowSleeping boolean Resting bodies stop simulating until touched: keep it on unless the body must react to SetGravity at once
---@field FreezePositionX boolean Locks movement along X (dynamic bodies): 2D style games lock Z
---@field FreezePositionY boolean
---@field FreezePositionZ boolean
---@field FreezeRotationX boolean Locks rotation around X (FreezeRotationX + Z keeps a body upright)
---@field FreezeRotationY boolean
---@field FreezeRotationZ boolean
---@field LinearDamping number Slows movement over time (air drag)
---@field AngularDamping number Slows spinning over time
---@field Friction number 0 = ice, 1 = rubber
---@field Bounciness number 0 = no bounce, 1 = bounces back at full speed
---@field MaxLinearVelocity number Speed cap in m/s
---@field MaxAngularVelocity number Spin cap in radians per second
local RigidbodyComponent = {}
--- Whether the live body exists (Play mode, Active, a collider on the entity).
---@return boolean
function RigidbodyComponent:HasBody() end
--- Pushes the body continuously (newtons, mass matters). Call it every step from OnFixedUpdate.
---@param force Vec3
function RigidbodyComponent:AddForce(force) end
--- Force applied at a world point: also spins the body (wind on a sail, thrusters off center).
---@param force Vec3
---@param point Vec3 World position
function RigidbodyComponent:AddForceAtPosition(force, point) end
--- Instant kick (velocity change * mass): jumps, explosions, hits. Call it once.
---   rb:AddImpulse(Math.Vec3.new(0, 5 * rb.Mass, 0))
---@param impulse Vec3
function RigidbodyComponent:AddImpulse(impulse) end
--- Instant kick at a world point: also spins the body (a bullet hitting a crate's corner).
---@param impulse Vec3
---@param point Vec3 World position
function RigidbodyComponent:AddImpulseAtPosition(impulse, point) end
--- Sets the velocity directly (meters per second, world space).
---@param vel Vec3
function RigidbodyComponent:SetLinearVelocity(vel) end
--- Current velocity in meters per second (world space). Pass a Vec3 to fill it instead of allocating one.
---@param out? Vec3
---@return Vec3
function RigidbodyComponent:GetLinearVelocity(out) end
--- Velocity of a world point of the body (spin included): what a passenger standing there moves with.
---@param point Vec3
---@return Vec3
function RigidbodyComponent:GetPointVelocity(point) end
--- Spins the body continuously (world space axis * strength). Call it every step from OnFixedUpdate.
---@param torque Vec3
function RigidbodyComponent:AddTorque(torque) end
--- Instant spin kick (world space axis * strength). Call it once.
---@param impulse Vec3
function RigidbodyComponent:AddAngularImpulse(impulse) end
--- Sets the spin directly (radians per second around each world axis).
---@param vel Vec3
function RigidbodyComponent:SetAngularVelocity(vel) end
--- Current spin in radians per second around each world axis.
---@param out? Vec3
---@return Vec3
function RigidbodyComponent:GetAngularVelocity(out) end
--- Body position after the last physics step (world space), not the interpolated transform.
---@param out? Vec3
---@return Vec3
function RigidbodyComponent:GetPosition(out) end
--- Body rotation after the last physics step (world space, Euler degrees).
---@param out? Vec3
---@return Vec3
function RigidbodyComponent:GetRotation(out) end
--- Moves the body and the transform there now (world space), without blending from the old place: respawns, portals.
--- Velocities are kept, zero them with SetLinearVelocity for a clean respawn. False without a body.
---@param position Vec3
---@param rotation? Vec3 Euler degrees, the rotation is kept when omitted
---@return boolean
function RigidbodyComponent:Teleport(position, rotation) end
--- KINEMATIC bodies: reach this world position in the next physics step, pushing dynamic bodies in the way (moving platforms, doors).
--- Call it from OnFixedUpdate for smooth motion. False on other body types.
---@param position Vec3
---@return boolean
function RigidbodyComponent:MovePosition(position) end
--- KINEMATIC bodies: reach this world rotation (Euler degrees) in the next physics step.
---@param rotation Vec3
---@return boolean
function RigidbodyComponent:MoveRotation(rotation) end
--- Puts the body to sleep: it stops simulating until something touches it.
function RigidbodyComponent:Sleep() end
--- Wakes a sleeping body.
function RigidbodyComponent:WakeUp() end
---@return boolean
function RigidbodyComponent:IsSleeping() end

-- Colliders give a Rigidbody its shape, scaled by the entity's Scale. Up to one of each per entity, combined into one body.
-- Writing a size, Offset, Rotation or Active rebuilds the running body's shape at the end of the frame.

--- Box shape.
---@class BoxColliderComponent
---@field Active boolean
---@field ShowCollider boolean Draws the shape in the Editor's Scene view
---@field HalfExtents Vec3 Half the box size on each axis (0.5 = a 1 meter cube)
---@field Offset Vec3 Shape center from the entity origin (local space, scaled)
---@field Rotation Vec3 Shape rotation in Euler degrees
local BoxColliderComponent = {}

--- Sphere shape (scaled by the largest Scale axis).
---@class SphereColliderComponent
---@field Active boolean
---@field ShowCollider boolean Draws the shape in the Editor's Scene view
---@field Radius number
---@field Offset Vec3 Shape center from the entity origin (local space, scaled)
local SphereColliderComponent = {}

--- Capsule along Y.
---@class CapsuleColliderComponent
---@field Active boolean
---@field ShowCollider boolean Draws the shape in the Editor's Scene view
---@field Height number Total height, the rounded ends included
---@field Radius number
---@field Offset Vec3 Shape center from the entity origin (local space, scaled)
---@field Rotation Vec3 Shape rotation in Euler degrees
local CapsuleColliderComponent = {}

--- Cylinder along Y.
---@class CylinderColliderComponent
---@field Active boolean
---@field ShowCollider boolean Draws the shape in the Editor's Scene view
---@field Height number Total height
---@field Radius number
---@field Offset Vec3 Shape center from the entity origin (local space, scaled)
---@field Rotation Vec3 Shape rotation in Euler degrees
local CylinderColliderComponent = {}

--- Convex hull of the entity's mesh (MeshC): fits props closely, works on dynamic bodies.
---@class ConvexColliderComponent
---@field Active boolean
---@field ShowCollider boolean Draws the shape in the Editor's Scene view
---@field LocalOffset Vec3 Shape offset from the entity
---@field LocalRotation Vec3 Shape rotation in Euler degrees
local ConvexColliderComponent = {}

--- Exact triangles of the entity's mesh (MeshC): level geometry. Use it on static or kinematic bodies, prefer simple shapes for moving ones.
---@class MeshColliderComponent
---@field Active boolean
---@field ShowCollider boolean Draws the shape in the Editor's Scene view
---@field LocalOffset Vec3 Shape offset from the entity
---@field LocalRotation Vec3 Shape rotation in Euler degrees
local MeshColliderComponent = {}

--- A capsule character (Jolt CharacterVirtual): walks slopes up to MaxSlopeAngle, climbs steps, rides moving platforms and pushes
--- dynamic bodies. Not a Rigidbody (don't put both on one entity) and not rotated by physics: turn the entity yourself.
--- Drive it every frame with Move (horizontal velocity) and Jump; gravity is applied for you. Exists in Play mode only.
---   function OnUpdate(entity, dt)
---       local cc = entity.CharacterControllerC
---       local x = (Input.IsKeyPressed(Key.D) and 1 or 0) - (Input.IsKeyPressed(Key.A) and 1 or 0)
---       local z = (Input.IsKeyPressed(Key.S) and 1 or 0) - (Input.IsKeyPressed(Key.W) and 1 or 0)
---       cc:Move(Math.Vec3.new(x * 5, 0, z * 5))
---       if Input.WasKeyPressed(Key.Space) then cc:Jump(1.2) end
---   end
---@class CharacterControllerComponent
---@field Active boolean Inactive characters don't move
---@field Radius number Capsule radius (the shape is rebuilt at the end of the frame, kept when the new one would overlap the world)
---@field Height number Total capsule height, caps included
---@field Center Vec3 Capsule center from the entity origin (Height / 2 up = origin at the feet)
---@field SkinWidth number Distance kept from the world
---@field Layer integer Physics layer (0-15)
---@field MaxSlopeAngle number Degrees: steeper ground is STEEP and the character slides down
---@field Mass number Kilograms, pushes down on what it stands on
---@field PushStrength number Max force (N) it pushes dynamic bodies with
---@field StepHeight number Stairs and ledges up to this height are walked up
---@field StickToGround number Snaps down this far when walking off a step or down a slope
---@field GravityScale number Multiplies the world gravity for the character
---@field Interpolate boolean Smooths the drawn position between physics steps
---@field InnerBody boolean Read only: a body follows the character, so raycasts, triggers and other characters see it
local CharacterControllerComponent = {}
--- Whether the live character exists (Play mode).
---@return boolean
function CharacterControllerComponent:IsValid() end
--- Horizontal velocity in m/s (world space, y ignored), kept until the next Move: call it every frame with the input. Move(Vec3.new(0,0,0)) stops.
---@param velocity Vec3
function CharacterControllerComponent:Move(velocity) end
--- Jumps 'height' meters high on the next physics step. Only when GROUNDED: returns false (and does nothing) otherwise.
---@param height number
---@return boolean
function CharacterControllerComponent:Jump(height) end
---@return boolean
function CharacterControllerComponent:IsGrounded() end
---@return number CharacterGroundState
function CharacterControllerComponent:GetGroundState() end
--- Normal of the ground under the character (up when in the air).
---@param out? Vec3
---@return Vec3
function CharacterControllerComponent:GetGroundNormal(out) end
--- The entity the character stands on, nil in the air or on something without an entity.
---@return Entity|nil
function CharacterControllerComponent:GetGroundEntity() end
--- Velocity after the last physics step (m/s, world space).
---@param out? Vec3
---@return Vec3
function CharacterControllerComponent:GetVelocity(out) end
--- Replaces the whole velocity once on the next step (knockback, launch pads); gravity and Move take over after.
---@param velocity Vec3
function CharacterControllerComponent:SetVelocity(velocity) end
--- Moves the character and the transform there now (world space). False without a live character.
---@param position Vec3
---@return boolean
function CharacterControllerComponent:Teleport(position) end
--- Resizes the capsule now (crouch/stand). False, and nothing changes, when the new capsule would overlap the world (standing up under a ceiling).
---   cc:SetShape(0.3, 1.0, Math.Vec3.new(0, 0.5, 0))   -- crouch: center at half the height keeps the feet on the ground
---@param radius number
---@param height number
---@param center? Vec3 New Center, the current one when omitted
---@return boolean
function CharacterControllerComponent:SetShape(radius, height, center) end

--- Simulates the entity's mesh (or one material slot of it, a character's cape) as cloth. Pinned vertices follow the mesh and its animation.
--- It reacts to bodies and characters, raycasts and characters go through it. Every field works at runtime.
--- Changing the pins, MaxDistance, BackStop, Stretch, Shear, Bend, Mass or MaterialSlot rebuilds the cloth: not for every frame. The others are cheap.
---   entity.ClothC.Wind = Math.Vec3.new(6, 0, 1)
---@class ClothComponent
---@field Active boolean Inactive: the mesh is drawn as it is
---@field MaterialSlot integer Only the parts of the mesh with this material slot are cloth, -1 = the whole mesh
---@field PinMode number ClothPinMode
---@field PinAmount number Edge modes: the part of the mesh that is held, from the edge (0 to 1)
---@field MaxDistance number Meters a vertex may move away from the mesh, 0 = no limit
---@field BackStop number Meters a vertex may move against the mesh's normals (keeps a cape out of the back), 0 = off
---@field Stretch number Stiffness 0 to 1
---@field Shear number Stiffness 0 to 1
---@field Bend number Stiffness 0 to 1
---@field Mass number Kilograms, the whole cloth
---@field Damping number
---@field Friction number
---@field GravityScale number
---@field Wind Vec3 m/s in world space. Assign a whole vector
---@field Turbulence number Gusts, relative to the wind's speed
---@field Iterations integer Solver iterations per step: more is stiffer and costs more
---@field Thickness number Meters kept from what it touches
---@field Layer integer Physics layer (0-15)
---@field PushesBodies boolean It also pushes the dynamic bodies it touches
local ClothComponent = {}
--- Whether it is simulated: from the first frame after its mesh is there, false over the cloth budget (Project Settings).
---@return boolean
function ClothComponent:IsValid() end
--- At rest, or frozen because it has been out of view: both cost nothing.
---@return boolean
function ClothComponent:IsSleeping() end
--- Pushes the vertices within 'radius' of a world position, less toward its border: shots, explosions, a hand.
---   cloth:AddImpulse(hit.Point, 0.5, direction * 2)
---@param point Vec3
---@param radius number
---@param impulse Vec3 N*s, shared by the vertices in reach
function ClothComponent:AddImpulse(point, radius, impulse) end
--- Lets go of every pin: it falls and no longer follows its entity. Reset attaches it again.
function ClothComponent:Detach() end
--- Back to the mesh's shape at rest. Teleports further than 2 m in a frame do it on their own.
function ClothComponent:Reset() end

--- Constraints between this entity's Rigidbody and other bodies (or the world), set up in the Inspector.
--- Joints are created with the bodies at Play start, from where the parts are placed.
---@class JointComponent
---@field Active boolean Read only at runtime
local JointComponent = {}
---@return integer
function JointComponent:GetJointCount() end
--- A handle to a joint by name or 1-based index, nil when there is none. Cache it in OnCreate.
---   local door = entity.JointC:GetJoint("Hinge")
---@param nameOrIndex string|integer
---@return Joint|nil
function JointComponent:GetJoint(nameOrIndex) end

--- Handle to one joint of a JointComponent (JointComponent:GetJoint). Units: HINGE in degrees, SLIDER/DISTANCE in meters.
---@class Joint
local Joint = {}
--- Whether the live constraint exists (Play mode, both bodies created, not broken).
---@return boolean
function Joint:IsValid() end
--- Broke from BreakForce/BreakTorque or Break(): gone for this play session.
---@return boolean
function Joint:IsBroken() end
---@return string
function Joint:GetName() end
---@return number JointType
function Joint:GetType() end
---@return Entity|nil
function Joint:GetOwner() end
--- The connected entity, nil when the joint holds the body to the world.
---@return Entity|nil
function Joint:GetConnected() end
---@return boolean
function Joint:IsEnabled() end
--- A disabled joint stops holding until enabled again.
---@param enabled boolean
function Joint:SetEnabled(enabled) end
--- HINGE: degrees ([-180, 0] / [0, 180]), SLIDER: meters from where it was created, DISTANCE: min/max length.
---@param min number
---@param max number
function Joint:SetLimits(min, max) end
function Joint:DisableLimits() end
--- Softens the limits (and a POSITION motor): frequency in Hz (0 = rigid), damping ratio (0.5 to 1).
---@param frequency number
---@param damping number
function Joint:SetSpring(frequency, damping) end
--- HINGE/SLIDER motor. VELOCITY: target in deg/s or m/s, POSITION: target angle/position. JointMotorMode.OFF stops driving.
---   door:SetMotor(JointMotorMode.POSITION, 90)
---@param mode number JointMotorMode
---@param target? number
function Joint:SetMotor(mode, target) end
---@param target number
function Joint:SetMotorTarget(target) end
--- Strength of the motor: N for sliders, N*m for hinges.
---@param force number
function Joint:SetMaxMotorForce(force) end
--- HINGE angle (degrees), SLIDER position or DISTANCE length (meters) right now. 0 for other types.
---@return number
function Joint:GetValue() end
--- Breaks the joint for this play session, OnJointBreak runs next frame.
function Joint:Break() end

---@class ScriptComponent
---@field Active boolean Turns every script of the entity off (OnDisable) and on (OnEnable)
---@field Count integer Number of scripts on the entity
local ScriptComponent = {}
--- Adds a script asset (Assets-relative path, "Scripts/Enemy.lua"). It starts at the beginning of the next frame (OnCreate, OnEnable).
--- Returns false (and logs a warning) when the path is not a script asset.
---@param scriptAssetPath string
---@return boolean
function ScriptComponent:AddScript(scriptAssetPath) end
--- Same as AddScript (kept for older scripts).
---@param scriptAssetPath string
---@return boolean
function ScriptComponent:SetScript(scriptAssetPath) end
--- Whether the entity runs a script with this name (scripts added this frame count from the next one).
--- name: the script's file name without extension, e.g. "Player" for Scripts/Player.lua
---@param name string
---@return boolean
function ScriptComponent:HasScript(name) end
--- Whether the named script is enabled (false when the entity has no such script).
---@param name string
---@return boolean
function ScriptComponent:IsScriptActive(name) end
--- Enables or disables one script. OnDisable / OnEnable run when the scene loop reaches that script: this frame if it
--- comes after the caller, else the next. Returns false when the entity has no such script.
---@param name string
---@param active boolean
---@return boolean
function ScriptComponent:SetScriptActive(name, active) end

--- World space text drawn at the entity's transform (labels, damage numbers). For HUDs use a UI canvas.
---@class TextComponent
---@field Active boolean Inactive text is not drawn
---@field Text string
---@field Color Vec4 r, g, b, a
---@field MaxWidth number Wraps lines at this width, 0 = no wrapping
---@field LetterSpacing number Extra space between characters
---@field Alignment number TextAlignment
---@field VerticalAlignment number TextVerticalAlignment
---@field LineSpacing number Extra space between lines
---@field ShadowEnabled boolean Draws a drop shadow behind the text
---@field ShadowColor Vec4
---@field ShadowOffset Vec2
local TextComponent = {}

--- A screen space UI canvas: draws a UI Layout (made in the UI Editor) and/or a SetUIRoot tree, optionally driven by a script.
---@class UICanvasComponent
---@field Active boolean
---@field ShowCanvas boolean Draws the canvas (false hides it and its input)
---@field SortOrder integer Higher draws on top and receives input first
---@field ScriptAsset any The canvas script asset (set in the Inspector, not useful from Lua)
local UICanvasComponent = {}

--- Finds a widget of this canvas by name (UI Layout made in the UI Editor, or the SetUIRoot tree), returns the concrete type or nil.
--- Logs a warning when nothing has that name. Find widgets once (OnCreate) and keep them in locals.
--- Example: entity.UICanvasC:FindWidget("PlayButton"):OnClick(function(self) Log.Info(self.Name) end)
---@param name string
---@return UIWidget|UIButton|UIText|UIImage|UIImageButton|UIProgressBar|UIToggle|UISlider|UIJoystick|UIScrollView|UIListView|UILayoutGroup|UIInputField|UIDropdown|UIModal|UITabView|UISpinner|UISafeArea|nil
function UICanvasComponent:FindWidget(name) end

--- Topmost interactable widget of this canvas at a window position (e.g. a touch position), or nil.
---@param x number
---@param y number
---@return UIWidget|UIButton|UIText|UIImage|UIImageButton|UIProgressBar|UIToggle|UISlider|UIJoystick|UIScrollView|UIListView|UILayoutGroup|UIInputField|UIDropdown|UIModal|UITabView|UISpinner|UISafeArea|nil
function UICanvasComponent:WidgetAt(x, y) end

--- Window position -> canvas units (the units widget Offset/Size are authored in, (0,0) = top left).
---@param x number
---@param y number
---@return Vec2
function UICanvasComponent:ScreenToCanvas(x, y) end

--- Visible canvas size in canvas units (the height matches the reference resolution when matching height).
---@return Vec2
function UICanvasComponent:GetCanvasSize() end

--- World position -> canvas units + whether it is on screen, to place a widget over an object (a name tag, a quest marker).
---   local pos, visible = canvas.UICanvasC:WorldToCanvas(npc.TransformC.Position + Math.Vec3.new(0, 2.2, 0))
---   marker.Visible = visible
---   if visible then marker.Offset = pos end
---@param position Vec3
---@return Vec2|nil
---@return boolean visible
function UICanvasComponent:WorldToCanvas(position) end

--- Plays an audio clip from the entity. Its fields are read every frame while the scene runs: change Volume, Pitch, Bus, ... directly.
--- Play/Stop/Seek right after the entity was created (or the clip set) are kept until the sound exists next frame.
---   local src = entity.AudioSourceC
---   src:Play(0.5)          -- fade in over 0.5 s
---   src:FadeTo(0, 2)       -- fade out over 2 s (Volume becomes 0)
---@class AudioSourceComponent
---@field Active boolean Inactive sources stop
---@field Volume number 0 = silent, 1 = the clip's own volume (up to 2)
---@field Pitch number Playback speed and pitch, 1 = normal, 2 = an octave up
---@field Loop boolean
---@field Pan number 2D sounds: -1 left .. 1 right
---@field Bus string Mixer bus name ("SFX" by default, Audio Mixer panel). An unknown name is ignored with a warning
---@field Priority integer 0..255, 128 default. At the voice limit the lowest priority (then the quietest) sound gives its voice up
---@field FadeInSeconds number PlayOnAwake and Play() without a fade ramp up over this long
---@field PlayOnAwake boolean Starts playing when the scene starts (or the entity is created)
---@field IsSpatialized boolean 3D sound: panned and attenuated by the entity's position relative to the scene's Audio Listener
---@field IsStreaming boolean Decodes while playing (music, long clips) instead of decoding once into memory (short effects)
---@field IsPlaying boolean Read-only. Playing, about to (Play this frame) or virtual (no voice right now, keeps its time)
---@field IsVirtual boolean Read-only. Lost its voice to more important sounds (or is too far to hear): resumes in place once audible again
---@field Time number Read-only. Seconds into the clip
---@field Length number Read-only. The clip's length in seconds (0 before the sound exists)
---@field MinDistance number Spatialized: full volume closer than this
---@field MaxDistance number Spatialized: no further attenuation beyond this
---@field Attenuation integer AttenuationModel enum value.
local AudioSourceComponent = {}
--- Starts playback from the start (or resumes a paused sound).
---@param fadeSeconds? number FadeInSeconds by default
function AudioSourceComponent:Play(fadeSeconds) end
--- Stops playback.
---@param fadeSeconds? number 0 = at once
function AudioSourceComponent:Stop(fadeSeconds) end
--- Pauses at the current position, Resume (or Play) continues from there.
function AudioSourceComponent:Pause() end
function AudioSourceComponent:Resume() end
--- Fades the volume to a value (Volume is set to it right away, the sound follows over 'seconds').
---@param volume number
---@param seconds number
function AudioSourceComponent:FadeTo(volume, seconds) end
--- Seeks to a time in seconds.
---@param time number
function AudioSourceComponent:Seek(time) end
--- A one-shot with this source's bus, priority, volume, pitch and 3D settings at its position: overlapping hits from one emitter.
---@param path? string Another clip, the source's own clip by default
---@param volumeScale? number Multiplies the source's Volume
---@return integer|nil handle For Audio.Stop/IsPlaying/SetVolume
function AudioSourceComponent:PlayOneShot(path, volumeScale) end
--- Loads and assigns an audio clip from an Assets-relative path ("Audio/Jump.wav"). The sound is rebuilt with the new clip on the next frame
--- (and keeps playing if it was).
---@param audioAssetPath string
function AudioSourceComponent:SetAudioClip(audioAssetPath) end

--- Options of AnimatorComponent:Play, all optional. Keep the table and reuse it.
---@class AnimatorPlayOptions
---@field Fade? number Seconds of crossfade from what is on screen, 0 (default) = instant
---@field Restart? boolean From its start again, also while it already plays
---@field Loop? boolean For this clip only, without it the animator's Loop decides
---@field Speed? number For this clip only, 1 = normal. Negative: starts at the end and plays backwards

--- Plays the animation clips of the entity's mesh (a glTF with a skin or animated nodes). Needs a MeshC on the same entity.
--- Clips come from the mesh itself and from up to 4 clip sources set in the Inspector (other animated meshes with the same joint names).
---   local anim = entity.AnimatorC
---   anim:Play("Run", 0.2)       -- crossfade over 0.2 s, fine to call every frame
---   anim:Play("Hit", 0.1, true) -- from its start again, also while it plays: a second hit right after the first
---   anim:Play("Attack", ATTACK) -- options in a table made once: local ATTACK = { Fade = 0.1, Restart = true, Loop = false }
--- Events placed on a clip in the Inspector (Animator > Events) call OnAnimationEvent(entity, event, clip) when it plays past them. It runs in
--- the scripts of the animator's entity, or of the closest parent that has the function. Only the clip that plays fires them, not one that
--- fades out: an attack cut short never reaches its later events. SetTime jumps over events without firing them.
---   function OnAnimationEvent(entity, event, clip)
---       if event == "Hit" then DealDamage() end
---   end
---@class AnimatorComponent
---@field Active boolean Inactive animators show the rest pose.
---@field Clip string Clip played when the scene starts (PlayOnAwake), empty = the rest pose until Play().
---@field PlayOnAwake boolean
---@field Loop boolean For the clips played without a Loop option.
---@field Speed number Playback speed of everything, times a clip's own Speed option. Negative plays backwards. Fades always take their full time.
---@field AnimateOffscreen boolean false: outside the camera only the time advances (saves CPU on phones), unless something is held to its bones or an event fires.
---@field Paused boolean Freezes the pose and the clock
---@field CurrentClip string Read-only. Name of the playing clip, empty when none.
local AnimatorComponent = {}
--- Plays a clip by name, crossfading from what is on screen over fade seconds (0 or nil = instant). Playing the clip that already
--- plays only updates its Loop and Speed, unless restart is true: it then plays from its start again. Returns false when the animator
--- has no clip with that name.
---@param clip string
---@param fade number|AnimatorPlayOptions|nil Fade seconds, or a table of options
---@param restart boolean|nil
---@return boolean
function AnimatorComponent:Play(clip, fade, restart) end
--- Stops every clip, back to the rest pose.
function AnimatorComponent:Stop() end
--- True while a clip plays (a non looping clip stops at its end). With a name: true only if that clip plays.
---@param clip string|nil
---@return boolean
function AnimatorComponent:IsPlaying(clip) end
--- Whether the animator has a clip with this name (from the mesh or a clip source).
---@param clip string
---@return boolean
function AnimatorComponent:HasClip(clip) end
--- Seconds into the playing clip.
---@return number
function AnimatorComponent:GetTime() end
--- Jumps to a time in the playing clip (seconds).
---@param seconds number
function AnimatorComponent:SetTime(seconds) end
--- Length in seconds of a clip (the playing one without a name), 0 if unknown.
---@param clip string|nil
---@return number
function AnimatorComponent:GetDuration(clip) end
--- Names of every clip the animator can play. A new table each call.
---@return string[]
function AnimatorComponent:GetClipNames() end
--- Index of a joint (skeleton node) by name, -1 when not found. Available once the animator updated (from the first OnUpdate on),
--- look it up once and keep the index:
---   if hand == nil or hand < 0 then hand = anim:FindJoint("mixamorig:RightHand") end
---@param name string
---@return integer
function AnimatorComponent:FindJoint(name) end
--- World position and rotation (degrees) of a joint in the last frame's pose, nil before the first pose. joint: an index from FindJoint or a name.
--- To hold an entity to a joint use a BoneAttachmentC: placed from here it would trail the pose by a frame.
---   local position, rotation = anim:GetJointWorldTransform(hand)
---@param joint integer|string
---@return Vec3|nil position
---@return Vec3|nil rotation
function AnimatorComponent:GetJointWorldTransform(joint) end

--- Holds the entity to a bone of its parent's animated model: a sword in a hand, a lantern on a belt. The parent needs an AnimatorC,
--- the entity's own Position and Rotation are the offset from the bone. entity:GetWorldTransform() tells where it is.
---   sword:SetParent(model)
---   sword:AddBoneAttachmentC().Bone = "mixamorig:RightHand"
---@class BoneAttachmentComponent
---@field Active boolean false: an ordinary child of its parent
---@field Bone string Name of the bone (AnimatorC:FindJoint knows the same names)
local BoneAttachmentComponent = {}

--- Plays a particle effect asset (.spfx, made in the Editor's Particle Editor).
---@class ParticleSystemComponent
---@field Active boolean Inactive systems are neither simulated nor drawn.
---@field AutoPlay boolean Starts on its own when the scene runs.
---@field AutoDestroy boolean Destroys the entity once the effect finished (one-shot effects).
---@field SimulationSpeed number 1 = normal, 0.5 = slow motion (on top of the game's time scale)
---@field EmissionMultiplier number Scales every emission rate and burst.
---@field Seed integer 0 = a different random sequence every play.
---@field Culling number ParticleCullingMode enum value.
---@field IsPlaying boolean Read-only.
---@field IsPaused boolean Read-only.
---@field IsAlive boolean Read-only. Emitting or particles left.
---@field ParticleCount integer Read-only.
local ParticleSystemComponent = {}
--- Starts the effect, or resumes it when paused.
function ParticleSystemComponent:Play() end
--- Stops emitting, the live particles finish unless clear is true.
---@param clear boolean|nil
function ParticleSystemComponent:Stop(clear) end
--- Freezes the effect and its particles where they are, Play resumes.
function ParticleSystemComponent:Pause() end
--- Clears the particles and plays from the start.
function ParticleSystemComponent:Restart() end
--- Removes every live particle.
function ParticleSystemComponent:Clear() end
--- Spawns particles right away in every emitter (on the next update), works without Play().
---@param count integer
function ParticleSystemComponent:Emit(count) end
--- Loads and assigns a particle effect from an Assets-relative path (e.g. "Effects/Fire.spfx").
---@param effectAssetPath string
function ParticleSystemComponent:SetEffect(effectAssetPath) end

--- Fire-and-forget particle effects in the running scene.
---@class Particles
Particles = {}
--- Plays an effect once at a position: creates an entity with an AutoDestroy ParticleSystemC, removed when the effect finished.
--- Returns the entity (nil if the path is not a particle effect). Looping effects keep running until you stop or destroy them.
---   Particles.Play("Effects/Hit.spfx", hit.Point)
---@param effectAssetPath string
---@param position Vec3
---@param rotation Vec3|nil Degrees
---@return Entity|nil
function Particles.Play(effectAssetPath, position, rotation) end

-- ==============================================================================
-- ECS ENTITY
-- ==============================================================================

--- An object of the scene: a handle to its components. Every callback receives its own entity as the first argument.
--- Compare entities with == (two handles to the same entity are equal), tostring(entity) gives "Entity (Name)".
--- A component field (entity.TransformC...) is nil when the entity does not have that component.
---@class Entity
---@field NameC NameComponent|nil
---@field TransformC TransformComponent|nil
---@field SpriteRendererC SpriteRendererComponent|nil
---@field CameraC CameraComponent|nil
---@field MeshC MeshComponent|nil
---@field LightC LightComponent|nil
---@field EnvironmentC EnvironmentComponent|nil
---@field RendererSettingsC RendererSettingsComponent|nil
---@field RigidbodyC RigidbodyComponent|nil
---@field BoxColliderC BoxColliderComponent|nil
---@field SphereColliderC SphereColliderComponent|nil
---@field CapsuleColliderC CapsuleColliderComponent|nil
---@field CylinderColliderC CylinderColliderComponent|nil
---@field ConvexColliderC ConvexColliderComponent|nil
---@field MeshColliderC MeshColliderComponent|nil
---@field CharacterControllerC CharacterControllerComponent|nil
---@field JointC JointComponent|nil
---@field ClothC ClothComponent|nil
---@field CameraFollowC CameraFollowComponent|nil
---@field CameraPathC CameraPathComponent|nil
---@field CameraDollyC CameraDollyComponent|nil
---@field CameraZoneC CameraZoneComponent|nil
---@field GIVolumeC GIVolumeComponent|nil
---@field ScriptC ScriptComponent|nil
---@field TextC TextComponent|nil
---@field UICanvasC UICanvasComponent|nil
---@field AudioSourceC AudioSourceComponent|nil
---@field ParticleSystemC ParticleSystemComponent|nil
---@field AnimatorC AnimatorComponent|nil
---@field BoneAttachmentC BoneAttachmentComponent|nil
local Entity = {}

--- False once the entity was destroyed (or for a failed lookup). Check it before using an entity you kept,
--- e.g. the 'other' of a contact event or a stored target.
---@return boolean
function Entity:IsValid() end

--- World position and rotation (degrees), its parents and the bone it is held to (BoneAttachmentC) included. TransformC is relative to them.
---   local position, rotation = sword:GetWorldTransform()
---@return Vec3|nil position nil when the entity is not valid
---@return Vec3|nil rotation
function Entity:GetWorldTransform() end

--- Marks the entity for deferred destruction (end of frame): its scripts get OnDisable/OnDestroy, it stays usable this frame.
function Entity:Destroy() end

--- Destroys the entity right away. Prefer Destroy: code later in the frame may still use this entity.
function Entity:DestroyImmediate() end

--- First entity with this name in the same scene. Returns an invalid entity (not nil) when none is found: check :IsValid().
--- Scene.FindEntity does the same and returns nil instead.
---@param targetName string
---@return Entity
function Entity:FindEntityByName(targetName) end

--- Scene.Load keeps this entity and its children: they carry over to the next scene untouched, scripts keep running with their state,
--- bodies, joints, sounds and its UI canvas stay. Only root entities carry over (a warning on a child). Adds a DontDestroyOnLoad
--- component, which can also be added in the Inspector. Loading the entity's own scene again doesn't duplicate it: the scene's copy
--- of it is skipped. A DontDestroyOnLoad camera, listener or environment is only used when the loaded scene has none.
function Entity:DontDestroyOnLoad() end

--- The entity belongs to the current scene again: the next Scene.Load destroys it.
function Entity:RemoveDontDestroyOnLoad() end

--- True when the next Scene.Load keeps this entity (it, or the root above it, is DontDestroyOnLoad).
---@return boolean
function Entity:IsDontDestroyOnLoad() end

--- Asset path of the prefab this entity is the root of (placed in the Editor or spawned with Scene.Instantiate), nil otherwise.
---@return string|nil
function Entity:GetPrefab() end

--- Creates a new entity (with a Name and Transform) in this entity's scene. It is not parented: call :SetParent(entity) for that.
---@param name string
---@return Entity
function Entity:CreateEntity(name) end

--- Reparents this entity under the given parent entity (appended as its last child): its Transform becomes relative to the parent.
--- nil moves it to the root level. The local Position/Rotation/Scale are kept, so the entity moves on screen when the parent's transform
--- isn't identity. Refused with a warning under its own descendant, or with a destroyed parent or one from another scene.
---@param parent Entity|nil
function Entity:SetParent(parent) end

--- The environment of one of this entity's scripts: its global variables, functions and Properties.
--- With a name (the script's file name, e.g. "Health") that script, without one the first script
--- (or the UI canvas script). nil until the script is instantiated; every script that starts in the
--- same frame is instantiated before any OnCreate runs, so this works in OnCreate.
---   local health = entity:FindEntityByName("Enemy"):GetScript("Health")
---   health.TakeDamage(10); print(health.Properties.Max)
---@param name string|nil
---@return table|nil
function Entity:GetScript(name) end

--- Every instantiated script environment of this entity, in Script Component order.
---@return table[]
function Entity:GetScripts() end

-- Has/Add/Remove functions, one set per component (generated):
--   entity:HasMeshC()    -- true when the entity has the component (same as entity.MeshC ~= nil)
--   entity:AddMeshC()    -- adds a default component and returns it. The entity must not have one yet: check Has... first
--   entity:RemoveMeshC() -- removes it (nothing happens when it is missing)
-- Reading entity.MeshC returns nil when the component is missing.
---@return boolean
function Entity:HasNameC() end
---@return NameComponent
function Entity:AddNameC() end
function Entity:RemoveNameC() end

---@return boolean
function Entity:HasTransformC() end
---@return TransformComponent
function Entity:AddTransformC() end
function Entity:RemoveTransformC() end

---@return boolean
function Entity:HasSpriteRendererC() end
---@return SpriteRendererComponent
function Entity:AddSpriteRendererC() end
function Entity:RemoveSpriteRendererC() end

---@return boolean
function Entity:HasCameraC() end
---@return CameraComponent
function Entity:AddCameraC() end
function Entity:RemoveCameraC() end

---@return boolean
function Entity:HasMeshC() end
---@return MeshComponent
function Entity:AddMeshC() end
function Entity:RemoveMeshC() end

---@return boolean
function Entity:HasLightC() end
---@return LightComponent
function Entity:AddLightC() end
function Entity:RemoveLightC() end

---@return boolean
function Entity:HasEnvironmentC() end
---@return EnvironmentComponent
function Entity:AddEnvironmentC() end
function Entity:RemoveEnvironmentC() end

---@return boolean
function Entity:HasRendererSettingsC() end
---@return RendererSettingsComponent
function Entity:AddRendererSettingsC() end
function Entity:RemoveRendererSettingsC() end

---@return boolean
function Entity:HasRigidbodyC() end
---@return RigidbodyComponent
function Entity:AddRigidbodyC() end
function Entity:RemoveRigidbodyC() end

---@return boolean
function Entity:HasBoxColliderC() end
---@return BoxColliderComponent
function Entity:AddBoxColliderC() end
function Entity:RemoveBoxColliderC() end

---@return boolean
function Entity:HasSphereColliderC() end
---@return SphereColliderComponent
function Entity:AddSphereColliderC() end
function Entity:RemoveSphereColliderC() end

---@return boolean
function Entity:HasCapsuleColliderC() end
---@return CapsuleColliderComponent
function Entity:AddCapsuleColliderC() end
function Entity:RemoveCapsuleColliderC() end

---@return boolean
function Entity:HasCylinderColliderC() end
---@return CylinderColliderComponent
function Entity:AddCylinderColliderC() end
function Entity:RemoveCylinderColliderC() end

---@return boolean
function Entity:HasConvexColliderC() end
---@return ConvexColliderComponent
function Entity:AddConvexColliderC() end
function Entity:RemoveConvexColliderC() end

---@return boolean
function Entity:HasMeshColliderC() end
---@return MeshColliderComponent
function Entity:AddMeshColliderC() end
function Entity:RemoveMeshColliderC() end

---@return boolean
function Entity:HasCharacterControllerC() end
---@return CharacterControllerComponent
function Entity:AddCharacterControllerC() end
function Entity:RemoveCharacterControllerC() end

---@return boolean
function Entity:HasJointC() end
---@return JointComponent
function Entity:AddJointC() end
function Entity:RemoveJointC() end

---@return boolean
function Entity:HasClothC() end
---@return ClothComponent
function Entity:AddClothC() end
function Entity:RemoveClothC() end

---@return boolean
function Entity:HasCameraFollowC() end
---@return CameraFollowComponent
function Entity:AddCameraFollowC() end
function Entity:RemoveCameraFollowC() end

---@return boolean
function Entity:HasCameraPathC() end
---@return CameraPathComponent
function Entity:AddCameraPathC() end
function Entity:RemoveCameraPathC() end

---@return boolean
function Entity:HasCameraDollyC() end
---@return CameraDollyComponent
function Entity:AddCameraDollyC() end
function Entity:RemoveCameraDollyC() end

---@return boolean
function Entity:HasCameraZoneC() end
---@return CameraZoneComponent
function Entity:AddCameraZoneC() end
function Entity:RemoveCameraZoneC() end

---@return boolean
function Entity:HasGIVolumeC() end
---@return GIVolumeComponent
function Entity:AddGIVolumeC() end
function Entity:RemoveGIVolumeC() end

---@return boolean
function Entity:HasScriptC() end
---@return ScriptComponent
function Entity:AddScriptC() end
function Entity:RemoveScriptC() end

---@return boolean
function Entity:HasTextC() end
---@return TextComponent
function Entity:AddTextC() end
function Entity:RemoveTextC() end

---@return boolean
function Entity:HasUICanvasC() end
---@return UICanvasComponent
function Entity:AddUICanvasC() end
function Entity:RemoveUICanvasC() end

---@return boolean
function Entity:HasAudioSourceC() end
---@return AudioSourceComponent
function Entity:AddAudioSourceC() end
function Entity:RemoveAudioSourceC() end

---@return boolean
function Entity:HasParticleSystemC() end
---@return ParticleSystemComponent
function Entity:AddParticleSystemC() end
function Entity:RemoveParticleSystemC() end

---@return boolean
function Entity:HasAnimatorC() end
---@return AnimatorComponent
function Entity:AddAnimatorC() end
function Entity:RemoveAnimatorC() end

---@return boolean
function Entity:HasBoneAttachmentC() end
---@return BoneAttachmentComponent
function Entity:AddBoneAttachmentC() end
function Entity:RemoveBoneAttachmentC() end