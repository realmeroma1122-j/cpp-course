#include "doctest.h"
#include "jilog/reader.hpp"
#include "jilog/writer.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

TEST_CASE("golden set g1-g7") {
  CHECK(jilog::to_string(jilog::parse("null")) == "null");
  CHECK(jilog::to_string(jilog::parse("true")) == "true");
  CHECK(jilog::to_string(jilog::parse("[]")) == "[]");
  CHECK(jilog::to_string(jilog::parse("{}")) == "{}");
  CHECK(jilog::to_string(jilog::parse("\"A\\n\\\\\"")) == "\"A\\n\\\\\"");
  CHECK(jilog::to_string(jilog::parse("\"\\/\"")) == "\"/\"");
  CHECK(jilog::to_string(jilog::parse("-12")) == "-12");

  const std::string expected_g4 = "{\n"
                                  "  \"a\": [\n"
                                  "    1,\n"
                                  "    2\n"
                                  "  ],\n"
                                  "  \"b\": null\n"
                                  "}\n";
  CHECK(jilog::to_string(jilog::parse("{\"a\":[1,2],\"b\":null}"),
                         {.indent = 2}) == expected_g4);
}

TEST_CASE("number edge cases: overflow, underflow, invalid forms") {
  CHECK_THROWS_AS((void)jilog::parse("1e400"), jilog::syntax_error);
  auto underflow = jilog::parse("1e-400");
  CHECK(underflow.is_number());
  CHECK(underflow.as_number() == 0.0);

  for (const std::string &bad :
       {"01", "1.", ".5", "1e", "+1", "NaN", "Infinity", "-"}) {
    CHECK_THROWS_AS((void)jilog::parse(bad), jilog::syntax_error);
  }
}

TEST_CASE("invalid syntax and trailing garbage with positions") {
  for (const std::string &bad :
       {"", "{", "[1,", "{\"a\" 1}", "[1,]", "{\"a\":1,}", "{\"a\"}",
        "{\"a\"::1}", "{a:1}", "true false", "NULL", "True"}) {
    CHECK_THROWS_AS((void)jilog::parse(bad), jilog::syntax_error);
  }
}

TEST_CASE("escapes, surrogates, and UTF-8 validation") {
  CHECK_THROWS_AS((void)jilog::parse("\"\\uD83D\""), jilog::syntax_error);
  CHECK_THROWS_AS((void)jilog::parse("\"\\uDE00\\uD83D\""),
                  jilog::syntax_error);
  CHECK_THROWS_AS((void)jilog::parse("\"\\u12\""), jilog::syntax_error);
  CHECK_THROWS_AS((void)jilog::parse("\"\\x41\""), jilog::syntax_error);

  // Обрезанный UTF-8 внутри строки и не-ASCII вне строки
  CHECK_THROWS_AS((void)jilog::parse("\"\xC3\""), jilog::syntax_error);
  CHECK_THROWS_AS((void)jilog::parse("\xC3\xA9"), jilog::syntax_error);

  // Символ \u0000 и перевод строки внутри строки
  auto with_nul = jilog::parse("\"a\\u0000b\\nc\"");
  CHECK(with_nul.as_text().size() == 5);
  CHECK(jilog::to_string(with_nul) == "\"a\\u0000b\\nc\"");
}

TEST_CASE("byte-exact UTF-8 and escapes") {
  // é = C3 A9
  const std::string in_e = std::string("\"") + "\xC3\xA9" + "\"";
  auto node_e = jilog::parse(in_e);
  CHECK(node_e.as_text() == std::string("\xC3\xA9"));
  CHECK(jilog::to_string(node_e) == in_e);

  // Столбец считается в кодовых позициях, не в байтах: "é" (1) + "é" (2) + x
  // (3)
  try {
    (void)jilog::parse("{\"k\":\"\xC3\xA9\", \xC3");
    FAIL("ожидалась syntax_error");
  } catch (const jilog::syntax_error &e) {
    CHECK(e.pos().line == 1);
  }
}

