#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "RouteState.h"
#include "RwSafe.h"

namespace routewalker::game {

namespace off {
constexpr std::size_t ActorEntityContext = 0x8;
constexpr std::size_t ActorStateVector = 0x228;
constexpr std::size_t ActorAabbShape = 0x230;
constexpr std::size_t ActorRotation = 0x238;
constexpr std::size_t CtxRegistry = 0x8;
constexpr std::size_t CtxEntity = 0x10;
constexpr std::size_t RegBucketsBegin = 0x38;
constexpr std::size_t RegBucketsEnd = 0x40;
constexpr std::size_t RegNodesBegin = 0x50;
constexpr std::size_t RegNodesEnd = 0x58;
constexpr std::size_t StorageSparseBegin = 0x8;
constexpr std::size_t StorageSparseEnd = 0x10;
constexpr std::size_t StoragePayloadBegin = 0x50;
constexpr std::size_t StoragePayloadEnd = 0x58;
constexpr std::size_t SparsePageSize = 2048;
constexpr std::size_t PackedPageSize = 128;
constexpr std::uint32_t IndexMask = 0x3FFFF;
constexpr std::uint32_t GenerationMask = 0xFFFC0000;
} // namespace off

namespace input {
constexpr std::uint32_t ComponentId = 0x018B1887;
constexpr std::size_t ComponentSize = 0x64;
constexpr std::size_t InputState = 0x0;
constexpr std::size_t RawInputState = 0x10;
constexpr std::size_t StateAnalog = 0x4;
enum Flag : unsigned {
    JumpDown = 7,
    SprintDown = 8,
    UpLeft = 9,
    UpRight = 10,
    DownLeft = 11,
    DownRight = 12,
    Up = 13,
    Down = 14,
    Left = 15,
    Right = 16,
    JumpInputWasPressed = 25,
    JumpInputCurrentlyDown = 26
};
} // namespace input

namespace detail {

static_assert(sizeof(void*) == 8, "64-bit only");

struct RegistryNode {
    std::size_t next;
    std::uint32_t id;
    std::uint32_t padding;
    void* storage;
    std::uintptr_t owner;
};
static_assert(sizeof(RegistryNode) == 0x20);

constexpr std::size_t kMaxTable = std::size_t(1) << 24;

template <class T>
inline bool ld(const void* base, std::size_t offset, T& out) {
    return mem::rd(base, offset, out);
}

constexpr std::uint32_t bit(unsigned flag) { return 1u << flag; }

} // namespace detail

inline void* findComponent(void* actor, std::uint32_t id, std::size_t elementSize) {
    using namespace detail;
    if (!actor) return nullptr;
    const char* ctx = static_cast<const char*>(actor) + off::ActorEntityContext;
    const void* registry = nullptr;
    std::uint32_t entity = 0;
    if (!ld(ctx, off::CtxRegistry, registry) || !ld(ctx, off::CtxEntity, entity) || !registry) return nullptr;

    const std::size_t* buckets = nullptr;
    const std::size_t* bucketsEnd = nullptr;
    const RegistryNode* nodes = nullptr;
    const RegistryNode* nodesEnd = nullptr;
    if (!ld(registry, off::RegBucketsBegin, buckets) || !ld(registry, off::RegBucketsEnd, bucketsEnd) ||
        !ld(registry, off::RegNodesBegin, nodes) || !ld(registry, off::RegNodesEnd, nodesEnd))
        return nullptr;
    if (!buckets || bucketsEnd <= buckets || !nodes || nodesEnd <= nodes) return nullptr;
    const std::size_t bucketCount = static_cast<std::size_t>(bucketsEnd - buckets);
    if (bucketCount & (bucketCount - 1)) return nullptr;
    const std::size_t nodeCount = static_cast<std::size_t>(nodesEnd - nodes);
    if (bucketCount > kMaxTable || nodeCount > kMaxTable) return nullptr;

    const void* storage = nullptr;
    std::size_t index = 0;
    if (!mem::safeRead(buckets + ((bucketCount - 1) & id), &index, sizeof index)) return nullptr;
    for (std::size_t remaining = nodeCount; remaining && index < nodeCount; --remaining) {
        RegistryNode node{};
        if (!mem::safeRead(nodes + index, &node, sizeof node)) return nullptr;
        if (node.id == id) {
            storage = node.storage;
            break;
        }
        index = node.next;
    }
    if (!storage) return nullptr;

    const std::uint32_t entityIndex = entity & off::IndexMask;
    const std::uint32_t* const* sparseBegin = nullptr;
    const std::uint32_t* const* sparseEnd = nullptr;
    if (!ld(storage, off::StorageSparseBegin, sparseBegin) || !ld(storage, off::StorageSparseEnd, sparseEnd))
        return nullptr;
    const std::size_t sparsePage = entityIndex / off::SparsePageSize;
    if (!sparseBegin || sparseEnd <= sparseBegin || sparsePage >= static_cast<std::size_t>(sparseEnd - sparseBegin))
        return nullptr;
    const std::uint32_t* sparse = nullptr;
    if (!mem::safeRead(sparseBegin + sparsePage, &sparse, sizeof sparse) || !sparse) return nullptr;
    std::uint32_t packed = 0;
    if (!mem::safeRead(sparse + entityIndex % off::SparsePageSize, &packed, sizeof packed)) return nullptr;
    if ((packed ^ (entity & off::GenerationMask)) >= off::IndexMask) return nullptr;
    const std::size_t packedIndex = packed & off::IndexMask;

    char* const* payloadBegin = nullptr;
    char* const* payloadEnd = nullptr;
    if (!ld(storage, off::StoragePayloadBegin, payloadBegin) || !ld(storage, off::StoragePayloadEnd, payloadEnd))
        return nullptr;
    const std::size_t payloadPage = packedIndex / off::PackedPageSize;
    if (!payloadBegin || payloadEnd <= payloadBegin || payloadPage >= static_cast<std::size_t>(payloadEnd - payloadBegin))
        return nullptr;
    char* page = nullptr;
    if (!mem::safeRead(payloadBegin + payloadPage, &page, sizeof page) || !page) return nullptr;
    return page + (packedIndex % off::PackedPageSize) * elementSize;
}

inline bool applyWalk(void* actor, bool forward, bool jump) {
    using namespace detail;
    if (!forward && !jump) return true;
    char* comp = static_cast<char*>(findComponent(actor, input::ComponentId, input::ComponentSize));
    if (!comp) return false;
    char* raw = comp + input::RawInputState;
    std::uint32_t flags = 0;
    if (!mem::safeRead(raw, &flags, sizeof flags)) return false;
    if (forward) {
        flags |= bit(input::Up);
        flags &= ~(bit(input::Down) | bit(input::Left) | bit(input::Right) | bit(input::UpLeft) |
                   bit(input::UpRight) | bit(input::DownLeft) | bit(input::DownRight));
        const float analog[2] = {0.f, 1.f};
        if (!mem::safeWrite(raw + input::StateAnalog, analog, sizeof analog)) return false;
    }
    if (jump) flags |= bit(input::JumpDown) | bit(input::JumpInputWasPressed) | bit(input::JumpInputCurrentlyDown);
    return mem::safeWrite(raw, &flags, sizeof flags);
}

inline bool readFeet(void* actor, Position& out) {
    using namespace detail;
    if (!actor) return false;
    const void* shape = nullptr;
    if (!ld(actor, off::ActorAabbShape, shape) || !shape) return false;
    float a[6];
    if (!mem::safeRead(shape, a, sizeof a)) return false;
    for (float v : a)
        if (!std::isfinite(v)) return false;
    const float height = a[4] - a[1];
    if (height < 0.3f || height > 4.f) return false;
    out.x = (static_cast<double>(a[0]) + a[3]) * 0.5;
    out.y = a[1];
    out.z = (static_cast<double>(a[2]) + a[5]) * 0.5;
    return true;
}

inline bool readEye(void* actor, Position& out) {
    using namespace detail;
    if (!actor) return false;
    const void* state = nullptr;
    if (!ld(actor, off::ActorStateVector, state) || !state) return false;
    float p[3];
    if (!mem::safeRead(state, p, sizeof p)) return false;
    for (float v : p)
        if (!std::isfinite(v)) return false;
    out = Position{p[0], p[1], p[2]};
    return true;
}

inline double yawTowardDeg(double dx, double dz) {
    return std::atan2(-dx, dz) * 180.0 / 3.14159265358979323846;
}

inline bool setYaw(void* actor, float yawDeg) {
    using namespace detail;
    if (!actor) return false;
    void* rot = nullptr;
    if (!ld(actor, off::ActorRotation, rot) || !rot) return false;
    return mem::safeWrite(static_cast<char*>(rot) + 4, &yawDeg, sizeof yawDeg) &&
           mem::safeWrite(static_cast<char*>(rot) + 12, &yawDeg, sizeof yawDeg);
}

inline bool readYaw(void* actor, float& out) {
    using namespace detail;
    if (!actor) return false;
    const void* rot = nullptr;
    if (!ld(actor, off::ActorRotation, rot) || !rot) return false;
    if (!mem::rd(rot, 4, out)) return false;
    return std::isfinite(out);
}

class Mover {
public:
    void requestJump() { jumpPending_ = true; }

    bool walk(void* actor, double targetX, double targetZ) {
        Position feet;
        if (!readFeet(actor, feet)) return false;
        const double dx = targetX - feet.x;
        const double dz = targetZ - feet.z;
        if (std::hypot(dx, dz) > 1e-6) setYaw(actor, static_cast<float>(yawTowardDeg(dx, dz)));
        const bool jump = jumpPending_;
        jumpPending_ = false;
        return applyWalk(actor, true, jump);
    }

    void stop() { jumpPending_ = false; }

private:
    bool jumpPending_ = false;
};

} // namespace routewalker::game
