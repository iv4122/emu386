// Just enough JSON for machine.json.
#pragma once
#include <map>
#include <string>
#include <vector>

namespace emu {

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool boolean = false;
    double number = 0;
    std::string string;
    std::vector<Json> array;
    std::map<std::string, Json> object;

    static bool parse(const std::string& text, Json& out, std::string& error);
    std::string get(const std::string& key, const std::string& otherwise) const;
    double get(const std::string& key, double otherwise) const;
};
std::string json_quote(const std::string& s);

}  // namespace emu