TEST_CASE("table lookup with 100000 keys (C5)") {
  auto tbl = jilog::node::make_table();
  for (int i = 0; i < 100000; ++i) {
    tbl.insert_or_assign("k" + std::to_string(i), i);
  }
  CHECK(tbl.size() == 100000);
  CHECK(tbl.contains("k0"));
  CHECK(tbl.contains("k99999"));
  CHECK_FALSE(tbl.contains("k100000"));
  CHECK(tbl["k54321"].as_number() == doctest::Approx(54321.0));
}

TEST_CASE("mini-fuzzer: 10000 mutations under ASan/UBSan (C9)") {
  const std::string seed_doc =
      "{\"sensor\":\"t-04\",\"arr\":[1,2.5e1,-0,true,false,null,\"\\u00b0C\"],"
      "\"nested\":{\"a\":123,\"b\":\"Привіт\"}}";
  std::mt19937 rng(42);
  std::uniform_int_distribution<int> op_dist(0, 3);
  std::uniform_int_distribution<int> byte_dist(0, 255);

  for (int i = 0; i < 10000; ++i) {
    std::string mut = seed_doc;
    int op = op_dist(rng);
    std::size_t pos = rng() % (mut.size() + 1);
    if (op == 0 && !mut.empty()) {
      mut.erase(pos % mut.size(), 1);
    } else if (op == 1) {
      mut.insert(mut.begin() + static_cast<std::ptrdiff_t>(pos),
                 static_cast<char>(byte_dist(rng)));
    } else if (op == 2 && !mut.empty()) {
      std::size_t len = 1 + (rng() % 8);
      mut.insert(pos, mut.substr(pos % mut.size(), len));
    } else {
      mut.resize(pos);
    }

    CAPTURE(i);

    jilog::node parsed;

    try {
      parsed = jilog::parse(mut);
    } catch (const jilog::syntax_error &e) {
      CHECK(e.pos().line >= 1);
      CHECK(e.pos().column >= 1);
      continue;
    }

    // Инвариант повторного чтения.
    const auto text = jilog::to_string(parsed);
    const auto restored = jilog::parse(text);

    CHECK(restored == parsed);

    // Каноническая запись должна быть стабильной.
    CHECK(jilog::to_string(restored) == text);
  }
}

namespace {

void error_at(const std::string &text, std::size_t line, std::size_t col) {
  CAPTURE(text);

  try {
    (void)jilog::parse(text);
    FAIL("expected syntax_error");
  } catch (const jilog::syntax_error &e) {
    CHECK(e.pos().line == line);
    CHECK(e.pos().column == col);

    auto prefix = "ЖИ-1: строка " + std::to_string(line) + ", столбец " +
                  std::to_string(col) + ": ";

    REQUIRE(std::string(e.what()).starts_with(prefix));

    const auto reason = std::string(e.what()).substr(prefix.size());

    CHECK(
        (reason.starts_with("ожидался ") || reason.starts_with("недопустим ")));
  }
}

} // namespace

TEST_CASE("positions: CR LF tab and Unicode") {
  error_at("[1,\r]", 1, 4);
  error_at("[1,\r\n\t]", 2, 2);
  error_at("[\"я😀\",]", 1, 7);
}

TEST_CASE("positions: incomplete input") {
  error_at("", 1, 1);
  error_at("{", 1, 2);
  error_at("[1,", 1, 4);
}

TEST_CASE("positions: missing colon and trailing comma") {
  error_at(R"({"a" 1})", 1, 6);
  error_at("[1,]", 1, 4);
  error_at(R"({"a":1,})", 1, 8);
}

TEST_CASE("positions: trailing garbage") { error_at("true false", 1, 6); }

TEST_CASE("positions: incomplete numbers") {
  error_at("-", 1, 2);
  error_at("1.", 1, 3);
  error_at("1e", 1, 3);
  error_at("1e+", 1, 4);
  error_at("[1e]", 1, 4);
}

TEST_CASE("positions: invalid numbers and overflow") {
  for (auto text : {".5", "+1", "NaN", "Infinity", "1e400"})
    error_at(text, 1, 1);

  error_at("01", 1, 2);
}

