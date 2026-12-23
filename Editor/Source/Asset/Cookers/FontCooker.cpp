// Copyright (c) - SurgeTechnologies - All rights reserved
#include "FontCooker.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/Font/FontFormat.hpp"
#include "Surge/Graphics/HighLevel/Font.hpp"
#include "AssetCooker.hpp"
#include "Texture2DCooker.hpp"

#include <json/json.hpp>


namespace Surge
{
    bool FontCooker::Cook(const CookContext& context) const
    {
        if(!CookAtlas(context.SourcePath.generic_string(), context.OutputPath.generic_string(), context.Header, 512, 48, 8.0f, context.Cancel))
            return false;

        Log<Severity::Info>("[FontCooker] Cooked: {}", context.OutputPath.string());
        return true;
    }

    void FontCooker::CookEngineFontIfOutdated()
    {
        Vector<Byte> source;
        if(!Filesystem::ReadBinaryFile(EngineFont::SOURCE_PATH, source))
        {
            Log<Severity::Error>("[FontCooker] Engine font source {} is missing", EngineFont::SOURCE_PATH);
            return;
        }

        uint64_t hash = 14695981039346656037ull; // FNV-1a
        for(Byte byte : source)
            hash = (hash ^ byte) * 1099511628211ull;

        // A content hash instead of the write time: a fresh clone (new write times) keeps the committed file
        CookedHeader header;
        CookedFileIO::ReadHeader(EngineFont::COOKED_PATH, header);
        if(CookedFileIO::ReadHeader(EngineFont::COOKED_PATH, header) && header.Type == AssetType::FONT && header.FormatVersion == FontBinary::VERSION && header.CookerVersion == ENGINE_FONT_VERSION && header.InputHash == hash)
            return;

        header = {};
        header.Type = AssetType::FONT;
        header.CookerVersion = ENGINE_FONT_VERSION;
        header.InputHash = hash;

        // ASCII at 32 px fits a 384 atlas (~600 KB): small glyphs, the overlay draws at 11 - 17 UI units
        Filesystem::CreateOrEnsureDirectories(Filesystem::GetParentPath(EngineFont::COOKED_PATH));
        if(CookAtlas(EngineFont::SOURCE_PATH, EngineFont::COOKED_PATH, header, 384, 32, 6.0f, nullptr))
            Log<Severity::Info>("[FontCooker] Cooked the engine UI font: {}", EngineFont::COOKED_PATH);
    }

