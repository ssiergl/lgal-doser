// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// What the doser adds to MQTT and Home Assistant (M6, lgal/ha.h): the entities, states and commands
// of its pumps (doser/ha_core.h) and "<base>/event": every history event once, oldest first, with
// "replay" for events buffered before the current connection (doser/event_cursor.h).

#include "lgal/ha.h"

namespace doser::mqtt_ha {

// For lgal::start::mqtt(), after dosing and scheduler. Loads the stored dose amounts.
lgal::ha::Device device();

}  // namespace doser::mqtt_ha
