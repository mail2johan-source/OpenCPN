/**************************************************************************
 *   Farled ECS – arbetsplatsgränssnitt                                   *
 *                                                                         *
 *   Copyright (C) 2026 Farled-projektet                                  *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 **************************************************************************/

/**
 * \file
 * Farled panes: top status bar, right function table pane, bottom alarm bar.
 * All three are owner drawn so that day, dusk and night palettes apply to
 * every pixel, as on a bridge workstation.
 */

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include <wx/wxprec.h>
#ifndef WX_PRECOMP
#include <wx/wx.h>
#endif
#include <wx/aui/aui.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>

#include "gl_headers.h"  // Must be before anything using GL

#include "model/ais_decoder.h"
#include "model/ais_state_vars.h"
#include "model/ais_target_data.h"
#include "model/comm_vars.h"
#include "model/config_vars.h"
#include "model/georef.h"
#include "model/gui_vars.h"
#include "model/own_ship.h"
#include "model/route.h"
#include "model/route_point.h"
#include "model/routeman.h"

#include "o_sound/o_sound.h"

#include "chcanv.h"
#include "concanv.h"
#include "farled.h"
#include "farled_alarms.h"
#include "navutil.h"
#include "ocpn_frame.h"
#include "config.h"

#define S(s) wxString::FromUTF8(s)

extern wxAuiManager* g_pauimgr;

