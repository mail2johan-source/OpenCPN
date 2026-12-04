/**************************************************************************
 *   Farled ECS – larmhantering                                           *
 *   Copyright (C) 2026 Farled-projektet, GPL v2 or later                 *
 **************************************************************************/

#include "farled_alarms.h"

#include <algorithm>

namespace farled {

namespace {

// Numbers and levels follow the workstation alarm table. Names are Swedish.
const AlarmDef kDefs[] = {
    {alarm_no::kPosTimeout, 1, 1, AckAction::kKeepLowered, true,
     "Position saknas"},
    {alarm_no::kHdgTimeout, 1, 7, AckAction::kKeepLowered, true,
     "Kursgivare saknas"},
    {alarm_no::kDangerousTarget, 1, 7, AckAction::kKeepLowered, true,
     "Farligt mål"},
    {alarm_no::kLostTarget, 1, 1, AckAction::kCancel, true, "Förlorat mål"},
    {alarm_no::kWheelOver, 2, 2, AckAction::kUntilClear, true, "Girpunkt"},
    {alarm_no::kNoRoute, 2, 8, AckAction::kKeepLowered, false, "Ingen rutt"},
    {alarm_no::kXteLimit, 2, 8, AckAction::kKeepLowered, true,
     "Utanför XTE-gräns"},
    {alarm_no::kCourseLimit, 2, 8, AckAction::kKeepLowered, true,
     "Kursavvikelse"},
    {alarm_no::kAisTimeout, 4, 10, AckAction::kKeepLowered, true, "AIS tyst"},
};

std::string MakeKey(int number, const std::string& instance) {
  return std::to_string(number) + "/" + instance;
}

bool Before(const Alarm* a, const Alarm* b) {
  if (a->Level() != b->Level()) return a->Level() < b->Level();
  return a->raised > b->raised;
}

}  // namespace

const AlarmDef* FindAlarmDef(int number) {
  for (const auto& d : kDefs)
    if (d.number == number) return &d;
  return nullptr;
}

Alarm* AlarmList::Find(const std::string& key) {
  for (auto& a : m_alarms)
    if (a.key == key) return &a;
  return nullptr;
}

void AlarmList::Set(int number, bool condition, const std::string& instance,
                    const std::string& detail, time_t now) {
  const AlarmDef* def = FindAlarmDef(number);
  if (!def) return;
  if (now == 0) now = time(nullptr);
  std::string key = MakeKey(number, instance);
  Alarm* a = Find(key);

  if (condition) {
    if (!a) {
      Alarm n;
      n.def = def;
      n.key = key;
      n.detail = detail;
      n.raised = now;
      m_alarms.push_back(n);
      m_generation++;
    } else if (!a->condition) {
      // Condition came back: raise again.
      a->condition = true;
      a->acked = false;
      a->raised = now;
      a->detail = detail;
      m_generation++;
    } else if (a->detail != detail) {
      a->detail = detail;
      m_generation++;
    }
  } else if (a && a->condition) {
    a->condition = false;
    m_generation++;
  }
  Purge();
}

void AlarmList::ClearMissing(int number, const std::vector<std::string>& keep) {
  std::string prefix = std::to_string(number) + "/";
  for (auto& a : m_alarms) {
    if (a.key.compare(0, prefix.size(), prefix) != 0) continue;
    std::string inst = a.key.substr(prefix.size());
    if (a.condition &&
        std::find(keep.begin(), keep.end(), inst) == keep.end()) {
      a.condition = false;
      m_generation++;
    }
  }
  Purge();
}

void AlarmList::Purge() {
  // Drop alarms that are both acknowledged and finished, and acknowledged
  // alarms of the cancel-on-ack kind.
  auto gone = [](const Alarm& a) {
    if (!a.acked) return false;
    if (a.def->on_ack == AckAction::kCancel) return true;
    return !a.condition;
  };
  size_t before = m_alarms.size();
  m_alarms.erase(std::remove_if(m_alarms.begin(), m_alarms.end(), gone),
                 m_alarms.end());
  if (m_alarms.size() != before) m_generation++;
}

bool AlarmList::AckTop() {
  for (const Alarm* top : BarAlarms()) {
    if (top->acked) continue;
    Alarm* a = Find(top->key);
    a->acked = true;
    m_generation++;
    Purge();
    return true;
  }
  return false;
}

void AlarmList::AckAll() {
  bool any = false;
  for (auto& a : m_alarms) {
    if (!a.acked) {
      a.acked = true;
      any = true;
    }
  }
  if (any) m_generation++;
  Purge();
}

std::vector<const Alarm*> AlarmList::BarAlarms() const {
  std::vector<const Alarm*> v;
  for (const auto& a : m_alarms)
    if (a.InBar()) v.push_back(&a);
  std::sort(v.begin(), v.end(), [](const Alarm* a, const Alarm* b) {
    if (a->acked != b->acked) return !a->acked;  // unacked first
    return Before(a, b);
  });
  return v;
}

std::vector<const Alarm*> AlarmList::AllAlarms() const {
  std::vector<const Alarm*> v;
  for (const auto& a : m_alarms) v.push_back(&a);
  std::sort(v.begin(), v.end(), Before);
  return v;
}

bool AlarmList::AnySounding() const {
  for (const auto& a : m_alarms)
    if (a.Sounding()) return true;
  return false;
}

}  // namespace farled
