# Compressed JPEG bytes. Keep the generated lines short enough for MSVC.
file(READ "${IN}" photo HEX)
string(REPEAT "[0-9a-f]" 64 line)
string(REGEX REPLACE "(${line})" "\\1\n" photo "${photo}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," photo "${photo}")
file(WRITE "${OUT}.tmp" "static const unsigned char ${NAME}[] = {\n${photo}\n};\n")
file(RENAME "${OUT}.tmp" "${OUT}")
