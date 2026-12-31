// Host test of the Detector's device names (lib/blue_modes/src/raw/detector.cpp, the code the
// Recon and the OUI SPY run; run_tests.sh takes its normalizeMACAddress and its Device Alias
// Functions out of the file as they are, into det_alias_block.inc) against a Preferences that
// keeps what is put: at most DET_ALIASES_MAX names, a new one past them refused with nothing
// changed, a name changed or cleared always taken (by any way of writing its MAC), a name cleared
// giving its NVS keys back, a list from before the cap kept whole, and the list read back as saved.
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

/* ------------------------------------------------------- what the Detector's code uses */
class String {
public:
    String() {}
    String(const char *c) : s(c ? c : "") {}
    String(const std::string &x) : s(x) {}
    String(int v) : s(std::to_string(v)) {}
    String(unsigned v) : s(std::to_string(v)) {}
    String(long v) : s(std::to_string(v)) {}
    String(unsigned long v) : s(std::to_string(v)) {}
    unsigned length() const { return (unsigned)s.size(); }
    const char *c_str() const { return s.c_str(); }
    bool equals(const String &o) const { return s == o.s; }
    bool operator==(const String &o) const { return s == o.s; }
    String operator+(const String &o) const { return String(s + o.s); }
    String operator+(const char *o) const { return String(s + o); }
    friend String operator+(const char *a, const String &b) { return String(std::string(a) + b.s); }
    void toLowerCase()
    {
        for (char &c : s) c = (char)tolower((unsigned char)c);
    }
    void replace(const char *from, const char *to)
    {
        std::string f(from), t(to), o;
        if (f.empty()) return;
        for (size_t i = 0; i < s.size();) {
            if (s.compare(i, f.size(), f) == 0) {
                o += t;
                i += f.size();
            } else
                o += s[i++];
        }
        s = o;
    }

private:
    std::string s;
};

/* NVS as it would hold the namespace: every key put stays until removed. */
static std::map<std::string, std::string> nvs_str;
static std::map<std::string, int> nvs_int;
static int nvs_open, nvs_writes;

class Preferences {
public:
    bool begin(const char *ns, bool ro = false)
    {
        if (strcmp(ns, "ouispy")) return false;
        nvs_open++;
        readonly = ro;
        return true;
    }
    void end() { nvs_open--; }
    int getInt(const char *k, int d = 0)
    {
        auto it = nvs_int.find(k);
        return it == nvs_int.end() ? d : it->second;
    }
    size_t putInt(const char *k, int v)
    {
        if (readonly) return 0;
        nvs_writes++;
        nvs_int[k] = v;
        return 4;
    }
    String getString(const char *k, const String &d = String())
    {
        auto it = nvs_str.find(k);
        return it == nvs_str.end() ? d : String(it->second);
    }
    size_t putString(const char *k, const String &v)
    {
        if (readonly) return 0;
        if (strlen(k) > 15) {                     /* NVS keys are 15 characters at most */
            printf("FAIL key over 15 characters: %s\n", k);
            return 0;
        }
        nvs_writes++;
        nvs_str[k] = v.c_str();
        return v.length();
    }
    bool remove(const char *k)
    {
        if (readonly) return false;
        nvs_writes++;
        return nvs_str.erase(k) + nvs_int.erase(k) > 0;
    }

private:
    bool readonly = false;
};

static struct {
    void println(const String &) {}
} Serial;
static bool serial_on;
static bool isSerialConnected() { return serial_on; }

struct DeviceAlias {
    String macAddress;
    String alias;
};
static Preferences preferences;
static std::vector<DeviceAlias> deviceAliases;

#include "det_alias_block.inc"

/* ------------------------------------------------------------------------ the checks */
static int checks, fails;
#define CHECK(c, ...)                                  \
    do {                                               \
        checks++;                                      \
        if (!(c)) {                                    \
            fails++;                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                       \
            printf("\n");                              \
        }                                              \
    } while (0)

