# Turns a binary file into a C++ source with an unsigned char array.
# Usage: cmake -DIN=<file> -DOUT=<file.cpp> -DSYMBOL=<name> -P EmbedFile.cmake
file(READ "${IN}" HEX HEX)
string(LENGTH "${HEX}" LEN)
math(EXPR BYTES "${LEN} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," BODY "${HEX}")
string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],){32})" "\\1\n" BODY "${BODY}")
get_filename_component(DIR "${OUT}" DIRECTORY)
file(MAKE_DIRECTORY "${DIR}")
file(WRITE "${OUT}" "// Generated from ${IN} by cmake/EmbedFile.cmake. Do not edit.\n#include <cstddef>\nextern const unsigned char ${SYMBOL}[] = {\n${BODY}\n};\nextern const std::size_t ${SYMBOL}_size = ${BYTES};\n")