namespace farled {

constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

namespace {

struct Palette {
  wxColour bg;       ///< Window background.
  wxColour cell;     ///< Cell / button face.
  wxColour cell_on;  ///< Active button face.
  wxColour text;
  wxColour dim;
  wxColour accent;
  wxColour line;
  wxColour alarm;
  wxColour alarm_text;
  wxColour warn;
  wxColour ok;
};

Palette MakePalette(ColorScheme cs) {
  Palette p;
  switch (cs) {
    case GLOBAL_COLOR_SCHEME_NIGHT:
      p.bg = wxColour(6, 6, 6);
      p.cell = wxColour(18, 16, 14);
      p.cell_on = wxColour(48, 34, 16);
      p.text = wxColour(150, 118, 64);
      p.dim = wxColour(92, 74, 44);
      p.accent = wxColour(170, 120, 50);
      p.line = wxColour(40, 34, 26);
      p.alarm = wxColour(120, 20, 14);
      p.alarm_text = wxColour(220, 170, 120);
      p.warn = wxColour(140, 100, 20);
      p.ok = wxColour(60, 100, 40);
      break;
    case GLOBAL_COLOR_SCHEME_DUSK:
    case GLOBAL_COLOR_SCHEME_NIGHT_HICON:
      p.bg = wxColour(22, 26, 32);
      p.cell = wxColour(34, 40, 49);
      p.cell_on = wxColour(30, 74, 110);
      p.text = wxColour(206, 214, 222);
      p.dim = wxColour(128, 140, 152);
      p.accent = wxColour(96, 176, 236);
      p.line = wxColour(56, 64, 74);
      p.alarm = wxColour(178, 34, 34);
      p.alarm_text = wxColour(255, 236, 236);
      p.warn = wxColour(214, 150, 30);
      p.ok = wxColour(70, 170, 90);
      break;
    default:  // Day
      p.bg = wxColour(226, 230, 235);
      p.cell = wxColour(250, 251, 252);
      p.cell_on = wxColour(0, 92, 158);
      p.text = wxColour(18, 26, 34);
      p.dim = wxColour(96, 106, 118);
      p.accent = wxColour(0, 92, 158);
      p.line = wxColour(190, 196, 204);
      p.alarm = wxColour(204, 20, 20);
      p.alarm_text = wxColour(255, 255, 255);
      p.warn = wxColour(224, 140, 0);
      p.ok = wxColour(18, 140, 64);
      break;
  }
  return p;
}

enum class Page { kNav, kSensor, kAis, kAlarm };

struct View {
  bool valid = false;
  double lat = 0, lon = 0, scale_ppm = 0;
  bool follow = true;
};

struct Settings {
  double xte_limit_m = 50;      ///< 0 = off.
  double course_limit_deg = 0;  ///< 0 = off.
  double wheel_over_s = 30;     ///< Time before the turn for the WOP alarm.
  double lost_range_nm = 3;     ///< Lost target alarm only inside this.
  int ais_timeout_s = 180;
  int pos_grace_s = 60;  ///< No "position missing" alarm at start.
};

Palette g_pal = MakePalette(GLOBAL_COLOR_SCHEME_DAY);
ColorScheme g_cs = GLOBAL_COLOR_SCHEME_DAY;
AlarmList g_alarms;
Settings g_set;
View g_views[4];
int g_cur_view = -1;
Page g_page = Page::kNav;
bool g_pane_shown = true;
bool g_std_ruler = false;
bool g_flash = false;
time_t g_start = 0;
wxFrame* g_frame = nullptr;

class TopBar;
class FunctionPane;
class AlarmBar;
TopBar* g_top = nullptr;
FunctionPane* g_pane = nullptr;
AlarmBar* g_bar = nullptr;

std::unique_ptr<o_sound::Sound> g_sound;
std::atomic<bool> g_sound_busy(false);

const double kRanges[] = {0.05, 0.1, 0.25, 0.5, 0.75, 1,  1.5,
                          3,    6,   12,   24,  48,   96, 192};
const double kVectors[] = {0, 0.25, 0.5, 1,  2,  3,  4, 5,
                           6, 8,    10,  12, 15, 20, 30};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

ChartCanvas* Canvas() {
  if (!gFrame) return nullptr;
  ChartCanvas* cc = gFrame->GetFocusCanvas();
  if (!cc) cc = gFrame->GetPrimaryCanvas();
  return cc;
}

bool Valid(double v) { return !std::isnan(v); }

double NormDiff(double a, double b) {
  double d = fmod(a - b + 540.0, 360.0) - 180.0;
  return d;
}

wxString FmtLat(double lat) {
  char h = lat >= 0 ? 'N' : 'S';
  lat = fabs(lat);
  int d = (int)lat;
  double m = (lat - d) * 60.0;
  return wxString::Format(S("%02d°%06.3f'%c"), d, m, h);
}

wxString FmtLon(double lon) {
  char h = lon >= 0 ? 'E' : 'W';
  lon = fabs(lon);
  int d = (int)lon;
  double m = (lon - d) * 60.0;
  return wxString::Format(S("%03d°%06.3f'%c"), d, m, h);
}

/** Distance: metres below 0.5 NM, else NM. */
wxString FmtDist(double nm) {
  if (!Valid(nm)) return "---";
  if (nm < 0.5) return wxString::Format("%.0f m", nm * 1852.0);
  if (nm < 10) return wxString::Format("%.2f NM", nm);
  return wxString::Format("%.1f NM", nm);
}

wxString FmtRange(double nm) {
  if (nm < 1) return wxString::Format("%.2f NM", nm);
  if (nm < 10) return wxString::Format("%.1f NM", nm);
  return wxString::Format("%.0f NM", nm);
}

wxString FmtDuration(double hours) {
  if (!Valid(hours) || hours < 0 || hours > 999) return "--";
  long s = lround(hours * 3600.0);
  if (s < 600) return wxString::Format("%ld min %02ld s", s / 60, s % 60);
  if (s < 3600) return wxString::Format("%ld min", (s + 30) / 60);
  return wxString::Format("%ld h %02ld min", s / 3600, (s % 3600) / 60);
}

wxString FmtVector(double minutes) {
  if (minutes <= 0) return "0 s";
  if (minutes < 1) return wxString::Format("%.0f s", minutes * 60);
  return wxString::Format("%.0f min", minutes);
}

wxFont Font(int pt, bool bold = false) {
  wxFontInfo fi(pt);
  fi.Family(wxFONTFAMILY_SWISS);
  if (bold) fi.Bold();
  return wxFont(fi);
}

/** Font size in points scaled to the window's DPI setting. */
int Pt(wxWindow* w, double pt) {
  (void)w;
  return std::max(6, (int)lround(pt));
}

/**
 * The clock OpenCPN stamps AIS reports with (PositionReportTicks): local time
 * shifted by MakeGMT(). Ages of AIS reports must be taken against it.
 */
time_t AisNow() {
  wxDateTime now = wxDateTime::Now();
  now.MakeGMT();
  return now.GetTicks();
}

bool MobActive() {
  if (!g_pRouteMan) return false;
  RoutePoint* p = g_pRouteMan->GetpActivePoint();
  return p && p->GetIconName() == "mob";
}

wxString ActiveRouteName() {
  if (!g_pRouteMan) return wxEmptyString;
  Route* r = g_pRouteMan->GetpActiveRoute();
  if (!r) return wxEmptyString;
  wxString n = r->GetName();
  if (n.IsEmpty()) n = S("(namnlös)");
  return n;
}

/** Ship offset from the active leg in metres; positive = starboard side. */
bool LegGeometry(double* xte_m, double* leg_course, double* next_course,
                 RoutePoint** next_point) {
  if (!g_pRouteMan || !g_pRouteMan->GetpActiveRoute()) return false;
  RoutePoint* to = g_pRouteMan->GetpActivePoint();
  RoutePoint* from = g_pRouteMan->GetpActiveRouteSegmentBeginPoint();
  if (!to) return false;
  double brg_leg, dist_leg;
  if (from && from != to) {
    DistanceBearingMercator(to->m_lat, to->m_lon, from->m_lat, from->m_lon,
                            &brg_leg, &dist_leg);
    double brg_ship, dist_ship;
    DistanceBearingMercator(gLat, gLon, from->m_lat, from->m_lon, &brg_ship,
                            &dist_ship);
    *xte_m = dist_ship * 1852.0 * sin(NormDiff(brg_ship, brg_leg) * kPi / 180);
  } else {
    DistanceBearingMercator(to->m_lat, to->m_lon, gLat, gLon, &brg_leg,
                            &dist_leg);
    *xte_m = 0;
  }
  *leg_course = brg_leg;
  *next_course = NAN;
  *next_point = nullptr;
  Route* r = g_pRouteMan->GetpActiveRoute();
  int idx = r->GetIndexOf(to);                                  // 0 based
  RoutePoint* nxt = idx >= 0 ? r->GetPoint(idx + 2) : nullptr;  // 1 based
  if (nxt) {
    double b, d;
    DistanceBearingMercator(nxt->m_lat, nxt->m_lon, to->m_lat, to->m_lon, &b,
                            &d);
    *next_course = b;
    *next_point = nxt;
  }
  return true;
}

double RemainingRouteNm() {
  if (!g_pRouteMan || !g_pRouteMan->GetpActiveRoute()) return NAN;
  Route* r = g_pRouteMan->GetpActiveRoute();
  RoutePoint* to = g_pRouteMan->GetpActivePoint();
  double total = g_pRouteMan->GetCurrentRngToActivePoint();
  int idx = r->GetIndexOf(to);
  if (idx < 0) return total;
  for (int i = idx + 1; i < r->GetnPoints(); i++) {
    RoutePoint* a = r->GetPoint(i);
    RoutePoint* b = r->GetPoint(i + 1);
    if (!a || !b) break;
    double brg, d;
    DistanceBearingMercator(b->m_lat, b->m_lon, a->m_lat, a->m_lon, &brg, &d);
    total += d;
  }
  return total;
}

void SaveSettings() {
  if (!pConfig) return;
  pConfig->SetPath("/Settings/Farled");
  for (int i = 0; i < 4; i++) {
    const View& v = g_views[i];
    wxString key = wxString::Format("View%d", i + 1);
    if (!v.valid) {
      pConfig->Write(key, wxString());
      continue;
    }
    pConfig->Write(key, wxString::Format("%.7f;%.7f;%.9g;%d", v.lat, v.lon,
                                         v.scale_ppm, v.follow ? 1 : 0));
  }
  pConfig->Write("PaneShown", g_pane_shown);
  pConfig->Write("Page", (int)g_page);
  pConfig->Write("XteLimitMeters", g_set.xte_limit_m);
  pConfig->Write("CourseLimitDegrees", g_set.course_limit_deg);
  pConfig->Write("WheelOverSeconds", g_set.wheel_over_s);
  pConfig->Write("LostTargetRangeNM", g_set.lost_range_nm);
  pConfig->Write("AisTimeoutSeconds", g_set.ais_timeout_s);
  pConfig->Flush();
}

void LoadSettings() {
  if (!pConfig) return;
  pConfig->SetPath("/Settings/Farled");
  for (int i = 0; i < 4; i++) {
    wxString s;
    pConfig->Read(wxString::Format("View%d", i + 1), &s, wxString());
    wxArrayString a = wxSplit(s, ';');
    View v;
    if (a.size() == 4 && a[0].ToCDouble(&v.lat) && a[1].ToCDouble(&v.lon) &&
        a[2].ToCDouble(&v.scale_ppm)) {
      v.follow = a[3] == "1";
      v.valid = v.scale_ppm > 0;
    }
    g_views[i] = v;
  }
  pConfig->Read("PaneShown", &g_pane_shown, true);
  int page = 0;
  pConfig->Read("Page", &page, 0);
  if (page >= 0 && page <= 3) g_page = (Page)page;
  pConfig->Read("XteLimitMeters", &g_set.xte_limit_m, 50.0);
  pConfig->Read("CourseLimitDegrees", &g_set.course_limit_deg, 0.0);
  pConfig->Read("WheelOverSeconds", &g_set.wheel_over_s, 30.0);
  pConfig->Read("LostTargetRangeNM", &g_set.lost_range_nm, 3.0);
  pConfig->Read("AisTimeoutSeconds", &g_set.ais_timeout_s, 180);
}

void StoreView(int i) {
  ChartCanvas* cc = Canvas();
  if (!cc || i < 0 || i > 3) return;
  View& v = g_views[i];
  v.lat = cc->GetVP().clat;
  v.lon = cc->GetVP().clon;
  v.scale_ppm = cc->GetVPScale();
  v.follow = cc->GetbFollow();
  v.valid = true;
  g_cur_view = i;
  SaveSettings();
}

void RecallView(int i) {
  ChartCanvas* cc = Canvas();
  if (!cc || i < 0 || i > 3) return;
  if (!g_views[i].valid) {
    StoreView(i);  // An empty view takes the present picture.
    return;
  }
  const View& v = g_views[i];
  if (v.follow) {
    cc->SetVPScale(v.scale_ppm);
    cc->SetbFollow();
  } else {
    gFrame->JumpToPosition(cc, v.lat, v.lon, v.scale_ppm);
  }
  g_cur_view = i;
}

void StepRange(int dir) {
  ChartCanvas* cc = Canvas();
  if (!cc) return;
  double nm = cc->GetCanvasRangeMeters() / 1852.0;
  int n = sizeof(kRanges) / sizeof(kRanges[0]);
  double target = nm;
  if (dir > 0) {
    for (int i = 0; i < n; i++)
      if (kRanges[i] > nm * 1.01) {
        target = kRanges[i];
        break;
      }
  } else {
    for (int i = n - 1; i >= 0; i--)
      if (kRanges[i] < nm * 0.99) {
        target = kRanges[i];
        break;
      }
  }
  cc->SetCanvasRangeMeters(target * 1852.0);
}

void StepVector(int dir) {
  int n = sizeof(kVectors) / sizeof(kVectors[0]);
  double cur = g_ownship_predictor_minutes;
  double target = cur;
  if (dir > 0) {
    for (int i = 0; i < n; i++)
      if (kVectors[i] > cur + 1e-6) {
        target = kVectors[i];
        break;
      }
  } else {
    for (int i = n - 1; i >= 0; i--)
      if (kVectors[i] < cur - 1e-6) {
        target = kVectors[i];
        break;
      }
  }
  g_ownship_predictor_minutes = target;
  g_ShowCOG_Mins = target;
  if (ChartCanvas* cc = Canvas()) cc->Refresh(false);
}

void CycleUpMode() {
  ChartCanvas* cc = Canvas();
  if (!cc) return;
  cc->SetUpMode((cc->GetUpMode() + 1) % 3);
}

void CycleViewClass() {
  ChartCanvas* cc = Canvas();
  if (!cc) return;
  int cat = cc->GetENCDisplayCategory();
  enum _DisCat next = STANDARD;
  if (cat == DISPLAYBASE)
    next = STANDARD;
  else if (cat == STANDARD)
    next = OTHER;
  else
    next = DISPLAYBASE;
  gFrame->SetENCDisplayCategory(cc, next);
}

void ToggleMob() {
  if (MobActive()) {
    int r = wxMessageBox(S("Avsluta MOB?"), ProductName(),
                         wxYES_NO | wxICON_QUESTION, g_frame);
    if (r == wxYES && g_pRouteMan) g_pRouteMan->DeactivateRoute();
  } else {
    gFrame->ActivateMOB();
  }
}

void ShowPane(bool show);
void SetPage(Page p);
void RefreshAll();

// ---------------------------------------------------------------------------
// Owner drawn cell bar
// ---------------------------------------------------------------------------

/** A clickable owner drawn area. */
struct Cell {
  int id;
  wxRect rect;
};

void DrawCell(wxDC& dc, const wxRect& r, const wxString& caption,
              const wxString& value, bool on, const wxFont& fcap,
              const wxFont& fval, const wxColour* face = nullptr) {
  dc.SetPen(wxPen(g_pal.line));
  dc.SetBrush(wxBrush(face ? *face : (on ? g_pal.cell_on : g_pal.cell)));
  dc.DrawRoundedRectangle(r, 3);
  wxColour fg = on ? (g_cs == GLOBAL_COLOR_SCHEME_DAY ||
                              g_cs == GLOBAL_COLOR_SCHEME_DAY_HICON
                          ? *wxWHITE
                          : g_pal.text)
                   : g_pal.text;
  if (face) fg = g_pal.alarm_text;
  if (caption.IsEmpty()) {
    dc.SetFont(fval);
    dc.SetTextForeground(fg);
    wxSize ts = dc.GetTextExtent(value);
    dc.DrawText(value, r.x + (r.width - ts.x) / 2, r.y + (r.height - ts.y) / 2);
    return;
  }
  dc.SetFont(fcap);
  dc.SetTextForeground(on ? fg : g_pal.dim);
  wxSize cs = dc.GetTextExtent(caption);
  dc.DrawText(caption, r.x + 6, r.y + 3);
  dc.SetFont(fval);
  dc.SetTextForeground(fg);
  wxSize vs = dc.GetTextExtent(value);
  int y = r.y + 3 + cs.y + (r.height - 6 - cs.y - vs.y) / 2;
  dc.DrawText(value, r.x + (r.width - vs.x) / 2, y);
}

void DrawArrowButton(wxDC& dc, const wxRect& r, bool up) {
  dc.SetPen(wxPen(g_pal.line));
  dc.SetBrush(wxBrush(g_pal.cell));
  dc.DrawRoundedRectangle(r, 3);
  int cx = r.x + r.width / 2, cy = r.y + r.height / 2;
  int s = std::max(3, std::min(r.width, r.height) / 4);
  wxPoint pts[3];
  if (up) {
    pts[0] = wxPoint(cx - s, cy + s / 2);
    pts[1] = wxPoint(cx + s, cy + s / 2);
    pts[2] = wxPoint(cx, cy - s / 2 - 1);
  } else {
    pts[0] = wxPoint(cx - s, cy - s / 2);
    pts[1] = wxPoint(cx + s, cy - s / 2);
    pts[2] = wxPoint(cx, cy + s / 2 + 1);
  }
  dc.SetPen(*wxTRANSPARENT_PEN);
  dc.SetBrush(wxBrush(g_pal.text));
  dc.DrawPolygon(3, pts);
}

// ---------------------------------------------------------------------------
// Top bar
// ---------------------------------------------------------------------------

enum TopId {
  kView1 = 1,
  kView2,
  kView3,
  kView4,
  kRange,
  kRangeUp,
  kRangeDn,
  kVec,
  kVecUp,
  kVecDn,
  kCursor,
  kNavFree,
  kDayNight,
  kUpMode,
  kViewClass,
  kTabNav,
  kTabSens,
  kTabAis,
  kTabAlarm,
  kMob
};

class TopBar : public wxWindow {
public:
  explicit TopBar(wxWindow* parent)
      : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                 wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE),
        m_timer(this) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &TopBar::OnPaint, this);
    Bind(wxEVT_LEFT_DOWN, &TopBar::OnLeft, this);
    Bind(wxEVT_RIGHT_DOWN, &TopBar::OnRight, this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Poll(); });
    m_timer.Start(200);
  }

  int BarHeight() const { return FromDIP(44); }

