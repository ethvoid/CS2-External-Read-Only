#pragma once

#include <string>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <shared_mutex>
#include <atomic>
#include <unordered_map>
#include <functional>

#include "../memory/memory.h"
#include "offsets.h"
#include "offset_dumper.h"
#include "offset_updater.h"
#include "logger.h"

// ============================================================================
// OffsetManager — Validation, versioning, JSON persistence, thread-safe access
// ============================================================================
namespace OffsetManager {

    // ── State ──
    inline std::shared_mutex g_offset_mutex;
    inline std::atomic<bool>  g_offsets_ready{ false };
    inline std::atomic<int>   g_build_number{ 0 };
    inline std::string        g_offset_source{ "hardcoded" };
    inline std::string        g_cache_path{ "offsets_cache.json" };
    inline OffsetDumper::DumpResult g_last_dump_result{};

    // ── Build number from engine2.dll ──
    inline int ReadBuildNumber(const Memory& mem) {
        uintptr_t engine2 = mem.GetModuleAddress("engine2.dll");
        if (!engine2) return 0;

        // Scan for dwBuildNumber pattern
        uintptr_t match = mem.Scan("engine2.dll",
            "89 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? FF 15");
        if (!match) return 0;

        int32_t disp = mem.Read<int32_t>(match + 2);
        uintptr_t build_addr = match + 6 + disp;
        return mem.Read<int>(build_addr);
    }

    // ── Offset validation ──
    inline bool ValidateAllOffsets() {
        // Check global offsets are non-zero and in sane range (>0x1000, < 0x1FFFFFFF)
        auto check = [](std::ptrdiff_t v) {
            return v > 0x1000 && v < 0x1FFFFFFF;
        };

        bool ok = true;
        ok &= check(offsets::dwEntityList);
        ok &= check(offsets::dwLocalPlayerPawn);
        ok &= check(offsets::dwLocalPlayerController);
        ok &= check(offsets::dwViewAngles);
        ok &= check(offsets::dwViewMatrix);
        ok &= check(offsets::dwGlobalVars);
        // PlantedC4 may legitimately be 0 if no bomb entity exists, but the offset itself should be valid
        ok &= check(offsets::dwPlantedC4);

        // Check critical schema offsets are non-zero
        ok &= (schemas::C_BaseEntity::m_iHealth > 0);
        ok &= (schemas::C_BaseEntity::m_pGameSceneNode > 0);
        ok &= (schemas::CCSPlayerController::m_hPlayerPawn > 0);

        return ok;
    }

