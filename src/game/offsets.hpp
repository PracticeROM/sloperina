#pragma once

#include <array>
#include <concepts>
#include <type_traits>

#include "core/binary.hpp"
#include "core/math.hpp"
#include "core/types.hpp"

namespace gz::game {

// An offset into a game object, typed by the value stored there. `base + field` is the value's
// address; `field.off` is the plain offset.
template <typename T>
struct Field {
  using Type = T;
  u32 off;

  // The offset just past the value.
  constexpr u32 end() const noexcept { return off + static_cast<u32>(sizeof(T)); }
  // The item `i` places on, in an array of T that starts at this field.
  constexpr Field operator[](u32 i) const noexcept { return {off + i * static_cast<u32>(sizeof(T))}; }
  friend constexpr uptr operator+(uptr base, Field f) noexcept { return base + f.off; }
};

// A value that can be stored in a field of type T: a T, or an arithmetic value of the same kind
// (integer or floating point).
template <typename V, typename T>
concept FieldValue =
    std::same_as<std::remove_cvref_t<V>, T> ||
    (std::is_arithmetic_v<T> && std::is_arithmetic_v<std::remove_cvref_t<V>> &&
     std::is_floating_point_v<T> == std::is_floating_point_v<std::remove_cvref_t<V>>);

// The type of a field holding no single value: an inline sub-object, the start of an array or a
// byte range. It is incomplete, so a Field<Bytes> is an offset only: nothing reads or writes it.
struct Bytes;

// The field's value in the object whose bytes start at `obj`: a copy, or memory the caller has
// checked.
template <typename T>
T load(const u8* obj, Field<T> f) noexcept {
  return load_le<T>(obj + f.off);
}
// Stores `v`, as the field's type, in the object whose bytes start at `obj`.
template <typename T, FieldValue<T> V>
void store(u8* obj, Field<T> f, const V& v) noexcept {
  store_le<T>(obj + f.off, static_cast<T>(v));
}

}  // namespace gz::game

