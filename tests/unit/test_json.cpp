#include <gtest/gtest.h>

#include <string>

#include "base/json.hpp"

TEST(JsonTest, ParsesPrimitivesArraysAndObjects) {
    const std::string raw = R"({
        "version": 1,
        "ratio": 1.5,
        "ok": true,
        "nothing": null,
        "items": ["a", "b\n\t\"c", "\u3042", "\uD83D\uDE00"],
        "nested": {"k": -42}
    })";
    auto parsed = rdm::JsonValue::Parse(raw);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().ToString();
    ASSERT_TRUE(parsed->IsObject());
    const auto& obj = parsed->AsObject();
    EXPECT_EQ(obj.at("version").AsInt(), 1);
    EXPECT_DOUBLE_EQ(obj.at("ratio").AsDouble(), 1.5);
    EXPECT_TRUE(obj.at("ok").AsBool());
    EXPECT_TRUE(obj.at("nothing").IsNull());
    const auto& items = obj.at("items").AsArray();
    ASSERT_EQ(items.size(), 4U);
    EXPECT_EQ(items[1].AsString(), "b\n\t\"c");
    EXPECT_EQ(items[2].AsString(), "\xE3\x81\x82");
    EXPECT_EQ(items[3].AsString(), "\xF0\x9F\x98\x80");
    EXPECT_EQ(obj.at("nested").AsObject().at("k").AsInt(), -42);

    const std::string dumped = parsed->Dump();
    auto reparsed = rdm::JsonValue::Parse(dumped);
    ASSERT_TRUE(reparsed.has_value());
    EXPECT_EQ(reparsed->AsObject().at("nested").AsObject().at("k").AsInt(), -42);
}

TEST(JsonTest, RejectsTrailingGarbageAndExcessiveDepth) {
    EXPECT_FALSE(rdm::JsonValue::Parse("{\"a\":1} trailing").has_value());
    EXPECT_FALSE(rdm::JsonValue::Parse("{\"a\":}").has_value());

    std::string deep(100, '[');
    deep += std::string(100, ']');
    EXPECT_FALSE(rdm::JsonValue::Parse(deep).has_value());
}
