#include "Pack.h"

#include <algorithm>
#include <cstring>

static constexpr char Magic[4] = {'P', 'P', 'A', 'K'};
static constexpr std::uint32_t PackVersion = 1;
static constexpr std::uint64_t HeaderSize = 20;

namespace
{
template<typename T>
void put(std::string& out, T value)
{
    for (std::size_t i = 0; i < sizeof(T); ++i)
        out += static_cast<char>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xFF);
}

template<typename T>
bool get(const std::string& in, std::size_t& at, T& value)
{
    if (at + sizeof(T) > in.size())
        return false;
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        v |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[at + i])) << (8 * i);
    value = static_cast<T>(v);
    at += sizeof(T);
    return true;
}

bool fail(std::string* error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}
}  // namespace

bool PackReader::open(const std::string& path, std::string* error)
{
    m_entries.clear();
    m_file.close();
    m_file.clear();
    m_file.open(path, std::ios::binary);
    if (!m_file)
        return fail(error, "can't open " + path);

    std::string header(HeaderSize, '\0');
    m_file.read(header.data(), static_cast<std::streamsize>(header.size()));
    std::size_t at = 4;
    std::uint32_t version = 0, count = 0;
    std::uint64_t tableOffset = 0;
    if (!m_file || std::memcmp(header.data(), Magic, 4) != 0 || !get(header, at, version) ||
        !get(header, at, count) || !get(header, at, tableOffset)) {
        m_file.close();
        return fail(error, path + " isn't a pack");
    }
    if (version > PackVersion) {
        m_file.close();
        return fail(error, path + " is from a newer engine");
    }

    m_file.seekg(0, std::ios::end);
    const std::uint64_t fileSize = static_cast<std::uint64_t>(m_file.tellg());
    if (tableOffset < HeaderSize || tableOffset > fileSize) {
        m_file.close();
        return fail(error, path + " has a broken table");
    }
    std::string table(fileSize - tableOffset, '\0');
    m_file.seekg(static_cast<std::streamoff>(tableOffset));
    m_file.read(table.data(), static_cast<std::streamsize>(table.size()));
    at = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t length = 0;
        Entry entry;
        if (!get(table, at, length) || at + length > table.size()) {
            m_file.close();
            m_entries.clear();
            return fail(error, path + " has a broken table");
        }
        std::string key = table.substr(at, length);
        at += length;
        if (!get(table, at, entry.offset) || !get(table, at, entry.size) || entry.offset + entry.size > tableOffset) {
            m_file.close();
            m_entries.clear();
            return fail(error, path + " has a broken table");
        }
        m_entries[std::move(key)] = entry;
    }
    m_file.clear();
    return true;
}

bool PackReader::read(std::string_view key, std::string& out) const
{
    const auto it = m_entries.find(std::string(key));
    if (it == m_entries.end())
        return false;
    out.resize(it->second.size);
    m_file.clear();
    m_file.seekg(static_cast<std::streamoff>(it->second.offset));
    m_file.read(out.data(), static_cast<std::streamsize>(out.size()));
    return static_cast<bool>(m_file);
}

std::vector<std::string> PackReader::files() const
{
    std::vector<std::string> out;
    out.reserve(m_entries.size());
    for (const auto& [key, entry] : m_entries)
        out.push_back(key);
    std::sort(out.begin(), out.end());
    return out;
}

bool PackWriter::open(const std::string& path, std::string* error)
{
    m_path = path;
    m_entries.clear();
    m_file.open(path, std::ios::binary | std::ios::trunc);
    if (!m_file)
        return fail(error, "can't write " + path);
    const std::string header(HeaderSize, '\0');  // filled in by finish()
    m_file.write(header.data(), static_cast<std::streamsize>(header.size()));
    m_offset = HeaderSize;
    return static_cast<bool>(m_file);
}

bool PackWriter::add(std::string_view key, std::string_view data)
{
    m_file.write(data.data(), static_cast<std::streamsize>(data.size()));
    std::erase_if(m_entries, [&](const Entry& e) { return e.path == key; });
    m_entries.push_back({std::string(key), m_offset, data.size()});
    m_offset += data.size();
    return static_cast<bool>(m_file);
}

bool PackWriter::finish(std::string* error)
{
    std::string table;
    for (const Entry& e : m_entries) {
        put(table, static_cast<std::uint32_t>(e.path.size()));
        table += e.path;
        put(table, e.offset);
        put(table, e.size);
    }
    m_file.write(table.data(), static_cast<std::streamsize>(table.size()));

    std::string header(Magic, 4);
    put(header, PackVersion);
    put(header, static_cast<std::uint32_t>(m_entries.size()));
    put(header, m_offset);
    m_file.seekp(0);
    m_file.write(header.data(), static_cast<std::streamsize>(header.size()));
    m_file.close();
    if (!m_file)
        return fail(error, "can't write " + m_path);
    return true;
}
