#pragma once

#include <string>
#include <fstream>
#include <filesystem>
#include <windows.h>
#include <wininet.h>
#include "offsets.h"
#include "logger.h"

#pragma comment(lib, "wininet.lib")

namespace offset_updater {

    inline std::string DownloadFile(const char* url) {
        HINTERNET hInternet = InternetOpenA("noctryl_updater", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
        if (!hInternet) return "";

        HINTERNET hConnect = InternetOpenUrlA(hInternet, url, NULL, 0, INTERNET_FLAG_RELOAD, 0);
        if (!hConnect) {
            InternetCloseHandle(hInternet);
            return "";
        }

        std::string result;
        char buffer[4096];
        DWORD bytesRead = 0;

        while (InternetReadFile(hConnect, buffer, sizeof(buffer), &bytesRead) && bytesRead > 0) {
            result.append(buffer, bytesRead);
        }

        InternetCloseHandle(hConnect);
        InternetCloseHandle(hInternet);
        return result;
    }

    inline std::string ReadFileText(const std::string& path) {
        std::ifstream file(path, std::ios::in | std::ios::binary);
        if (!file.is_open()) {
            return "";
        }
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    inline bool ParseAndSetOffset(const std::string& content, const char* offsetName, std::ptrdiff_t& targetVariable) {
        std::string searchKey = std::string(offsetName) + " = 0x";
        size_t pos = content.find(searchKey);
        if (pos != std::string::npos) {
            pos += searchKey.length();
            size_t endPos = content.find(";", pos);
            if (endPos != std::string::npos) {
                std::string hexStr = content.substr(pos, endPos - pos);
                try {
                    targetVariable = std::stoull(hexStr, nullptr, 16);
                    return true;
                } catch (...) {
                    return false;
                }
            }
        }
        return false;
    }

    inline bool ParseAndSetScopedOffset(
        const std::string& content,
        const char* className,
        const char* fieldName,
        std::ptrdiff_t& targetVariable
    ) {
        if (!className || !fieldName) {
            return false;
        }

        const std::string nsToken = std::string("namespace ") + className + " {";
        size_t nsPos = content.find(nsToken);
        while (nsPos != std::string::npos) {
            const size_t braceOpen = content.find('{', nsPos);
            if (braceOpen == std::string::npos) {
                return false;
            }

            int depth = 1;
            size_t i = braceOpen + 1;
            for (; i < content.size(); ++i) {
                const char ch = content[i];
                if (ch == '{') {
                    ++depth;
                } else if (ch == '}') {
                    --depth;
                    if (depth == 0) {
                        break;
                    }
                }
            }
            if (i >= content.size()) {
                return false;
            }

            const size_t blockStart = braceOpen + 1;
            const size_t blockEnd = i;
            const std::string fieldToken = std::string(fieldName) + " = 0x";
            const size_t localPos = content.find(fieldToken, blockStart);
            if (localPos != std::string::npos && localPos < blockEnd) {
                size_t valueStart = localPos + fieldToken.length();
                size_t valueEnd = content.find(';', valueStart);
                if (valueEnd != std::string::npos && valueEnd <= blockEnd) {
                    try {
                        targetVariable = std::stoull(content.substr(valueStart, valueEnd - valueStart), nullptr, 16);
                        return true;
                    } catch (...) {
                        return false;
                    }
                }
            }

            nsPos = content.find(nsToken, blockEnd);
        }

        return false;
    }

    inline int ApplyOffsetsFromContents(const std::string& offsetsContent, const std::string& clientDllContent) {
        int updatedCount = 0;

        auto Update = [&](const std::string& content, const char* name, std::ptrdiff_t& var) {
            if (ParseAndSetOffset(content, name, var)) {
                updatedCount++;
            } else {
                logger::error(std::string("failed to parse offset: ") + name);
            }
        };

        auto UpdateScoped = [&](const char* className, const char* fieldName, std::ptrdiff_t& var) {
            if (ParseAndSetScopedOffset(clientDllContent, className, fieldName, var)) {
                updatedCount++;
            } else {
                logger::error(std::string("failed to parse scoped offset: ") + className + "::" + fieldName);
            }
        };

        // offsets.hpp
        Update(offsetsContent, "dwEntityList", offsets::dwEntityList);
        Update(offsetsContent, "dwLocalPlayerPawn", offsets::dwLocalPlayerPawn);
        Update(offsetsContent, "dwLocalPlayerController", offsets::dwLocalPlayerController);
        Update(offsetsContent, "dwViewAngles", offsets::dwViewAngles);
        Update(offsetsContent, "dwViewMatrix", offsets::dwViewMatrix);
        Update(offsetsContent, "dwGlobalVars", offsets::dwGlobalVars);
        Update(offsetsContent, "dwPlantedC4", offsets::dwPlantedC4);

        // client_dll.hpp schemas
        Update(clientDllContent, "m_iMaxHealth", schemas::C_BaseEntity::m_iMaxHealth);
        Update(clientDllContent, "m_iHealth", schemas::C_BaseEntity::m_iHealth);
        Update(clientDllContent, "m_iTeamNum", schemas::C_BaseEntity::m_iTeamNum);
        Update(clientDllContent, "m_vOldOrigin", schemas::C_BaseEntity::m_vOldOrigin);
        Update(clientDllContent, "m_fFlags", schemas::C_BaseEntity::m_fFlags);
        Update(clientDllContent, "m_hOwnerEntity", schemas::C_BaseEntity::m_hOwnerEntity);
        Update(clientDllContent, "m_pGameSceneNode", schemas::C_BaseEntity::m_pGameSceneNode);
        Update(clientDllContent, "m_vecVelocity", schemas::C_BaseEntity::m_vecVelocity);

        Update(clientDllContent, "m_hPlayerPawn", schemas::CCSPlayerController::m_hPlayerPawn);
        Update(clientDllContent, "m_sSanitizedPlayerName", schemas::CCSPlayerController::m_sSanitizedPlayerName);
        Update(clientDllContent, "m_iszPlayerName", schemas::CCSPlayerController::m_iszPlayerName);
        Update(clientDllContent, "m_pInGameMoneyServices", schemas::CCSPlayerController::m_pInGameMoneyServices);
        Update(clientDllContent, "m_iPing", schemas::CCSPlayerController::m_iPing);
        Update(clientDllContent, "m_bPawnHasDefuser", schemas::CCSPlayerController::m_bPawnHasDefuser);
        Update(clientDllContent, "m_bPawnHasHelmet", schemas::CCSPlayerController::m_bPawnHasHelmet);

        Update(clientDllContent, "m_vecViewOffset", schemas::C_BaseModelEntity::m_vecViewOffset);

        Update(clientDllContent, "m_iIDEntIndex", schemas::C_CSPlayerPawn::m_iIDEntIndex);
        Update(clientDllContent, "m_entitySpottedState", schemas::C_CSPlayerPawn::m_entitySpottedState);
        Update(clientDllContent, "m_bIsScoped", schemas::C_CSPlayerPawn::m_bIsScoped);
        Update(clientDllContent, "m_bIsDefusing", schemas::C_CSPlayerPawn::m_bIsDefusing);
        Update(clientDllContent, "m_ArmorValue", schemas::C_CSPlayerPawn::m_ArmorValue);
        Update(clientDllContent, "m_aimPunchAngle", schemas::C_CSPlayerPawn::m_aimPunchAngle);
        Update(clientDllContent, "m_iShotsFired", schemas::C_CSPlayerPawn::m_iShotsFired);

        Update(clientDllContent, "m_bSpotted", schemas::EntitySpottedState_t::m_bSpotted);
        Update(clientDllContent, "m_bSpottedByMask", schemas::EntitySpottedState_t::m_bSpottedByMask);

        Update(clientDllContent, "m_pItemServices", schemas::C_CSPlayerPawnBase::m_pItemServices);
        Update(clientDllContent, "m_pObserverServices", schemas::C_CSPlayerPawnBase::m_pObserverServices);
        Update(clientDllContent, "m_pClippingWeapon", schemas::C_CSPlayerPawnBase::m_pClippingWeapon);
        UpdateScoped("C_CSPlayerPawnBase", "m_pWeaponServices", schemas::C_CSPlayerPawnBase::m_pWeaponServices);
        Update(clientDllContent, "m_flFlashBangTime", schemas::C_CSPlayerPawnBase::m_flFlashBangTime);
        Update(clientDllContent, "m_flFlashScreenshotAlpha", schemas::C_CSPlayerPawnBase::m_flFlashScreenshotAlpha);
        Update(clientDllContent, "m_flFlashOverlayAlpha", schemas::C_CSPlayerPawnBase::m_flFlashOverlayAlpha);
        Update(clientDllContent, "m_flFlashMaxAlpha", schemas::C_CSPlayerPawnBase::m_flFlashMaxAlpha);
        Update(clientDllContent, "m_flFlashDuration", schemas::C_CSPlayerPawnBase::m_flFlashDuration);

        UpdateScoped("CPlayer_WeaponServices", "m_hMyWeapons", schemas::CPlayer_WeaponServices::m_hMyWeapons);
        UpdateScoped("CPlayer_WeaponServices", "m_hActiveWeapon", schemas::CPlayer_WeaponServices::m_hActiveWeapon);

        Update(clientDllContent, "m_iObserverMode", schemas::CPlayer_ObserverServices::m_iObserverMode);
        Update(clientDllContent, "m_hObserverTarget", schemas::CPlayer_ObserverServices::m_hObserverTarget);

        Update(clientDllContent, "m_bHasDefuser", schemas::CCSPlayer_ItemServices::m_bHasDefuser);
        Update(clientDllContent, "m_bHasHelmet", schemas::CCSPlayer_ItemServices::m_bHasHelmet);

        Update(clientDllContent, "m_iAccount", schemas::CCSPlayerController_InGameMoneyServices::m_iAccount);

        Update(clientDllContent, "m_nSmokeEffectTickBegin", schemas::C_SmokeGrenadeProjectile::m_nSmokeEffectTickBegin);
        Update(clientDllContent, "m_bDidSmokeEffect", schemas::C_SmokeGrenadeProjectile::m_bDidSmokeEffect);
        Update(clientDllContent, "m_vSmokeDetonationPos", schemas::C_SmokeGrenadeProjectile::m_vSmokeDetonationPos);
        Update(clientDllContent, "m_VoxelFrameData", schemas::C_SmokeGrenadeProjectile::m_VoxelFrameData);
        Update(clientDllContent, "m_nVoxelFrameDataSize", schemas::C_SmokeGrenadeProjectile::m_nVoxelFrameDataSize);
        Update(clientDllContent, "m_nVoxelUpdate", schemas::C_SmokeGrenadeProjectile::m_nVoxelUpdate);
        Update(clientDllContent, "m_bSmokeVolumeDataReceived", schemas::C_SmokeGrenadeProjectile::m_bSmokeVolumeDataReceived);
        Update(clientDllContent, "m_bSmokeEffectSpawned", schemas::C_SmokeGrenadeProjectile::m_bSmokeEffectSpawned);

        Update(clientDllContent, "m_nExplodeEffectIndex", schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectIndex);
        Update(clientDllContent, "m_nExplodeEffectTickBegin", schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectTickBegin);
        Update(clientDllContent, "m_flSpawnTime", schemas::C_BaseCSGrenadeProjectile::m_flSpawnTime);

        Update(clientDllContent, "m_nDecoyShotTick", schemas::C_DecoyProjectile::m_nDecoyShotTick);
        Update(clientDllContent, "m_bIsIncGrenade", schemas::C_MolotovProjectile::m_bIsIncGrenade);

        Update(clientDllContent, "m_firePositions", schemas::C_Inferno::m_firePositions);
        Update(clientDllContent, "m_bFireIsBurning", schemas::C_Inferno::m_bFireIsBurning);
        Update(clientDllContent, "m_fireCount", schemas::C_Inferno::m_fireCount);
        Update(clientDllContent, "m_nInfernoType", schemas::C_Inferno::m_nInfernoType);
        Update(clientDllContent, "m_nFireEffectTickBegin", schemas::C_Inferno::m_nFireEffectTickBegin);

        UpdateScoped("C_EconEntity", "m_AttributeManager", schemas::C_EconEntity::m_AttributeManager);
        UpdateScoped("C_AttributeContainer", "m_Item", schemas::C_AttributeContainer::m_Item);
        UpdateScoped("C_EconItemView", "m_iItemDefinitionIndex", schemas::C_EconItemView::m_iItemDefinitionIndex);

        Update(clientDllContent, "m_iClip1", schemas::C_BasePlayerWeapon::m_iClip1);
        Update(clientDllContent, "m_pReserveAmmo", schemas::C_BasePlayerWeapon::m_pReserveAmmo);

        Update(clientDllContent, "m_bBombTicking", schemas::C_PlantedC4::m_bBombTicking);
        Update(clientDllContent, "m_nBombSite", schemas::C_PlantedC4::m_nBombSite);
        Update(clientDllContent, "m_flC4Blow", schemas::C_PlantedC4::m_flC4Blow);
        Update(clientDllContent, "m_bCannotBeDefused", schemas::C_PlantedC4::m_bCannotBeDefused);
        Update(clientDllContent, "m_bHasExploded", schemas::C_PlantedC4::m_bHasExploded);
        Update(clientDllContent, "m_flTimerLength", schemas::C_PlantedC4::m_flTimerLength);
        Update(clientDllContent, "m_bBeingDefused", schemas::C_PlantedC4::m_bBeingDefused);
        Update(clientDllContent, "m_bC4Activated", schemas::C_PlantedC4::m_bC4Activated);
        Update(clientDllContent, "m_flDefuseLength", schemas::C_PlantedC4::m_flDefuseLength);
        Update(clientDllContent, "m_flDefuseCountDown", schemas::C_PlantedC4::m_flDefuseCountDown);
        Update(clientDllContent, "m_bBombDefused", schemas::C_PlantedC4::m_bBombDefused);
        Update(clientDllContent, "m_hBombDefuser", schemas::C_PlantedC4::m_hBombDefuser);

        return updatedCount;
    }

    inline bool TryUpdateFromDumpOutput(const std::string& dumpOutputPath) {
        const std::filesystem::path base(dumpOutputPath);
        const std::string offsetsPath = (base / "offsets.hpp").string();
        const std::string clientPath = (base / "client_dll.hpp").string();

        std::string offsetsContent = ReadFileText(offsetsPath);
        std::string clientDllContent = ReadFileText(clientPath);
        if (offsetsContent.empty() || clientDllContent.empty()) {
            return false;
        }

        logger::info("loading offsets from local dump output: " + dumpOutputPath);
        const int updatedCount = ApplyOffsetsFromContents(offsetsContent, clientDllContent);
        logger::success(std::string("successfully updated ") + std::to_string(updatedCount) + " offsets from local dump output.");
        return updatedCount > 0;
    }

    inline void UpdateOffsets() {
        constexpr const char* kLocalDumpOutputPath = "C:\\Users\\user\\Desktop\\project69\\dump\\output";
        if (TryUpdateFromDumpOutput(kLocalDumpOutputPath)) {
            return;
        }

        logger::info("fetching latest offsets from a2x/cs2-dumper...");

        std::string offsetsContent = DownloadFile("https://raw.githubusercontent.com/a2x/cs2-dumper/main/output/offsets.hpp");
        if (offsetsContent.empty()) {
            logger::error("failed to download offsets.hpp, using hardcoded fallbacks.");
            return;
        }

        std::string clientDllContent = DownloadFile("https://raw.githubusercontent.com/a2x/cs2-dumper/main/output/client_dll.hpp");
        if (clientDllContent.empty()) {
            logger::error("failed to download client_dll.hpp, using hardcoded fallbacks.");
            return;
        }

        const int updatedCount = ApplyOffsetsFromContents(offsetsContent, clientDllContent);
        logger::success(std::string("successfully updated ") + std::to_string(updatedCount) + " offsets.");
    }

}
