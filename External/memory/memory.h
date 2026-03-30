#pragma once

#include <windows.h>
#include <tlhelp32.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

class Memory {
public:
    DWORD process_id{ 0 };
    HANDLE process_handle{ nullptr };
    DWORD last_found_pid{ 0 };
    DWORD last_open_error{ 0 };

    explicit Memory(const char* process_name) {
        UpdateProcess(process_name);
    }

    ~Memory() {
        if (process_handle) {
            CloseHandle(process_handle);
            process_handle = nullptr;
        }
    }

    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;

    Memory(Memory&& other) noexcept {
        process_id = std::exchange(other.process_id, 0);
        process_handle = std::exchange(other.process_handle, nullptr);
    }

    Memory& operator=(Memory&& other) noexcept {
        if (this == &other) {
            return *this;
        }
        if (process_handle) {
            CloseHandle(process_handle);
        }
        process_id = std::exchange(other.process_id, 0);
        process_handle = std::exchange(other.process_handle, nullptr);
        return *this;
    }

    void UpdateProcess(const char* process_name) {
        if (process_handle) {
            CloseHandle(process_handle);
            process_handle = nullptr;
        }
        process_id = 0;
        last_found_pid = 0;
        last_open_error = 0;

        if (!process_name || process_name[0] == '\0') {
            return;
        }

        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);

        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            return;
        }

        WCHAR wname[MAX_PATH]{};
        if (MultiByteToWideChar(CP_ACP, 0, process_name, -1, wname, MAX_PATH) == 0) {
            CloseHandle(snapshot);
            return;
        }

        if (Process32FirstW(snapshot, &entry)) {
            do {
                if (_wcsicmp(entry.szExeFile, wname) == 0) {
                    const DWORD pid = entry.th32ProcessID;
                    last_found_pid = pid;
                    HANDLE handle = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
                    if (!handle) {
                        handle = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                    }
                    if (!handle) {
                        last_open_error = GetLastError();
                        continue;
                    }

                    process_id = pid;
                    process_handle = handle;
                    last_open_error = 0;
                    break;
                }
            } while (Process32NextW(snapshot, &entry));
        }

        CloseHandle(snapshot);
    }

    bool IsValid() const {
        return process_handle != nullptr;
    }

    uintptr_t GetModuleAddress(const char* module_name) const {
        if (!process_id || !module_name || module_name[0] == '\0') {
            return 0;
        }

        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);

        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, process_id);
        if (snapshot == INVALID_HANDLE_VALUE) {
            return 0;
        }

        uintptr_t base_address = 0;
        WCHAR wname[MAX_PATH]{};
        if (MultiByteToWideChar(CP_ACP, 0, module_name, -1, wname, MAX_PATH) == 0) {
            CloseHandle(snapshot);
            return 0;
        }

        if (Module32FirstW(snapshot, &entry)) {
            do {
                if (_wcsicmp(entry.szModule, wname) == 0) {
                    base_address = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                    break;
                }
            } while (Module32NextW(snapshot, &entry));
        }

        CloseHandle(snapshot);
        return base_address;
    }

    template <typename T>
    T Read(uintptr_t address) const {
        static_assert(std::is_trivially_copyable_v<T>, "Memory::Read requires trivially copyable type");
        if (!process_handle || address == 0) {
            return T{};
        }

        T buffer{};
        SIZE_T bytes_read = 0;
        if (!ReadProcessMemory(process_handle, reinterpret_cast<LPCVOID>(address), &buffer, sizeof(T), &bytes_read) ||
            bytes_read != sizeof(T)) {
            return T{};
        }
        return buffer;
    }

    bool ReadBytes(uintptr_t address, void* out_buffer, std::size_t size) const {
        if (!process_handle || address == 0 || !out_buffer || size == 0) {
            return false;
        }

        SIZE_T bytes_read = 0;
        return ReadProcessMemory(
            process_handle,
            reinterpret_cast<LPCVOID>(address),
            out_buffer,
            size,
            &bytes_read) != 0
            && bytes_read == size;
    }

    bool Protect(void* address, std::size_t size, DWORD protect, DWORD* old_protect) const {
        if (!process_handle || !address || size == 0 || !old_protect) {
            return false;
        }
        return VirtualProtectEx(process_handle, address, size, protect, old_protect) != 0;
    }

    uintptr_t Scan(const char* module_name, const char* pattern) const {
        if (!process_handle || !process_id || !module_name || !pattern || pattern[0] == '\0') {
            return 0;
        }

        const uintptr_t module_base = GetModuleAddress(module_name);
        if (!module_base) {
            return 0;
        }

        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, process_id);
        if (snapshot == INVALID_HANDLE_VALUE) {
            return 0;
        }

        std::size_t module_size = 0;
        WCHAR wname[MAX_PATH]{};
        if (MultiByteToWideChar(CP_ACP, 0, module_name, -1, wname, MAX_PATH) == 0) {
            CloseHandle(snapshot);
            return 0;
        }

        if (Module32FirstW(snapshot, &entry)) {
            do {
                if (_wcsicmp(entry.szModule, wname) == 0) {
                    module_size = static_cast<std::size_t>(entry.modBaseSize);
                    break;
                }
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);

        if (!module_size) {
            return 0;
        }

        auto parse_pattern = [](std::string_view pat) {
            std::vector<int> bytes;
            bytes.reserve(pat.size() / 2);

            auto hex_to_int = [](char ch) -> int {
                if (ch >= '0' && ch <= '9') return ch - '0';
                if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
                if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
                return -1;
            };

            for (std::size_t i = 0; i < pat.size();) {
                const char c = pat[i];
                if (c == ' ' || c == '\t') {
                    ++i;
                    continue;
                }
                if (c == '?') {
                    bytes.push_back(-1);
                    ++i;
                    if (i < pat.size() && pat[i] == '?') {
                        ++i;
                    }
                    continue;
                }

                if (i + 1 >= pat.size()) {
                    return std::vector<int>{};
                }
                const int hi = hex_to_int(pat[i]);
                const int lo = hex_to_int(pat[i + 1]);
                if (hi < 0 || lo < 0) {
                    return std::vector<int>{};
                }
                bytes.push_back((hi << 4) | lo);
                i += 2;
            }
            return bytes;
        };

        const std::vector<int> pattern_bytes = parse_pattern(pattern);
        if (pattern_bytes.empty() || pattern_bytes.size() > module_size) {
            return 0;
        }

        const std::size_t chunk_size = 4 * 1024 * 1024;
        const std::size_t overlap = pattern_bytes.size() - 1;
        std::vector<uint8_t> chunk(chunk_size + overlap);

        for (std::size_t offset = 0; offset < module_size; offset += chunk_size) {
            const std::size_t read_size = (std::min)(chunk_size + overlap, module_size - offset);
            SIZE_T bytes_read = 0;
            if (!ReadProcessMemory(process_handle, reinterpret_cast<LPCVOID>(module_base + offset), chunk.data(), read_size, &bytes_read) || bytes_read == 0) {
                continue;
            }

            const std::size_t scan_end = bytes_read >= pattern_bytes.size() ? bytes_read - pattern_bytes.size() : 0;
            for (std::size_t i = 0; i <= scan_end; ++i) {
                bool found = true;
                for (std::size_t j = 0; j < pattern_bytes.size(); ++j) {
                    const int needle = pattern_bytes[j];
                    if (needle != -1 && chunk[i + j] != static_cast<uint8_t>(needle)) {
                        found = false;
                        break;
                    }
                }
                if (found) {
                    return module_base + offset + i;
                }
            }
        }

        return 0;
    }
};
