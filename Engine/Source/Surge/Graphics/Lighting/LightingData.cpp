// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Lighting/LightingData.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include <cstring>

namespace Surge
{
    // Volume UVW within this distance of a face fade toward 0 weight: no hard seam where a volume ends
    static constexpr float EDGE_FADE = 0.1f;

    LightingData::LightingData(Renderer& renderer, Vector<ProbeVolume>&& volumes, Vector<ProbeSH>&& probes)
        : mRHI(renderer.GetRHI().get()), mVolumes(std::move(volumes)), mProbes(std::move(probes))
    {
        SG_ASSERT(IsValid(mVolumes, mProbes.size()), "[LightingData] Invalid volumes (the reader and the baker validate them first)");

        // (Rid) One upload at load, never touched again: header (fixed size) + probes
        Vector<Byte> data(GetBufferSize());
        ProbeBufferHeader header = {};
        header.Counts.x = static_cast<Uint>(mVolumes.size());
        std::copy(mVolumes.begin(), mVolumes.end(), header.Volumes);
        std::memcpy(data.data(), &header, sizeof(header));
        if(!mProbes.empty())
            std::memcpy(data.data() + sizeof(header), mProbes.data(), sizeof(ProbeSH) * mProbes.size());

        BufferDesc desc = {};
        desc.Usage = BufferUsage::STORAGE;
        desc.Size = data.size();
        desc.InitialData = data.data();
        desc.HostVisible = false;
        desc.DebugName = "LightingData Probes";
        mBuffer = mRHI->CreateBuffer(desc);
    }

    LightingData::~LightingData()
    {
        mRHI->DestroyBuffer(mBuffer); // Deferred until the GPU is done with it
    }

    Ref<LightingData> LightingData::Create(Renderer& renderer, Vector<ProbeVolume>&& volumes, Vector<ProbeSH>&& probes)
    {
        return Ref<LightingData>::Create(renderer, std::move(volumes), std::move(probes));
    }

    bool LightingData::IsValid(const Vector<ProbeVolume>& volumes, size_t probeCount)
    {
        if(volumes.size() > MAX_PROBE_VOLUMES)
            return false;

        for(const ProbeVolume& volume : volumes)
        {
            const glm::uvec4& r = volume.ResolutionOffset;
            if(r.x < 2 || r.y < 2 || r.z < 2 || r.x > MAX_PROBES_PER_AXIS || r.y > MAX_PROBES_PER_AXIS || r.z > MAX_PROBES_PER_AXIS)
                return false;
            if(static_cast<uint64_t>(r.w) + static_cast<uint64_t>(r.x) * r.y * r.z > probeCount)
                return false;
        }
        return true;
    }

    float SampleProbes(std::span<const ProbeVolume> volumes, std::span<const ProbeSH> probes, const glm::vec3& worldPosition, ProbeSH& out)
    {
        for(const ProbeVolume& volume : volumes)
        {
            const glm::vec3 uvw = glm::vec3(volume.WorldToVolume * glm::vec4(worldPosition, 1.0f));
            if(glm::any(glm::lessThan(uvw, glm::vec3(0.0f))) || glm::any(glm::greaterThan(uvw, glm::vec3(1.0f))))
                continue;

            const glm::uvec3 resolution = glm::uvec3(volume.ResolutionOffset);
            const glm::vec3 grid = uvw * glm::vec3(resolution - 1u);
            const glm::uvec3 base = glm::min(glm::uvec3(grid), resolution - 2u);
            const glm::vec3 f = grid - glm::vec3(base);

            ProbeSH result = {};
            for(Uint corner = 0; corner < 8; corner++)
            {
                const glm::uvec3 offset = { corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u };
                const glm::uvec3 p = base + offset;
                const glm::vec3 w3 = glm::mix(glm::vec3(1.0f) - f, f, glm::vec3(offset));
                const float w = w3.x * w3.y * w3.z;
                const ProbeSH& probe = probes[volume.ResolutionOffset.w + p.x + resolution.x * (p.y + resolution.y * p.z)];
                result.R += probe.R * w;
                result.G += probe.G * w;
                result.B += probe.B * w;
            }

            const glm::vec3 edge = glm::min(uvw, glm::vec3(1.0f) - uvw);
            out = result;
            return glm::clamp(glm::min(glm::min(edge.x, edge.y), edge.z) / EDGE_FADE, 0.0f, 1.0f);
        }
        return 0.0f;
    }

} // namespace Surge
