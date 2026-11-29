# cmake -DINPUT=file -DOUTPUT=header -DSYMBOL=name -P embed_text.cmake
# Writes `inline constexpr char SYMBOL[] = {...};` holding INPUT's bytes and a
# terminating zero: a char array rather than a string literal, whose length
# MSVC limits (16 KB per piece, 64 KB in all).
file(READ "${INPUT}" bytes HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "'\\\\x\\1'," bytes "${bytes}")
string(REPEAT "'\\\\x[0-9a-f][0-9a-f]'," 16 line)
string(REGEX REPLACE "(${line})" "\\1\n" bytes "${bytes}")
get_filename_component(name "${INPUT}" NAME)
file(WRITE "${OUTPUT}.part" "// Generated from ${name}\n#pragma once\n\ninline constexpr char ${SYMBOL}[] = {\n${bytes}'\\0'};\n")
file(RENAME "${OUTPUT}.part" "${OUTPUT}")
