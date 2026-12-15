#pragma once
// A small JSON reader: enough for glTF. Parse errors give a null value.
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    static Json parse(const std::string& text) {
        size_t position = 0;
        Json value;
        if (!parseValue(text, position, value)) return Json();
        return value;
    }

    Type type() const { return kind; }
    bool isNull() const { return kind == Type::Null; }
    bool has(const std::string& key) const { return kind == Type::Object && object.count(key) != 0; }

    const Json& operator[](const std::string& key) const {
        if (kind != Type::Object) return null();
        const auto it = object.find(key);
        return it != object.end() ? it->second : null();
    }
    const Json& operator[](const size_t index) const {
        return kind == Type::Array && index < array.size() ? array[index] : null();
    }
    size_t size() const { return kind == Type::Array ? array.size() : kind == Type::Object ? object.size() : 0; }

    double number(const double fallback = 0.0) const { return kind == Type::Number ? numberValue : fallback; }
    int integer(const int fallback = 0) const { return kind == Type::Number ? static_cast<int>(numberValue) : fallback; }
    const std::string& string() const { return stringValue; }
    bool boolean(const bool fallback = false) const { return kind == Type::Bool ? boolValue : fallback; }
    const std::vector<Json>& items() const { return array; }

private:
    Type kind = Type::Null;
    bool boolValue = false;
    double numberValue = 0.0;
    std::string stringValue;
    std::vector<Json> array;
    std::map<std::string, Json> object;

    static const Json& null() {
        static const Json empty;
        return empty;
    }

    static void skipSpace(const std::string& t, size_t& p) {
        while (p < t.size() && (t[p] == ' ' || t[p] == '\n' || t[p] == '\r' || t[p] == '\t')) ++p;
    }

    static bool parseString(const std::string& t, size_t& p, std::string& out) {
        if (p >= t.size() || t[p] != '"') return false;
        ++p;
        out.clear();
        while (p < t.size() && t[p] != '"') {
            char c = t[p++];
            if (c == '\\' && p < t.size()) {
                const char e = t[p++];
                switch (e) {
                    case 'n': c = '\n'; break;
                    case 't': c = '\t'; break;
                    case 'r': c = '\r'; break;
                    case 'b': c = '\b'; break;
                    case 'f': c = '\f'; break;
                    case 'u': // keeps ASCII, other characters become '?'
                        if (p + 4 > t.size()) return false;
                        c = static_cast<char>(std::strtol(t.substr(p, 4).c_str(), nullptr, 16));
                        if (static_cast<unsigned char>(c) > 127) c = '?';
                        p += 4;
                        break;
                    default: c = e; break;
                }
            }
            out += c;
        }
        if (p >= t.size()) return false;
        ++p;
        return true;
    }

    static bool parseValue(const std::string& t, size_t& p, Json& out) {
        skipSpace(t, p);
        if (p >= t.size()) return false;
        const char c = t[p];
        if (c == '{') {
            out.kind = Type::Object;
            ++p;
            skipSpace(t, p);
            if (p < t.size() && t[p] == '}') { ++p; return true; }
            while (true) {
                skipSpace(t, p);
                std::string key;
                if (!parseString(t, p, key)) return false;
                skipSpace(t, p);
                if (p >= t.size() || t[p] != ':') return false;
                ++p;
                Json value;
                if (!parseValue(t, p, value)) return false;
                out.object.emplace(std::move(key), std::move(value));
                skipSpace(t, p);
                if (p < t.size() && t[p] == ',') { ++p; continue; }
                if (p < t.size() && t[p] == '}') { ++p; return true; }
                return false;
            }
        }
        if (c == '[') {
            out.kind = Type::Array;
            ++p;
            skipSpace(t, p);
            if (p < t.size() && t[p] == ']') { ++p; return true; }
            while (true) {
                Json value;
                if (!parseValue(t, p, value)) return false;
                out.array.push_back(std::move(value));
                skipSpace(t, p);
                if (p < t.size() && t[p] == ',') { ++p; continue; }
                if (p < t.size() && t[p] == ']') { ++p; return true; }
                return false;
            }
        }
        if (c == '"') {
            out.kind = Type::String;
            return parseString(t, p, out.stringValue);
        }
        if (t.compare(p, 4, "true") == 0) { out.kind = Type::Bool; out.boolValue = true; p += 4; return true; }
        if (t.compare(p, 5, "false") == 0) { out.kind = Type::Bool; out.boolValue = false; p += 5; return true; }
        if (t.compare(p, 4, "null") == 0) { out.kind = Type::Null; p += 4; return true; }
        char* end = nullptr;
        out.numberValue = std::strtod(t.c_str() + p, &end);
        if (end == t.c_str() + p) return false;
        out.kind = Type::Number;
        p = static_cast<size_t>(end - t.c_str());
        return true;
    }
};
