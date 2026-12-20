#pragma once

#include "ResourceSystem.hpp"

#include <filesystem>
#include <memory>

namespace Amaranth
{
    /// BuildInfo this binary was built with. The packer (BuildSystem::Settings::buildInfo) MUST use the same value:
    /// it feeds the master-key derivation and the buildId in every .rsc header, so a pack made by a different build
    /// is refused at mount time.
    ///   buildTimestamp : ARP_BUILD_TIMESTAMP (CMake cache value, stable until the cache is cleared)
    ///   engineVersion  : (major << 16) | (minor << 8) | patch
    ///   platformSalt   : hash of target OS + arch
    [[nodiscard]] RscKeyDeriver::BuildInfo CurrentBuildInfo();

    /// ARP boot (steps 1-3): looks for the master manifest next to the executable and opens it.
    ///
    ///   dev build        (no AMARANTH_RSC_PRODUCTION): `<dir>/master.manifest`  plaintext, MountPolicy::Development()
    ///   production build (AMARANTH_RSC_PRODUCTION)   : `<dir>/master.sealed`    sealed,    MountPolicy::Production(key)
    ///                    key = ARP_PUBLIC_KEY_HEX compile definition (64 hex chars, the Ed25519 public key)
    ///
    /// The policy is chosen at compile time on purpose: it must come from the executable, never from a file an
    /// attacker can swap. Returns nullptr when there is no manifest (a dev run on loose files) or it fails to open
    /// (logged); File::OpenAsset then keeps using disk.
    [[nodiscard]] std::unique_ptr<ResourceSystem> ArpMountPackagedBuild(const std::filesystem::path &directory);
} // namespace Amaranth
