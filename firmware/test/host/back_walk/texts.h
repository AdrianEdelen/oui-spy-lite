// test/host/back_walk: the text the screens drew on the panel, where (host_shell.cpp), so the walk can
// tap each label as a finger would.
#pragma once
#include <string>
#include <vector>
struct WalkText {
    std::string t;
    int x, y, w, h, s;
};
extern std::vector<WalkText> g_texts;   /* newest last */
