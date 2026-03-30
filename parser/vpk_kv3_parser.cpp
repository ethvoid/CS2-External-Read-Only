#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <windows.h>

namespace {
    struct Float3 {
        float x{};
        float y{};
        float z{};
    };

    struct TriangleIndex3 {
        std::int32_t a{};
        std::int32_t b{};
        std::int32_t c{};
    };

    struct VpkFileEntry {
        std::string full_path{};
        std::uint16_t archive_index{ 0 };
        std::uint32_t entry_offset{ 0 };
        std::uint32_t entry_length{ 0 };
        std::vector<std::uint8_t> preload{};
    };

    static bool PathExistsNoThrow(const std::filesystem::path& p) {
        std::error_code ec{};
        return !p.empty() && std::filesystem::exists(p, ec) && !ec;
    }

    static std::string NormalizePathLower(std::string path) {
        for (char& c : path) {
            if (c == '\\') {
                c = '/';
            } else if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return path;
    }

    static bool StartsWith(std::string_view text, std::string_view prefix) {
        return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
    }

    static bool EndsWith(std::string_view text, std::string_view suffix) {
        return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    static bool ReadWholeFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out) {
        out.clear();
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return false;
        }
        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0) {
            return false;
        }
        file.seekg(0, std::ios::beg);
        out.resize(static_cast<std::size_t>(size));
        file.read(reinterpret_cast<char*>(out.data()), size);
        return file.good();
    }

    static bool ReadWholeTextFile(const std::filesystem::path& path, std::string& out) {
        out.clear();
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return false;
        }
        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0) {
            return false;
        }
        file.seekg(0, std::ios::beg);
        out.resize(static_cast<std::size_t>(size));
        file.read(out.data(), size);
        return file.good();
    }

    static bool ReadBytesAt(const std::filesystem::path& path, std::uint32_t offset, std::uint32_t length, std::vector<std::uint8_t>& out) {
        if (length == 0) {
            return true;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return false;
        }
        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0) {
            return false;
        }
        if (static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(length) > static_cast<std::uint64_t>(size)) {
            return false;
        }
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        const std::size_t old_size = out.size();
        out.resize(old_size + static_cast<std::size_t>(length));
        file.read(reinterpret_cast<char*>(out.data() + old_size), static_cast<std::streamsize>(length));
        if (!file.good()) {
            out.resize(old_size);
            return false;
        }
        return true;
    }

    static bool ReadCStringFromBuffer(const std::vector<std::uint8_t>& bytes, std::size_t& off, std::string& out) {
        out.clear();
        if (off >= bytes.size()) {
            return false;
        }
        const std::size_t start = off;
        while (off < bytes.size() && bytes[off] != 0) {
            ++off;
        }
        if (off >= bytes.size()) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(bytes.data() + start), off - start);
        ++off;
        return true;
    }

    static bool ReadU16FromBuffer(const std::vector<std::uint8_t>& bytes, std::size_t& off, std::uint16_t& out) {
        if (off + sizeof(std::uint16_t) > bytes.size()) {
            return false;
        }
        std::memcpy(&out, bytes.data() + off, sizeof(std::uint16_t));
        off += sizeof(std::uint16_t);
        return true;
    }

    static bool ReadU32FromBuffer(const std::vector<std::uint8_t>& bytes, std::size_t& off, std::uint32_t& out) {
        if (off + sizeof(std::uint32_t) > bytes.size()) {
            return false;
        }
        std::memcpy(&out, bytes.data() + off, sizeof(std::uint32_t));
        off += sizeof(std::uint32_t);
        return true;
    }

    static bool ParseVpkDirectoryEntries(
        const std::vector<std::uint8_t>& dir_bytes,
        std::size_t& out_data_section_offset,
        std::vector<VpkFileEntry>& out_entries
    ) {
        out_entries.clear();
        out_data_section_offset = 0;

        if (dir_bytes.size() < 12) {
            return false;
        }

        std::size_t header_off = 0;
        std::uint32_t signature = 0;
        std::uint32_t version = 0;
        std::uint32_t tree_size = 0;
        if (!ReadU32FromBuffer(dir_bytes, header_off, signature)
            || !ReadU32FromBuffer(dir_bytes, header_off, version)
            || !ReadU32FromBuffer(dir_bytes, header_off, tree_size)) {
            return false;
        }

        constexpr std::uint32_t k_vpk_signature = 0x55AA1234u;
        if (signature != k_vpk_signature) {
            return false;
        }

        std::size_t header_size = 12;
        if (version == 2) {
            if (dir_bytes.size() < 28) {
                return false;
            }
            header_size = 28;
        } else if (version != 1) {
            return false;
        }

        if (header_size + static_cast<std::size_t>(tree_size) > dir_bytes.size()) {
            return false;
        }
        out_data_section_offset = header_size + static_cast<std::size_t>(tree_size);

        std::vector<std::uint8_t> tree(static_cast<std::size_t>(tree_size));
        std::memcpy(tree.data(), dir_bytes.data() + header_size, tree.size());

        std::size_t off = 0;
        std::string extension{};
        std::string directory{};
        std::string filename{};
        while (ReadCStringFromBuffer(tree, off, extension)) {
            if (extension.empty()) {
                break;
            }

            while (ReadCStringFromBuffer(tree, off, directory)) {
                if (directory.empty()) {
                    break;
                }

                while (ReadCStringFromBuffer(tree, off, filename)) {
                    if (filename.empty()) {
                        break;
                    }

                    std::uint32_t crc = 0;
                    std::uint16_t preload_bytes = 0;
                    std::uint16_t archive_index = 0;
                    std::uint32_t entry_offset = 0;
                    std::uint32_t entry_length = 0;
                    std::uint16_t terminator = 0;
                    if (!ReadU32FromBuffer(tree, off, crc)
                        || !ReadU16FromBuffer(tree, off, preload_bytes)
                        || !ReadU16FromBuffer(tree, off, archive_index)
                        || !ReadU32FromBuffer(tree, off, entry_offset)
                        || !ReadU32FromBuffer(tree, off, entry_length)
                        || !ReadU16FromBuffer(tree, off, terminator)) {
                        return false;
                    }
                    (void)crc;
                    if (terminator != 0xFFFFu) {
                        return false;
                    }
                    if (off + static_cast<std::size_t>(preload_bytes) > tree.size()) {
                        return false;
                    }

                    std::string full_path{};
                    if (directory != " " && !directory.empty()) {
                        full_path = directory;
                        full_path.push_back('/');
                    }
                    full_path += filename;
                    full_path.push_back('.');
                    full_path += extension;
                    full_path = NormalizePathLower(full_path);

                    VpkFileEntry entry{};
                    entry.full_path = std::move(full_path);
                    entry.archive_index = archive_index;
                    entry.entry_offset = entry_offset;
                    entry.entry_length = entry_length;
                    if (preload_bytes > 0) {
                        entry.preload.resize(preload_bytes);
                        std::memcpy(entry.preload.data(), tree.data() + off, preload_bytes);
                    }
                    off += static_cast<std::size_t>(preload_bytes);
                    out_entries.push_back(std::move(entry));
                }
            }
        }
        return true;
    }

    static std::filesystem::path BuildVpkArchivePath(const std::filesystem::path& dir_vpk, std::uint16_t archive_index) {
        std::string stem = dir_vpk.stem().string();
        if (EndsWith(stem, "_dir")) {
            stem.resize(stem.size() - 4);
        }
        char suffix[16]{};
        std::snprintf(suffix, sizeof(suffix), "_%03u.vpk", static_cast<unsigned>(archive_index));
        return dir_vpk.parent_path() / (stem + suffix);
    }

    static bool ReadVpkEntryPayload(
        const std::filesystem::path& dir_vpk,
        const std::vector<std::uint8_t>& dir_bytes,
        std::size_t data_section_offset,
        const VpkFileEntry& entry,
        std::vector<std::uint8_t>& out_payload
    ) {
        out_payload = entry.preload;
        if (entry.entry_length == 0) {
            return !out_payload.empty();
        }

        if (entry.archive_index == 0x7FFFu) {
            const std::size_t rel_off = data_section_offset + static_cast<std::size_t>(entry.entry_offset);
            if (rel_off + static_cast<std::size_t>(entry.entry_length) <= dir_bytes.size()) {
                const std::size_t old = out_payload.size();
                out_payload.resize(old + static_cast<std::size_t>(entry.entry_length));
                std::memcpy(out_payload.data() + old, dir_bytes.data() + rel_off, entry.entry_length);
                return true;
            }
            const std::size_t abs_off = static_cast<std::size_t>(entry.entry_offset);
            if (abs_off + static_cast<std::size_t>(entry.entry_length) <= dir_bytes.size()) {
                const std::size_t old = out_payload.size();
                out_payload.resize(old + static_cast<std::size_t>(entry.entry_length));
                std::memcpy(out_payload.data() + old, dir_bytes.data() + abs_off, entry.entry_length);
                return true;
            }
            return false;
        }

        const std::filesystem::path archive_path = BuildVpkArchivePath(dir_vpk, entry.archive_index);
        return ReadBytesAt(archive_path, entry.entry_offset, entry.entry_length, out_payload);
    }

    static std::filesystem::path ResolvePakDirPath() {
        if (const char* env_path = std::getenv("PROJECT69_CS2_PAK_PATH"); env_path && env_path[0] != '\0') {
            const std::filesystem::path p = env_path;
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }

        const std::filesystem::path defaults[] = {
            "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo\\pak01_dir.vpk",
            "C:\\Program Files\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo\\pak01_dir.vpk"
        };
        for (const auto& p : defaults) {
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }

        for (char drive = 'C'; drive <= 'Z'; ++drive) {
            const std::string root = std::string(1, drive) + ":\\";
            const UINT dtype = GetDriveTypeA(root.c_str());
            if (dtype != DRIVE_FIXED && dtype != DRIVE_REMOTE) {
                continue;
            }
            const std::filesystem::path candidate = std::filesystem::path(root)
                / "SteamLibrary" / "steamapps" / "common" / "Counter-Strike Global Offensive" / "game" / "csgo" / "pak01_dir.vpk";
            if (PathExistsNoThrow(candidate)) {
                return candidate;
            }
        }
        return {};
    }

    static std::filesystem::path ResolveSource2ViewerCliPath() {
        const std::array<const char*, 3> env_vars = {
            "PROJECT69_S2V_CLI",
            "PROJECT69_S2V_CLI_PATH",
            "SOURCE2VIEWER_CLI"
        };
        for (const char* env_name : env_vars) {
            if (const char* env = std::getenv(env_name); env && env[0] != '\0') {
                const std::filesystem::path p = env;
                if (PathExistsNoThrow(p)) {
                    return p;
                }
            }
        }

        const std::array<std::filesystem::path, 3> defaults = {
            std::filesystem::path("C:\\Users\\user\\Downloads\\cli\\Source2Viewer-CLI.exe"),
            std::filesystem::path("C:\\Users\\Public\\Source2Viewer-CLI.exe"),
            std::filesystem::path("C:\\Tools\\Source2Viewer-CLI.exe")
        };
        for (const auto& p : defaults) {
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }
        return {};
    }

    static std::wstring ToWide(const std::string& utf8) {
        if (utf8.empty()) {
            return {};
        }
        const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
        if (len <= 0) {
            return {};
        }
        std::wstring out(static_cast<std::size_t>(len), L'\0');
        if (MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), out.data(), len) != len) {
            return {};
        }
        return out;
    }

    static bool RunProcessHidden(const std::wstring& command_line, DWORD& out_exit_code, std::uint32_t timeout_ms = 600000) {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};

        std::wstring cmd = command_line;
        BOOL ok = CreateProcessW(
            nullptr,
            cmd.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &si,
            &pi);
        if (!ok) {
            out_exit_code = static_cast<DWORD>(-1);
            return false;
        }

        const DWORD wait = WaitForSingleObject(pi.hProcess, timeout_ms > 0 ? timeout_ms : INFINITE);
        if (wait == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 0xDEAD);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            out_exit_code = static_cast<DWORD>(-2);
            return false;
        }

        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        out_exit_code = exit_code;
        return wait == WAIT_OBJECT_0;
    }

    static std::string ToLowerAscii(std::string s) {
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return s;
    }

    static std::string EscapePreview(std::string_view text, std::size_t max_chars = 120) {
        std::string out{};
        out.reserve((std::min)(max_chars, text.size()) + 8);
        for (char c : text) {
            if (out.size() >= max_chars) {
                out += "...";
                break;
            }
            if (c == '\n') {
                out += "\\n";
            } else if (c == '\r') {
                out += "\\r";
            } else if (c == '\t') {
                out += "\\t";
            } else if (static_cast<unsigned char>(c) < 0x20) {
                out += '.';
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    static std::optional<std::string> TryExtractInlineSvg(std::span<const std::uint8_t> payload) {
        if (payload.empty()) {
            return std::nullopt;
        }
        const char* begin = reinterpret_cast<const char*>(payload.data());
        const std::size_t len = payload.size();
        std::string_view sv(begin, len);
        const std::size_t svg_pos = sv.find("<svg");
        if (svg_pos == std::string_view::npos) {
            return std::nullopt;
        }
        const std::size_t end_pos = sv.find("</svg>", svg_pos);
        if (end_pos == std::string_view::npos) {
            return std::nullopt;
        }
        return std::string(sv.substr(svg_pos, end_pos + 6 - svg_pos));
    }

    static bool TryReadQuotedString(std::string_view text, std::size_t& i, std::string& out_value) {
        out_value.clear();
        if (i >= text.size() || text[i] != '"') {
            return false;
        }
        ++i;
        while (i < text.size()) {
            const char c = text[i++];
            if (c == '"') {
                return true;
            }
            if (c == '\\' && i < text.size()) {
                const char esc = text[i++];
                switch (esc) {
                case 'n': out_value.push_back('\n'); break;
                case 'r': out_value.push_back('\r'); break;
                case 't': out_value.push_back('\t'); break;
                case '\\': out_value.push_back('\\'); break;
                case '"': out_value.push_back('"'); break;
                default:
                    out_value.push_back('\\');
                    out_value.push_back(esc);
                    break;
                }
            } else {
                out_value.push_back(c);
            }
        }
        return false;
    }

    static std::string ExtractPrintableText(std::span<const std::uint8_t> payload) {
        std::string out{};
        out.reserve(payload.size());
        for (std::uint8_t b : payload) {
            const char c = static_cast<char>(b);
            if (c == '\r' || c == '\n' || c == '\t' || (b >= 32 && b <= 126)) {
                out.push_back(c);
            } else {
                out.push_back(' ');
            }
        }
        return out;
    }

    static bool IsHexChar(char c) {
        return (c >= '0' && c <= '9')
            || (c >= 'a' && c <= 'f')
            || (c >= 'A' && c <= 'F');
    }

    static std::vector<std::uint8_t> HexStringToBytes(std::string_view hex_text) {
        std::string clean{};
        clean.reserve(hex_text.size());
        for (char c : hex_text) {
            if (IsHexChar(c)) {
                clean.push_back(c);
            }
        }
        if ((clean.size() & 1u) != 0u) {
            clean.pop_back();
        }

        std::vector<std::uint8_t> out{};
        out.reserve(clean.size() / 2);
        for (std::size_t i = 0; i + 1 < clean.size(); i += 2) {
            const char byte_chars[3] = { clean[i], clean[i + 1], '\0' };
            out.push_back(static_cast<std::uint8_t>(std::strtoul(byte_chars, nullptr, 16)));
        }
        return out;
    }

    static std::vector<std::string> ExtractHexBlocksForSection(std::string_view text, std::string_view section_name) {
        std::vector<std::string> blocks{};
        std::size_t pos = 0;
        while (true) {
            pos = text.find(section_name, pos);
            if (pos == std::string_view::npos) {
                break;
            }

            const std::size_t hex_begin = text.find("#[", pos);
            if (hex_begin == std::string_view::npos) {
                pos += section_name.size();
                continue;
            }
            const std::size_t data_begin = hex_begin + 2;
            const std::size_t data_end = text.find(']', data_begin);
            if (data_end == std::string_view::npos || data_end <= data_begin) {
                pos += section_name.size();
                continue;
            }

            blocks.emplace_back(text.substr(data_begin, data_end - data_begin));
            pos = data_end + 1;
        }
        return blocks;
    }

    static std::vector<Float3> ParseVerticesFromHexBlock(std::string_view hex_block) {
        std::vector<Float3> out{};
        const std::vector<std::uint8_t> bytes = HexStringToBytes(hex_block);
        if (bytes.size() < sizeof(Float3) || (bytes.size() % sizeof(Float3)) != 0) {
            return out;
        }
        out.resize(bytes.size() / sizeof(Float3));
        std::memcpy(out.data(), bytes.data(), bytes.size());
        return out;
    }

    static std::vector<TriangleIndex3> ParseTrianglesFromHexBlock(std::string_view hex_block) {
        std::vector<TriangleIndex3> out{};
        const std::vector<std::uint8_t> bytes = HexStringToBytes(hex_block);
        if (bytes.size() < 12) {
            return out;
        }

        auto parse_stride = [&](std::size_t stride) -> std::vector<TriangleIndex3> {
            std::vector<TriangleIndex3> tris{};
            if (stride < 12 || (bytes.size() % stride) != 0) {
                return tris;
            }
            const std::size_t n = bytes.size() / stride;
            tris.reserve(n);
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint8_t* p = bytes.data() + i * stride;
                TriangleIndex3 t{};
                std::memcpy(&t.a, p + 0, 4);
                std::memcpy(&t.b, p + 4, 4);
                std::memcpy(&t.c, p + 8, 4);
                tris.push_back(t);
            }
            return tris;
        };

        out = parse_stride(12);
        if (!out.empty()) {
            return out;
        }
        out = parse_stride(16);
        return out;
    }

    static bool IsFinite3(const Float3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    static std::size_t ParseCollisionTrianglesFromPayload(
        std::span<const std::uint8_t> payload,
        std::vector<float>& out_tri9
    ) {
        const std::string text = ExtractPrintableText(payload);
        if (text.find("m_Vertices") == std::string::npos || text.find("m_Triangles") == std::string::npos) {
            return 0;
        }

        const auto vertex_blocks = ExtractHexBlocksForSection(text, "m_Vertices");
        const auto tri_blocks = ExtractHexBlocksForSection(text, "m_Triangles");
        if (vertex_blocks.empty() || tri_blocks.empty()) {
            return 0;
        }

        const std::size_t pair_count = (std::min)(vertex_blocks.size(), tri_blocks.size());
        std::size_t generated = 0;
        for (std::size_t i = 0; i < pair_count; ++i) {
            const auto vertices = ParseVerticesFromHexBlock(vertex_blocks[i]);
            const auto triangles = ParseTrianglesFromHexBlock(tri_blocks[i]);
            if (vertices.empty() || triangles.empty()) {
                continue;
            }

            for (const auto& t : triangles) {
                if (t.a < 0 || t.b < 0 || t.c < 0) {
                    continue;
                }
                const std::size_t a = static_cast<std::size_t>(t.a);
                const std::size_t b = static_cast<std::size_t>(t.b);
                const std::size_t c = static_cast<std::size_t>(t.c);
                if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) {
                    continue;
                }
                const Float3& v0 = vertices[a];
                const Float3& v1 = vertices[b];
                const Float3& v2 = vertices[c];
                if (!IsFinite3(v0) || !IsFinite3(v1) || !IsFinite3(v2)) {
                    continue;
                }
                out_tri9.push_back(v0.x); out_tri9.push_back(v0.y); out_tri9.push_back(v0.z);
                out_tri9.push_back(v1.x); out_tri9.push_back(v1.y); out_tri9.push_back(v1.z);
                out_tri9.push_back(v2.x); out_tri9.push_back(v2.y); out_tri9.push_back(v2.z);
                ++generated;
            }
        }
        return generated;
    }

    static void AppendCollisionTextSection(
        std::unordered_map<std::string, std::string>& map_vphys_text,
        std::unordered_map<std::string, std::size_t>& map_vphys_sections,
        const std::string& token,
        const std::string& source_label,
        std::string_view text
    ) {
        if (token.empty() || text.empty()) {
            return;
        }
        std::string& out = map_vphys_text[token];
        if (!out.empty()) {
            out.append("\n\n");
        }
        out.append("////////////////////////////////////////////////////////////\n");
        out.append("source: ");
        out.append(source_label);
        out.append("\n");
        out.append("////////////////////////////////////////////////////////////\n");
        out.append(text.data(), text.size());
        map_vphys_sections[token]++;
    }

    struct Kv3Result {
        bool kv3_detected{ false };
        bool kv3_binary_detected{ false };
        bool kv3_text_detected{ false };
        std::string kv3_preview{};
        std::optional<std::string> embedded_svg{};
        std::unordered_map<std::string, std::string> interesting_fields{};
    };

    static bool ContainsRawToken(std::span<const std::uint8_t> payload, const char* token) {
        if (!token || token[0] == '\0' || payload.empty()) {
            return false;
        }
        const std::size_t token_len = std::strlen(token);
        if (token_len == 0 || payload.size() < token_len) {
            return false;
        }
        for (std::size_t i = 0; i + token_len <= payload.size(); ++i) {
            if (std::memcmp(payload.data() + i, token, token_len) == 0) {
                return true;
            }
        }
        return false;
    }

    static Kv3Result ParseKv3FromPayload(std::span<const std::uint8_t> payload) {
        Kv3Result result{};
        if (payload.empty()) {
            return result;
        }

        if (const auto inline_svg = TryExtractInlineSvg(payload); inline_svg.has_value()) {
            result.embedded_svg = inline_svg;
        }

        // Source 2 binary KV3 commonly carries "VKV3" / "kv3" signatures in raw bytes.
        const bool binary_kv3 = ContainsRawToken(payload, "VKV3")
            || ContainsRawToken(payload, "vkv3")
            || ContainsRawToken(payload, "KV3")
            || ContainsRawToken(payload, "kv3");
        result.kv3_binary_detected = binary_kv3;

        std::string text = ExtractPrintableText(payload);
        std::string lower = ToLowerAscii(text);
        const bool text_kv3 = lower.find("kv3") != std::string::npos
            || lower.find("keyvalues3") != std::string::npos
            || lower.find("resourceversion") != std::string::npos;
        result.kv3_text_detected = text_kv3;

        result.kv3_detected = binary_kv3 || text_kv3;
        if (!result.kv3_detected) {
            return result;
        }

        result.kv3_preview = EscapePreview(text, 240);

        std::size_t i = 0;
        std::string key{};
        std::string value{};
        while (i < text.size()) {
            while (i < text.size() && text[i] != '"') {
                ++i;
            }
            if (i >= text.size()) {
                break;
            }
            if (!TryReadQuotedString(text, i, key)) {
                break;
            }
            while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) != 0) {
                ++i;
            }
            if (i >= text.size() || text[i] != '"') {
                continue;
            }
            if (!TryReadQuotedString(text, i, value)) {
                continue;
            }

            std::string lower_key = ToLowerAscii(key);
            if (lower_key.find("svg") != std::string::npos
                || lower_key.find("icon") != std::string::npos
                || lower_key.find("resource") != std::string::npos
                || lower_key.find("texture") != std::string::npos
                || lower_key.find("map") != std::string::npos) {
                result.interesting_fields[lower_key] = value;
            }

            if (!result.embedded_svg.has_value()) {
                const std::string low_value = ToLowerAscii(value);
                if (low_value.find("<svg") != std::string::npos) {
                    const std::size_t start = low_value.find("<svg");
                    const std::size_t end = low_value.find("</svg>", start);
                    if (end != std::string::npos) {
                        result.embedded_svg = value.substr(start, end + 6 - start);
                    }
                }
            }
        }

        return result;
    }

    static std::string MapTokenFromPath(const std::string& lower_path) {
        std::string p = lower_path;
        const std::size_t maps_pos = p.find("/maps/");
        if (maps_pos != std::string::npos) {
            p = p.substr(maps_pos + 6);
        }
        if (StartsWith(p, "maps/")) {
            p = p.substr(5);
        }
        const std::size_t slash = p.find('/');
        if (slash != std::string::npos) {
            p = p.substr(0, slash);
        }
        const std::size_t dot = p.find('.');
        if (dot != std::string::npos) {
            p = p.substr(0, dot);
        }
        return p;
    }

    static bool IsMapAssetPath(const std::string& lower_path) {
        if (!StartsWith(lower_path, "maps/")) {
            return false;
        }
        return EndsWith(lower_path, ".vmap_c")
            || EndsWith(lower_path, ".vphys_c")
            || EndsWith(lower_path, ".bsp")
            || EndsWith(lower_path, ".nav")
            || EndsWith(lower_path, ".txt");
    }

    static bool IsIconAssetPath(const std::string& lower_path) {
        if (!StartsWith(lower_path, "panorama/images/icons/equipment/")
            && !StartsWith(lower_path, "panorama/images/econ/weapons/base_weapons/")) {
            return false;
        }
        return EndsWith(lower_path, ".png")
            || EndsWith(lower_path, ".tga")
            || EndsWith(lower_path, ".jpg")
            || EndsWith(lower_path, ".jpeg")
            || EndsWith(lower_path, ".bmp")
            || EndsWith(lower_path, ".gif")
            || EndsWith(lower_path, ".vsvg_c")
            || EndsWith(lower_path, ".vtex_c");
    }

    static bool IsCompiledKv3LikeAsset(const std::string& lower_path) {
        return EndsWith(lower_path, ".vsvg_c")
            || EndsWith(lower_path, ".vtex_c")
            || EndsWith(lower_path, ".vmap_c")
            || EndsWith(lower_path, ".vphys_c");
    }

    static bool WriteWholeFile(const std::filesystem::path& out_path, std::span<const std::uint8_t> bytes) {
        std::error_code ec{};
        std::filesystem::create_directories(out_path.parent_path(), ec);
        if (ec) {
            return false;
        }
        std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    }

    static std::string EscapeKv3String(std::string_view in) {
        std::string out{};
        out.reserve(in.size() + 16);
        for (char c : in) {
            switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    out.push_back(' ');
                } else {
                    out.push_back(c);
                }
                break;
            }
        }
        return out;
    }

    static bool WriteKv3TextFile(
        const std::filesystem::path& out_path,
        const std::string& source_path,
        std::size_t payload_size,
        const Kv3Result& parsed,
        std::span<const std::uint8_t> payload
    ) {
        std::error_code ec{};
        std::filesystem::create_directories(out_path.parent_path(), ec);
        if (ec) {
            return false;
        }

        std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }

        const std::string preview = EscapeKv3String(EscapePreview(ExtractPrintableText(payload), 600));
        out << "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n";
        out << "{\n";
        out << "    source_path = \"" << EscapeKv3String(source_path) << "\"\n";
        out << "    payload_size = " << static_cast<unsigned long long>(payload_size) << "\n";
        out << "    detected = {\n";
        out << "        kv3 = " << (parsed.kv3_detected ? "true" : "false") << "\n";
        out << "        kv3_binary = " << (parsed.kv3_binary_detected ? "true" : "false") << "\n";
        out << "        kv3_text = " << (parsed.kv3_text_detected ? "true" : "false") << "\n";
        out << "        embedded_svg = " << (parsed.embedded_svg.has_value() ? "true" : "false") << "\n";
        out << "    }\n";
        out << "    kv3_preview = \"" << EscapeKv3String(parsed.kv3_preview) << "\"\n";
        out << "    printable_preview = \"" << preview << "\"\n";
        out << "    fields = {\n";
        for (const auto& [k, v] : parsed.interesting_fields) {
            out << "        \"" << EscapeKv3String(k) << "\" = \"" << EscapeKv3String(v) << "\"\n";
        }
        out << "    }\n";
        out << "    embedded_svg = \"" << EscapeKv3String(parsed.embedded_svg.value_or("")) << "\"\n";
        out << "}\n";
        return out.good();
    }

    static std::filesystem::path BuildExportPath(const std::filesystem::path& export_root, const std::string& vpk_path) {
        std::string relative = vpk_path;
        for (char& c : relative) {
            if (c == '/') {
                c = '\\';
            }
        }
        std::filesystem::path out = export_root / relative;
        out += ".kv3";
        return out;
    }

    static int ExportKv3Files(const std::filesystem::path& dir_vpk, const std::filesystem::path& export_root) {
        if (dir_vpk.empty() || !PathExistsNoThrow(dir_vpk)) {
            std::cerr << "VPK not found: " << dir_vpk.string() << "\n";
            return 1;
        }

        std::vector<std::uint8_t> dir_bytes{};
        if (!ReadWholeFile(dir_vpk, dir_bytes)) {
            std::cerr << "Failed to read VPK: " << dir_vpk.string() << "\n";
            return 1;
        }

        std::size_t data_section_offset = 0;
        std::vector<VpkFileEntry> entries{};
        if (!ParseVpkDirectoryEntries(dir_bytes, data_section_offset, entries)) {
            std::cerr << "Failed to parse VPK directory tree.\n";
            return 1;
        }

        std::size_t exported = 0;
        std::size_t failed = 0;
        std::size_t considered = 0;
        std::size_t kv3_detected = 0;
        std::size_t svg_detected = 0;

        for (const auto& e : entries) {
            if (!IsCompiledKv3LikeAsset(e.full_path)) {
                continue;
            }
            if (!IsIconAssetPath(e.full_path) && !IsMapAssetPath(e.full_path)) {
                continue;
            }
            ++considered;

            std::vector<std::uint8_t> payload{};
            if (!ReadVpkEntryPayload(dir_vpk, dir_bytes, data_section_offset, e, payload) || payload.empty()) {
                ++failed;
                continue;
            }

            const Kv3Result kv3 = ParseKv3FromPayload(std::span<const std::uint8_t>(payload.data(), payload.size()));
            if (kv3.kv3_detected) {
                ++kv3_detected;
            }
            if (kv3.embedded_svg.has_value()) {
                ++svg_detected;
            }

            const std::filesystem::path out_path = BuildExportPath(export_root, e.full_path);
            if (!WriteKv3TextFile(
                out_path,
                e.full_path,
                payload.size(),
                kv3,
                std::span<const std::uint8_t>(payload.data(), payload.size()))) {
                ++failed;
                continue;
            }
            ++exported;
        }

        std::cout << "export_root: " << export_root.string() << "\n";
        std::cout << "compiled_assets_considered: " << considered << "\n";
        std::cout << "compiled_assets_exported_kv3: " << exported << "\n";
        std::cout << "compiled_assets_kv3_detected: " << kv3_detected << "\n";
        std::cout << "compiled_assets_embedded_svg: " << svg_detected << "\n";
        std::cout << "compiled_assets_export_failed: " << failed << "\n";
        return 0;
    }

    static int ExportMapCollisionTriFiles(const std::filesystem::path& dir_vpk, const std::filesystem::path& tri_root) {
        if (dir_vpk.empty() || !PathExistsNoThrow(dir_vpk)) {
            std::cerr << "VPK not found: " << dir_vpk.string() << "\n";
            return 1;
        }

        std::vector<std::filesystem::path> vpk_sources{};
        vpk_sources.push_back(dir_vpk);

        // Map collision assets are often in map-specific VPKs under game/csgo/maps.
        const std::filesystem::path maps_dir = dir_vpk.parent_path() / "maps";
        if (PathExistsNoThrow(maps_dir)) {
            std::error_code ec{};
            for (const auto& it : std::filesystem::directory_iterator(maps_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (ec || !it.is_regular_file(ec)) {
                    continue;
                }
                const std::string lower = NormalizePathLower(it.path().filename().string());
                if (EndsWith(lower, ".vpk")) {
                    vpk_sources.push_back(it.path());
                }
            }
        }

        std::unordered_map<std::string, std::vector<float>> map_triangles{};
        std::unordered_map<std::string, std::size_t> map_source_count{};
        std::unordered_map<std::string, std::string> map_vphys_text{};
        std::unordered_map<std::string, std::size_t> map_vphys_sections{};
        std::unordered_map<std::string, std::size_t> map_raw_index{};
        std::size_t map_collision_assets = 0;
        std::size_t parsed_assets = 0;
        std::size_t failed_assets = 0;
        std::size_t raw_dumped_assets = 0;
        std::size_t parsed_vpk_sources = 0;
        for (const auto& vpk_path : vpk_sources) {
            std::vector<std::uint8_t> dir_bytes{};
            if (!ReadWholeFile(vpk_path, dir_bytes)) {
                continue;
            }

            std::size_t data_section_offset = 0;
            std::vector<VpkFileEntry> entries{};
            if (!ParseVpkDirectoryEntries(dir_bytes, data_section_offset, entries)) {
                continue;
            }
            ++parsed_vpk_sources;

            for (const auto& e : entries) {
                const bool maybe_map_path = StartsWith(e.full_path, "maps/")
                    || EndsWith(e.full_path, ".vphys_c")
                    || EndsWith(e.full_path, ".vmap_c");
                if (!maybe_map_path) {
                    continue;
                }
                if (!EndsWith(e.full_path, ".vphys_c") && !EndsWith(e.full_path, ".vmap_c")) {
                    continue;
                }
                ++map_collision_assets;

                const std::string token = MapTokenFromPath(e.full_path);
                if (token.empty()) {
                    ++failed_assets;
                    continue;
                }

                std::vector<std::uint8_t> payload{};
                if (!ReadVpkEntryPayload(vpk_path, dir_bytes, data_section_offset, e, payload) || payload.empty()) {
                    ++failed_assets;
                    continue;
                }

                {
                    std::string ext = ".bin";
                    const std::size_t dot = e.full_path.find_last_of('.');
                    if (dot != std::string::npos) {
                        ext = e.full_path.substr(dot);
                    }
                    std::error_code raw_ec{};
                    const std::filesystem::path raw_dir = tri_root / "_raw_collision_assets" / token;
                    std::filesystem::create_directories(raw_dir, raw_ec);
                    if (!raw_ec) {
                        const std::size_t idx = map_raw_index[token]++;
                        const std::filesystem::path raw_file = raw_dir / (std::to_string(static_cast<unsigned long long>(idx)) + ext);
                        std::ofstream raw_out(raw_file, std::ios::binary | std::ios::trunc);
                        if (raw_out) {
                            raw_out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
                            if (raw_out.good()) {
                                ++raw_dumped_assets;
                            }
                        }
                    }
                }

                const std::string printable = ExtractPrintableText(std::span<const std::uint8_t>(payload.data(), payload.size()));
                if (!printable.empty()) {
                    AppendCollisionTextSection(map_vphys_text, map_vphys_sections, token, e.full_path, printable);
                }

                std::vector<float>& tri = map_triangles[token];
                const std::size_t before = tri.size() / 9;
                const std::size_t added = ParseCollisionTrianglesFromPayload(std::span<const std::uint8_t>(payload.data(), payload.size()), tri);
                if (added > 0) {
                    ++parsed_assets;
                    ++map_source_count[token];
                } else {
                    // keep map present only if something was parsed
                    if (before == 0 && tri.empty()) {
                        map_triangles.erase(token);
                    }
                }
            }
        }

        std::size_t decompiled_vphys_files = 0;
        std::size_t decompiled_triangles_added = 0;
        const std::filesystem::path s2v = ResolveSource2ViewerCliPath();
        if (!s2v.empty()) {
            const std::filesystem::path decomp_root = tri_root / "_decompiled_vphys";
            std::error_code dec_ec{};
            std::filesystem::create_directories(decomp_root, dec_ec);
            if (!dec_ec) {
                for (const auto& vpk_path : vpk_sources) {
                    const std::string map_token = ToLowerAscii(vpk_path.stem().string());
                    if (map_token == "pak01_dir") {
                        continue;
                    }
                    const std::filesystem::path out_dir = decomp_root / map_token;
                    std::filesystem::create_directories(out_dir, dec_ec);
                    if (dec_ec) {
                        continue;
                    }

                    const std::wstring cmd = L"\"" + ToWide(s2v.string()) + L"\" "
                        L"-i \"" + ToWide(vpk_path.string()) + L"\" "
                        L"-d -e \"vphys_c\" -f \"maps/\" "
                        L"-o \"" + ToWide(out_dir.string()) + L"\" "
                        L"--threads 4";
                    DWORD exit_code = 1;
                    if (!RunProcessHidden(cmd, exit_code, 240000) || exit_code != 0) {
                        continue;
                    }
                }

                std::error_code scan_ec{};
                for (const auto& it : std::filesystem::recursive_directory_iterator(decomp_root, std::filesystem::directory_options::skip_permission_denied, scan_ec)) {
                    if (scan_ec || !it.is_regular_file(scan_ec)) {
                        continue;
                    }
                    const std::string lower = NormalizePathLower(it.path().generic_string());
                    if (!EndsWith(lower, ".vphys")) {
                        continue;
                    }
                    ++decompiled_vphys_files;

                    std::string text{};
                    if (!ReadWholeTextFile(it.path(), text) || text.empty()) {
                        continue;
                    }

                    std::string token = MapTokenFromPath(lower);
                    if (token.empty()) {
                        token = ToLowerAscii(it.path().parent_path().filename().string());
                    }
                    if (token.empty()) {
                        continue;
                    }

                    AppendCollisionTextSection(
                        map_vphys_text,
                        map_vphys_sections,
                        token,
                        it.path().generic_string(),
                        text
                    );

                    std::vector<float>& tri = map_triangles[token];
                    if (tri.empty()) {
                        const std::vector<std::uint8_t> bytes(text.begin(), text.end());
                        const std::size_t added = ParseCollisionTrianglesFromPayload(std::span<const std::uint8_t>(bytes.data(), bytes.size()), tri);
                        if (added > 0) {
                            decompiled_triangles_added += added;
                            ++map_source_count[token];
                        } else if (tri.empty()) {
                            map_triangles.erase(token);
                        }
                    }
                }
            }
        }

        std::error_code ec{};
        std::filesystem::create_directories(tri_root, ec);
        if (ec) {
            std::cerr << "Failed to create output tri directory: " << tri_root.string() << "\n";
            return 1;
        }

        std::size_t exported_maps = 0;
        std::size_t exported_triangles = 0;
        for (const auto& [token, tri_data] : map_triangles) {
            if (tri_data.empty() || (tri_data.size() % 9u) != 0u) {
                continue;
            }
            const std::filesystem::path out_file = tri_root / (token + ".tri");
            std::ofstream out(out_file, std::ios::binary | std::ios::trunc);
            if (!out) {
                continue;
            }
            out.write(reinterpret_cast<const char*>(tri_data.data()), static_cast<std::streamsize>(tri_data.size() * sizeof(float)));
            if (!out.good()) {
                continue;
            }
            ++exported_maps;
            exported_triangles += (tri_data.size() / 9u);
        }

        std::size_t exported_vphys_maps = 0;
        for (const auto& [token, vphys_text] : map_vphys_text) {
            if (token.empty() || vphys_text.empty()) {
                continue;
            }
            const std::filesystem::path out_file = tri_root / (token + ".vphys");
            std::ofstream out(out_file, std::ios::binary | std::ios::trunc);
            if (!out) {
                continue;
            }
            out.write(vphys_text.data(), static_cast<std::streamsize>(vphys_text.size()));
            if (!out.good()) {
                continue;
            }
            ++exported_vphys_maps;
        }

        const std::filesystem::path summary_file = tri_root / "_collision_summary.txt";
        {
            std::ofstream summary(summary_file, std::ios::trunc);
            if (summary) {
                summary << "seed_vpk=" << dir_vpk.string() << "\n";
                summary << "parsed_vpk_sources=" << parsed_vpk_sources << "\n";
                summary << "map_collision_assets=" << map_collision_assets << "\n";
                summary << "parsed_assets=" << parsed_assets << "\n";
                summary << "failed_assets=" << failed_assets << "\n";
                summary << "raw_dumped_assets=" << raw_dumped_assets << "\n";
                summary << "decompiled_vphys_files=" << decompiled_vphys_files << "\n";
                summary << "decompiled_triangles_added=" << decompiled_triangles_added << "\n";
                summary << "exported_maps=" << exported_maps << "\n";
                summary << "exported_triangles=" << exported_triangles << "\n";
                summary << "exported_vphys_maps=" << exported_vphys_maps << "\n";
                for (const auto& [token, tri_data] : map_triangles) {
                    summary << token
                        << " triangles=" << (tri_data.size() / 9u)
                        << " tri_sources=" << map_source_count[token]
                        << " vphys_sections=" << map_vphys_sections[token]
                        << "\n";
                }
            }
        }

        std::cout << "tri_output: " << tri_root.string() << "\n";
        std::cout << "vphys_output: " << tri_root.string() << "\n";
        std::cout << "parsed_vpk_sources: " << parsed_vpk_sources << "\n";
        std::cout << "map_collision_assets: " << map_collision_assets << "\n";
        std::cout << "parsed_collision_assets: " << parsed_assets << "\n";
        std::cout << "failed_collision_assets: " << failed_assets << "\n";
        std::cout << "raw_collision_assets_dumped: " << raw_dumped_assets << "\n";
        std::cout << "decompiled_vphys_files: " << decompiled_vphys_files << "\n";
        std::cout << "decompiled_triangles_added: " << decompiled_triangles_added << "\n";
        std::cout << "exported_maps: " << exported_maps << "\n";
        std::cout << "exported_triangles: " << exported_triangles << "\n";
        std::cout << "exported_vphys_maps: " << exported_vphys_maps << "\n";
        return 0;
    }
}