private:
  wxString Signature() {
    ChartCanvas* cc = Canvas();
    if (!cc) return wxEmptyString;
    double lat, lon;
    cc->GetCursorLatLon(&lat, &lon);
    return wxString::Format(
        "%.5f %.5f %.1f %d %d %d %d %.2f %d %d %d %.4f %.4f", lat, lon,
        cc->GetCanvasRangeMeters(), cc->GetbFollow(), cc->GetUpMode(),
        cc->GetENCDisplayCategory(), (int)g_cs, g_ownship_predictor_minutes,
        g_cur_view, (int)g_page, MobActive(), gLat, gLon);
  }

  void Poll() {
    wxString s = Signature();
    if (s != m_sig) {
      m_sig = s;
      Refresh(false);
    }
  }

  void Layout(const wxSize& sz) {
    m_cells.clear();
    int h = sz.y - FromDIP(8);
    int y = FromDIP(4);
    int x = FromDIP(6);
    int gap = FromDIP(4);
    int bigGap = FromDIP(12);
    auto add = [&](int id, int w) {
      m_cells.push_back({id, wxRect(x, y, w, h)});
      x += w + gap;
    };
    auto addArrows = [&](int up, int dn) {
      int w = FromDIP(20);
      int hh = (h - FromDIP(2)) / 2;
      m_cells.push_back({up, wxRect(x, y, w, hh)});
      m_cells.push_back({dn, wxRect(x, y + h - hh, w, hh)});
      x += w + gap;
    };
    for (int i = 0; i < 4; i++) add(kView1 + i, FromDIP(30));
    x += bigGap - gap;
    add(kRange, FromDIP(78));
    addArrows(kRangeUp, kRangeDn);
    add(kVec, FromDIP(62));
    addArrows(kVecUp, kVecDn);
    x += bigGap - gap;
    add(kCursor, FromDIP(228));
    x += bigGap - gap;
    add(kNavFree, FromDIP(50));
    add(kDayNight, FromDIP(78));
    add(kUpMode, FromDIP(74));
    add(kViewClass, FromDIP(66));
    // Right aligned group.
    int right = sz.x - FromDIP(6);
    int tw = FromDIP(46);
    int mobw = FromDIP(56);
    int rx = right - mobw;
    m_cells.push_back({kMob, wxRect(rx, y, mobw, h)});
    rx -= bigGap;
    for (int id = kTabAlarm; id >= kTabNav; id--) {
      rx -= tw;
      m_cells.push_back({id, wxRect(rx, y, tw, h)});
      rx -= gap;
    }
    // Drop left cells that would overlap the right group.
    int limit = rx;
    m_cells.erase(std::remove_if(m_cells.begin(), m_cells.end(),
                                 [&](const Cell& c) {
                                   return c.id < kTabNav &&
                                          c.rect.GetRight() > limit;
                                 }),
                  m_cells.end());
  }

  void OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    wxSize sz = GetClientSize();
    dc.SetBackground(wxBrush(g_pal.bg));
    dc.Clear();
    Layout(sz);
    ChartCanvas* cc = Canvas();
    wxFont fcap = Font(Pt(this, 7));
    wxFont fval = Font(Pt(this, 10), true);
    wxFont fbig = Font(Pt(this, 11), true);

    for (const Cell& c : m_cells) {
      const wxRect& r = c.rect;
      switch (c.id) {
        case kView1:
        case kView2:
        case kView3:
        case kView4: {
          static const char* roman[] = {"I", "II", "III", "IV"};
          int i = c.id - kView1;
          wxString lab = roman[i];
          DrawCell(dc, r, wxEmptyString, lab, g_cur_view == i, fcap, fbig);
          if (!g_views[i].valid) {
            dc.SetPen(wxPen(g_pal.dim, 1, wxPENSTYLE_DOT));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRoundedRectangle(wxRect(r).Deflate(2), 2);
          }
          break;
        }
        case kRange:
          DrawCell(dc, r, S("OMRÅDE"),
                   cc ? FmtRange(cc->GetCanvasRangeMeters() / 1852.0) : "",
                   false, fcap, fval);
          break;
        case kVec:
          DrawCell(dc, r, S("VEKTOR T"), FmtVector(g_ownship_predictor_minutes),
                   false, fcap, fval);
          break;
        case kRangeUp:
        case kVecUp:
          DrawArrowButton(dc, r, true);
          break;
        case kRangeDn:
        case kVecDn:
          DrawArrowButton(dc, r, false);
          break;
        case kCursor: {
          wxString cap = g_std_ruler ? S("LINJAL FRÅN FARTYGET") : S("MARKÖR");
          wxString val;
          if (cc) {
            double lat, lon;
            cc->GetCursorLatLon(&lat, &lon);
            if (g_std_ruler && bGPSValid) {
              double brg, dist;
              DistanceBearingMercator(lat, lon, gLat, gLon, &brg, &dist);
              double rec = fmod(brg + 180.0, 360.0);
              wxString ttg = Valid(gSog) && gSog > 0.2
                                 ? FmtDuration(dist / gSog)
                                 : wxString("--");
              val = wxString::Format(S("%05.1f° (%05.1f°)  %s  %s"), brg, rec,
                                     FmtDist(dist), ttg);
            } else {
              val = FmtLat(lat) + "  " + FmtLon(lon);
            }
          }
          DrawCell(dc, r, cap, val, g_std_ruler, fcap, fval);
          break;
        }
        case kNavFree: {
          bool nav = cc && cc->GetbFollow();
          DrawCell(dc, r, wxEmptyString, nav ? S("NAV") : S("FRI"), nav, fcap,
                   fbig);
          break;
        }
        case kDayNight: {
          wxString s = S("DAG");
          if (g_cs == GLOBAL_COLOR_SCHEME_DUSK ||
              g_cs == GLOBAL_COLOR_SCHEME_NIGHT_HICON)
            s = S("SKYMNING");
          else if (g_cs == GLOBAL_COLOR_SCHEME_NIGHT)
            s = S("NATT");
          DrawCell(dc, r, S("BELYSNING"), s, false, fcap, fval);
          break;
        }
        case kUpMode: {
          wxString s = S("N UPP");
          if (cc && cc->GetUpMode() == COURSE_UP_MODE) s = S("KURS UPP");
          if (cc && cc->GetUpMode() == HEAD_UP_MODE) s = S("STÄV UPP");
          DrawCell(dc, r, S("ORIENTERING"), s, false, fcap, fval);
          break;
        }
        case kViewClass: {
          wxString s = S("STD");
          if (cc && cc->GetENCDisplayCategory() == DISPLAYBASE) s = S("BAS");
          if (cc && cc->GetENCDisplayCategory() == OTHER) s = S("ALLT");
          if (cc && cc->GetENCDisplayCategory() == MARINERS_STANDARD)
            s = S("STD*");
          DrawCell(dc, r, S("VISNING"), s, false, fcap, fval);
          break;
        }
        case kTabNav:
        case kTabSens:
        case kTabAis:
        case kTabAlarm: {
          static const char* tabs[] = {"NAV", "SENS", "AIS", "LARM"};
          int i = c.id - kTabNav;
          bool on = g_pane_shown && (int)g_page == i;
          const wxColour* face = nullptr;
          if (c.id == kTabAlarm && g_alarms.AnySounding() && g_flash)
            face = &g_pal.alarm;
          DrawCell(dc, r, wxEmptyString, tabs[i], on, fcap, fval, face);
          break;
        }
        case kMob: {
          bool mob = MobActive();
          const wxColour* face = mob ? &g_pal.alarm : nullptr;
          DrawCell(dc, r, wxEmptyString, "MOB", false, fcap, fbig, face);
          if (!mob) {
            dc.SetPen(wxPen(g_pal.alarm, 2));
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRoundedRectangle(wxRect(r).Deflate(1), 3);
          }
          break;
        }
      }
    }
  }

  int HitTest(const wxPoint& p) {
    for (const Cell& c : m_cells)
      if (c.rect.Contains(p)) return c.id;
    return 0;
  }

  void OnLeft(wxMouseEvent& e) {
    int id = HitTest(e.GetPosition());
    ChartCanvas* cc = Canvas();
    switch (id) {
      case kView1:
      case kView2:
      case kView3:
      case kView4:
        if (e.ShiftDown())
          StoreView(id - kView1);
        else
          RecallView(id - kView1);
        break;
      case kRange:
        RangeMenu();
        break;
      case kRangeUp:
        StepRange(+1);
        break;
      case kRangeDn:
        StepRange(-1);
        break;
      case kVecUp:
        StepVector(+1);
        break;
      case kVecDn:
        StepVector(-1);
        break;
      case kCursor:
        g_std_ruler = !g_std_ruler;
        break;
      case kNavFree:
        if (cc) cc->TogglebFollow();
        break;
      case kDayNight:
        gFrame->ToggleColorScheme();
        break;
      case kUpMode:
        CycleUpMode();
        break;
      case kViewClass:
        CycleViewClass();
        break;
      case kTabNav:
      case kTabSens:
      case kTabAis:
      case kTabAlarm: {
        Page p = (Page)(id - kTabNav);
        if (g_pane_shown && g_page == p)
          ShowPane(false);
        else
          SetPage(p);
        break;
      }
      case kMob:
        ToggleMob();
        break;
      default:
        break;
    }
    m_sig.clear();
    Refresh(false);
  }

  void OnRight(wxMouseEvent& e) {
    int id = HitTest(e.GetPosition());
    if (id >= kView1 && id <= kView4) {
      wxMenu m;
      m.Append(1, wxString::Format(S("Spara nuvarande bild som vy %d"),
                                   id - kView1 + 1));
      m.Append(2, S("Töm vyn"));
      int sel = GetPopupMenuSelectionFromUser(m, e.GetPosition());
      if (sel == 1) StoreView(id - kView1);
      if (sel == 2) {
        g_views[id - kView1].valid = false;
        if (g_cur_view == id - kView1) g_cur_view = -1;
        SaveSettings();
      }
      Refresh(false);
    }
  }

  void RangeMenu() {
    wxMenu m;
    int n = sizeof(kRanges) / sizeof(kRanges[0]);
    for (int i = 0; i < n; i++) m.Append(100 + i, FmtRange(kRanges[i]));
    wxPoint p;
    for (const Cell& c : m_cells)
      if (c.id == kRange) p = c.rect.GetBottomLeft();
    int sel = GetPopupMenuSelectionFromUser(m, p);
    if (sel >= 100 && sel < 100 + n) {
      if (ChartCanvas* cc = Canvas())
        cc->SetCanvasRangeMeters(kRanges[sel - 100] * 1852.0);
    }
  }

  std::vector<Cell> m_cells;
  wxTimer m_timer;
  wxString m_sig;
};

