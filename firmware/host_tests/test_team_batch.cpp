// Host-side tests for TeamBatchAggregator (no Arduino/ESP32 needed).
// Build + run: firmware/host_tests/run.sh
#include <atomic>
#include <cstdio>
#include <set>
#include <thread>
#include "../src/mesh/team_batch.h"

using namespace icsmesh;

static int g_fail = 0;
#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::printf("   FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);        \
      g_fail++;                                                              \
    }                                                                        \
  } while (0)

static TelemetryPayload rep(uint8_t steps, uint16_t stride, uint16_t heading = 0,
                            ParStatus par = ParStatus::OK) {
  TelemetryPayload t{};
  t.step_count = steps;
  t.stride_mm = stride;
  t.heading_mrad = heading;
  t.par_status = par;
  return t;
}

static void run(const char* name, void (*fn)()) {
  const int before = g_fail;
  fn();
  std::printf("%s %s\n", g_fail == before ? "ok  " : "FAIL", name);
}

// The bug: a member that stopped reporting was re-sent every second forever.
static void test_silent_member_is_not_replayed() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(300, rep(2, 700), 0);
  CHECK(agg.drainFresh(out) == 1);
  CHECK(out.member[0].node_id == 300);
  CHECK(out.member[0].telemetry.step_count == 2);
  for (uint32_t s = 1; s <= 60; s++) {          // 60 s of the member being dead
    CHECK(agg.drainFresh(out) == 0);
    CHECK(out.count == 0);
  }
}

static void test_report_forwarded_at_most_once() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(1, rep(3, 650), 0);
  CHECK(agg.drainFresh(out) == 1);
  CHECK(agg.drainFresh(out) == 0);
}

static void test_only_members_with_new_reports_are_included() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(1, rep(1, 700), 0);
  agg.onReport(2, rep(1, 700), 0);
  CHECK(agg.drainFresh(out) == 2);
  agg.onReport(1, rep(1, 700), 1000);
  CHECK(agg.drainFresh(out) == 1);
  CHECK(out.member[0].node_id == 1);
}

// Jitter: two reports between drains must not lose steps.
static void test_unsent_reports_accumulate_steps() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(7, rep(3, 700, 100, ParStatus::OK), 0);
  agg.onReport(7, rep(1, 900, 250, ParStatus::MAYDAY), 900);
  CHECK(agg.drainFresh(out) == 1);
  CHECK(out.member[0].telemetry.step_count == 4);
  CHECK(out.member[0].telemetry.stride_mm == (3 * 700 + 1 * 900) / 4);   // step-weighted
  CHECK(out.member[0].telemetry.heading_mrad == 250);                    // latest wins
  CHECK(out.member[0].telemetry.par_status == ParStatus::MAYDAY);        // latest wins
}

static void test_zero_step_reports_keep_zero_stride() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(7, rep(0, 0), 0);
  agg.onReport(7, rep(0, 0), 900);
  CHECK(agg.drainFresh(out) == 1);
  CHECK(out.member[0].telemetry.step_count == 0);
  CHECK(out.member[0].telemetry.stride_mm == 0);
}

// After a drain the old delta is gone: a later report must not merge with it.
static void test_report_after_drain_does_not_inherit_old_steps() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(5, rep(5, 800), 0);
  agg.drainFresh(out);
  agg.onReport(5, rep(1, 600), 1000);
  CHECK(agg.drainFresh(out) == 1);
  CHECK(out.member[0].telemetry.step_count == 1);
  CHECK(out.member[0].telemetry.stride_mm == 600);
}

static void test_steps_saturate_at_255() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(9, rep(200, 700), 0);
  agg.onReport(9, rep(200, 700), 1);
  agg.drainFresh(out);
  CHECK(out.member[0].telemetry.step_count == 255);
  CHECK(out.member[0].telemetry.stride_mm == 700);
}

static void test_silent_member_evicted_after_timeout() {
  TeamBatchAggregator agg;
  agg.onReport(1, rep(1, 700), 1000);
  CHECK(agg.evictSilent(1000 + TeamBatchAggregator::kMemberEvictMs) == 0);   // exactly at limit: kept
  CHECK(agg.memberCount() == 1);
  CHECK(agg.evictSilent(1000 + TeamBatchAggregator::kMemberEvictMs + 1) == 1);
  CHECK(agg.memberCount() == 0);
}

static void test_eviction_is_millis_rollover_safe() {
  TeamBatchAggregator agg;
  const uint32_t near_wrap = 0xFFFFFFFFu - 5000u;
  agg.onReport(1, rep(1, 700), near_wrap);
  CHECK(agg.evictSilent(near_wrap + 10000u) == 0);   // wrapped past 0, only 10 s elapsed
  CHECK(agg.memberCount() == 1);
}

