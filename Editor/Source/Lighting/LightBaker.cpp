// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Lighting/LightBaker.hpp"
#include "Editor.hpp"
#include "Asset/AssetDatabase.hpp"
#include "History/SceneCommands.hpp"
#include "StatusBar/EditorStatusBar.hpp"
#include "Asset/SourceIO/SceneSourceIO.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/Graphics/HighLevel/Mesh.hpp"
#include "Surge/Graphics/HighLevel/Material.hpp"
#include "Surge/Graphics/HighLevel/Texture2D.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <stb_image.h>
#include <algorithm>
#include <unordered_map>

namespace Surge
{
    namespace
    {
        constexpr const char* TASK_KEY = "LightBaker";
        constexpr float PI = 3.14159265f;
        constexpr float RAY_EPSILON = 1e-3f;
        constexpr float INVALID_BACKFACE_RATIO = 0.3f; // A probe seeing more back faces than this sits inside geometry
        constexpr Uint BVH_LEAF_SIZE = 4;

        // ------------------------------------------------------------------ BVH
        // (Rid) Plain median split BVH over world space triangles: built once per bake in well under a second for a few hundred thousand
        // triangles, traversal is what the bake spends its time in. Nodes are 32 bytes, children stored next to each other

        struct BVHNode
        {
            glm::vec3 Min;
            Uint LeftOrFirst; // Inner: left child (right = +1). Leaf: first triangle
            glm::vec3 Max;
            Uint Count;       // 0 = inner node
        };

        struct RayHit
        {
            float T = FLT_MAX;
            Uint Triangle = 0;
        };

        class BVH
        {
        public:
            void Build(Vector<LightBaker::Triangle>& triangles)
            {
                mTriangles = &triangles;
                const Uint count = static_cast<Uint>(triangles.size());
                mNodes.clear();
                if(count == 0)
                    return;
                mNodes.reserve(2 * count);

                Vector<glm::vec3> centroids(count);
                for(Uint i = 0; i < count; i++)
                {
                    const LightBaker::Triangle& t = triangles[i];
                    centroids[i] = t.V0 + (t.Edge1 + t.Edge2) * (1.0f / 3.0f);
                }
                Vector<Uint> order(count);
                for(Uint i = 0; i < count; i++)
                    order[i] = i;

                mNodes.push_back({ {}, 0, {}, count });
                Vector<Uint> stack = { 0 };
                while(!stack.empty())
                {
                    const Uint nodeIndex = stack.back();
                    stack.pop_back();
                    const Uint first = mNodes[nodeIndex].LeftOrFirst;
                    const Uint nodeCount = mNodes[nodeIndex].Count;

                    glm::vec3 boundsMin(FLT_MAX), boundsMax(-FLT_MAX), centroidMin(FLT_MAX), centroidMax(-FLT_MAX);
                    for(Uint i = first; i < first + nodeCount; i++)
                    {
                        const LightBaker::Triangle& t = triangles[order[i]];
                        const glm::vec3 v1 = t.V0 + t.Edge1, v2 = t.V0 + t.Edge2;
                        boundsMin = glm::min(boundsMin, glm::min(t.V0, glm::min(v1, v2)));
                        boundsMax = glm::max(boundsMax, glm::max(t.V0, glm::max(v1, v2)));
                        centroidMin = glm::min(centroidMin, centroids[order[i]]);
                        centroidMax = glm::max(centroidMax, centroids[order[i]]);
                    }
                    mNodes[nodeIndex].Min = boundsMin;
                    mNodes[nodeIndex].Max = boundsMax;

                    const glm::vec3 extent = centroidMax - centroidMin;
                    const int axis = extent.x > extent.y ? (extent.x > extent.z ? 0 : 2) : (extent.y > extent.z ? 1 : 2);
                    if(nodeCount <= BVH_LEAF_SIZE || extent[axis] < 1e-6f)
                        continue; // Leaf

                    const Uint half = nodeCount / 2;
                    std::nth_element(order.begin() + first, order.begin() + first + half, order.begin() + first + nodeCount,
                                     [&centroids, axis](Uint a, Uint b) { return centroids[a][axis] < centroids[b][axis]; });

                    const Uint left = static_cast<Uint>(mNodes.size());
                    mNodes.push_back({ {}, first, {}, half });
                    mNodes.push_back({ {}, first + half, {}, nodeCount - half });
                    mNodes[nodeIndex].LeftOrFirst = left;
                    mNodes[nodeIndex].Count = 0;
                    stack.push_back(left);
                    stack.push_back(left + 1);
                }

                // Leaves index the triangles directly: reorder them once instead of going through 'order' in every traversal
                Vector<LightBaker::Triangle> sorted(count);
                for(Uint i = 0; i < count; i++)
                    sorted[i] = triangles[order[i]];
                triangles = std::move(sorted);
            }

