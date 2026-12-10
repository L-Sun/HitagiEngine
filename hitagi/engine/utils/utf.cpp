export module utils:utf;
import std;

export namespace hitagi::utils {

// Decodes one UTF-8 scalar value at `offset` and advances `offset`.
// Invalid bytes (overlong sequences, UTF-16 surrogates, truncated sequences, or > U+10FFFF)
// consume one byte and return U+FFFD.
constexpr auto decode_utf8(std::string_view text, std::size_t& offset) noexcept -> char32_t {
    if (offset >= text.size()) return U'\uFFFD';
    const auto first = static_cast<unsigned char>(text[offset++]);
    if (first < 0x80) return first;
    const unsigned count = (first >= 0xC2 && first <= 0xDF) ? 1u
                         : (first >= 0xE0 && first <= 0xEF) ? 2u
                         : (first >= 0xF0 && first <= 0xF4) ? 3u
                                                            : 0u;
    if (count == 0u || offset + count > text.size()) return U'\uFFFD';

    char32_t cp = first & (0x7Fu >> count);
    for (unsigned i = 0; i < count; ++i) {
        const auto c = static_cast<unsigned char>(text[offset + i]);
        if ((c & 0xC0u) != 0x80u) return U'\uFFFD';
        cp = (cp << 6) | (c & 0x3Fu);
    }
    if ((count == 1u && cp < 0x80u) ||
        (count == 2u && cp < 0x800u) ||
        (count == 3u && cp < 0x10000u) ||
        cp > 0x10FFFFu ||
        (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return U'\uFFFD';
    }
    offset += count;
    return cp;
}

constexpr auto prev_utf8_char(std::string_view text, std::size_t position) noexcept -> std::size_t {
    if (position == 0u) return 0u;
    position = std::min(position, text.size()) - 1u;
    while (position > 0u && (static_cast<unsigned char>(text[position]) & 0xC0u) == 0x80u) {
        --position;
    }
    return position;
}

constexpr auto next_utf8_char(std::string_view text, std::size_t position) noexcept -> std::size_t {
    if (position >= text.size()) return text.size();
    ++position;
    while (position < text.size() && (static_cast<unsigned char>(text[position]) & 0xC0u) == 0x80u) {
        ++position;
    }
    return position;
}

inline auto utf8_to_utf16(std::string_view utf8) -> std::u16string {
    std::u16string out;
    out.reserve(utf8.size());
    std::size_t offset = 0;
    while (offset < utf8.size()) {
        const char32_t cp = decode_utf8(utf8, offset);
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            const std::uint32_t v = static_cast<std::uint32_t>(cp) - 0x10000u;
            out.push_back(static_cast<char16_t>(0xD800u | (v >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u | (v & 0x3FFu)));
        }
    }
    return out;
}

inline auto utf16_to_utf8(std::u16string_view utf16) -> std::pmr::string {
    std::pmr::string out;
    out.reserve(utf16.size());
    for (std::size_t i = 0; i < utf16.size(); ++i) {
        std::uint32_t cp = utf16[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
            if (i + 1u < utf16.size() && utf16[i + 1u] >= 0xDC00u && utf16[i + 1u] <= 0xDFFFu) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (utf16[++i] - 0xDC00u);
            } else {
                cp = 0xFFFDu;
            }
        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

constexpr auto utf8_byte_offset_to_utf16(std::string_view utf8, std::size_t byte_offset) noexcept -> std::int32_t {
    const std::size_t limit = std::min(byte_offset, utf8.size());
    std::int32_t      units = 0;
    std::size_t       pos   = 0;
    while (pos < limit) {
        const char32_t cp = decode_utf8(utf8.substr(0, limit), pos);
        units += (cp > 0xFFFFu) ? 2 : 1;
    }
    return units;
}

constexpr auto utf16_offset_to_utf8(std::string_view utf8, std::uint32_t utf16_units) noexcept -> std::size_t {
    std::size_t   pos   = 0;
    std::uint32_t units = 0;
    while (pos < utf8.size() && units < utf16_units) {
        const char32_t cp = decode_utf8(utf8, pos);
        units += (cp > 0xFFFFu) ? 2u : 1u;
    }
    return pos;
}

}  // namespace hitagi::utils
