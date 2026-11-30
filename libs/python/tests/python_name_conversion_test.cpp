/**
 * Wingman Python Binding Tests
 * camelCase -> snake_case name conversion unit tests
 *
 * This only tests the pure wingman::python::camelToSnake function and does not need
 * an initialized CPython interpreter, so it can run independently on any build target
 * (including CI nodes without a Python runtime).
 *
 * The symbol is defined in the wingman::python namespace of
 * libs/python/src/python_script_engine.cpp and is not exported in a public header,
 * so it is referenced here via an extern declaration.
 */

#include <gtest/gtest.h>
#include <string>

namespace wingman {
namespace python {
// Pure function, defined in python_script_engine.cpp.
// Not placed in a public header to avoid polluting the binding layer's public API.
std::string camelToSnake(const std::string& camel);
} // namespace python
} // namespace wingman

using wingman::python::camelToSnake;

// ========== Standard cases from the task spec ==========

TEST(CamelToSnakeTest, GetForeground) {
	EXPECT_EQ(camelToSnake("getForeground"), "get_foreground");
}

TEST(CamelToSnakeTest, MouseRightClickKeepsExistingUnderscore) {
	EXPECT_EQ(camelToSnake("mouse_rightClick"), "mouse_right_click");
}

TEST(CamelToSnakeTest, GetTime) {
	EXPECT_EQ(camelToSnake("getTime"), "get_time");
}

TEST(CamelToSnakeTest, AllLowercaseUnchanged) {
	EXPECT_EQ(camelToSnake("hexists"), "hexists");
}

TEST(CamelToSnakeTest, IsEmpty) {
	EXPECT_EQ(camelToSnake("isEmpty"), "is_empty");
}

TEST(CamelToSnakeTest, ConsecutiveUppercaseURL) {
	EXPECT_EQ(camelToSnake("parseURL"), "parse_url");
}

TEST(CamelToSnakeTest, TwoLettersUnchanged) {
	EXPECT_EQ(camelToSnake("ml"), "ml");
}

TEST(CamelToSnakeTest, SetHotReload) {
	EXPECT_EQ(camelToSnake("setHotReload"), "set_hot_reload");
}

// ========== Additional consecutive-uppercase (acronym) cases ==========

TEST(CamelToSnakeTest, ConsecutiveUppercaseHTTP) {
	EXPECT_EQ(camelToSnake("getHTTP"), "get_http");
}

TEST(CamelToSnakeTest, LeadingUppercaseAcronym) {
	EXPECT_EQ(camelToSnake("XMLParser"), "xml_parser");
}

TEST(CamelToSnakeTest, TrailingAcronym) {
	EXPECT_EQ(camelToSnake("fetchURL"), "fetch_url");
}

// ========== Edge cases ==========

TEST(CamelToSnakeTest, EmptyString) {
	EXPECT_EQ(camelToSnake(""), "");
}

TEST(CamelToSnakeTest, SingleUppercaseLeading) {
	EXPECT_EQ(camelToSnake("Hello"), "hello");
}

TEST(CamelToSnakeTest, SingleCharacterLower) {
	EXPECT_EQ(camelToSnake("a"), "a");
}

TEST(CamelToSnakeTest, SingleCharacterUpper) {
	EXPECT_EQ(camelToSnake("A"), "a");
}

TEST(CamelToSnakeTest, AllLowercaseWord) {
	EXPECT_EQ(camelToSnake("already_snake"), "already_snake");
}

TEST(CamelToSnakeTest, AllUppercase) {
	EXPECT_EQ(camelToSnake("URL"), "url");
}

TEST(CamelToSnakeTest, AlreadySnakeCaseNoDoubleUnderscore) {
	EXPECT_EQ(camelToSnake("foo_bar"), "foo_bar");
}

TEST(CamelToSnakeTest, UnderscoreThenUpperNoDoubleUnderscore) {
	EXPECT_EQ(camelToSnake("_privateField"), "_private_field");
}
