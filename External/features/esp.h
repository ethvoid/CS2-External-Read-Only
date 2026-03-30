#pragma once
#include "../memory/memory.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace runtime::threading {
    struct EntitySnapshot;
    struct EspFrameCache;
}

struct ID3D11ShaderResourceView;

class ESP {
public:
    static const char* EnsureMapCollisionParserCache(std::uint32_t cs2_pid = 0);
    static void PreloadStartupAssets(std::uint32_t cs2_pid = 0);
    static void WarmupAssets();
    static std::size_t ParsedWeaponIconCount();
    static const char* WeaponIconSourceTag();
    static std::size_t ParsedWeaponIconCountForMode(int mode);
    static const char* WeaponIconSourceTagForMode(int mode);
    static const char* WeaponIconDebugInfo();
    static const char* WeaponIconDebugInfoForMode(int mode);
    static ID3D11ShaderResourceView* GetWeaponIconTexture(std::uint16_t weapon_id, int* out_width = nullptr, int* out_height = nullptr);
    static const char* VisCheckDebugInfo();
    static std::size_t ParsedAgentModelCount();
    static std::size_t ParsedChamsTriangleCount();
    static bool IsEncryptedChamsMeshLoaded();
    static const char* ChamsMeshSourceTag();
    static void CollectEntitySnapshot(Memory& mem, uintptr_t client, runtime::threading::EntitySnapshot& out, bool collect_player_bones, bool map_vis_check_enabled);
    static void BuildThreadedEspFrame(const runtime::threading::EntitySnapshot& in, runtime::threading::EspFrameCache& out);
    static void SetThreadedEntitySnapshot(const runtime::threading::EntitySnapshot* snapshot);
    static void SetThreadedEspFrame(const runtime::threading::EspFrameCache* frame);
    static void Render(Memory& mem, uintptr_t client, int screen_width, int screen_height);
};
