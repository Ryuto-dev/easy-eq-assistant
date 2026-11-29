# ビルドごとに実行され、git のコミット・未コミット変更の有無・ビルド日時を BuildInfo.h に書く。
# 現場の不具合報告を、どのコードで起きたかに結び付けるため（スプラッシュ・ログ・About に表示）。
# 内容が変わらなければファイルを書き換えない（無駄な再コンパイルを避ける）
execute_process(COMMAND "${GIT}" rev-parse --short=8 HEAD
                WORKING_DIRECTORY "${SRC}" OUTPUT_VARIABLE hash OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND "${GIT}" status --porcelain --untracked-files=no --ignore-submodules=all
                WORKING_DIRECTORY "${SRC}" OUTPUT_VARIABLE dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(hash STREQUAL "")
    set(hash "unknown")
endif()
if(NOT dirty STREQUAL "")
    set(hash "${hash}+dirty")
endif()
string(TIMESTAMP built "%Y-%m-%d %H:%M")

set(content "#pragma once\n// 自動生成（cmake/BuildInfo.cmake）。編集しないこと\nnamespace eeq::buildinfo\n{\n    inline constexpr const char* version = \"${VERSION}\";\n    inline constexpr const char* commit = \"${hash}\";\n    inline constexpr const char* builtAt = \"${built}\";\n}\n")
if(EXISTS "${OUT}")
    file(READ "${OUT}" old)
endif()
# 日時だけの違いでは書き換えない（コミットが変わったときだけ再コンパイルさせる）
string(REGEX REPLACE "builtAt = \"[^\"]*\"" "" oldCmp "${old}")
string(REGEX REPLACE "builtAt = \"[^\"]*\"" "" newCmp "${content}")
if(NOT oldCmp STREQUAL newCmp)
    file(WRITE "${OUT}" "${content}")
endif()
