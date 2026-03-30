#pragma once
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <deque>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

namespace logger {
    struct line_entry {
        std::string message{};
        WORD color{ 7 };
        ULONGLONG tick_ms{ 0 };
    };

    inline std::mutex g_log_mutex{};
    inline std::deque<line_entry> g_log_lines{};
    inline std::size_t g_log_capacity{ 2048 };
    inline FILE* g_log_file{ nullptr };
    inline bool g_console_output_enabled{ true };

    inline void EnsureLogFileOpenLocked() {
        if (g_log_file) {
            return;
        }
        g_log_file = std::fopen("noctryl_log.txt", "a");
        if (g_log_file) {
            std::time_t now = std::time(nullptr);
            char time_buf[64]{};
            struct tm local_tm{};
            localtime_s(&local_tm, &now);
            std::strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", &local_tm);
            std::fprintf(g_log_file, "\n===== SESSION START %s =====\n", time_buf);
            std::fflush(g_log_file);
        }
    }

    inline void WriteToFileLocked(const std::string& message) {
        EnsureLogFileOpenLocked();
        if (!g_log_file) {
            return;
        }
        ULONGLONG tick = GetTickCount64();
        unsigned long sec = static_cast<unsigned long>(tick / 1000ULL);
        unsigned long ms = static_cast<unsigned long>(tick % 1000ULL);
        std::fprintf(g_log_file, "[%lu.%03lu] %s\n", sec, ms, message.c_str());
        std::fflush(g_log_file);
    }

    inline void TrimBufferLocked() {
        while (g_log_lines.size() > g_log_capacity) {
            g_log_lines.pop_front();
        }
    }

    inline void set_capacity(std::size_t value) {
        const std::lock_guard<std::mutex> lock(g_log_mutex);
        if (value < 64u) value = 64u;
        if (value > 16384u) value = 16384u;
        g_log_capacity = value;
        TrimBufferLocked();
    }

    inline void set_console_output_enabled(bool enabled) {
        const std::lock_guard<std::mutex> lock(g_log_mutex);
        g_console_output_enabled = enabled;
    }

    inline std::vector<line_entry> snapshot(std::size_t max_lines = 0) {
        const std::lock_guard<std::mutex> lock(g_log_mutex);
        if (g_log_lines.empty()) {
            return {};
        }
        if (max_lines == 0 || max_lines >= g_log_lines.size()) {
            return std::vector<line_entry>(g_log_lines.begin(), g_log_lines.end());
        }
        return std::vector<line_entry>(
            g_log_lines.end() - static_cast<std::ptrdiff_t>(max_lines),
            g_log_lines.end());
    }

    inline void log(const std::string& message, WORD color = 7) {
        const std::lock_guard<std::mutex> lock(g_log_mutex);

        g_log_lines.push_back(line_entry{ message, color, GetTickCount64() });
        TrimBufferLocked();

        WriteToFileLocked(message);

        if (!g_console_output_enabled) {
            return;
        }

        HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hConsole == INVALID_HANDLE_VALUE || hConsole == nullptr) {
            return;
        }

        // Print [ noctryl.win ] in purple
        SetConsoleTextAttribute(hConsole, 13); // Light Purple
        std::cout << "[ noctryl.win ]";

        // Print -> in gray
        SetConsoleTextAttribute(hConsole, 8); // Gray
        std::cout << " -> ";

        // Print message in specified color
        SetConsoleTextAttribute(hConsole, color);
        std::cout << message << std::endl;

        // Reset color
        SetConsoleTextAttribute(hConsole, 7);
    }

    inline std::size_t get_line_count() {
        const std::lock_guard<std::mutex> lock(g_log_mutex);
        return g_log_lines.size();
    }

    inline void info(const std::string& message) { log(message, 15); } // White
    inline void success(const std::string& message) { log(message, 10); } // Green
    inline void error(const std::string& message) { log(message, 12); } // Red
    inline void warning(const std::string& message) { log(message, 14); } // Yellow
}
