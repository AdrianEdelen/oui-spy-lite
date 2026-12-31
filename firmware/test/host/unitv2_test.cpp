// unitv2_test: M5Stack's UnitV2 camera on the Grove port (lib/recon_shell/src/unitv2_core.h): each
// built-in function's line as its firmware prints it (M5Stack's docs) read for what it found, its
// replies to a switch, the lines that are not its own; the compact line the C5 sends on, whole JSON
// that fits a link packet however much it found, a code's text cut at a character and said so; the
// line that switches its function; the labels the Recon's picker shows.
#include "unitv2_core.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (c) ++g_pass;                                                      \
        else {                                                                \
            ++g_fail;                                                         \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

static const int CAP = 256;   // LINK_PAYLOAD_MAX + 1: the C5's buffer for the line

static int parse(const std::string &s, uv2_t *u) { return uv2_parse(s.data(), (int)s.size(), u); }

static std::string line(const uv2_t &u, int cap = CAP)
{
    char out[1024];
    int n = uv2_line(&u, out, cap);
    return n > 0 ? std::string(out, (size_t)n) : std::string();
}

// Well formed enough for the app's and the S3's JSON readers: braces and brackets balance outside
// strings, every string closes, nothing after the last brace.
static bool json_ok(const std::string &s)
{
    int depth = 0;
    bool in = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (in) {
            if (c == '\\') i++;
            else if (c == '"') in = false;
            else if ((unsigned char)c < 0x20) return false;
            continue;
        }
        if (c == '"') in = true;
        else if (c == '{' || c == '[') depth++;
        else if (c == '}' || c == ']') {
            if (--depth < 0) return false;
            if (depth == 0 && i + 1 != s.size()) return false;
        }
    }
    return depth == 0 && !in && !s.empty() && s[0] == '{';
}

static bool utf8_ok(const std::string &s)
{
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0 || i + n >= s.size() + (n ? 0 : 1)) return false;
        for (int k = 1; k <= n; k++)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        i += (size_t)n + 1;
    }
    return true;
}

