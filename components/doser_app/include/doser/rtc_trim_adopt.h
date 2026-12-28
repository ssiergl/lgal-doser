// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Takes over the state of the clock trim stored by firmware up to 0.1.6. The
// trim has moved to the core since (lgal/rtc_trim.h), which keeps its state in
// another NVS namespace and in another form. Without this an updated device
// would forget that it had set the clock before, and an empty backup battery
// would not be reported until it sets the clock again.

namespace doser {

// Before lgal::rtc_trim::init(). Does nothing once the core has a state. The
// old entry stays, a rollback to the old firmware finds it again; the factory
// reset erases both.
void adopt_rtc_trim();

}  // namespace doser
