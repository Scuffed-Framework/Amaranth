from conan import ConanFile
from conan.tools.cmake import cmake_layout
import platform


class SfEngineConan(ConanFile):
    name = "SF Engine"
    version = "1.0.0"

    # Binary configuration
    settings = "os", "compiler", "build_type", "arch"

    generators = "CMakeDeps", "CMakeToolchain"

    # Package options
    options = {
        "shared": [True, False],
        "fPIC": [True, False]
    }

    default_options = {
        "shared": False,
        "fPIC": True
    }

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def requirements(self):
        android = self.settings.os == "Android"
        windows = self.settings.os == "Windows" or self.settings.os == "WindowsCE" or self.settings.os == "WindowsStore"
        linux = self.settings.os == "Linux"
        apple = self.settings.os == "iOS" or self.settings.os == "tvOS" or self.settings.os == "Macos" or self.settings.os == "watchOS" or self.settings.os == "visionOS"

        # Scripting
        self.requires("angelscript/2.39.0")

        # Memory
        self.requires("mimalloc/3.6.1")

        # Audio
        self.requires("miniaudio/0.11.25")
        self.requires("opus/1.5.2")

        # Video
        self.requires("dav1d/1.5.4")
        self.requires("libsvtav1/2.2.1")
        self.requires("libvpx/1.16.0")
        self.requires("libwebm/1.0.0.32")
        self.requires("openapv/1.1.3.0")
        self.requires("openh264/2.6.0")

        # 3D Model Loading
        self.requires("assimp/6.0.6")

        # Formatting and Logging
        self.requires("fmt/10.2.1")
        self.requires("spdlog/1.13.0")

        # Font Rendering
        self.requires("freetype/2.15.0", force=True)

        # Window and Input
        self.requires("sdl/3.4.18")

        # Math Library
        self.requires("glm/cci.20230113")

        # XML Parsing
        self.requires("libxml2/2.12.5")
        self.requires("utfcpp/4.0.1", override=True)

        # Cryptography
        self.requires("libsodium/cci.20220430")

        # Compression
        self.requires("lz4/1.11.1", force=True)
        self.requires("zstd/1.6.0", force=True)
        self.requires("brotli/1.2.1", force=True)
        self.requires("zlib/1.3.1", force=True)
        self.requires("miniz/3.0.2", override=True)

        # Vulkan
        self.requires("spirv-reflect/1.4.313.0")
        self.requires("spirv-cross/1.4.313.0")
        self.requires("vulkan-headers/1.4.313.0")
        self.requires("vulkan-loader/1.4.313.0")
        self.requires("volk/1.4.313.0")
        self.requires("vulkan-memory-allocator/3.0.1")

        # Image Loading
        self.requires("plutosvg/0.0.8", force=True)
        self.requires("libtiff/4.7.0", force=True)
        self.requires("openimageio/3.2.3.0")
        self.requires("libjpeg/9f", force=True)

        # Platforms
        # if android:
        self.requires("android-ndk/r29")

        # Debug
        self.requires("tracy/0.15")

    def configure(self):
        if self.settings.os == "Android":
            self.options["sdl"].shared = True

    def layout(self):
        cmake_layout(self)
