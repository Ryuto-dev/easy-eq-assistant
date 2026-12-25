cmake_minimum_required(VERSION 3.22)

if(APPLE)
    # 仕様 6.3: macOS 12 以降、Apple Silicon / Intel ユニバーサルバイナリ
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "macOS deployment target" FORCE)
    endif()
    if(NOT DEFINED CMAKE_OSX_ARCHITECTURES OR CMAKE_OSX_ARCHITECTURES STREQUAL "")
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS architectures" FORCE)
    endif()
endif()

project(EasyEQAssistant VERSION 0.3.0 LANGUAGES C CXX)

option(EEQ_ENABLE_INFERNO "Enable optional teodly/inferno Dante bridge" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(APPLE)
    enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # ソースと実行文字セットを UTF-8 に統一する（日本語を含むソース/リテラルのため。仕様 2.）
    add_compile_options(/utf-8)
endif()

# JUCE へのローカルパッチ（上流の修正が入るまでの暫定対応）。サブモジュールの作業ツリーに
# 未適用なら configure 時に当てる。適用済みなら何もしない
#  - juce-coreaudio-listener-race: デバイス切替中の CoreAudio 通知が解放済みの結合デバイスを
#    呼んでクラッシュする問題（2026-11-28 のクラッシュレポート）
find_package(Git REQUIRED)
foreach(eeq_patch IN ITEMS juce-coreaudio-listener-race)
    set(eeq_patch_file "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/${eeq_patch}.patch")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${eeq_patch_file}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/libs/JUCE"
        RESULT_VARIABLE eeq_patch_applied OUTPUT_QUIET ERROR_QUIET)
    if(NOT eeq_patch_applied EQUAL 0)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" apply "${eeq_patch_file}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/libs/JUCE"
            RESULT_VARIABLE eeq_patch_result)
        if(NOT eeq_patch_result EQUAL 0)
            message(FATAL_ERROR "JUCE patch ${eeq_patch} could not be applied")
        endif()
        message(STATUS "Applied JUCE patch: ${eeq_patch}")
    endif()
endforeach()

add_subdirectory(libs/JUCE)

juce_add_gui_app(EasyEQAssistant
    # 実行ファイル名に空白を含めない（CFBundleExecutable "Easy EQ Assistant" のままだと
    # TCC の帰属処理が壊れ、マイク許可ダイアログが出ず自動拒否される）
    PRODUCT_NAME "EasyEQAssistant"
    COMPANY_NAME "Ryuto"
    BUNDLE_ID "com.ryuto.easyeqassistant"
    PLIST_TO_MERGE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/display_name.plist"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/icon_1024.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "このアプリは、スピーカー系の周波数特性を測定するためにマイク入力を使用します。"
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
)

target_include_directories(EasyEQAssistant PRIVATE src)

# ビルド情報（バージョン・コミット・日時）。ビルドのたびに更新する
set(EEQ_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_target(EasyEQBuildInfo
    COMMAND "${CMAKE_COMMAND}" -DGIT=${GIT_EXECUTABLE} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}
            -DOUT=${EEQ_GENERATED_DIR}/BuildInfo.h -DVERSION=${PROJECT_VERSION}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildInfo.cmake"
    BYPRODUCTS "${EEQ_GENERATED_DIR}/BuildInfo.h"
    VERBATIM)
add_dependencies(EasyEQAssistant EasyEQBuildInfo)
target_include_directories(EasyEQAssistant PRIVATE "${EEQ_GENERATED_DIR}")

# スプラッシュ用の画像（BinaryData）。juceaide は Windows の非 ASCII パスで例外終了するため
# CMake スクリプトで直接 BinaryData.h / BinaryData.cpp を生成する
set(EEQ_BINARY_DATA_H "${EEQ_GENERATED_DIR}/BinaryData.h")
set(EEQ_BINARY_DATA_CPP "${EEQ_GENERATED_DIR}/BinaryData.cpp")
add_custom_command(
    OUTPUT "${EEQ_BINARY_DATA_H}" "${EEQ_BINARY_DATA_CPP}"
    COMMAND "${CMAKE_COMMAND}"
        -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/splash_monogram.png
        -DOUT_H=${EEQ_BINARY_DATA_H}
        -DOUT_CPP=${EEQ_BINARY_DATA_CPP}
        -DSYMBOL=splash_monogram_png
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateBinaryData.cmake"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/splash_monogram.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateBinaryData.cmake"
    COMMENT "Generating BinaryData for splash_monogram.png"
    VERBATIM
)
target_sources(EasyEQAssistant PRIVATE "${EEQ_BINARY_DATA_CPP}" "${EEQ_BINARY_DATA_H}")