static String mac_of(int i, bool upper_dashes = false)
{
    char b[18];
    snprintf(b, sizeof b, upper_dashes ? "AA-BB-CC-00-%02X-%02X" : "aa:bb:cc:00:%02x:%02x", i >> 8, i & 0xff);
    return String(b);
}

static String name_of(int i)
{
    char b[24];
    snprintf(b, sizeof b, "device %d", i);
    return String(b);
}

static void reset(void)
{
    nvs_str.clear();
    nvs_int.clear();
    nvs_open = nvs_writes = 0;
    deviceAliases.clear();
}

/* What a phone's naming does (det_alias, mode_detector.cpp): set, then save if taken. */
static bool name(const String &mac, const String &n)
{
    if (!setDeviceAlias(mac, n)) return false;
    saveDeviceAliases();
    return true;
}

/* The NVS keys that are the names' own, past index n: none may be left. */
static int keys_from(int n)
{
    int k = 0;
    for (auto &e : nvs_str) {
        int i;
        if (sscanf(e.first.c_str(), "alias_mac_%d", &i) == 1 && i >= n) k++;
        if (sscanf(e.first.c_str(), "alias_name_%d", &i) == 1 && i >= n) k++;
    }
    return k;
}

static void reload(void)
{
    deviceAliases.clear();
    loadDeviceAliases();
}

static void t_cap(void)
{
    reset();
    for (int i = 0; i < DET_ALIASES_MAX; i++) CHECK(name(mac_of(i), name_of(i)), "name %d of %d refused", i, DET_ALIASES_MAX);
    CHECK(deviceAliases.size() == DET_ALIASES_MAX, "%zu names kept", deviceAliases.size());
    int writes = nvs_writes;
    CHECK(!name(mac_of(DET_ALIASES_MAX), String("one too many")), "a name past the cap taken");
    CHECK(deviceAliases.size() == DET_ALIASES_MAX, "the list grew past the cap: %zu", deviceAliases.size());
    CHECK(nvs_writes == writes, "a refused name wrote NVS");
    CHECK(getDeviceAlias(mac_of(DET_ALIASES_MAX)).length() == 0, "the refused name is there");
    CHECK(nvs_int["aliasCount"] == DET_ALIASES_MAX, "aliasCount %d", nvs_int["aliasCount"]);
    CHECK(keys_from(DET_ALIASES_MAX) == 0, "keys past the cap");

    /* full: a name changed is taken, by its own MAC or the same MAC written another way */
    CHECK(name(mac_of(5), String("renamed")), "a rename at the cap refused");
    CHECK(getDeviceAlias(mac_of(5)) == String("renamed"), "the rename did not take");
    CHECK(name(mac_of(6, true), String("renamed too")), "a rename by AA-BB-.. refused at the cap");
    CHECK(getDeviceAlias(mac_of(6)) == String("renamed too"), "the dashed rename did not take");
    CHECK(deviceAliases.size() == DET_ALIASES_MAX, "a rename added a name: %zu", deviceAliases.size());

    /* a name cleared makes room for one new name, and only one */
    CHECK(name(mac_of(7), String("")), "clearing a name refused");
    CHECK(getDeviceAlias(mac_of(7)).length() == 0, "the cleared name is still there");
    CHECK(deviceAliases.size() == DET_ALIASES_MAX - 1, "%zu after clearing one", deviceAliases.size());
    CHECK(keys_from(DET_ALIASES_MAX - 1) == 0, "the cleared name's keys stayed: %d", keys_from(DET_ALIASES_MAX - 1));
    CHECK(name(mac_of(100), String("new")), "a new name after one cleared refused");
    CHECK(!name(mac_of(101), String("newer")), "a second new name taken past the cap");
    CHECK(getDeviceAlias(mac_of(100)) == String("new"), "the new name is not there");

    /* clearing a name nobody has, or naming nothing, changes nothing */
    CHECK(name(mac_of(200), String("")), "clearing an unnamed MAC refused");
    CHECK(deviceAliases.size() == DET_ALIASES_MAX, "%zu after clearing an unnamed MAC", deviceAliases.size());
}

