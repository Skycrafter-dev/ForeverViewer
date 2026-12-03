# cmake -DINPUT=file -DOUTPUT=header -DSYMBOL=name -P embed_text.cmake
# Writes `inline constexpr char SYMBOL[] = {...};` holding INPUT's bytes and a
# terminating zero: a char array rather than a string literal, whose length
# MSVC limits (16 KB per piece, 64 KB in all). A line
# `#pragma fv_include "path"` (relative to INPUT's directory) is replaced by
# that file's bytes.
file(READ "${INPUT}" text)
get_filename_component(directory "${INPUT}" DIRECTORY)
string(REGEX MATCHALL "#pragma fv_include \"[^\"]+\"\n" includes "${text}")
foreach(include IN LISTS includes)
    string(REGEX REPLACE "#pragma fv_include \"([^\"]+)\"\n" "\\1" path "${include}")
    file(READ "${directory}/${path}" piece)
    string(REPLACE "${include}" "${piece}" text "${text}")
endforeach()
file(WRITE "${OUTPUT}.text" "${text}")
file(READ "${OUTPUT}.text" bytes HEX)
file(REMOVE "${OUTPUT}.text")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "'\\\\x\\1'," bytes "${bytes}")
string(REPEAT "'\\\\x[0-9a-f][0-9a-f]'," 16 line)
string(REGEX REPLACE "(${line})" "\\1\n" bytes "${bytes}")
get_filename_component(name "${INPUT}" NAME)
file(WRITE "${OUTPUT}.part" "// Generated from ${name}\n#pragma once\n\ninline constexpr char ${SYMBOL}[] = {\n${bytes}'\\0'};\n")
file(RENAME "${OUTPUT}.part" "${OUTPUT}")
