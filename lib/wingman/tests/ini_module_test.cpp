#include <gtest/gtest.h>
#include "wingman/script/iscript_engine.hpp"
#include "wingman/script/module_registry.hpp"

using namespace wingman::script;
using namespace wingman::script::modules;

// Forward declaration - defined in ini_module.cpp (in wingman::script::modules namespace)
namespace wingman::script::modules {
	ModuleDescriptor createIniModule();
}

namespace {
	// Test helper: call a module function
	ScriptValue callModule(const ModuleDescriptor& mod, const std::string& funcName, const std::vector<ScriptValue>& args) {
		for (const auto& func : mod.functions) {
			if (func.name == funcName) {
				return func.func(args);
			}
		}
		return ScriptValue::null();
	}

	// Create test INI content
	std::string createTestIni() {
		return R"(
; Global keys (must be before any section)
global_key = global_value

; Server configuration
[Server]
host = localhost
port = 8080
debug = true

; Database configuration
[Database]
host = db.example.com
port = 5432
username = admin
password = secret

; Empty section
[Empty]
)";
	}
} // anonymous namespace

// ========== INI parsing tests ==========

TEST(IniModuleTest, Decode_Simple) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
key2 = value2

[Section2]
key3 = value3
)";

	auto result = callModule(mod, "decode", {ScriptValue::fromString(content)});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);
	EXPECT_EQ(result.objectVal.size(), 2);  // two sections

	ASSERT_NE(result.get("Section1"), nullptr);
	EXPECT_EQ(result.get("Section1")->objectVal.size(), 2);

	ASSERT_NE(result.get("Section2"), nullptr);
	EXPECT_EQ(result.get("Section2")->objectVal.size(), 1);
}

TEST(IniModuleTest, Decode_WithComments) {
	auto mod = createIniModule();

	std::string content = R"(
; This is a comment
# This is also a comment
[Section]
key = value
; Another comment
key2 = value2
)";

	auto result = callModule(mod, "decode", {ScriptValue::fromString(content)});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);
	ASSERT_NE(result.get("Section"), nullptr);
	EXPECT_EQ(result.get("Section")->objectVal.size(), 2);
}

TEST(IniModuleTest, Decode_WithEmptyLines) {
	auto mod = createIniModule();

	std::string content = R"(

[Section1]


key1 = value1


key2 = value2

)";

	auto result = callModule(mod, "decode", {ScriptValue::fromString(content)});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);
	ASSERT_NE(result.get("Section1"), nullptr);
	EXPECT_EQ(result.get("Section1")->objectVal.size(), 2);
}

TEST(IniModuleTest, Decode_GlobalKeys) {
	auto mod = createIniModule();

	std::string content = R"(
global_key1 = global_value1

[Section]
key = value

global_key2 = global_value2
)";

	auto result = callModule(mod, "decode", {ScriptValue::fromString(content)});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);

	// global_key1 appears before any section, belongs to the global section
	ASSERT_NE(result.get(""), nullptr);
	EXPECT_EQ(result.get("")->objectVal.size(), 1);

	// global_key2 appears after [Section], belongs to Section
	ASSERT_NE(result.get("Section"), nullptr);
 EXPECT_EQ(result.get("Section")->objectVal.size(), 2);
}

TEST(IniModuleTest, Decode_WithSpaces) {
	auto mod = createIniModule();

	std::string content = R"(
[Section]
  key1  =  value1
key2=value2
  key3=value3
)";

	auto result = callModule(mod, "decode", {ScriptValue::fromString(content)});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);
	ASSERT_NE(result.get("Section"), nullptr);

	auto section = result.get("Section")->objectVal;
	EXPECT_EQ(section["key1"].asString(), "value1");
	EXPECT_EQ(section["key2"].asString(), "value2");
	EXPECT_EQ(section["key3"].asString(), "value3");
}

TEST(IniModuleTest, Decode_EscapeSequences) {
	auto mod = createIniModule();

	std::string content = R"(
[Section]
key1 = value\nwith\nnewlines
key2 = value\twith\ttabs
key3 = value\\with\\backslash
)";

	auto result = callModule(mod, "decode", {ScriptValue::fromString(content)});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);
	ASSERT_NE(result.get("Section"), nullptr);

	auto section = result.get("Section")->objectVal;
	EXPECT_EQ(section["key1"].asString(), "value\nwith\nnewlines");
	EXPECT_EQ(section["key2"].asString(), "value\twith\ttabs");
	EXPECT_EQ(section["key3"].asString(), "value\\with\\backslash");
}

// ========== INI encode tests ==========

