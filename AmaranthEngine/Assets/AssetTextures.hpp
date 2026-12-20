#pragma once
#include <Assets/Bitmaps/SVG/BitmapSvg.hpp>
#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Images/Image.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace Amaranth
{
    namespace EmbeddedIcons
    {
        inline constexpr std::string_view kBlue = "#007FFF";

        // All icons are authored on a 256x256 canvas and rasterized by plutosvg at whatever size is requested.
        inline std::string Svg(std::string_view body)
        {
            std::string svg;
            svg.reserve(body.size() + 128);
            svg += R"(<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">)";
            svg += body;
            svg += "</svg>";
            return svg;
        }

        // Blue document with a folded corner; `glyph` is drawn on top in white.
        inline std::string FileIcon(std::string_view glyph)
        {
            std::string body;
            body += R"(<path d="M64 24h88l56 56v144a8 8 0 0 1-8 8H64a8 8 0 0 1-8-8V32a8 8 0 0 1 8-8z" fill=")";
            body += kBlue;
            body += R"("/>)";
            body += R"(<path d="M152 24v48a8 8 0 0 0 8 8h48z" fill="#ffffff" fill-opacity="0.35"/>)";
            body += glyph;
            return Svg(body);
        }

        inline std::string FolderSvg()
        {
            return Svg(R"svg(
<defs>
  <linearGradient id="front" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#FFD54A"/>
    <stop offset="1" stop-color="#FFB02C"/>
  </linearGradient>
</defs>
<path d="M24 56a16 16 0 0 1 16-16h60l24 24h92a16 16 0 0 1 16 16v128a16 16 0 0 1-16 16H40a16 16 0 0 1-16-16z"
      fill="#E8991A"/>
<path d="M24 104a16 16 0 0 1 16-16h176a16 16 0 0 1 16 16v104a16 16 0 0 1-16 16H40a16 16 0 0 1-16-16z"
      fill="url(#front)"/>
)svg");
        }

        // Plain document with text lines.
        inline std::string FileSvg()
        {
            return FileIcon(R"svg(
<path d="M88 128h88M88 160h88M88 192h56" fill="none" stroke="#ffffff" stroke-opacity="0.9"
      stroke-width="12" stroke-linecap="round"/>
)svg");
        }

        // Document with a plus.
        inline std::string NewSvg()
        {
            return FileIcon(R"svg(
<path d="M132 128v64M100 160h64" fill="none" stroke="#ffffff" stroke-width="16"
      stroke-linecap="round" stroke-linejoin="round"/>
)svg");
        }

        // Floppy disk.
        inline std::string SaveSvg()
        {
            return Svg(R"svg(
<path d="M48 32H176L224 80V208a16 16 0 0 1-16 16H48a16 16 0 0 1-16-16V48a16 16 0 0 1 16-16z" fill="#007FFF"/>
<rect x="80" y="32" width="88" height="56" fill="#ffffff" fill-opacity="0.9"/>
<rect x="128" y="44" width="24" height="36" rx="4" fill="#007FFF"/>
<rect x="64" y="128" width="128" height="80" rx="8" fill="#ffffff" fill-opacity="0.9"/>
)svg");
        }

        // Header file: H
        inline std::string HSvg()
        {
            return FileIcon(R"svg(
<path d="M104 124v72M160 124v72M104 160h56" fill="none" stroke="#ffffff" stroke-width="16"
      stroke-linecap="round" stroke-linejoin="round"/>
)svg");
        }

        // C++ header: HPP
        inline std::string HppSvg()
        {
            return FileIcon(R"svg(
<path d="M78 140v40M102 140v40M78 160h24
         M118 180v-40h14a10 10 0 0 1 0 20h-14
         M158 180v-40h14a10 10 0 0 1 0 20h-14" fill="none" stroke="#ffffff" stroke-width="10"
      stroke-linecap="round" stroke-linejoin="round"/>
)svg");
        }

        // C source: C
        inline std::string CSvg()
        {
            return FileIcon(R"svg(
<path d="M159.6 136.9A36 36 0 1 0 159.6 183.1" fill="none" stroke="#ffffff" stroke-width="16"
      stroke-linecap="round" stroke-linejoin="round"/>
)svg");
        }

        // C++ source: C++
        inline std::string CppSvg()
        {
            return FileIcon(R"svg(
<path d="M125.5 142A28 28 0 1 0 125.5 178
         M156 150v20M146 160h20M188 150v20M178 160h20" fill="none" stroke="#ffffff" stroke-width="12"
      stroke-linecap="round" stroke-linejoin="round"/>
)svg");
        }

        // Audio icon: two beamed eighth notes in yellow-orange, the first (left) note higher than the second.
        inline std::string AudioSvg()
        {
            return Svg(R"svg(
<defs>
  <linearGradient id="note" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#FFD23F"/>
    <stop offset="1" stop-color="#FF8C1A"/>
  </linearGradient>
</defs>
<g fill="url(#note)">
  <!-- stems (left note is 26 units higher than the right) -->
  <rect x="99"  y="70" width="10" height="94" rx="3"/>
  <rect x="191" y="96" width="10" height="94" rx="3"/>
  <!-- beam, sloping down to the right with the notes -->
  <path d="M99 70L201 96V122L99 96Z"/>
  <!-- note heads -->
  <ellipse cx="82"  cy="164" rx="26" ry="19" transform="rotate(-20 82 164)"/>
  <ellipse cx="174" cy="190" rx="26" ry="19" transform="rotate(-20 174 190)"/>
</g>
)svg");
        }

        // Rasterizes the SVG at size x size (default 256) and uploads it as an Image2d.
        // UI icons are authored in sRGB hex and drawn by ImGui straight into a UNORM target, so they are sampled raw.
        inline std::shared_ptr<Image2d> Construct(const std::string &svg, uint32_t size = 256)
        {
            auto bitmap  = std::make_unique<Bitmap>();
            bitmap->srgb = false;
            BitmapSvg::LoadFromMemory(*bitmap, svg, {size, size});
            if (!bitmap->EnsureLoaded())
                Log::Error("EmbeddedIcons: failed to create a texture for an {0}x{0} icon", size);
            return std::static_pointer_cast<Image2d>(bitmap->texture);
        }

        // TODO: should be our Earth LED matrix map
        inline std::string LogoBody()
        {
            return R"svg(
<defs>
  <radialGradient id="planet" cx="0.35" cy="0.3" r="0.85">
    <stop offset="0"    stop-color="#5CC8FF"/>
    <stop offset="0.55" stop-color="#1F7FE0"/>
    <stop offset="1"    stop-color="#0A2F7A"/>
  </radialGradient>
</defs>
<g transform="rotate(-28 128 128)">
  <!-- rest of the orbit; the planet hides the part behind it -->
  <path d="M37.9 148A104 40 0 1 1 225.7 141.7" fill="none" stroke="#FF3B30"
        stroke-opacity="0.25" stroke-width="4"/>

  <!-- planet -->
  <circle cx="128" cy="128" r="60" fill="url(#planet)"/>
  <path d="M96 108c10-12 28-10 34 0s-2 20-14 20-26-6-20-20z" fill="#5FBF6B" fill-opacity="0.8"/>
  <path d="M138 144c8-6 20 0 18 10s-14 14-20 6 0-12 2-16z" fill="#5FBF6B" fill-opacity="0.8"/>
  <circle cx="128" cy="128" r="60" fill="none" stroke="#9BDDFF" stroke-opacity="0.45" stroke-width="3"/>

  <!-- trail: oldest to newest, getting brighter toward the capsule -->
  <g fill="none" stroke="#FF3B30" stroke-width="7">
    <path d="M225.7 141.7A104 40 0 0 1 180 162.64"   stroke-opacity="0.3"/>
    <path d="M180 162.64A104 40 0 0 1 101.08 166.64" stroke-opacity="0.6"/>
    <path d="M101.08 166.64A104 40 0 0 1 37.9 148"   stroke-opacity="1"/>
  </g>

  <!-- capsule, nose pointing along the direction of travel -->
  <g transform="translate(37.9 148) rotate(213.7) scale(1.5)">
    <path d="M-8 -6L-15 -10V10L-8 6Z" fill="#8D99A6"/>
    <path d="M16 0C9 -3 1 -9 -8 -11V11C1 9 9 3 16 0Z" fill="#F4F6F8"/>
    <circle cx="1" cy="0" r="3.2" fill="#007FFF"/>
  </g>
</g>
)svg";
        }

        // Scene icon: the logo on a transparent background.
        inline std::string SceneSvg() { return Svg(LogoBody()); }

        // Engine icon: same logo on a dark rounded tile with a few stars.
        inline std::string EngineSvg()
        {
            std::string body = R"svg(
<rect x="8" y="8" width="240" height="240" rx="48" fill="#0E1624"/>
<g fill="#ffffff" fill-opacity="0.6">
  <circle cx="40" cy="48" r="2"/><circle cx="212" cy="64" r="1.6"/>
  <circle cx="200" cy="214" r="2"/><circle cx="52" cy="206" r="1.4"/>
</g>
)svg";
            body += LogoBody();
            return Svg(body);
        }

        inline std::string FolderColoredSvg(std::string_view back, std::string_view frontTop,
                                            std::string_view frontBottom)
        {
            std::string s;
            s += R"(<defs><linearGradient id="ff" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color=")";
            s += frontTop;
            s += R"("/><stop offset="1" stop-color=")";
            s += frontBottom;
            s += R"("/></linearGradient></defs>)";
            s += R"(<path d="M24 56a16 16 0 0 1 16-16h60l24 24h92a16 16 0 0 1 16 16v128a16 16 0 0 1-16 16H40a16 16 0 0 1-16-16z" fill=")";
            s += back;
            s += R"("/>)";
            s += R"SVG(<path d="M24 104a16 16 0 0 1 16-16h176a16 16 0 0 1 16 16v104a16 16 0 0 1-16 16H40a16 16 0 0 1-16-16z" fill="url(#ff)"/>)SVG";
            return Svg(s);
        }

        struct FolderTint
        {
            std::string_view back, top, bottom;
        };
        inline constexpr FolderTint kFolderOrange{"#B87A1E", "#F2B24A", "#D9922A"}; // Unreal default
        inline constexpr FolderTint kFolderBlue{"#1F5FB8", "#4FA3FF", "#2A7FE0"};
        inline constexpr FolderTint kFolderGreen{"#2E7D3E", "#6FD08A", "#3FAE5C"};
        inline constexpr FolderTint kFolderRed{"#A8322B", "#FF7A70", "#E04A3F"};
        inline constexpr FolderTint kFolderPurple{"#6A3FA8", "#B58CFF", "#8A5CE0"};
        inline constexpr FolderTint kFolderGrey{"#5A5A5A", "#A8A8A8", "#808080"};

        inline std::string FolderTintedSvg(const FolderTint &t) { return FolderColoredSvg(t.back, t.top, t.bottom); }

        // Eye (visible). Light grey so it reads on the dark panel.
        inline std::string EyeSvg()
        {
            return Svg(R"svg(
<path d="M16 128C48 72 92 48 128 48s80 24 112 80c-32 56-76 80-112 80S48 184 16 128z"
      fill="none" stroke="#C0C0C0" stroke-width="16" stroke-linejoin="round"/>
<circle cx="128" cy="128" r="32" fill="#C0C0C0"/>
)svg");
        }

        // Eye with a slash (hidden / disabled).
        inline std::string EyeClosedSvg()
        {
            return Svg(R"svg(
<path d="M16 128C48 72 92 48 128 48s80 24 112 80c-32 56-76 80-112 80S48 184 16 128z"
      fill="none" stroke="#6E6E6E" stroke-width="16" stroke-linejoin="round"/>
<circle cx="128" cy="128" r="32" fill="#6E6E6E"/>
<path d="M44 220L212 36" stroke="#1A1A1A" stroke-width="40" stroke-linecap="round"/>
<path d="M44 220L212 36" stroke="#6E6E6E" stroke-width="16" stroke-linecap="round"/>
)svg");
        }

        // Generic entity (isometric cube, like Unreal's StaticMeshActor icon).
        inline std::string EntityCubeSvg()
        {
            return Svg(R"svg(
<path d="M128 24L224 76V180L128 232L32 180V76Z" fill="#8C8C8C"/>
<path d="M128 128L32 76L128 24L224 76Z" fill="#C8C8C8"/>
<path d="M128 128V232L32 180V76Z" fill="#6A6A6A"/>
<path d="M128 128V232L224 180V76Z" fill="#9A9A9A"/>
)svg");
        }

        // Scene / world root (mountain-and-pillar glyph, like Unreal's World icon).
        inline std::string WorldSvg()
        {
            return Svg(R"svg(
<path d="M16 208L88 88L128 152L160 104L240 208Z" fill="#C0C0C0"/>
<rect x="104" y="40" width="16" height="64" fill="#C0C0C0"/>
)svg");
        }
    } // namespace EmbeddedIcons

    // Same entry points as before; the optional size gives crisp icons at any resolution.
    inline std::shared_ptr<Image2d> GetSaveLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::SaveSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetNewLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::NewSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetHppLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::HppSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetHlogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::HSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetFolderLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::FolderSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetFileLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::FileSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetCLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::CSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetCppLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::CppSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetAudioLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::AudioSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetSceneLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::SceneSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetEngineLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::EngineSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetFolderTintedLogo(const EmbeddedIcons::FolderTint &t, uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::FolderTintedSvg(t), size);
    }
    inline std::shared_ptr<Image2d> GetEyeLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::EyeSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetEyeClosedLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::EyeClosedSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetEntityLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::EntityCubeSvg(), size);
    }
    inline std::shared_ptr<Image2d> GetWorldLogo(uint32_t size = 256)
    {
        return EmbeddedIcons::Construct(EmbeddedIcons::WorldSvg(), size);
    }
} // namespace Amaranth
