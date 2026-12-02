module;
#include <ft2build.h>
#include FT_FREETYPE_H

export module interop.freetype;

namespace hitagi::interop {
inline constexpr auto ft_load_default       = FT_LOAD_DEFAULT;
inline constexpr auto ft_load_no_bitmap     = FT_LOAD_NO_BITMAP;
inline constexpr auto ft_load_render        = FT_LOAD_RENDER;
inline constexpr auto ft_load_target_normal = FT_LOAD_TARGET_NORMAL;
inline constexpr auto ft_face_flag_kerning  = FT_FACE_FLAG_KERNING;
}  // namespace hitagi::interop
#undef FT_LOAD_DEFAULT
#undef FT_LOAD_NO_BITMAP
#undef FT_LOAD_RENDER
#undef FT_LOAD_TARGET_NORMAL
#undef FT_FACE_FLAG_KERNING

export {
    using ::FT_Done_Face;
    using ::FT_Done_FreeType;
    using ::FT_Face;
    using ::FT_Get_Char_Index;
    using ::FT_Get_Kerning;
    using ::FT_Init_FreeType;
    using ::FT_KERNING_DEFAULT;
    using ::FT_Library;
    using ::FT_Load_Glyph;
    using ::FT_Long;
    using ::FT_New_Memory_Face;
    using ::FT_PIXEL_MODE_GRAY;
    using ::FT_Set_Pixel_Sizes;
    using ::FT_UInt;
    using ::FT_Vector;
    inline constexpr auto FT_LOAD_DEFAULT       = hitagi::interop::ft_load_default;
    inline constexpr auto FT_LOAD_NO_BITMAP     = hitagi::interop::ft_load_no_bitmap;
    inline constexpr auto FT_LOAD_RENDER        = hitagi::interop::ft_load_render;
    inline constexpr auto FT_LOAD_TARGET_NORMAL = hitagi::interop::ft_load_target_normal;
    inline constexpr auto FT_FACE_FLAG_KERNING  = hitagi::interop::ft_face_flag_kerning;
}
