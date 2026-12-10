#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "CameraHook.h"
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
constexpr std::size_t LookDelta = 0x2C;
constexpr std::size_t CameraDir = 0x54;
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

inline bool applyAnalog(void* actor, float ax, float ay, bool jump) {
  using namespace detail;
  char* comp = static_cast<char*>(findComponent(actor, input::ComponentId, input::ComponentSize));
  if (!comp) return false;
  const std::uint32_t direction = bit(input::Up) | bit(input::Down) | bit(input::Left) | bit(input::Right) |
                                  bit(input::UpLeft) | bit(input::UpRight) | bit(input::DownLeft) |
                                  bit(input::DownRight);
  const std::uint32_t jumpBits =
      bit(input::JumpDown) | bit(input::JumpInputWasPressed) | bit(input::JumpInputCurrentlyDown);
  const float analog[2] = {ax, ay};
  const std::size_t bases[2] = {input::RawInputState, input::InputState};
  bool ok = true;
  for (const std::size_t base : bases) {
    std::uint32_t flags = 0;
    if (!mem::safeRead(comp + base, &flags, sizeof flags)) {
      ok = false;
      continue;
    }
    flags &= ~direction;
    if (jump) flags |= jumpBits;
    else flags &= ~jumpBits;
    ok = mem::safeWrite(comp + base, &flags, sizeof flags) && ok;
    ok = mem::safeWrite(comp + base + input::StateAnalog, analog, sizeof analog) && ok;
  }
  return ok;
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

inline double wrap180(double degrees) {
  degrees = std::fmod(degrees, 360.0);
  if (degrees > 180.0) degrees -= 360.0;
  else if (degrees < -180.0) degrees += 360.0;
  return degrees;
}

inline bool readCamYaw(void* actor, double& out) {
  const char* comp = static_cast<const char*>(findComponent(actor, input::ComponentId, input::ComponentSize));
  if (!comp) return false;
  float v[3];
  if (!mem::safeRead(comp + input::CameraDir, v, sizeof v)) return false;
  if (!std::isfinite(v[0]) || !std::isfinite(v[2]) || v[0] * v[0] + v[2] * v[2] < 1e-6f) return false;
  out = yawTowardDeg(v[0], v[2]);
  return true;
}

inline bool readLookDelta(void* actor, float (&out)[2]) {
  const char* comp = static_cast<const char*>(findComponent(actor, input::ComponentId, input::ComponentSize));
  return comp && mem::safeRead(comp + input::LookDelta, out, sizeof out);
}

constexpr double kRadians = 3.14159265358979323846 / 180.0;

class Mover {
 public:
  enum class Cam : int { Idle = 0, Probe = 1, Track = 2, Dead = 3 };

  void requestJump() { jumpPending_ = true; }
  void forceLegacy() { analog_ = false; }
  bool active() const { return active_; }
  bool analogSteering() const { return analog_; }
  int lateralSign() const { return lateral_; }
  Cam camera() const { return static_cast<Cam>(cam_.load()); }
  bool cameraSteering() const { return camera() == Cam::Track; }
  double cameraScale() const { return k_; }
  void disableCamera() { cam_.store(static_cast<int>(Cam::Dead)); }

  bool walk(void* actor, double targetX, double targetZ) {
    Position feet;
    if (!readFeet(actor, feet)) return false;
    camhook::ensure(&Mover::steerThunk, this);
    ++calls_;
    const double dx = targetX - feet.x;
    const double dz = targetZ - feet.z;
    const double dist = std::hypot(dx, dz);
    if (dist > 1e-6) theta_ = yawTowardDeg(dx, dz);
    float yaw = 0.f;
    const bool haveYaw = readYaw(actor, yaw);
    if (calls_ == 1) startFeet_ = feet;
    rel_ = haveYaw ? wrap180(theta_ - yaw) : 0.0;
    const bool window = calls_ % 5 == 1;
    if (window) review(feet, yaw, haveYaw);
    const bool jump = jumpPending_;
    jumpPending_ = false;
    bool ok;
    if (analog_ && haveYaw) {
      const double r = rel_ * kRadians;
      cmd_[0] = static_cast<float>(-lateral_ * std::sin(r));
      cmd_[1] = static_cast<float>(std::cos(r));
      ok = applyAnalog(actor, cmd_[0], cmd_[1], jump);
    } else {
      const Cam c = camera();
      if (dist > 1e-6 && c != Cam::Probe && c != Cam::Track) setYaw(actor, static_cast<float>(theta_));
      cmd_[0] = 0.f;
      cmd_[1] = 1.f;
      ok = applyWalk(actor, true, jump);
    }
    if (ok) {
      actor_.store(actor);
      active_ = true;
    }
    thetaA_.store(theta_);
    sinceWalk_.store(0);
    steerOn_.store(true);
    supervise(feet);
    if (window) trace(actor, feet, targetX, targetZ, dist, haveYaw ? yaw : NAN);
    return ok;
  }

  void stop() {
    steerOn_.store(false);
    jumpPending_ = false;
    if (camera() == Cam::Dead && deaths_ < 2) cam_.store(static_cast<int>(Cam::Idle));
    if (!active_) return;
    active_ = false;
    haveWindow_ = false;
    calls_ = 0;
    mirrorVotes_ = 0;
    ignoredVotes_ = 0;
    InputSnapshot b;
    InputSnapshot a;
    const bool ok = releaseWalk(actor_.load(), &b, &a);
    if (releaseLogs_++ >= 20) return;
    const auto d = [](float v) { return static_cast<double>(v); };
    diag::logf("walk-release ok=%d raw=0x%08x->0x%08x state=0x%08x->0x%08x analog=(%.2f,%.2f)->(%.2f,%.2f) move=(%.2f,%.2f)->(%.2f,%.2f)",
               ok ? 1 : 0, b.raw, a.raw, b.state, a.state, d(b.rawAnalog[0]), d(b.rawAnalog[1]), d(a.rawAnalog[0]),
               d(a.rawAnalog[1]), d(b.move[0]), d(b.move[1]), d(a.move[0]), d(a.move[1]));
  }

  void steerFrame() {
    if (!steerOn_.load()) {
      if (camLive_) endSteer();
      return;
    }
    if (camera() == Cam::Dead) return;
    const unsigned stale = sinceWalk_.fetch_add(1);
    if (stale > kStaleFrames) {
      if (stale == kReleaseFrames && active_.load()) staleRelease();
      return;
    }
    void* const actor = actor_.load();
    float yawF = 0.f;
    if (!actor || !readYaw(actor, yawF)) return;
    char* const comp = static_cast<char*>(findComponent(actor, input::ComponentId, input::ComponentSize));
    if (!comp) return;
    const double yaw = yawF;
    const unsigned frame = frames_.fetch_add(1) + 1;
    if (!camLive_) beginSteer(yaw, frame);
    const double delta = wrap180(yaw - lastYaw_);
    lastYaw_ = yaw;
    if (kKnown_ && pending_ != 0.0) {
      const double np = pending_ - delta / k_;
      pending_ = np * pending_ < 0.0 ? 0.0 : np;
    }
    const double e = wrap180(thetaA_.load() - yaw);
    const double u = kKnown_ ? trackStep(e) : probeStep(yaw, e);
    if (camera() == Cam::Dead) return;
    if (std::fabs(e) < 2.0 && !aligned_) {
      aligned_ = true;
      diag::logf("cam-steer aligned after %u frames: yaw=%.1f wanted=%.1f k=%.4f", frame - camStart_, yaw, thetaA_.load(), kKnown_ ? k_ : 0.0);
    }
    if (u != 0.0) {
      float look[2] = {0.f, 0.f};
      if (!mem::safeRead(comp + input::LookDelta, look, sizeof look)) return;
      look[0] += static_cast<float>(u);
      if (!mem::safeWrite(comp + input::LookDelta, look, sizeof look)) {
        if (++writeFails_ >= 5) kill("look delta not writable");
        return;
      }
      if (kKnown_) pending_ += u;
      settleU_ += u;
      markU_ += u;
      lastCmd_.store(frame);
    }
    if (kKnown_) bookkeeping(yaw, u);
  }

 private:
  static void steerThunk(void* self) { static_cast<Mover*>(self)->steerFrame(); }

  void staleRelease() {
    InputSnapshot b;
    InputSnapshot a;
    const bool ok = releaseWalk(actor_.load(), &b, &a);
    diag::logf("walk-release stale (no player tick for %u frames) ok=%d raw=0x%08x->0x%08x", kReleaseFrames, ok ? 1 : 0, b.raw, a.raw);
  }

  bool camBusy() const {
    const Cam c = camera();
    return (c == Cam::Probe || c == Cam::Track) && frames_.load() - lastCmd_.load() < 45u;
  }

  void beginSteer(double yaw, unsigned frame) {
    camLive_ = true;
    cam_.store(static_cast<int>(kKnown_ ? Cam::Track : Cam::Probe));
    pending_ = 0;
    markU_ = 0;
    markFrames_ = 0;
    markYaw_ = yaw;
    lastYaw_ = yaw;
    settleYaw0_ = yaw;
    settleU_ = 0;
    quiet_ = 0;
    probePhase_ = 0;
    aligned_ = false;
    deadWindows_ = 0;
    writeFails_ = 0;
    camStart_ = frame;
    if (camLogs_++ < 60)
      diag::logf("cam-steer start yaw=%.1f wanted=%.1f k=%s%.4f", yaw, thetaA_.load(), kKnown_ ? "" : "unknown/", kKnown_ ? k_ : 0.0);
  }

  void endSteer() {
    camLive_ = false;
    pending_ = 0;
    markU_ = 0;
    markFrames_ = 0;
    probePhase_ = 0;
    if (camera() != Cam::Dead) cam_.store(static_cast<int>(Cam::Idle));
  }

  void kill(const char* why) {
    ++deaths_;
    cam_.store(static_cast<int>(Cam::Dead));
    diag::logf("cam-steer disabled: %s (k=%.4f probe=%.2f), the analog steering keeps working", why, kKnown_ ? k_ : 0.0, probeUnits_);
  }

  double probeStep(double yaw, double e) {
    if (probePhase_ == 0) {
      if (std::fabs(e) < kProbeStart) return 0.0;
      probePhase_ = 1;
      probeFrames_ = 0;
      probeSign_ = e > 0 ? 1.0 : -1.0;
      settleYaw0_ = yaw;
      settleU_ = 0;
    }
    if (probePhase_ == 1) {
      if (++probeFrames_ >= kProbeFrames) {
        probePhase_ = 2;
        probeFrames_ = 0;
      }
      return probeSign_ * probeUnits_;
    }
    if (++probeFrames_ < kHoldFrames) return 0.0;
    probePhase_ = 0;
    const double dY = wrap180(yaw - settleYaw0_);
    const double U = settleU_;
    settleYaw0_ = yaw;
    settleU_ = 0;
    if (camLogs_++ < 60) diag::logf("cam-steer probe units=%.2f U=%.2f dYaw=%.3f", probeUnits_, U, dY);
    if (std::fabs(U) < 1e-9) return 0.0;
    if (std::fabs(dY) < kMinResp) {
      if (++probeLevel_ > 5) kill("no response to look delta");
      else probeUnits_ *= 4.0;
      return 0.0;
    }
    const double k = dY / U;
    if (std::fabs(k) < 1e-4 || std::fabs(k) > 1e3) {
      kill("implausible look scale");
      return 0.0;
    }
    k_ = k;
    kKnown_ = true;
    pending_ = 0;
    quiet_ = 0;
    markU_ = 0;
    markFrames_ = 0;
    markYaw_ = yaw;
    cam_.store(static_cast<int>(Cam::Track));
    diag::logf("cam-steer calibrated: %.4f deg per look unit (sign %s)", k_, k_ > 0 ? "+" : "-");
    return 0.0;
  }

  double trackStep(double e) const {
    const double ePred = e - k_ * pending_;
    if (std::fabs(ePred) <= kDeadzone) return 0.0;
    double step = std::clamp(kGain * ePred, -kMaxStep, kMaxStep);
    const double floorStep = std::min(std::fabs(ePred), 0.15);
    if (std::fabs(step) < floorStep) step = std::copysign(floorStep, ePred);
    return std::clamp(step / k_, -kMaxUnits, kMaxUnits);
  }

  void bookkeeping(double yaw, double u) {
    quiet_ = u == 0.0 ? quiet_ + 1 : 0;
    if (quiet_ >= kHoldFrames && settleU_ != 0.0 && std::fabs(settleU_ * k_) >= 4.0) {
      const double ks = wrap180(yaw - settleYaw0_) / settleU_;
      const double ratio = ks / k_;
      if (ratio > 0.4 && ratio < 2.5) {
        if (camLogs_++ < 60) diag::logf("cam-steer rescale %.4f -> %.4f (settled over %.1f units)", k_, 0.5 * (k_ + ks), settleU_);
        k_ = 0.5 * (k_ + ks);
      }
      settleYaw0_ = yaw;
      settleU_ = 0;
    }
    if (++markFrames_ < kDeadWindow) return;
    const double dY = wrap180(yaw - markYaw_);
    if (std::fabs(markU_ * k_) > 1.0 && std::fabs(dY) < kMinResp) {
      if (++deadWindows_ >= 4) kill("look delta stopped working");
    } else if (std::fabs(dY) >= kMinResp) {
      deadWindows_ = 0;
    }
    markYaw_ = yaw;
    markU_ = 0;
    markFrames_ = 0;
  }

  void review(const Position& feet, float yaw, bool haveYaw) {
    moved5_ = 0;
    heading_ = NAN;
    if (haveWindow_) {
      const double mx = feet.x - windowFeet_.x;
      const double mz = feet.z - windowFeet_.z;
      moved5_ = std::hypot(mx, mz);
      if (moved5_ > 0.05) heading_ = yawTowardDeg(mx, mz);
    }
    windowFeet_ = feet;
    haveWindow_ = true;
    if (camBusy()) {
      mirrorVotes_ = 0;
      ignoredVotes_ = 0;
      return;
    }
    if (!analog_ || !haveYaw || std::isnan(heading_) || moved5_ < 0.4 || std::fabs(rel_) < 25.0) return;
    const double y = yaw;
    const double same = std::fabs(wrap180(heading_ - theta_));
    const double mirror = std::fabs(wrap180(heading_ - (2.0 * y - theta_)));
    const double ahead = std::fabs(wrap180(heading_ - y));
    if (mirror + 20.0 < same && mirror + 20.0 < ahead) {
      ++mirrorVotes_;
      ignoredVotes_ = 0;
    } else if (ahead + 20.0 < same && ahead + 20.0 < mirror) {
      ++ignoredVotes_;
      mirrorVotes_ = 0;
    } else {
      mirrorVotes_ = 0;
      ignoredVotes_ = 0;
    }
    if (mirrorVotes_ >= 2 && flips_ < 2) {
      lateral_ = -lateral_;
      ++flips_;
      mirrorVotes_ = 0;
      diag::logf("walk-steer lateral sign flipped to %d (heading=%.1f wanted=%.1f yaw=%.1f)", lateral_, heading_, theta_, y);
    }
    if (ignoredVotes_ >= 3) {
      analog_ = false;
      diag::logf("walk-steer fallback: analog direction ignored (heading=%.1f wanted=%.1f yaw=%.1f), using forward key + yaw",
                 heading_, theta_, y);
    }
  }

  void supervise(const Position& feet) {
    if (!analog_ || proven_) return;
    const double moved = std::hypot(feet.x - startFeet_.x, feet.z - startFeet_.z);
    if (moved >= 1.0) {
      proven_ = true;
      diag::logf("walk-steer analog steering moves the player (moved=%.2f in %u ticks)", moved, calls_);
    } else if (calls_ >= 30) {
      analog_ = false;
      diag::logf("walk-steer fallback: no movement from analog input after %u ticks (moved=%.2f), using forward key + yaw",
                 calls_, moved);
    }
  }

  void trace(void* actor, const Position& feet, double tx, double tz, double dist, float yaw) {
    if (traceLines_ >= 400) return;
    ++traceLines_;
    double cam = NAN;
    readCamYaw(actor, cam);
    float look[2] = {NAN, NAN};
    readLookDelta(actor, look);
    const auto d = [](float v) { return static_cast<double>(v); };
    diag::logf("walk-trace n=%u mode=%s target=(%.2f,%.2f) feet=(%.3f,%.3f) dist=%.2f yaw=%.1f cam=%.1f theta=%.1f rel=%.1f cmd=(%.2f,%.2f) lat=%d heading=%.1f moved5=%.2f look=(%.3f,%.3f) cs=%d hook=%d k=%.4f",
               calls_, analog_ ? "analog" : "legacy", tx, tz, feet.x, feet.z, dist, d(yaw), cam, theta_, rel_,
               d(cmd_[0]), d(cmd_[1]), lateral_, heading_, moved5_, d(look[0]), d(look[1]), static_cast<int>(camera()),
               camhook::installed() ? 1 : 0, kKnown_ ? k_ : 0.0);
  }

  static constexpr unsigned kStaleFrames = 20;
  static constexpr unsigned kReleaseFrames = 90;
  static constexpr unsigned kProbeFrames = 4;
  static constexpr unsigned kHoldFrames = 10;
  static constexpr unsigned kDeadWindow = 16;
  static constexpr double kGain = 0.4;
  static constexpr double kMaxStep = 25.0;
  static constexpr double kDeadzone = 0.5;
  static constexpr double kProbeStart = 1.5;
  static constexpr double kMaxUnits = 3000.0;
  static constexpr double kMinResp = 0.02;

  std::atomic<void*> actor_{nullptr};
  std::atomic<bool> steerOn_{false};
  std::atomic<double> thetaA_{0.0};
  std::atomic<unsigned> sinceWalk_{0};
  std::atomic<unsigned> frames_{0};
  std::atomic<unsigned> lastCmd_{0};
  std::atomic<int> cam_{0};
  std::atomic<bool> active_{false};
  bool jumpPending_ = false;
  bool analog_ = true;
  bool proven_ = false;
  bool haveWindow_ = false;
  int lateral_ = 1;
  int flips_ = 0;
  int mirrorVotes_ = 0;
  int ignoredVotes_ = 0;
  unsigned calls_ = 0;
  int traceLines_ = 0;
  int releaseLogs_ = 0;
  double theta_ = 0;
  double rel_ = 0;
  double heading_ = NAN;
  double moved5_ = 0;
  float cmd_[2] = {0.f, 0.f};
  Position startFeet_;
  Position windowFeet_;

  bool camLive_ = false;
  bool kKnown_ = false;
  bool aligned_ = false;
  double lastYaw_ = 0;
  double markYaw_ = 0;
  double markU_ = 0;
  double pending_ = 0;
  double k_ = 0;
  double settleYaw0_ = 0;
  double settleU_ = 0;
  double probeUnits_ = 0.25;
  double probeSign_ = 1.0;
  unsigned markFrames_ = 0;
  unsigned camStart_ = 0;
  unsigned probeFrames_ = 0;
  unsigned quiet_ = 0;
  int probePhase_ = 0;
  int probeLevel_ = 0;
  int deadWindows_ = 0;
  int writeFails_ = 0;
  int deaths_ = 0;
  int camLogs_ = 0;
};

}  // namespace routewalker::game
