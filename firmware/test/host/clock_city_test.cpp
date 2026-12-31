#include "../../lib/recon_shell/src/clock_city.h"
#include <cassert>
#include <cstring>
#include <cstdio>

static void check(const char *city, time_t instant, const char *expected)
{
    for (const auto &entry : clockCities) {
        if (strcmp(city, entry.name)) continue;
        clock_apply_city(entry);
        struct tm local;
        char text[40];
        assert(localtime_r(&instant, &local));
        assert(strftime(text,sizeof text,"%H:%M %Z",&local));
        printf("%s %s\n",city,text);
        assert(!strcmp(text, expected));
        return;
    }
    assert(false);
}
int main()
{
    // US Eastern spring gap and autumn fold, 2026.
    check("NEW YORK",1772953199,"01:59 EST");
    check("NEW YORK",1772953200,"03:00 EDT");
    check("NEW YORK",1793512799,"01:59 EDT");
    check("NEW YORK",1793512800,"01:00 EST");
    check("PHOENIX",1772953200,"00:00 MST");
    check("DELHI",1772953200,"12:30 IST");
    check("UTC",1772953200,"07:00 UTC");
}
