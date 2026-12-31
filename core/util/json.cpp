#include "json.h"

#include <cstdlib>
#include <cstring>

namespace emu {
namespace {

struct Parser {
    const std::string& s;
    size_t at = 0;
    std::string error;
    int depth = 0;

    void space() { while (at < s.size() && std::strchr(" \t\r\n", s[at])) at++; }
    bool fail(const char* what) {
        if (error.empty()) error = std::string(what) + " at character " + std::to_string(at + 1);
        return false;
    }
    bool take(char c) {
        space();
        if (at < s.size() && s[at] == c) { at++; return true; }
        return false;
    }
    bool word(const char* w) {
        const size_t n = std::strlen(w);
        if (s.compare(at, n, w) != 0) return fail("unknown word");
        at += n;
        return true;
    }
    bool text(std::string& out) {
        if (!take('"')) return fail("expected a string");
        while (at < s.size() && s[at] != '"') {
            char c = s[at++];
            if (c == '\\' && at < s.size()) {
                c = s[at++];
                if (c == 'n') c = '\n';
                else if (c == 't') c = '\t';
                else if (c == 'u') return fail("\\u is not supported");
            }
            out += c;
        }
        return at < s.size() ? (at++, true) : fail("string without end");
    }
    bool value(Json& v) {
        if (++depth > 32) return fail("nested too deeply");
        space();
        if (at >= s.size()) return fail("unexpected end");
        const char c = s[at];
        bool ok = true;
        if (c == '{') {
            v.type = Json::Object;
            at++;
            if (!take('}')) do {
                std::string key;
                ok = text(key) && (take(':') || fail("expected ':'")) && value(v.object[key]);
            } while (ok && take(','));
            if (ok && !v.object.empty()) ok = take('}') || fail("expected '}'");
        } else if (c == '[') {
            v.type = Json::Array;
            at++;
            if (!take(']')) {
                do { v.array.emplace_back(); ok = value(v.array.back()); } while (ok && take(','));
                if (ok) ok = take(']') || fail("expected ']'");
            }
        } else if (c == '"') {
            v.type = Json::String;
            ok = text(v.string);
        } else if (c == 't' || c == 'f') {
            v.type = Json::Bool;
            v.boolean = c == 't';
            ok = word(c == 't' ? "true" : "false");
        } else if (c == 'n') {
            ok = word("null");
        } else {
            v.type = Json::Number;
            char* end = nullptr;
            v.number = std::strtod(s.c_str() + at, &end);
            if (end == s.c_str() + at) ok = fail("unexpected character");
            else at = size_t(end - s.c_str());
        }
        depth--;
        return ok;
    }
};

}  // namespace

bool Json::parse(const std::string& text, Json& out, std::string& error) {
    Parser p{text, 0, {}, 0};
    out = Json{};
    bool ok = p.value(out);
    p.space();
    if (ok && p.at != text.size()) ok = p.fail("text after the end");
    error = p.error;
    return ok;
}

std::string Json::get(const std::string& key, const std::string& otherwise) const {
    const auto it = object.find(key);
    return it != object.end() && it->second.type == String ? it->second.string : otherwise;
}
double Json::get(const std::string& key, double otherwise) const {
    const auto it = object.find(key);
    return it != object.end() && it->second.type == Number ? it->second.number : otherwise;
}

std::string json_quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (c == '\n') out += "\\n";
        else out += c;
    }
    return out + '"';
}

}  // namespace emu
