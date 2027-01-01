# Weekly schedule

Thermostats (`HvacBase`) use native weekly schedules by default. `Relay` and
`ActionTrigger` can use them after `setWeeklyScheduleAvailable()`. The schedule
is edited in SUPLA Cloud or the app and assigns a program to each quarter of
an hour of each day of the week.

---

## Use the schedule of another day

Device code can tell a channel to follow the schedule of another day of the
week for the rest of today, for example Sunday on a public holiday:

```cpp
#include <supla/control/weekly_schedule_component.h>

auto *schedule = hvac->getWeeklyScheduleController();
if (schedule != nullptr) {
  schedule->setDayOfWeekOverride(Supla::DayOfWeek_Sunday);
}
```

`clearDayOfWeekOverride()` returns to the real day at once, and
`isDayOfWeekOverrideActive()` tells whether an override is in use today.

- The channel has to be in weekly schedule mode. The override doesn't turn the
  schedule on.
- Only the day changes. The hour, the device clock and other channels are not
  affected.
- The override ends at local midnight. For a holiday that lasts several days,
  set it again after each midnight.
- It is not stored. Set it again after a restart, once the clock is ready.
  `setDayOfWeekOverride()` returns `false` before that.
- It is not sent to the server, so SUPLA Cloud and the app still show the
  schedule of the real day.
- For timed `Relay` programs, the start of a program that began before midnight
  is looked up in the day before the selected one, not in the real previous
  day.

`getWeeklyScheduleController()` returns `nullptr` when the channel has no
weekly schedule controller. A `Relay` or an `ActionTrigger` creates it only
when its function can use a schedule.
