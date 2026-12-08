# Writes a JSON file as a C++ string literal (touch.cpp includes it): cmake -DIN=<json> -DOUT=<inc> -P embed_layout.cmake.
# Raw string pieces of at most 4000 bytes (MSVC limits one literal piece to 16 KB).
file(READ "${IN}" _text)
string(LENGTH "${_text}" _len)
set(_out "// generated from ${IN} by embed_layout.cmake: do not edit\n")
set(_pos 0)
while(_pos LESS _len)
    string(SUBSTRING "${_text}" ${_pos} 4000 _piece)
    string(APPEND _out "R\"SA_TOUCH_JSON(${_piece})SA_TOUCH_JSON\"\n")
    math(EXPR _pos "${_pos} + 4000")
endwhile()
file(WRITE "${OUT}.tmp" "${_out}")
file(COPY_FILE "${OUT}.tmp" "${OUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${OUT}.tmp")
