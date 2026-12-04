/**************************************************************************
 *   Farled ECS – ett arbetsplatsgränssnitt ovanpå OpenCPN.               *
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
 * Farled: an integrated-bridge style workstation layer for OpenCPN.
 *
 * Adds a status/tool bar along the top of the chart, a function table pane
 * on the right (navigation, sensors, AIS, alarms), an alarm bar below the
 * chart with acknowledge, numbered alarms with priority levels, four stored
 * views and workstation style hotkeys.
 *
 * Farled is NOT type approved and must not be used as a primary means of
 * navigation.
 */

#ifndef FARLED_H_
#define FARLED_H_

#include <wx/event.h>
#include <wx/string.h>

#include "color_types.h"

class wxFrame;
class ChartCanvas;

namespace farled {

/** Product name shown in the title bar and the about box. */
wxString ProductName();

/** Create the Farled panes and add them to the AUI manager. Call once. */
void Init(wxFrame* frame);

/** Call once a second from the main frame timer. */
void OnTimer();

/** Apply the day/dusk/night palette to all Farled panes. */
void ApplyColorScheme(ColorScheme cs);

/**
 * Workstation hotkeys. Called first in ChartCanvas::OnKeyDown.
 * @return true if the key was used and the canvas should ignore it.
 */
bool HandleKey(ChartCanvas* cc, wxKeyEvent& event);

/** Save views and settings, called before the frame closes. */
void Shutdown();

}  // namespace farled

#endif  // FARLED_H_
