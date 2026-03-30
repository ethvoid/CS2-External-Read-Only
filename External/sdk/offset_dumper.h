#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <cstdint>
#include <cstring>
#include <chrono>
#include <thread>

#include "../memory/memory.h"
#include "offsets.h"
#include "logger.h"

// ============================================================================
// OffsetDumper — Pattern scanning + SchemaSystem walking for CS2 offsets
// ============================================================================
namespace OffsetDumper {

    // ========================================================================
    // Utility: hex formatter (defined early for use throughout)
    // ========================================================================
    inline std::string ToHex(unsigned long long value) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%llX", value);
        return std::string(buf);
    }


    // ── Pattern entry: name, module, pattern string, instruction offset to RIP-relative displacement ──
    struct PatternEntry {
        const char* name;
        const char* module;
        const char* pattern;
        int         disp_offset;     // byte offset from match start to the 4-byte RIP displacement
        int         instr_length;    // total instruction length from match start (for RIP calc)
        std::ptrdiff_t* target;      // pointer to the inline variable to write
        // If true, the result is stored as an RVA (relative to module base) rather than absolute
        bool        store_rva;
    };

    // ── Fallback patterns: tried in order when primary fails ──
    struct FallbackEntry {
        const char* name;
        std::vector<PatternEntry> alternatives;
    };

    // ── SchemaSystem structures (Source 2 engine) ──
    namespace SchemaStructs {
        // CSchemaSystem virtual table → type scope list
        // These struct layouts match current CS2 builds
        struct SchemaClassFieldData {
            // Name pointer is at offset 0; fields are read via explicit offsets.
        };
    }

    // ── Schema field request ──
    struct SchemaFieldRequest {
        const char* class_name;
        const char* field_name;
        std::ptrdiff_t* target;
    };

    // ========================================================================
    // Pattern database for global offsets (client.dll)
    // Patterns derived from cs2-dumper signatures
    // disp_offset = offset from pattern match to the 4-byte RIP-relative displacement
    // instr_length = total length of the instruction (so RVA = match + disp_offset_value + instr_length)
    // ========================================================================
    inline std::vector<PatternEntry> GetGlobalPatterns() {
        return {
            // dwEntityList: lea rax, [rip+??] pattern in GetEntityByIndex
            { "dwEntityList",           "client.dll",
              "48 8B 0D ?? ?? ?? ?? 48 89 7C 24 ?? 8B FA C1 EB",
              3, 7, &offsets::dwEntityList, true },

            // dwLocalPlayerPawn
            { "dwLocalPlayerPawn",      "client.dll",
              "48 8D 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC 48 83 EC ?? 8B 0D",
              3, 7, &offsets::dwLocalPlayerPawn, true },

            // dwLocalPlayerController
            { "dwLocalPlayerController","client.dll",
              "48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 8B 88",
              3, 7, &offsets::dwLocalPlayerController, true },

            // dwViewAngles
            { "dwViewAngles",           "client.dll",
              "48 8B 0D ?? ?? ?? ?? 48 8B 01 48 FF 60 ?? 8B 0D",
              3, 7, &offsets::dwViewAngles, true },

            // dwViewMatrix
            { "dwViewMatrix",           "client.dll",
              "48 8D 0D ?? ?? ?? ?? 48 C1 E0 06",
              3, 7, &offsets::dwViewMatrix, true },

            // dwGlobalVars
            { "dwGlobalVars",           "client.dll",
              "48 89 0D ?? ?? ?? ?? 48 89 41",
              3, 7, &offsets::dwGlobalVars, true },

            // dwPlantedC4
            { "dwPlantedC4",            "client.dll",
              "48 8B 15 ?? ?? ?? ?? FF C0 48 8D 4C 24",
              3, 7, &offsets::dwPlantedC4, true },
        };
    }

    // ========================================================================
    // Fallback patterns (tried when primary fails)
    // ========================================================================
    inline std::vector<FallbackEntry> GetFallbackPatterns() {
        return {
            { "dwEntityList", {
                { "dwEntityList", "client.dll",
                  "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B F8 48 85 C0 74 ?? 48 8B 0D",
                  3, 7, &offsets::dwEntityList, true },
            }},
            { "dwLocalPlayerPawn", {
                { "dwLocalPlayerPawn", "client.dll",
                  "48 8D 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC 48 8D 05",
                  3, 7, &offsets::dwLocalPlayerPawn, true },
            }},
            { "dwLocalPlayerController", {
                { "dwLocalPlayerController", "client.dll",
                  "48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 8B 48",
                  3, 7, &offsets::dwLocalPlayerController, true },
            }},
            { "dwViewMatrix", {
                { "dwViewMatrix", "client.dll",
                  "48 8D 0D ?? ?? ?? ?? 48 C1 E0 06 48 03 C1",
                  3, 7, &offsets::dwViewMatrix, true },
            }},
            { "dwGlobalVars", {
                { "dwGlobalVars", "client.dll",
                  "48 89 15 ?? ?? ?? ?? 48 89 42",
                  3, 7, &offsets::dwGlobalVars, true },
            }},
        };
    }

    // ========================================================================
    // Schema field requests — all fields the cheat needs from the SchemaSystem
    // ========================================================================
    inline std::vector<SchemaFieldRequest> GetSchemaRequests() {
        return {
            // C_BaseEntity
            { "C_BaseEntity",                          "m_iMaxHealth",              &schemas::C_BaseEntity::m_iMaxHealth },
            { "C_BaseEntity",                          "m_iHealth",                 &schemas::C_BaseEntity::m_iHealth },
            { "C_BaseEntity",                          "m_iTeamNum",                &schemas::C_BaseEntity::m_iTeamNum },
            { "C_BaseEntity",                          "m_vOldOrigin",              &schemas::C_BaseEntity::m_vOldOrigin },
            { "C_BaseEntity",                          "m_fFlags",                  &schemas::C_BaseEntity::m_fFlags },
            { "C_BaseEntity",                          "m_hOwnerEntity",            &schemas::C_BaseEntity::m_hOwnerEntity },
            { "C_BaseEntity",                          "m_pGameSceneNode",          &schemas::C_BaseEntity::m_pGameSceneNode },
            { "C_BaseEntity",                          "m_vecVelocity",             &schemas::C_BaseEntity::m_vecVelocity },

            // CCSPlayerController
            { "CCSPlayerController",                   "m_hPlayerPawn",             &schemas::CCSPlayerController::m_hPlayerPawn },
            { "CCSPlayerController",                   "m_sSanitizedPlayerName",    &schemas::CCSPlayerController::m_sSanitizedPlayerName },
            { "CCSPlayerController",                   "m_iszPlayerName",           &schemas::CCSPlayerController::m_iszPlayerName },
            { "CCSPlayerController",                   "m_pInGameMoneyServices",    &schemas::CCSPlayerController::m_pInGameMoneyServices },
            { "CCSPlayerController",                   "m_iPing",                   &schemas::CCSPlayerController::m_iPing },
            { "CCSPlayerController",                   "m_bPawnHasDefuser",         &schemas::CCSPlayerController::m_bPawnHasDefuser },
            { "CCSPlayerController",                   "m_bPawnHasHelmet",          &schemas::CCSPlayerController::m_bPawnHasHelmet },

            // C_BaseModelEntity
            { "C_BaseModelEntity",                     "m_vecViewOffset",           &schemas::C_BaseModelEntity::m_vecViewOffset },

            // C_CSPlayerPawn
            { "C_CSPlayerPawn",                        "m_iIDEntIndex",             &schemas::C_CSPlayerPawn::m_iIDEntIndex },
            { "C_CSPlayerPawn",                        "m_entitySpottedState",      &schemas::C_CSPlayerPawn::m_entitySpottedState },
            { "C_CSPlayerPawn",                        "m_bIsScoped",               &schemas::C_CSPlayerPawn::m_bIsScoped },
            { "C_CSPlayerPawn",                        "m_bIsDefusing",             &schemas::C_CSPlayerPawn::m_bIsDefusing },
            { "C_CSPlayerPawn",                        "m_ArmorValue",              &schemas::C_CSPlayerPawn::m_ArmorValue },
            { "C_CSPlayerPawn",                        "m_aimPunchAngle",           &schemas::C_CSPlayerPawn::m_aimPunchAngle },
            { "C_CSPlayerPawn",                        "m_iShotsFired",             &schemas::C_CSPlayerPawn::m_iShotsFired },

            // EntitySpottedState_t
            { "EntitySpottedState_t",                  "m_bSpotted",                &schemas::EntitySpottedState_t::m_bSpotted },
            { "EntitySpottedState_t",                  "m_bSpottedByMask",          &schemas::EntitySpottedState_t::m_bSpottedByMask },

            // C_CSPlayerPawnBase
            { "C_CSPlayerPawnBase",                    "m_pWeaponServices",         &schemas::C_CSPlayerPawnBase::m_pWeaponServices },
            { "C_CSPlayerPawnBase",                    "m_pItemServices",           &schemas::C_CSPlayerPawnBase::m_pItemServices },
            { "C_CSPlayerPawnBase",                    "m_pObserverServices",       &schemas::C_CSPlayerPawnBase::m_pObserverServices },
            { "C_CSPlayerPawnBase",                    "m_pClippingWeapon",         &schemas::C_CSPlayerPawnBase::m_pClippingWeapon },
            { "C_CSPlayerPawnBase",                    "m_flFlashBangTime",         &schemas::C_CSPlayerPawnBase::m_flFlashBangTime },
            { "C_CSPlayerPawnBase",                    "m_flFlashScreenshotAlpha",  &schemas::C_CSPlayerPawnBase::m_flFlashScreenshotAlpha },
            { "C_CSPlayerPawnBase",                    "m_flFlashOverlayAlpha",     &schemas::C_CSPlayerPawnBase::m_flFlashOverlayAlpha },
            { "C_CSPlayerPawnBase",                    "m_flFlashMaxAlpha",         &schemas::C_CSPlayerPawnBase::m_flFlashMaxAlpha },
            { "C_CSPlayerPawnBase",                    "m_flFlashDuration",         &schemas::C_CSPlayerPawnBase::m_flFlashDuration },

            // CPlayer_WeaponServices
            { "CPlayer_WeaponServices",                "m_hMyWeapons",              &schemas::CPlayer_WeaponServices::m_hMyWeapons },
            { "CPlayer_WeaponServices",                "m_hActiveWeapon",           &schemas::CPlayer_WeaponServices::m_hActiveWeapon },

            // CPlayer_ObserverServices
            { "CPlayer_ObserverServices",              "m_iObserverMode",           &schemas::CPlayer_ObserverServices::m_iObserverMode },
            { "CPlayer_ObserverServices",              "m_hObserverTarget",         &schemas::CPlayer_ObserverServices::m_hObserverTarget },

            // CCSPlayer_ItemServices
            { "CCSPlayer_ItemServices",                "m_bHasDefuser",             &schemas::CCSPlayer_ItemServices::m_bHasDefuser },
            { "CCSPlayer_ItemServices",                "m_bHasHelmet",              &schemas::CCSPlayer_ItemServices::m_bHasHelmet },

            // CCSPlayerController_InGameMoneyServices
            { "CCSPlayerController_InGameMoneyServices","m_iAccount",              &schemas::CCSPlayerController_InGameMoneyServices::m_iAccount },

            // Grenades
            { "C_SmokeGrenadeProjectile",              "m_nSmokeEffectTickBegin",   &schemas::C_SmokeGrenadeProjectile::m_nSmokeEffectTickBegin },
            { "C_SmokeGrenadeProjectile",              "m_bDidSmokeEffect",         &schemas::C_SmokeGrenadeProjectile::m_bDidSmokeEffect },
            { "C_SmokeGrenadeProjectile",              "m_vSmokeDetonationPos",     &schemas::C_SmokeGrenadeProjectile::m_vSmokeDetonationPos },
            { "C_SmokeGrenadeProjectile",              "m_VoxelFrameData",          &schemas::C_SmokeGrenadeProjectile::m_VoxelFrameData },
            { "C_SmokeGrenadeProjectile",              "m_nVoxelFrameDataSize",     &schemas::C_SmokeGrenadeProjectile::m_nVoxelFrameDataSize },
            { "C_SmokeGrenadeProjectile",              "m_nVoxelUpdate",            &schemas::C_SmokeGrenadeProjectile::m_nVoxelUpdate },
            { "C_SmokeGrenadeProjectile",              "m_bSmokeVolumeDataReceived",&schemas::C_SmokeGrenadeProjectile::m_bSmokeVolumeDataReceived },
            { "C_SmokeGrenadeProjectile",              "m_bSmokeEffectSpawned",     &schemas::C_SmokeGrenadeProjectile::m_bSmokeEffectSpawned },

            { "C_BaseCSGrenadeProjectile",             "m_nExplodeEffectIndex",     &schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectIndex },
            { "C_BaseCSGrenadeProjectile",             "m_nExplodeEffectTickBegin", &schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectTickBegin },
            { "C_BaseCSGrenadeProjectile",             "m_flSpawnTime",             &schemas::C_BaseCSGrenadeProjectile::m_flSpawnTime },

            { "C_DecoyProjectile",                     "m_nDecoyShotTick",          &schemas::C_DecoyProjectile::m_nDecoyShotTick },
            { "C_MolotovProjectile",                   "m_bIsIncGrenade",           &schemas::C_MolotovProjectile::m_bIsIncGrenade },

            // Inferno
            { "C_Inferno",                             "m_firePositions",           &schemas::C_Inferno::m_firePositions },
            { "C_Inferno",                             "m_bFireIsBurning",          &schemas::C_Inferno::m_bFireIsBurning },
            { "C_Inferno",                             "m_fireCount",               &schemas::C_Inferno::m_fireCount },
            { "C_Inferno",                             "m_nInfernoType",            &schemas::C_Inferno::m_nInfernoType },
            { "C_Inferno",                             "m_nFireEffectTickBegin",    &schemas::C_Inferno::m_nFireEffectTickBegin },

            // Economy
            { "C_EconEntity",                          "m_AttributeManager",        &schemas::C_EconEntity::m_AttributeManager },
            { "C_AttributeContainer",                  "m_Item",                    &schemas::C_AttributeContainer::m_Item },
            { "C_EconItemView",                        "m_iItemDefinitionIndex",    &schemas::C_EconItemView::m_iItemDefinitionIndex },

            // Weapons
            { "C_BasePlayerWeapon",                    "m_iClip1",                  &schemas::C_BasePlayerWeapon::m_iClip1 },
            { "C_BasePlayerWeapon",                    "m_pReserveAmmo",            &schemas::C_BasePlayerWeapon::m_pReserveAmmo },

            // Planted C4
            { "C_PlantedC4",                           "m_bBombTicking",            &schemas::C_PlantedC4::m_bBombTicking },
            { "C_PlantedC4",                           "m_nBombSite",               &schemas::C_PlantedC4::m_nBombSite },
            { "C_PlantedC4",                           "m_flC4Blow",                &schemas::C_PlantedC4::m_flC4Blow },
            { "C_PlantedC4",                           "m_bCannotBeDefused",        &schemas::C_PlantedC4::m_bCannotBeDefused },
            { "C_PlantedC4",                           "m_bHasExploded",            &schemas::C_PlantedC4::m_bHasExploded },
            { "C_PlantedC4",                           "m_flTimerLength",           &schemas::C_PlantedC4::m_flTimerLength },
            { "C_PlantedC4",                           "m_bBeingDefused",           &schemas::C_PlantedC4::m_bBeingDefused },
            { "C_PlantedC4",                           "m_bC4Activated",            &schemas::C_PlantedC4::m_bC4Activated },
            { "C_PlantedC4",                           "m_flDefuseLength",          &schemas::C_PlantedC4::m_flDefuseLength },
            { "C_PlantedC4",                           "m_flDefuseCountDown",       &schemas::C_PlantedC4::m_flDefuseCountDown },
            { "C_PlantedC4",                           "m_bBombDefused",            &schemas::C_PlantedC4::m_bBombDefused },
            { "C_PlantedC4",                           "m_hBombDefuser",            &schemas::C_PlantedC4::m_hBombDefuser },
        };
    }

    // ========================================================================
    // Resolve a RIP-relative LEA/MOV instruction to an RVA from module base
    // match_addr = absolute address of pattern match
    // module_base = base address of the module
    // disp_offset = byte offset within the matched pattern to the 4-byte displacement
    // instr_length = total instruction length from match start
    // ========================================================================
    inline std::ptrdiff_t ResolveRipRelative(const Memory& mem, uintptr_t match_addr,
                                              uintptr_t module_base,
                                              int disp_offset, int instr_length) {
        // Read the 4-byte signed displacement
        int32_t displacement = mem.Read<int32_t>(match_addr + disp_offset);
        if (displacement == 0) return 0;

        // RIP-relative: absolute = match_addr + instr_length + displacement
        uintptr_t absolute = match_addr + instr_length + displacement;

        // Convert to RVA (relative to module base)
        return static_cast<std::ptrdiff_t>(absolute - module_base);
    }

    // ========================================================================
    // Pattern scan phase — resolve global offsets
    // ========================================================================
    inline int ScanGlobalOffsets(const Memory& mem) {
        int found = 0;
        int total = 0;

        auto patterns = GetGlobalPatterns();
        auto fallbacks = GetFallbackPatterns();

        // Build fallback lookup
        std::unordered_map<std::string, const FallbackEntry*> fb_map;
        for (const auto& fb : fallbacks) {
            fb_map[fb.name] = &fb;
        }

        uintptr_t client_base = mem.GetModuleAddress("client.dll");
        if (!client_base) {
            logger::error("offset dumper: failed to get client.dll base address");
            return 0;
        }

        for (const auto& pat : patterns) {
            ++total;
            uintptr_t match = mem.Scan(pat.module, pat.pattern);

            if (!match) {
                // Try fallbacks
                auto it = fb_map.find(pat.name);
                if (it != fb_map.end()) {
                    for (const auto& alt : it->second->alternatives) {
                        match = mem.Scan(alt.module, alt.pattern);
                        if (match) {
                            // Use alt's parameters
                            uintptr_t mod_base = mem.GetModuleAddress(alt.module);
                            if (mod_base) {
                                std::ptrdiff_t rva = ResolveRipRelative(mem, match, mod_base,
                                                                         alt.disp_offset, alt.instr_length);
                                if (rva > 0) {
                                    *alt.target = rva;
                                    ++found;
                                    logger::success("  [fallback] " + std::string(alt.name) +
                                                    " = 0x" + ToHex(rva));
                                    break;
                                }
                            }
                            match = 0; // reset so we continue trying
                        }
                    }
                }

                if (!match) {
                    logger::warning(std::string("  [!] pattern scan failed: ") + pat.name +
                                    " (keeping hardcoded fallback 0x" +
                                    ToHex(*pat.target) + ")");
                }
                continue;
            }

            uintptr_t mod_base = mem.GetModuleAddress(pat.module);
            if (!mod_base) continue;

            std::ptrdiff_t rva = ResolveRipRelative(mem, match, mod_base,
                                                     pat.disp_offset, pat.instr_length);
            if (rva > 0) {
                *pat.target = rva;
                ++found;
                logger::success(std::string("  ") + pat.name + " = 0x" + ToHex(rva));
            } else {
                logger::warning(std::string("  [!] RIP resolve failed: ") + pat.name);
            }
        }

        return found;
    }

    // ========================================================================
    // SchemaSystem walker — extract struct field offsets
    // ========================================================================

    // Source 2 SchemaSystem struct offsets (for reading remotely)
    namespace S2 {
        // CSchemaSystem (from schemasystem.dll, "SchemaSystem_001" interface)
        constexpr int kTypeScopesOffset = 0x190;       // CUtlVector<CSchemaSystemTypeScope*>

        // CSchemaSystemTypeScope
        constexpr int kScopeNameOffset  = 0x8;          // char[256] module name
        constexpr int kClassBindingsOffset = 0x558;     // CUtlTSHash<CSchemaClassInfo*>

        // CUtlTSHash layout (simplified for remote reading)
        constexpr int kHashBucketsOffset = 0x0;         // hash table memory block
        constexpr int kHashAllocCountOffset = 0x18;     // allocated count in memory block

        // CSchemaClassInfo
        constexpr int kClassNameOffset  = 0x10;         // const char* (pointer to name)
        constexpr int kFieldsOffset     = 0x28;         // CSchemaClassFieldData* fields array
        constexpr int kFieldCountOffset = 0x1C;         // uint16_t field count (may vary)

        // CSchemaClassFieldData (per-field)
        constexpr int kFieldNameOffset    = 0x0;        // const char* name
        constexpr int kFieldOffsetOffset  = 0x8;        // uint16_t offset in class
    }

    // Read a null-terminated string from remote process
    inline std::string ReadRemoteString(const Memory& mem, uintptr_t address, size_t max_len = 256) {
        if (!address) return "";
        char buf[260]{};
        size_t to_read = (max_len < sizeof(buf)) ? max_len : sizeof(buf) - 1;
        if (!mem.ReadBytes(address, buf, to_read)) return "";
        buf[to_read] = '\0';
        return std::string(buf);
    }

    inline int WalkSchemaSystem(const Memory& mem) {
        // Find schemasystem.dll
        uintptr_t schema_base = mem.GetModuleAddress("schemasystem.dll");
        if (!schema_base) {
            logger::error("offset dumper: schemasystem.dll not found");
            return 0;
        }

        // Scan for SchemaSystem_001 interface registration
        // Pattern: the CreateInterface export in schemasystem.dll points to the interface list
        // We scan for the specific interface name string reference
        uintptr_t schema_system_ptr = 0;

        // Method: scan for "SchemaSystem_001" string reference in schemasystem.dll
        // Then follow the interface registration to get the CSchemaSystem pointer
        // Alternative: use the CreateInterface pattern
        uintptr_t iface_match = mem.Scan("schemasystem.dll",
            "48 8D 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC 48 8D 05 ?? ?? ?? ?? C3");
        if (iface_match) {
            int32_t disp = mem.Read<int32_t>(iface_match + 3);
            schema_system_ptr = iface_match + 7 + disp;
        }

        if (!schema_system_ptr) {
            // Fallback: try to find via export table pattern
            iface_match = mem.Scan("schemasystem.dll",
                "48 8B 0D ?? ?? ?? ?? 48 85 C9 75 ?? 48 8D 0D ?? ?? ?? ??");
            if (iface_match) {
                int32_t disp = mem.Read<int32_t>(iface_match + 3);
                uintptr_t global_ptr = iface_match + 7 + disp;
                schema_system_ptr = mem.Read<uintptr_t>(global_ptr);
            }
        }

        if (!schema_system_ptr) {
            logger::error("offset dumper: failed to locate CSchemaSystem");
            return 0;
        }

        // Build request map for fast lookup: class_name -> [ {field_name, target_ptr}, ... ]
        auto reqs = GetSchemaRequests();
        std::unordered_map<std::string, std::vector<std::pair<std::string, std::ptrdiff_t*>>> request_map;
        for (const auto& req : reqs) {
            request_map[req.class_name].push_back({ req.field_name, req.target });
        }

        int found = 0;

        // Read type scope vector: { element array pointer, count, capacity }
        uintptr_t scope_array_ptr = mem.Read<uintptr_t>(schema_system_ptr + S2::kTypeScopesOffset);
        int scope_count = mem.Read<int>(schema_system_ptr + S2::kTypeScopesOffset + 0x8);

        if (!scope_array_ptr || scope_count <= 0 || scope_count > 64) {
            logger::error(std::string("offset dumper: invalid type scope list (ptr=0x") +
                          ToHex(scope_array_ptr) + " count=" + std::to_string(scope_count) + ")");
            return 0;
        }

        for (int s = 0; s < scope_count; ++s) {
            const uintptr_t scope_offset = static_cast<uintptr_t>(s) * sizeof(uintptr_t);
            uintptr_t scope_ptr = mem.Read<uintptr_t>(scope_array_ptr + scope_offset);
            if (!scope_ptr) continue;

            // Read scope name to filter to client.dll scope
            std::string scope_name = ReadRemoteString(mem, scope_ptr + S2::kScopeNameOffset, 128);
            
            // We primarily care about client.dll and server.dll scopes
            bool is_relevant = (scope_name.find("client.dll") != std::string::npos) ||
                               (scope_name.find("server.dll") != std::string::npos) ||
                               (scope_name.find("!GlobalTypes") != std::string::npos);
            if (!is_relevant) continue;

            // Walk the hash table of class bindings
            // CUtlTSHash stores elements in a memory block
            uintptr_t hash_base = scope_ptr + S2::kClassBindingsOffset;

            // Read the allocated block data
            // The CUtlTSHash contains an m_MemoryBlock with elements
            // Layout: CUtlMemoryPool at hash_base
            // We read the block list and element count
            int alloc_count = mem.Read<int>(hash_base + S2::kHashAllocCountOffset);
            if (alloc_count <= 0 || alloc_count > 65536) continue;

            // Read the elements array pointer
            uintptr_t elements_ptr = mem.Read<uintptr_t>(hash_base + S2::kHashBucketsOffset);
            if (!elements_ptr) continue;

            // Each element in the hash table is a pointer to CSchemaClassInfo
            // Walk through the allocated blocks
            // The hash table uses a free list structure, so we iterate over all blocks
            uintptr_t block_ptr = elements_ptr;
            int block_size = mem.Read<int>(hash_base + 0x4);   // element size
            int blocks_per_blob = mem.Read<int>(hash_base + 0xC); // blocks per allocation

            if (block_size <= 0 || block_size > 4096) block_size = 0x28;
            if (blocks_per_blob <= 0 || blocks_per_blob > 65536) blocks_per_blob = 256;

            // Iterate blob chain
            uintptr_t blob_ptr = mem.Read<uintptr_t>(hash_base + 0x10); // first blob
            int visited = 0;
            
            while (blob_ptr && visited < alloc_count + blocks_per_blob) {
                for (int e = 0; e < blocks_per_blob && visited < alloc_count; ++e) {
                    const uintptr_t element_offset = static_cast<uintptr_t>(e) * static_cast<uintptr_t>(block_size);
                    uintptr_t element_addr = blob_ptr + 0x10u + element_offset;
                    uintptr_t class_info = mem.Read<uintptr_t>(element_addr);
                    if (!class_info) {
                        ++visited;
                        continue;
                    }

                    // Read class name
                    uintptr_t name_ptr = mem.Read<uintptr_t>(class_info + S2::kClassNameOffset);
                    if (!name_ptr) {
                        ++visited;
                        continue;
                    }
                    std::string class_name = ReadRemoteString(mem, name_ptr, 128);
                    if (class_name.empty()) {
                        ++visited;
                        continue;
                    }

                    // Check if we need fields from this class
                    auto it = request_map.find(class_name);
                    if (it == request_map.end()) {
                        ++visited;
                        continue;
                    }

                    // Read field count and fields pointer
                    uint16_t field_count = mem.Read<uint16_t>(class_info + S2::kFieldCountOffset);
                    uintptr_t fields_ptr = mem.Read<uintptr_t>(class_info + S2::kFieldsOffset);

                    if (!fields_ptr || field_count == 0 || field_count > 4096) {
                        ++visited;
                        continue;
                    }

                    // Walk fields
                    for (uint16_t f = 0; f < field_count; ++f) {
                        const uintptr_t field_offset = static_cast<uintptr_t>(f) * 0x20u; // CSchemaClassFieldData is 0x20 bytes
                        uintptr_t field_addr = fields_ptr + field_offset;
                        uintptr_t fname_ptr = mem.Read<uintptr_t>(field_addr + S2::kFieldNameOffset);
                        if (!fname_ptr) continue;

                        std::string field_name = ReadRemoteString(mem, fname_ptr, 128);
                        if (field_name.empty()) continue;

                        // Check if this is a requested field
                        for (auto& [req_name, req_target] : it->second) {
                            if (field_name == req_name) {
                                uint16_t field_offset = mem.Read<uint16_t>(field_addr + S2::kFieldOffsetOffset);
                                if (field_offset > 0) {
                                    *req_target = static_cast<std::ptrdiff_t>(field_offset);
                                    ++found;
                                    logger::success(std::string("  ") + class_name + "::" + field_name +
                                                    " = 0x" + ToHex(field_offset));
                                }
                                break;
                            }
                        }
                    }
                    ++visited;
                }

                // Next blob in chain
                blob_ptr = mem.Read<uintptr_t>(blob_ptr);
            }
        }

        return found;
    }

    // ========================================================================
    // Cross-reference validation: verify dwEntityList by reading through it
    // ========================================================================
    inline bool ValidateEntityList(const Memory& mem, uintptr_t client_base) {
        if (offsets::dwEntityList == 0) return false;

        uintptr_t entity_list = mem.Read<uintptr_t>(client_base + offsets::dwEntityList);
        if (!entity_list) return false;

        // Try to read the first entry (should be a valid pointer or null)
        uintptr_t first_entry = mem.Read<uintptr_t>(entity_list + offsets::entity_list_entry);
        // Even if first_entry is 0 (no entities yet), the entity_list pointer itself being valid is sufficient
        return entity_list > 0x10000; // sanity: must be a plausible usermode address
    }


    // ========================================================================
    // Main entry point — call after Memory is attached and modules resolved
    // ========================================================================

    struct DumpResult {
        int global_found = 0;
        int global_total = 0;
        int schema_found = 0;
        int schema_total = 0;
        bool entity_list_valid = false;
        std::string source;   // "pattern_scan", "cache", "hardcoded"
    };

    inline DumpResult Run(const Memory& mem, uintptr_t client_base, int startup_delay_ms = 0) {
        DumpResult result;
        result.source = "pattern_scan";

        if (startup_delay_ms > 0) {
            logger::info(std::string("offset dumper: waiting ") + std::to_string(startup_delay_ms) +
                         "ms for CS2 to fully load...");
            std::this_thread::sleep_for(std::chrono::milliseconds(startup_delay_ms));
        }

        logger::info("=== OFFSET DUMPER ===");
        
        // Phase 1: Pattern scan for global offsets
        auto global_patterns = GetGlobalPatterns();
        result.global_total = static_cast<int>(global_patterns.size());
        
        logger::info(std::string("phase 1: scanning global offsets (") +
                     std::to_string(result.global_total) + " patterns)...");
        result.global_found = ScanGlobalOffsets(mem);

        // Phase 2: SchemaSystem walk for struct fields
        auto schema_reqs = GetSchemaRequests();
        result.schema_total = static_cast<int>(schema_reqs.size());

        logger::info(std::string("phase 2: walking SchemaSystem (") +
                     std::to_string(result.schema_total) + " fields)...");
        result.schema_found = WalkSchemaSystem(mem);

        // Phase 3: Validation
        logger::info("phase 3: validating critical offsets...");
        result.entity_list_valid = ValidateEntityList(mem, client_base);
        if (result.entity_list_valid) {
            logger::success("  entity list validation: OK");
        } else {
            logger::warning("  entity list validation: FAILED (may not be in-game)");
        }

        // Summary
        logger::info("=== DUMP COMPLETE ===");
        logger::success(std::string("global offsets: ") + std::to_string(result.global_found) + "/" +
                        std::to_string(result.global_total));
        logger::success(std::string("schema fields:  ") + std::to_string(result.schema_found) + "/" +
                        std::to_string(result.schema_total));

        if (result.global_found == 0 && result.schema_found == 0) {
            result.source = "hardcoded";
            logger::warning("offset dumper: scan found nothing, using hardcoded fallback values");
        } else if (result.global_found < result.global_total || result.schema_found < result.schema_total) {
            result.source = "mixed";
            logger::info("offset dumper: partial success, some offsets using hardcoded fallbacks");
        }

        return result;
    }

} // namespace OffsetDumper