static int RunParse(const std::filesystem::path& dir_vpk, std::size_t detail_limit = 40) {
    if (dir_vpk.empty() || !PathExistsNoThrow(dir_vpk)) {
        std::cerr << "VPK not found: " << dir_vpk.string() << "\n";
        return 1;
    }

    std::vector<std::uint8_t> dir_bytes{};
    if (!ReadWholeFile(dir_vpk, dir_bytes)) {
        std::cerr << "Failed to read VPK: " << dir_vpk.string() << "\n";
        return 1;
    }

    std::size_t data_section_offset = 0;
    std::vector<VpkFileEntry> entries{};
    if (!ParseVpkDirectoryEntries(dir_bytes, data_section_offset, entries)) {
        std::cerr << "Failed to parse VPK directory tree.\n";
        return 1;
    }

    std::unordered_set<std::string> map_tokens{};
    std::vector<const VpkFileEntry*> icon_entries{};
    for (const auto& e : entries) {
        if (IsMapAssetPath(e.full_path)) {
            const std::string token = MapTokenFromPath(e.full_path);
            if (!token.empty()) {
                map_tokens.insert(token);
            }
        }
        if (IsIconAssetPath(e.full_path)) {
            icon_entries.push_back(&e);
        }
    }

    std::cout << "vpk: " << dir_vpk.string() << "\n";
    std::cout << "entries: " << entries.size() << "\n";
    std::cout << "map_tokens: " << map_tokens.size() << "\n";
    std::size_t shown = 0;
    for (const auto& token : map_tokens) {
        if (shown++ >= 20) {
            break;
        }
        std::cout << "  map: " << token << "\n";
    }
    std::cout << "weapon_icon_entries: " << icon_entries.size() << "\n";

    std::size_t kv3_count = 0;
    std::size_t svg_embedded_count = 0;
    std::size_t kv3_binary_count = 0;
    std::size_t kv3_text_count = 0;
    std::size_t parse_fail_count = 0;
    std::size_t inspected = 0;
    for (const VpkFileEntry* ptr : icon_entries) {
        if (!ptr) {
            continue;
        }
        const auto& entry = *ptr;
        if (!EndsWith(entry.full_path, ".vsvg_c") && !EndsWith(entry.full_path, ".vtex_c")) {
            continue;
        }

        std::vector<std::uint8_t> payload{};
        if (!ReadVpkEntryPayload(dir_vpk, dir_bytes, data_section_offset, entry, payload) || payload.empty()) {
            ++parse_fail_count;
            continue;
        }

        const Kv3Result kv3 = ParseKv3FromPayload(std::span<const std::uint8_t>(payload.data(), payload.size()));
        ++inspected;
        if (kv3.kv3_detected) {
            ++kv3_count;
        }
        if (kv3.kv3_binary_detected) {
            ++kv3_binary_count;
        }
        if (kv3.kv3_text_detected) {
            ++kv3_text_count;
        }
        if (kv3.embedded_svg.has_value()) {
            ++svg_embedded_count;
        }

        if (inspected <= detail_limit) {
            std::cout << "icon_compiled: " << entry.full_path << "\n";
            std::cout << "  payload_bytes=" << payload.size() << " kv3=" << (kv3.kv3_detected ? "yes" : "no")
                << " kv3_binary=" << (kv3.kv3_binary_detected ? "yes" : "no")
                << " kv3_text=" << (kv3.kv3_text_detected ? "yes" : "no")
                << " embedded_svg=" << (kv3.embedded_svg.has_value() ? "yes" : "no") << "\n";
            if (!kv3.kv3_preview.empty()) {
                std::cout << "  kv3_preview: " << kv3.kv3_preview << "\n";
            }
            int field_lines = 0;
            for (const auto& [k, v] : kv3.interesting_fields) {
                if (field_lines++ >= 6) {
                    break;
                }
                std::cout << "  field[" << k << "]=" << EscapePreview(v, 100) << "\n";
            }
        }
    }

    std::cout << "compiled_icons_inspected: " << inspected << "\n";
    std::cout << "compiled_icons_kv3_parsed: " << kv3_count << "\n";
    std::cout << "compiled_icons_kv3_binary: " << kv3_binary_count << "\n";
    std::cout << "compiled_icons_kv3_text: " << kv3_text_count << "\n";
    std::cout << "compiled_icons_embedded_svg: " << svg_embedded_count << "\n";
    std::cout << "compiled_icons_failed_reads: " << parse_fail_count << "\n";
    return 0;
}