TEST_CASE("A1: underflow threshold") {
  CHECK(jilog::parse("1e-310").as_number() == 0.0);
  CHECK(jilog::parse("-1e-310").as_number() == 0.0);
  CHECK(jilog::parse("2.2e-308").as_number() > 0.0);
}

TEST_CASE("positions: truncated UTF-8") {
  error_at("\"\xC3", 1, 2);
  error_at("\xC3", 1, 1);
}

TEST_CASE("B2: duplicate keys") {
  error_at(R"({"a":1,"a":2,"b":3})", 1, 8);
  error_at(R"({"a":{"x":1,"x":2}})", 1, 13);
}

TEST_CASE("5.3.1 A1: equivalent numeric literals") {
  for (auto s : {"25", "25.0", "2.5e+1"})
    CHECK(jilog::to_string(jilog::parse(s)) == "25");
}

TEST_CASE("5.3.2 A1: signed zero") {
  CHECK(jilog::to_string(jilog::parse("-0")) == "-0");
  CHECK(jilog::to_string(jilog::parse("0")) == "0");
}

TEST_CASE("5.3.3: Unicode columns") { error_at(R"({"я😀":1,})", 1, 9); }

TEST_CASE("5.3.4: normalize exponent and trailing zeros") {
  CHECK(jilog::to_string(jilog::parse("1.2500e+1")) == "12.5");
}

TEST_CASE("5.3.5: insertion order") {
  const std::string doc = R"({"z":1,"a":2})";

  CHECK(jilog::to_string(jilog::parse(doc)) == doc);
}

TEST_CASE("5.3.6: slash") {
  CHECK(jilog::to_string(jilog::parse(R"("a\/b")")) == R"("a/b")");
}

TEST_CASE("5.3.7: unpaired high surrogate") { error_at(R"("\uD83D")", 1, 2); }

TEST_CASE("5.3.8: overflow starts at minus") { error_at("[ -1e400]", 1, 3); }

TEST_CASE("5.3.9 C1: comments allowed but trailing comma forbidden") {
  CHECK(jilog::to_string(jilog::parse("[1,// ok\n2]")) == "[1,2]");

  error_at("[1,// ok\n]", 2, 1);
}

TEST_CASE("5.3.10: tables count toward depth") {
  std::string doc;

  for (int i = 0; i < 64; ++i)
    doc += R"({"k":)";

  const std::string end(64, '}');

  CHECK_NOTHROW((void)jilog::parse(doc + "0" + end));

  error_at(doc + "{}" + end, 1, 321);
}

TEST_CASE("6.2: exact output bytes for 20 inputs") {
  struct Example {
    const char *input;
    const char *expected;
  };

  const Example cases[] = {{R"("\u0041")", "\"A\""},
                           {R"("\u00e9")", "\"\xC3\xA9\""},
                           {R"("\u044F")", "\"\xD1\x8F\""},
                           {R"("\u20AC")", "\"\xE2\x82\xAC\""},
                           {R"("\uD83D\uDE00")", "\"\xF0\x9F\x98\x80\""},

                           {R"("\u0000")", R"("\u0000")"},
                           {R"("\u001F")", R"("\u001f")"},
                           {R"("\u0008")", R"("\b")"},
                           {R"("\u000C")", R"("\f")"},
                           {R"("\u000A")", R"("\n")"},
                           {R"("\u000D")", R"("\r")"},
                           {R"("\u0009")", R"("\t")"},

                           {R"("\u0022")", R"("\"")"},
                           {R"("\u005C")", R"("\\")"},
                           {R"("\/")", R"("/")"},

                           {R"("\u007F")", "\"\x7F\""},
                           {R"("\u00B0C")", "\"\xC2\xB0"
                                            "C\""},

                           {"-0.0", "-0"},
                           {"2.50e1", "25"},
                           {"[ 1, // x\n 2 ]", "[1,2]"}};

  for (const auto &c : cases) {
    CAPTURE(c.input);

    CHECK(jilog::to_string(jilog::parse(c.input)) == c.expected);
  }
}
