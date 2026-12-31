#pragma once
#include "Arduino.h"
// Enough of ArduinoJson for the screen code to compile (test/host/back_walk): nothing parses.
class JsonVariant {
public:
    template <class T> T as() const { return T(); }
    template <class T> bool is() const { return false; }
    JsonVariant operator[](const char *) const { return JsonVariant(); }
    JsonVariant operator[](int) const { return JsonVariant(); }
    template <class T> JsonVariant &operator=(const T &) { return *this; }
    template <class T> operator T() const { return T(); }
    template <class T> T operator|(const T &d) const { return d; }
    const char *operator|(const char *d) const { return d; }
    bool isNull() const { return true; }
    size_t size() const { return 0; }
};
class JsonObject : public JsonVariant {};
class JsonArray : public JsonVariant {
public:
    template <class T> bool add(const T &) { return true; }
    JsonVariant *begin() const { return nullptr; }
    JsonVariant *end() const { return nullptr; }
};
class JsonDocument : public JsonVariant {
public:
    JsonDocument() {}
    void clear() {}
    template <class T> T to() { return T(); }
    JsonVariant operator[](const char *) const { return JsonVariant(); }
};
struct DeserializationError { bool err = true; operator bool() const { return err; } const char *c_str() const { return "stub"; } };
template <class... A> DeserializationError deserializeJson(A &&...) { return DeserializationError(); }
template <class... A> size_t serializeJson(A &&...) { return 0; }
inline String serialized(const String &s) { return s; }
