// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Graphics/RHI/RHIHandle.hpp"

namespace Surge
{
    class GraphicsRHI;

    // Full PBR's split sum LUT: the GGX lobe integrated over the hemisphere for every (NdotV, perceptual roughness), in Filament's
    // multiple scattering form: x = integral of V * Fc, y = integral of V (V = correlated Smith visibility * NdotL * 4 VdotH / NdotH,
    // Fc = (1 - VdotH)^5). Renderer3DFragmentPBR.glsli rebuilds the specular color as F0 * (y - x) + F90 * x and the multiple
    // scattering energy compensation as 1 + F0 * (1 / y - 1)
    namespace DFGLut
    {
        constexpr Uint SIZE = 64;          // The integral is smooth on both axes, bilinear filtering between 64x64 texels is plenty
        constexpr Uint SAMPLE_COUNT = 512; // Importance samples per texel: within ~2% of a converged table even at grazing angles. ~2M
                                           // evaluations, built once on the CPU (a few ms in Release)

        // RGBA16F (the RHI has no RG16F: 32 KB), zw unused. Desktop only (FULL_PBR_AVAILABLE), the Renderer creates it once at startup
        NODISCARD ImageHandle Create(GraphicsRHI& rhi, SamplerHandle sampler);
    } // namespace DFGLut

} // namespace Surge
