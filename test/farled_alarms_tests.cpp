// Unit tests for the Farled alarm list.

#include <gtest/gtest.h>

#include "farled_alarms.h"

using namespace farled;

TEST(FarledAlarms, RaiseShowsInBarAndSounds) {
  AlarmList l;
  l.Set(alarm_no::kXteLimit, true, "", "60 m", 100);
  auto bar = l.BarAlarms();
  ASSERT_EQ(bar.size(), 1u);
  EXPECT_EQ(bar[0]->def->number, 2040);
  EXPECT_EQ(bar[0]->Level(), 2);
  EXPECT_TRUE(l.AnySounding());
}

TEST(FarledAlarms, AckKeepsLoweredUntilClear) {
  AlarmList l;
  l.Set(alarm_no::kXteLimit, true, "", "", 100);
  EXPECT_TRUE(l.AckTop());
  EXPECT_TRUE(l.BarAlarms().empty());
  EXPECT_FALSE(l.AnySounding());
  auto all = l.AllAlarms();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0]->Level(), 8);  // 2040 goes to level 8 when acknowledged
  l.Set(alarm_no::kXteLimit, false, "", "", 110);
  EXPECT_TRUE(l.AllAlarms().empty());
}

TEST(FarledAlarms, RectifiedStaysUntilAck) {
  AlarmList l;
  l.Set(alarm_no::kDangerousTarget, true, "265000001", "SHIP", 100);
  l.Set(alarm_no::kDangerousTarget, false, "265000001", "", 105);
  auto bar = l.BarAlarms();
  ASSERT_EQ(bar.size(), 1u);
  EXPECT_FALSE(bar[0]->condition);
  l.AckTop();
  EXPECT_TRUE(l.AllAlarms().empty());
}

TEST(FarledAlarms, CancelOnAck) {
  AlarmList l;
  l.Set(alarm_no::kLostTarget, true, "1", "A", 100);
  l.AckTop();
  EXPECT_TRUE(l.AllAlarms().empty());
}

TEST(FarledAlarms, PriorityOrder) {
  AlarmList l;
  l.Set(alarm_no::kAisTimeout, true, "", "", 100);       // level 4
  l.Set(alarm_no::kDangerousTarget, true, "7", "", 90);  // level 1
  l.Set(alarm_no::kXteLimit, true, "", "", 120);         // level 2
  auto bar = l.BarAlarms();
  ASSERT_EQ(bar.size(), 3u);
  EXPECT_EQ(bar[0]->def->number, 1100);
  EXPECT_EQ(bar[1]->def->number, 2040);
  EXPECT_EQ(bar[2]->def->number, 4010);
}

TEST(FarledAlarms, WheelOverStaysInBarAfterAckButSilent) {
  AlarmList l;
  l.Set(alarm_no::kWheelOver, true, "wp1", "", 100);
  l.AckTop();
  EXPECT_EQ(l.BarAlarms().size(), 1u);
  EXPECT_FALSE(l.AnySounding());
  l.ClearMissing(alarm_no::kWheelOver, {});
  EXPECT_TRUE(l.BarAlarms().empty());
}

TEST(FarledAlarms, ClearMissingKeepsListed) {
  AlarmList l;
  l.Set(alarm_no::kDangerousTarget, true, "1", "", 100);
  l.Set(alarm_no::kDangerousTarget, true, "2", "", 100);
  l.ClearMissing(alarm_no::kDangerousTarget, {"2"});
  int active = 0;
  for (auto* a : l.AllAlarms()) active += a->condition ? 1 : 0;
  EXPECT_EQ(active, 1);
}

TEST(FarledAlarms, ReturningConditionRaisesAgain) {
  AlarmList l;
  l.Set(alarm_no::kHdgTimeout, true, "", "", 100);
  l.AckTop();
  EXPECT_FALSE(l.AnySounding());
  l.Set(alarm_no::kHdgTimeout, false, "", "", 110);
  l.Set(alarm_no::kHdgTimeout, true, "", "", 120);
  EXPECT_TRUE(l.AnySounding());
}