            // Closest hit (anyHit: the first one, for shadow rays) in (RAY_EPSILON, tMax)
            bool Intersect(const glm::vec3& origin, const glm::vec3& direction, float tMax, RayHit& hit, bool anyHit) const
            {
                if(mNodes.empty())
                    return false;

                const glm::vec3 invDir = 1.0f / glm::vec3(std::abs(direction.x) > 1e-12f ? direction.x : 1e-12f,
                                                          std::abs(direction.y) > 1e-12f ? direction.y : 1e-12f,
                                                          std::abs(direction.z) > 1e-12f ? direction.z : 1e-12f);
                const Vector<LightBaker::Triangle>& triangles = *mTriangles;
                hit.T = tMax;
                bool found = false;

                Uint stack[64];
                Uint stackSize = 0;
                stack[stackSize++] = 0;
                while(stackSize > 0)
                {
                    const BVHNode& node = mNodes[stack[--stackSize]];
                    if(!IntersectBox(node, origin, invDir, hit.T))
                        continue;

                    if(node.Count > 0)
                    {
                        for(Uint i = node.LeftOrFirst; i < node.LeftOrFirst + node.Count; i++)
                        {
                            float t;
                            if(IntersectTriangle(triangles[i], origin, direction, t) && t < hit.T)
                            {
                                hit.T = t;
                                hit.Triangle = i;
                                found = true;
                                if(anyHit)
                                    return true;
                            }
                        }
                        continue;
                    }

                    // Nearer child last so it pops first: the closest hit shrinks T early and culls more of the far side
                    const Uint left = node.LeftOrFirst;
                    const glm::vec3 leftCenter = (mNodes[left].Min + mNodes[left].Max) * 0.5f;
                    const glm::vec3 rightCenter = (mNodes[left + 1].Min + mNodes[left + 1].Max) * 0.5f;
                    const bool leftFirst = glm::dot(leftCenter - rightCenter, direction) < 0.0f;
                    SG_ASSERT(stackSize + 2 <= 64, "[LightBaker] BVH deeper than its traversal stack");
                    stack[stackSize++] = leftFirst ? left + 1 : left;
                    stack[stackSize++] = leftFirst ? left : left + 1;
                }
                return found;
            }

        private:
            static bool IntersectBox(const BVHNode& node, const glm::vec3& origin, const glm::vec3& invDir, float tMax)
            {
                const glm::vec3 t0 = (node.Min - origin) * invDir;
                const glm::vec3 t1 = (node.Max - origin) * invDir;
                const glm::vec3 tNear = glm::min(t0, t1);
                const glm::vec3 tFar = glm::max(t0, t1);
                const float enter = std::max(std::max(tNear.x, tNear.y), std::max(tNear.z, 0.0f));
                const float exit = std::min(std::min(tFar.x, tFar.y), std::min(tFar.z, tMax));
                return enter <= exit;
            }

            // Moller-Trumbore, both faces (back faces are shaded black by the caller and counted)
            static bool IntersectTriangle(const LightBaker::Triangle& tri, const glm::vec3& origin, const glm::vec3& direction, float& outT)
            {
                const glm::vec3 p = glm::cross(direction, tri.Edge2);
                const float det = glm::dot(tri.Edge1, p);
                if(std::abs(det) < 1e-12f)
                    return false;
                const float invDet = 1.0f / det;
                const glm::vec3 s = origin - tri.V0;
                const float u = glm::dot(s, p) * invDet;
                if(u < 0.0f || u > 1.0f)
                    return false;
                const glm::vec3 q = glm::cross(s, tri.Edge1);
                const float v = glm::dot(direction, q) * invDet;
                if(v < 0.0f || u + v > 1.0f)
                    return false;
                outT = glm::dot(tri.Edge2, q) * invDet;
                return outT > RAY_EPSILON;
            }

        private:
            Vector<BVHNode> mNodes;
            const Vector<LightBaker::Triangle>* mTriangles = nullptr;
        };

        // ------------------------------------------------------------------ Sky (CPU twin of EnvironmentCapture.glsl, SkyView.glsl)

        // The atmosphere (SkyView.glsl) tabulated over the upper hemisphere: u = azimuth, v = latitude crowded around the horizon
        constexpr Uint SKY_TABLE_WIDTH = 64;
        constexpr Uint SKY_TABLE_HEIGHT = 32;

        Vector<glm::vec3> BuildAtmosphereTable(const Sky::ViewParams& params)
        {
            Vector<glm::vec3> table(SKY_TABLE_WIDTH * SKY_TABLE_HEIGHT);
            for(Uint y = 0; y < SKY_TABLE_HEIGHT; y++)
            {
                for(Uint x = 0; x < SKY_TABLE_WIDTH; x++)
                {
                    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(SKY_TABLE_HEIGHT);
                    const float latitude = v * v * PI * 0.5f;
                    const float azimuth = ((static_cast<float>(x) + 0.5f) / static_cast<float>(SKY_TABLE_WIDTH) - 0.5f) * 2.0f * PI;
                    table[y * SKY_TABLE_WIDTH + x] = Sky::GetRadiance(params, { std::sin(azimuth) * std::cos(latitude), std::sin(latitude), std::cos(azimuth) * std::cos(latitude) });
                }
            }
            return table;
        }