static void t_keys_back(void)
{
    reset();
    for (int i = 0; i < 10; i++) name(mac_of(i), name_of(i));
    CHECK(keys_from(0) == 20, "%d keys for 10 names", keys_from(0));
    for (int i = 0; i < 10; i += 2) name(mac_of(i), String(""));
    CHECK(deviceAliases.size() == 5, "%zu after clearing 5 of 10", deviceAliases.size());
    CHECK(keys_from(0) == 10, "%d keys for 5 names (the cleared ones' kept)", keys_from(0));
    CHECK(keys_from(5) == 0, "%d keys past the 5 names", keys_from(5));
    reload();
    CHECK(deviceAliases.size() == 5, "%zu read back", deviceAliases.size());
    for (int i = 0; i < 10; i++) {
        String want = (i & 1) ? name_of(i) : String("");
        CHECK(getDeviceAlias(mac_of(i)) == want, "device %d read back as '%s'", i, getDeviceAlias(mac_of(i)).c_str());
    }
    for (int i = 1; i < 10; i += 2) name(mac_of(i), String(""));
    CHECK(deviceAliases.empty() && keys_from(0) == 0, "%zu names, %d keys after clearing all", deviceAliases.size(), keys_from(0));
    CHECK(nvs_int["aliasCount"] == 0, "aliasCount %d after clearing all", nvs_int["aliasCount"]);
    CHECK(nvs_open == 0, "NVS left open %d", nvs_open);
}

/* A board named past the cap before it came keeps every name; new ones wait for room. */
static void t_older_list(void)
{
    reset();
    const int old_n = DET_ALIASES_MAX + 8;
    for (int i = 0; i < old_n; i++) {
        char k[16];
        snprintf(k, sizeof k, "alias_mac_%d", i);
        nvs_str[k] = mac_of(i).c_str();
        snprintf(k, sizeof k, "alias_name_%d", i);
        nvs_str[k] = name_of(i).c_str();
    }
    nvs_int["aliasCount"] = old_n;
    reload();
    CHECK(deviceAliases.size() == (size_t)old_n, "%zu of %d older names read", deviceAliases.size(), old_n);
    CHECK(getDeviceAlias(mac_of(old_n - 1)) == name_of(old_n - 1), "the last older name lost");
    CHECK(!name(mac_of(500), String("new")), "a new name taken over an older full list");
    CHECK(name(mac_of(3), String("renamed")), "a rename on an older full list refused");
    for (int i = 0; i < 8; i++) CHECK(name(mac_of(i), String("")), "clearing older name %d refused", i);
    CHECK(deviceAliases.size() == DET_ALIASES_MAX, "%zu after clearing 8", deviceAliases.size());
    CHECK(keys_from(DET_ALIASES_MAX) == 0, "%d older keys left past the list", keys_from(DET_ALIASES_MAX));
    CHECK(!name(mac_of(500), String("new")), "a new name taken at exactly the cap");
    CHECK(name(mac_of(8), String("")), "clearing one more refused");
    CHECK(name(mac_of(500), String("new")), "a new name refused with room");
    reload();
    CHECK(deviceAliases.size() == DET_ALIASES_MAX, "%zu read back", deviceAliases.size());
    CHECK(getDeviceAlias(mac_of(500)) == String("new") && getDeviceAlias(mac_of(3)).length() == 0 &&
              getDeviceAlias(mac_of(9)) == name_of(9),
          "the list read back is not the list saved");
}

/* The serial notes take the same path either way. */
static void t_serial(void)
{
    reset();
    serial_on = true;
    CHECK(name(mac_of(1), String("x")), "naming with the console open refused");
    reload();
    CHECK(getDeviceAlias(mac_of(1)) == String("x"), "lost with the console open");
    serial_on = false;
}

int main()
{
    t_cap();
    t_keys_back();
    t_older_list();
    t_serial();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
