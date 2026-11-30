#include <gtest/gtest.h>

#include "wingman/script/iscript_engine.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h> // getpid
#else
#include <unistd.h> // getpid
#endif

namespace wingman {
namespace script {
namespace modules {

ModuleDescriptor createVisionModule();

} // namespace modules
} // namespace script
} // namespace wingman

using namespace wingman::script;
using namespace wingman::script::modules;

namespace {

ModuleDescriptor::FunctionEntry findFn(const ModuleDescriptor& mod, const std::string& name) {
	for (const auto& fn : mod.functions) {
		if (fn.name == name) {
			return fn;
		}
	}
	return {};
}

// Temporary template file helper: registry validation checks path existence; tests use real files on disk
struct TempImageFile {
	std::string path;

	explicit TempImageFile(const std::string& tag) {
		path = (std::filesystem::temp_directory_path() /
			("wingman_tpl_" + tag + "_" + std::to_string(::getpid()) + ".bin")).string();
		std::ofstream out(path, std::ios::binary);
		out << "template:" << tag;
	}
	~TempImageFile() {
		std::error_code ec;
		std::filesystem::remove(path, ec);
	}
};

} // namespace

// ========== Named template batch management ==========

TEST(VisionModuleTest, TemplateRegistryLifecycle) {
	auto mod = createVisionModule();
	auto add = findFn(mod, "templateAdd");
	auto remove = findFn(mod, "templateRemove");
	auto has = findFn(mod, "templateHas");
	auto list = findFn(mod, "templateList");
	ASSERT_FALSE(add.name.empty());
	ASSERT_FALSE(remove.name.empty());
	ASSERT_FALSE(has.name.empty());
	ASSERT_FALSE(list.name.empty());

	TempImageFile fileA("a"), fileB("b");
	const std::string uniqueA = "life_a_" + std::to_string(::getpid());
	const std::string uniqueB = "life_b_" + std::to_string(::getpid());

	// Registration succeeds; duplicate name rejected (register again after explicit remove)
	ASSERT_TRUE(add({ScriptValue::fromString(uniqueA), ScriptValue::fromString(fileA.path)}).asBool());
	ASSERT_FALSE(add({ScriptValue::fromString(uniqueA), ScriptValue::fromString(fileA.path)}).asBool());
	ASSERT_TRUE(add({ScriptValue::fromString(uniqueB), ScriptValue::fromString(fileB.path)}).asBool());

	ASSERT_TRUE(has({ScriptValue::fromString(uniqueA)}).asBool());
	ASSERT_TRUE(has({ScriptValue::fromString(uniqueB)}).asBool());
	ASSERT_FALSE(has({ScriptValue::fromString("nope")}).asBool());

	// Re-register after removal succeeds; removing an unknown name returns false
	ASSERT_TRUE(remove({ScriptValue::fromString(uniqueA)}).asBool());
	ASSERT_FALSE(remove({ScriptValue::fromString(uniqueA)}).asBool());
	ASSERT_FALSE(has({ScriptValue::fromString(uniqueA)}).asBool());
	ASSERT_TRUE(add({ScriptValue::fromString(uniqueA), ScriptValue::fromString(fileA.path)}).asBool());

	// list includes all registered items (other cases may also have entries; assert only presence and shape)
	ScriptValue all = list({});
	ASSERT_TRUE(all.isArray());
	bool foundA = false, foundB = false;
	for (size_t i = 0; i < all.size(); ++i) {
		const ScriptValue& entry = all.at(i);
		const ScriptValue* name = entry.get("name");
		const ScriptValue* path = entry.get("path");
		ASSERT_TRUE(name && name->isString());
		ASSERT_TRUE(path && path->isString());
		if (name->asString() == uniqueA) {
			foundA = true;
			EXPECT_EQ(path->asString(), fileA.path);
		}
		if (name->asString() == uniqueB) foundB = true;
	}
	EXPECT_TRUE(foundA);
	EXPECT_TRUE(foundB);

	// Clean up (do not pollute other cases' batch output)
	ASSERT_TRUE(remove({ScriptValue::fromString(uniqueA)}).asBool());
	ASSERT_TRUE(remove({ScriptValue::fromString(uniqueB)}).asBool());
}