target_sources(EasyEQAssistant PRIVATE
    src/Main.cpp
    src/MainComponent.cpp
    src/MainComponent.h
    src/Audio/AudioEngine.cpp
    src/Audio/AudioEngine.h
    src/Audio/AggregateDevicePair.cpp
    src/Audio/AggregateDevicePair.h
    src/Audio/AoipTransport.h
    src/Audio/Aes67Transport.h
    src/Audio/Aes67Transport.cpp
    src/Audio/NetInterfaceUtils.h
    src/Audio/NetInterfaceUtils.cpp
    src/Audio/PtpClock.h
    src/Audio/PtpClock.cpp
    src/Audio/DanteProtocol.h
    src/Audio/DanteProtocol.cpp
    src/Audio/DanteMdns.h
    src/Audio/DanteMdns.cpp
    src/Audio/DanteTransport.h
    src/Audio/DanteTransport.cpp
    src/Audio/InfernoBridge.h
    src/Audio/InfernoBridge.cpp
    src/Audio/BuiltInSpeakerKeepAlive.cpp
    src/Audio/BuiltInSpeakerKeepAlive.h
    src/Audio/PinkNoiseGenerator.h
    src/DSP/SampleRingBuffer.h
    src/DSP/TransferFunctionAccumulator.cpp
    src/DSP/TransferFunctionAccumulator.h
    src/DSP/MeasurementEngine.cpp
    src/DSP/MeasurementEngine.h
    src/DSP/DelayEstimator.cpp
    src/DSP/DelayEstimator.h
    src/DSP/ImpulseResponseBuilder.cpp
    src/DSP/ImpulseResponseBuilder.h
    src/DSP/EQProposer.cpp
    src/DSP/EQProposer.h
    src/DSP/RtaSplAnalyzer.cpp
    src/DSP/RtaSplAnalyzer.h
    src/DSP/OctaveSmoother.h
    src/DSP/CoherenceSummary.h
    src/DSP/PEQ.h
    src/DSP/SweepGenerator.h
    src/DSP/Waterfall.h
    src/DSP/MultiTimeWindow.h
    src/UI/LevelMeter.cpp
    src/UI/LevelMeter.h
    src/UI/TopBar.cpp
    src/UI/TopBar.h
    src/UI/BottomBar.cpp
    src/UI/BottomBar.h
    src/UI/SideNav.cpp
    src/UI/SideNav.h
    src/UI/StatusStrip.cpp
    src/UI/StatusStrip.h
    src/UI/SetupPage.cpp
    src/UI/SetupPage.h
    src/UI/ApplyValues.cpp
    src/UI/ApplyValues.h
    src/UI/EeqLookAndFeel.h
    src/Core/MicCalibration.h
    src/UI/FrequencyGraphView.cpp
    src/UI/FrequencyGraphView.h
    src/UI/MeasurementPanel.cpp
    src/UI/MeasurementPanel.h
    src/UI/TransferFunctionTab.cpp
    src/UI/TransferFunctionTab.h
    src/UI/DelayIrTab.cpp
    src/UI/DelayIrTab.h
    src/UI/RtaSplTab.cpp
    src/UI/RtaSplTab.h
    src/UI/GainFinderMeter.h
    src/UI/EQTab.cpp
    src/UI/EQTab.h
    src/UI/LimitTestTab.cpp
    src/UI/LimitTestTab.h
    src/UI/UtilitiesTab.cpp
    src/UI/UtilitiesTab.h
    src/UI/VenueTab.cpp
    src/UI/ReverbTab.cpp
    src/UI/LogViewerTab.cpp
    src/UI/VenueTab.h
    src/UI/ReportDialog.cpp
    src/UI/ReportDialog.h
    src/UI/AoipDialog.h
    src/UI/AoipDialog.cpp
    src/UI/OutputRoutingDialog.h
    src/UI/OutputRoutingDialog.cpp
    src/UI/MultiSplWebDialog.h
    src/UI/MultiSplWebDialog.cpp
    src/UI/MultiMeasureMacroDialog.h
    src/UI/MultiMeasureMacroDialog.cpp
    src/UI/LiveModeOverlay.cpp
    src/UI/LiveModeOverlay.h
    src/UI/UiContext.h
    src/UI/SplashWindow.h
    src/UI/LogFrequencyGraph.h
    src/UI/Theme.h
    src/UI/Buttons.h
    src/UI/Strings.h
    src/Core/Acoustics.h
    src/Core/Utilities.h
    src/Core/Log.cpp
    src/Core/Log.h
    src/Core/FilePermissions.cpp
    src/Core/FilePermissions.h
    src/Core/KeepAwake.h
    src/Core/ProjectStore.cpp
    src/Core/ProjectStore.h
    src/Core/SplCalibrationStore.h
    src/Core/Exporters.cpp
    src/Core/Exporters.h
    src/Core/RoomReport.cpp
    src/Core/RoomReport.h
    src/Core/ReportModel.cpp
    src/Core/ReportModel.h
    src/Core/ReportLayout.cpp
    src/Core/ReportLayout.h
    src/Core/ReportPdfRaster.cpp
    src/Core/ReportPdfBackend.h
    src/Core/ReportExporter.cpp
    src/Core/ReportExporter.h
    src/UI/ReportRenderer.cpp
    src/UI/ReportRenderer.h
    src/Core/Idw.h
    src/Core/SystemCorrection.h
    src/Core/DelayService.h
    src/Core/MicPermission.h
    src/Automation/AutomationServer.cpp
    src/Automation/AutomationServer.h
    src/Automation/SplWebViewerServer.cpp
    src/Automation/SplWebViewerServer.h
)