    // ── Simple JSON writer (no external dependency) ──
    inline std::string EscapeJson(const std::string& s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else out += c;
        }
        return out;
    }

    inline void AppendJsonField(std::ostringstream& os, const char* ns, const char* name,
                                 std::ptrdiff_t value, bool last = false) {
        os << "    \"" << ns << "::" << name << "\": " << value;
        if (!last) os << ",";
        os << "\n";
    }

    inline bool SaveToJson(const std::string& path, int build_number) {
        std::ostringstream os;
        os << "{\n";
        os << "  \"_meta\": {\n";

        // Timestamp
        std::time_t now = std::time(nullptr);
        char time_buf[64]{};
        struct tm local_tm{};
        localtime_s(&local_tm, &now);
        std::strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%S", &local_tm);
        os << "    \"timestamp\": \"" << time_buf << "\",\n";
        os << "    \"build_number\": " << build_number << ",\n";
        os << "    \"source\": \"" << EscapeJson(g_offset_source) << "\"\n";
        os << "  },\n";

        os << "  \"offsets\": {\n";
        // Global offsets
        os << "    \"dwEntityList\": " << offsets::dwEntityList << ",\n";
        os << "    \"dwLocalPlayerPawn\": " << offsets::dwLocalPlayerPawn << ",\n";
        os << "    \"dwLocalPlayerController\": " << offsets::dwLocalPlayerController << ",\n";
        os << "    \"dwViewAngles\": " << offsets::dwViewAngles << ",\n";
        os << "    \"dwViewMatrix\": " << offsets::dwViewMatrix << ",\n";
        os << "    \"dwGlobalVars\": " << offsets::dwGlobalVars << ",\n";
        os << "    \"dwPlantedC4\": " << offsets::dwPlantedC4 << "\n";
        os << "  },\n";

        os << "  \"schemas\": {\n";
        // Write all schema offsets
        AppendJsonField(os, "C_BaseEntity",     "m_iMaxHealth",     schemas::C_BaseEntity::m_iMaxHealth);
        AppendJsonField(os, "C_BaseEntity",     "m_iHealth",        schemas::C_BaseEntity::m_iHealth);
        AppendJsonField(os, "C_BaseEntity",     "m_iTeamNum",       schemas::C_BaseEntity::m_iTeamNum);
        AppendJsonField(os, "C_BaseEntity",     "m_vOldOrigin",     schemas::C_BaseEntity::m_vOldOrigin);
        AppendJsonField(os, "C_BaseEntity",     "m_fFlags",         schemas::C_BaseEntity::m_fFlags);
        AppendJsonField(os, "C_BaseEntity",     "m_hOwnerEntity",   schemas::C_BaseEntity::m_hOwnerEntity);
        AppendJsonField(os, "C_BaseEntity",     "m_pGameSceneNode", schemas::C_BaseEntity::m_pGameSceneNode);
        AppendJsonField(os, "C_BaseEntity",     "m_vecVelocity",    schemas::C_BaseEntity::m_vecVelocity);

        AppendJsonField(os, "CCSPlayerController", "m_hPlayerPawn",           schemas::CCSPlayerController::m_hPlayerPawn);
        AppendJsonField(os, "CCSPlayerController", "m_sSanitizedPlayerName",  schemas::CCSPlayerController::m_sSanitizedPlayerName);
        AppendJsonField(os, "CCSPlayerController", "m_iszPlayerName",         schemas::CCSPlayerController::m_iszPlayerName);
        AppendJsonField(os, "CCSPlayerController", "m_pInGameMoneyServices",  schemas::CCSPlayerController::m_pInGameMoneyServices);
        AppendJsonField(os, "CCSPlayerController", "m_iPing",                 schemas::CCSPlayerController::m_iPing);
        AppendJsonField(os, "CCSPlayerController", "m_bPawnHasDefuser",       schemas::CCSPlayerController::m_bPawnHasDefuser);
        AppendJsonField(os, "CCSPlayerController", "m_bPawnHasHelmet",        schemas::CCSPlayerController::m_bPawnHasHelmet);

        AppendJsonField(os, "C_BaseModelEntity", "m_vecViewOffset",  schemas::C_BaseModelEntity::m_vecViewOffset);

        AppendJsonField(os, "C_CSPlayerPawn",    "m_iIDEntIndex",       schemas::C_CSPlayerPawn::m_iIDEntIndex);
        AppendJsonField(os, "C_CSPlayerPawn",    "m_entitySpottedState",schemas::C_CSPlayerPawn::m_entitySpottedState);
        AppendJsonField(os, "C_CSPlayerPawn",    "m_bIsScoped",         schemas::C_CSPlayerPawn::m_bIsScoped);
        AppendJsonField(os, "C_CSPlayerPawn",    "m_bIsDefusing",       schemas::C_CSPlayerPawn::m_bIsDefusing);
        AppendJsonField(os, "C_CSPlayerPawn",    "m_ArmorValue",        schemas::C_CSPlayerPawn::m_ArmorValue);
        AppendJsonField(os, "C_CSPlayerPawn",    "m_aimPunchAngle",     schemas::C_CSPlayerPawn::m_aimPunchAngle);
        AppendJsonField(os, "C_CSPlayerPawn",    "m_iShotsFired",       schemas::C_CSPlayerPawn::m_iShotsFired);

        AppendJsonField(os, "EntitySpottedState_t", "m_bSpotted",       schemas::EntitySpottedState_t::m_bSpotted);
        AppendJsonField(os, "EntitySpottedState_t", "m_bSpottedByMask", schemas::EntitySpottedState_t::m_bSpottedByMask);

        AppendJsonField(os, "C_CSPlayerPawnBase", "m_pItemServices",          schemas::C_CSPlayerPawnBase::m_pItemServices);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_pObserverServices",      schemas::C_CSPlayerPawnBase::m_pObserverServices);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_pClippingWeapon",        schemas::C_CSPlayerPawnBase::m_pClippingWeapon);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_pWeaponServices",        schemas::C_CSPlayerPawnBase::m_pWeaponServices);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_flFlashBangTime",        schemas::C_CSPlayerPawnBase::m_flFlashBangTime);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_flFlashScreenshotAlpha", schemas::C_CSPlayerPawnBase::m_flFlashScreenshotAlpha);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_flFlashOverlayAlpha",    schemas::C_CSPlayerPawnBase::m_flFlashOverlayAlpha);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_flFlashMaxAlpha",        schemas::C_CSPlayerPawnBase::m_flFlashMaxAlpha);
        AppendJsonField(os, "C_CSPlayerPawnBase", "m_flFlashDuration",        schemas::C_CSPlayerPawnBase::m_flFlashDuration);

        AppendJsonField(os, "CPlayer_WeaponServices", "m_hMyWeapons",         schemas::CPlayer_WeaponServices::m_hMyWeapons);
        AppendJsonField(os, "CPlayer_WeaponServices", "m_hActiveWeapon",      schemas::CPlayer_WeaponServices::m_hActiveWeapon);

        AppendJsonField(os, "CPlayer_ObserverServices", "m_iObserverMode",   schemas::CPlayer_ObserverServices::m_iObserverMode);
        AppendJsonField(os, "CPlayer_ObserverServices", "m_hObserverTarget",  schemas::CPlayer_ObserverServices::m_hObserverTarget);

        AppendJsonField(os, "CCSPlayer_ItemServices", "m_bHasDefuser", schemas::CCSPlayer_ItemServices::m_bHasDefuser);
        AppendJsonField(os, "CCSPlayer_ItemServices", "m_bHasHelmet",  schemas::CCSPlayer_ItemServices::m_bHasHelmet);

        AppendJsonField(os, "CCSPlayerController_InGameMoneyServices", "m_iAccount",
                        schemas::CCSPlayerController_InGameMoneyServices::m_iAccount);

        // Grenades
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin", schemas::C_SmokeGrenadeProjectile::m_nSmokeEffectTickBegin);
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_bDidSmokeEffect",      schemas::C_SmokeGrenadeProjectile::m_bDidSmokeEffect);
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_vSmokeDetonationPos",   schemas::C_SmokeGrenadeProjectile::m_vSmokeDetonationPos);
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_VoxelFrameData",        schemas::C_SmokeGrenadeProjectile::m_VoxelFrameData);
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_nVoxelFrameDataSize",   schemas::C_SmokeGrenadeProjectile::m_nVoxelFrameDataSize);
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_nVoxelUpdate",          schemas::C_SmokeGrenadeProjectile::m_nVoxelUpdate);
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_bSmokeVolumeDataReceived", schemas::C_SmokeGrenadeProjectile::m_bSmokeVolumeDataReceived);
        AppendJsonField(os, "C_SmokeGrenadeProjectile", "m_bSmokeEffectSpawned",   schemas::C_SmokeGrenadeProjectile::m_bSmokeEffectSpawned);

        AppendJsonField(os, "C_BaseCSGrenadeProjectile", "m_nExplodeEffectIndex",     schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectIndex);
        AppendJsonField(os, "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin", schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectTickBegin);
        AppendJsonField(os, "C_BaseCSGrenadeProjectile", "m_flSpawnTime",             schemas::C_BaseCSGrenadeProjectile::m_flSpawnTime);

        AppendJsonField(os, "C_DecoyProjectile",    "m_nDecoyShotTick",  schemas::C_DecoyProjectile::m_nDecoyShotTick);
        AppendJsonField(os, "C_MolotovProjectile",  "m_bIsIncGrenade",   schemas::C_MolotovProjectile::m_bIsIncGrenade);

        AppendJsonField(os, "C_Inferno", "m_firePositions",       schemas::C_Inferno::m_firePositions);
        AppendJsonField(os, "C_Inferno", "m_bFireIsBurning",      schemas::C_Inferno::m_bFireIsBurning);
        AppendJsonField(os, "C_Inferno", "m_fireCount",           schemas::C_Inferno::m_fireCount);
        AppendJsonField(os, "C_Inferno", "m_nInfernoType",        schemas::C_Inferno::m_nInfernoType);
        AppendJsonField(os, "C_Inferno", "m_nFireEffectTickBegin", schemas::C_Inferno::m_nFireEffectTickBegin);

        AppendJsonField(os, "C_EconEntity",      "m_AttributeManager",    schemas::C_EconEntity::m_AttributeManager);
        AppendJsonField(os, "C_AttributeContainer", "m_Item",             schemas::C_AttributeContainer::m_Item);
        AppendJsonField(os, "C_EconItemView",    "m_iItemDefinitionIndex", schemas::C_EconItemView::m_iItemDefinitionIndex);

        AppendJsonField(os, "C_BasePlayerWeapon", "m_iClip1",        schemas::C_BasePlayerWeapon::m_iClip1);
        AppendJsonField(os, "C_BasePlayerWeapon", "m_pReserveAmmo",  schemas::C_BasePlayerWeapon::m_pReserveAmmo);

        AppendJsonField(os, "C_PlantedC4", "m_bBombTicking",      schemas::C_PlantedC4::m_bBombTicking);
        AppendJsonField(os, "C_PlantedC4", "m_nBombSite",         schemas::C_PlantedC4::m_nBombSite);
        AppendJsonField(os, "C_PlantedC4", "m_flC4Blow",          schemas::C_PlantedC4::m_flC4Blow);
        AppendJsonField(os, "C_PlantedC4", "m_bCannotBeDefused",  schemas::C_PlantedC4::m_bCannotBeDefused);
        AppendJsonField(os, "C_PlantedC4", "m_bHasExploded",      schemas::C_PlantedC4::m_bHasExploded);
        AppendJsonField(os, "C_PlantedC4", "m_flTimerLength",     schemas::C_PlantedC4::m_flTimerLength);
        AppendJsonField(os, "C_PlantedC4", "m_bBeingDefused",     schemas::C_PlantedC4::m_bBeingDefused);
        AppendJsonField(os, "C_PlantedC4", "m_bC4Activated",      schemas::C_PlantedC4::m_bC4Activated);
        AppendJsonField(os, "C_PlantedC4", "m_flDefuseLength",    schemas::C_PlantedC4::m_flDefuseLength);
        AppendJsonField(os, "C_PlantedC4", "m_flDefuseCountDown", schemas::C_PlantedC4::m_flDefuseCountDown);
        AppendJsonField(os, "C_PlantedC4", "m_bBombDefused",      schemas::C_PlantedC4::m_bBombDefused);
        AppendJsonField(os, "C_PlantedC4", "m_hBombDefuser",      schemas::C_PlantedC4::m_hBombDefuser, true);

        os << "  }\n";
        os << "}\n";

        std::ofstream file(path);
        if (!file.is_open()) return false;
        file << os.str();
        return true;
    }

    // ── Simple JSON number parser (no external dependency) ──
    inline bool ParseJsonNumber(const std::string& content, const std::string& key, std::ptrdiff_t& out) {
        std::string search = "\"" + key + "\":";
        size_t pos = content.find(search);
        if (pos == std::string::npos) {
            // Try with space after colon
            search = "\"" + key + "\": ";
            pos = content.find(search);
        }
        if (pos == std::string::npos) return false;

        pos += search.length();
        // Skip whitespace
        while (pos < content.size() && (content[pos] == ' ' || content[pos] == '\t')) ++pos;

        // Read number
        std::string num_str;
        while (pos < content.size() && (content[pos] >= '0' && content[pos] <= '9')) {
            num_str += content[pos++];
        }
        if (num_str.empty()) return false;

        try {
            out = static_cast<std::ptrdiff_t>(std::stoull(num_str));
            return true;
        } catch (...) {
            return false;
        }
    }

    inline int ParseJsonBuildNumber(const std::string& content) {
        std::ptrdiff_t val = 0;
        if (ParseJsonNumber(content, "build_number", val)) {
            return static_cast<int>(val);
        }
        return 0;
    }

    inline bool LoadFromJson(const std::string& path, int expected_build) {
        std::ifstream file(path);
        if (!file.is_open()) return false;

        std::string content((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());
        if (content.empty()) return false;

        // Check build number matches
        int cached_build = ParseJsonBuildNumber(content);
        if (expected_build > 0 && cached_build > 0 && cached_build != expected_build) {
            logger::warning("offset cache: build mismatch (cached=" + std::to_string(cached_build) +
                            " current=" + std::to_string(expected_build) + "), re-scanning");
            return false;
        }

        int loaded = 0;
        auto Load = [&](const std::string& key, std::ptrdiff_t& var) {
            std::ptrdiff_t val = 0;
            if (ParseJsonNumber(content, key, val) && val > 0) {
                var = val;
                ++loaded;
            }
        };

        // Global offsets
        Load("dwEntityList",            offsets::dwEntityList);
        Load("dwLocalPlayerPawn",       offsets::dwLocalPlayerPawn);
        Load("dwLocalPlayerController", offsets::dwLocalPlayerController);
        Load("dwViewAngles",            offsets::dwViewAngles);
        Load("dwViewMatrix",            offsets::dwViewMatrix);
        Load("dwGlobalVars",            offsets::dwGlobalVars);
        Load("dwPlantedC4",             offsets::dwPlantedC4);

        // Schema offsets (use namespace::field format)
        Load("C_BaseEntity::m_iMaxHealth",     schemas::C_BaseEntity::m_iMaxHealth);
        Load("C_BaseEntity::m_iHealth",        schemas::C_BaseEntity::m_iHealth);
        Load("C_BaseEntity::m_iTeamNum",       schemas::C_BaseEntity::m_iTeamNum);
        Load("C_BaseEntity::m_vOldOrigin",     schemas::C_BaseEntity::m_vOldOrigin);
        Load("C_BaseEntity::m_fFlags",         schemas::C_BaseEntity::m_fFlags);
        Load("C_BaseEntity::m_hOwnerEntity",   schemas::C_BaseEntity::m_hOwnerEntity);
        Load("C_BaseEntity::m_pGameSceneNode", schemas::C_BaseEntity::m_pGameSceneNode);
        Load("C_BaseEntity::m_vecVelocity",    schemas::C_BaseEntity::m_vecVelocity);

        Load("CCSPlayerController::m_hPlayerPawn",          schemas::CCSPlayerController::m_hPlayerPawn);
        Load("CCSPlayerController::m_sSanitizedPlayerName", schemas::CCSPlayerController::m_sSanitizedPlayerName);
        Load("CCSPlayerController::m_iszPlayerName",        schemas::CCSPlayerController::m_iszPlayerName);
        Load("CCSPlayerController::m_pInGameMoneyServices", schemas::CCSPlayerController::m_pInGameMoneyServices);
        Load("CCSPlayerController::m_iPing",                schemas::CCSPlayerController::m_iPing);
        Load("CCSPlayerController::m_bPawnHasDefuser",      schemas::CCSPlayerController::m_bPawnHasDefuser);
        Load("CCSPlayerController::m_bPawnHasHelmet",       schemas::CCSPlayerController::m_bPawnHasHelmet);

        Load("C_BaseModelEntity::m_vecViewOffset", schemas::C_BaseModelEntity::m_vecViewOffset);

        Load("C_CSPlayerPawn::m_iIDEntIndex",        schemas::C_CSPlayerPawn::m_iIDEntIndex);
        Load("C_CSPlayerPawn::m_entitySpottedState", schemas::C_CSPlayerPawn::m_entitySpottedState);
        Load("C_CSPlayerPawn::m_bIsScoped",          schemas::C_CSPlayerPawn::m_bIsScoped);
        Load("C_CSPlayerPawn::m_bIsDefusing",        schemas::C_CSPlayerPawn::m_bIsDefusing);
        Load("C_CSPlayerPawn::m_ArmorValue",         schemas::C_CSPlayerPawn::m_ArmorValue);
        Load("C_CSPlayerPawn::m_aimPunchAngle",      schemas::C_CSPlayerPawn::m_aimPunchAngle);
        Load("C_CSPlayerPawn::m_iShotsFired",        schemas::C_CSPlayerPawn::m_iShotsFired);

        Load("EntitySpottedState_t::m_bSpotted",       schemas::EntitySpottedState_t::m_bSpotted);
        Load("EntitySpottedState_t::m_bSpottedByMask", schemas::EntitySpottedState_t::m_bSpottedByMask);

        Load("C_CSPlayerPawnBase::m_pItemServices",          schemas::C_CSPlayerPawnBase::m_pItemServices);
        Load("C_CSPlayerPawnBase::m_pObserverServices",      schemas::C_CSPlayerPawnBase::m_pObserverServices);
        Load("C_CSPlayerPawnBase::m_pClippingWeapon",        schemas::C_CSPlayerPawnBase::m_pClippingWeapon);
        Load("C_CSPlayerPawnBase::m_pWeaponServices",        schemas::C_CSPlayerPawnBase::m_pWeaponServices);
        Load("C_CSPlayerPawnBase::m_flFlashBangTime",        schemas::C_CSPlayerPawnBase::m_flFlashBangTime);
        Load("C_CSPlayerPawnBase::m_flFlashScreenshotAlpha", schemas::C_CSPlayerPawnBase::m_flFlashScreenshotAlpha);
        Load("C_CSPlayerPawnBase::m_flFlashOverlayAlpha",    schemas::C_CSPlayerPawnBase::m_flFlashOverlayAlpha);
        Load("C_CSPlayerPawnBase::m_flFlashMaxAlpha",        schemas::C_CSPlayerPawnBase::m_flFlashMaxAlpha);
        Load("C_CSPlayerPawnBase::m_flFlashDuration",        schemas::C_CSPlayerPawnBase::m_flFlashDuration);

        Load("CPlayer_WeaponServices::m_hMyWeapons",         schemas::CPlayer_WeaponServices::m_hMyWeapons);
        Load("CPlayer_WeaponServices::m_hActiveWeapon",      schemas::CPlayer_WeaponServices::m_hActiveWeapon);

        Load("CPlayer_ObserverServices::m_iObserverMode",   schemas::CPlayer_ObserverServices::m_iObserverMode);
        Load("CPlayer_ObserverServices::m_hObserverTarget",  schemas::CPlayer_ObserverServices::m_hObserverTarget);

        Load("CCSPlayer_ItemServices::m_bHasDefuser", schemas::CCSPlayer_ItemServices::m_bHasDefuser);
        Load("CCSPlayer_ItemServices::m_bHasHelmet",  schemas::CCSPlayer_ItemServices::m_bHasHelmet);

        Load("CCSPlayerController_InGameMoneyServices::m_iAccount",
             schemas::CCSPlayerController_InGameMoneyServices::m_iAccount);

        Load("C_SmokeGrenadeProjectile::m_nSmokeEffectTickBegin", schemas::C_SmokeGrenadeProjectile::m_nSmokeEffectTickBegin);
        Load("C_SmokeGrenadeProjectile::m_bDidSmokeEffect",      schemas::C_SmokeGrenadeProjectile::m_bDidSmokeEffect);
        Load("C_SmokeGrenadeProjectile::m_vSmokeDetonationPos",   schemas::C_SmokeGrenadeProjectile::m_vSmokeDetonationPos);
        Load("C_SmokeGrenadeProjectile::m_VoxelFrameData",        schemas::C_SmokeGrenadeProjectile::m_VoxelFrameData);
        Load("C_SmokeGrenadeProjectile::m_nVoxelFrameDataSize",   schemas::C_SmokeGrenadeProjectile::m_nVoxelFrameDataSize);
        Load("C_SmokeGrenadeProjectile::m_nVoxelUpdate",          schemas::C_SmokeGrenadeProjectile::m_nVoxelUpdate);
        Load("C_SmokeGrenadeProjectile::m_bSmokeVolumeDataReceived", schemas::C_SmokeGrenadeProjectile::m_bSmokeVolumeDataReceived);
        Load("C_SmokeGrenadeProjectile::m_bSmokeEffectSpawned",   schemas::C_SmokeGrenadeProjectile::m_bSmokeEffectSpawned);

        Load("C_BaseCSGrenadeProjectile::m_nExplodeEffectIndex",     schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectIndex);
        Load("C_BaseCSGrenadeProjectile::m_nExplodeEffectTickBegin", schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectTickBegin);
        Load("C_BaseCSGrenadeProjectile::m_flSpawnTime",             schemas::C_BaseCSGrenadeProjectile::m_flSpawnTime);

        Load("C_DecoyProjectile::m_nDecoyShotTick",  schemas::C_DecoyProjectile::m_nDecoyShotTick);
        Load("C_MolotovProjectile::m_bIsIncGrenade", schemas::C_MolotovProjectile::m_bIsIncGrenade);

        Load("C_Inferno::m_firePositions",       schemas::C_Inferno::m_firePositions);
        Load("C_Inferno::m_bFireIsBurning",      schemas::C_Inferno::m_bFireIsBurning);
        Load("C_Inferno::m_fireCount",           schemas::C_Inferno::m_fireCount);
        Load("C_Inferno::m_nInfernoType",        schemas::C_Inferno::m_nInfernoType);
        Load("C_Inferno::m_nFireEffectTickBegin", schemas::C_Inferno::m_nFireEffectTickBegin);

        Load("C_EconEntity::m_AttributeManager",        schemas::C_EconEntity::m_AttributeManager);
        Load("C_AttributeContainer::m_Item",             schemas::C_AttributeContainer::m_Item);
        Load("C_EconItemView::m_iItemDefinitionIndex",   schemas::C_EconItemView::m_iItemDefinitionIndex);

        Load("C_BasePlayerWeapon::m_iClip1",       schemas::C_BasePlayerWeapon::m_iClip1);
        Load("C_BasePlayerWeapon::m_pReserveAmmo", schemas::C_BasePlayerWeapon::m_pReserveAmmo);

        Load("C_PlantedC4::m_bBombTicking",      schemas::C_PlantedC4::m_bBombTicking);
        Load("C_PlantedC4::m_nBombSite",         schemas::C_PlantedC4::m_nBombSite);
        Load("C_PlantedC4::m_flC4Blow",          schemas::C_PlantedC4::m_flC4Blow);
        Load("C_PlantedC4::m_bCannotBeDefused",  schemas::C_PlantedC4::m_bCannotBeDefused);
        Load("C_PlantedC4::m_bHasExploded",      schemas::C_PlantedC4::m_bHasExploded);
        Load("C_PlantedC4::m_flTimerLength",     schemas::C_PlantedC4::m_flTimerLength);
        Load("C_PlantedC4::m_bBeingDefused",     schemas::C_PlantedC4::m_bBeingDefused);
        Load("C_PlantedC4::m_bC4Activated",      schemas::C_PlantedC4::m_bC4Activated);
        Load("C_PlantedC4::m_flDefuseLength",    schemas::C_PlantedC4::m_flDefuseLength);
        Load("C_PlantedC4::m_flDefuseCountDown", schemas::C_PlantedC4::m_flDefuseCountDown);
        Load("C_PlantedC4::m_bBombDefused",      schemas::C_PlantedC4::m_bBombDefused);
        Load("C_PlantedC4::m_hBombDefuser",      schemas::C_PlantedC4::m_hBombDefuser);

        logger::info("offset cache: loaded " + std::to_string(loaded) + " offsets from " + path);
        return loaded > 0;
    }

    // ========================================================================
    // Initialize — full offset resolution pipeline
    // Fallback chain: pattern scan → JSON cache → hardcoded defaults
    // ========================================================================
    inline OffsetDumper::DumpResult Initialize(const Memory& mem, uintptr_t client_base,
                                                int startup_delay_ms = 0) {
        std::unique_lock lock(g_offset_mutex);

        // Read build number for versioning
        int build = ReadBuildNumber(mem);
        g_build_number.store(build);
        if (build > 0) {
            logger::info("offset manager: CS2 build number = " + std::to_string(build));
        }

        // Phase 0: Prefer local dump output when available
        constexpr const char* kLocalDumpOutputPath = "C:\\Users\\user\\Desktop\\project69\\dump\\output";
        if (offset_updater::TryUpdateFromDumpOutput(kLocalDumpOutputPath) && ValidateAllOffsets()) {
            OffsetDumper::DumpResult result{};
            result.source = "local_dump";
            g_offset_source = result.source;
            g_last_dump_result = result;

            if (SaveToJson(g_cache_path, build)) {
                logger::success("offset manager: saved offsets to " + g_cache_path);
            }

            logger::success("offset manager: validation passed");
            g_offsets_ready.store(true);
            return result;
        }

        // Phase 1: Try pattern scanning + schema walking
        auto result = OffsetDumper::Run(mem, client_base, startup_delay_ms);
        bool validated = ValidateAllOffsets();

        if ((result.global_found > 0 || result.schema_found > 0) && validated) {
            g_offset_source = result.source;
            g_last_dump_result = result;

            // Save to cache
            if (SaveToJson(g_cache_path, build)) {
                logger::success("offset manager: saved offsets to " + g_cache_path);
            }
        } else {
            if (result.global_found > 0 || result.schema_found > 0) {
                logger::warning("offset manager: scanned offsets incomplete/invalid, trying fallback sources...");
            }

            // Phase 2: Try loading from JSON cache
            logger::info("offset manager: trying cache...");
            if (LoadFromJson(g_cache_path, build) && ValidateAllOffsets()) {
                g_offset_source = "cache";
                result.source = "cache";
                logger::success("offset manager: loaded offsets from cache");
            } else {
                // Phase 3: Fall back to updater
                logger::info("offset manager: cache unavailable/invalid, attempting offset updater...");
                offset_updater::UpdateOffsets();

                if (ValidateAllOffsets()) {
                    g_offset_source = "updater";
                    result.source = "updater";
                    logger::success("offset manager: loaded offsets from updater");

                    if (SaveToJson(g_cache_path, build)) {
                        logger::success("offset manager: saved updater offsets to " + g_cache_path);
                    }
                } else {
                    // Phase 4: Fall back to hardcoded values (already in offsets.h)
                    g_offset_source = "hardcoded";
                    result.source = "hardcoded";
                    logger::warning("offset manager: using hardcoded fallback offsets");
                }
            }
        }

        // Validate
        if (ValidateAllOffsets()) {
            logger::success("offset manager: validation passed");
        } else {
            logger::warning("offset manager: some offsets failed validation");
        }

        g_offsets_ready.store(true);
        return result;
    }

    // ========================================================================
    // Refresh — re-scan offsets at runtime (e.g. via hotkey)
    // ========================================================================
    inline OffsetDumper::DumpResult Refresh(const Memory& mem, uintptr_t client_base) {
        logger::info("offset manager: refreshing offsets...");
        return Initialize(mem, client_base, 0);
    }

    // ========================================================================
    // Periodic health check
    // ========================================================================
    inline bool HealthCheck(const Memory& mem, uintptr_t client_base) {
        std::shared_lock lock(g_offset_mutex);
        return OffsetDumper::ValidateEntityList(mem, client_base) && ValidateAllOffsets();
    }

    // ========================================================================
    // Status string for overlay display
    // ========================================================================
    inline std::string GetStatusString() {
        std::shared_lock lock(g_offset_mutex);
        std::string status = "source: " + g_offset_source;
        int build = g_build_number.load();
        if (build > 0) {
            status += " | build: " + std::to_string(build);
        }
        status += " | ready: " + std::string(g_offsets_ready.load() ? "yes" : "no");
        return status;
    }

} // namespace OffsetManager
