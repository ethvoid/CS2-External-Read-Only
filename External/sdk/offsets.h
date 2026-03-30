#pragma once
#include <cstddef>
#include <cstdint>

namespace offsets {
    // client.dll.hpp
    inline std::ptrdiff_t dwEntityList = 0x24AF268;
    inline std::ptrdiff_t dwLocalPlayerPawn = 0x2069B50;
    inline std::ptrdiff_t dwLocalPlayerController = 0x22F4188;
    inline std::ptrdiff_t dwViewAngles = 0x231A648;
    inline std::ptrdiff_t dwViewMatrix = 0x230FF20;
    inline std::ptrdiff_t dwGlobalVars = 0x205E5C0;
    inline std::ptrdiff_t dwPlantedC4 = 0x2317740;

    // internal
    inline std::ptrdiff_t entity_list_entry = 0x10;
    inline std::ptrdiff_t entity_list_controller_stride = 0x78;
}

namespace schemas {
    namespace C_BaseEntity {
        inline std::ptrdiff_t m_iMaxHealth = 0x350;
        inline std::ptrdiff_t m_iHealth = 0x354;
        inline std::ptrdiff_t m_iTeamNum = 0x3F3;
        inline std::ptrdiff_t m_vOldOrigin = 0x1588;
        inline std::ptrdiff_t m_fFlags = 0x400;
        inline std::ptrdiff_t m_hOwnerEntity = 0x528;
        inline std::ptrdiff_t m_pGameSceneNode = 0x338;
        inline std::ptrdiff_t m_vecVelocity = 0x438;
    }
    namespace CCSPlayerController {
        inline std::ptrdiff_t m_hPlayerPawn = 0x90C;
        inline std::ptrdiff_t m_sSanitizedPlayerName = 0x860;
        inline std::ptrdiff_t m_iszPlayerName = 0x6F8;
        inline std::ptrdiff_t m_pInGameMoneyServices = 0x808;
        inline std::ptrdiff_t m_iPing = 0x828;
        inline std::ptrdiff_t m_bPawnHasDefuser = 0x920;
        inline std::ptrdiff_t m_bPawnHasHelmet = 0x921;
    }
    namespace C_BaseModelEntity {
        inline std::ptrdiff_t m_vecViewOffset = 0xD58;
    }
    namespace C_CSPlayerPawn {
        inline std::ptrdiff_t m_iIDEntIndex = 0x3EAC;
        inline std::ptrdiff_t m_entitySpottedState = 0x26E0;
        inline std::ptrdiff_t m_bIsScoped = 0x26F8;
        inline std::ptrdiff_t m_bIsDefusing = 0x26FA;
        inline std::ptrdiff_t m_ArmorValue = 0x272C;
        inline std::ptrdiff_t m_aimPunchAngle = 0x16CC;
        inline std::ptrdiff_t m_iShotsFired = 0x270C;
    }
    namespace EntitySpottedState_t {
        inline std::ptrdiff_t m_bSpotted = 0x8;
        inline std::ptrdiff_t m_bSpottedByMask = 0xC;
    }
    namespace C_CSPlayerPawnBase {
        inline std::ptrdiff_t m_pWeaponServices = 0x13D8;
        inline std::ptrdiff_t m_pItemServices = 0x13E0;
        inline std::ptrdiff_t m_pObserverServices = 0x13F0;
        inline std::ptrdiff_t m_pClippingWeapon = 0x3DC0;
        inline std::ptrdiff_t m_flFlashBangTime = 0x15E4;
        inline std::ptrdiff_t m_flFlashScreenshotAlpha = 0x15E8;
        inline std::ptrdiff_t m_flFlashOverlayAlpha = 0x15EC;
        inline std::ptrdiff_t m_flFlashMaxAlpha = 0x15F4;
        inline std::ptrdiff_t m_flFlashDuration = 0x15F8;
    }
    namespace CPlayer_ObserverServices {
        inline std::ptrdiff_t m_iObserverMode = 0x48;
        inline std::ptrdiff_t m_hObserverTarget = 0x4C;
    }
    namespace CCSPlayer_ItemServices {
        inline std::ptrdiff_t m_bHasDefuser = 0x48;
        inline std::ptrdiff_t m_bHasHelmet = 0x49;
    }
    namespace CPlayer_WeaponServices {
        inline std::ptrdiff_t m_hMyWeapons = 0x48;
        inline std::ptrdiff_t m_hActiveWeapon = 0x60;
    }
    namespace CCSPlayerController_InGameMoneyServices {
        inline std::ptrdiff_t m_iAccount = 0x40;
    }
    namespace C_SmokeGrenadeProjectile {
        inline std::ptrdiff_t m_nSmokeEffectTickBegin = 0x1450;
        inline std::ptrdiff_t m_bDidSmokeEffect = 0x1454;
        inline std::ptrdiff_t m_vSmokeDetonationPos = 0x1468;
        inline std::ptrdiff_t m_VoxelFrameData = 0x1478;
        inline std::ptrdiff_t m_nVoxelFrameDataSize = 0x1490;
        inline std::ptrdiff_t m_nVoxelUpdate = 0x1494;
        inline std::ptrdiff_t m_bSmokeVolumeDataReceived = 0x1498;
        inline std::ptrdiff_t m_bSmokeEffectSpawned = 0x1499;
    }
    namespace C_BaseCSGrenadeProjectile {
        inline std::ptrdiff_t m_nExplodeEffectIndex = 0x13C0;
        inline std::ptrdiff_t m_nExplodeEffectTickBegin = 0x13C8;
        inline std::ptrdiff_t m_flSpawnTime = 0x13D8;
    }
    namespace C_DecoyProjectile {
        inline std::ptrdiff_t m_nDecoyShotTick = 0x1438;
    }
    namespace C_MolotovProjectile {
        inline std::ptrdiff_t m_bIsIncGrenade = 0x1438;
    }
    namespace C_Inferno {
        inline std::ptrdiff_t m_firePositions = 0xEF8;
        inline std::ptrdiff_t m_bFireIsBurning = 0x14F8;
        inline std::ptrdiff_t m_fireCount = 0x1838;
        inline std::ptrdiff_t m_nInfernoType = 0x183C;
        inline std::ptrdiff_t m_nFireEffectTickBegin = 0x184C;
    }
    namespace C_EconEntity {
        inline std::ptrdiff_t m_AttributeManager = 0x1378;
    }
    namespace C_AttributeContainer {
        inline std::ptrdiff_t m_Item = 0x50;
    }
    namespace C_EconItemView {
        inline std::ptrdiff_t m_iItemDefinitionIndex = 0x1BA;
    }
    namespace C_BasePlayerWeapon {
        inline std::ptrdiff_t m_iClip1 = 0x18D0;
        inline std::ptrdiff_t m_pReserveAmmo = 0x18D8;
    }
    namespace C_PlantedC4 {
        inline std::ptrdiff_t m_bBombTicking = 0x1170;
        inline std::ptrdiff_t m_nBombSite = 0x1174;
        inline std::ptrdiff_t m_flC4Blow = 0x11A0;
        inline std::ptrdiff_t m_bCannotBeDefused = 0x11A4;
        inline std::ptrdiff_t m_bHasExploded = 0x11A5;
        inline std::ptrdiff_t m_flTimerLength = 0x11A8;
        inline std::ptrdiff_t m_bBeingDefused = 0x11AC;
        inline std::ptrdiff_t m_bC4Activated = 0x11B8;
        inline std::ptrdiff_t m_flDefuseLength = 0x11BC;
        inline std::ptrdiff_t m_flDefuseCountDown = 0x11C0;
        inline std::ptrdiff_t m_bBombDefused = 0x11C4;
        inline std::ptrdiff_t m_hBombDefuser = 0x11C8;
    }
}

namespace offsets {
    inline bool Validate() {
        return dwEntityList != 0 && dwLocalPlayerPawn != 0 && dwViewMatrix != 0;
    }
}