int main()
{
    uv2_t u;

    // Object Recognition: its boxes, confidence as a fraction, the count
    CHECK(parse("{\"num\":2,\"obj\":[{\"prob\":0.938137174,\"x\":179,\"y\":186,\"w\":330,\"h\":273,\"type\":\"person\"},"
                "{\"prob\":0.81,\"x\":12,\"y\":40,\"w\":200,\"h\":160,\"type\":\"dog\"}],\"running\":\"Object Recognition\"}\r\n",
                &u) == 1);
    CHECK(!strcmp(u.fn, "Object Recognition") && u.n == 2 && u.nobj == 2);
    CHECK(!strcmp(u.obj[0].type, "person") && u.obj[0].p == 94 && u.obj[0].x == 179 && u.obj[0].y == 186 && u.obj[0].w == 330 &&
          u.obj[0].h == 273);
    CHECK(!strcmp(u.obj[1].type, "dog") && u.obj[1].p == 81);
    CHECK(line(u) == "{\"s\":\"unitv2\",\"fn\":\"Object Recognition\",\"n\":2,\"o\":[[\"person\",94,179,186,330,273],[\"dog\",81,12,40,200,160]]}");

    // nothing found: the count only
    CHECK(parse("{\"running\":\"Object Recognition\",\"num\":0,\"obj\":[]}", &u) == 1);
    CHECK(u.n == 0 && u.nobj == 0);
    CHECK(line(u) == "{\"s\":\"unitv2\",\"fn\":\"Object Recognition\",\"n\":0}");

    // Code Detector: the code's content, its box
    CHECK(parse("{\"running\":\"Code Detector\",\"num\":1,\"code\":[{\"prob\":1,\"x\":100,\"y\":120,\"w\":80,\"h\":80,"
                "\"type\":\"QR/DM/Maxi\",\"content\":\"m5stack \\\"unit\\\" v2\"}]}",
                &u) == 1);
    CHECK(!strcmp(u.txt, "m5stack \"unit\" v2") && !u.more && u.nobj == 1 && u.obj[0].p == 100);
    CHECK(!strcmp(u.obj[0].type, "QR/DM/Maxi"));
    {
        std::string l = line(u);
        CHECK(l == "{\"s\":\"unitv2\",\"fn\":\"Code Detector\",\"n\":1,\"txt\":\"m5stack \\\"unit\\\" v2\",\"o\":[[\"QR/DM/Maxi\",100,100,120,80,80]]}");
        CHECK(json_ok(l));
    }

    // a long code: kept to UV2_TXT_MAX, cut at a character (never inside one), said so
    {
        std::string c;
        while (c.size() < 300) c += "abc\xC3\xA9\xE2\x82\xAC";   // a, b, c, e acute, the euro sign
        CHECK(parse("{\"running\":\"Code Detector\",\"num\":1,\"code\":[{\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"content\":\"" + c + "\"}]}", &u) == 1);
        CHECK(u.more == 1);
        CHECK(strlen(u.txt) <= UV2_TXT_MAX && strlen(u.txt) >= UV2_TXT_MAX - 3);
        CHECK(utf8_ok(u.txt));
        CHECK(!strncmp(u.txt, c.c_str(), strlen(u.txt)));
        std::string l = line(u);
        CHECK(json_ok(l) && (int)l.size() < CAP && l.find("\"more\":1") != std::string::npos);
        CHECK(l.find("\"o\":[[\"code\",-1,1,2,3,4]]") != std::string::npos);   // the box still in
        size_t t0 = l.find("\"txt\":\"") + 7, t1 = l.find('"', t0);
        CHECK(utf8_ok(l.substr(t0, t1 - t0)));
    }

    // Face Detector: its landmarks skipped; Face Recognition: the name and how sure of it
    CHECK(parse("{\"running\":\"Face Detector\",\"num\":1,\"face\":[{\"x\":10,\"y\":20,\"w\":30,\"h\":40,\"prob\":0.9,"
                "\"mark\":[{\"x\":1,\"y\":2},{\"x\":3,\"y\":4}]}]}",
                &u) == 1);
    CHECK(u.nobj == 1 && !strcmp(u.obj[0].type, "face") && u.obj[0].p == 90 && u.obj[0].w == 30);
    CHECK(parse("{\"running\":\"Face Recognition\",\"num\":1,\"face\":[{\"x\":10,\"y\":20,\"w\":30,\"h\":40,\"prob\":0.99,"
                "\"match_prob\":0.42,\"name\":\"unidentified\",\"mark\":[]}]}",
                &u) == 1);
    CHECK(!strcmp(u.obj[0].type, "unidentified") && u.obj[0].p == 42);

    // Motion Tracker and the shapes
    CHECK(parse("{\"running\":\"Motion Tracker\",\"num\":1,\"roi\":[{\"x\":5,\"y\":6,\"w\":7,\"h\":8,\"angle\":12.5,\"area\":56}]}", &u) == 1);
    CHECK(u.nobj == 1 && !strcmp(u.obj[0].type, "motion") && u.obj[0].p == -1);
    CHECK(parse("{\"running\":\"Shape Detector\",\"num\":1,\"shape\":[{\"name\":\"square\",\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"angle\":0,\"area\":9}]}", &u) == 1);
    CHECK(!strcmp(u.obj[0].type, "square"));
    CHECK(parse("{\"running\":\"Shape Matching\",\"num\":1,\"shape\":[{\"name\":\"arrow\",\"max_score\":87,\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"area\":9}]}", &u) == 1);
    CHECK(!strcmp(u.obj[0].type, "arrow") && u.obj[0].p == 87);   // a score out of 100 kept as it is

    // Color Tracker: its blob as a box; Target Tracker: one box at the top level
    CHECK(parse("{\"running\":\"Color Tracker\",\"cx\":320,\"cy\":240,\"r\":50,\"mx\":300,\"my\":250}", &u) == 1);
    CHECK(u.nobj == 1 && !strcmp(u.obj[0].type, "color") && u.obj[0].x == 270 && u.obj[0].y == 190 && u.obj[0].w == 100 && u.obj[0].h == 100);
    CHECK(parse("{\"running\":\"Color Tracker\",\"cx\":0,\"cy\":0,\"r\":0}", &u) == 1);
    CHECK(u.nobj == 0);   // nothing of its colour in view
    CHECK(parse("{\"running\":\"Target Tracker\",\"x\":100,\"y\":110,\"w\":50,\"h\":60}", &u) == 1);
    CHECK(u.nobj == 1 && !strcmp(u.obj[0].type, "target") && u.obj[0].x == 100 && u.obj[0].h == 60 && !u.lane);

    // Online Classifier: the best match and its score
    CHECK(parse("{\"running\":\"Online Classifier\",\"class_num\":2,\"best_match\":\"cup\",\"best_score\":0.93,"
                "\"class\":[{\"name\":\"cup\",\"score\":0.93},{\"name\":\"pen\",\"score\":0.07}]}",
                &u) == 1);
    CHECK(!strcmp(u.txt, "cup") && u.sc == 93 && u.n == 2 && u.nobj == 0);
    CHECK(line(u) == "{\"s\":\"unitv2\",\"fn\":\"Online Classifier\",\"n\":2,\"sc\":93,\"txt\":\"cup\"}");

    // Lane Line Tracker: a point and the slope
    CHECK(parse("{\"running\":\"Lane Line Tracker\",\"x\":320,\"y\":400,\"k\":-0.25}", &u) == 1);
    CHECK(u.lane && u.lx == 320 && u.ly == 400 && u.lk == -0.25f && u.nobj == 0);
    CHECK(line(u) == "{\"s\":\"unitv2\",\"fn\":\"Lane Line Tracker\",\"lx\":320,\"ly\":400,\"lk\":-0.250}");

    // its replies to a switch
    CHECK(parse("{\"msg\":\"function switched to Camera Stream.\"}", &u) == 2);
    CHECK(u.reply == 1 && !strcmp(u.txt, "function switched to Camera Stream."));
    CHECK(line(u) == "{\"s\":\"unitv2\",\"msg\":\"function switched to Camera Stream.\"}");
    CHECK(parse("{\"error\":\"invalid function.\"}", &u) == 2);
    CHECK(line(u) == "{\"s\":\"unitv2\",\"err\":\"invalid function.\"}");

    // not its lines: a Meshtastic message, other JSON, a cut line, junk after it, a function unnamed
    const char *const notIts[] = {
        "Ann: hello there",
        "{\"temp\":21.5}",
        "{\"running\":\"Object Recognition\",\"num\":1,\"obj\":[{\"x\":1",
        "{\"running\":\"Object Recognition\"} trailing",
        "{\"running\":\"\"}",
        "{\"running\":5}",
        "",
        "{",
        "{\"running\":\"Object Recognition\",\"num\":}",
        "{\"running\":\"Audio FFT\",\"deep\":[[[[[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]]]]]}",   // past 16 levels
    };
    for (const char *s : notIts) CHECK(parse(s, &u) == 0);
    CHECK(parse("{\"running\":\"Audio FFT\",\"spectrum\":[[1,2],[3,4]],\"data\":{\"x\":1,\"y\":[true,false,null]}}", &u) == 1);
    CHECK(!strcmp(u.fn, "Audio FFT") && u.nobj == 0 && !u.lane);   // an "x" inside another object is no box

    // however much it found, the compact line is whole JSON in a link packet; the count stays true
    {
        std::string s = "{\"running\":\"Object Recognition\",\"num\":40,\"obj\":[";
        for (int i = 0; i < 40; i++) {
            if (i) s += ",";
            s += "{\"prob\":0.5,\"x\":" + std::to_string(i * 10) + ",\"y\":1,\"w\":600,\"h\":400,\"type\":\"a long name for a thing\"}";
        }
        s += "]}";
        CHECK(parse(s, &u) == 1);
        CHECK(u.n == 40 && u.nobj == UV2_MAX_OBJ);
        CHECK(!strcmp(u.obj[0].type, "a long name for")); // 15 bytes kept
        for (int cap = 40; cap <= CAP; cap++) {
            std::string l = line(u, cap);
            if (l.empty()) continue;
            CHECK((int)l.size() < cap && json_ok(l));
        }
        std::string l = line(u);
        CHECK(l.find("\"n\":40") != std::string::npos && l.find("\"o\":[[") != std::string::npos);
    }
    // a line that does not fit even the function's name: none
    CHECK(parse("{\"running\":\"Object Recognition\"}", &u) == 1);
    CHECK(line(u, 20).empty());

    // junk bytes never read past the line, never crash
    {
        uint32_t seed = 7;
        char buf[200];
        int ones = 0;
        for (int t = 0; t < 20000; t++) {
            int n = 0;
            const char *alpha = "{}[]\":,0123456789.-eE\\ urningxywhk\x80\xC3";
            int an = (int)strlen(alpha);
            seed = seed * 1103515245u + 12345u;
            int len = (int)((seed >> 8) % 120);
            for (; n < len; n++) {
                seed = seed * 1103515245u + 12345u;
                buf[n] = alpha[(seed >> 8) % (uint32_t)an];
            }
            int r = uv2_parse(buf, n, &u);
            if (r) {
                ones++;
                std::string l = line(u);
                CHECK(l.empty() || json_ok(l));
            }
        }
        (void)ones;
    }

    // the switch: Object Recognition with its model, the others with an empty argument
    {
        char out[128];
        int n = uv2_cmd("Object Recognition", out, sizeof out);
        CHECK(std::string(out, (size_t)n) == "{\"function\":\"Object Recognition\",\"args\":[\"nanodet_80class\"]}\n");
        n = uv2_cmd("Camera Stream", out, sizeof out);
        CHECK(std::string(out, (size_t)n) == "{\"function\":\"Camera Stream\",\"args\":\"\"}\n");
        CHECK(uv2_cmd("Camera Stream", out, 20) == 0);
    }

    // the picker: thirteen functions, each label in words of 8 letters at most (a 75 px button at
    // size 2 holds 8), each function's name as short as the firmware keeps it (uv2_t.fn)
    CHECK(UV2_NFNS == 13);
    for (int i = 0; i < UV2_NFNS; i++) {
        const char *l = k_uv2_fns[i].label;
        int word = 0, longest = 0;
        for (const char *p = l;; p++) {
            if (!*p || *p == ' ') {
                if (word > longest) longest = word;
                word = 0;
                if (!*p) break;
            } else {
                word++;
            }
        }
        CHECK(longest <= 8);
        CHECK(strlen(k_uv2_fns[i].fn) < sizeof u.fn);
        CHECK(!strcmp(uv2_label(k_uv2_fns[i].fn), l));
    }
    CHECK(!strcmp(uv2_label("Something Else"), "Something Else"));

    // the UnitV's V-Function lines (uv_parse): its FUNC, numbered results scaled to 640 x 480, a code's
    // payload, the target tracker's top-level box, the line tracker's angle; junk before the brace
    // passed over (M5's own host example strips it); a UnitV2's line is not one of them, nor the reverse
    auto vparse = [&](const std::string &x) { return uv_parse(x.data(), (int)x.size(), &u); };
    CHECK(vparse("{\"FUNC\":\"FACE DETECT\",\"count\":1,\"0\":{\"x\":40,\"y\":30,\"w\":60,\"h\":80,\"value\":0.859508,\"classid\":0,"
                 "\"index\":0,\"objnum\":1}}") == 1);
    CHECK(!strcmp(u.fn, "FACE DETECT") && u.n == 1 && u.nobj == 1);
    CHECK(!strcmp(u.obj[0].type, "face") && u.obj[0].p == 86 && u.obj[0].x == 80 && u.obj[0].y == 60 && u.obj[0].w == 120 &&
          u.obj[0].h == 160);
    CHECK(line(u) == "{\"s\":\"unitv2\",\"fn\":\"FACE DETECT\",\"n\":1,\"o\":[[\"face\",86,80,60,120,160]]}");
    CHECK(vparse("\x01\x02{\"FUNC\":\"FIND QRCODE\",\"count\":1,\"0\":{\"x\":10,\"y\":12,\"w\":50,\"h\":50,\"payload\":\"m5stack\","
                 "\"version\":1,\"ecc_level\":1,\"mask\":2,\"data_type\":4,\"eci\":0}}") == 1);
    CHECK(!strcmp(u.obj[0].type, "QR") && !strcmp(u.txt, "m5stack"));
    CHECK(vparse("{\"FUNC\":\"MOTION DETECT V1.0\",\"DIFF TOTAL\":1234,\"DIFF MAX\":99,\"TOTAL\":2,\"0\":{\"x\":1,\"y\":2,\"w\":3,\"h\":4,"
                 "\"area\":12},\"1\":{\"x\":5,\"y\":6,\"w\":7,\"h\":8,\"area\":56}}") == 1);
    CHECK(u.n == 2 && u.nobj == 2 && !strcmp(u.obj[1].type, "motion") && u.obj[1].x == 10);
    CHECK(vparse("{\"FUNC\":\"TARGET TRACKER V1.0\",\"x\":100,\"y\":50,\"w\":20,\"h\":30}") == 1);
    CHECK(u.nobj == 1 && !strcmp(u.obj[0].type, "target") && u.obj[0].x == 200 && u.obj[0].h == 60);
    CHECK(vparse("{\"FUNC\":\"FIND APRILTAG\",\"count\":1,\"0\":{\"x\":1,\"y\":1,\"w\":9,\"h\":9,\"id\":17,\"family\":16}}") == 1);
    CHECK(!strcmp(u.obj[0].type, "tag 17"));
    CHECK(vparse("{\"FUNC\":\"LINE TRACKER V1.0\",\"angle\":-12.4}") == 1);
    CHECK(!strcmp(u.txt, "angle -12") && !u.nobj);
    CHECK(vparse("{\"running\":\"Face Detector\",\"num\":0,\"face\":[]}") == 0);
    CHECK(parse("{\"FUNC\":\"FACE DETECT\",\"count\":0}", &u) == 0);
    CHECK(vparse("{\"FUNC\":\"FACE DETECT\",\"count\":0") == 0);   // cut short
    CHECK(vparse("Hi there") == 0);

    printf("unitv2: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
