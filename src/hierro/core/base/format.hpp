#pragma once

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>

namespace hierro {
namespace format_detail {

  struct FormatSpec {
    char fill = ' ';
    char align = 0; // '<', '>', '^', or 0 for the type default.
    bool zero_pad = false;
    bool alternate = false;
    char sign = 0; // '+', '-', ' ', or 0.
    int width = 0;
    int precision = -1;
    char type = 0;
  };

  inline bool is_digit(char value) {
    return value >= '0' && value <= '9';
  }

  inline bool is_alignment(char value) {
    return value == '<' || value == '>' || value == '^';
  }

  inline bool is_supported_type(char value) {
    switch (value) {
      case 'd':
      case 'i':
      case 'u':
      case 'x':
      case 'X':
      case 'o':
      case 'b':
      case 'B':
      case 'f':
      case 'F':
      case 'e':
      case 'E':
      case 'g':
      case 'G':
      case 's':
      case 'c':
      case '?':
        return true;
      default:
        return false;
    }
  }

  inline bool parse_format_spec(std::string_view text, FormatSpec& spec) {
    size_t index = 0;
    if (text.size() >= 2 && is_alignment(text[1])) {
      spec.fill = text[0];
      spec.align = text[1];
      index = 2;
    } else if (!text.empty() && is_alignment(text[0])) {
      spec.align = text[0];
      index = 1;
    }

    if (index < text.size() && (text[index] == '+' || text[index] == '-' || text[index] == ' ')) {
      spec.sign = text[index];
      ++index;
    }
    if (index < text.size() && text[index] == '#') {
      spec.alternate = true;
      ++index;
    }
    if (index < text.size() && text[index] == '0') {
      spec.zero_pad = true;
      ++index;
    }

    constexpr int max_width = 4096;
    if (index < text.size() && is_digit(text[index])) {
      int width = 0;
      while (index < text.size() && is_digit(text[index])) {
        const int digit = text[index] - '0';
        if (width > (max_width - digit) / 10) {
          return false;
        }
        width = width * 10 + digit;
        ++index;
      }
      spec.width = width;
    }

    constexpr int max_precision = 128;
    if (index < text.size() && text[index] == '.') {
      ++index;
      if (index >= text.size() || !is_digit(text[index])) {
        return false;
      }
      int precision = 0;
      while (index < text.size() && is_digit(text[index])) {
        const int digit = text[index] - '0';
        if (precision > (max_precision - digit) / 10) {
          return false;
        }
        precision = precision * 10 + digit;
        ++index;
      }
      spec.precision = precision;
    }

    if (index < text.size()) {
      const char type = text[index++];
      if (index != text.size() || !is_supported_type(type)) {
        return false;
      }
      spec.type = type;
    }
    return true;
  }

  inline size_t text_width(std::string_view value) {
    size_t width = 0;
    for (const char raw : value) {
      const auto byte = static_cast<unsigned char>(raw);
      if ((byte & 0xC0u) != 0x80u) {
        ++width;
      }
    }
    return width;
  }

  inline void append_raw(std::string& out, std::string_view value) {
    if (!value.empty()) {
      out.append(value.data(), value.size());
    }
  }

  inline void append_padded(
    std::string& out,
    std::string_view value,
    const FormatSpec& spec,
    char default_align
  ) {
    const size_t width = text_width(value);
    if (spec.width <= 0 || width >= static_cast<size_t>(spec.width)) {
      append_raw(out, value);
      return;
    }
    const size_t pad = static_cast<size_t>(spec.width) - width;
    const char align = spec.align ? spec.align : default_align;
    if (align == '>') {
      out.append(pad, spec.fill);
      append_raw(out, value);
      return;
    }
    if (align == '^') {
      const size_t left = pad / 2;
      out.append(left, spec.fill);
      append_raw(out, value);
      out.append(pad - left, spec.fill);
      return;
    }
    append_raw(out, value);
    out.append(pad, spec.fill);
  }

  inline bool is_integer_type(char type) {
    return type == 'd' || type == 'i' || type == 'u' || type == 'x' || type == 'X' || type == 'o'
      || type == 'b' || type == 'B';
  }

  inline bool is_float_type(char type) {
    return type == 'f' || type == 'F' || type == 'e' || type == 'E' || type == 'g' || type == 'G';
  }

  inline void append_uppercase(std::string& value) {
    for (char& ch : value) {
      if (ch >= 'a' && ch <= 'z') {
        ch = static_cast<char>(ch - 'a' + 'A');
      }
    }
  }

  template<typename T>
  inline void append_integer_digits(T value, int base, std::string& digits) {
    char buffer[80];
    const std::to_chars_result result = base == 10
      ? std::to_chars(buffer, buffer + sizeof(buffer), value)
      : std::to_chars(buffer, buffer + sizeof(buffer), static_cast<uint64_t>(value), base);
    if (result.ec != std::errc {}) {
      digits = "0";
      return;
    }
    digits.assign(buffer, result.ptr);
  }

