#include <iostream>
#include <windows.h>
#include <tlhelp32.h>
#include <cmath>
#include <thread>
#include <chrono>

/*
 * Vector class implementation as requested
 */
struct Vector3 {
    float x, y, z;

    Vector3 operator+(const Vector3& v) const { return { x + v.x, y + v.y, z + v.z }; }
    Vector3 operator-(const Vector3& v) const { return { x - v.x, y - v.y, z - v.z }; }
    Vector3 operator*(float f) const { return { x * f, y * f, z * f }; }
    Vector3 operator/(float f) const { return { x / f, y / f, z / f }; }

    bool IsZero() const { return x == 0.0f && y == 0.0f && z == 0.0f; }
};

/*
 * Memory reading function/class implementation
 */
class Memory {
public:
    HANDLE process_handle = NULL;
    uintptr_t client_base = 0;

    bool Attach(const char* process_name) {
        PROCESSENTRY32 entry;
        entry.dwSize = sizeof(PROCESSENTRY32);
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

        DWORD pid = 0;
        if (Process32First(snapshot, &entry)) {
            do {
                if (!_stricmp(entry.szExeFile, process_name)) {
                    pid = entry.th32ProcessID;
                    break;
                }
            } while (Process32Next(snapshot, &entry));
        }
        CloseHandle(snapshot);

        if (pid) {
            process_handle = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
            client_base = GetModuleBaseAddress(pid, "client.dll");
            return process_handle != NULL;
        }
        return false;
    }

    uintptr_t GetModuleBaseAddress(DWORD pid, const char* module_name) {
        uintptr_t base_address = 0;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot != INVALID_HANDLE_VALUE) {
            MODULEENTRY32 entry;
            entry.dwSize = sizeof(MODULEENTRY32);
            if (Module32First(snapshot, &entry)) {
                do {
                    if (!_stricmp(entry.szModule, module_name)) {
                        base_address = (uintptr_t)entry.modBaseAddr;
                        break;
                    }
                } while (Module32Next(snapshot, &entry));
            }
            CloseHandle(snapshot);
        }
        return base_address;
    }

    template <typename T>
    T Read(uintptr_t address) {
        T buffer;
        ReadProcessMemory(process_handle, (LPCVOID)address, &buffer, sizeof(T), NULL);
        return buffer;
    }
};

/*
 * Game Offsets (Example values, should be updated for specific game version)
 */
namespace offsets {
    constexpr uintptr_t dwLocalPlayerPawn = 0x2069B50;
    constexpr uintptr_t m_iShotsFired = 0x270C;
    constexpr uintptr_t m_aimPunchAngle = 0x16CC;
}

/*
 * Recoil Control System (RCS) Function
 * Includes: Angle to pixel conversion, SendInput implementation, Negation of X and scale
 */
void RunRCS(Memory& mem) {
    static Vector3 old_punch{ 0, 0, 0 };

    // Game sensitivity parameters
    const float m_yaw = 0.022f;
    const float ingamesensitivity = 2.0f; // This should ideally be read from game or config
    const float windowssensitivity = 1.0f;
    const float weapon_recoil_scale = 2.0f;

    uintptr_t local_player = mem.Read<uintptr_t>(mem.client_base + offsets::dwLocalPlayerPawn);
    if (!local_player) return;

    int shots_fired = mem.Read<int>(local_player + offsets::m_iShotsFired);
    Vector3 current_punch = mem.Read<Vector3>(local_player + offsets::m_aimPunchAngle);

    if (shots_fired > 1) {
        // Calculate the delta between current and previous punch
        Vector3 punch_delta = current_punch - old_punch;

        // Formula: pixels = angles / (m_yaw * ingamesensitivity * windowssensitivity)
        // Negate X axis as requested and multiply by weapon_recoil_scale
        float mouse_x = -punch_delta.y * weapon_recoil_scale / (m_yaw * ingamesensitivity * windowssensitivity);
        float mouse_y = punch_delta.x * weapon_recoil_scale / (m_yaw * ingamesensitivity * windowssensitivity);

        // SendInput to move the mouse
        INPUT input = { 0 };
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = MOUSEEVENTF_MOVE;
        input.mi.dx = (long)mouse_x;
        input.mi.dy = (long)mouse_y;
        SendInput(1, &input, sizeof(INPUT));
    }

    old_punch = current_punch;
}

/*
 * Main loop structure
 */
int main() {
    Memory mem;
    std::cout << "Waiting for game..." << std::endl;

    while (!mem.Attach("cs2.exe")) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    std::cout << "RCS Active." << std::endl;

    // Continuous loop during gameplay
    while (true) {
        RunRCS(mem);
        std::this_thread::sleep_for(std::chrono::milliseconds(1)); // High frequency loop
        
        // Safety exit check (optional)
        if (GetAsyncKeyState(VK_END) & 0x8000) break;
    }

    return 0;
}
