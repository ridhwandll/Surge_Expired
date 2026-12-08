// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Graphics/Renderer/DFGLut.hpp"
#include "Surge/Graphics/RHI/RHI.hpp"
#include "Surge/Core/Profiler.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/packing.hpp>
#include <array>

namespace Surge::DFGLut
{
    namespace
    {
        // Van der Corput radical inverse in base 2: the second coordinate of the Hammersley point set
        float RadicalInverse(Uint bits)
        {
            bits = (bits << 16u) | (bits >> 16u);
            bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
            bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
            bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
            bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
            return static_cast<float>(bits) * 2.3283064365386963e-10f; // / 2^32
        }

        // Height-correlated Smith visibility (Heitz 2014), the same expression as SurfaceShading in Renderer3DFragmentPBR.glsli
        float SmithGGXCorrelated(float NdotV, float NdotL, float alpha2)
        {
            const float lambdaV = NdotL * glm::sqrt((NdotV - alpha2 * NdotV) * NdotV + alpha2);
            const float lambdaL = NdotV * glm::sqrt((NdotL - alpha2 * NdotL) * NdotL + alpha2);
            return 0.5f / (lambdaV + lambdaL);
        }
    } // namespace

    ImageHandle Create(GraphicsRHI& rhi, SamplerHandle sampler)
    {
        SURGE_PROFILE_FUNC("DFGLut::Create");

        // The azimuth of a sample only depends on its index: its cosine is shared by every texel. V lies in the XZ plane, so the
        // sine half of H never reaches VdotH or L.z
        std::array<float, SAMPLE_COUNT> cosPhi;
        std::array<float, SAMPLE_COUNT> sampleV; // Second Hammersley coordinate, drives the GGX elevation
        for(Uint i = 0; i < SAMPLE_COUNT; i++)
        {
            cosPhi[i] = glm::cos(glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(SAMPLE_COUNT));
            sampleV[i] = RadicalInverse(i);
        }

        Vector<uint16_t> texels(static_cast<size_t>(SIZE) * SIZE * 4, 0); // Built once at startup, freed on return (the upload copies it)
        std::array<float, SAMPLE_COUNT> cosTheta;
        std::array<float, SAMPLE_COUNT> sinTheta;
        for(Uint y = 0; y < SIZE; y++)
        {
            // Rows are perceptual roughness at texel centers, GGX alpha = roughness^2
            const float perceptualRoughness = (static_cast<float>(y) + 0.5f) / static_cast<float>(SIZE);
            const float alpha = perceptualRoughness * perceptualRoughness;
            const float alpha2 = alpha * alpha;

            // GGX importance sampled half vector elevations of this roughness, shared by the whole row
            for(Uint i = 0; i < SAMPLE_COUNT; i++)
            {
                const float cos2 = (1.0f - sampleV[i]) / (1.0f + (alpha2 - 1.0f) * sampleV[i]);
                cosTheta[i] = glm::sqrt(cos2);
                sinTheta[i] = glm::sqrt(1.0f - cos2);
            }

            for(Uint x = 0; x < SIZE; x++)
            {
                const float NdotV = (static_cast<float>(x) + 0.5f) / static_cast<float>(SIZE);
                const float viewX = glm::sqrt(1.0f - NdotV * NdotV); // V = (viewX, 0, NdotV)

                float scaled = 0.0f; // Integral of V * Fc
                float total = 0.0f;  // Integral of V
                for(Uint i = 0; i < SAMPLE_COUNT; i++)
                {
                    const float NdotH = cosTheta[i];
                    const float VdotH = viewX * sinTheta[i] * cosPhi[i] + NdotV * NdotH;
                    const float NdotL = 2.0f * VdotH * NdotH - NdotV; // L = reflect(-V, H)
                    if(NdotL <= 0.0f || VdotH <= 0.0f)
                        continue;

                    // Sample weight of the GGX importance sampling: 4 VdotH / (D NdotH) cancels D out of D * Vis * NdotL
                    const float weight = SmithGGXCorrelated(NdotV, NdotL, alpha2) * NdotL * (VdotH / NdotH);
                    const float fc = 1.0f - VdotH;
                    const float fc2 = fc * fc;
                    scaled += weight * (fc2 * fc2 * fc);
                    total += weight;
                }

                const float normalization = 4.0f / static_cast<float>(SAMPLE_COUNT);
                uint16_t* texel = &texels[(static_cast<size_t>(y) * SIZE + x) * 4];
                texel[0] = glm::packHalf1x16(scaled * normalization);
                texel[1] = glm::packHalf1x16(total * normalization);
            }
        }

        ImageDesc desc = {};
        desc.Width = SIZE;
        desc.Height = SIZE;
        desc.Format = ImageFormat::R16G16B16A16_SFLOAT;
        desc.Usage = ImageUsage::SAMPLED | ImageUsage::TRANSFER_DST;
        desc.InitialData = texels.data();
        desc.DataSize = static_cast<Uint>(texels.size() * sizeof(uint16_t));
        desc.Sampler = sampler;
        desc.DebugName = "DFGLut";
        return rhi.CreateImage(desc);
    }

} // namespace Surge::DFGLut