// ---------------------------------------------------------------------------
// Function table pane
// ---------------------------------------------------------------------------

class FunctionPane : public wxWindow {
public:
  explicit FunctionPane(wxWindow* parent)
      : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                 wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &FunctionPane::OnPaint, this);
    Bind(wxEVT_LEFT_DOWN, &FunctionPane::OnLeft, this);
    Bind(wxEVT_MOUSEWHEEL, &FunctionPane::OnWheel, this);
  }

  int PaneWidth() const { return FromDIP(300); }

private:
  struct Row {
    int mmsi;
    wxRect rect;
  };

  int Section(wxDC& dc, int y, const wxString& title) {
    int w = GetClientSize().x;
    dc.SetFont(Font(Pt(this, 8), true));
    dc.SetTextForeground(g_pal.accent);
    dc.DrawText(title, FromDIP(10), y);
    wxSize ts = dc.GetTextExtent(title);
    dc.SetPen(wxPen(g_pal.line));
    int ly = y + ts.y / 2;
    dc.DrawLine(FromDIP(16) + ts.x, ly, w - FromDIP(10), ly);
    return y + ts.y + FromDIP(4);
  }

  /** Label left, value right, on one line. */
  int Pair(wxDC& dc, int y, const wxString& label, const wxString& value,
           const wxColour* col = nullptr, int vpt = 11) {
    int w = GetClientSize().x;
    dc.SetFont(Font(Pt(this, 8)));
    dc.SetTextForeground(g_pal.dim);
    wxSize ls = dc.GetTextExtent(label);
    dc.SetFont(Font(Pt(this, vpt), true));
    wxSize vs = dc.GetTextExtent(value);
    int h = std::max(ls.y, vs.y);
    dc.SetFont(Font(Pt(this, 8)));
    dc.DrawText(label, FromDIP(10), y + h - ls.y - 1);
    dc.SetFont(Font(Pt(this, vpt), true));
    dc.SetTextForeground(col ? *col : g_pal.text);
    dc.DrawText(value, w - FromDIP(10) - vs.x, y);
    return y + h + FromDIP(3);
  }

  int Header(wxDC& dc, int y) {
    y = Section(dc, y, S("EGET FARTYG"));
    wxString src = bGPSValid
                       ? (g_bSatValid && g_SatsInView > 0
                              ? wxString::Format("GPS  %d sat", g_SatsInView)
                              : wxString("GPS"))
                       : S("?????");
    const wxColour* scol = bGPSValid ? &g_pal.ok : &g_pal.alarm;
    y = Pair(dc, y, S("Positionskälla"), src, scol, 9);
    wxString lat = bGPSValid || Valid(gLat) ? FmtLat(gLat) : "---";
    wxString lon = bGPSValid || Valid(gLon) ? FmtLon(gLon) : "---";
    dc.SetFont(Font(Pt(this, 15), true));
    dc.SetTextForeground(bGPSValid ? g_pal.text : g_pal.dim);
    int w = GetClientSize().x;
    wxSize s1 = dc.GetTextExtent(lat);
    dc.DrawText(lat, w - FromDIP(10) - s1.x, y);
    y += s1.y;
    wxSize s2 = dc.GetTextExtent(lon);
    dc.DrawText(lon, w - FromDIP(10) - s2.x, y);
    y += s2.y + FromDIP(4);
    dc.SetFont(Font(Pt(this, 7)));
    dc.SetTextForeground(g_pal.dim);
    dc.DrawText("WGS-84", FromDIP(10), y - s2.y - FromDIP(2));

    // Three big boxes: COG, SOG, HDG.
    int bw = (w - FromDIP(20) - 2 * FromDIP(6)) / 3;
    int bh = FromDIP(46);
    struct B {
      wxString cap, val;
    } b[3] = {
        {S("KURS ÖG  T"), Valid(gCog) && bGPSValid
                              ? wxString::Format(S("%05.1f°"), gCog)
                              : "---"},
        {S("FART ÖG  kn"),
         Valid(gSog) && bGPSValid ? wxString::Format("%.1f", gSog) : "---"},
        {S("STÄV  T"),
         Valid(gHdt) ? wxString::Format(S("%05.1f°"), gHdt) : "---"}};
    for (int i = 0; i < 3; i++) {
      wxRect r(FromDIP(10) + i * (bw + FromDIP(6)), y, bw, bh);
      DrawCell(dc, r, b[i].cap, b[i].val, false, Font(Pt(this, 7)),
               Font(Pt(this, 14), true));
    }
    return y + bh + FromDIP(8);
  }

  /** The navigation instrument: ship relative to the active leg. */
  void Instrument(wxDC& dc, const wxRect& r, double xte_m, double rel_deg,
                  double leg, double next) {
    dc.SetPen(wxPen(g_pal.line));
    dc.SetBrush(wxBrush(g_pal.cell));
    dc.DrawRoundedRectangle(r, 4);

    static const double steps[] = {10,  20,   50,   100,  200,
                                   500, 1000, 2000, 5000, 10000};
    double fs = 10;
    for (double s : steps) {
      fs = s;
      if (fabs(xte_m) < 0.8 * s) break;
    }
    int cx = r.x + r.width / 2;
    int half = r.width / 2 - FromDIP(18);
    int top = r.y + FromDIP(24), bottom = r.GetBottom() - FromDIP(26);

    // Corridor scale.
    dc.SetFont(Font(Pt(this, 7)));
    dc.SetTextForeground(g_pal.dim);
    for (int k = -2; k <= 2; k++) {
      int x = cx + k * half / 2;
      dc.SetPen(wxPen(g_pal.line, 1,
                      k == 0 ? wxPENSTYLE_SOLID : wxPENSTYLE_SHORT_DASH));
      if (k != 0) dc.DrawLine(x, top, x, bottom);
      if (k > 0) {
        wxString t = wxString::Format("%g", fs * k / 2);
        wxSize ts = dc.GetTextExtent(t);
        dc.DrawText(t, x - ts.x / 2, bottom + FromDIP(1));
        dc.DrawText(t, cx - (x - cx) - ts.x / 2, bottom + FromDIP(1));
      }
    }
    // Planned track.
    dc.SetPen(wxPen(g_pal.accent, FromDIP(3)));
    dc.DrawLine(cx, top - FromDIP(4), cx, bottom);

    // Leg courses.
    dc.SetFont(Font(Pt(this, 10), true));
    dc.SetTextForeground(g_pal.text);
    if (Valid(leg))
      dc.DrawText(wxString::Format(S("%05.1f°"), leg), r.x + 8, r.y + 4);
    if (Valid(next)) {
      wxString t = wxString::Format(S("%05.1f° ›"), next);
      wxSize ts = dc.GetTextExtent(t);
      dc.DrawText(t, r.GetRight() - 8 - ts.x, r.y + 4);
    }

    // Ship symbol, rotated by drift (heading or COG relative to the leg).
    double frac = std::max(-1.15, std::min(1.15, xte_m / fs));
    int sx = cx + (int)(frac * half);
    int sy = (top + bottom) / 2;
    double a = (Valid(rel_deg) ? rel_deg : 0) * kPi / 180.0;
    double L = FromDIP(26), B = FromDIP(9);
    wxPoint2DDouble hull[] = {{0, -L / 2},
                              {B / 2, -L / 6},
                              {B / 2, L / 2},
                              {-B / 2, L / 2},
                              {-B / 2, -L / 6}};
    wxPoint pts[5];
    for (int i = 0; i < 5; i++) {
      double x = hull[i].m_x * cos(a) - hull[i].m_y * sin(a);
      double y = hull[i].m_x * sin(a) + hull[i].m_y * cos(a);
      pts[i] = wxPoint(sx + (int)lround(x), sy + (int)lround(y));
    }
    bool outside = g_set.xte_limit_m > 0 && fabs(xte_m) > g_set.xte_limit_m;
    dc.SetPen(wxPen(g_pal.text, 1));
    dc.SetBrush(wxBrush(outside ? g_pal.alarm : g_pal.ok));
    dc.DrawPolygon(5, pts);

    // XTE numeric.
    wxString side = xte_m >= 0 ? S(" ▶") : S("◀ ");
    wxString t = wxString::Format("%.0f m", fabs(xte_m));
    t = xte_m >= 0 ? t + side : side + t;
    dc.SetFont(Font(Pt(this, 13), true));
    wxSize ts = dc.GetTextExtent(t);
    wxRect box(cx - ts.x / 2 - FromDIP(6), r.GetBottom() - ts.y - FromDIP(18),
               ts.x + FromDIP(12), ts.y + FromDIP(4));
    dc.SetPen(wxPen(outside ? g_pal.alarm : g_pal.line));
    dc.SetBrush(wxBrush(g_pal.cell));
    dc.DrawRoundedRectangle(box, 3);
    dc.SetTextForeground(outside ? g_pal.alarm : g_pal.text);
    dc.DrawText(t, box.x + FromDIP(6), box.y + FromDIP(2));
  }

  int PageNav(wxDC& dc, int y) {
    int w = GetClientSize().x;
    bool mob = MobActive();
    y = Section(dc, y, mob ? S("MAN ÖVERBORD") : S("NAVIGERING – PRECISION"));
    double xte, leg, next;
    RoutePoint* nextp = nullptr;
    if (!LegGeometry(&xte, &leg, &next, &nextp)) {
      dc.SetFont(Font(Pt(this, 12), true));
      dc.SetTextForeground(g_pal.dim);
      wxString t = S("Ingen rutt övervakas");
      wxSize ts = dc.GetTextExtent(t);
      dc.DrawText(t, (w - ts.x) / 2, y + FromDIP(30));
      dc.SetFont(Font(Pt(this, 8)));
      wxString h = S("Aktivera en rutt i kortet (högerklick)");
      wxSize hs = dc.GetTextExtent(h);
      dc.DrawText(h, (w - hs.x) / 2, y + FromDIP(30) + ts.y + FromDIP(4));
      return y + FromDIP(90);
    }
    double ref = Valid(gHdt) ? gHdt : gCog;
    double rel = Valid(ref) ? NormDiff(ref, leg) : 0;
    wxRect ir(FromDIP(10), y, w - FromDIP(20), FromDIP(170));
    Instrument(dc, ir, xte, rel, leg, next);
    y = ir.GetBottom() + FromDIP(8);

    RoutePoint* to = g_pRouteMan->GetpActivePoint();
    double rng = g_pRouteMan->GetCurrentRngToActivePoint();
    double brg = g_pRouteMan->GetCurrentBrgToActivePoint();
    bool moving = Valid(gSog) && gSog > 0.2;
    if (mob) {
      const wxColour* c = &g_pal.alarm;
      y = Pair(dc, y, S("Bäring till MOB"), wxString::Format(S("%05.1f°"), brg),
               c, 16);
      y = Pair(dc, y, S("Avstånd till MOB"), FmtDist(rng), c, 16);
      y = Pair(dc, y, S("Tid till MOB"),
               moving ? FmtDuration(rng / gSog) : wxString("--"), c, 16);
      return y;
    }
    wxString name = to ? to->GetName() : wxString();
    if (name.IsEmpty()) name = "WP";
    y = Pair(dc, y, S("Nästa waypoint"), name, nullptr, 10);
    y = Pair(dc, y, S("Bäring / avstånd"),
             wxString::Format(S("%05.1f°  %s"), brg, FmtDist(rng)));
    // Distance to the wheel over point: speed times the set lead time.
    double wop_nm = moving ? gSog * g_set.wheel_over_s / 3600.0 : 0;
    double to_wop = std::max(0.0, rng - wop_nm);
    if (nextp) {
      y = Pair(dc, y, S("Till girpunkt (WOP)"),
               FmtDist(to_wop) + "   " +
                   (moving ? FmtDuration(to_wop / gSog) : wxString("--")));
    }
    double rem = RemainingRouteNm();
    wxString eta = "--";
    if (moving && Valid(rem)) {
      wxDateTime t = wxDateTime::Now() +
                     wxTimeSpan::Seconds((wxLongLong)(rem / gSog * 3600));
      eta = t.Format("%H:%M");
    }
    y = Pair(dc, y, S("Kvar av rutten"), FmtDist(rem));
    y = Pair(dc, y, S("ETA slutpunkt"),
             eta + "   " + (moving ? FmtDuration(rem / gSog) : wxString("")));
    return y;
  }

  int PageSensor(wxDC& dc, int y) {
    y = Section(dc, y, S("SENSORER"));
    auto status = [&](const wxString& name, bool ok, const wxString& detail) {
      const wxColour* c = ok ? &g_pal.ok : &g_pal.alarm;
      return Pair(dc, y, name,
                  (ok ? S("OK") : S("SAKNAS")) +
                      (detail.IsEmpty() ? wxString() : "  " + detail),
                  c, 10);
    };
    y = status(S("Position (EPFS)"), bGPSValid,
               g_bSatValid ? wxString::Format("%d sat", g_SatsInView) : "");
    y = status(S("Kurs/fart över grund"), bGPSValid && Valid(gCog), "");
    y = status(S("Kursgivare (stäv)"), Valid(gHdt), "");
    y = Pair(dc, y, S("Missvisning"),
             Valid(gVar) ? wxString::Format(S("%.1f° %s"), fabs(gVar),
                                            gVar >= 0 ? "E" : "W")
                         : wxString("---"),
             nullptr, 10);
    int n = 0, lost = 0;
    time_t newest = 0;
    if (g_pAIS) {
      for (auto& it : g_pAIS->GetTargetList()) {
        auto t = it.second;
        if (!t) continue;
        n++;
        if (t->b_lost) lost++;
        newest = std::max(newest, t->PositionReportTicks);
      }
    }
    wxString ais = wxString::Format(S("%d mål"), n);
    if (newest) {
      long age = (long)(AisNow() - newest);
      ais += wxString::Format("  senast %ld s", std::max(0L, age));
    }
    y = status(S("AIS"),
               n > 0 && newest && AisNow() - newest < g_set.ais_timeout_s, ais);
    y += FromDIP(6);
    y = Section(dc, y, S("LARMGRÄNSER"));
    y = Pair(dc, y, S("XTE-gräns"),
             g_set.xte_limit_m > 0
                 ? wxString::Format("%.0f m", g_set.xte_limit_m)
                 : S("av"),
             nullptr, 10);
    y = Pair(dc, y, S("Kursavvikelse"),
             g_set.course_limit_deg > 0
                 ? wxString::Format(S("%.0f°"), g_set.course_limit_deg)
                 : S("av"),
             nullptr, 10);
    y = Pair(dc, y, S("Girpunktslarm före gir"),
             wxString::Format("%.0f s", g_set.wheel_over_s), nullptr, 10);
    y = Pair(dc, y, S("Förlorat mål inom"),
             wxString::Format("%.1f NM", g_set.lost_range_nm), nullptr, 10);
    dc.SetFont(Font(Pt(this, 7)));
    dc.SetTextForeground(g_pal.dim);
    dc.DrawText(S("Gränserna ändras i opencpn.conf, [Settings/Farled]"),
                FromDIP(10), y + FromDIP(2));
    return y + FromDIP(16);
  }

  int PageAis(wxDC& dc, int y) {
    int w = GetClientSize().x;
    y = Section(dc, y, S("AIS-MÅL (närmast först)"));
    struct T {
      std::shared_ptr<AisTargetData> t;
    };
    std::vector<std::shared_ptr<AisTargetData>> v;
    if (g_pAIS)
      for (auto& it : g_pAIS->GetTargetList())
        if (it.second && it.second->b_positionOnceValid) v.push_back(it.second);
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
      return a->Range_NM < b->Range_NM;
    });
    dc.SetFont(Font(Pt(this, 7), true));
    dc.SetTextForeground(g_pal.dim);
    int c1 = FromDIP(10), c2 = w - FromDIP(170), c3 = w - FromDIP(118),
        c4 = w - FromDIP(66);
    dc.DrawText(S("NAMN / MMSI"), c1, y);
    dc.DrawText(S("AVST"), c2, y);
    dc.DrawText(S("CPA"), c3, y);
    dc.DrawText(S("TCPA"), c4, y);
    y += dc.GetCharHeight() + FromDIP(2);
    m_rows.clear();
    int rowh = FromDIP(20);
    int maxrows = (GetClientSize().y - y - FromDIP(4)) / rowh;
    m_scroll = std::max(0, std::min(m_scroll, (int)v.size() - maxrows));
    for (size_t i = m_scroll; i < v.size() && (int)(i - m_scroll) < maxrows;
         i++) {
      auto& t = v[i];
      wxRect rr(FromDIP(6), y, w - FromDIP(12), rowh - 1);
      bool danger = t->n_alert_state != AIS_NO_ALERT;
      bool sel = t->MMSI == m_selected;
      if (danger || sel) {
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(danger ? g_pal.alarm : g_pal.cell_on));
        dc.DrawRoundedRectangle(rr, 2);
      }
      wxColour fg =
          danger ? g_pal.alarm_text : (t->b_lost ? g_pal.dim : g_pal.text);
      if (sel && !danger &&
          (g_cs == GLOBAL_COLOR_SCHEME_DAY ||
           g_cs == GLOBAL_COLOR_SCHEME_DAY_HICON))
        fg = *wxWHITE;
      dc.SetTextForeground(fg);
      dc.SetFont(Font(Pt(this, 9), true));
      wxString name = wxString::FromUTF8(t->ShipName).Trim();
      name.Replace("@", "");
      name.Trim();
      if (name.IsEmpty()) name = wxString::Format("%d", t->MMSI);
      if (t->b_lost) name += S(" (förl.)");
      while (name.Length() > 3 && dc.GetTextExtent(name).x > c2 - c1 - 6)
        name = name.Left(name.Length() - 2) + S("…");
      int ty = y + (rowh - dc.GetCharHeight()) / 2;
      dc.DrawText(name, c1, ty);
      dc.SetFont(Font(Pt(this, 9)));
      dc.DrawText(FmtDist(t->Range_NM), c2, ty);
      if (t->bCPA_Valid) {
        dc.DrawText(FmtDist(t->CPA), c3, ty);
        dc.DrawText(t->TCPA >= 0 ? wxString::Format("%.1f min", t->TCPA)
                                 : wxString(S("–")),
                    c4, ty);
      } else {
        dc.DrawText(S("–"), c3, ty);
        dc.DrawText(S("–"), c4, ty);
      }
      m_rows.push_back({t->MMSI, rr});
      y += rowh;
    }
    if (v.empty()) {
      dc.SetFont(Font(Pt(this, 10)));
      dc.SetTextForeground(g_pal.dim);
      dc.DrawText(S("Inga AIS-mål"), c1, y + FromDIP(10));
    }
    return y;
  }

  int PageAlarm(wxDC& dc, int y) {
    int w = GetClientSize().x;
    y = Section(dc, y, S("LARMLISTA"));
    auto all = g_alarms.AllAlarms();
    if (all.empty()) {
      dc.SetFont(Font(Pt(this, 10)));
      dc.SetTextForeground(g_pal.dim);
      dc.DrawText(S("Inga larm"), FromDIP(10), y + FromDIP(10));
      return y + FromDIP(30);
    }
    for (const Alarm* a : all) {
      int rowh = FromDIP(36);
      wxRect rr(FromDIP(6), y, w - FromDIP(12), rowh - 2);
      bool hot = !a->acked;
      dc.SetPen(wxPen(g_pal.line));
      dc.SetBrush(wxBrush(hot ? g_pal.alarm : g_pal.cell));
      dc.DrawRoundedRectangle(rr, 3);
      wxColour fg = hot ? g_pal.alarm_text : g_pal.text;
      dc.SetTextForeground(fg);
      dc.SetFont(Font(Pt(this, 9), true));
      wxDateTime t((time_t)a->raised);
      wxString l1 =
          wxString::Format("%s  %d  #%d  %s", t.Format("%H:%M:%S"), a->Level(),
                           a->def->number, wxString::FromUTF8(a->def->name));
      dc.DrawText(l1, rr.x + FromDIP(6), rr.y + FromDIP(2));
      dc.SetFont(Font(Pt(this, 8)));
      wxString st = a->acked ? S("kvitterat") : S("ej kvitterat");
      if (!a->condition) st += S(", upphört");
      if (!a->def->audible) st += S(", indikering");
      wxString l2 = wxString::FromUTF8(a->detail);
      if (!l2.IsEmpty()) l2 += S("  ·  ");
      l2 += st;
      dc.SetTextForeground(hot ? g_pal.alarm_text : g_pal.dim);
      dc.DrawText(l2, rr.x + FromDIP(6), rr.y + rowh / 2);
      y += rowh;
      if (y > GetClientSize().y - rowh) break;
    }
    return y;
  }

  void OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(g_pal.bg));
    dc.Clear();
    dc.SetPen(wxPen(g_pal.line));
    dc.DrawLine(0, 0, 0, GetClientSize().y);
    int y = FromDIP(8);
    y = Header(dc, y);
    switch (g_page) {
      case Page::kNav:
        PageNav(dc, y);
        break;
      case Page::kSensor:
        PageSensor(dc, y);
        break;
      case Page::kAis:
        PageAis(dc, y);
        break;
      case Page::kAlarm:
        PageAlarm(dc, y);
        break;
    }
    // Disclaimer at the bottom.
    dc.SetFont(Font(Pt(this, 7)));
    dc.SetTextForeground(g_pal.dim);
    wxString d = S("Ej typgodkänt – ersätter inte ECDIS eller sjökort");
    wxSize ds = dc.GetTextExtent(d);
    dc.DrawText(d, (GetClientSize().x - ds.x) / 2,
                GetClientSize().y - ds.y - FromDIP(4));
  }

  void OnLeft(wxMouseEvent& e) {
    if (g_page != Page::kAis) return;
    for (const Row& r : m_rows) {
      if (!r.rect.Contains(e.GetPosition())) continue;
      m_selected = r.mmsi;
      if (!g_pAIS) break;
      auto t = g_pAIS->Get_Target_Data_From_MMSI(r.mmsi);
      ChartCanvas* cc = Canvas();
      if (t && cc) {
        cc->m_bFollow = false;
        gFrame->JumpToPosition(cc, t->Lat, t->Lon, cc->GetVPScale());
      }
      break;
    }
    Refresh(false);
  }

  void OnWheel(wxMouseEvent& e) {
    if (g_page != Page::kAis) return;
    m_scroll += e.GetWheelRotation() > 0 ? -3 : 3;
    if (m_scroll < 0) m_scroll = 0;
    Refresh(false);
  }

  std::vector<Row> m_rows;
  int m_scroll = 0;
  int m_selected = 0;
};

