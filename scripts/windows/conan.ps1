function CreateConanPackage {
    param (
        [string]$path,
        [string]$version
    )

    Write-Host "==> Creating Conan package: $path" -ForegroundColor Cyan

    # No separate `conan install` of the recipe: `conan create` resolves deps itself.
    # -pr:h / -pr:b use the project profile so package IDs match the root install.
    # -s:b build_type=Release keeps build-context tools (cmake, ninja, ...) at Release
    # so they come from the cache instead of being rebuilt as Debug.
    conan create "./scripts/conan-ext/$path/" `
      --version="$version" `
      --build=missing `
      -pr:h="$conanProfile" `
      -pr:b="$conanProfile" `
      -s:b build_type=Release

    if ($LASTEXITCODE -ne 0) { Fail "conan create failed for $path" }
}

# Local packages first: the root conanfile requires them.
CreateConanPackage -path "openapv/all" -version "1.1.3.0"
CreateConanPackage -path "SDL/all"     -version "3.4.18"
CreateConanPackage -path "tracy/all"     -version "0.15"
CreateConanPackage -path "mimalloc/all"     -version "3.6.1"
CreateConanPackage -path "angelscript/all"     -version "2.39.0"
CreateConanPackage -path "opencolorio/all" -version "2.6.0a"
CreateConanPackage -path "OpenImageIO/all"     -version "3.2.3.0"
CreateConanPackage -path "assimp/all"     -version "6.0.6"