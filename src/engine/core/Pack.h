#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// A .pak archive: every file of a packaged game in one file, stored as is.
//   "PPAK"  u32 version  u32 count  u64 tableOffset      header, 20 bytes
//   file data, back to back
//   table: count x { u32 pathLength, path bytes, u64 offset, u64 size }
// Little-endian. Paths are relative with '/' separators: "assets/Duck.glb", "shaders/mesh.vert".
class PackReader
{
private:
    struct Entry
    {
        std::uint64_t offset = 0;
        std::uint64_t size = 0;
    };

    mutable std::ifstream m_file;
    std::unordered_map<std::string, Entry> m_entries;

public:
    bool open(const std::string& path, std::string* error = nullptr);
    bool isOpen() const { return m_file.is_open(); }

    bool contains(std::string_view key) const { return m_entries.contains(std::string(key)); }
    bool read(std::string_view key, std::string& out) const;
    std::vector<std::string> files() const;
};

class PackWriter
{
private:
    struct Entry
    {
        std::string path;
        std::uint64_t offset = 0;
        std::uint64_t size = 0;
    };

    std::ofstream m_file;
    std::string m_path;
    std::vector<Entry> m_entries;
    std::uint64_t m_offset = 0;

public:
    bool open(const std::string& path, std::string* error = nullptr);
    // A key added twice keeps the last data
    bool add(std::string_view key, std::string_view data);
    // Writes the table and closes the file
    bool finish(std::string* error = nullptr);
};
