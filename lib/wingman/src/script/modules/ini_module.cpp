#include "wingman/script/iscript_engine.hpp"
#include <spdlog/spdlog.h>
#include <sstream>
#include <algorithm>
#include <cctype>

namespace wingman {
namespace script {
namespace modules {

namespace {
	// ========== INI parsing helpers ==========

	// Trim leading and trailing whitespace
	std::string trim(const std::string& str) {
		size_t start = 0;
		while (start < str.size() && std::isspace(static_cast<unsigned char>(str[start]))) {
			++start;
		}

		if (start == str.size()) {
			return "";
		}

		size_t end = str.size() - 1;
		while (end > start && std::isspace(static_cast<unsigned char>(str[end]))) {
			--end;
		}

		return str.substr(start, end - start + 1);
	}

	// Check whether a line is a comment
	bool isComment(const std::string& str) {
		std::string trimmed = trim(str);
		if (trimmed.empty()) return false;
		char c = trimmed[0];
		return c == ';' || c == '#';
	}

	// Parse the section name
	std::string parseSection(const std::string& str) {
		std::string trimmed = trim(str);

		if (trimmed.size() < 2 || trimmed[0] != '[' || trimmed[trimmed.size() - 1] != ']') {
			return "";
		}

		return trim(trimmed.substr(1, trimmed.size() - 2));
	}

	// Parse a key=value line
	bool parseKeyValue(const std::string& str, std::string& key, std::string& value) {
		std::string trimmed = trim(str);

		// Find the equals sign
		size_t eqPos = trimmed.find('=');
		if (eqPos == std::string::npos || eqPos == 0) {
			return false;
		}

		key = trim(trimmed.substr(0, eqPos));
		value = trim(trimmed.substr(eqPos + 1));

		return !key.empty();
	}

	// Encode an INI value (escape special characters)
	std::string escapeValue(const std::string& value) {
		std::string result;
		result.reserve(value.size());

		for (char c : value) {
			switch (c) {
				case '\n': result += "\\n"; break;
				case '\r': result += "\\r"; break;
				case '\t': result += "\\t"; break;
				case '\\': result += "\\\\"; break;
				default: result += c; break;
			}
		}

		return result;
	}

	// Decode an INI value
	std::string unescapeValue(const std::string& value) {
		std::string result;
		result.reserve(value.size());

		for (size_t i = 0; i < value.size(); ++i) {
			if (value[i] == '\\' && i + 1 < value.size()) {
				char next = value[i + 1];
				switch (next) {
					case 'n': result += '\n'; ++i; break;
					case 'r': result += '\r'; ++i; break;
					case 't': result += '\t'; ++i; break;
					case '\\': result += '\\'; ++i; break;
					default: result += value[i]; break;
				}
			} else {
				result += value[i];
			}
		}

		return result;
	}

	// Encode a key (validate it)
	std::string escapeKey(const std::string& key) {
		// INI keys normally need no escaping, but must be checked for
		// special characters; if they contain [ ] = ; # etc., warn or reject
		for (char c : key) {
			if (c == '[' || c == ']' || c == '=' || c == ';' || c == '#') {
				spdlog::warn("INI key contains invalid character: '{}'", key);
				// Could choose to reject or replace
				// return "";
			}
		}
		return key;
	}

