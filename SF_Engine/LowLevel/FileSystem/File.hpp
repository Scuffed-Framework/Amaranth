#pragma once

#undef CreateDirectory
#undef GetCurrentDirectory
#undef SetCurrentDirectory

#include <Math/Time.hpp>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace fs = std::filesystem;

namespace SF::Engine
{
    class ResourceSystem;
    enum class FileMode
    {
        Read,
        Write,
        Append,
        ReadWrite,
        ReadAppend
    };

    enum class FileSeek
    {
        Begin,
        Current,
        End
    };

    enum class FileType
    {
        Regular,
        Directory,
        SymbolicLink,
        Unknown
    };

    struct FileTime
    {
        std::chrono::system_clock::time_point creationTime;
        std::chrono::system_clock::time_point lastAccessTime;
        std::chrono::system_clock::time_point lastWriteTime;
    };

    // Todo: Loading from RSCs
    class File
    {
    public:
        // Constructors
        File() = default;
        explicit File(const std::string &path);
        File(fs::path path);

        File(const File &other);
        File(File &&other) noexcept;
        ~File();

        // Assignment operators
        File &operator=(const File &other);
        File &operator=(File &&other) noexcept;

        // File operations
        bool Open(FileMode mode = FileMode::Read);
        void Close();
        bool IsOpen() const;

        // Reading operations
        std::string ReadAllText();
        std::vector<std::string> ReadAllLines();
        std::vector<uint8_t> ReadAllBytes();
        size_t Read(void *buffer, std::size_t size);
        std::string ReadString(std::size_t length);
        std::int64_t ReadInt64();
        std::int32_t ReadInt32();
        double ReadDouble();
        float ReadFloat();

        // Writing operations
        std::size_t Write(const void *data, std::size_t size);
        void WriteAllText(const std::string &text);
        void WriteAllBytes(const std::vector<uint8_t> &data);
        void WriteInt64(std::int64_t value);
        void WriteInt32(std::int32_t value);
        void WriteDouble(double value);
        void WriteFloat(float value);

        // Position and size
        std::size_t GetSize() const;
        std::size_t GetPosition();
        bool SetPosition(std::size_t position, FileSeek seek = FileSeek::Begin);
        bool Seek(std::int64_t offset, FileSeek seek = FileSeek::Current);

        // File system operations
        static bool Exists(const std::string &path);
        static bool Exists(const std::filesystem::path &path);
        bool Exists() const;

        static bool Delete(const std::string &path);
        bool Delete();

        static bool Copy(const std::string &source, const std::string &destination, bool overwrite = false);
        bool CopyTo(const std::string &destination, bool overwrite = false) const;

        static bool Move(const std::string &source, const std::string &destination, bool overwrite = false);
        bool MoveTo(const std::string &destination, bool overwrite = false);

        static bool Rename(const std::string &oldPath, const std::string &newPath);
        bool Rename(const std::string &newName);

        static bool CreateSymLink(const std::filesystem::path &from, const std::filesystem::path &to);

        static std::filesystem::path NormalizePath(const std::filesystem::path &p)
        {
            return std::filesystem::absolute(p).lexically_normal();
        }

        static bool SamePath(const fs::path &a, const fs::path &b)
        {
            std::error_code ec;
            if (fs::equivalent(a, b, ec) && !ec)
                return true;
            return NormalizePath(a) == NormalizePath(b);
        }

        // File information
        std::string GetName() const;
        std::string GetNameWithoutExtension() const;
        std::string GetExtension() const;
        std::string GetDirectory() const;
        std::string GetFullPath() const;
        FileType GetType() const;
        FileTime GetTimes() const;

        bool IsRegularFile() const;
        bool IsDirectory() const;
        bool IsSymbolicLink() const;

        // Directory operations
        static bool CreateDirectory(const std::string &path);
        static bool DeleteDirectory(const std::string &path, bool recursive = false);

        static std::vector<File> GetFiles(const std::string &directory, const std::string &pattern = "*",
                                          bool recursive = false);
        static std::vector<File> GetDirectories(const std::string &directory, bool recursive = false);

        // Utility functions
        static std::string GetCurrentDirectory();
        static bool SetCurrentDirectory(const std::string &path);
        static std::string GetTempDirectory();
        static File CreateTempFile();

        // Stream-like operations
        File &operator>>(std::string &str);
        File &operator>>(int64_t &value);
        File &operator>>(double &value);

        File &operator<<(const std::string &str);
        File &operator<<(int64_t value);
        File &operator<<(double value);

        operator bool() const;

    private:
        fs::path m_path;
        std::fstream m_stream;
        mutable size_t m_cachedSize = 0;
        bool m_isOpen               = false;

        std::vector<uint8_t> m_memory;
        std::size_t m_memPos = 0;
        bool m_fromRsc       = false;

        std::ios::openmode ConvertMode(FileMode mode) const;
        void UpdateCache() const;

    public:
        static void SetResourceSystem(ResourceSystem *rs); // set once at boot
        static File OpenAsset(std::string_view assetPath); // disk in dev, RSC in production

        // Iterator support for directory traversal
        class DirectoryIterator
        {
        public:
            DirectoryIterator() = default;
            explicit DirectoryIterator(const std::string &path);

            [[nodiscard]] DirectoryIterator begin() const;
            [[nodiscard]] DirectoryIterator end() const;

            bool operator!=(const DirectoryIterator &other) const;
            DirectoryIterator &operator++();
            File operator*() const;

        private:
            fs::recursive_directory_iterator m_iterator;
        };

        DirectoryIterator begin() const;
        DirectoryIterator end() const;
    };

