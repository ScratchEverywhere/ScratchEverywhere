#include "json.hpp"
#include "meta.hpp"
#include <log.hpp>

namespace extensions::json {
sol::table jsonToTable(const sejson::Value &json, sol::state_view &luaState) {
    sol::table table = luaState.create_table();

    size_t index = 0;
    for (const auto &[keyView, value] : json.items()) {
        const std::string key = json.is_array() ? std::to_string(index++) : std::string(keyView);
        if (value.is_string()) {
            table[key] = value.get<std::string>();
        } else if (value.is_number_integer()) {
            table[key] = value.get<int64_t>();
        } else if (value.is_number_float()) {
            table[key] = value.get<double>();
        } else if (value.is_boolean()) {
            table[key] = value.get<bool>();
        } else if (value.is_structured()) {
            table[key] = jsonToTable(value, luaState);
        }
    }

    return table;
}

sejson::Mut objectToJson(const sol::object &value) {
    sejson::Mut out;
    if (value.is<std::string>()) out = value.as<std::string>();
    else if (value.is<double>()) out = value.as<double>();
    else if (value.is<int>()) out = value.as<int>();
    else if (value.is<bool>()) out = value.as<bool>();
    else if (value.is<sol::table>()) return tableToJson(value.as<sol::table>());
    else Log::logWarning("Unknown object type: " + std::to_string(static_cast<uint8_t>(value.get_type())));
    return out;
}

sejson::Mut tableToJson(const sol::table table) {
    sejson::Mut jsonObject = sejson::Mut::object();
    sejson::Mut jsonArray = sejson::Mut::array();
    bool isArray = true;
    size_t expectedIndex = 1;

    table.for_each([&](sol::object const &key, sol::object const &value) {
        if (!isArray) {
            if (key.is<std::string>()) jsonObject[key.as<std::string>()] = objectToJson(value);
            else if (key.is<int>()) jsonObject[std::to_string(key.as<int>())] = objectToJson(value);
            return;
        }

        if (key.is<int>() && key.as<int>() == expectedIndex) {
            jsonArray.push_back(objectToJson(value));
            expectedIndex++;
        } else {
            isArray = false;
            for (size_t i = 0; i < jsonArray.size(); ++i) {
                jsonObject[std::to_string(i + 1)] = jsonArray[i];
            }
            if (key.is<std::string>()) jsonObject[key.as<std::string>()] = objectToJson(value);
            else if (key.is<int>()) jsonObject[std::to_string(key.as<int>())] = objectToJson(value);
        }
    });

    return isArray ? jsonArray : jsonObject;
}

sol::table decode(const std::string data, sol::this_state s) {
    const sejson::Doc doc = sejson::Doc::parse(data, 0);
    if (!doc) return sol::lua_nil;

    sol::state_view luaState = s.lua_state();
    return jsonToTable(doc.root(), luaState);
}

std::string encode(const sol::table table) {
    return tableToJson(table).dump();
}

std::string encodePretty(const sol::table table) {
    return tableToJson(table).dump(2);
}

void registerAPI(Extension *extension) {
    extension->luaState["json"] = extension->luaState.create_table();
    extension->luaState["json"]["decode"] = json::decode;
    extension->luaState["json"]["encode"] = json::encode;
    extension->luaState["json"]["encodePretty"] = json::encodePretty;
}
} // namespace extensions::json