// Offsets inside the game's objects: struct members, array strides, sizes, vtable slots and table
// indices, the same in every supported build. Main-binary addresses stay per-build in builds.hpp.
namespace gz::game::off {

// An array inside a shape: it starts `offset` bytes after this field and holds `count` items.
struct ShapeArray {
  u32 offset;
  u32 count;
};

// --- Actor manager ------------------------------------------------------------------------------
// A tree of entries, each holding an actor and a chain of entries with the same key.
inline constexpr Field<uptr> kActorMgrRoot{0x38};
inline constexpr Field<uptr> kActorNodeLeft{0x00};
inline constexpr Field<uptr> kActorNodeRight{0x08};
inline constexpr Field<Bytes> kActorEntryNode{0x08};  // the tree node's place in its entry
inline constexpr Field<uptr> kActorEntryActor{0x28};
inline constexpr Field<uptr> kActorEntryNextDup{0x38};
inline constexpr u32 kActorEntrySize = 0x40;

// --- Actor handles ------------------------------------------------------------------------------
// An actor's slot in the actor table, and a handle (ActorLink: vtable, slot, id) naming it.
inline constexpr Field<uptr> kHandleEntryActor{0x40};
inline constexpr Field<u32> kHandleEntryId{0x48};  // generation
inline constexpr Field<uptr> kHandleEntry{0x08};
inline constexpr Field<u32> kHandleId{0x10};  // -1 for none
inline constexpr Field<u16> kHandleFlags{0x16};
inline constexpr u32 kHandleSize = 0x14;
inline constexpr u32 kHandleFullSize = 0x18;
inline constexpr u32 kHandleEntrySize = 0x50;

// --- Actor --------------------------------------------------------------------------------------
inline constexpr Field<uptr> kActorStatus{0x08};  // status object; its kStatusLife is the life component
inline constexpr Field<uptr> kStatusLife{0x6A0};
inline constexpr Field<u32> kActorId{0x18};
inline constexpr Field<uptr> kActorName{0x20};   // pointer to its name (a C string)
inline constexpr Field<u32> kActorState{0x2C};  // lifecycle state
inline constexpr Field<uptr> kActorHandleEntry{0x1B0};  // its actor table slot
inline constexpr Field<uptr> kActorPackName{0x260};     // Gyaml name
inline constexpr Field<uptr> kActorComponents{0x270};   // component table pointer
inline constexpr Field<Vec3> kActorHomePos{0x2EC};
inline constexpr Field<Vec3> kActorPos{0x31C};          // position (the feet)
inline constexpr Field<std::array<f32, 9>> kActorRot{0x328};  // 3x3 rotation (row-major)
inline constexpr Field<f32> kActorFacingX{0x330};       // rot[2]
inline constexpr Field<f32> kActorFacingZ{0x348};       // rot[8]
inline constexpr Field<Vec3> kActorForcePos{0x358};
inline constexpr Field<Vec3> kLinkVelocity{0x388};      // units a second
inline constexpr Field<std::array<f32, 6>> kActorModelBox{0x3B8};  // min xyz, max xyz in its own axes
inline constexpr Field<uptr> kActorPreActor{0x3D8};
inline constexpr Field<u32> kActorFlags{0x4A8};
inline constexpr Field<u8> kActorHomeFlags{0x519};  // bit 1: home is the physics controller's

inline constexpr Field<u64> kPreActorInstanceId{0x88};
inline constexpr Field<uptr> kPreActorDynamic{0xB0};     // Byml file
inline constexpr Field<u32> kPreActorDynamicNode{0xB8};  // node offset in the file
inline constexpr Field<u32> kPreActorDynamicType{0xBC};  // node type

// --- Component table: [actor+kActorComponents] + slot ------------------------------------------
inline constexpr Field<uptr> kCompBlackboard{0x00};  // its kBbHolderBb is the actor's own blackboard
inline constexpr Field<uptr> kCompModelHolder{0x08};  // vtable slot kModelGetterSlot gives the model
inline constexpr Field<uptr> kCompVis{0x10};
inline constexpr Field<uptr> kCompAnim{0x40};
inline constexpr Field<uptr> kCompAi{0x48};
inline constexpr Field<uptr> kCompPhysics{0x50};
inline constexpr Field<uptr> kCompParamTable{0xA8};
inline constexpr Field<uptr> kCompSender{0x160};  // attention sender
inline constexpr Field<uptr> kCompBsa{0x188};     // action component
inline constexpr Field<uptr> kCompDeath{0x1C0};
inline constexpr Field<uptr> kCompModel{0x260};
inline constexpr Field<uptr> kCompBase{0x2B8};  // life / hit / fall
inline constexpr Field<uptr> kCompLiftable{0x2C0};
inline constexpr Field<uptr> kCompLifter{0x2C8};
inline constexpr Field<uptr> kCompPlayer{0x358};  // restart point, JS height, Nayru, ground flags
inline constexpr Field<uptr> kCompQueryTable{0x338};
inline constexpr Field<uptr> kPlayerCameraComponent{0x360};
inline constexpr Field<uptr> kCompQuadruped{0x388};
inline constexpr Field<uptr> kCompRidable{0x3A0};
inline constexpr Field<uptr> kCompBody{0x3A8};  // its kBodyStanding
inline constexpr Field<uptr> kCompShootable{0x3D0};
inline constexpr Field<uptr> kCompAiRecords{0x3D8};
inline constexpr Field<uptr> kCompProbe{0x460};  // ground-map probe
inline constexpr Field<uptr> kCompAttention{0x578};

inline constexpr Field<uptr> kComponentActor{0x18};  // a component's owner actor
inline constexpr Field<i32> kParamValue{0x08};  // a parameter object's value
inline constexpr Field<u32> kBodyStanding{0x38};     // 1 while standing on a body

// --- Base (life / hit) component ----------------------------------------------------------------
inline constexpr Field<uptr> kLifeTimers{0x230};  // the invincibility timers
inline constexpr Field<u32> kBaseHitF0{0xF0};
inline constexpr Field<u32> kBaseHitF4{0xF4};
inline constexpr Field<u8> kBaseHitLevel{0x2D1};  // requested hit reaction (2 = small, 4 = huge)
inline constexpr Field<uptr> kBaseActor{0x1340};
inline constexpr Field<f32> kBaseFallOrig{0x1898};
inline constexpr Field<f32> kBaseFallDist{0x189C};
inline constexpr Field<uptr> kLifeCurrent{0x1C10};  // parameter object
inline constexpr Field<uptr> kLifeMax{0x1C18};      // parameter object
inline constexpr Field<Bytes> kLifeInvRing0{0x1C28};
inline constexpr Field<Bytes> kLifeInvRing1{0x1C60};
inline constexpr u32 kLifeReadable = 0x1C78;  // end of the life fields read

// An invincibility ring.
inline constexpr Field<uptr> kRingData{0x00};  // u32 reasons
inline constexpr Field<i32> kRingCapacity{0x08};
inline constexpr Field<i32> kRingFirst{0x0C};
inline constexpr Field<i32> kRingCount{0x10};

// The invincibility timers.
inline constexpr Field<Bytes> kTimerSlots{0x50};
inline constexpr u32 kTimerSlotSize = 0x10;
inline constexpr u32 kTimerSlotCount = 4;

// --- Player component ---------------------------------------------------------------------------
inline constexpr Field<i32> kPlayerZrItem{0x7D0};    // item on ZR (-1 none)
inline constexpr Field<i32> kPlayerHeldKind{0x7D8};  // item in hand
inline constexpr Field<u32> kPlayerLiftFlags{0xE40};
inline constexpr Field<u32> kPlayerOnGround{0x13D0};   // ground flags; bit 0 on the ground
inline constexpr Field<f32> kPlayerNayruLeft{0x1634};  // frames left
inline constexpr Field<f32> kPlayerNayruTotal{0x1638};
inline constexpr Field<f32> kPlayerNayruMark{0x163C};  // -1.0 whenever it's set or reset
inline constexpr Field<Bytes> kPlayerRestart{0x18A4};
inline constexpr Field<f32> kPlayerFallOrig{0x18D4};
inline constexpr Field<f32> kPlayerFallPeak{0x18E0};
inline constexpr Field<f32> kPlayerJsHeight{0x18E8};
inline constexpr Field<f32> kPlayerFallDist{0x190C};
inline constexpr Field<u32> kPlayerVoidOut{0x191C};  // the void-out's kind; 0 = none
inline constexpr Field<f32> kPlayerForcedRestart{0x1948};  // NaN unless an area sensor forces the point
inline constexpr Field<Bytes> kPlayerMagic{0x1B78};    // inline magic object
inline constexpr Field<i32> kPlayerLockState{0x1C74};  // 2 with a target, 3 without

inline constexpr Field<u64> kMagicHashes{0x38};
inline constexpr Field<i32> kMagicValue{0x44};
inline constexpr u32 kMagicSize = 0x48;

// --- Ground-map probe component (FINDINGS 9.8) --------------------------------------------------
inline constexpr Field<uptr> kProbeOwner{0xA0};
inline constexpr Field<u32> kProbeFlags{0xA8};
inline constexpr Field<Vec3> kProbePos{0xE0};      // live query origin
inline constexpr Field<Vec3> kProbeAabbMax{0xEC};  // ground map box
inline constexpr Field<Vec3> kProbeAabbMin{0xF8};
inline constexpr Field<Vec3> kProbeAPoint{0x360};
inline constexpr Field<u8> kProbeAHit{0x37C};
inline constexpr Field<Bytes> kProbeCRecords{0x950};
inline constexpr u32 kProbeCRecBytes = 0x240;
inline constexpr Field<i32> kProbeCMaxLevel{0xB90};
inline constexpr Field<Vec3> kProbeCOrigin{0xB94};
inline constexpr Field<Vec3> kProbeCPoint{0xBA0};  // last contact point
inline constexpr Field<std::array<i32, 3>> kProbeCCell{0xBAC};
inline constexpr Field<i32> kProbeCFace{0xBB8};
inline constexpr Field<u8> kProbeCHit{0xBBC};  // contact flag
inline constexpr Field<u32> kProbeCExtraFlg{0xBC0};
inline constexpr Field<i32> kProbeCExtraCnt{0xD48};
inline constexpr Field<f32> kProbeCDist3{0x1158};
inline constexpr Field<f32> kProbeCDist2{0x115C};  // level distance to probe C's point
inline constexpr Field<u32> kProbeCPhase{0x1160};
inline constexpr Field<f32> kProbeHeight{0x1164};  // x0.6 is probe A's cast start height
inline constexpr u32 kProbeMapSize = 0x1168;

inline constexpr Field<uptr> kProbeOwnerCfg{0x150};
inline constexpr Field<f32> kProbeCfgRayLen{0x44};
inline constexpr Field<u8> kProbeCfgReady{0x65};

// --- Ground map: [[[main+phive_mgr_ptr]] + kPhiveMgrWorlds] + kPhiveGroundMap ---------------------
inline constexpr Field<uptr> kPhiveGroundMap{0x170};
inline constexpr Field<Bytes> kGroundListHead{0x10};  // linked list of the loaded areas
inline constexpr Field<uptr> kGroundListFirst{0x18};
inline constexpr Field<i32> kGroundNodeOffset{0x24};  // where the list node sits in an area
inline constexpr Field<uptr> kGroundNodeNext{0x08};
inline constexpr Field<uptr> kGroundAreaHolder{0x90};
inline constexpr Field<i32> kGroundHolderCount{0x28};
inline constexpr Field<uptr> kGroundHolderChunks{0x30};  // pointers to the chunks
// A chunk: origin (3 x i32) at +0, then per level a record block and the node words.
inline constexpr Field<Bytes> kGroundChunkRecords{0x28};
inline constexpr u32 kGroundRecordsSize = 0x28;
inline constexpr Field<uptr> kGroundRecordsData{0x10};
inline constexpr Field<u32> kGroundRecordsBits{0x18};
inline constexpr Field<u32> kGroundRecordsFormat{0x1C};
inline constexpr Field<Bytes> kGroundChunkNodes{0x168};
// Record formats (main + voxel_formats).
inline constexpr u32 kVoxelFormatSize = 0x74;
inline constexpr u32 kVoxelFormatCount = 7;  // a format past these reads as format 0
inline constexpr Field<u8> kVoxelFormatPresent{0x04};  // by field
inline constexpr Field<i32> kVoxelFormatBit{0x1C};     // by field

// --- Physics component --------------------------------------------------------------------------
inline constexpr Field<uptr> kPhysCtrl{0x20};        // physics controller set
inline constexpr Field<uptr> kPhysCtrlHolder{0x10};  // its controller holder
inline constexpr Field<uptr> kPhysCtrlHome{0x180};   // its kPhysHomePos is the home position
inline constexpr Field<Vec3> kPhysHomePos{0x10};
inline constexpr Field<uptr> kPhysCtrlBody{0x190};   // rigid body
inline constexpr u32 kPhysCompMinSize = 0x40;
inline constexpr Field<uptr> kPhysCtrlTable{0xE0};
inline constexpr Field<u32> kPhysTableCount{0x08};
inline constexpr Field<uptr> kPhysTableRows{0x10};
inline constexpr u32 kPhysTableRowSize = 0x18;
inline constexpr Field<u32> kPhysTableRowKey{0x08};
inline constexpr u32 kPhiveBodySize = 0x178;
inline constexpr u32 kBodyReqSize = 0x108;

// Bullet controller.
inline constexpr u32 kBulletSize = 0x138;
inline constexpr Field<u32> kBulletEnabledFlags{0x48};
inline constexpr Field<Bytes> kBulletCurrMotion{0x4C};
inline constexpr Field<Bytes> kBulletPrevMotion{0x94};
inline constexpr Field<uptr> kBulletContacts{0xF0};
inline constexpr u32 kBulletContactsSize = 0xA5;
inline constexpr Field<u32> kBulletMode{0xF8};
inline constexpr Field<uptr> kHolderCct{0x08};       // character controller property
inline constexpr Field<u32> kHolderCount{0x50};
inline constexpr Field<uptr> kHolderEntries{0x58};

// Character controller property.
inline constexpr Field<uptr> kCctBody{0x20};
inline constexpr Field<uptr> kCctWaterInfo{0x38};
inline constexpr Field<uptr> kCctBodyIdRef{0x78};  // its kBodyIdRefId is the hknp body id
inline constexpr Field<u64> kBodyIdRefId{0x08};  // bits 0..23 the hknp body index
inline constexpr Field<uptr> kCctLists{0x58};  // attached bodies: count / entries pairs
inline constexpr Field<Bytes> kCctListFirst{0x10};
inline constexpr Field<Bytes> kCctListLast{0x50};
inline constexpr u32 kCctListStride = 0x10;
inline constexpr Field<u32> kCctListCount{0x00};
inline constexpr Field<uptr> kCctListEntries{0x08};
inline constexpr Field<uptr> kCctResults{0x48};  // ground results
inline constexpr Field<uptr> kCctResultEntries{0x40};  // by kCctResultSlot
inline constexpr Field<u32> kCctResultSlot{0x58};   // the current one (< 3)
inline constexpr Field<u32> kCctResultState{0x10};  // 0 on the ground
inline constexpr u32 kCctVtSetPosition = 0xE8;
inline constexpr u32 kCctVtSetRotation = 0x110;

inline constexpr Field<f32> kWaterInfoDepth{0x120};
inline constexpr Field<u8> kWaterInfoFlag{0x190};
inline constexpr Field<u16> kWaterInfoFlags{0x1D0};

inline constexpr Field<f32> kRigidBodyY{0x9C};
inline constexpr Field<uptr> kRigidBodyWater{0x210};
inline constexpr Field<f32> kBodyWaterHeight{0x38};
inline constexpr Field<f32> kBodyWaterF78{0x78};

// --- Phive body: the game's object for a Havok body -----------------------------------------------
inline constexpr Field<uptr> kPhiveBodyRequest{0x60};  // pending request
inline constexpr Field<u64> kPhiveBodyState{0x70};     // flags
inline constexpr Field<Vec3> kPhiveBodyVelocity{0xE0};
inline constexpr Field<uptr> kPhiveBodyActorRef{0x108};  // its kActorRefActor is the actor
inline constexpr Field<uptr> kActorRefActor{0x08};
inline constexpr Field<u64> kPhiveBodyHitMask{0x120};
inline constexpr Field<uptr> kPhiveBodyLayer{0x150};
inline constexpr Field<uptr> kPhiveBodyContacts{0x158};
inline constexpr Field<u64> kPhiveLayerId{0x08};  // the layer in the low five bits
inline constexpr Field<u32> kPhiveLayerNumber{0x0C};  // shared by all of an actor's bodies

inline constexpr Field<Vec3> kBodyReqVelocity{0x3C};
inline constexpr Field<u32> kBodyReqOn{0x84};
inline constexpr Field<u8> kBodyReqNoHit{0xF8};  // bit 0
inline constexpr Field<u64> kBodyReqFlags{0x100};

// --- Phive manager and Havok worlds: [[main+phive_mgr_ptr]] ---------------------------------------
inline constexpr Field<uptr> kPhiveMgrRaycast{0x18};
inline constexpr Field<uptr> kPhiveRaycastReady{0x48};
inline constexpr Field<uptr> kPhiveMgrWorlds{0xC0};
inline constexpr Field<uptr> kPhiveWorldsWrap{0xC8};  // by world index
inline constexpr Field<uptr> kPhiveWrapWorld{0xE0};

inline constexpr Field<uptr> kHknpWorldBodies{0x48};    // block pointers
inline constexpr Field<u32> kHknpWorldBodyCap{0x130};
inline constexpr Field<uptr> kHknpWorldMotions{0x708};  // block pointers
inline constexpr Field<u32> kHknpWorldMotionCap{0x798};
inline constexpr u32 kHknpBodiesPerBlock = 42;
inline constexpr u32 kHknpBodySize = 0xC0;
inline constexpr u32 kHknpMotionsPerBlock = 64;
inline constexpr u32 kHknpMotionSize = 0x80;

inline constexpr Field<Vec3> kHknpBodyPos{0x30};
inline constexpr Field<u32> kHknpBodyFlags{0x50};
inline constexpr Field<Vec3> kHknpBodyAabbMax{0x60};  // FLT_MAX while out of the world
inline constexpr Field<uptr> kHknpBodyShape{0x78};
inline constexpr Field<u32> kHknpBodyMotion{0x80};
inline constexpr Field<uptr> kHknpBodyOwner{0xB8};  // its phive body

inline constexpr Field<Bytes> kHknpMotionRecord{0x10};
inline constexpr Field<u32> kHknpMotionBodyId{0x60};

// Motion record: position doubles, then the 48-byte motion state.
inline constexpr u32 kMotionRecPosSize = 24;
inline constexpr Field<std::array<f32, 3>> kMotionRecRequestedVel{0x24};  // z, x, y
inline constexpr Field<f32> kMotionRecTurn{0x34};
inline constexpr Field<std::array<f32, 3>> kMotionRecCollidedVel{0x3C};  // z, x, y
inline constexpr u32 kMotionRecSize = 0x48;

// hknpConvexShape.
inline constexpr Field<u32> kShapeSize{0x08};
inline constexpr Field<ShapeArray> kShapePoints{0x38};  // Vec3 each
inline constexpr Field<ShapeArray> kShapeFaces{0x48};
inline constexpr Field<ShapeArray> kShapeIndices{0x50};  // u8 point index each
inline constexpr Field<f32> kShapeRadius{0x68};
inline constexpr u32 kShapePointSize = 12;

// Shape face: a run of entries in the shape's indices.
inline constexpr Field<u16> kShapeFaceFirst{0x0};
inline constexpr Field<u8> kShapeFaceCount{0x2};
inline constexpr u32 kShapeFaceSize = 4;

// --- Ragdoll controller (ragdoll_controller) ------------------------------------------------------
inline constexpr Field<uptr> kRagdollList{0x40};
inline constexpr Field<u32> kRagdollReaction{0x17C};  // the reaction on (1 Rolling, 2 DownLand, ...)
inline constexpr Field<u32> kRagdollState{0x188};     // the ragdoll's mode
inline constexpr Field<u32> kRagdollBoneCount{0x60};
inline constexpr Field<uptr> kRagdollBones{0x68};
inline constexpr u32 kRagdollBoneSize = 0x138;
inline constexpr Field<uptr> kRagdollBoneBody{0x38};

// --- AI: AIComponent, controllers, units, nodes -------------------------------------------------
inline constexpr Field<uptr> kAiCompCtrlSet{0x28};
inline constexpr Field<u32> kAiSetCount{0x00};
inline constexpr Field<uptr> kAiSetEntries{0x08};  // holder pointers
inline constexpr Field<uptr> kAiHolderCtrl{0x18};  // a controller holder's controller
inline constexpr Field<u32> kAiCtrlUnitCount{0x18};
inline constexpr Field<uptr> kAiCtrlUnits{0x20};   // unit slots, kAiSlotSize each
inline constexpr Field<u32> kAiCtrlDefCount{0x168};
inline constexpr Field<uptr> kAiCtrlDefs{0x170};
inline constexpr u32 kAiCtrlDefsMax = 0x15E;
inline constexpr Field<uptr> kAiCtrlActor{0x1F0};
inline constexpr Field<uptr> kAiCtrlBlackboard{0x1F8};
inline constexpr u32 kAiSlotSize = 0x18;
inline constexpr Field<uptr> kAiUnitCtrl{0x08};
inline constexpr Field<uptr> kAiUnitDef{0x10};
inline constexpr Field<uptr> kAiUnitBlackboard{0x20};
inline constexpr Field<u32> kAiUnitNodeCount{0x28};
inline constexpr Field<uptr> kAiUnitNodes{0x30};  // node slots, kAiSlotSize each
inline constexpr Field<u32> kAiUnitIndexCount{0x60};
inline constexpr Field<uptr> kAiUnitIndex{0x68};  // node pointers by index
inline constexpr Field<u32> kAiUnitActiveBits{0x80};
inline constexpr Field<uptr> kAiUnitActive{0x88};  // bitmap: a bit set when its node is left
inline constexpr Field<uptr> kAiNodeUnit{0x08};
inline constexpr Field<u32> kAiNodeFlags{0x18};
inline constexpr Field<u16> kAiNodeIndex{0x1C};  // index in its file
inline constexpr Field<u8> kAiNodeStep{0x1E};
inline constexpr Field<f32> kAiNodeValue{0x20};  // counter or door timer
inline constexpr Field<u8> kAiNodeStepEnd{0x58};
inline constexpr Field<f32> kAiGenericLen{0x2C};    // generic counter: its length
inline constexpr Field<uptr> kAiDoorRadius{0x40};   // door close node: DoorRadius input pointer
inline constexpr Field<uptr> kAiFrameCountLen{0x50};  // frame counter: pointer (low bits flags) to its length
inline constexpr Field<uptr> kAiDefFile{0x10};
inline constexpr Field<u32> kAinbFnOffset{0x08};
inline constexpr Field<u32> kAinbStringPool{0x24};

// The Sequence scene component's controller holders.
inline constexpr Field<uptr> kSeqHolders{0xE8};
inline constexpr Field<uptr> kSeqHolderList{0x08};  // count at +0

// --- Blackboard ---------------------------------------------------------------------------------
// A table per type; each: names count, names, values count, values.
inline constexpr Field<uptr> kBbHolderBb{0x10};
inline constexpr Field<Bytes> kBbS32{0x98};
inline constexpr Field<Bytes> kBbF32{0x110};
inline constexpr Field<Bytes> kBbBool{0x188};
inline constexpr Field<Bytes> kBbVec3{0x200};
inline constexpr Field<Bytes> kBbU32{0x548};
inline constexpr Field<u32> kBbNameCount{0x00};
inline constexpr Field<uptr> kBbNames{0x08};
inline constexpr Field<u32> kBbValueCount{0x10};
inline constexpr Field<uptr> kBbValues{0x18};
inline constexpr u32 kBbSize = 0x5A0;

// --- BSA (action) component ---------------------------------------------------------------------
inline constexpr Field<u32> kBsaFlags{0x24};  // bit 5 guard
inline constexpr Field<u32> kBsaBrainVerb{0x28};
inline constexpr Field<std::array<f32, 2>> kBsaDt{0x38};  // two frame deltas
inline constexpr Field<u32> kBsaCurVerb{0x54};
inline constexpr Field<uptr> kBsaActionHolder{0x1B0};
inline constexpr Field<uptr> kBsaHolderCtrl{0x80};  // the action AI controller
inline constexpr Field<uptr> kBsaActionSlots{0x1C0};  // actions by slot: 0 main, 1 weapon
inline constexpr Field<Bytes> kBsaVerbFlags{0x4B0};  // kBsaVerbFlagsStride per verb
inline constexpr u32 kBsaVerbFlagsStride = 16;
inline constexpr u32 kBsaVerbFlagsByte = 9;
inline constexpr u32 kBsaVerbCount = 282;
inline constexpr Field<uptr> kBsaInterruptSlot{0x3CD0};  // [[this]]: the InterruptSeq controller's holder

inline constexpr Field<u32> kActionVerb{0x28};
inline constexpr Field<i32> kActionId{0x4C};  // 40 Wait, 1 Walk, 57 Drawn...
inline constexpr Field<u8> kActionFlags{0x7C};  // bit 1 already requested this frame

// BSAComponent::setActionVerb request. The game's builder writes NaN to the Nan fields and fixed values to the Word
// fields.
inline constexpr Field<f32> kVerbReqNan0{0x00};
inline constexpr Field<f32> kVerbReqNan1{0x0C};
inline constexpr Field<f32> kVerbReqNan2{0x18};
inline constexpr Field<u32> kVerbReqWord24{0x24};  // 4
inline constexpr Field<u32> kVerbReqWord28{0x28};  // 0x11A
inline constexpr Field<f32> kVerbReqNan3{0x2C};
inline constexpr Field<f32> kVerbReqNan4{0x30};
inline constexpr Field<u32> kVerbReqWord34{0x34};  // 0x10
inline constexpr Field<u32> kVerbReqSlot{0x48};
inline constexpr Field<u32> kVerbReqVerb{0x4C};
inline constexpr Field<u16> kVerbReqFlags{0x50};
inline constexpr u32 kVerbReqSize = 0x60;

// --- Animation slots: [[[comps+kCompAnim]+kAnimNext]+kAnimNext] ----------------------------------
inline constexpr Field<uptr> kAnimNext{0x18};
inline constexpr Field<u32> kAnimSlotCount{0x18};
inline constexpr Field<uptr> kAnimSlots{0x20};
inline constexpr u32 kAnimSlotSize = 0x48;  // the slot object pointer first
inline constexpr Field<uptr> kAnimSlotHold{0x58};  // slot object -> event hold
inline constexpr Field<u32> kAnimHoldFlags{0x40};
inline constexpr Field<uptr> kAnimBoneTable{0x17198};  // slot object -> bone table
inline constexpr Field<uptr> kBoneTableInner{0x08};
inline constexpr Field<u64> kBoneInnerCap{0x08};
inline constexpr Field<uptr> kBoneInnerFlags{0x10};
inline constexpr Field<uptr> kBoneInnerBones{0x28};
// Bone entry: a u32, the bone in its upper half.
inline constexpr Field<u16> kBoneEntryBone{0x2};
inline constexpr u32 kBoneEntrySize = 4;

// --- Lifter -------------------------------------------------------------------------------------
inline constexpr Field<Bytes> kLifterTargetLink{0x1B0};  // ActorLink in the lifter's +0x1A8 holder
inline constexpr Field<u32> kLifterState{0x2B0};

// --- Model --------------------------------------------------------------------------------------
inline constexpr u32 kModelGetterSlot = 0xF8;  // model holder's vtable
inline constexpr Field<i32> kModelPartCount{0x20};
inline constexpr Field<uptr> kModelParts{0x28};  // a part's skeleton is **parts[i]
inline constexpr u32 kSkeletonMatrixSlot = 0x78;  // (skeleton, mtx34* out, int bone)

inline constexpr Field<f32> kModelAlpha{0x80};
inline constexpr Field<f32> kModelAlphaPrev{0x84};
inline constexpr Field<f32> kModelFadeStep{0x11C};
inline constexpr Field<u32> kModelDirtyFlags{0x120};
inline constexpr Field<u32> kModelFadeFlags{0x128};
inline constexpr Field<u8> kModelFadeActive{0x134};
inline constexpr Field<u8> kVisFadeFlags{0xB0};

// --- Attention ----------------------------------------------------------------------------------
inline constexpr Field<Bytes> kAttentionLockOn{0x1A60};  // ZL's record (pointing back at kAttentionDoAction with none)
inline constexpr Field<Bytes> kAttentionDoAction{0x1A70};  // the A target's record
inline constexpr Field<uptr> kAttentionTargetActor{0x08};  // a record's actor

inline constexpr Field<u8> kSenderOff{0x3C};  // by DoActionType, non-zero when switched off
inline constexpr Field<Bytes> kSenderSaved{0xA8};
inline constexpr Field<u8> kSenderReserved{0xAC};
inline constexpr Field<u32> kSenderAction{0xB0};
inline constexpr Field<Bytes> kSenderHandle{0xB8};

// --- Parameter table (component kCompParamTable) ------------------------------------------------
inline constexpr Field<i32> kParamTableCount{0x30};
inline constexpr Field<uptr> kParamTableEntries{0x38};
inline constexpr Field<uptr> kParamEntryHolder{0x08};  // the entry's hash at +0
inline constexpr Field<uptr> kParamHolderParam{0x150};

// SecurityGuardParam.
inline constexpr Field<uptr> kGuardAlertClose{0x58};
inline constexpr Field<u8> kGuardAlertUseCustomLos{0xFD};
inline constexpr Field<f32> kGuardCloseDark{0x38};
inline constexpr Field<f32> kGuardCloseLight{0x3C};

// --- Horses -------------------------------------------------------------------------------------
inline constexpr Field<u32> kHorseMgrOwned{0x80};
inline constexpr Field<u32> kQuadrupedBits{0x2E8};
inline constexpr Field<uptr> kRidableLanding{0x78};  // its vtable slot kLandingGetSlot gives the matrix
inline constexpr u32 kLandingGetSlot = 0x20;
inline constexpr Field<std::array<f32, 12>> kLandingMatrix{0x0C};  // 3 rows of 4; NaN: none yet

// --- Link's AI records (component kCompAiRecords): a hash map --------------------------------------
inline constexpr Field<uptr> kAiRecBuckets{0x20};
inline constexpr Field<u32> kAiRecBucketCount{0x2C};
inline constexpr u32 kAiRecBucketSize = 0x38;  // key at +0
inline constexpr Field<u32> kAiRecBucketRecordCount{0x08};
inline constexpr Field<uptr> kAiRecBucketRecords{0x10};
inline constexpr Field<Bytes> kAiRecBucketTail{0x24};
inline constexpr u32 kAiRecBucketTailField = 0x04;  // within kAiRecBucketTail
inline constexpr u32 kAiRecRecordSize = 0xF8;

// The hookshot's record.
inline constexpr Field<u32> kHookRecMode{0x10};
inline constexpr Field<Bytes> kHookRecHookLink{0x20};
inline constexpr Field<Bytes> kHookRecAttachLink{0x38};
inline constexpr Field<uptr> kHookRecBone{0x50};
inline constexpr Field<Bytes> kHookRecScalarBlock{0x58};
inline constexpr u32 kHookRecScalarBlockLen = 0xA0;
inline constexpr Field<Vec3> kHookRecDir{0x7C};
inline constexpr Field<Vec3> kHookRecStart{0xA0};   // where the shot started (Link's hand)
inline constexpr Field<Vec3> kHookRecTarget{0xAC};  // the spot the shot aimed at
inline constexpr Field<u32> kHookRecPhase{0xBC};
inline constexpr Field<u32> kHookRecFlagCC{0xCC};
inline constexpr Field<u32> kHookRecFlagD0{0xD0};
inline constexpr Field<u32> kHookRecFlagD4{0xD4};
inline constexpr Field<u8> kHookRecActive{0xD8};    // 1 while a shot runs
inline constexpr Field<u8> kHookRecFlags{0xD9};
inline constexpr Field<u8> kHookRecFlagDA{0xDA};
inline constexpr Field<u8> kHookRecState{0xDE};     // 0 idle, 2 flying out, 3 pulling, 4 coming back
inline constexpr Field<u8> kHookRecRequest{0xDF};
inline constexpr Field<u8> kHookRecReady{0xE0};
inline constexpr Field<u8> kHookRecFlagF4{0xF4};

// --- ShootableComponent (component kCompShootable) ----------------------------------------------
inline constexpr u32 kShootCompSize = 0x2A4;
inline constexpr Field<Bytes> kShootCompFlags{0x20};
inline constexpr Field<u32> kShootCompActiveStateIdx{0x24};
inline constexpr Field<uptr> kShootCompActiveStatePtr{0x30};
inline constexpr Field<uptr> kShootCompStates{0x38};  // array of state pointers
inline constexpr Field<u32> kShootCompType{0xD8};
inline constexpr Field<Bytes> kShootCompVectorsA{0x100};
inline constexpr Field<Bytes> kShootCompVectorsB{0x12C};
inline constexpr Field<Bytes> kShootCompCachedRecord{0x168};
inline constexpr Field<Bytes> kShootCompTail{0x260};
inline constexpr Field<Bytes> kShootCompMotion{0x264};

inline constexpr Field<uptr> kShootStateComp{0x48};
inline constexpr Field<f32> kShootIdleTimer{0x08};
inline constexpr Field<u8> kShootIdleFlag{0x60};
inline constexpr Field<f32> kShootReadyTimer{0x10};
inline constexpr Field<Bytes> kShootFlightHitLink{0xF8};

// --- HitCheck query table (component kCompQueryTable) -------------------------------------------
inline constexpr Field<uptr> kQueryTableRows{0x20};
inline constexpr Field<u32> kQueryTableCount{0x2C};
inline constexpr u32 kQueryRowSize = 0x10;
inline constexpr Field<uptr> kQueryRowPtr{0x08};
inline constexpr u32 kQuerySize = 0xDA;
inline constexpr Field<Vec3> kQueryOrigin{0x4C};
inline constexpr Field<Vec3> kQueryDirection{0x58};
inline constexpr Field<u16> kQueryStatus{0x94};
inline constexpr Field<Bytes> kQueryResult{0xA8};
inline constexpr u32 kQueryResultSize = 0x32;
inline constexpr Field<u32> kQueryResultBodyId{0xD0};

// --- Event manager: [[main+event_mgr_ptr]] -------------------------------------------------------
inline constexpr Field<uptr> kEventMgrEvent{0x68};  // the running event
inline constexpr Field<u32> kEventMgrFlags{0xB8};
inline constexpr Field<uptr> kEventMgrEventName{0xC0};
inline constexpr Field<u32> kEventMgrEventNameCap{0xC8};
inline constexpr Field<Bytes> kEventFlows{0xEB8};  // flow list
inline constexpr Field<u8> kEventEndRequested{0xF24};
inline constexpr isize kFlowCount = -8;  // before the flow array
inline constexpr Field<uptr> kFlowName{0x08};
inline constexpr Field<u32> kFlowIndex{0x60};
inline constexpr Field<uptr> kFlowPlayer{0x220};
inline constexpr Field<u64> kFlowFlags{0x3B8};
inline constexpr Field<u32> kFlowPlayerRequests{0x28};
inline constexpr Field<u32> kFlowPlayerState{0x2C};
inline constexpr u32 kFlowPlayerVtSkip = 11 * 8;  // the flow player's skip request

inline constexpr Field<uptr> kEventStateRunning{0x68};  // [main+event_state_ptr] + this

// Event request.
inline constexpr u32 kEventReqSize = 0x1B20;
inline constexpr Field<u32> kEventReqParamsCap{0x00};
inline constexpr Field<uptr> kEventReqParams{0x08};
inline constexpr Field<u32> kEventReqNParams{0x10};
inline constexpr Field<Mat34> kEventReqStarterMtx{0x1918};
inline constexpr Field<Bytes> kEventReqSubA{0x1950};  // the starter actor's ActorLink
inline constexpr Field<Bytes> kEventReqSubB{0x1968};
inline constexpr Field<Bytes> kEventReqName{0x1A90};
inline constexpr u32 kEventParamSize = 0xC8;
inline constexpr Field<u32> kEventParamType{0x00};
inline constexpr Field<Bytes> kEventParamName{0x08};
inline constexpr Field<Bytes> kEventParamValue{0x98};
inline constexpr Field<u32> kGameStringCap{0x08};  // after the char*

// --- UI -----------------------------------------------------------------------------------------
inline constexpr Field<u32> kUiMgrScreenCount{0x08};
inline constexpr Field<uptr> kUiMgrScreens{0x10};  // screen pointers
inline constexpr Field<uptr> kUiScreenName{0x178};  // name string pointer
inline constexpr Field<u32> kUiScreenPhase{0x1A4};
inline constexpr u32 kUiRefreshSlot = 0x310;  // vtable
inline constexpr Field<uptr> kHudDpadWidget{0x330};
inline constexpr Field<uptr> kLoadListList{0x2B0};  // the Load list screen's list (0: not built)
// Message window (UI screen "MessageDialog_00") fields (FINDINGS 9.48).
inline constexpr Field<u32> kMsgDlgState{0x2F8};    // 12 closed, 2 typing, 3 waiting, 6 turning, 5/4 choice
inline constexpr Field<u32> kMsgDlgCursor{0x1AC};   // choice cursor in the low byte
inline constexpr Field<uptr> kMsgDlgMessage{0x4B8};  // char*: "EventFlowMsg/<file>:<label>"

// --- Camera -------------------------------------------------------------------------------------
inline constexpr Field<uptr> kCameraMgrCamera{0x68};
inline constexpr Field<Vec3> kCameraEye{0x38};
inline constexpr Field<Vec3> kCameraAt{0x44};
inline constexpr Field<Vec3> kCameraUp{0x50};
inline constexpr Field<std::array<f64, 3>> kCameraEyeD{0x60};
inline constexpr Field<std::array<f64, 3>> kCameraAtD{0x78};
inline constexpr Field<f32> kCameraNear{0x128};
inline constexpr Field<f32> kCameraFar{0x12C};
inline constexpr Field<f32> kCameraFovY{0x130};
inline constexpr Field<f32> kCameraAspect{0x140};
inline constexpr u32 kCameraVtMatrixA = 4;  // vtable entry indices: the view matrix builders
inline constexpr u32 kCameraVtMatrixB = 11;

// The player camera holder's actor handle, and the camera component.
inline constexpr Field<Bytes> kCameraHolderHandle{0x38};
inline constexpr Field<uptr> kCameraFollowed{0x38};  // the actor it follows
inline constexpr Field<Bytes> kPlayerCameraState{0x5B8};  // camera state block
inline constexpr Field<Bytes> kCamStateBegin{0x450};      // views: kCamStateViews of kCamStateViewSize
inline constexpr u32 kCamStateViewSize = 0x28;
inline constexpr u32 kCamStateViews = 5;
inline constexpr Field<Bytes> kCamStateTurn{0x7F0};
inline constexpr u32 kCamStateEnd = 0x914;
inline constexpr Field<uptr> kCameraActionState{0x20};  // a camera action node's state

// --- Display object: [[main+disp_ptr]] ------------------------------------------------------------
inline constexpr Field<Vec3> kDispPosition{0x29C};  // Link's drawn position

// --- GameData manager ---------------------------------------------------------------------------
// Type tables: per type its table in the manager, an object's stride and its value.
inline constexpr Field<Bytes> kGdBoolType{0x08};
inline constexpr u32 kGdBoolStride = 0x18;
inline constexpr Field<bool> kGdBoolValue{0x16};
inline constexpr Field<Bytes> kGdIntType{0xC8};
inline constexpr u32 kGdIntStride = 0x28;
inline constexpr Field<i32> kGdIntValue{0x1C};
inline constexpr Field<Bytes> kGdFloatType{0x188};
inline constexpr u32 kGdFloatStride = 0x28;
inline constexpr Field<f32> kGdFloatValue{0x1C};
inline constexpr Field<Bytes> kGdEnumType{0x248};
inline constexpr u32 kGdEnumStride = 0x38;
inline constexpr Field<u32> kGdEnumValue{0x1C};
inline constexpr Field<Bytes> kGdVec3Type{0x3C8};
inline constexpr u32 kGdVec3Stride = 0x40;
inline constexpr Field<Vec3> kGdVec3Value{0x24};
inline constexpr Field<Bytes> kGdStringType{0x608};
inline constexpr u32 kGdStringStride = 0x108;
inline constexpr Field<Bytes> kGdStringValue{0x68};
inline constexpr Field<Bytes> kGdUintType{0x788};
inline constexpr u32 kGdUintStride = 0x28;
inline constexpr Field<u32> kGdUintValue{0x1C};
// Hash table of a type: (hash, object index) u32 pairs.
inline constexpr Field<u32> kGdKeyIndex{0x04};
inline constexpr u32 kGdKeySize = 0x08;
inline constexpr Field<u32> kGdFieldResetBits{0x08};
inline constexpr Field<i32> kGdFieldSaveFile{0x10};  // -1 not saved

// Save files.
inline constexpr Field<u32> kGdMgrFileCount{0xCC0};
inline constexpr Field<uptr> kGdMgrFiles{0xCC8};
inline constexpr Field<i32> kGdMgrActiveSaves{0xD0C};
inline constexpr Field<u8> kGdMgrSyncBusy{0xD10};
inline constexpr u32 kGdDescSize = 0x80;
inline constexpr Field<u32> kGdDescBufSize{0x50};
inline constexpr Field<u32> kGdDescWritten{0x58};
inline constexpr Field<uptr> kGdDescSaveBuf{0x60};
inline constexpr Field<u8> kGdDescFlags{0x78};
inline constexpr Field<u8> kGdDescLoadOk{0x7A};

// --- Scene: [[main+scene_mgr_ptr]+kSceneMgrCurrent] ------------------------------------------------
inline constexpr Field<uptr> kSceneMgrCurrent{0x1F0};
inline constexpr Field<u32> kSceneCompCount{0x50};
inline constexpr Field<uptr> kSceneComps{0x58};  // component pointers
// Component indices.
inline constexpr u32 kSceneSequence = 0;
inline constexpr u32 kSceneAutoSave = 12;
inline constexpr u32 kSceneMinigame = 18;
inline constexpr u32 kSceneTimer = 19;
inline constexpr u32 kSceneWarpMgr = 22;

// AutoSaveMgr: slot A wins when valid; slot B is handed Link's restart point.
inline constexpr Field<Bytes> kAutoSaveSlotB{0x178};
inline constexpr Field<Bytes> kAutoSaveSlotA{0x198};
inline constexpr u32 kAutoSaveSlotSize = 0x14;
inline constexpr Field<f32> kAutoSaveSlotYaw{0x00};
inline constexpr Field<Vec3> kAutoSaveSlotPos{0x04};
inline constexpr Field<u8> kAutoSaveSlotValid{0x10};
inline constexpr Field<Bytes> kAutoSaveLinkState{0x1DC};  // char[]

inline constexpr Field<u32> kSafetyFlags{0x50};
inline constexpr Field<u32> kSafetyNameHash{0x54};
inline constexpr Field<uptr> kWarpMgrListener{0xB8};  // a listener's vtable

// --- World manager ------------------------------------------------------------------------------
inline constexpr Field<uptr> kWmClock{0x578};
inline constexpr u32 kClockGetTimeSlot = 0x30;

// --- Pause manager ------------------------------------------------------------------------------
inline constexpr Field<std::array<u32, 3>> kPauseMgrMasks{0x30};
inline constexpr u32 kPauseTypeSize = 0x20;
inline constexpr Field<u32> kPauseTypeId{0x08};
inline constexpr Field<std::array<u32, 3>> kPauseTypeMasks{0x0C};
inline constexpr Field<u32> kPauseTypeCount{0x1C};

// --- ChallengeMgr (quests) ----------------------------------------------------------------------
inline constexpr Field<u8> kQuestMgrReady{0x70};
inline constexpr Field<u8> kQuestMgrResync{0x72};
inline constexpr Field<u8> kQuestMgrSaveLoading{0x73};
inline constexpr Field<u8> kQuestMgrNoResync{0x75};

// --- Equipment ----------------------------------------------------------------------------------
inline constexpr Field<uptr> kEquipOwnerComponent{0x470};

// --- Audio (aal system) -------------------------------------------------------------------------
inline constexpr Field<uptr> kAalSysGroupMgr{0x18};
inline constexpr Field<u8> kAalGroupMgrReady{0x08};
inline constexpr Field<u32> kAalGroupMgrTableCount{0x840};
inline constexpr Field<uptr> kAalGroupMgrTableEntries{0x848};
inline constexpr u32 kAalGroupMgrSize = 0x850;
// Group table entry: u32 name CRC, then the group.
inline constexpr Field<uptr> kAalGroupEntryGroup{0x08};
inline constexpr u32 kAalGroupEntrySize = 0x10;
inline constexpr u32 kAalGroupVtSetMute = 0x68;

// --- Save captions: [main+caption_mgr_ptr] --------------------------------------------------------
inline constexpr u32 kCapSize = 0x98;
inline constexpr Field<i32> kCapListN0{0x08};  // the entries of the normal slots (slot_00..05)
inline constexpr Field<uptr> kCapList0{0x10};   // Entry *[]
inline constexpr Field<i32> kCapListN1{0x48};  // the Master Quest ones (slot_06..11)
inline constexpr Field<uptr> kCapList1{0x50};
inline constexpr Field<u8> kCapEntryState{0x00};
inline constexpr Field<i32> kCapEntrySlot{0x04};  // an entry's slot in its list (0..5)
inline constexpr u32 kCapEntrySize = 0x5A0;
inline constexpr Field<i32> kCapLatest{0x88};   // the latest save's slot; -1: the newest caption's
inline constexpr Field<u8> kCapState{0x8C};    // 0 empty, 1 reading, 2 sorting, 3 busy, 4 loaded
inline constexpr Field<u8> kCapRequest{0x8D};  // bit 0, a load is asked for
inline constexpr Field<u8> kCapExists{0x8E};   // a save is in the normal list
inline constexpr Field<u8> kCapMqMode{0x91};   // which six slots the menus show

}  // namespace gz::game::off
