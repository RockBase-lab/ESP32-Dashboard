#include <unity.h>

#include "app/calendar/calendar_models.h"
#include "app/calendar/calendar_models.cpp"
#include "app/calendar/recurrence_rule.h"
#include "app/calendar/recurrence_rule.cpp"
#include "app/calendar/timezone_resolver.h"
#include "app/time/timezone_catalog.cpp"
#include "app/calendar/timezone_resolver.cpp"
#include "app/calendar/recurrence_engine.h"
#include "app/calendar/recurrence_engine.cpp"

namespace {
CalendarEvent baseWeekly() {
    CalendarEvent event;
    event.sourceId = "calendar00";
    event.uid = "weekly@example.com";
    event.summary = "Team Sync";
    event.startUtc = 1784552400LL;
    event.endUtc = 1784556000LL;
    event.rrule = "FREQ=WEEKLY;COUNT=4;BYDAY=MO";
    return event;
}
}  // namespace

void test_weekly_rule_expands_count_in_window() {
    RecurrenceEngine engine;
    RecurrenceWindow window{1783900800LL, 1786924800LL, 1784552400LL, 250};
    SourceState state = SourceState::Ok;

    const auto expanded = engine.expand({baseWeekly()}, window, "Etc/UTC", state);

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(SourceState::Ok), static_cast<uint8_t>(state));
    TEST_ASSERT_EQUAL_UINT32(4, expanded.size());
    TEST_ASSERT_EQUAL_INT64(1784552400LL + 7LL * 86400LL, expanded[1].startUtc);
}

void test_exdate_removes_matching_instance_and_rdate_adds_one() {
    CalendarEvent event = baseWeekly();
    event.rrule = "FREQ=WEEKLY;COUNT=3";
    event.exdate.push_back("20260727T130000Z");
    event.rdate.push_back("20260810T130000Z");
    RecurrenceEngine engine;
    RecurrenceWindow window{1783900800LL, 1786924800LL, 1784552400LL, 250};
    SourceState state = SourceState::Ok;

    const auto expanded = engine.expand({event}, window, "Etc/UTC", state);

    TEST_ASSERT_EQUAL_UINT32(3, expanded.size());
    TEST_ASSERT_EQUAL_INT64(1784552400LL, expanded[0].startUtc);
    TEST_ASSERT_EQUAL_INT64(1785762000LL, expanded[2].startUtc);
}

void test_override_replaces_instance_and_cancelled_removes_it() {
    CalendarEvent master = baseWeekly();
    master.rrule = "FREQ=WEEKLY;COUNT=3";
    CalendarEvent override = master;
    override.rrule.clear();
    override.summary = "Moved Sync";
    override.recurrenceId = "20260727T130000Z";
    override.startUtc = 1785160800LL;
    override.endUtc = 1785164400LL;
    override.sequence = 2;
    CalendarEvent cancelled = master;
    cancelled.rrule.clear();
    cancelled.recurrenceId = "20260803T130000Z";
    cancelled.status = CalendarEventStatus::Cancelled;
    cancelled.sequence = 3;
    RecurrenceEngine engine;
    RecurrenceWindow window{1783900800LL, 1786924800LL, 1784552400LL, 250};
    SourceState state = SourceState::Ok;

    const auto expanded = engine.expand({master, override, cancelled}, window, "Etc/UTC", state);

    TEST_ASSERT_EQUAL_UINT32(2, expanded.size());
    TEST_ASSERT_EQUAL_STRING("Moved Sync", expanded[1].summary.c_str());
    TEST_ASSERT_EQUAL_INT64(1785160800LL, expanded[1].startUtc);
}

void test_global_capacity_sets_limit_state() {
    CalendarEvent event = baseWeekly();
    event.rrule = "FREQ=DAILY;COUNT=10";
    RecurrenceEngine engine;
    RecurrenceWindow window{1783900800LL, 1786924800LL, 1784552400LL, 3};
    SourceState state = SourceState::Ok;

    const auto expanded = engine.expand({event}, window, "Etc/UTC", state);

    TEST_ASSERT_EQUAL_UINT32(3, expanded.size());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(SourceState::Limit), static_cast<uint8_t>(state));
}

