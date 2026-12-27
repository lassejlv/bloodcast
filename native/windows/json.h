#pragma once
#include "launcher.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <utility>
#include <vector>

inline std::wstring widen(const char *text, size_t len) {
    if (!len || len > INT_MAX) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, text, (int)len, nullptr, 0);
    std::wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, text, (int)len, &out[0], n);
    return out;
}

inline std::string narrow(const std::wstring &text) {
    if (text.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), &out[0], n, nullptr, nullptr);
    return out;
}

// What the bridge sends. Missing fields read as an empty value, so lookups can be chained.
struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    double number = 0;
    std::wstring text;
    std::vector<Json> items;
    std::vector<std::pair<std::wstring, Json>> fields;

    static const Json &none() { static const Json empty; return empty; }
    const Json &operator[](const wchar_t *name) const {
        for (auto &field : fields) if (field.first == name) return field.second;
        return none();
    }
    const Json &at(size_t i) const { return i < items.size() ? items[i] : none(); }
    size_t size() const { return items.size(); }
    bool is(const wchar_t *value) const { return kind == String && text == value; }
    explicit operator bool() const { return kind == Bool || kind == Number ? number != 0 : kind == String ? !text.empty() : kind != Null; }
    bool operator==(const Json &other) const {
        return kind == other.kind && number == other.number && text == other.text && items == other.items && fields == other.fields;
    }
};

class JsonReader {
    const char *at, *end;
    bool good = true;

    void space() { while (at < end && (*at == ' ' || *at == '\n' || *at == '\r' || *at == '\t')) ++at; }
    bool take(char c) { space(); if (at < end && *at == c) { ++at; return true; } return false; }
    bool word(const char *text) {
        size_t n = strlen(text);
        if ((size_t)(end - at) < n || memcmp(at, text, n)) return false;
        at += n;
        return true;
    }
    std::wstring string() {
        std::string raw;
        std::wstring out;
        auto flush = [&] { out += widen(raw.data(), raw.size()); raw.clear(); };
        while (at < end && *at != '"') {
            if (*at != '\\') { raw += *at++; continue; }
            if (++at >= end) break;
            char c = *at++;
            switch (c) {
            case 'n': raw += '\n'; break;
            case 't': raw += '\t'; break;
            case 'r': raw += '\r'; break;
            case 'b': raw += '\b'; break;
            case 'f': raw += '\f'; break;
            case 'u': {
                if (end - at < 4) { good = false; return out; }
                char hex[5] = {at[0], at[1], at[2], at[3], 0};
                at += 4;
                flush();
                out += (wchar_t)strtoul(hex, nullptr, 16);
                break;
            }
            default: raw += c;
            }
        }
        if (at >= end) good = false;
        else ++at;
        flush();
        return out;
    }
    Json value(int depth) {
        Json out;
        space();
        if (at >= end || depth > 200) { good = false; return out; }
        if (take('{')) {
            out.kind = Json::Object;
            if (take('}')) return out;
            do {
                space();
                if (at >= end || *at++ != '"') { good = false; return out; }
                std::wstring name = string();
                if (!take(':')) { good = false; return out; }
                out.fields.emplace_back(std::move(name), value(depth + 1));
            } while (good && take(','));
            if (!take('}')) good = false;
        } else if (take('[')) {
            out.kind = Json::Array;
            if (take(']')) return out;
            do out.items.push_back(value(depth + 1)); while (good && take(','));
            if (!take(']')) good = false;
        } else if (*at == '"') {
            ++at;
            out.kind = Json::String;
            out.text = string();
        } else if (word("true")) { out.kind = Json::Bool; out.number = 1; }
        else if (word("false")) out.kind = Json::Bool;
        else if (!word("null")) {
            std::string digits;
            while (at < end && strchr("+-0123456789.eE", *at)) digits += *at++;
            char *stop = nullptr;
            out.kind = Json::Number;
            out.number = strtod(digits.c_str(), &stop);
            if (digits.empty() || *stop) good = false;
        }
        return out;
    }

public:
    JsonReader(const void *data, size_t len) : at((const char *)data), end(at + len) {}
    Json read() { Json out = value(0); return good ? out : Json(); }
};

inline std::wstring quoted(const std::wstring &text) {
    std::wstring out = L"\"";
    for (wchar_t c : text) {
        if (c == L'"' || c == L'\\') { out += L'\\'; out += c; }
        else if (c < 32) { wchar_t code[8]; swprintf(code, 8, L"\\u%04x", c); out += code; }
        else out += c;
    }
    return out + L"\"";
}