if(APPLE)
    # マイク許可の実装は macOS のみ Objective-C++（その他プラットフォームはスタブ）
    target_sources(EasyEQAssistant PRIVATE src/Core/MicPermission.mm)
    target_sources(EasyEQAssistant PRIVATE src/Core/ReportPdfMac.mm)
else()
    target_sources(EasyEQAssistant PRIVATE src/Core/MicPermissionStub.cpp)
endif()

target_compile_definitions(EasyEQAssistant PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    NOMINMAX=1 # windows.h の min/max マクロを抑止する（std::min/std::max が壊れるため）
    EEQ_ENABLE_INFERNO=$<BOOL:${EEQ_ENABLE_INFERNO}>
)

target_link_libraries(EasyEQAssistant PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
    juce::juce_recommended_lto_flags
)

if(APPLE)
    target_link_libraries(EasyEQAssistant PRIVATE "-framework AVFoundation" "-framework AVFAudio" "-framework IOKit")

    # バンドル全体を ad-hoc 署名する（リンカの署名は実行ファイルのみのため）。
    # 未署名バンドルでは TCC がダイアログを出さない場合がある
    add_custom_command(TARGET EasyEQAssistant POST_BUILD
        COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:EasyEQAssistant>"
        VERBATIM)
elseif(WIN32)
    target_link_libraries(EasyEQAssistant PRIVATE advapi32 ws2_32 iphlpapi winmm)
endif()