void test_monthly_bymonthday_expands_fixed_month_dates() {
    CalendarEvent event;
    event.sourceId = "calendar00";
    event.uid = "monthly-fixed@example.com";
    event.summary = "Monthly bill";
    event.startUtc = 1784106000LL;
    event.endUtc = 1784109600LL;
    event.rrule = "FREQ=MONTHLY;COUNT=3;BYMONTHDAY=15";
    RecurrenceEngine engine;
    RecurrenceWindow window{1783900800LL, 1790800000LL, 1784106000LL, 250};
    SourceState state = SourceState::Ok;

    const auto expanded = engine.expand({event}, window, "Etc/UTC", state);

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(SourceState::Ok), static_cast<uint8_t>(state));
    TEST_ASSERT_EQUAL_UINT32(3, expanded.size());
    TEST_ASSERT_EQUAL_INT64(1784106000LL, expanded[0].startUtc);
    TEST_ASSERT_EQUAL_INT64(1786784400LL, expanded[1].startUtc);
    TEST_ASSERT_EQUAL_INT64(1789462800LL, expanded[2].startUtc);
}

void test_monthly_bysetpos_expands_last_weekday_of_month() {
    CalendarEvent event;
    event.sourceId = "calendar00";
    event.uid = "monthly-last-weekday@example.com";
    event.summary = "Monthly close";
    event.startUtc = 1785488400LL;
    event.endUtc = 1785492000LL;
    event.rrule = "FREQ=MONTHLY;COUNT=3;BYDAY=MO,TU,WE,TH,FR;BYSETPOS=-1";
    RecurrenceEngine engine;
    RecurrenceWindow window{1783900800LL, 1790800000LL, 1785488400LL, 250};
    SourceState state = SourceState::Ok;

    const auto expanded = engine.expand({event}, window, "Etc/UTC", state);

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(SourceState::Ok), static_cast<uint8_t>(state));
    TEST_ASSERT_EQUAL_UINT32(3, expanded.size());
    TEST_ASSERT_EQUAL_INT64(1785488400LL, expanded[0].startUtc);
    TEST_ASSERT_EQUAL_INT64(1788166800LL, expanded[1].startUtc);
    TEST_ASSERT_EQUAL_INT64(1790758800LL, expanded[2].startUtc);
}

void test_yearly_rule_expands_in_window() {
    const int64_t day = 86400LL;
    const int64_t birthday = 1798588800LL;  // Wednesday 2026-12-30
    const auto starts = [&](const char *firstDate, const char *rrule, int64_t now) {
        CalendarEvent event;
        event.sourceId = "calendar00";
        event.uid = "birthday@example.com";
        event.summary = "Birthday";
        TEST_ASSERT_TRUE(parseIcsDateTimeUtc(firstDate, event.startUtc, event.allDay));
        event.endUtc = event.startUtc + day;
        event.rrule = rrule;
        event.exdate.push_back("20271230");
        RecurrenceWindow window{now - 7 * day, now + 35 * day, now, 250};
        SourceState state = SourceState::Ok;
        std::vector<int64_t> out;
        for (const CalendarEvent &item :
             RecurrenceEngine().expand({event}, window, "Europe/Rome", state)) {
            TEST_ASSERT_TRUE(item.allDay);
            TEST_ASSERT_EQUAL_INT64(item.startUtc + day, item.endUtc);
            out.push_back(item.startUtc);
        }
        return out;
    };

    for (const char *first : {"20261230", "20201230", "19681230", "16041230"}) {
        const auto found = starts(first, "FREQ=YEARLY", birthday - 3 * day);
        TEST_ASSERT_EQUAL_UINT32(1, found.size());
        TEST_ASSERT_EQUAL_INT64(birthday, found[0]);
    }
    const auto count = [&](const char *first, const char *rrule, int64_t now) {
        return static_cast<uint32_t>(starts(first, rrule, now).size());
    };
    const int64_t now = birthday - 3 * day;
    TEST_ASSERT_EQUAL_UINT32(0, count("20201230", "FREQ=YEARLY", now + 365 * day));  // EXDATE
    TEST_ASSERT_EQUAL_UINT32(1, count("20201230", "FREQ=YEARLY;COUNT=7", now));
    TEST_ASSERT_EQUAL_UINT32(0, count("20201230", "FREQ=YEARLY;COUNT=6", now));
    TEST_ASSERT_EQUAL_UINT32(1, count("20201230", "FREQ=YEARLY;UNTIL=20261230", now));
    TEST_ASSERT_EQUAL_UINT32(0, count("20201230", "FREQ=YEARLY;UNTIL=20261229", now));
    TEST_ASSERT_EQUAL_UINT32(1, count("20201230", "FREQ=YEARLY;INTERVAL=3", now));
    TEST_ASSERT_EQUAL_UINT32(0, count("20201230", "FREQ=YEARLY;INTERVAL=4", now));
    TEST_ASSERT_EQUAL_UINT32(1, count("20201230", "FREQ=YEARLY;BYMONTH=12;BYMONTHDAY=30", now));
    TEST_ASSERT_EQUAL_UINT32(2, count("20200125", "FREQ=YEARLY;BYMONTH=1,12;BYMONTHDAY=25", now));
    TEST_ASSERT_EQUAL_UINT32(0, count("20200610", "FREQ=YEARLY", now));

    // 29 February exists only in leap years, the last day of February always.
    const int64_t february2027 = 1803427200LL;  // 2027-02-24
    TEST_ASSERT_EQUAL_UINT32(0, count("20240229", "FREQ=YEARLY", february2027));
    TEST_ASSERT_EQUAL_UINT32(1, count("20240229", "FREQ=YEARLY", february2027 + 365 * day));
    TEST_ASSERT_EQUAL_UINT32(
        1, count("20240229", "FREQ=YEARLY;BYMONTH=2;BYMONTHDAY=-1", february2027));
}