        // Nearest texel: every probe averages hundreds of rays anyway
        glm::vec3 SampleAtmosphereTable(const Vector<glm::vec3>& table, const glm::vec3& dir)
        {
            SG_ASSERT(table.size() == SKY_TABLE_WIDTH * SKY_TABLE_HEIGHT, "[LightBaker] The worker builds the sky table before it traces a ray");
            const float u = std::atan2(dir.x, dir.z) / (2.0f * PI) + 0.5f;
            const float v = std::sqrt(std::asin(glm::clamp(dir.y, 0.0f, 1.0f)) / (PI * 0.5f));
            const Uint x = std::min(static_cast<Uint>(u * static_cast<float>(SKY_TABLE_WIDTH)), SKY_TABLE_WIDTH - 1);
            const Uint y = std::min(static_cast<Uint>(v * static_cast<float>(SKY_TABLE_HEIGHT)), SKY_TABLE_HEIGHT - 1);
            return table[y * SKY_TABLE_WIDTH + x];
        }

        glm::vec3 SkyRadiance(const LightBaker::SkyInfo& sky, const glm::vec3& dir)
        {
            glm::vec3 color;
            if(sky.UseSky)
            {
                const glm::vec3 skyDir = dir.y > 0.0f ? dir : glm::normalize(glm::vec3(dir.x, 0.001f, dir.z));
                color = glm::mix(SampleAtmosphereTable(sky.Table, skyDir) * sky.Exposure, sky.GroundAmbient, glm::smoothstep(0.0f, 0.2f, -dir.y));
            }
            else
            {
                const glm::vec3 upper = glm::mix(sky.HorizonAmbient, sky.SkyAmbient, std::max(dir.y, 0.0f));
                color = glm::mix(sky.GroundAmbient, upper, dir.y * 0.5f + 0.5f);
            }
            return glm::max(color, glm::vec3(0.0f)) * sky.Scale;
        }

        // ------------------------------------------------------------------ SH

        // Evenly spread unit directions (Fibonacci sphere): the same set for every probe, no noise between neighbors
        Vector<glm::vec3> FibonacciDirections(Uint count)
        {
            Vector<glm::vec3> dirs(count);
            const float goldenAngle = PI * (3.0f - std::sqrt(5.0f));
            for(Uint i = 0; i < count; i++)
            {
                const float y = 1.0f - (2.0f * static_cast<float>(i) + 1.0f) / static_cast<float>(count);
                const float r = std::sqrt(std::max(1.0f - y * y, 0.0f));
                const float phi = goldenAngle * static_cast<float>(i);
                dirs[i] = { std::cos(phi) * r, y, std::sin(phi) * r };
            }
            return dirs;
        }

        // (Rid) Radiance samples over the sphere -> irradiance / pi as L1 SH, cosine lobe convolution folded in: with uniform samples
        // a = mean radiance, b = 2 / N * sum(L * w). Then deringing: |b| <= a keeps a + dot(b, n) >= 0 for every n
        struct SHAccumulator
        {
            glm::vec3 Sum = glm::vec3(0.0f);
            glm::vec3 SumX = glm::vec3(0.0f), SumY = glm::vec3(0.0f), SumZ = glm::vec3(0.0f); // Per channel, weighted by the direction

            void Add(const glm::vec3& radiance, const glm::vec3& dir)
            {
                Sum += radiance;
                SumX += radiance * dir.x;
                SumY += radiance * dir.y;
                SumZ += radiance * dir.z;
            }

            ProbeSH Finish(Uint count) const
            {
                const float invCount = 1.0f / static_cast<float>(std::max(count, 1u));
                const glm::vec3 a = Sum * invCount;
                const auto channel = [&](int c)
                {
                    glm::vec3 b = glm::vec3(SumX[c], SumY[c], SumZ[c]) * (2.0f * invCount);
                    const float length = glm::length(b);
                    if(length > a[c] && length > 0.0f)
                        b *= a[c] / length;
                    return glm::vec4(a[c], b);
                };
                return { channel(0), channel(1), channel(2) };
            }
        };

        // ------------------------------------------------------------------ Snapshot helpers (main thread)

        glm::vec4 AverageTextureColor(const Texture2D* texture, std::unordered_map<uint64_t, glm::vec4>& cache)
        {
            // (Rid) The bake only needs how much light a surface sends back: its texture's average, read from the source image once.
            // Images stb can't read (compressed, embedded) count as mid grey
            const glm::vec4 FALLBACK = { 0.5f, 0.5f, 0.5f, 1.0f };
            if(!texture)
                return FALLBACK;
            const uint64_t key = texture->GetID().Get();
            if(const auto it = cache.find(key); it != cache.end())
                return it->second;

            glm::vec4 average = FALLBACK;
            const AssetMetadata& metadata = Core::GetAssetManager()->GetMetadata(texture->GetID());
            if(metadata.IsValid())
            {
                const String path = AssetDatabase::Get().GetAbsolutePath(metadata.RelativePath);
                int width = 0, height = 0, channels = 0;
                if(stbi_uc* pixels = stbi_load(path.c_str(), &width, &height, &channels, 4))
                {
                    // Every pixel of a 128x128 sub-grid at most: the average doesn't need more
                    const int stepX = std::max(width / 128, 1), stepY = std::max(height / 128, 1);
                    glm::dvec4 sum(0.0);
                    uint64_t samples = 0;
                    for(int y = 0; y < height; y += stepY)
                    {
                        for(int x = 0; x < width; x += stepX)
                        {
                            const stbi_uc* p = pixels + (static_cast<size_t>(y) * width + x) * 4;
                            const glm::vec3 srgb = glm::vec3(p[0], p[1], p[2]) / 255.0f;
                            sum += glm::dvec4(glm::pow(srgb, glm::vec3(2.2f)), p[3] / 255.0f); // Color maps are sRGB
                            samples++;
                        }
                    }
                    stbi_image_free(pixels);
                    if(samples > 0)
                        average = glm::vec4(sum / static_cast<double>(samples));
                }
            }
            cache.emplace(key, average);
            return average;
        }