TEST(VisionModuleTest, TemplateAddRejectsMissingFile) {
	auto mod = createVisionModule();
	auto add = findFn(mod, "templateAdd");
	auto has = findFn(mod, "templateHas");
	ASSERT_FALSE(add.name.empty());
	ASSERT_FALSE(has.name.empty());

	// Bad paths rejected at registration (fail early rather than at recognition); insufficient args rejected
	const std::string ghost = "ghost_" + std::to_string(::getpid());
	ASSERT_FALSE(add({ScriptValue::fromString(ghost),
		ScriptValue::fromString("/nonexistent/dir/wingman_tpl_missing.png")}).asBool());
	ASSERT_FALSE(has({ScriptValue::fromString(ghost)}).asBool());
	ASSERT_FALSE(add({ScriptValue::fromString(ghost)}).asBool());
	ASSERT_FALSE(add({}).asBool());
}

// Batch recognition: empty registry -> empty array; names filter skips unknown names; output name order is
// deterministic and entries carry name/found keys (found value depends on screen content, not asserted here)
TEST(VisionModuleTest, TemplateFindAllShapeAndFiltering) {
	auto mod = createVisionModule();
	auto add = findFn(mod, "templateAdd");
	auto findAll = findFn(mod, "templateFindAll");
	ASSERT_FALSE(add.name.empty());
	ASSERT_FALSE(findAll.name.empty());

	// Empty registry: batch returns an empty array
	ScriptValue empty = findAll({ScriptValue::fromArray({})});
	ASSERT_TRUE(empty.isArray());
	ASSERT_EQ(empty.size(), 0u);

	TempImageFile fileA("fa"), fileB("fb");
	const std::string nameA = "batch_a_" + std::to_string(::getpid());
	const std::string nameB = "batch_b_" + std::to_string(::getpid());
	// Register in reverse order; assert output name order (B before A)
	ASSERT_TRUE(add({ScriptValue::fromString(nameB), ScriptValue::fromString(fileB.path)}).asBool());
	ASSERT_TRUE(add({ScriptValue::fromString(nameA), ScriptValue::fromString(fileA.path)}).asBool());

	ScriptValue all = findAll({});
	ASSERT_TRUE(all.isArray());
	ASSERT_EQ(all.size(), 2u);
	ASSERT_TRUE(all.at(0).isObject() && all.at(1).isObject());
	const ScriptValue* first = all.at(0).get("name");
	const ScriptValue* second = all.at(1).get("name");
	ASSERT_TRUE(first && first->isString());
	ASSERT_TRUE(second && second->isString());
	EXPECT_LT(first->asString(), second->asString());  // Deterministic name order
	EXPECT_TRUE(all.at(0).get("found") && all.at(0).get("found")->isBool());
	EXPECT_TRUE(all.at(1).get("found") && all.at(1).get("found")->isBool());

	// names filter: unknown names skipped, only registered items returned
	ScriptValue filtered = findAll({ScriptValue::fromArray({
		ScriptValue::fromString(nameA),
		ScriptValue::fromString("ghost_unknown")
	})});
	ASSERT_TRUE(filtered.isArray());
	ASSERT_EQ(filtered.size(), 1u);
	const ScriptValue* only = filtered.at(0).get("name");
	ASSERT_TRUE(only && only->isString());
	EXPECT_EQ(only->asString(), nameA);
	EXPECT_TRUE(filtered.at(0).get("found")->isBool());

	// Clean up
	auto remove = findFn(mod, "templateRemove");
	ASSERT_TRUE(remove({ScriptValue::fromString(nameA)}).asBool());
	ASSERT_TRUE(remove({ScriptValue::fromString(nameB)}).asBool());
}
