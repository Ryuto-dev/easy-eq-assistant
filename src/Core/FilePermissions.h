#pragma once

#include "Core/JuceModules.h"

namespace eeq::core
{

/** ファイルを現在の実行ユーザー（所有者）のみ読み書き可能に制限する（#179）。
    - macOS / Linux / BSD: chmod 0600
    - Windows: Win32 SetNamedSecurityInfoW で現在ユーザーの SID のみに GENERIC_READ | GENERIC_WRITE を付与し、
      PROTECTED_DACL_SECURITY_INFORMATION で親ディレクトリからの継承 DACL を遮断する */
bool restrictFileToOwner (const juce::File& file, juce::String* errorOut = nullptr);

} // namespace eeq::core