void test_yearly_rule_keeps_local_time() {
    // 10:00 in Rome on 27 March: UTC+2 in 2022, still UTC+1 in 2027.
    CalendarEvent event;
    event.sourceId = "calendar00";
    event.uid = "anniversary@example.com";
    event.startTzid = "Europe/Rome";
    event.startFloating = true;
    event.startUtc = 1648368000LL;
    event.endUtc = 1648371600LL;
    event.rrule = "FREQ=YEARLY";
    const int64_t expected = 1806138000LL;
    RecurrenceWindow window{expected - 86400LL, expected + 86400LL, expected, 250};
    SourceState state = SourceState::Ok;

    const auto expanded = RecurrenceEngine().expand({event}, window, "Etc/UTC", state);
    TEST_ASSERT_EQUAL_UINT32(1, expanded.size());
    TEST_ASSERT_EQUAL_INT64(expected, expanded[0].startUtc);
    TEST_ASSERT_EQUAL_INT64(expected + 3600LL, expanded[0].endUtc);

    event.startUtc = -149439600LL;  // 1965-04-07 09:00 UTC
    event.endUtc = event.startUtc + 3600LL;
    event.startTzid = "Etc/UTC";
    const int64_t april = 1807088400LL;  // 2027-04-07 09:00 UTC
    window = RecurrenceWindow{april - 86400LL, april + 86400LL, april, 250};
    const auto old = RecurrenceEngine().expand({event}, window, "Etc/UTC", state);
    TEST_ASSERT_EQUAL_UINT32(1, old.size());
    TEST_ASSERT_EQUAL_INT64(april, old[0].startUtc);
}

void setup() {
    UNITY_BEGIN();
    RUN_TEST(test_weekly_rule_expands_count_in_window);
    RUN_TEST(test_exdate_removes_matching_instance_and_rdate_adds_one);
    RUN_TEST(test_override_replaces_instance_and_cancelled_removes_it);
    RUN_TEST(test_global_capacity_sets_limit_state);
    RUN_TEST(test_monthly_bymonthday_expands_fixed_month_dates);
    RUN_TEST(test_monthly_bysetpos_expands_last_weekday_of_month);
    RUN_TEST(test_yearly_rule_expands_in_window);
    RUN_TEST(test_yearly_rule_keeps_local_time);
    UNITY_END();
}

void loop() {}
