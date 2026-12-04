# GenerateBinaryData.cmake
# juceaide を使わずに BinaryData.h / BinaryData.cpp を生成する（Windows の日本語パスでも安全）
if(NOT DEFINED INPUT OR NOT DEFINED OUT_H OR NOT DEFINED OUT_CPP OR NOT DEFINED SYMBOL)
    message(FATAL_ERROR "INPUT, OUT_H, OUT_CPP, and SYMBOL must be defined")
endif()

file(READ "${INPUT}" hex HEX)
string(LENGTH "${hex}" hexLen)
math(EXPR byteSize "${hexLen} / 2")

string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
set(p8 "0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],")
string(REGEX REPLACE "(${p8}${p8})" "    \\1\n" bytes "${bytes}")

get_filename_component(outDir "${OUT_H}" DIRECTORY)
file(MAKE_DIRECTORY "${outDir}")

set(headerContent
"#pragma once
// 自動生成（cmake/GenerateBinaryData.cmake）。編集しないこと
namespace BinaryData
{
    extern const char* ${SYMBOL};
    inline constexpr int ${SYMBOL}Size = ${byteSize};
}
")

set(sourceContent
"#include \"BinaryData.h\"
// 自動生成（cmake/GenerateBinaryData.cmake）。編集しないこと
namespace BinaryData
{
    static const unsigned char ${SYMBOL}_bytes[] = {
${bytes}
    };
    const char* ${SYMBOL} = reinterpret_cast<const char*> (${SYMBOL}_bytes);
}
")

file(WRITE "${OUT_H}" "${headerContent}")
file(WRITE "${OUT_CPP}" "${sourceContent}")