static void test_eviction_keeps_live_members_and_their_pending_reports() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  agg.onReport(1, rep(1, 700), 0);          // will go silent
  agg.onReport(2, rep(2, 700), 50000);      // alive
  CHECK(agg.evictSilent(61000) == 1);
  CHECK(agg.memberCount() == 1);
  CHECK(agg.drainFresh(out) == 1);
  CHECK(out.member[0].node_id == 2);
  CHECK(out.member[0].telemetry.step_count == 2);
}

static void test_roster_capacity_and_slot_reclaim() {
  TeamBatchAggregator agg;
  for (uint16_t id = 1; id <= kMaxTelemetryBatch; id++) CHECK(agg.onReport(id, rep(1, 700), 0));
  CHECK(agg.memberCount() == kMaxTelemetryBatch);
  CHECK(!agg.onReport(99, rep(1, 700), 0));       // 13th distinct node refused
  CHECK(agg.rejectedCount() == 1);
  CHECK(agg.onReport(3, rep(1, 700), 10));        // existing member still accepted when full
  agg.evictSilent(TeamBatchAggregator::kMemberEvictMs + 1);   // all silent except id 3 (t=10)
  CHECK(agg.onReport(99, rep(1, 700), TeamBatchAggregator::kMemberEvictMs + 2));
}

// A full team must still fit the existing ESP-NOW frame splitting contract.
static void test_full_drain_fits_batch_payload() {
  TeamBatchAggregator agg;
  TelemetryBatchPayload out{};
  for (uint16_t id = 1; id <= kMaxTelemetryBatch; id++) agg.onReport(id, rep(1, 700), 0);
  CHECK(agg.drainFresh(out) == kMaxTelemetryBatch);
  CHECK(out.count == kMaxTelemetryBatch);
  std::set<uint16_t> ids;
  for (int i = 0; i < out.count; i++) ids.insert(out.member[i].node_id);
  CHECK(ids.size() == kMaxTelemetryBatch);
}

// Concurrency: the ESP-NOW callback (reports) and loop() (drain/evict) race.
// Every drained record must be well-formed, and no steps may be created or
// duplicated (drained <= reported). Run under -fsanitize=thread by run.sh to
// catch unsynchronized access.
static void test_concurrent_report_and_drain() {
  TeamBatchAggregator agg;
  constexpr int kReports = 60000;
  std::atomic<bool> done{false};
  std::atomic<uint32_t> fake_now_ms{0};
  std::atomic<uint64_t> reported{0};
  uint64_t drained = 0;
  bool malformed = false;

  std::thread wifi([&] {
    for (int i = 0; i < kReports; i++) {
      const uint16_t id = static_cast<uint16_t>(1 + (i % 4));
      agg.onReport(id, rep(1, 700, static_cast<uint16_t>(id * 10)), static_cast<uint32_t>(i));
      fake_now_ms.store(static_cast<uint32_t>(i));
      reported.fetch_add(1, std::memory_order_relaxed);
    }
    done = true;
  });
  std::thread loop([&] {
    TelemetryBatchPayload out{};
    for (;;) {
      const bool finished = done.load();          // read BEFORE draining so a last pass sees everything
      agg.evictSilent(fake_now_ms.load());
      agg.drainFresh(out);
      for (int i = 0; i < out.count; i++) {
        const auto& m = out.member[i];
        if (m.node_id < 1 || m.node_id > 4 || m.telemetry.heading_mrad != m.node_id * 10) malformed = true;
        drained += m.telemetry.step_count;
      }
      if (finished) break;
    }
  });
  wifi.join();
  loop.join();
  CHECK(!malformed);
  CHECK(drained <= reported.load());
  CHECK(drained > 0);
}

int main() {
  run("silent_member_is_not_replayed", test_silent_member_is_not_replayed);
  run("report_forwarded_at_most_once", test_report_forwarded_at_most_once);
  run("only_members_with_new_reports_are_included", test_only_members_with_new_reports_are_included);
  run("unsent_reports_accumulate_steps", test_unsent_reports_accumulate_steps);
  run("zero_step_reports_keep_zero_stride", test_zero_step_reports_keep_zero_stride);
  run("report_after_drain_does_not_inherit_old_steps", test_report_after_drain_does_not_inherit_old_steps);
  run("steps_saturate_at_255", test_steps_saturate_at_255);
  run("silent_member_evicted_after_timeout", test_silent_member_evicted_after_timeout);
  run("eviction_is_millis_rollover_safe", test_eviction_is_millis_rollover_safe);
  run("eviction_keeps_live_members_and_pending", test_eviction_keeps_live_members_and_their_pending_reports);
  run("roster_capacity_and_slot_reclaim", test_roster_capacity_and_slot_reclaim);
  run("full_drain_fits_batch_payload", test_full_drain_fits_batch_payload);
  run("concurrent_report_and_drain", test_concurrent_report_and_drain);
  std::printf("\n%s (%d failed checks)\n", g_fail ? "FAILED" : "all passed", g_fail);
  return g_fail ? 1 : 0;
}
