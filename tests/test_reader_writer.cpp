#include "doctest.h"
#include "jilog/reader.hpp"
#include "jilog/writer.hpp"

#include <cmath>
#include <limits>
#include <sstream>
#include <string>

TEST_CASE("control_doc_1") {
  const std::string doc =
      "{\n"
      "  \"sensor\" : \"t-04\" ,\n"
      "  \"readings\" : [ 1 , 2.50e1 , -0 ] ,\n"
      "  \"meta\" : { \"unit\" : \"\\u00b0C\" , \"unit\" : \"\\u00b0K\" } ,\n"
      "  \"ok\" : true\n"
      "}\n";
  try {
    (void)jilog::parse(doc);
    FAIL("ожидалось исключение syntax_error");
  } catch (const jilog::syntax_error &e) {
    CHECK(e.pos().line == 4);
    CHECK(e.pos().column == 35);
    CHECK(std::string(e.what()) ==
          "ЖИ-1: строка 4, столбец 35: недопустим дубликат ключа \"unit\"");
  }
}

TEST_CASE("control_doc_2") {
  const std::string doc = "[\n"
                          "  1, 2, // три\n"
                          "]\n";
  try {
    (void)jilog::parse(doc);
    FAIL("ожидалось исключение syntax_error");
  } catch (const jilog::syntax_error &e) {
    CHECK(e.pos().line == 3);
    CHECK(e.pos().column == 1);
    CHECK(std::string(e.what()) ==
          "ЖИ-1: строка 3, столбец 1: ожидался элемент, встречен ']'");
  }
}

TEST_CASE("comments inside string are preserved, outside ignored") {
  const std::string doc =
      "// заголовок\n"
      "{ // объект\n"
      "  \"url\": \"https://example.com//path\", // в конце строки\n"
      "  \"n\": 42\n"
      "} // финал\n";
  auto root = jilog::parse(doc);
  CHECK(root["url"].as_text() == "https://example.com//path");
  CHECK(root["n"].as_number() == doctest::Approx(42.0));
}

TEST_CASE("numbers A = 1: signed zero and exact integers") {
  auto root = jilog::parse("[1, 2.50e1, -0, 0]");
  REQUIRE(root.size() == 4);
  CHECK(std::signbit(root[2].as_number()) == true);
  CHECK(std::signbit(root[3].as_number()) == false);
  CHECK(jilog::to_string(root) == "[1,25,-0,0]");

  CHECK_THROWS_AS(
      jilog::to_string(jilog::node(std::numeric_limits<double>::quiet_NaN())),
      jilog::type_error);
  CHECK_THROWS_AS(
      jilog::to_string(jilog::node(std::numeric_limits<double>::infinity())),
      jilog::type_error);
}

TEST_CASE("strings D = 0: UTF-8 output as-is and unicode escapes") {
  auto root = jilog::parse(
      "{\"city\":\"Питер\",\"deg\":\"\\u00b0C\",\"emoji\":\"\\uD83D\\uDE00\"}");
  CHECK(root["city"].as_text() == "Питер");
  CHECK(root["deg"].as_text() == "°C");
  CHECK(jilog::to_string(root).find("Питер") != std::string::npos);
  CHECK(jilog::to_string(root).find("°C") != std::string::npos);
}

TEST_CASE("nesting depth limit E = 64") {
  std::string ok(64, '[');
  ok += std::string(64, ']');
  CHECK_NOTHROW((void)jilog::parse(ok));

  std::string too_deep(65, '[');
  too_deep += std::string(65, ']');
  CHECK_THROWS_AS((void)jilog::parse(too_deep), jilog::syntax_error);
}

TEST_CASE("stream parse and pretty print round-trip") {
  std::istringstream iss("{\"a\":1,\"b\":[true,false,null,\"hi\\n\"]}");
  auto orig = jilog::parse(iss);
  std::string pretty = jilog::to_string(orig, {.indent = 2});
  auto reparsed = jilog::parse(pretty);
  CHECK(orig == reparsed);
}

TEST_CASE("A1: decimal output and exact integer boundary") {
  CHECK(jilog::to_string(jilog::parse("0.1")) == "0.1");

  CHECK(jilog::to_string(jilog::parse("1e-7")) == "0.0000001");

  CHECK(jilog::to_string(jilog::parse("9007199254740991")) ==
        "9007199254740991");

  CHECK(jilog::to_string(jilog::parse("9007199254740992")) ==
        "9007199254740992.0");

  CHECK(jilog::to_string(jilog::parse("-9007199254740992")) ==
        "-9007199254740992.0");
}

TEST_CASE("pretty output: empty containers and final LF") {
  auto n = jilog::parse(R"({"a":[],"b":{}})");

  const auto copy = n;

  CHECK(jilog::to_string(n, {.indent = 2}) ==
        "{\n  \"a\": [],\n  \"b\": {}\n}\n");

  CHECK(n == copy);
}
