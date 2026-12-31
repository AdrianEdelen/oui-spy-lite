#pragma once
// freedriver_ask_test: the little of ArduinoJson that freedriver.cpp uses, but read and written for real (one
// flat object of strings and numbers), so the display hears the lines the C5's own code makes
// (netcheck_core.h) and the test can read what the phone is told.
#include <Arduino.h>

#include <string>
#include <type_traits>
#include <utility>
#include <vector>

struct JsonRaw {
    std::string text;
};
inline JsonRaw serialized(const String &s) { return JsonRaw{ s.c_str() }; }

class JsonDocument {
    struct Val {
        bool str = false, num = false;
        std::string s;                            /* the text, or the number as it is written */
    };
    std::vector<std::pair<std::string, Val>> f;   /* in the order they were set */

public:
    const Val *find(const char *k) const
    {
        for (const auto &p : f)
            if (p.first == k) return &p.second;
        return nullptr;
    }
    void put(const std::string &k, bool str, const std::string &s)
    {
        Val v;
        v.str = str;
        v.num = !str;
        v.s = s;
        for (auto &p : f)
            if (p.first == k) {
                p.second = v;
                return;
            }
        f.emplace_back(k, v);
    }

    class Ref {
        JsonDocument &d;
        const char *k;

    public:
        Ref(JsonDocument &d_, const char *k_) : d(d_), k(k_) {}
        void operator=(const char *s) { d.put(k, true, s ? s : ""); }
        void operator=(const JsonRaw &r) { d.put(k, false, r.text); }
        template <class T, class = std::enable_if_t<std::is_arithmetic<T>::value>> void operator=(T v)
        {
            d.put(k, false, std::is_integral<T>::value ? std::to_string((long long)v) : std::to_string((double)v));
        }
        const char *operator|(const char *dflt) const   /* a string there, else dflt */
        {
            const Val *v = d.find(k);
            return v && v->str ? v->s.c_str() : dflt;
        }
        template <class T, class = std::enable_if_t<std::is_integral<T>::value>> T operator|(T dflt) const
        {
            const Val *v = d.find(k);                /* a whole number there that T holds, else dflt */
            if (!v || !v->num || v->s.find_first_of(".eE") != std::string::npos) return dflt;
            const long long x = atoll(v->s.c_str());
            return (long long)(T)x == x ? (T)x : dflt;
        }
    };
    Ref operator[](const char *k) { return Ref(*this, k); }

    std::string text() const
    {
        std::string o = "{";
        for (const auto &p : f) {
            if (o.size() > 1) o += ',';
            o += quote(p.first) + ":" + (p.second.str ? quote(p.second.s) : p.second.s);
        }
        return o + "}";
    }

    bool parse(const char *p, size_t n)              /* true: a whole flat object, and nothing after it */
    {
        f.clear();
        const char *e = p + n;
        auto ws = [&] { while (p < e && isspace((unsigned char)*p)) ++p; };
        auto eat = [&](char c) { ws(); return p < e && *p == c ? (++p, true) : false; };
        auto str = [&](std::string &o) {
            if (!eat('"')) return false;
            for (o.clear(); p < e && *p != '"'; ++p) {
                if ((unsigned char)*p < 0x20) return false;
                if (*p != '\\') { o += *p; continue; }
                if (++p >= e) return false;
                if (*p == 'u') return false;         /* (nothing here sends one) */
                o += *p == 'n' ? '\n' : *p == 't' ? '\t' : *p == 'r' ? '\r' : *p;
            }
            return p < e && *p++ == '"';
        };
        if (!eat('{')) return false;
        if (eat('}')) return ws(), p == e;
        do {
            std::string k, v;
            ws();
            if (!str(k) || !eat(':')) return false;
            ws();
            if (p < e && *p == '"') {
                if (!str(v)) return false;
                put(k, true, v);
            } else {
                while (p < e && (isdigit((unsigned char)*p) || strchr("+-.eE", *p))) v += *p++;
                if (v.empty()) return false;
                put(k, false, v);
            }
        } while (eat(','));
        if (!eat('}')) return false;
        ws();
        return p == e;
    }

private:
    static std::string quote(const std::string &s)
    {
        std::string o = "\"";
        for (char c : s) {
            if (c == '"' || c == '\\') o += '\\';
            o += c;
        }
        return o + "\"";
    }
};

struct DeserializationError {
    bool err;
    operator bool() const { return err; }
};
inline DeserializationError deserializeJson(JsonDocument &d, const char *p, size_t n) { return { !d.parse(p, n) }; }
inline size_t serializeJson(const JsonDocument &d, char *out, size_t cap)
{
    const std::string t = d.text();
    const size_t n = t.size() < cap ? t.size() : cap ? cap - 1 : 0;   /* cut short when it does not fit, as the real one */
    memcpy(out, t.data(), n);
    if (cap) out[n] = 0;
    return n;
}
