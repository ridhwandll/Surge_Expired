// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Graphics/Lighting/LightingData.hpp"
#include "Surge/Graphics/Renderer/Lights.hpp"
#include "Surge/Graphics/Sky/SkyAtmosphere.hpp"
#include <atomic>
#include <thread>

namespace Surge
{
    class Scene;

    /*
    * LightBaker (Editor only)
    * (Rid) Bakes every active LightProbeVolumeComponent of the edited scene into a LIGHTING_DATA asset and puts it on the scene's active
    * Environment (EnvironmentComponent::BakedLighting, one undo step). No GPU work: Start() copies what the bake needs (static mesh
    * triangles with their materials' average albedo/emission, lights, the sky) on the main thread, then a worker builds a BVH and traces
    * RaysPerProbe rays from every probe on all cores. A ray that escapes sees the sky, one that hits a surface sees the direct light there
    * (shadow rays) plus, from the second bounce on, the previous bounce's probes: N bounces = N passes over the probes. Probes stuck inside
    * walls (most rays hit back faces) take their neighbors' light. Skinned meshes are characters: they don't block or bounce light.
    * The real time lights still light directly at runtime, the probes only replace the sky's ambient (plus the bounces) inside their boxes
    */
    class LightBaker
    {
    public:
        LightBaker() = default;
        ~LightBaker();
        SURGE_DISABLE_COPY_AND_MOVE(LightBaker);

        bool Start(Scene& scene); // False (logged) when there is nothing to bake or a bake is running
        void Cancel();
        void Update();            // Main thread, every frame: progress in the status bar, a finished bake is saved and assigned here
        bool IsBaking() const { return mThread.joinable(); }

    public:
        // Everything the worker reads, copied on the main thread
        struct Triangle
        {
            glm::vec3 V0, Edge1, Edge2;
            glm::vec3 Normal; // Unit, the front face (oriented by the vertex normals, whatever the winding)
            Uint Material;
        };

        struct SurfaceMaterial
        {
            glm::vec3 Albedo;   // Linear, the albedo map's average times the factor
            glm::vec3 Emission; // Linear radiance
            bool DoubleSided;   // Lit and seen from behind too
            bool LetsLightPass; // Translucent, or a cutout that is mostly holes: left out of the trace
        };

        struct BakeVolume
        {
            glm::mat4 VolumeToWorld; // [0, 1]^3 -> world
            glm::uvec3 Resolution;
            Uint RaysPerProbe;
        };

        struct SkyInfo
        {
            bool UseSky = false;     // The sky model (AmbientFromSky, its clouds left out), else the ambient colors' gradient
            Sky::ViewParams Params;
            Vector<glm::vec3> Table; // The sky by direction, filled by the worker (a march per ray would be slower than the BVH)
            float Exposure, Scale;
            glm::vec3 SkyAmbient, HorizonAmbient, GroundAmbient;
        };

        struct BakeInput
        {
            Vector<Triangle> Triangles;
            Vector<SurfaceMaterial> Materials;
            Vector<Light> Lights; // As the Scene submits them
            Vector<BakeVolume> Volumes;
            SkyInfo Sky;
            Uint Bounces = 2;
            UUID EnvironmentEntity;
            String OutputPath; // Relative to the Assets folder
        };

    private:
        void Run(); // Worker thread

    private:
        std::thread mThread;
        std::atomic<bool> mCancel = false;
        std::atomic<bool> mFinished = false;
        std::atomic<uint64_t> mProgressDone = 0;
        uint64_t mProgressTotal = 1;
        bool mSucceeded = false;

        BakeInput mInput;
        Vector<ProbeVolume> mOutVolumes;
        Vector<ProbeSH> mOutProbes;
    };

} // namespace Surge