        const Texture2D* FindTexture(const Material& material, const char* name)
        {
            const auto& textures = material.GetTextures();
            const auto it = textures.find(name);
            return it != textures.end() ? it->second.Data1.Raw() : nullptr;
        }

        LightBaker::SurfaceMaterial ToSurface(const Material* material, std::unordered_map<uint64_t, glm::vec4>& textureCache)
        {
            if(!material)
                return { glm::vec3(0.8f), glm::vec3(0.0f), false, false };

            glm::vec4 albedo = glm::vec4(material->Get<glm::vec3>("Albedo"), material->Get<float>("Opacity"));
            if(material->Get<int>("UseAlbedoMap") == 1)
                albedo *= AverageTextureColor(FindTexture(*material, "AlbedoMap"), textureCache);
            glm::vec3 emission = material->Get<glm::vec3>("Emission") * material->Get<float>("EmissionIntensity");
            if(material->Get<int>("UseEmissionMap") == 1)
                emission *= glm::vec3(AverageTextureColor(FindTexture(*material, "EmissionMap"), textureCache));

            // Nothing real reflects all the light it gets: past ~0.9 every extra bounce barely loses energy and the bake blows out
            const SurfaceType surface = material->GetSurface();
            const bool letsLightPass = surface == SurfaceType::TRANSLUCENT || (surface == SurfaceType::CUTOUT && albedo.a < 0.5f);
            return { glm::clamp(glm::vec3(albedo), glm::vec3(0.0f), glm::vec3(0.9f)), glm::max(emission, glm::vec3(0.0f)), material->IsDoubleSided(), letsLightPass };
        }

        // Same Light the Scene submits (Scene::UpdateRendering), from the entity's world matrix
        Light ToLight(const LightComponent& light, const glm::mat4& world, const EnvironmentComponent* env)
        {
            Light gpuLight = {};
            gpuLight.Color = light.Color;
            gpuLight.Intensity = light.Intensity;
            gpuLight.Radius = light.Radius;
            gpuLight.Falloff = light.Falloff;
            if(light.Type == LightType::DIRECTIONAL)
            {
                glm::vec3 travel = glm::vec3(world[2]);
                if(light.FollowSun && env)
                {
                    const Sky::KeyLight keyLight = Sky::GetKeyLight(env->ToEnvironment());
                    travel = -keyLight.Direction;
                    gpuLight.Color *= keyLight.Color;
                }
                gpuLight.PositionType = glm::vec4(glm::normalize(travel), 0.0f);
            }
            else
            {
                gpuLight.PositionType = glm::vec4(glm::vec3(world[3]), static_cast<float>(light.Type));
                if(light.Type == LightType::SPOT)
                {
                    const glm::vec2 cone = ComputeSpotCone(light.InnerAngle, light.OuterAngle);
                    gpuLight.DirectionScale = glm::vec4(glm::normalize(glm::vec3(world[2])), cone.x);
                    gpuLight.ConeOffset = cone.y;
                }
            }
            return gpuLight;
        }

        // Light reaching a point from the real time lights (the Full PBR attenuation: windowed inverse square, spot cone), shadowed
        glm::vec3 DirectIrradiance(const BVH& bvh, const Vector<Light>& lights, const glm::vec3& position, const glm::vec3& normal)
        {
            glm::vec3 irradiance(0.0f);
            for(const Light& light : lights)
            {
                const glm::vec3 color = light.Color * light.Intensity;
                RayHit hit;
                if(light.PositionType.w == 0.0f)
                {
                    const glm::vec3 L = -glm::vec3(light.PositionType);
                    const float NdotL = glm::dot(normal, L);
                    if(NdotL > 0.0f && !bvh.Intersect(position, L, FLT_MAX, hit, true))
                        irradiance += color * NdotL;
                    continue;
                }

                const glm::vec3 toLight = glm::vec3(light.PositionType) - position;
                const float distanceSquare = glm::dot(toLight, toLight);
                const float radiusSquare = light.Radius * light.Radius;
                if(distanceSquare >= radiusSquare || distanceSquare < 1e-8f)
                    continue;
                const float distance = std::sqrt(distanceSquare);
                const glm::vec3 L = toLight / distance;
                const float NdotL = glm::dot(normal, L);
                if(NdotL <= 0.0f)
                    continue;

                const float factor2 = distanceSquare / radiusSquare;
                float window = glm::clamp(1.0f - factor2 * factor2, 0.0f, 1.0f);
                window *= window;
                float attenuation = std::pow(window / std::max(distanceSquare, 0.0001f), light.Falloff);
                if(light.PositionType.w == 2.0f)
                {
                    const float cone = glm::clamp(glm::dot(-L, glm::vec3(light.DirectionScale)) * light.DirectionScale.w + light.ConeOffset, 0.0f, 1.0f);
                    attenuation *= cone * cone;
                }
                if(attenuation > 0.0f && !bvh.Intersect(position, L, distance - RAY_EPSILON, hit, true))
                    irradiance += color * (attenuation * NdotL);
            }
            return irradiance;
        }
    } // namespace