// ---------------------------------------------------------------------------
// Alarm bar
// ---------------------------------------------------------------------------

class AlarmBar : public wxWindow {
public:
  explicit AlarmBar(wxWindow* parent)
      : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                 wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &AlarmBar::OnPaint, this);
    Bind(wxEVT_LEFT_DOWN, &AlarmBar::OnLeft, this);
  }

  int BarHeight() const { return FromDIP(34); }

private:
  void OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    wxSize sz = GetClientSize();
    auto bar = g_alarms.BarAlarms();
    bool hot = !bar.empty() && !bar.front()->acked;
    dc.SetBackground(wxBrush(hot && g_flash ? g_pal.alarm : g_pal.bg));
    dc.Clear();
    dc.SetPen(wxPen(g_pal.line));
    dc.DrawLine(0, 0, sz.x, 0);

    int bw = FromDIP(120);
    m_ack = wxRect(sz.x - bw - FromDIP(6), FromDIP(4), bw, sz.y - FromDIP(8));
    m_list = wxRect(m_ack.x - FromDIP(96) - FromDIP(6), m_ack.y, FromDIP(96),
                    m_ack.height);
    if (bar.empty()) return;
    const Alarm* a = bar.front();
    wxColour fg = hot && g_flash ? g_pal.alarm_text : g_pal.text;
    if (!hot) fg = g_pal.dim;
    dc.SetTextForeground(fg);
    dc.SetFont(Font(Pt(this, 11), true));
    wxDateTime t((time_t)a->raised);
    wxString s =
        wxString::Format("%s   %d   #%d   %s", t.Format("%H:%M:%S"), a->Level(),
                         a->def->number, wxString::FromUTF8(a->def->name));
    if (!a->detail.empty()) s += ":  " + wxString::FromUTF8(a->detail);
    if (!a->condition) s += S("  (upphört)");
    int y = (sz.y - dc.GetCharHeight()) / 2;
    // Bell symbol.
    dc.SetBrush(wxBrush(fg));
    dc.SetPen(*wxTRANSPARENT_PEN);
    int bx = FromDIP(10), by = sz.y / 2;
    wxPoint bell[] = {
        {bx, by + 6}, {bx + 3, by - 4}, {bx + 9, by - 4}, {bx + 12, by + 6}};
    dc.DrawPolygon(4, bell);
    dc.DrawCircle(bx + 6, by + 8, 2);
    dc.DrawText(s, FromDIP(30), y);
    if (bar.size() > 1) {
      wxString more = wxString::Format(S("+%d till"), (int)bar.size() - 1);
      dc.SetFont(Font(Pt(this, 9)));
      wxSize ms = dc.GetTextExtent(more);
      dc.DrawText(more, m_list.x - ms.x - FromDIP(10), (sz.y - ms.y) / 2);
    }
    DrawCell(dc, m_list, wxEmptyString, S("LARMLISTA"), false,
             Font(Pt(this, 7)), Font(Pt(this, 9), true));
    if (hot)
      DrawCell(dc, m_ack, wxEmptyString, S("KVITTERA"), true, Font(Pt(this, 7)),
               Font(Pt(this, 10), true));
  }

  void OnLeft(wxMouseEvent& e) {
    if (m_ack.Contains(e.GetPosition())) {
      g_alarms.AckTop();
      RefreshAll();
    } else if (m_list.Contains(e.GetPosition())) {
      SetPage(Page::kAlarm);
    }
  }

  wxRect m_ack, m_list;
};