	// Encode a section name
	std::string escapeSection(const std::string& section) {
		// Section names normally need no escaping, but cannot contain ] or
		// newlines
		for (char c : section) {
			if (c == ']' || c == '\n' || c == '\r') {
				spdlog::warn("INI section name contains invalid character: '{}'", section);
				// return "";
			}
		}
		return section;
	}
} // anonymous namespace

// ========== INI module functions ==========

static ScriptValue iniDecode(const std::vector<ScriptValue>& args) {
	if (args.empty()) {
		return ScriptValue::fromObject({});
	}

	std::string content = args[0].asString();

	// Parse result
	std::unordered_map<std::string, ScriptValue> result;
	std::string currentSection;
	std::unordered_map<std::string, ScriptValue>* currentSectionData = nullptr;

	std::istringstream stream(content);
	std::string line;
	int lineNum = 0;

	while (std::getline(stream, line)) {
		++lineNum;
		std::string trimmed = trim(line);

		// Skip empty lines and comments
		if (trimmed.empty() || isComment(trimmed)) {
			continue;
		}

		// Check whether this is a section
		if (trimmed[0] == '[') {
			std::string section = parseSection(trimmed);
			if (section.empty()) {
				spdlog::warn("Invalid INI section at line {}: '{}'", lineNum, line);
				continue;
			}

			currentSection = section;

			// Create the section object
			auto sectionObj = std::unordered_map<std::string, ScriptValue>();
			result[currentSection] = ScriptValue::fromObject(std::move(sectionObj));

			// Grab a pointer to the section object for later modification
			auto it = result.find(currentSection);
			if (it != result.end() && it->second.type == ScriptValue::Type::Object) {
				currentSectionData = &it->second.objectVal;
			} else {
				currentSectionData = nullptr;
			}

			continue;
		}

		// Parse key=value
		std::string key, value;
		if (parseKeyValue(trimmed, key, value)) {
			value = unescapeValue(value);

			if (currentSection.empty()) {
				// Keys without a section go into the global section
				if (result.find("") == result.end()) {
					result[""] = ScriptValue::fromObject({});
				}
				auto it = result.find("");
				if (it != result.end() && it->second.type == ScriptValue::Type::Object) {
					it->second.objectVal[key] = ScriptValue::fromString(value);
				}
			} else if (currentSectionData) {
				(*currentSectionData)[key] = ScriptValue::fromString(value);
			}
		} else {
			spdlog::warn("Invalid INI line {}: '{}'", lineNum, line);
		}
	}

	return ScriptValue::fromObject(std::move(result));
}

static ScriptValue iniEncode(const std::vector<ScriptValue>& args) {
	if (args.empty() || args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::fromString("");
	}

	std::ostringstream output;

	// Iterate all sections
	for (const auto& [sectionName, sectionData] : args[0].objectVal) {
		// Skip non-object sections
		if (sectionData.type != ScriptValue::Type::Object) {
			continue;
		}

		// Write the section header
		if (!sectionName.empty()) {
			output << "[" << escapeSection(sectionName) << "]" << std::endl;
		}

		// Write key-value pairs
		for (const auto& [key, value] : sectionData.objectVal) {
			std::string valueStr = value.asString();
			output << escapeKey(key) << "=" << escapeValue(valueStr) << std::endl;
		}

		// Blank line between sections
		if (!sectionName.empty()) {
			output << std::endl;
		}
	}

	return ScriptValue::fromString(output.str());
}

static ScriptValue iniGet(const std::vector<ScriptValue>& args) {
	if (args.size() < 2) {
		return ScriptValue::null();
	}

	// args[0]: INI data object
	// args[1]: section name
	// args[2] (optional): key name

	if (args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::null();
	}

	std::string section = args[1].asString();
	const ScriptValue* sectionVal = args[0].get(section);

	if (!sectionVal || sectionVal->type != ScriptValue::Type::Object) {
		return ScriptValue::null();
	}

	// With only a section given, return the whole section object
	if (args.size() < 3) {
		return *sectionVal;
	}

	// With a key given, return the specific value
	std::string key = args[2].asString();
	const ScriptValue* keyVal = sectionVal->get(key);

	if (keyVal) {
		return *keyVal;
	}

	return ScriptValue::null();
}

static ScriptValue iniSet(const std::vector<ScriptValue>& args) {
	if (args.size() < 3) {
		return ScriptValue::null();
	}

	// args[0]: INI data object
	// args[1]: section name
	// args[2]: key name
	// args[3]: value

	if (args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::null();
	}

	std::string section = args[1].asString();
	std::string key = args[2].asString();
	std::string value = args.size() > 3 ? args[3].asString() : "";

	// Create a modified copy
	ScriptValue result = args[0];

	// Get or create the section
	const ScriptValue* sectionVal = result.get(section);
	if (!sectionVal) {
		// Create a new section
		result.objectVal[section] = ScriptValue::fromObject({});
		sectionVal = result.get(section);
	}

	if (sectionVal && sectionVal->type == ScriptValue::Type::Object) {
		// Need a deep copy of the section object
		ScriptValue newSection = *sectionVal;
		newSection.objectVal[key] = ScriptValue::fromString(value);
		result.objectVal[section] = newSection;
		return result;
	}

	return ScriptValue::null();
}

static ScriptValue iniDelete(const std::vector<ScriptValue>& args) {
	if (args.size() < 2) {
		return ScriptValue::null();
	}

	// args[0]: INI data object
	// args[1]: section name
	// args[2] (optional): key name

	if (args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::null();
	}

	std::string section = args[1].asString();

	// Create a modified copy
	ScriptValue result = args[0];

	// With only a section given, delete the whole section
	if (args.size() < 3) {
		result.objectVal.erase(section);
		return result;
	}

	// With a key given, delete the key from the section
	const ScriptValue* sectionVal = result.get(section);
	if (sectionVal && sectionVal->type == ScriptValue::Type::Object) {
		std::string key = args[2].asString();
		// Need a deep copy of the section object
		ScriptValue newSection = *sectionVal;
		newSection.objectVal.erase(key);
		result.objectVal[section] = newSection;
		return result;
	}

	return result;
}

static ScriptValue iniHasSection(const std::vector<ScriptValue>& args) {
	if (args.size() < 2) {
		return ScriptValue::fromBool(false);
	}

	if (args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::fromBool(false);
	}

	std::string section = args[1].asString();
	return ScriptValue::fromBool(args[0].get(section) != nullptr);
}

static ScriptValue iniHasKey(const std::vector<ScriptValue>& args) {
	if (args.size() < 3) {
		return ScriptValue::fromBool(false);
	}

	if (args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::fromBool(false);
	}

	std::string section = args[1].asString();
	std::string key = args[2].asString();

	const ScriptValue* sectionVal = args[0].get(section);
	if (sectionVal && sectionVal->type == ScriptValue::Type::Object) {
		return ScriptValue::fromBool(sectionVal->get(key) != nullptr);
	}

	return ScriptValue::fromBool(false);
}

static ScriptValue iniSections(const std::vector<ScriptValue>& args) {
	if (args.empty() || args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::fromArray({});
	}

	std::vector<ScriptValue> result;
	for (const auto& [sectionName, _] : args[0].objectVal) {
		result.push_back(ScriptValue::fromString(sectionName));
	}

	return ScriptValue::fromArray(std::move(result));
}

static ScriptValue iniKeys(const std::vector<ScriptValue>& args) {
	if (args.size() < 2 || args[0].type != ScriptValue::Type::Object) {
		return ScriptValue::fromArray({});
	}

	std::string section = args[1].asString();
	const ScriptValue* sectionVal = args[0].get(section);

	if (!sectionVal || sectionVal->type != ScriptValue::Type::Object) {
		return ScriptValue::fromArray({});
	}

	std::vector<ScriptValue> result;
	for (const auto& [key, _] : sectionVal->objectVal) {
		result.push_back(ScriptValue::fromString(key));
	}

	return ScriptValue::fromArray(std::move(result));
}

static ScriptValue iniMerge(const std::vector<ScriptValue>& args) {
	if (args.size() < 2) {
		return ScriptValue::null();
	}

	// args[0]: base INI object
	// args[1]: INI object to merge in

	if (args[0].type != ScriptValue::Type::Object || args[1].type != ScriptValue::Type::Object) {
		return ScriptValue::null();
	}

	// Build the result object (deep copy of the base object)
	std::unordered_map<std::string, ScriptValue> result = args[0].objectVal;

	// Merge the second object
	for (const auto& [sectionName, sectionData] : args[1].objectVal) {
		auto it = result.find(sectionName);

		if (it == result.end()) {
			// Section missing: copy as-is
			result[sectionName] = sectionData;
		} else if (it->second.type == ScriptValue::Type::Object && sectionData.type == ScriptValue::Type::Object) {
			// Section exists: merge key-value pairs
			for (const auto& [key, value] : sectionData.objectVal) {
				it->second.objectVal[key] = value;
			}
		} else {
			// Type mismatch: overwrite
			result[sectionName] = sectionData;
		}
	}

	return ScriptValue::fromObject(std::move(result));
}

// ========== Module descriptor ==========

ModuleDescriptor createIniModule() {
	ModuleDescriptor mod;
	mod.name = "ini";

	mod.functions.push_back({"decode", iniDecode,
		"content:string -> {section:{key:value}}"});
	mod.functions.push_back({"encode", iniEncode,
		"data:object -> string"});
	mod.functions.push_back({"get", iniGet,
		"data:object, section:string, key?:string -> value|object"});
	mod.functions.push_back({"set", iniSet,
		"data:object, section:string, key:string, value:string -> value"});
	mod.functions.push_back({"delete", iniDelete,
		"data:object, section:string, key?:string -> bool"});
	mod.functions.push_back({"has_section", iniHasSection,
		"data:object, section:string -> bool"});
	mod.functions.push_back({"has_key", iniHasKey,
		"data:object, section:string, key:string -> bool"});
	mod.functions.push_back({"sections", iniSections,
		"data:object -> [string]"});
	mod.functions.push_back({"keys", iniKeys,
		"data:object, section:string -> [string]"});
	mod.functions.push_back({"merge", iniMerge,
		"base:object, override:object -> object"});

	return mod;
}

} // namespace modules
} // namespace script
} // namespace wingman
