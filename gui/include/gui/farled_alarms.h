/**************************************************************************
 *   Farled ECS – larmhantering                                           *
 *   Copyright (C) 2026 Farled-projektet, GPL v2 or later                 *
 **************************************************************************/

/**
 * \file
 * Alarm list with numbered alarms, priority levels and acknowledge, modelled
 * on the alarm handling of a bridge workstation:
 *
 *  - A raised alarm is shown in the alarm bar and sounds until acknowledged.
 *  - Acknowledging removes it from the alarm bar. Depending on its kind the
 *    alarm is then either cancelled, or kept in the alarm list at a lower
 *    level until the condition is gone.
 *  - An alarm whose condition goes away before it is acknowledged stays in
 *    the alarm bar, marked as rectified, until it is acknowledged.
 *  - An "indication" is shown the same way but never sounds.
 *
 * The class holds no GUI code so that it can be unit tested.
 */

#ifndef FARLED_ALARMS_H_
#define FARLED_ALARMS_H_

#include <ctime>
#include <string>
#include <vector>

namespace farled {

/** What happens when an alarm is acknowledged. */
enum class AckAction {
  kCancel,       ///< Removed from the list at once.
  kKeepLowered,  ///< Kept in the list at ack_level until the condition ends.
  kUntilClear    ///< Kept in the bar until the condition ends (e.g. WOP).
};

struct AlarmDef {
  int number;     ///< Alarm number, e.g. 1100.
  int level;      ///< Priority level 1..10, 1 is highest.
  int ack_level;  ///< Level after acknowledge (kKeepLowered).
  AckAction on_ack;
  bool audible;      ///< false = indication (no buzzer).
  const char* name;  ///< Short Swedish name.
};

struct Alarm {
  const AlarmDef* def = nullptr;
  std::string key;        ///< number + instance (e.g. MMSI).
  std::string detail;     ///< Free text, e.g. a ship name.
  time_t raised = 0;      ///< When the condition began.
  bool condition = true;  ///< Condition currently present.
  bool acked = false;

  int Level() const { return acked ? def->ack_level : def->level; }
  /** Shown in the alarm bar: not yet acknowledged, or held until clear. */
  bool InBar() const { return !acked || def->on_ack == AckAction::kUntilClear; }
  bool Sounding() const { return def->audible && !acked; }
};

/** Built in alarm definitions. */
namespace alarm_no {
constexpr int kPosTimeout = 1051;
constexpr int kHdgTimeout = 1071;
constexpr int kDangerousTarget = 1100;
constexpr int kLostTarget = 1110;
constexpr int kWheelOver = 2010;
constexpr int kNoRoute = 2030;
constexpr int kXteLimit = 2040;
constexpr int kCourseLimit = 2060;
constexpr int kAisTimeout = 4010;
}  // namespace alarm_no

const AlarmDef* FindAlarmDef(int number);

class AlarmList {
public:
  /**
   * Report the state of a condition. Raises the alarm on a rising edge,
   * marks it rectified on a falling edge. Call every cycle.
   */
  void Set(int number, bool condition, const std::string& instance = "",
           const std::string& detail = "", time_t now = 0);

  /** Mark all instances of a number whose instance is not in keep as clear. */
  void ClearMissing(int number, const std::vector<std::string>& keep);

  /** Acknowledge the alarm shown first in the bar. @return true if any. */
  bool AckTop();
  /** Acknowledge all alarms in the bar. */
  void AckAll();

  /** Alarms for the alarm bar, highest priority first, then newest. */
  std::vector<const Alarm*> BarAlarms() const;
  /** All alarms in the list, highest priority first, then newest. */
  std::vector<const Alarm*> AllAlarms() const;

  bool AnySounding() const;
  /** Changes every time the list changes; lets the GUI skip repaints. */
  unsigned Generation() const { return m_generation; }

private:
  void Purge();
  Alarm* Find(const std::string& key);
  std::vector<Alarm> m_alarms;
  unsigned m_generation = 0;
};

}  // namespace farled

#endif  // FARLED_ALARMS_H_