// ---------------------------------------------------------------------------
// Pane control
// ---------------------------------------------------------------------------

void RefreshAll() {
  if (g_top) g_top->Refresh(false);
  if (g_pane && g_pane->IsShownOnScreen()) g_pane->Refresh(false);
  if (g_bar && g_bar->IsShownOnScreen()) g_bar->Refresh(false);
}

void ShowPane(bool show) {
  g_pane_shown = show;
  // The function pane replaces OpenCPN's route console.
  g_bhide_route_console = show;
  if (show && console && console->IsShown()) console->Show(false);
  if (!g_pauimgr || !g_pane) return;
  wxAuiPaneInfo& pi = g_pauimgr->GetPane(g_pane);
  if (pi.IsOk() && pi.IsShown() != show) {
    pi.Show(show);
    g_pauimgr->Update();
  }
  RefreshAll();
}

void SetPage(Page p) {
  g_page = p;
  ShowPane(true);
}

void UpdateAlarmBarVisibility() {
  if (!g_pauimgr || !g_bar) return;
  bool want = !g_alarms.BarAlarms().empty();
  wxAuiPaneInfo& pi = g_pauimgr->GetPane(g_bar);
  if (pi.IsOk() && pi.IsShown() != want) {
    pi.Show(want);
    g_pauimgr->Update();
  }
}

