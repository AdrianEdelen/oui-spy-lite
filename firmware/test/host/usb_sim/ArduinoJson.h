/* usb_sim: of ArduinoJson, reading a document: what sdr_link.cpp does with the C5's status, and the tests with the
 * Recon's own lines (one that is not JSON is an error here). */
#pragma once
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

struct JsonNode {
    char k = 0;                                     /* n a number, s a string, b true or false, o an object, a a list, 0 null */
    double n = 0;
    std::string s;
    std::map<std::string, JsonNode> o;
    std::vector<JsonNode> a;
};

class JsonVariant {
public:
    JsonVariant(const JsonNode *q = nullptr) : p(q) {}
    JsonVariant operator[](const char *key) const
    {
        if (!p || p->k != 'o') return JsonVariant();
        auto i = p->o.find(key);
        return i == p->o.end() ? JsonVariant() : JsonVariant(&i->second);
    }
    JsonVariant operator[](int i) const { return p && p->k == 'a' && i >= 0 && i < (int)p->a.size() ? JsonVariant(&p->a[(size_t)i]) : JsonVariant(); }
    int operator|(int d) const { return p && p->k == 'n' ? (int)p->n : d; }
    double operator|(double d) const { return p && p->k == 'n' ? p->n : d; }
    const char *operator|(const char *d) const { return p && p->k == 's' ? p->s.c_str() : d; }
    bool isNull() const { return !p || !p->k; }
    size_t size() const { return !p ? 0 : p->k == 'a' ? p->a.size() : p->o.size(); }

protected:
    const JsonNode *p;
};

class JsonDocument : public JsonVariant {
public:
    JsonDocument() { p = &root; }
    JsonDocument(const JsonDocument &) = delete;
    JsonNode root;
};

struct DeserializationError {
    bool err;
    operator bool() const { return err; }
};

static inline bool json_node(const char *&t, JsonNode *n)
{
    auto blank = [&] { while (*t == ' ') t++; };
    blank();
    if (*t == '{' || *t == '[') {
        const char end = *t == '{' ? '}' : ']';
        n->k = *t++ == '{' ? 'o' : 'a';
        for (blank(); *t != end;) {
            std::string key;
            if (n->k == 'o') {
                JsonNode name;
                if (*t != '"' || !json_node(t, &name)) return false;
                blank();
                if (*t++ != ':' || n->o.count(name.s)) return false;     /* a name twice is a fault of ours */
                key = name.s;
            } else {
                n->a.push_back(JsonNode());
            }
            if (!json_node(t, n->k == 'o' ? &n->o[key] : &n->a.back())) return false;
            blank();
            if (*t == ',') {
                t++;
                blank();
                if (*t == end) return false;
            } else if (*t != end) {
                return false;
            }
        }
        t++;
        return true;
    }
    if (*t == '"') {
        n->k = 's';
        for (t++; *t != '"'; ++t) {
            if ((unsigned char)*t < 0x20) return false;
            if (*t == '\\' && !*++t) return false;
            n->s += *t;
        }
        t++;
        return true;
    }
    if (!strncmp(t, "true", 4) || !strncmp(t, "null", 4)) {
        n->k = *t == 't' ? 'b' : 0;
        n->n = *t == 't';
        t += 4;
        return true;
    }
    if (!strncmp(t, "false", 5)) {
        n->k = 'b';
        t += 5;
        return true;
    }
    char *e;
    n->n = strtod(t, &e);
    if (e == t) return false;
    n->k = 'n';
    t = e;
    return true;
}

static inline DeserializationError deserializeJson(JsonDocument &d, const char *t)
{
    d.root = JsonNode();
    const bool ok = json_node(t, &d.root);
    while (*t == ' ' || *t == '\r' || *t == '\n') t++;
    return DeserializationError{ !ok || *t };
}
