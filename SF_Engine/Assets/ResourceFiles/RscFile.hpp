#pragma once

#include "ResourceFileHeader.hpp"
#include "RscCrypto.hpp"
#include "TbfFile.hpp"

#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SF::Engine
{
    //  ArpBuilder, the COMPILER stage (platform independent).
    //
    //    preprocessor : source -> .tbf                (see AssetBuild.hpp)
    //    compiler     : .tbf  -> .rsc + master manifest   <- this class
    //    postprocessor: seals the master manifest, produces executables (platform specific, see ArpPostProcessor)
    //
    //  Assets are streamed in with AddAsset()/AddTbf(): each one is shuffled, compressed and encrypted straight
    //  into the open segment. A segment closes at targetSegmentSize, a package at targetPackageSize (512 MiB by
    //  default), the next package is started automatically (AF.rsc, GL.rsc, MR.rsc, SZ.rsc, AF2.rsc, ...).
    //
    //      ArpBuilder::Options opt;
    //      opt.buildInfo = {timestamp, engineVersion, platformSalt};
    //      opt.outputDir = "build/rsc";
    //      ArpBuilder b(opt);
    //      for (auto &tbf: tbfFiles) b.AddTbf(tbf);
    //      ArpBuilder::Result r;
    //      b.Finish(r);                 // r.masterManifest -> ArpPostProcessor::SealMasterManifest
    class ArpBuilder
    {
    public:
        struct Options
        {
            RscBuildConfig config;
            RscKeyDeriver::BuildInfo buildInfo{};
            std::filesystem::path outputDir;
            RscSigner::SecretKey signingKey{}; // required when config.signatures
            bool hasSigningKey = false;
        };

        struct AssetLocation
        {
            uint32_t packageIndex = 0;
            uint32_t segmentId    = 0;
            uint32_t recordIndex  = 0;
        };

        struct PackageResult
        {
            UUID packageId;
            std::string fileName;
            uint64_t size         = 0;
            uint32_t segmentCount = 0;
        };

        struct Result
        {
            std::vector<PackageResult> packages;
            std::unordered_map<UUID, AssetLocation, UUIDHash> locations;
            std::vector<uint8_t> masterManifest; // plaintext StdEBML; seal it with ArpPostProcessor
            std::vector<std::string> warnings;   // e.g. dependencies that are not part of this build
        };

        explicit ArpBuilder(Options options);
        ~ArpBuilder();
        ArpBuilder(const ArpBuilder &)            = delete;
        ArpBuilder &operator=(const ArpBuilder &) = delete;

        bool AddAsset(const TbfAsset &asset);
        bool AddTbf(const std::filesystem::path &tbfPath);
        bool Finish(Result &out);

        [[nodiscard]] const std::string &LastError() const { return m_error; }

        static uint64_t BuildIdFor(const RscKeyDeriver::BuildInfo &info);
        static std::string PackageFileName(size_t packageIndex);

    private:
        struct PendingSegment
        {
            uint32_t id    = 0;
            uint32_t keyId = 0;
            std::array<uint8_t, 32> key{};
            std::vector<uint8_t> keyRecord; // wrapped key, empty when segment keys are off
            std::vector<uint8_t> data;
            std::vector<ArpRecord> records;
            uint64_t keyOffset  = 0; // assigned when the package is laid out
            uint64_t dataOffset = 0;
        };

        struct MasterRow
        {
            UUID id;
            AssetLocation loc;
            uint64_t nameHash = 0;
            std::string type;
            std::vector<UUID> deps;
        };

        bool Fail(std::string msg);
        void BeginPackageIfNeeded();
        void BeginSegment();
        bool CloseSegment();
        bool FlushPackage();
        [[nodiscard]] std::vector<uint8_t> BuildManifest(const std::vector<size_t> &manifestOrder) const;

        Options m_opt;
        std::array<uint8_t, 32> m_masterKey{};
        std::string m_error;

        // current package
        bool m_packageOpen = false;
        UUID m_packageId;
        uint32_t m_packageIndex = 0;
        std::vector<PendingSegment> m_segments; // closed segments of the open package
        uint64_t m_packageBytes = 0;
        std::unordered_set<uint32_t> m_usedSegmentIds;
        bool m_segmentOpen = false;
        PendingSegment m_cur;

        // build-wide
        std::vector<ArpBuilder::PackageResult> m_packages;
        std::vector<MasterRow> m_rows;
        std::unordered_set<UUID, UUIDHash> m_seen;
    };
} // namespace SF::Engine