// ---------------------------------------------------------------------------
// Alarm evaluation
// ---------------------------------------------------------------------------

std::vector<int> g_prev_alive;  ///< AIS targets not lost at last check.

void EvaluateAlarms() {
  time_t now = time(nullptr);
  bool started = now - g_start > g_set.pos_grace_s;

  // Position.
  static bool had_pos = false;
  if (bGPSValid) had_pos = true;
  g_alarms.Set(alarm_no::kPosTimeout, !bGPSValid && (had_pos || started), "",
               "", now);

  // Heading.
  static bool had_hdg = false;
  if (Valid(gHdt)) had_hdg = true;
  g_alarms.Set(alarm_no::kHdgTimeout, had_hdg && !Valid(gHdt), "", "", now);

  // AIS.
  std::vector<std::string> danger;
  std::vector<int> alive;
  time_t newest = 0;
  int count = 0;
  if (g_pAIS) {
    for (auto& it : g_pAIS->GetTargetList()) {
      auto t = it.second;
      if (!t) continue;
      count++;
      newest = std::max(newest, t->PositionReportTicks);
      bool ship = t->Class == AIS_CLASS_A || t->Class == AIS_CLASS_B;
      std::string inst = std::to_string(t->MMSI);
      wxString name = wxString::FromUTF8(t->ShipName).Trim();
      name.Replace("@", "");
      name.Trim();
      if (name.IsEmpty()) name = wxString::Format("MMSI %d", t->MMSI);

      if (t->n_alert_state != AIS_NO_ALERT && !t->b_lost) {
        danger.push_back(inst);
        wxString d = name;
        if (t->bCPA_Valid)
          d += wxString::Format("  CPA %s om %.1f min", FmtDist(t->CPA),
                                t->TCPA);
        g_alarms.Set(alarm_no::kDangerousTarget, true, inst,
                     d.ToStdString(wxConvUTF8), now);
      }
      bool was_alive = std::find(g_prev_alive.begin(), g_prev_alive.end(),
                                 t->MMSI) != g_prev_alive.end();
      if (ship && !t->b_lost) alive.push_back(t->MMSI);
      if (ship && was_alive && t->b_lost && t->Range_NM < g_set.lost_range_nm)
        g_alarms.Set(alarm_no::kLostTarget, true, inst,
                     name.ToStdString(wxConvUTF8), now);
    }
  }
  g_alarms.ClearMissing(alarm_no::kDangerousTarget, danger);
  g_prev_alive = alive;
  g_alarms.Set(
      alarm_no::kAisTimeout,
      count > 0 && newest > 0 && AisNow() - newest > g_set.ais_timeout_s, "",
      "", now);

  // Route monitoring.
  double xte = 0, leg = 0, next = 0;
  RoutePoint* nextp = nullptr;
  bool route = !MobActive() && LegGeometry(&xte, &leg, &next, &nextp);
  bool moving = Valid(gSog) && gSog > 0.5 && bGPSValid;

  g_alarms.Set(alarm_no::kXteLimit,
               route && g_set.xte_limit_m > 0 && fabs(xte) > g_set.xte_limit_m,
               "", wxString::Format("%.0f m", fabs(xte)).ToStdString(), now);

  bool course_off = route && moving && g_set.course_limit_deg > 0 &&
                    Valid(gCog) &&
                    fabs(NormDiff(gCog, leg)) > g_set.course_limit_deg;
  g_alarms.Set(alarm_no::kCourseLimit, course_off, "",
               wxString::Format(S("%.0f°"),
                                Valid(gCog) ? fabs(NormDiff(gCog, leg)) : 0.0)
                   .ToStdString(wxConvUTF8),
               now);

  std::vector<std::string> wop;
  if (route && moving && nextp) {
    RoutePoint* to = g_pRouteMan->GetpActivePoint();
    double rng = g_pRouteMan->GetCurrentRngToActivePoint();
    double lead = gSog * g_set.wheel_over_s / 3600.0;
    if (rng <= lead) {
      std::string inst = to->m_GUID.ToStdString();
      wop.push_back(inst);
      wxString d = wxString::Format(S("ny kurs %05.1f°"), next);
      g_alarms.Set(alarm_no::kWheelOver, true, inst, d.ToStdString(wxConvUTF8),
                   now);
    }
  }
  g_alarms.ClearMissing(alarm_no::kWheelOver, wop);
}