  template<typename T>
  inline void append_integer(std::string& out, T value, const FormatSpec& spec) {
    if (!is_integer_type(spec.type) && spec.type != 0) {
      FormatSpec plain;
      append_integer(out, value, plain);
      return;
    }
    const char type = spec.type;
    const bool decimal = type == 0 || type == 'd' || type == 'i' || type == 'u';
    int base = 10;
    if (type == 'x' || type == 'X') {
      base = 16;
    } else if (type == 'o') {
      base = 8;
    } else if (type == 'b' || type == 'B') {
      base = 2;
    }

    std::string digits;
    append_integer_digits(value, base, digits);
    std::string sign;
    if (decimal && !digits.empty() && digits.front() == '-') {
      sign = "-";
      digits.erase(digits.begin());
    } else if (decimal && spec.sign == '+') {
      sign = "+";
    } else if (decimal && spec.sign == ' ') {
      sign = " ";
    }
    if (type == 'X') {
      append_uppercase(digits);
    }

    std::string prefix;
    if (spec.alternate && !decimal) {
      if (type == 'x') {
        prefix = "0x";
      } else if (type == 'X') {
        prefix = "0X";
      } else if (type == 'o') {
        prefix = "0";
      } else if (type == 'b') {
        prefix = "0b";
      } else if (type == 'B') {
        prefix = "0B";
      }
    }

    const size_t body_width = sign.size() + prefix.size() + text_width(digits);
    if (spec.width <= 0 || body_width >= static_cast<size_t>(spec.width)) {
      out.append(sign);
      out.append(prefix);
      out.append(digits);
      return;
    }
    const size_t pad = static_cast<size_t>(spec.width) - body_width;
    if (spec.align == 0 && spec.zero_pad) {
      out.append(sign);
      out.append(prefix);
      out.append(pad, '0');
      out.append(digits);
      return;
    }
    const char align = spec.align ? spec.align : '>';
    if (align == '^') {
      const size_t left = pad / 2;
      out.append(left, spec.fill);
      out.append(sign);
      out.append(prefix);
      out.append(digits);
      out.append(pad - left, spec.fill);
      return;
    }
    if (align == '<') {
      out.append(sign);
      out.append(prefix);
      out.append(digits);
      out.append(pad, spec.fill);
      return;
    }
    out.append(pad, spec.fill);
    out.append(sign);
    out.append(prefix);
    out.append(digits);
  }

  template<typename T>
  inline void append_floating(std::string& out, T value, const FormatSpec& spec) {
    if (!is_float_type(spec.type) && spec.type != 0) {
      FormatSpec plain;
      append_floating(out, value, plain);
      return;
    }
    const char type = spec.type;
    std::chars_format format = std::chars_format::general;
    if (type == 'f' || type == 'F') {
      format = std::chars_format::fixed;
    } else if (type == 'e' || type == 'E') {
      format = std::chars_format::scientific;
    }

    char buffer[512];
    std::to_chars_result result;
    if (spec.precision >= 0) {
      result = std::to_chars(buffer, buffer + sizeof(buffer), value, format, spec.precision);
    } else {
      result = std::to_chars(buffer, buffer + sizeof(buffer), value, format);
    }
    if (result.ec != std::errc {}) {
      if (spec.type != 0 || spec.precision >= 0) {
        FormatSpec plain;
        append_floating(out, value, plain);
      } else {
        out.push_back('0');
      }
      return;
    }
    std::string digits(buffer, result.ptr);
    if (type == 'E' || type == 'F' || type == 'G') {
      append_uppercase(digits);
    }
    std::string sign;
    if (!digits.empty() && digits.front() == '-') {
      sign = "-";
      digits.erase(digits.begin());
    } else if (spec.sign == '+' && !std::isnan(value) && !std::isinf(value)) {
      sign = "+";
    } else if (spec.sign == ' ') {
      sign = " ";
    }

    const size_t body_width = sign.size() + text_width(digits);
    if (spec.width <= 0 || body_width >= static_cast<size_t>(spec.width)) {
      out.append(sign);
      out.append(digits);
      return;
    }
    const size_t pad = static_cast<size_t>(spec.width) - body_width;
    if (spec.align == 0 && spec.zero_pad) {
      out.append(sign);
      out.append(pad, '0');
      out.append(digits);
      return;
    }
    const char align = spec.align ? spec.align : '>';
    if (align == '^') {
      const size_t left = pad / 2;
      out.append(left, spec.fill);
      out.append(sign);
      out.append(digits);
      out.append(pad - left, spec.fill);
      return;
    }
    if (align == '<') {
      out.append(sign);
      out.append(digits);
      out.append(pad, spec.fill);
      return;
    }
    out.append(pad, spec.fill);
    out.append(sign);
    out.append(digits);
  }

