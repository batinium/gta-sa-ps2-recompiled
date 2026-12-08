# Writes a binary file (a font) as a C++ byte array (ui_font.cpp includes it):
#   cmake -DIN=<font> -DOUT=<inc> -P embed_font.cmake
# 32 bytes a line. An empty array when IN does not exist (the UI then uses Dear ImGui's own font).
set(_out "// generated from ${IN} by embed_font.cmake: do not edit\n")
if(EXISTS "${IN}")
    file(READ "${IN}" _hex HEX)
    string(REPEAT "[0-9a-f]" 64 _line)
    string(REGEX REPLACE "(${_line})" "\\1\n" _hex "${_hex}")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hex "${_hex}")
    string(APPEND _out "#define SA_UI_FONT_EMBEDDED 1\nstatic const unsigned char kUiFont[] = {\n${_hex}\n};\n")
else()
    string(APPEND _out "#define SA_UI_FONT_EMBEDDED 0\nstatic const unsigned char kUiFont[] = {0};\n")
endif()
file(WRITE "${OUT}.tmp" "${_out}")
file(COPY_FILE "${OUT}.tmp" "${OUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${OUT}.tmp")
