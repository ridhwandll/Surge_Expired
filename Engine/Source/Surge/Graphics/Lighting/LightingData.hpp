// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/Asset.hpp"
#include "Surge/Core/Vector.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"
#include <glm/glm.hpp>
#include <span>

namespace Surge
{
    class Renderer;
    class GraphicsRHI;

    // (Rid) One baked light probe: irradiance / pi of a direction n is a + dot(b, n) per channel (L1 spherical harmonics, already convolved
    // with the cosine lobe by the baker), so shading it is a dot product: rgb = (R.x, G.x, B.x) + n * (R.yzw, G.yzw, B.yzw)
    struct ProbeSH
    {
        glm::vec4 R; // x: a, yzw: b
        glm::vec4 G;
        glm::vec4 B;
    };
    static_assert(sizeof(ProbeSH) == 48, "ProbeSH is mirrored by the probe shaders (std430)");

    // A box of probes on a regular grid (LightProbeVolumeComponent when baked). Mirrored by the probe shaders (std430)
    struct ProbeVolume
    {
        glm::mat4 WorldToVolume;       // World -> [0, 1]^3 inside the box
        glm::uvec4 ResolutionOffset;   // xyz: probes per axis (>= 2), w: first probe in the probe array
    };
    static_assert(sizeof(ProbeVolume) == 80, "ProbeVolume is mirrored by the probe shaders (std430)");

    inline constexpr Uint MAX_PROBE_VOLUMES = 8;
    inline constexpr Uint MAX_PROBES_PER_AXIS = 32;

    // GPU layout of LightingData's storage buffer: this header, then every probe (ProbeSH)
    struct ProbeBufferHeader
    {
        glm::uvec4 Counts; // x: volumes
        ProbeVolume Volumes[MAX_PROBE_VOLUMES];
    };
    static_assert(sizeof(ProbeBufferHeader) == 656, "ProbeBufferHeader is mirrored by Renderer3DFragmentPBR.glsli (std430)");

    // Trilinear blend of the 8 probes around a world position in the first volume holding it (SampleProbes in Renderer3DFragmentPBR.glsli is
    // the GPU twin, the LightBaker samples its previous bounce with it). Returns the weight: 0 outside every volume (out untouched), fading
    // to 1 past the outer 10% of the box. Volumes must have passed LightingData::IsValid against probes
    float SampleProbes(std::span<const ProbeVolume> volumes, std::span<const ProbeSH> probes, const glm::vec3& worldPosition, ProbeSH& out);

    // Irradiance / pi of a probe along a unit normal
    inline glm::vec3 EvaluateProbe(const ProbeSH& sh, const glm::vec3& n)
    {
        return glm::max(glm::vec3(sh.R.x + glm::dot(glm::vec3(sh.R.y, sh.R.z, sh.R.w), n),
                                  sh.G.x + glm::dot(glm::vec3(sh.G.y, sh.G.z, sh.G.w), n),
                                  sh.B.x + glm::dot(glm::vec3(sh.B.y, sh.B.z, sh.B.w), n)), glm::vec3(0.0f));
    }

    // LIGHTING_DATA asset: what the Editor's LightBaker produced for a scene (EnvironmentComponent::BakedLighting). The probes live in one
    // storage buffer (Full PBR samples it per pixel) and stay on the CPU too (Sample): the planned Mobile per object sample reads them
    class LightingData : public Asset
    {
    public:
        LightingData(Renderer& renderer, Vector<ProbeVolume>&& volumes, Vector<ProbeSH>&& probes);
        ~LightingData() override;
        SURGE_DISABLE_COPY_AND_MOVE(LightingData);
        SURGE_ASSET_TYPE(AssetType::LIGHTING_DATA);

        static Ref<LightingData> Create(Renderer& renderer, Vector<ProbeVolume>&& volumes, Vector<ProbeSH>&& probes);

        float Sample(const glm::vec3& worldPosition, ProbeSH& out) const { return SampleProbes(mVolumes, mProbes, worldPosition, out); }

        const Vector<ProbeVolume>& GetVolumes() const { return mVolumes; }
        const Vector<ProbeSH>& GetProbes() const { return mProbes; }
        BufferHandle GetBuffer() const { return mBuffer; }
        uint64_t GetBufferSize() const { return sizeof(ProbeBufferHeader) + sizeof(ProbeSH) * mProbes.size(); }

        // Validates a volume list against a probe count (used by the reader and the baker): every grid inside the array, sane sizes
        static bool IsValid(const Vector<ProbeVolume>& volumes, size_t probeCount);

    private:
        GraphicsRHI* mRHI = nullptr;
        Vector<ProbeVolume> mVolumes;
        Vector<ProbeSH> mProbes;
        BufferHandle mBuffer;
    };

} // namespace Surge
