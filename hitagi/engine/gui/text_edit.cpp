export module gui:text_edit;
import std;
import hid;

export namespace hitagi::gui {

struct TextEditResult {
    bool changed = false, submitted = false, cancelled = false, blurred = false;
};

class TextEditState {
public:
    // Cursor/anchor/preedit_cursor use UTF-8 byte boundaries, never UTF-16 units.
    std::pmr::string text, preedit;
    std::size_t      cursor = 0, anchor = 0, preedit_cursor = 0;
    bool             composing = false;

    void Begin(std::string_view value) {
        text       = value;
        m_Original = value;
        cursor = anchor = text.size();
        CancelComposition();
    }
    auto Selection() const -> std::pair<std::size_t, std::size_t> { return std::minmax(cursor, anchor); }
    void SelectAll() {
        anchor = 0;
        cursor = text.size();
    }
    void CancelComposition() {
        preedit.clear();
        preedit_cursor = 0;
        composing      = false;
    }

    auto Replace(std::string_view value) -> bool {
        // Native commit may contain CR/LF or tabs (paste); single-line editing
        // excludes all ASCII controls. Invalid UTF-8 is not synthesized here.
        std::pmr::string filtered;
        for (unsigned char c : value)
            if (c >= 32 && c != 127) filtered += static_cast<char>(c);
        const auto [first, last] = Selection();
        const bool changed       = std::string_view(text).substr(first, last - first) != filtered;
        text.replace(first, last - first, filtered);
        cursor = anchor = first + filtered.size();
        return changed;
    }
    auto Key(hid::VirtualKeyCode key, bool shift = false, bool control = false) -> TextEditResult {
        TextEditResult result;
        using K = hid::VirtualKeyCode;
        if (key == K::KEY_ESCAPE) {
            if (composing) {
                CancelComposition();
                return result;
            }
            result.changed = text != m_Original;
            text           = m_Original;
            cursor = anchor  = text.size();
            result.cancelled = true;
            return result;
        }
        if (composing) return result;  // IME owns navigation/deletion until End/Commit.
        const auto [first, last] = Selection();
        switch (key) {
            case K::KEY_A:
                if (control) SelectAll();
                break;
            case K::KEY_LEFT:
                cursor = !shift && first != last ? first : Previous(text, cursor);
                if (!shift) anchor = cursor;
                break;
            case K::KEY_RIGHT:
                cursor = !shift && first != last ? last : Next(text, cursor);
                if (!shift) anchor = cursor;
                break;
            case K::KEY_HOME:
                cursor = 0;
                if (!shift) anchor = cursor;
                break;
            case K::KEY_END:
                cursor = text.size();
                if (!shift) anchor = cursor;
                break;
            case K::KEY_BACKSPACE:
                if (first == last) anchor = Previous(text, cursor);
                result.changed = Replace("");
                break;
            case K::KEY_DELETE:
                if (first == last) anchor = Next(text, cursor);
                result.changed = Replace("");
                break;
            case K::KEY_ENTER:
                result.submitted = true;
                m_Original       = text;
                break;
            default:
                break;
        }
        return result;
    }
    auto Handle(const hid::TextInputEvent& event) -> TextEditResult {
        TextEditResult result;
        using Kind = hid::TextInputEvent::Kind;
        switch (event.kind) {
            case Kind::Start:
                CancelComposition();
                composing = true;
                break;
            case Kind::Update: {
                composing  = true;
                preedit    = Utf8(event.text);
                auto caret = std::min<std::size_t>(event.caret, event.text.size());
                if (caret && caret < event.text.size() && event.text[caret] >= 0xdc00 && event.text[caret] <= 0xdfff &&
                    event.text[caret - 1] >= 0xd800 && event.text[caret - 1] <= 0xdbff) --caret;
                preedit_cursor = Utf8(std::u16string_view(event.text).substr(0, caret)).size();
                break;
            }
            case Kind::Commit:
                result.changed = Replace(Utf8(event.text));
                CancelComposition();
                break;
            case Kind::End:
                CancelComposition();
                break;
            case Kind::Key:
                return Key(static_cast<hid::VirtualKeyCode>(event.key), event.shift, event.control);
            case Kind::Blur:
                CancelComposition();
                result.blurred = true;
                break;
            case Kind::Select:
                CancelComposition();
                anchor = Utf16ToUtf8Offset(text, event.anchor);
                cursor = Utf16ToUtf8Offset(text, event.caret);
                break;
        }
        return result;
    }
    static auto Utf16ToUtf8Offset(std::string_view utf8, std::uint32_t utf16_units) -> std::size_t {
        std::size_t   pos   = 0;
        std::uint32_t units = 0;
        while (pos < utf8.size() && units < utf16_units) {
            const auto        next = Next(utf8, pos);
            const std::size_t len  = next - pos;
            units += (len >= 4) ? 2u : 1u;
            pos = next;
        }
        return pos;
    }
    static auto Previous(std::string_view text, std::size_t position) -> std::size_t {
        if (!position) return 0;
        --position;
        while (position && (static_cast<unsigned char>(text[position]) & 0xc0) == 0x80) --position;
        return position;
    }
    static auto Next(std::string_view text, std::size_t position) -> std::size_t {
        if (position >= text.size()) return text.size();
        ++position;
        while (position < text.size() && (static_cast<unsigned char>(text[position]) & 0xc0) == 0x80) ++position;
        return position;
    }
    static auto Utf8(std::u16string_view text) -> std::pmr::string {
        std::pmr::string result;
        for (std::size_t i = 0; i < text.size(); ++i) {
            std::uint32_t cp = text[i];
            if (cp >= 0xd800 && cp <= 0xdbff) {
                if (i + 1 < text.size() && text[i + 1] >= 0xdc00 && text[i + 1] <= 0xdfff)
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (text[++i] - 0xdc00);
                else
                    cp = 0xfffd;
            } else if (cp >= 0xdc00 && cp <= 0xdfff)
                cp = 0xfffd;
            if (cp < 0x80)
                result += static_cast<char>(cp);
            else if (cp < 0x800) {
                result += static_cast<char>(0xc0 | (cp >> 6));
                result += static_cast<char>(0x80 | (cp & 63));
            } else if (cp < 0x10000) {
                result += static_cast<char>(0xe0 | (cp >> 12));
                result += static_cast<char>(0x80 | ((cp >> 6) & 63));
                result += static_cast<char>(0x80 | (cp & 63));
            } else {
                result += static_cast<char>(0xf0 | (cp >> 18));
                result += static_cast<char>(0x80 | ((cp >> 12) & 63));
                result += static_cast<char>(0x80 | ((cp >> 6) & 63));
                result += static_cast<char>(0x80 | (cp & 63));
            }
        }
        return result;
    }

private:
    std::pmr::string m_Original;
};

}  // namespace hitagi::gui