    LightBaker::~LightBaker()
    {
        if(mThread.joinable())
        {
            mCancel = true;
            mThread.join();
        }
    }

    void LightBaker::Cancel()
    {
        mCancel = true;
    }

    bool LightBaker::Start(Scene& scene)
    {
        if(IsBaking())
        {
            Log<Severity::Warn>("[LightBaker] A bake is already running");
            return false;
        }

        mInput = {};
        auto& registry = scene.GetRegistry();

        // The Environment the result goes on (the one the Scene renders: the first active)
        const EnvironmentComponent* env = nullptr;
        for(const auto& [entity, environment, id] : registry.view<EnvironmentComponent, IDComponent>().each())
        {
            if(environment.Active)
            {
                env = &environment;
                mInput.EnvironmentEntity = id.ID;
                break;
            }
        }
        if(!env)
        {
            Log<Severity::Error>("[LightBaker] The scene needs an active Environment: the baked lighting is stored on it");
            return false;
        }

        // Volumes, smallest first: where boxes overlap the first one holding a point lights it, so a room's detailed volume wins over the
        // big one around the level
        mInput.Bounces = 1;
        for(const auto& [entity, volume] : registry.view<LightProbeVolumeComponent>().each())
        {
            if(!volume.Active || volume.Size.x <= 0.0f || volume.Size.y <= 0.0f || volume.Size.z <= 0.0f)
                continue;
            if(mInput.Volumes.size() == MAX_PROBE_VOLUMES)
            {
                Log<Severity::Warn>("[LightBaker] More than {} active Light Probe Volumes, the rest are skipped", MAX_PROBE_VOLUMES);
                break;
            }

            // Position + rotation of the entity, its scale ignored: the box is Size
            const glm::mat4 world = scene.GetWorldMatrix(entity);
            glm::mat4 rigid(1.0f);
            rigid[0] = glm::vec4(glm::normalize(glm::vec3(world[0])), 0.0f);
            rigid[1] = glm::vec4(glm::normalize(glm::vec3(world[1])), 0.0f);
            rigid[2] = glm::vec4(glm::normalize(glm::vec3(world[2])), 0.0f);
            rigid[3] = world[3];

            BakeVolume& bake = mInput.Volumes.emplace_back();
            bake.VolumeToWorld = glm::translate(glm::scale(rigid, volume.Size), glm::vec3(-0.5f));
            bake.Resolution = volume.GetResolution();
            bake.RaysPerProbe = static_cast<Uint>(std::clamp(volume.RaysPerProbe, 16, 4096));
            mInput.Bounces = std::max(mInput.Bounces, static_cast<Uint>(std::clamp(volume.Bounces, 1, 4)));
        }
        if(mInput.Volumes.empty())
        {
            Log<Severity::Error>("[LightBaker] Nothing to bake: add an active Light Probe Volume to the scene");
            return false;
        }
        std::sort(mInput.Volumes.begin(), mInput.Volumes.end(), [](const BakeVolume& a, const BakeVolume& b)
        {
            const auto boxVolume = [](const BakeVolume& v) { return glm::length(glm::vec3(v.VolumeToWorld[0])) * glm::length(glm::vec3(v.VolumeToWorld[1])) * glm::length(glm::vec3(v.VolumeToWorld[2])); };
            return boxVolume(a) < boxVolume(b);
        });

        // Static geometry in world space. Skinned meshes are characters: they move, the bake leaves them out
        std::unordered_map<const Material*, Uint> materialIndices;
        std::unordered_map<uint64_t, glm::vec4> textureCache;
        for(const auto& [entity, meshComponent] : registry.view<MeshComponent>().each())
        {
            if(!meshComponent.Active || !meshComponent.MeshAsset || meshComponent.MeshAsset->GetAssetType() != AssetType::MESH)
                continue;
            const Mesh& mesh = *static_cast<const Mesh*>(meshComponent.MeshAsset.Raw());
            if(mesh.IsSkinned())
                continue;

            const glm::mat4 entityWorld = scene.GetWorldMatrix(entity);
            const Vector<Vertex>& vertices = mesh.GetVertices();
            const Vector<Index>& indices = mesh.GetIndices();
            const Uint vertexCount = static_cast<Uint>(vertices.size());
            const Uint triangleCount = static_cast<Uint>(indices.size());
            for(const Submesh& submesh : mesh.GetSubmeshes())
            {
                const Material* material = mesh.GetMaterialPtrAtIndex(submesh.MaterialIndex);
                auto [it, inserted] = materialIndices.try_emplace(material, static_cast<Uint>(mInput.Materials.size()));
                if(inserted)
                    mInput.Materials.push_back(ToSurface(material, textureCache));
                const Uint materialIndex = it->second;
                if(mInput.Materials[materialIndex].LetsLightPass)
                    continue;

                const glm::mat4 world = entityWorld * submesh.Transform;
                const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(world)));
                const Uint firstTriangle = submesh.BaseIndex / 3;
                const Uint lastTriangle = std::min(firstTriangle + submesh.IndexCount / 3, triangleCount);
                for(Uint i = firstTriangle; i < lastTriangle; i++)
                {
                    const Index& index = indices[i];
                    const Uint i0 = submesh.BaseVertex + index.V1, i1 = submesh.BaseVertex + index.V2, i2 = submesh.BaseVertex + index.V3;
                    if(i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
                        continue;

                    const glm::vec3 p0 = glm::vec3(world * glm::vec4(vertices[i0].Position, 1.0f));
                    const glm::vec3 p1 = glm::vec3(world * glm::vec4(vertices[i1].Position, 1.0f));
                    const glm::vec3 p2 = glm::vec3(world * glm::vec4(vertices[i2].Position, 1.0f));
                    const glm::vec3 edge1 = p1 - p0, edge2 = p2 - p0;
                    glm::vec3 normal = glm::cross(edge1, edge2);
                    const float length = glm::length(normal);
                    if(length < 1e-10f)
                        continue; // Degenerate
                    normal /= length;

                    // (Rid) The winding convention doesn't matter: the vertex normals say which side is the front
                    const glm::vec3 vertexNormal = normalMatrix * (vertices[i0].Normal + vertices[i1].Normal + vertices[i2].Normal);
                    if(glm::dot(normal, vertexNormal) < 0.0f)
                        normal = -normal;
                    mInput.Triangles.push_back({ p0, edge1, edge2, normal, materialIndex });
                }
            }
        }

