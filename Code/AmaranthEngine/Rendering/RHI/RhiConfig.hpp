#pragma once

// While the engine migrates from raw Vulkan to the RHI, engine-level resource headers (Image.hpp, Buffer.hpp) also
// pull in a Vulkan-only interop layer (Rendering/RHI/Vulkan/VulkanInterop.hpp) that provides native handle access
// and the old raw-Vulkan helpers, so unported code keeps compiling.
//
// Set to 0 (e.g. via the compiler command line) once nothing uses it. Image.hpp / Buffer.hpp then include no
// graphics-API headers beyond the legacy Descriptor base, and the build tells you exactly what is left to port.
#ifndef AMARANTH_RHI_LEGACY_VK_INTEROP
    #define AMARANTH_RHI_LEGACY_VK_INTEROP 1
#endif
