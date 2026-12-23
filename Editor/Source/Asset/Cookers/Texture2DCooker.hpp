// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "AssetCooker.hpp"
#include "Surge/Graphics/HighLevel/Texture2D.hpp"

namespace Surge
{
    class Texture2DCooker final : public AssetCooker
    {
    public:
        virtual bool Cook(const CookContext& context) const override;
        virtual AssetType GetAssetType() const override { return AssetType::TEXTURE2D; }
        virtual Uint GetCookerVersion() const override { return 3; } // 3: color space from the import settings
        virtual bool RunsOnWorker() const override { return true; } // basisu, seconds per texture

        // LoadFromSource
        // Loads a texture from a source file (PNG, JPG, etc.) into a TextureSpecification struct
        // The caller is responsible for freeing the Content pointer in the TextureSpecification using Texture2DCooker::FreeLoadedSource()
        // No Mips are generated from source
        // @param absPath The absolute path to the source texture file
        // @return        A TextureSpecification struct containing the loaded texture data
        static TextureSpecification LoadFromSource(const String& absPath);

        static void FreeLoadedSource(TextureSpecification sourceData);

        // ImportSettings::ColorSpace::AUTO: linear when the file name looks like a data map (normal, roughness, metallic, AO...)
        static bool IsLinearColorSpace(const String& sourceAbsPath);
    };
}