static void PrintMenu(const std::filesystem::path& auto_vpk) {
    std::cout << "===============================================================\n";
    std::cout << "            Project69 VPK + KV3 Parser Console UI            \n";
    std::cout << "===============================================================\n";
    std::cout << "Auto VPK: " << (auto_vpk.empty() ? "<not found>" : auto_vpk.string()) << "\n\n";
    std::cout << "[1] Parse with auto-detected VPK\n";
    std::cout << "[2] Parse with custom VPK path\n";
    std::cout << "[3] Export compiled map/icon assets to .kv3 (auto VPK)\n";
    std::cout << "[4] Export compiled map/icon assets to .kv3 (custom VPK)\n";
    std::cout << "[5] Export map collision .tri + .vphys files (auto VPK)\n";
    std::cout << "[6] Export map collision .tri + .vphys files (custom VPK)\n";
    std::cout << "[7] Set PROJECT69_CS2_PAK_PATH env in this session\n";
    std::cout << "[8] Exit\n\n";
}

int main(int argc, char** argv) {
    if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
        if (argc >= 3 && argv[2] && std::strcmp(argv[2], "--export-kv3") == 0) {
            std::filesystem::path export_root = std::filesystem::current_path() / "exports_kv3";
            if (argc >= 4 && argv[3] && argv[3][0] != '\0') {
                export_root = argv[3];
            }
            return ExportKv3Files(argv[1], export_root);
        }
        if (argc >= 3 && argv[2] && std::strcmp(argv[2], "--export-map-collision-tri") == 0) {
            std::filesystem::path tri_root = std::filesystem::current_path() / "exports_map_tri";
            if (argc >= 4 && argv[3] && argv[3][0] != '\0') {
                tri_root = argv[3];
            }
            return ExportMapCollisionTriFiles(argv[1], tri_root);
        }
        return RunParse(argv[1]);
    }

    for (;;) {
        std::filesystem::path auto_vpk = ResolvePakDirPath();
        PrintMenu(auto_vpk);
        std::cout << "Choose [1-8]: ";

        std::string choice{};
        if (!std::getline(std::cin, choice)) {
            return 0;
        }
        if (choice == "1") {
            if (auto_vpk.empty()) {
                std::cout << "\nNo auto VPK found.\n\n";
            } else {
                std::cout << "\n";
                (void)RunParse(auto_vpk);
                std::cout << "\n";
            }
        } else if (choice == "2") {
            std::cout << "Enter full VPK path: ";
            std::string custom{};
            if (!std::getline(std::cin, custom)) {
                return 0;
            }
            std::cout << "\n";
            (void)RunParse(custom);
            std::cout << "\n";
        } else if (choice == "3") {
            if (auto_vpk.empty()) {
                std::cout << "\nNo auto VPK found.\n\n";
            } else {
                const std::filesystem::path export_root = std::filesystem::current_path() / "exports_kv3";
                std::cout << "\n";
                (void)ExportKv3Files(auto_vpk, export_root);
                std::cout << "\n";
            }
        } else if (choice == "4") {
            std::cout << "Enter full VPK path: ";
            std::string custom{};
            if (!std::getline(std::cin, custom)) {
                return 0;
            }
            std::cout << "Enter export folder (blank = .\\exports_kv3): ";
            std::string out_dir{};
            if (!std::getline(std::cin, out_dir)) {
                return 0;
            }
            std::filesystem::path export_root = std::filesystem::current_path() / "exports_kv3";
            if (!out_dir.empty()) {
                export_root = out_dir;
            }
            std::cout << "\n";
            (void)ExportKv3Files(custom, export_root);
            std::cout << "\n";
        } else if (choice == "5") {
            if (auto_vpk.empty()) {
                std::cout << "\nNo auto VPK found.\n\n";
            } else {
                const std::filesystem::path tri_root = std::filesystem::current_path() / "exports_map_tri";
                std::cout << "\n";
                (void)ExportMapCollisionTriFiles(auto_vpk, tri_root);
                std::cout << "\n";
            }
        } else if (choice == "6") {
            std::cout << "Enter full VPK path: ";
            std::string custom{};
            if (!std::getline(std::cin, custom)) {
                return 0;
            }
            std::cout << "Enter tri/vphys export folder (blank = .\\exports_map_tri): ";
            std::string out_dir{};
            if (!std::getline(std::cin, out_dir)) {
                return 0;
            }
            std::filesystem::path tri_root = std::filesystem::current_path() / "exports_map_tri";
            if (!out_dir.empty()) {
                tri_root = out_dir;
            }
            std::cout << "\n";
            (void)ExportMapCollisionTriFiles(custom, tri_root);
            std::cout << "\n";
        } else if (choice == "7") {
            std::cout << "Enter VPK path for PROJECT69_CS2_PAK_PATH: ";
            std::string env_path{};
            if (!std::getline(std::cin, env_path)) {
                return 0;
            }
            if (!env_path.empty()) {
                SetEnvironmentVariableA("PROJECT69_CS2_PAK_PATH", env_path.c_str());
                std::cout << "Environment set for current process session.\n\n";
            } else {
                std::cout << "Skipped (empty path).\n\n";
            }
        } else if (choice == "8") {
            return 0;
        } else {
            std::cout << "\nInvalid option.\n\n";
        }
    }
}