        for(const auto& [entity, light] : registry.view<LightComponent>().each())
        {
            if(light.Active && light.Intensity > 0.0f)
                mInput.Lights.push_back(ToLight(light, scene.GetWorldMatrix(entity), env));
        }

        SkyInfo& sky = mInput.Sky;
        sky.UseSky = env->AmbientFromSky;
        const Environnment environment = env->ToEnvironment();
        sky.Params = Sky::GetViewParams(environment);
        sky.Exposure = env->Exposure;
        sky.Scale = env->AmbientFromSky ? std::max(env->SkyLightIntensity, 0.0f) : 1.0f;
        sky.SkyAmbient = env->SkyAmbient;
        sky.HorizonAmbient = env->HorizonAmbient;
        sky.GroundAmbient = sky.UseSky ? Sky::GetGroundColor(environment) : env->GroundAmbient;

        // Next to the scene: Scenes/Level.srg -> Scenes/Level_Lighting.slighting. A scene baked before keeps its asset (same ID, re-cooked)
        AssetManager* assetManager = Core::GetAssetManager();
        if(env->BakedLighting && env->BakedLighting->GetAssetType() == AssetType::LIGHTING_DATA)
            mInput.OutputPath = assetManager->GetMetadata(env->BakedLighting->GetID()).RelativePath;
        if(mInput.OutputPath.empty())
        {
            const AssetMetadata& sceneMetadata = assetManager->GetMetadata(scene.GetID());
            const Path scenePath = sceneMetadata.IsValid() ? Path(sceneMetadata.RelativePath) : Path("Untitled.srg");
            mInput.OutputPath = (scenePath.parent_path() / (scenePath.stem().string() + "_Lighting.slighting")).generic_string();
        }

        mProgressTotal = 0;
        for(const BakeVolume& volume : mInput.Volumes)
            mProgressTotal += static_cast<uint64_t>(volume.Resolution.x) * volume.Resolution.y * volume.Resolution.z;
        mProgressTotal = std::max<uint64_t>(mProgressTotal * mInput.Bounces, 1);
        mProgressDone = 0;
        mCancel = false;
        mFinished = false;
        mSucceeded = false;

