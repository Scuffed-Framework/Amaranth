#pragma once

#include "ResourceFileHeader.hpp"

#include <filesystem>
#include <fstream>

namespace Amaranth
{
    //  TBF, the preprocessor's output: one normalised asset in StdEBML.
    //  Written to disk as a temporary build file, consumed by the compiler (ArpBuilder), deleted after a
    //  successful build unless build caching is enabled.
    struct TbfAsset
    {
        UUID id;
        std::string type; // asset class (ConcreteType)
        std::string name; // path / display name, hashed for the name registry
        uint32_t schemaVersion   = 1;
        uint32_t importerVersion = 0;
        std::array<uint8_t, 32> sourceHash{};
        std::vector<UUID> dependencies;

        // build settings
        RscCompression compression = RscCompression::LZ4;
        uint8_t shuffleStride      = 0; // 0 = auto (RscByteShuffler::AUTO_STRIDE), 1 = off
        bool streamable            = false;

        std::vector<uint8_t> payload; // cooked payload (optionally already GPU-ready)
    };

    namespace Tbf
    {
        namespace E = ::Amaranth::EBML;

        inline std::vector<uint8_t> Serialize(const TbfAsset &a)
        {
            using namespace ArpIds;
            E::Element root = E::Element::make_master(TbfRoot);
            root.add(E::Element::make_uint(TbfVersion, ARP_TBF_VERSION));
            root.add(E::Element::make_binary(TbfAssetId, {a.id.ToString().begin(), a.id.ToString().end()}));
            root.add(E::Element::make_utf8(TbfType, a.type));
            root.add(E::Element::make_utf8(TbfName, a.name));
            root.add(E::Element::make_uint(TbfSchema, a.schemaVersion));
            root.add(E::Element::make_uint(TbfImporterVersion, a.importerVersion));
            root.add(E::Element::make_binary(TbfSourceHash, {a.sourceHash.begin(), a.sourceHash.end()}));

            if (!a.dependencies.empty())
            {
                std::vector<uint8_t> deps;
                for (const UUID &d: a.dependencies)
                    deps.insert(deps.end(), d.ToString().begin(), d.ToString().end());
                root.add(E::Element::make_binary(TbfDependencies, std::move(deps)));
            }

            E::Element settings = E::Element::make_master(TbfBuildSettings);
            settings.add(E::Element::make_uint(TbfCompression, static_cast<uint64_t>(a.compression)));
            settings.add(E::Element::make_uint(TbfShuffleStride, a.shuffleStride));
            settings.add(E::Element::make_uint(TbfStreamable, a.streamable ? 1 : 0));
            root.add(std::move(settings));

            root.add(E::Element::make_binary(TbfPayload, a.payload));
            return E::serialize(root);
        }

        inline bool ParseDeps(std::span<const uint8_t> raw, std::vector<UUID> &out)
        {
            if (raw.size() % 16 != 0)
                return false;
            for (size_t i = 0; i < raw.size(); i += 16)
            {
                UUID id;
                std::memcpy((void *) id.Bytes(), raw.data() + i, 16);
                out.push_back(id);
            }
            return true;
        }

        inline bool Parse(std::span<const uint8_t> bytes, TbfAsset &out, std::string *error = nullptr)
        {
            using namespace ArpIds;
            try
            {
                static const E::Schema schema = GenerateBuildSchema();
                auto parsed                   = E::parse_element(bytes, schema);
                const E::Element &root        = parsed.element;
                if (root.id() != TbfRoot || parsed.consumed != bytes.size())
                    throw std::runtime_error("not a TBF document");

                auto need = [&](E::Identifier id) -> const E::Element &
                {
                    const E::Element *e = root.find(id);
                    if (!e)
                        throw std::runtime_error("TBF missing a required element");
                    return *e;
                };

                if (need(TbfVersion).as_uint() != ARP_TBF_VERSION)
                    throw std::runtime_error("unsupported TBF version");

                TbfAsset a;
                const auto &idRaw = need(TbfAssetId).raw();
                if (idRaw.size() != 16)
                    throw std::runtime_error("bad asset id");
                std::memcpy((void *) a.id.Bytes(), idRaw.data(), 16);

                a.type            = need(TbfType).as_string();
                a.name            = need(TbfName).as_string();
                a.schemaVersion   = static_cast<uint32_t>(need(TbfSchema).as_uint());
                a.importerVersion = static_cast<uint32_t>(need(TbfImporterVersion).as_uint());

                const auto &h = need(TbfSourceHash).raw();
                if (h.size() != a.sourceHash.size())
                    throw std::runtime_error("bad source hash");
                std::memcpy(a.sourceHash.data(), h.data(), h.size());

                if (const E::Element *d = root.find(TbfDependencies))
                    if (!ParseDeps(d->raw(), a.dependencies))
                        throw std::runtime_error("bad dependency list");

                const E::Element &settings = need(TbfBuildSettings);
                const uint64_t codec       = need(TbfBuildSettings).find(TbfCompression)->as_uint();
                if (codec > static_cast<uint64_t>(RscCompression::ZSTD))
                    throw std::runtime_error("bad compression id");
                a.compression   = static_cast<RscCompression>(codec);
                a.shuffleStride = static_cast<uint8_t>(settings.find(TbfShuffleStride)->as_uint());
                a.streamable    = settings.find(TbfStreamable)->as_uint() != 0;

                a.payload = need(TbfPayload).raw();
                out       = std::move(a);
                return true;
            } catch (const std::exception &e)
            {
                if (error)
                    *error = e.what();
                return false;
            }
        }

        inline bool Save(const std::filesystem::path &path, const TbfAsset &a)
        {
            const auto bytes = Serialize(a);
            std::error_code ec;
            if (path.has_parent_path())
                std::filesystem::create_directories(path.parent_path(), ec);
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            return static_cast<bool>(f);
        }

        inline bool Load(const std::filesystem::path &path, TbfAsset &out, std::string *error = nullptr)
        {
            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (!f)
            {
                if (error)
                    *error = "cannot open " + path.string();
                return false;
            }
            const auto size = static_cast<size_t>(f.tellg());
            std::vector<uint8_t> bytes(size);
            f.seekg(0);
            f.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));
            if (!f)
            {
                if (error)
                    *error = "short read on " + path.string();
                return false;
            }
            return Parse(bytes, out, error);
        }
    } // namespace Tbf
} // namespace Amaranth