TEST(IniModuleTest, Encode_Simple) {
	auto mod = createIniModule();

	std::unordered_map<std::string, ScriptValue> data;
	std::unordered_map<std::string, ScriptValue> section1;
	section1["key1"] = ScriptValue::fromString("value1");
	section1["key2"] = ScriptValue::fromString("value2");
	data["Section1"] = ScriptValue::fromObject(std::move(section1));

	auto result = callModule(mod, "encode", {ScriptValue::fromObject(std::move(data))});

	ASSERT_EQ(result.type, ScriptValue::Type::String);
	std::string encoded = result.asString();

	EXPECT_NE(encoded.find("[Section1]"), std::string::npos);
	EXPECT_NE(encoded.find("key1=value1"), std::string::npos);
	EXPECT_NE(encoded.find("key2=value2"), std::string::npos);
}

TEST(IniModuleTest, Encode_EscapeSequences) {
	auto mod = createIniModule();

	std::unordered_map<std::string, ScriptValue> data;
	std::unordered_map<std::string, ScriptValue> section1;
	section1["key1"] = ScriptValue::fromString("value\nwith\nnewlines");
	section1["key2"] = ScriptValue::fromString("value\twith\ttabs");
	section1["key3"] = ScriptValue::fromString("value\\with\\backslash");
	data["Section1"] = ScriptValue::fromObject(std::move(section1));

	auto result = callModule(mod, "encode", {ScriptValue::fromObject(std::move(data))});

	ASSERT_EQ(result.type, ScriptValue::Type::String);
	std::string encoded = result.asString();

	EXPECT_NE(encoded.find("value\\nwith\\nnewlines"), std::string::npos);
	EXPECT_NE(encoded.find("value\\twith\\ttabs"), std::string::npos);
	EXPECT_NE(encoded.find("value\\\\with\\\\backslash"), std::string::npos);
}

TEST(IniModuleTest, Encode_MultipleSections) {
	auto mod = createIniModule();

	std::unordered_map<std::string, ScriptValue> data;

	std::unordered_map<std::string, ScriptValue> section1;
	section1["key1"] = ScriptValue::fromString("value1");
	data["Section1"] = ScriptValue::fromObject(std::move(section1));

	std::unordered_map<std::string, ScriptValue> section2;
	section2["key2"] = ScriptValue::fromString("value2");
	data["Section2"] = ScriptValue::fromObject(std::move(section2));

	auto result = callModule(mod, "encode", {ScriptValue::fromObject(std::move(data))});

	ASSERT_EQ(result.type, ScriptValue::Type::String);
	std::string encoded = result.asString();

	EXPECT_NE(encoded.find("[Section1]"), std::string::npos);
	EXPECT_NE(encoded.find("[Section2]"), std::string::npos);
}

// ========== INI read/write operation tests ==========

TEST(IniModuleTest, Get_Section) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
key2 = value2
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Get the whole section
	auto section = callModule(mod, "get", {data, ScriptValue::fromString("Section1")});

	ASSERT_EQ(section.type, ScriptValue::Type::Object);
	EXPECT_EQ(section.objectVal.size(), 2);
	EXPECT_EQ(section.objectVal["key1"].asString(), "value1");
	EXPECT_EQ(section.objectVal["key2"].asString(), "value2");
}

TEST(IniModuleTest, Get_Key) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
key2 = value2
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Get a specific key
	auto value = callModule(mod, "get", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key1")
	});

	EXPECT_EQ(value.asString(), "value1");
}

TEST(IniModuleTest, Get_NonExistent) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Get a nonexistent section
	auto section1 = callModule(mod, "get", {data, ScriptValue::fromString("NonExistent")});
	EXPECT_EQ(section1.type, ScriptValue::Type::Null);

	// Get a nonexistent key
	auto key1 = callModule(mod, "get", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("NonExistent")
	});
	EXPECT_EQ(key1.type, ScriptValue::Type::Null);
}

TEST(IniModuleTest, Set_NewKey) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Set a new key (set returns a new object; capture the return value)
	data = callModule(mod, "set", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key2"),
		ScriptValue::fromString("value2")
	});

	// Verify
	auto value = callModule(mod, "get", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key2")
	});

	EXPECT_EQ(value.asString(), "value2");
}

TEST(IniModuleTest, Set_ExistingKey) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Modify an existing key (set returns a new object; capture the return value)
	data = callModule(mod, "set", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key1"),
		ScriptValue::fromString("new_value")
	});

	// Verify
	auto value = callModule(mod, "get", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key1")
	});

	EXPECT_EQ(value.asString(), "new_value");
}

