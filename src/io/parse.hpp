#pragma once

#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ecg::io::detail {

inline std::string_view trim(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

template<typename T>
T number(std::string_view text, std::string_view description) {
    if (text.starts_with('+')) {
        text.remove_prefix(1);
    }
    if (text.empty()) {
        throw std::runtime_error("missing " + std::string(description));
    }
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        throw std::runtime_error("invalid " + std::string(description));
    }
    return value;
}

}  // namespace ecg::io::detail