    // File wrapper for reading
    class FileReader
    {
    public:
        explicit FileReader(File file);
        explicit FileReader(const std::string &path);

        template<typename T>
        T Read();

        template<typename T>
        FileReader &operator>>(T &value);

        bool IsEOF();
        std::size_t GetPosition();
        std::size_t GetSize() const;

    private:
        File m_file;
    };

    // File wrapper for writing
    class FileWriter
    {
    public:
        explicit FileWriter(File file, FileMode mode = FileMode::Write);
        explicit FileWriter(const std::string &path, FileMode mode = FileMode::Write);

        template<typename T>
        void Write(const T &value);

        template<typename T>
        FileWriter &operator<<(const T &value);

        void Flush();

    private:
        File m_file;
    };

    // Memory-mapped file for high-performance I/O
    class MemoryMappedFile
    {
    public:
        MemoryMappedFile();
        explicit MemoryMappedFile(const std::string &path, size_t offset = 0, size_t length = 0);
        ~MemoryMappedFile();

        bool Open(const std::string &path, size_t offset = 0, size_t length = 0);
        void Close();

        [[nodiscard]] bool IsOpen() const;
        [[nodiscard]] std::size_t GetSize() const;
        [[nodiscard]] const std::uint8_t *GetData() const;
        std::uint8_t *GetData();

        template<typename T>
        const T *GetAs() const;

        void Flush();

    private:
#ifdef _PLATFORM_WINDOWS
        void *m_fileHandle    = nullptr;
        void *m_mappingHandle = nullptr;
#else
        int m_fileDescriptor = -1;
#endif
        std::uint8_t *m_data = nullptr;
        std::size_t m_size   = 0;
        std::size_t m_offset = 0;

        std::uint8_t *m_mappingData = nullptr;
        std::size_t m_mappingSize   = 0;
    };

    // File watcher for monitoring file changes
    class FileWatcher
    {
    public:
        enum class ChangeType
        {
            Created,
            Modified,
            Deleted,
            Renamed
        };

        using Callback = std::function<void(const std::string &, ChangeType)>;

        FileWatcher();
        ~FileWatcher();

        void Watch(const std::string &path, bool recursive = true);
        void Unwatch(const std::string &path);

        void SetCallback(Callback callback);
        void Update(float deltaTime); // Call this periodically

    private:
        struct WatchInfo
        {
            std::string path;
            std::chrono::system_clock::time_point lastWriteTime;
            bool exists;
        };

        std::vector<WatchInfo> m_watches;
        Callback m_callback;
        std::unordered_map<std::string, fs::file_time_type> m_fileTimes;
    };

    // Implementation of inline methods
    inline File::File(const std::string &path) : m_path(path) {}

    inline File::File(fs::path path) : m_path(std::move(path)) {}

    inline bool File::Exists() const { return fs::exists(m_path); }

    inline bool File::Exists(const std::string &path) { return fs::exists(path); }
    inline bool File::Exists(const std::filesystem::path &path) { return fs::exists(path); }

    inline std::string File::GetName() const { return m_path.filename().string(); }

    inline std::string File::GetExtension() const { return m_path.extension().string(); }

    inline std::string File::GetFullPath() const { return fs::absolute(m_path).string(); }

    inline size_t File::GetSize() const
    {
        if (m_cachedSize == 0 && fs::exists(m_path))
        {
            m_cachedSize = static_cast<size_t>(fs::file_size(m_path));
        }
        return m_cachedSize;
    }

    inline bool File::IsRegularFile() const { return fs::is_regular_file(m_path); }

    inline bool File::IsDirectory() const { return fs::is_directory(m_path); }

    inline File::operator bool() const { return m_isOpen && m_stream.good(); }

    // Template implementations
    template<typename T>
    T FileReader::Read()
    {
        T value;
        m_file.Read(&value, sizeof(T));
        return value;
    }

    template<typename T>
    FileReader &FileReader::operator>>(T &value)
    {
        value = Read<T>();
        return *this;
    }

    template<typename T>
    void FileWriter::Write(const T &value)
    {
        m_file.Write(&value, sizeof(T));
    }

    template<typename T>
    FileWriter &FileWriter::operator<<(const T &value)
    {
        Write(value);
        return *this;
    }

    template<typename T>
    const T *MemoryMappedFile::GetAs() const
    {
        return reinterpret_cast<const T *>(m_data);
    }

    // add more ways if needed
    using InputDataVariant = std::variant<File *, void *, std::span<const uint8_t>>;
    /**
     * @brief An InputDataVariant resolved into something a decoder can open.
     *
     * Either a path on disk (File*) or a non-owning memory view (span). The memory view must stay alive for
     * the duration of the Load() call; decoders copy everything they need into PCM before returning.
     */
    struct InputDataVariantSource
    {
        bool fromFile = false;
        std::string path;                // valid when fromFile
        std::span<const uint8_t> memory; // valid when !fromFile
        std::string extension;           // file extension, or sniffed from the magic bytes for memory

        [[nodiscard]] bool IsFile() const { return fromFile; }
        [[nodiscard]] std::string Describe() const { return fromFile ? path : "<memory>"; }
    };

    std::optional<InputDataVariantSource> ResolveInputDataVariantSource(const InputDataVariant &in);

    inline std::string SanitizeFileName(std::string s)
    {
        for (char &c: s)
            if (std::strchr("<>:\"/\\|?*", c) || static_cast<unsigned char>(c) < 32)
                c = '_';
        return s.empty() ? "Untitled" : s;
    }

    inline File operator""_asset(const char *path, std::size_t length)
    {
        return File::OpenAsset(std::string_view(path, length));
    }

} // namespace SF::Engine