TEST(IniModuleTest, Set_NewSection) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Create a new section (set returns a new object; capture the return value)
	data = callModule(mod, "set", {
		data,
		ScriptValue::fromString("Section2"),
		ScriptValue::fromString("key2"),
		ScriptValue::fromString("value2")
	});

	// Verify the section exists
	auto hasSection = callModule(mod, "has_section", {
		data,
		ScriptValue::fromString("Section2")
	});

	EXPECT_TRUE(hasSection.asBool());
}

// ========== INI delete operation tests ==========

TEST(IniModuleTest, Delete_Section) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1

[Section2]
key2 = value2
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Delete a section (delete returns the modified object)
	data = callModule(mod, "delete", {
		data,
		ScriptValue::fromString("Section1")
	});

	// Verify the section is deleted
	auto hasSection = callModule(mod, "has_section", {
		data,
		ScriptValue::fromString("Section1")
	});

	EXPECT_FALSE(hasSection.asBool());

	// Verify other sections still exist
	auto hasSection2 = callModule(mod, "has_section", {
		data,
		ScriptValue::fromString("Section2")
	});

	EXPECT_TRUE(hasSection2.asBool());
}

TEST(IniModuleTest, Delete_Key) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
key2 = value2
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Delete a key (delete returns the modified object)
	data = callModule(mod, "delete", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key1")
	});

	// Verify the key is deleted
	auto hasKey = callModule(mod, "has_key", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key1")
	});

	EXPECT_FALSE(hasKey.asBool());

	// Verify other keys remain in the section
	auto hasKey2 = callModule(mod, "has_key", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key2")
	});

	EXPECT_TRUE(hasKey2.asBool());
}

TEST(IniModuleTest, Delete_NonExistent) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Delete a nonexistent section (returns the original object; data unchanged)
	auto result1 = callModule(mod, "delete", {
		data,
		ScriptValue::fromString("NonExistent")
	});

	// The original data should remain unchanged
	auto hasSection = callModule(mod, "has_section", {
		result1,
		ScriptValue::fromString("Section1")
	});
	EXPECT_TRUE(hasSection.asBool());

	// Delete a nonexistent key (returns the original object; data unchanged)
	auto result2 = callModule(mod, "delete", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("NonExistent")
	});

	// The original key should still exist
	auto hasKey = callModule(mod, "has_key", {
		result2,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key1")
	});
	EXPECT_TRUE(hasKey.asBool());
}

// ========== INI check operation tests ==========

TEST(IniModuleTest, HasSection) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Existing section
	auto result1 = callModule(mod, "has_section", {
		data,
		ScriptValue::fromString("Section1")
	});

	EXPECT_TRUE(result1.asBool());

	// Nonexistent section
	auto result2 = callModule(mod, "has_section", {
		data,
		ScriptValue::fromString("NonExistent")
	});

	EXPECT_FALSE(result2.asBool());
}

TEST(IniModuleTest, HasKey) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Existing key
	auto result1 = callModule(mod, "has_key", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("key1")
	});

	EXPECT_TRUE(result1.asBool());

	// Nonexistent key
	auto result2 = callModule(mod, "has_key", {
		data,
		ScriptValue::fromString("Section1"),
		ScriptValue::fromString("NonExistent")
	});

	EXPECT_FALSE(result2.asBool());

	// Nonexistent section
	auto result3 = callModule(mod, "has_key", {
		data,
		ScriptValue::fromString("NonExistent"),
		ScriptValue::fromString("key1")
	});

	EXPECT_FALSE(result3.asBool());
}

// ========== INI query operation tests ==========

TEST(IniModuleTest, Sections) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1

[Section2]
key2 = value2

[Section3]
key3 = value3
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	auto result = callModule(mod, "sections", {data});

	ASSERT_EQ(result.type, ScriptValue::Type::Array);
	EXPECT_EQ(result.arrayVal.size(), 3);
}

TEST(IniModuleTest, Keys) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
key2 = value2
key3 = value3
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	auto result = callModule(mod, "keys", {
		data,
		ScriptValue::fromString("Section1")
	});

	ASSERT_EQ(result.type, ScriptValue::Type::Array);
	EXPECT_EQ(result.arrayVal.size(), 3);
}

TEST(IniModuleTest, Keys_NonExistentSection) {
	auto mod = createIniModule();

	std::string content = R"(
[Section1]
key1 = value1
)";

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	auto result = callModule(mod, "keys", {
		data,
		ScriptValue::fromString("NonExistent")
	});

	ASSERT_EQ(result.type, ScriptValue::Type::Array);
	EXPECT_EQ(result.arrayVal.size(), 0);
}

// ========== INI merge operation tests ==========

