#include "doctest.h"
#include "jilog/node.hpp"

#include <cmath>
#include <utility>

TEST_CASE("node default and basic types") {
  jilog::node n_blank;
  CHECK(n_blank.is_blank());

  jilog::node n_flag(true);
  CHECK(n_flag.is_flag());
  CHECK(n_flag.as_flag() == true);

  jilog::node n_num(42.5);
  CHECK(n_num.is_number());
  CHECK(n_num.as_number() == doctest::Approx(42.5));

  jilog::node n_int(7);
  CHECK(n_int.is_number());
  CHECK(n_int.as_number() == doctest::Approx(7.0));

  jilog::node n_str("hello");
  CHECK(n_str.is_text());
  CHECK(n_str.as_text() == "hello");
}

TEST_CASE("node type_error on wrong getter") {
  jilog::node n(123);
  CHECK_THROWS_AS(n.as_flag(), jilog::type_error);
  CHECK_THROWS_AS(n.as_text(), jilog::type_error);
  CHECK_THROWS_AS(n.as_list(), jilog::type_error);
  CHECK_THROWS_AS(n.as_table(), jilog::type_error);
}

TEST_CASE("node signed zero equality (A = 1)") {
  jilog::node pos_zero(0.0);
  jilog::node neg_zero(-0.0);
  CHECK(pos_zero == jilog::node(0.0));
  CHECK(neg_zero == jilog::node(-0.0));
  CHECK_FALSE(pos_zero == neg_zero);
}

TEST_CASE("node list operations") {
  auto lst = jilog::node::make_list();
  lst.push_back(1);
  lst.push_back("two");
  CHECK(lst.size() == 2);
  CHECK(lst[0].as_number() == doctest::Approx(1.0));
  CHECK(lst[1].as_text() == "two");
  CHECK_THROWS_AS(lst[2], jilog::type_error);
}

TEST_CASE("node table preserves insertion order and updates existing key") {
  auto t1 = jilog::node::make_table();
  t1.insert_or_assign("a", 1);
  t1.insert_or_assign("b", 2);

  auto t2 = jilog::node::make_table();
  t2.insert_or_assign("b", 2);
  t2.insert_or_assign("a", 1);

  CHECK(t1.contains("a"));
  CHECK_FALSE(t1.contains("c"));
  CHECK(t1["a"].as_number() == doctest::Approx(1.0));
  CHECK_FALSE(t1 == t2);

  t1.insert_or_assign("a", 10);
  CHECK(t1["a"].as_number() == doctest::Approx(10.0));
  CHECK(t1.size() == 2);
}

TEST_CASE("node move leaves source blank") {
  jilog::node src("data");
  jilog::node dst(std::move(src));
  CHECK(dst.is_text());
  CHECK(dst.as_text() == "data");
  CHECK(src.is_blank());
}

TEST_CASE("node deep copy keeps nested lists independent") {
  auto original = jilog::node::make_table();

  original.insert_or_assign("items", jilog::node::make_list());

  original.as_table().at("items").push_back(1);

  auto copy = original;

  REQUIRE(copy == original);

  copy.as_table().at("items").push_back(2);

  CHECK(original["items"].size() == 1);
  CHECK(copy["items"].size() == 2);
  CHECK_FALSE(copy == original);
}

TEST_CASE("missing key throws without inserting it") {
  auto table = jilog::node::make_table();

  CHECK_THROWS_AS(table["missing"], jilog::type_error);

  CHECK(table.size() == 0);
}