# ---- ASIO（Windows・任意）----
# 規約により ASIO SDK はリポジトリにコミットできない。libs/asio_sdk/ に展開して
# ビルドすると ASIO 対応が有効になる（ない場合は WASAPI で動く。仕様 6.1）
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/asio_sdk/common/asio.cpp")
    message(STATUS "ASIO SDK found: enabling ASIO support")
    target_include_directories(EasyEQAssistant PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libs/asio_sdk")
    target_compile_definitions(EasyEQAssistant PRIVATE JUCE_ASIO=1)
endif()

# ---- テスト ----

option(EASYEQ_BUILD_TESTS "Build unit tests" ON)

if(EASYEQ_BUILD_TESTS)
    include(FetchContent)

    FetchContent_Declare(googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG        v1.17.0
        GIT_SHALLOW    TRUE
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()

    add_executable(EasyEQTests
        tests/AcousticsTests.cpp
        tests/RoomAcousticsAdvisorTests.cpp
        tests/TransferFunctionTests.cpp
        tests/MeasurementEngineTests.cpp
        tests/CoherenceSummaryTests.cpp
        tests/DelayEstimatorTests.cpp
        tests/ImpulseResponseTests.cpp
        tests/PEQTests.cpp
        tests/EQProposerTests.cpp
        tests/RtaSplTests.cpp
        tests/UtilitiesTests.cpp
        tests/AudioTests.cpp
        tests/DeviceSwitchHardwareTests.cpp
        tests/ClockDriftTests.cpp
        tests/MicCalibrationTests.cpp
        tests/MultiTimeWindowTests.cpp
        tests/SweepAnalysisTests.cpp
        tests/DelayTrackerTests.cpp
        tests/SystemAlignmentTests.cpp
        tests/VirtualRigTests.cpp
        tests/ProjectFormatTests.cpp
        tests/SpectrumLogTests.cpp
        tests/LoudspeakerMeasurementHardwareTests.cpp
        tests/ThdTests.cpp
        tests/EndToEndTests.cpp
        tests/TransferFunctionRegressionTests.cpp
        tests/MeasurementRegressionTests.cpp
        tests/RoomReportTests.cpp
        tests/AutomationServerTests.cpp
        tests/ReportModelTests.cpp
        tests/ReportPdfTests.cpp
        tests/Wave2B2Tests.cpp
        tests/AoipTests.cpp
        src/Audio/AudioEngine.cpp
        src/Audio/AggregateDevicePair.cpp
        src/Audio/Aes67Transport.cpp
        src/Audio/NetInterfaceUtils.cpp
        src/Audio/PtpClock.cpp
        src/Audio/DanteProtocol.cpp
        src/Audio/DanteMdns.cpp
        src/Audio/DanteTransport.cpp
        src/Audio/InfernoBridge.cpp
        src/Audio/BuiltInSpeakerKeepAlive.cpp
        src/Core/Log.cpp
        src/Core/FilePermissions.cpp
        src/Core/ProjectStore.cpp
        src/Core/Exporters.cpp
        src/Automation/AutomationServer.cpp
        src/Automation/SplWebViewerServer.cpp
        src/Core/RoomReport.cpp
        src/Core/ReportModel.cpp
        src/Core/ReportLayout.cpp
        src/Core/ReportPdfRaster.cpp
        src/Core/ReportExporter.cpp
        src/UI/ReportRenderer.cpp
        src/DSP/TransferFunctionAccumulator.cpp
        src/DSP/MeasurementEngine.cpp
        src/DSP/DelayEstimator.cpp
        src/DSP/ImpulseResponseBuilder.cpp
        src/DSP/EQProposer.cpp
        src/DSP/RtaSplAnalyzer.cpp
        src/UI/FrequencyGraphView.cpp
    )
    add_dependencies(EasyEQTests EasyEQBuildInfo)
    target_include_directories(EasyEQTests PRIVATE src "${EEQ_GENERATED_DIR}")
    target_compile_definitions(EasyEQTests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        NOMINMAX=1 # windows.h の min/max マクロを抑止する（std::min/std::max が壊れるため）
        EEQ_ENABLE_INFERNO=$<BOOL:${EEQ_ENABLE_INFERNO}>
    )
    target_link_libraries(EasyEQTests PRIVATE
        gtest_main
        juce::juce_audio_devices
        juce::juce_dsp
        # Core/JuceModules.h 経由でGUIモジュールの静的初期化子も参照されるためリンクする
        juce::juce_graphics
        juce::juce_gui_basics
    )

    if(APPLE)
        target_sources(EasyEQTests PRIVATE src/Core/ReportPdfMac.mm)
    elseif(WIN32)
        target_link_libraries(EasyEQTests PRIVATE advapi32 ws2_32 iphlpapi winmm)
    endif()

    include(GoogleTest)
    gtest_discover_tests(EasyEQTests)
endif()