TEST(IniModuleTest, Merge_Simple) {
	auto mod = createIniModule();

	std::unordered_map<std::string, ScriptValue> base;
	std::unordered_map<std::string, ScriptValue> baseSection;
	baseSection["key1"] = ScriptValue::fromString("value1");
	baseSection["key2"] = ScriptValue::fromString("value2");
	base["Section1"] = ScriptValue::fromObject(std::move(baseSection));

	std::unordered_map<std::string, ScriptValue> override;
	std::unordered_map<std::string, ScriptValue> overrideSection;
	overrideSection["key3"] = ScriptValue::fromString("value3");
	override["Section2"] = ScriptValue::fromObject(std::move(overrideSection));

	auto result = callModule(mod, "merge", {
		ScriptValue::fromObject(std::move(base)),
		ScriptValue::fromObject(std::move(override))
	});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);
	EXPECT_EQ(result.objectVal.size(), 2);  // Section1 and Section2
	EXPECT_NE(result.get("Section1"), nullptr);
	EXPECT_NE(result.get("Section2"), nullptr);
}

TEST(IniModuleTest, Merge_Override) {
	auto mod = createIniModule();

	std::unordered_map<std::string, ScriptValue> base;
	std::unordered_map<std::string, ScriptValue> baseSection;
	baseSection["key1"] = ScriptValue::fromString("value1");
	baseSection["key2"] = ScriptValue::fromString("value2");
	base["Section1"] = ScriptValue::fromObject(std::move(baseSection));

	std::unordered_map<std::string, ScriptValue> override;
	std::unordered_map<std::string, ScriptValue> overrideSection;
	overrideSection["key2"] = ScriptValue::fromString("new_value2");
	overrideSection["key3"] = ScriptValue::fromString("value3");
	override["Section1"] = ScriptValue::fromObject(std::move(overrideSection));

	auto result = callModule(mod, "merge", {
		ScriptValue::fromObject(std::move(base)),
		ScriptValue::fromObject(std::move(override))
	});

	ASSERT_EQ(result.type, ScriptValue::Type::Object);

	auto section = result.get("Section1")->objectVal;
	EXPECT_EQ(section["key1"].asString(), "value1");  // preserved
	EXPECT_EQ(section["key2"].asString(), "new_value2");  // overwritten
	EXPECT_EQ(section["key3"].asString(), "value3");  // added
}

// ========== Integration tests ==========

TEST(IniModuleTest, RoundTrip) {
	auto mod = createIniModule();

	std::string original = R"(
[Database]
host = localhost
port = 5432
username = admin

[Server]
host = 0.0.0.0
port = 8080
debug = true
)";

	// Decode
	auto data = callModule(mod, "decode", {ScriptValue::fromString(original)});

	// Encode
	auto encoded = callModule(mod, "encode", {data});

	// Decode again
	auto data2 = callModule(mod, "decode", {encoded});

	// Verify data consistency
	auto dbHost = callModule(mod, "get", {
		data2,
		ScriptValue::fromString("Database"),
		ScriptValue::fromString("host")
	});

	EXPECT_EQ(dbHost.asString(), "localhost");

	auto serverPort = callModule(mod, "get", {
		data2,
		ScriptValue::fromString("Server"),
		ScriptValue::fromString("port")
	});

	EXPECT_EQ(serverPort.asString(), "8080");
}

TEST(IniModuleTest, ComplexConfiguration) {
	auto mod = createIniModule();

	std::string content = createTestIni();

	auto data = callModule(mod, "decode", {ScriptValue::fromString(content)});

	// Verify all sections exist
	EXPECT_TRUE(callModule(mod, "has_section", {data, ScriptValue::fromString("Server")}).asBool());
	EXPECT_TRUE(callModule(mod, "has_section", {data, ScriptValue::fromString("Database")}).asBool());
	EXPECT_TRUE(callModule(mod, "has_section", {data, ScriptValue::fromString("Empty")}).asBool());

	// Verify the Server config
	auto serverHost = callModule(mod, "get", {
		data,
		ScriptValue::fromString("Server"),
		ScriptValue::fromString("host")
	});
	EXPECT_EQ(serverHost.asString(), "localhost");

	auto serverPort = callModule(mod, "get", {
		data,
		ScriptValue::fromString("Server"),
		ScriptValue::fromString("port")
	});
	EXPECT_EQ(serverPort.asString(), "8080");

	// Verify the Database config
	auto dbHost = callModule(mod, "get", {
		data,
		ScriptValue::fromString("Database"),
		ScriptValue::fromString("host")
	});
	EXPECT_EQ(dbHost.asString(), "db.example.com");

	// Verify the global key (global_key is before [Server], belongs to the global section)
	auto globalKey = callModule(mod, "get", {
		data,
		ScriptValue::fromString(""),
		ScriptValue::fromString("global_key")
	});
	EXPECT_EQ(globalKey.asString(), "global_value");
}
