// profiles.h
#pragma once
#include <cstdint>
#include <cstddef>

struct Profile {
    const char* tag;
    uint64_t playerTypeInfo;
    uint64_t gameControllerBaseTypeInfo;
    uint64_t networkClientTypeInfo;
    uint64_t armorDatabaseTypeInfo;
    uint64_t unityObjectManager;
    uint64_t unityCameraType;
    const char* playerClassName;
    size_t staticFields;
    size_t clientList;
    size_t fpManager;
    size_t teamName;
    size_t nickname;
    size_t rawNickname;
    size_t nameLabel;
    size_t netIdentity;
    size_t localFlag;
    size_t identityNetId;
    size_t identityBehaviours;
    size_t clientSpawned;
    size_t playerModelProxy;
    size_t proxyModel;
    size_t modelHead;
    size_t modelAnimation;
    size_t animationRagdoll;
    size_t ragdollParts;
    size_t bodyPartTransform;
    size_t worldCamera;
    size_t unityCachedPointer;
    size_t cameraMatrices;
    size_t lookArray;
    size_t lookSeed;
    size_t lookCtrlFromPlayer;
    size_t inputPanel;
    size_t adsFlag;
    size_t fireHeld;
    size_t weaponReference;
    size_t weaponPiece;
    size_t weaponPieceEmptyHands;
};

extern const Profile PROFILE_RELEASE;
extern const Profile PROFILE_BETA;
