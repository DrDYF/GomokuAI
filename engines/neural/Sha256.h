#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace neural {
// 训练报告要锁定数据与权重指纹；自带实现，训练器不依赖 Python 或系统加密库。
class Sha256 {
public:
    Sha256();
    void update(std::string_view bytes);
    std::string hex();
private:
    void block(const unsigned char* p);
    std::uint32_t h_[8];
    unsigned char buf_[64];
    std::size_t used_=0;
    std::uint64_t bytes_=0;
};
std::string sha256Hex(std::string_view bytes);
// 读取失败返回空串，调用方必须当作错误处理。
std::string sha256File(const std::filesystem::path& path);
}
