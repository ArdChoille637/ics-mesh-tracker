#pragma once
#include <cstdint>
#include <cstring>
#include <mutex>
#include "packet.h"

// TEAM_LEAD-side aggregation of member telemetry into TELEMETRY_BATCH frames.
//
// Why this exists (fixes a replay bug): TelemetryPayload.step_count is a
// per-report DELTA ("steps since last report", StepPdr::popReport() zeroes it).
// The lead used to keep each member's LAST payload in a fixed array and re-send
// the whole array every second, forever. Two consequences on the SBC, which
// advances position by step_count x stride on every ingest and treats every
// ingest as proof of life:
//   - a member that stopped reporting was replayed indefinitely: its last steps
//     were re-applied each second (phantom walking) and its staleness clock
//     never ran, so a possibly-downed responder stayed "live";
//   - even for a healthy member, report/send jitter meant a report was forwarded
//     0, 1 or 2 times, silently dropping or double-counting steps.
//
// Contract now:
//   - A member report is forwarded AT MOST ONCE. drainFresh() emits only members
//     with a report not yet sent; a silent member simply stops appearing, so the
//     SBC's own staleness logic (fusion.STALE_AGE_S) runs honestly.
//   - If several reports from one member arrive between drains, their step deltas
//     are SUMMED (saturating at 255) with a step-weighted mean stride, so no
//     steps are lost to timing jitter. Every other field is latest-wins.
//   - Members silent for kMemberEvictMs are evicted to reclaim a slot (there are
//     only kMaxTelemetryBatch). That is slot housekeeping, NOT an accountability
//     signal — the SBC flags a silent responder stale long before this (15 s).
//     60 s is a placeholder pending the Science 3.2 doctrine grounding.
//
// Thread safety: onReport() runs on the WiFi/ESP-NOW task, drainFresh()/
// evictSilent() on the loop task; all public methods take one mutex.
//
// Header-only and free of Arduino dependencies on purpose so it is unit-testable
// on a host compiler: see firmware/host_tests/.
namespace icsmesh {

class TeamBatchAggregator {
 public:
  static constexpr uint32_t kMemberEvictMs = 60000;

  // Record one report from `node_id` (a team member, or the lead itself).
  // Returns false only if the roster is full and `node_id` is not already in it.
  bool onReport(uint16_t node_id, const TelemetryPayload& t, uint32_t now_ms) {
    std::lock_guard<std::mutex> g(mu_);
    Slot* s = find(node_id);
    if (!s) {
      if (count_ >= kMaxTelemetryBatch) {
        rejected_++;
        return false;
      }
      s = &slots_[count_++];
      *s = Slot{};
      s->node_id = node_id;
      s->telemetry = t;
    } else if (s->pending) {
      // An earlier report was never forwarded: merge, don't overwrite, so its
      // steps survive. Everything except the step fields is latest-wins.
      const uint32_t old_steps = s->telemetry.step_count;
      const uint32_t new_steps = t.step_count;
      const uint32_t total = old_steps + new_steps;
      const uint32_t stride_sum = old_steps * s->telemetry.stride_mm + new_steps * t.stride_mm;
      s->telemetry = t;
      s->telemetry.step_count = static_cast<uint8_t>(total > 255 ? 255 : total);
      s->telemetry.stride_mm = static_cast<uint16_t>(total ? stride_sum / total : 0);
    } else {
      s->telemetry = t;
    }
    s->pending = true;
    s->last_rx_ms = now_ms;
    return true;
  }

  // Fill `out` with every member that has an unsent report, mark them sent, and
  // return how many. `out.count` is set; an empty batch (count 0) is valid and is
  // still worth sending (EspNowMesh::sendTelemetryBatch emits the anchor ping).
  uint8_t drainFresh(TelemetryBatchPayload& out) {
    std::lock_guard<std::mutex> g(mu_);
    uint8_t n = 0;
    for (uint8_t i = 0; i < count_; i++) {
      Slot& s = slots_[i];
      if (!s.pending) continue;
      out.member[n].node_id = s.node_id;
      out.member[n].telemetry = s.telemetry;
      n++;
      s.pending = false;
      // The delta has been handed off; make sure it can never be re-sent.
      s.telemetry.step_count = 0;
      s.telemetry.stride_mm = 0;
    }
    out.count = n;
    return n;
  }

  // Drop members that have been silent for more than kMemberEvictMs. Returns the
  // number evicted. Wrap-safe for the 49-day millis() rollover.
  uint8_t evictSilent(uint32_t now_ms) {
    std::lock_guard<std::mutex> g(mu_);
    uint8_t kept = 0;
    for (uint8_t i = 0; i < count_; i++) {
      if (static_cast<uint32_t>(now_ms - slots_[i].last_rx_ms) > kMemberEvictMs) continue;
      if (kept != i) slots_[kept] = slots_[i];
      kept++;
    }
    const uint8_t evicted = static_cast<uint8_t>(count_ - kept);
    count_ = kept;
    return evicted;
  }

  uint8_t memberCount() const {
    std::lock_guard<std::mutex> g(mu_);
    return count_;
  }

  // Reports refused because the roster was full (a 13th distinct node).
  uint32_t rejectedCount() const {
    std::lock_guard<std::mutex> g(mu_);
    return rejected_;
  }

 private:
  struct Slot {
    uint16_t node_id = 0;
    TelemetryPayload telemetry{};
    uint32_t last_rx_ms = 0;
    bool pending = false;     // true = holds a report not yet forwarded
  };

  Slot* find(uint16_t node_id) {
    for (uint8_t i = 0; i < count_; i++) {
      if (slots_[i].node_id == node_id) return &slots_[i];
    }
    return nullptr;
  }

  mutable std::mutex mu_;
  Slot slots_[kMaxTelemetryBatch];
  uint8_t count_ = 0;
  uint32_t rejected_ = 0;
};

}  // namespace icsmesh