  inline void append_string(std::string& out, std::string_view value, const FormatSpec& spec) {
    if (spec.precision >= 0) {
      FormatSpec plain;
      append_padded(out, value, plain, '<');
      return;
    }
    if (spec.type != 0 && spec.type != 's' && spec.type != 'c' && spec.type != '?') {
      FormatSpec plain;
      append_padded(out, value, plain, '<');
      return;
    }
    append_padded(out, value, spec, '<');
  }

  template<typename T>
  inline void append_value(std::string& out, const T& value, const FormatSpec& spec);

  template<typename T>
  inline void append_default(std::string& out, const T& value) {
    FormatSpec plain;
    append_value(out, value, plain);
  }

  template<typename T>
  inline void append_value(std::string& out, const T& value, const FormatSpec& spec) {
    using U = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<U, std::string>) {
      append_string(out, value, spec);
    } else if constexpr (std::is_same_v<U, std::string_view>) {
      append_string(out, value, spec);
    } else if constexpr (std::is_same_v<U, const char*> || std::is_same_v<U, char*>) {
      append_string(out, value ? std::string_view(value) : std::string_view("<null>"), spec);
    } else if constexpr (
      std::is_array_v<U> && std::is_same_v<std::remove_cv_t<std::remove_extent_t<U>>, char>
    ) {
      const size_t length = std::char_traits<char>::length(value);
      append_string(out, std::string_view(value, length), spec);
    } else if constexpr (std::is_same_v<U, bool>) {
      append_string(out, value ? std::string_view("true") : std::string_view("false"), spec);
    } else if constexpr (std::is_same_v<U, char>) {
      if (is_integer_type(spec.type)) {
        append_integer(out, static_cast<int>(value), spec);
      } else if (spec.type == 0 || spec.type == 'c' || spec.type == 's') {
        const char bytes[1] { value };
        if (spec.precision >= 0) {
          FormatSpec plain;
          append_padded(out, std::string_view(bytes, 1), plain, '<');
        } else {
          append_padded(out, std::string_view(bytes, 1), spec, '<');
        }
      } else {
        out.push_back(value);
      }
    } else if constexpr (std::is_enum_v<U>) {
      append_value(out, static_cast<std::underlying_type_t<U>>(value), spec);
    } else if constexpr (std::is_integral_v<U>) {
      append_integer(out, value, spec);
    } else if constexpr (std::is_floating_point_v<U>) {
      append_floating(out, value, spec);
    } else if constexpr (requires(std::ostream& stream, const U& item) { stream << item; }) {
      std::ostringstream stream;
      stream << value;
      append_string(out, stream.str(), spec);
    } else {
      out.append("<?>");
    }
  }

  template<typename T>
  inline void append_formatted(std::string& out, const T& value, std::string_view spec_text) {
    if (!spec_text.empty() && spec_text.front() == ':') {
      spec_text.remove_prefix(1);
    }
    FormatSpec spec;
    if (!parse_format_spec(spec_text, spec)) {
      append_default(out, value);
      return;
    }
    append_value(out, value, spec);
  }

  inline void format_into(std::string& out, std::string_view fmt) {
    for (size_t i = 0; i < fmt.size();) {
      if (fmt[i] == '{' && i + 1 < fmt.size() && fmt[i + 1] == '{') {
        out.push_back('{');
        i += 2;
      } else if (fmt[i] == '}' && i + 1 < fmt.size() && fmt[i + 1] == '}') {
        out.push_back('}');
        i += 2;
      } else {
        out.push_back(fmt[i]);
        ++i;
      }
    }
  }

  template<typename T, typename... Rest>
  inline void
  format_into(std::string& out, std::string_view fmt, const T& value, const Rest&... rest) {
    for (size_t i = 0; i < fmt.size();) {
      const char ch = fmt[i];
      if (ch == '{' && i + 1 < fmt.size() && fmt[i + 1] == '{') {
        out.push_back('{');
        i += 2;
        continue;
      }
      if (ch == '}' && i + 1 < fmt.size() && fmt[i + 1] == '}') {
        out.push_back('}');
        i += 2;
        continue;
      }
      if (ch == '{') {
        const auto close = fmt.find('}', i + 1);
        if (close == std::string_view::npos) {
          out.append(fmt.substr(i));
          return;
        }
        const auto spec = fmt.substr(i + 1, close - i - 1);
        append_formatted(out, value, spec);
        format_into(out, fmt.substr(close + 1), rest...);
        return;
      }
      out.push_back(ch);
      ++i;
    }
    // Extra arguments are ignored instead of throwing under -fno-exceptions.
  }

} // namespace format_detail

template<typename... Args>
inline void format_to(std::string& out, std::string_view fmt, const Args&... args) {
  format_detail::format_into(out, fmt, args...);
}

template<typename... Args>
inline std::string format(std::string_view fmt, const Args&... args) {
  std::string result;
  result.reserve(fmt.size() + 32);
  format_detail::format_into(result, fmt, args...);
  return result;
}

} // namespace hierro
