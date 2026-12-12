# cmake -DIN=file -DOUT=file.c -P embed.cmake: IN as `font_data[]` / `font_size` in C
file(READ ${IN} hex HEX)
string(LENGTH "${hex}" n)
math(EXPR size "${n} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
file(WRITE ${OUT} "const unsigned char font_data[] = {${bytes}};\nconst unsigned int font_size = ${size};\n")