void UpdateSound() {
  if (!g_alarms.AnySounding()) {
    if (g_sound && g_sound_busy) g_sound->Stop();
    return;
  }
  if (g_sound_busy) return;
  wxString file = g_AIS_sound_file;
  if (file.IsEmpty()) {
    wxBell();
    return;
  }
  if (!g_sound) {
    g_sound.reset(o_sound::Factory());
    g_sound->SetFinishedCallback([](void*) { g_sound_busy = false; }, nullptr);
  }
  // With no audio device the sound backend can fail hard: use the bell.
  if (g_sound->DeviceCount() <= 0) {
    wxBell();
    return;
  }
  if (!g_sound->Load(file.mb_str(), g_iSoundDeviceIndex) || !g_sound->IsOk()) {
    wxBell();
    return;
  }
  g_sound_busy = true;
  if (!g_sound->Play()) g_sound_busy = false;
}

void UpdateTitle() {
  if (!g_frame) return;
  wxString t = ProductName();
  if (MobActive()) {
    t += S("  –  MAN ÖVERBORD");
  } else {
    wxString r = ActiveRouteName();
    t += S("  –  ") + (r.IsEmpty() ? S("Ingen rutt") : S("Rutt: ") + r);
  }
  if (g_frame->GetTitle() != t) g_frame->SetTitle(t);
}

}  // namespace

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------

wxString ProductName() {
  wxString v = wxString(PACKAGE_VERSION).BeforeFirst('+');
  return wxString::Format("Farled ECS (OpenCPN %s)", v);
}

void Init(wxFrame* frame) {
  if (g_top || !g_pauimgr) return;
  g_frame = frame;
  g_start = time(nullptr);
  LoadSettings();

  g_top = new TopBar(frame);
  g_pauimgr->AddPane(g_top, wxAuiPaneInfo()
                                .Name("FarledTopBar")
                                .Top()
                                .Layer(0)
                                .Row(1)
                                .CaptionVisible(false)
                                .PaneBorder(false)
                                .Gripper(false)
                                .Floatable(false)
                                .Movable(false)
                                .Resizable(false)
                                .MinSize(-1, g_top->BarHeight())
                                .BestSize(-1, g_top->BarHeight())
                                .DockFixed(true));

  g_bhide_route_console = g_pane_shown;
  g_pane = new FunctionPane(frame);
  g_pauimgr->AddPane(g_pane, wxAuiPaneInfo()
                                 .Name("FarledFunctionPane")
                                 .Right()
                                 .Layer(1)
                                 .CaptionVisible(false)
                                 .PaneBorder(false)
                                 .Gripper(false)
                                 .Floatable(false)
                                 .Movable(false)
                                 .CloseButton(false)
                                 .MinSize(g_pane->PaneWidth(), -1)
                                 .BestSize(g_pane->PaneWidth(), -1)
                                 .Show(g_pane_shown));

  g_bar = new AlarmBar(frame);
  g_pauimgr->AddPane(g_bar, wxAuiPaneInfo()
                                .Name("FarledAlarmBar")
                                .Bottom()
                                .Layer(1)
                                .CaptionVisible(false)
                                .PaneBorder(false)
                                .Gripper(false)
                                .Floatable(false)
                                .Movable(false)
                                .Resizable(false)
                                .MinSize(-1, g_bar->BarHeight())
                                .BestSize(-1, g_bar->BarHeight())
                                .DockFixed(true)
                                .Show(false));
  g_pauimgr->Update();
  UpdateTitle();
}

void OnTimer() {
  if (!g_top) return;
  g_flash = !g_flash;
  EvaluateAlarms();
  UpdateSound();
  UpdateTitle();
  // A stored AUI perspective may have changed what is shown; our state rules.
  if (g_pauimgr && g_pane) {
    wxAuiPaneInfo& pi = g_pauimgr->GetPane(g_pane);
    if (pi.IsOk() && pi.IsShown() != g_pane_shown) {
      pi.Show(g_pane_shown);
      g_pauimgr->Update();
    }
    wxAuiPaneInfo& ti = g_pauimgr->GetPane(g_top);
    if (ti.IsOk() && !ti.IsShown()) {
      ti.Show(true);
      g_pauimgr->Update();
    }
  }
  UpdateAlarmBarVisibility();
  RefreshAll();
}

void ApplyColorScheme(ColorScheme cs) {
  g_cs = cs;
  g_pal = MakePalette(cs);
  RefreshAll();
}

bool HandleKey(ChartCanvas* cc, wxKeyEvent& event) {
  if (!g_top || !cc) return false;
  int mods = event.GetModifiers();
  int key = event.GetKeyCode();

  if (mods == wxMOD_CONTROL) {
    if (key == 'A') {  // Show AIS targets on/off
      cc->SetShowAIS(!cc->GetShowAIS());
      return true;
    }
    return false;
  }
  if (mods == wxMOD_SHIFT) {
    if (key >= WXK_F1 && key <= WXK_F4) {  // Shift+F1..F4 stores a view
      StoreView(key - WXK_F1);
      RefreshAll();
      return true;
    }
    return false;
  }
  if (mods != wxMOD_NONE) return false;

  switch (key) {
    case WXK_HOME:  // Ship key: back to own ship, chart follows
      cc->SetbFollow();
      break;
    case WXK_PAGEUP:  // Zoom out (larger range)
      StepRange(+1);
      break;
    case WXK_PAGEDOWN:  // Zoom in
      StepRange(-1);
      break;
    case WXK_END:  // Day / dusk / night
      gFrame->ToggleColorScheme();
      break;
    case WXK_F1:  // Toggle view I-IV
      RecallView((g_cur_view + 1) % 4);
      break;
    case WXK_F2:
      gFrame->SetENCDisplayCategory(cc, DISPLAYBASE);
      break;
    case WXK_F3:
      gFrame->SetENCDisplayCategory(cc, STANDARD);
      break;
    case WXK_F4:
      gFrame->SetENCDisplayCategory(cc, OTHER);
      break;
    case WXK_F5:  // Targets on/off
      cc->SetShowAIS(!cc->GetShowAIS());
      break;
    case WXK_F6:  // Chart pick at the cursor
    case WXK_PAUSE: {
      double lat, lon;
      cc->GetCursorLatLon(&lat, &lon);
      wxPoint p = cc->ScreenToClient(wxGetMousePosition());
      cc->ShowObjectQueryWindow(p.x, p.y, lat, lon);
      break;
    }
    case WXK_F11:  // Toggle function pane
      ShowPane(!g_pane_shown);
      break;
    case WXK_F12:  // Acknowledge alarm
      g_alarms.AckTop();
      break;
    default:
      return false;
  }
  RefreshAll();
  return true;
}

void Shutdown() { SaveSettings(); }

}  // namespace farled