    bool FontCooker::CookAtlas(const String& sourcePath, const String& outputPath, const CookedHeader& header, Uint atlasSize, Uint glyphSize, float pxRange,
                               const std::atomic<bool>* cancel)
    {
        const String msdfAtlasGenExe = FindTool("msdf-atlas-gen.exe");
        if(msdfAtlasGenExe.empty())
            return false;

        Path tempPng = outputPath + ".tmp.png";
        Path tempJson = outputPath + ".tmp.json";

        const String charsetContent =
            // Basic ASCII
            "[0x0020, 0x007E], "
            // Arithmetic, Degree, Signs & Fractions: ° ± ² ³ µ · ¹ ¼ ½ ¾ × ÷
            "0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B5, 0x00B7, 0x00B9, 0x00BC, 0x00BD, 0x00BE, 0x00D7, 0x00F7, "
            // Greek Uppercase (Physics/Math): Γ Δ Θ Λ Ξ Π Σ Φ Ψ Ω
            "0x0393, 0x0394, 0x0398, 0x039B, 0x039E, 0x03A0, 0x03A3, 0x03A6, 0x03A8, 0x03A9, "
            // Greek Lowercase (Angles/Constants): α β γ δ ε ζ η θ ι κ λ μ ν ξ π ρ σ τ υ φ χ ψ ω
            "[0x03B1, 0x03C1], [0x03C3, 0x03C9], "
            // General Punctuation & Subscripts/Superscripts: ‰ ′ ″ ⁿ
            "0x2030, 0x2032, 0x2033, 0x207F, "
            // Arrows (Limits, Vectors, Logic): ← ↑ → ↓ ↔ ⇒ ⇔
            "0x2190, 0x2191, 0x2192, 0x2193, 0x2194, 0x21D2, 0x21D4, "
            // Calculus, Algebra & Set Operators: ∀ ∂ ∃ ∅ ∆ ∇ ∈ ∉ ∏ ∑ − √ ∞ ∫ ≈ ≠ ≡ ≤ ≥ ⊂ ⊃ ⊆ ⊇ ⊕ ⊗ ⊥ ⋅
            "0x2200, 0x2202, 0x2203, 0x2205, 0x2206, 0x2207, 0x2208, 0x2209, 0x220F, 0x2211, 0x2212, "
            "0x221A, 0x221E, 0x222B, 0x2248, 0x2260, 0x2261, 0x2264, 0x2265, 0x2282, 0x2283, 0x2286, 0x2287, "
            "0x2295, 0x2297, 0x22A5, 0x22C5";

        String msdfCmd = std::format(
            "\"{}\" -font \"{}\" -type msdf -dimensions {} {} -size {} -pxrange {:.1f} -kerning "
            "-chars \"{}\" -json \"{}\" -imageout \"{}\"",
            msdfAtlasGenExe, sourcePath, atlasSize, atlasSize, glyphSize, pxRange, charsetContent, tempJson.string(), tempPng.string());

        if(RunTool(msdfCmd, cancel) != 0)
        {
            Filesystem::RemoveFile(tempJson);
            Filesystem::RemoveFile(tempPng);
            if(!cancel || !cancel->load())
                Log<Severity::Error>("[FontCooker] msdf-atlas-gen.exe failed to generate atlas for {}", sourcePath);
            return false;
        }

        // Parse MSDF JSON into the Runtime Specification. Without exceptions: this runs on a cook worker
        String jsonStr;
        Filesystem::ReadTextFile(tempJson.string(), jsonStr);
        nlohmann::json fontJson = nlohmann::json::parse(jsonStr, nullptr, false);
        if(fontJson.is_discarded() || !fontJson.contains("atlas") || !fontJson.contains("metrics") || !fontJson.contains("glyphs"))
        {
            Log<Severity::Error>("[FontCooker] msdf-atlas-gen.exe wrote an unreadable atlas description for {}", sourcePath);
            Filesystem::RemoveFile(tempJson);
            Filesystem::RemoveFile(tempPng);
            return false;
        }

        FontSpecification spec;
        spec.PxRange = fontJson["atlas"]["distanceRange"].get<float>();
        spec.LineHeight = fontJson["metrics"]["lineHeight"].get<float>();

        float atlasWidth = fontJson["atlas"]["width"].get<float>();
        float atlasHeight = fontJson["atlas"]["height"].get<float>();

        for(const auto& jGlyph : fontJson["glyphs"])
        {
            FontGlyph bg {};
            bg.UnicodeID = jGlyph["unicode"].get<Uint>();
            bg.Advance = jGlyph["advance"].get<float>();

            if(jGlyph.contains("planeBounds"))
            {
                bg.PlaneBounds[0] = { jGlyph["planeBounds"]["left"].get<float>(), jGlyph["planeBounds"]["bottom"].get<float>() };
                bg.PlaneBounds[1] = { jGlyph["planeBounds"]["right"].get<float>(), jGlyph["planeBounds"]["top"].get<float>() };
            }

            if(jGlyph.contains("atlasBounds"))
            {
                // Normalize UVs to 0.0 -> 1.0 Vulkan Coordinate Space
                bg.UVBounds[0] = { jGlyph["atlasBounds"]["left"].get<float>() / atlasWidth, jGlyph["atlasBounds"]["bottom"].get<float>() / atlasHeight };
                bg.UVBounds[1] = { jGlyph["atlasBounds"]["right"].get<float>() / atlasWidth, jGlyph["atlasBounds"]["top"].get<float>() / atlasHeight };
            }
            spec.Glyphs[bg.UnicodeID] = bg;
        }

        // Once, not once per glyph (it sat in the loop above)
        if(auto kerning = fontJson.find("kerning"); kerning != fontJson.end())
        {
            for(const auto& jKerning : *kerning)
            {
                const Uint u1 = jKerning["unicode1"].get<Uint>();
                const Uint u2 = jKerning["unicode2"].get<Uint>();
                const uint64_t key = (static_cast<uint64_t>(u1) << 32) | u2;
                spec.Kerning[key] = jKerning["advance"].get<float>();
            }
        }

        TextureSpecification texSpec = Texture2DCooker::LoadFromSource(tempPng.string());
        Uint size = texSpec.Width * texSpec.Height * 4;
        spec.UncompressedData.resize(size);
        std::memcpy(spec.UncompressedData.data(), texSpec.Content, size);
        spec.Width = texSpec.Width;
        spec.Height = texSpec.Height;

        // Pack runtime file
        Rapt0R::Writer payload(sizeof(FontGlyph) * spec.Glyphs.size() * 2 + spec.UncompressedData.size() + 256);
        FontBinary::Write(payload, spec);
        const bool written = !payload.HasError() && CookedFileIO::Write(outputPath, header, FontBinary::VERSION, payload.WrittenSpan());

        Texture2DCooker::FreeLoadedSource(texSpec);
        Filesystem::RemoveFile(tempJson);
        Filesystem::RemoveFile(tempPng);

        if(!written)
            Log<Severity::Error>("[FontCooker] Could not write {}", outputPath);
        return written;
    }
}