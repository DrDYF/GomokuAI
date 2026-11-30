#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace neural::json {
// 只服务数据集契约的严格解析器：拒绝尾随内容、NaN/Infinity 和过深嵌套，宁可报错也不猜。
struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object } type=Type::Null;
    bool boolean=false;
    double number=0;
    std::string text;
    std::vector<Value> items;
    std::vector<std::pair<std::string,Value>> fields;
    const Value* get(std::string_view key) const;
    bool isInt() const;
};
bool parse(std::string_view input,Value& out,std::string& error);
std::string quote(std::string_view text);
// 写出可往返的 double；调用方须先保证有限。
std::string number(double v);
}
