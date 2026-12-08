#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "RouteState.h"
#include "RwDiag.h"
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
}  // namespace off

namespace input {
constexpr std::uint32_t ComponentId = 0x018B1887;
constexpr std::size_t ComponentSize = 0x64;
constexpr std::size_t InputState = 0x0;
constexpr std::size_t RawInputState = 0x10;
constexpr std::size_t StateAnalog = 0x4;
constexpr std::size_t MoveVec = 0x24;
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
}  // namespace input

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

}  // namespace detail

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
  const std::uint32_t jumpBits =
      bit(input::JumpDown) | bit(input::JumpInputWasPressed) | bit(input::JumpInputCurrentlyDown);
  if (jump) flags |= jumpBits;
  else flags &= ~jumpBits;
  return mem::safeWrite(raw, &flags, sizeof flags);
}

struct InputSnapshot {
  std::uint32_t raw = 0;
  std::uint32_t state = 0;
  float rawAnalog[2] = {0.f, 0.f};
  float stateAnalog[2] = {0.f, 0.f};
  float move[2] = {0.f, 0.f};
};

inline bool readInput(const char* comp, InputSnapshot& s) {
  return mem::safeRead(comp + input::RawInputState, &s.raw, sizeof s.raw) &&
         mem::safeRead(comp + input::InputState, &s.state, sizeof s.state) &&
         mem::safeRead(comp + input::RawInputState + input::StateAnalog, s.rawAnalog, sizeof s.rawAnalog) &&
         mem::safeRead(comp + input::InputState + input::StateAnalog, s.stateAnalog, sizeof s.stateAnalog) &&
         mem::safeRead(comp + input::MoveVec, s.move, sizeof s.move);
}

inline bool releaseWalk(void* actor, InputSnapshot* before = nullptr, InputSnapshot* after = nullptr) {
  using namespace detail;
  char* comp = static_cast<char*>(findComponent(actor, input::ComponentId, input::ComponentSize));
  if (!comp) return false;
  if (before) readInput(comp, *before);
  const std::uint32_t clear = bit(input::Up) | bit(input::UpLeft) | bit(input::UpRight) | bit(input::JumpDown) |
                              bit(input::JumpInputWasPressed) | bit(input::JumpInputCurrentlyDown);
  const float zero[2] = {0.f, 0.f};
  const std::size_t bases[2] = {input::InputState, input::RawInputState};
  bool ok = true;
  for (const std::size_t base : bases) {
    std::uint32_t flags = 0;
    if (!mem::safeRead(comp + base, &flags, sizeof flags)) {
      ok = false;
      continue;
    }
    flags &= ~clear;
    ok = mem::safeWrite(comp + base, &flags, sizeof flags) && ok;
    ok = mem::safeWrite(comp + base + input::StateAnalog, zero, sizeof zero) && ok;
  }
  ok = mem::safeWrite(comp + input::MoveVec, zero, sizeof zero) && ok;
  if (after) readInput(comp, *after);
  return ok;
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
    const double dist = std::hypot(dx, dz);
    float yawBefore = NAN;
    readYaw(actor, yawBefore);
    float want = lastWant_;
    if (dist > 1e-6) {
      want = static_cast<float>(yawTowardDeg(dx, dz));
      setYaw(actor, want);
    }
    const bool jump = jumpPending_;
    jumpPending_ = false;
    const bool ok = applyWalk(actor, true, jump);
    if (ok) {
      actor_ = actor;
      active_ = true;
    }
    trace(feet, targetX, targetZ, dist, yawBefore, want);
    lastWant_ = want;
    return ok;
  }

  void stop() {
    jumpPending_ = false;
    if (!active_) return;
    active_ = false;
    haveTrace_ = false;
    calls_ = 0;
    InputSnapshot b;
    InputSnapshot a;
    const bool ok = releaseWalk(actor_, &b, &a);
    if (releaseLogs_++ >= 20) return;
    const auto d = [](float v) { return static_cast<double>(v); };
    diag::logf("walk-release ok=%d raw=0x%08x->0x%08x state=0x%08x->0x%08x analog=(%.2f,%.2f)->(%.2f,%.2f) move=(%.2f,%.2f)->(%.2f,%.2f)",
               ok ? 1 : 0, b.raw, a.raw, b.state, a.state, d(b.rawAnalog[0]), d(b.rawAnalog[1]), d(a.rawAnalog[0]),
               d(a.rawAnalog[1]), d(b.move[0]), d(b.move[1]), d(a.move[0]), d(a.move[1]));
  }

  bool active() const { return active_; }

 private:
  void trace(const Position& feet, double tx, double tz, double dist, float yawBefore, float want) {
    if (++calls_ % 5 != 1 || traceLines_ >= 400) return;
    ++traceLines_;
    double heading = NAN;
    double moved = 0;
    if (haveTrace_) {
      moved = std::hypot(feet.x - traceFeet_.x, feet.z - traceFeet_.z);
      if (moved > 0.05) heading = yawTowardDeg(feet.x - traceFeet_.x, feet.z - traceFeet_.z);
    }
    traceFeet_ = feet;
    haveTrace_ = true;
    diag::logf("walk-trace n=%u target=(%.2f,%.2f) feet=(%.3f,%.3f) dist=%.2f yawBefore=%.1f lastWrote=%.1f nowWrote=%.1f motionHeading=%.1f moved5=%.2f",
               calls_, tx, tz, feet.x, feet.z, dist, static_cast<double>(yawBefore), static_cast<double>(lastWant_),
               static_cast<double>(want), heading, moved);
  }

  void* actor_ = nullptr;
  bool active_ = false;
  bool jumpPending_ = false;
  bool haveTrace_ = false;
  float lastWant_ = NAN;
  unsigned calls_ = 0;
  int traceLines_ = 0;
  int releaseLogs_ = 0;
  Position traceFeet_;
};

}  // namespace routewalker::game