        Log<Severity::Info>("[LightBaker] Baking {} volumes ({} probes x {} bounces), {} triangles, {} lights -> {}", mInput.Volumes.size(),
                            mProgressTotal / mInput.Bounces, mInput.Bounces, mInput.Triangles.size(), mInput.Lights.size(), mInput.OutputPath);
        EditorStatusBar::Get().SetTask(TASK_KEY, "Baking lighting", 0.0f);
        mThread = std::thread(&LightBaker::Run, this);
        return true;
    }

    void LightBaker::Run()
    {
        BVH bvh;
        bvh.Build(mInput.Triangles);

        // Output layout: volumes in bake order, every volume's probes x fastest, then y, then z (what SampleProbes indexes)
        mOutVolumes.clear();
        Uint probeCount = 0;
        for(const BakeVolume& volume : mInput.Volumes)
        {
            ProbeVolume& out = mOutVolumes.emplace_back();
            out.WorldToVolume = glm::inverse(volume.VolumeToWorld);
            out.ResolutionOffset = glm::uvec4(volume.Resolution, probeCount);
            probeCount += volume.Resolution.x * volume.Resolution.y * volume.Resolution.z;
        }

        struct ProbeTask
        {
            glm::vec3 Position;
            Uint Volume;
        };
        Vector<ProbeTask> tasks(probeCount);
        for(Uint v = 0; v < static_cast<Uint>(mInput.Volumes.size()); v++)
        {
            const BakeVolume& volume = mInput.Volumes[v];
            const glm::uvec3 r = volume.Resolution;
            const Uint first = mOutVolumes[v].ResolutionOffset.w;
            for(Uint z = 0; z < r.z; z++)
                for(Uint y = 0; y < r.y; y++)
                    for(Uint x = 0; x < r.x; x++)
                    {
                        const glm::vec3 uvw = glm::vec3(x, y, z) / glm::vec3(r - 1u);
                        tasks[first + x + r.x * (y + r.y * z)] = { glm::vec3(volume.VolumeToWorld * glm::vec4(uvw, 1.0f)), v };
                    }
        }

        if(mInput.Sky.UseSky)
            mInput.Sky.Table = BuildAtmosphereTable(mInput.Sky.Params);

        // The sky as one probe: what a surface outside every volume gets from the second bounce on
        ProbeSH skySH;
        {
            const Vector<glm::vec3> dirs = FibonacciDirections(2048);
            SHAccumulator acc;
            for(const glm::vec3& dir : dirs)
                acc.Add(SkyRadiance(mInput.Sky, dir), dir);
            skySH = acc.Finish(static_cast<Uint>(dirs.size()));
        }

        Vector<Vector<glm::vec3>> directionSets(mInput.Volumes.size());
        for(size_t v = 0; v < mInput.Volumes.size(); v++)
            directionSets[v] = FibonacciDirections(mInput.Volumes[v].RaysPerProbe);

        Vector<ProbeSH> previous(probeCount, skySH); // The last bounce's probes, read while the next one is traced
        Vector<ProbeSH> current(probeCount, skySH);
        Vector<uint8_t> invalid(probeCount, 0);
        const Uint workerCount = std::max(std::thread::hardware_concurrency(), 2u) - 1u; // One core left for the Editor

        for(Uint bounce = 0; bounce < mInput.Bounces && !mCancel; bounce++)
        {
            std::atomic<Uint> next = 0;
            const auto work = [&]()
            {
                for(Uint p = next++; p < probeCount && !mCancel; p = next++)
                {
                    const ProbeTask& task = tasks[p];
                    const Vector<glm::vec3>& dirs = directionSets[task.Volume];
                    SHAccumulator acc;
                    Uint backFaces = 0;
                    for(const glm::vec3& dir : dirs)
                    {
                        RayHit hit;
                        if(!bvh.Intersect(task.Position, dir, FLT_MAX, hit, false))
                        {
                            acc.Add(SkyRadiance(mInput.Sky, dir), dir);
                            continue;
                        }

                        const Triangle& tri = mInput.Triangles[hit.Triangle];
                        const SurfaceMaterial& material = mInput.Materials[tri.Material];
                        const bool fromBehind = glm::dot(tri.Normal, dir) > 0.0f;
                        if(fromBehind && !material.DoubleSided)
                        {
                            backFaces++; // Inside a mesh (or a one sided wall seen from behind): black
                            acc.Add(glm::vec3(0.0f), dir);
                            continue;
                        }

                        // Radiance leaving the hit toward the probe: Lambert of the direct light + the previous bounce, plus emission
                        const glm::vec3 normal = fromBehind ? -tri.Normal : tri.Normal;
                        const glm::vec3 position = task.Position + dir * hit.T + normal * RAY_EPSILON;
                        glm::vec3 light = DirectIrradiance(bvh, mInput.Lights, position, normal) * (1.0f / PI);
                        if(bounce > 0)
                        {
                            ProbeSH local;
                            const float weight = SampleProbes(mOutVolumes, previous, position + normal * 0.05f, local);
                            light += glm::mix(EvaluateProbe(skySH, normal), EvaluateProbe(local, normal), weight);
                        }
                        acc.Add(material.Albedo * light + material.Emission, dir);
                    }

                    current[p] = acc.Finish(static_cast<Uint>(dirs.size()));
                    if(bounce == 0)
                        invalid[p] = static_cast<float>(backFaces) > INVALID_BACKFACE_RATIO * static_cast<float>(dirs.size()) ? 1 : 0;
                    mProgressDone++;
                }
            };

            Vector<std::thread> workers;
            workers.reserve(workerCount);
            for(Uint w = 0; w < workerCount; w++)
                workers.emplace_back(work);
            for(std::thread& worker : workers)
                worker.join();

            // (Rid) Probes inside walls saw mostly back faces: they take the average of their valid neighbors, spreading inward a ring
            // at a time, so light doesn't leak from them into the rooms beside the wall. A volume with no valid probe keeps the sky
            Vector<uint8_t> pending = invalid;
            for(Uint v = 0; v < static_cast<Uint>(mOutVolumes.size()); v++)
            {
                const glm::uvec3 r = glm::uvec3(mOutVolumes[v].ResolutionOffset);
                const Uint first = mOutVolumes[v].ResolutionOffset.w;
                const Uint maxPasses = r.x + r.y + r.z;
                for(Uint pass = 0; pass < maxPasses; pass++)
                {
                    Vector<Uint> filledThisPass;
                    for(Uint z = 0; z < r.z; z++)
                        for(Uint y = 0; y < r.y; y++)
                            for(Uint x = 0; x < r.x; x++)
                            {
                                const Uint index = first + x + r.x * (y + r.y * z);
                                if(!pending[index])
                                    continue;

                                ProbeSH sum = {};
                                Uint neighbors = 0;
                                const glm::ivec3 offsets[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
                                for(const glm::ivec3& o : offsets)
                                {
                                    const glm::ivec3 n = glm::ivec3(x, y, z) + o;
                                    if(n.x < 0 || n.y < 0 || n.z < 0 || n.x >= static_cast<int>(r.x) || n.y >= static_cast<int>(r.y) || n.z >= static_cast<int>(r.z))
                                        continue;
                                    const Uint neighbor = first + n.x + r.x * (n.y + r.y * n.z);
                                    if(pending[neighbor])
                                        continue;
                                    sum.R += current[neighbor].R;
                                    sum.G += current[neighbor].G;
                                    sum.B += current[neighbor].B;
                                    neighbors++;
                                }
                                if(neighbors == 0)
                                    continue;
                                const float inv = 1.0f / static_cast<float>(neighbors);
                                current[index] = { sum.R * inv, sum.G * inv, sum.B * inv };
                                filledThisPass.push_back(index);
                            }
                    if(filledThisPass.empty())
                        break;
                    for(Uint index : filledThisPass)
                        pending[index] = 0;
                }
            }
            std::swap(previous, current);
        }

        if(!mCancel)
        {
            mOutProbes = std::move(previous); // The last bounce, after the swap
            mSucceeded = LightingData::IsValid(mOutVolumes, mOutProbes.size());
        }
        mFinished = true;
    }

    void LightBaker::Update()
    {
        if(!IsBaking())
            return;

        if(!mFinished)
        {
            const uint64_t done = mProgressDone.load();
            EditorStatusBar::Get().SetTask(TASK_KEY, mCancel ? "Cancelling bake" : "Baking lighting", static_cast<float>(done) / static_cast<float>(mProgressTotal),
                                           std::format("{} / {} probe passes", done, mProgressTotal));
            return;
        }

        mThread.join();
        EditorStatusBar::Get().EndTask(TASK_KEY);
        if(mCancel || !mSucceeded)
        {
            EditorStatusBar::Get().Notify(Severity::Warn, mCancel ? "Light bake cancelled" : "Light bake failed (see the Console)");
            mInput = {};
            return;
        }

        const AssetID id = AssetDatabase::Get().SaveLightingData(mInput.OutputPath, mOutVolumes, mOutProbes);
        Ref<Asset> data = id.IsValid() ? Core::GetAssetManager()->Load<LightingData>(id).As<Asset>() : nullptr;
        if(!data)
        {
            Log<Severity::Error>("[LightBaker] Could not save {}", mInput.OutputPath);
            EditorStatusBar::Get().Notify(Severity::Error, "Light bake could not be saved (see the Console)");
            mInput = {};
            return;
        }

        // (Rid) Onto the Environment as one undo step, like an Inspector edit (the scene shows as modified until it is saved)
        Editor* editor = static_cast<Editor*>(Core::GetClient());
        Ref<Scene> scene = editor->GetCurrentScene();
        Entity environment = scene ? scene->FindEntityByUUID(mInput.EnvironmentEntity) : Entity();
        if(environment && environment.HasComponent<EnvironmentComponent>())
        {
            EditorHistory& history = editor->GetHistory();
            history.FlushTracked();
            String before = SceneSourceIO::EntityToJson(environment);
            environment.GetComponent<EnvironmentComponent>().BakedLighting = data;
            String after = SceneSourceIO::EntityToJson(environment);
            if(!editor->IsPlaying())
                history.PushApplied(CreateScope<EntityChangeCommand>(mInput.EnvironmentEntity, std::move(before), std::move(after)));
        }
        else
            Log<Severity::Warn>("[LightBaker] The Environment entity is gone: assign {} to an Environment's Baked Lighting by hand", mInput.OutputPath);

        Log<Severity::Info>("[LightBaker] Baked {} probes into {}", mOutProbes.size(), mInput.OutputPath);
        EditorStatusBar::Get().Notify(Severity::Info, std::format("Lighting baked: {} probes", mOutProbes.size()));
        mInput = {};
        mOutProbes = {};
        mOutVolumes = {};
    }

} // namespace Surge
