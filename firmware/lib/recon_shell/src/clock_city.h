#pragma once
#include <stdlib.h>
#include <time.h>

// POSIX TZ offsets are hours west of UTC. Store the city name so menu
// reordering and rule updates don't invalidate a user's selection.
struct ClockCity { const char *name, *rule; };
static constexpr ClockCity clockCities[] = {
    {"NEW YORK", "EST5EDT,M3.2.0/2,M11.1.0/2"},
    {"CHICAGO", "CST6CDT,M3.2.0/2,M11.1.0/2"},
    {"DENVER", "MST7MDT,M3.2.0/2,M11.1.0/2"},
    {"LOS ANGELES", "PST8PDT,M3.2.0/2,M11.1.0/2"},
    {"PHOENIX", "MST7"}, {"UTC", "UTC0"},
    {"ANCHORAGE", "AKST9AKDT,M3.2.0/2,M11.1.0/2"},
    {"HONOLULU", "HST10"},
    {"TORONTO", "EST5EDT,M3.2.0/2,M11.1.0/2"},
    {"BOGOTA", "COT5"},
    {"MEXICO CITY", "CST6"}, {"SAO PAULO", "BRT3"},
    {"LONDON", "GMT0BST,M3.5.0/1,M10.5.0/2"},
    {"PARIS", "CET-1CEST,M3.5.0/2,M10.5.0/3"},
    {"BERLIN", "CET-1CEST,M3.5.0/2,M10.5.0/3"},
    {"ATHENS", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"NAIROBI", "EAT-3"}, {"DUBAI", "GST-4"},
    {"DELHI", "IST-5:30"}, {"BANGKOK", "ICT-7"},
    {"SINGAPORE", "SGT-8"}, {"TOKYO", "JST-9"},
    {"SYDNEY", "AEST-10AEDT,M10.1.0/2,M4.1.0/3"},
    {"AUCKLAND", "NZST-12NZDT,M9.5.0/2,M4.1.0/3"}
};

static inline void clock_apply_city(const ClockCity &city)
{
    setenv("TZ", city.rule, 1);
    tzset();
}
