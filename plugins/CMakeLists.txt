option(CUBOID_BUILD_PLUGIN_TESTS "Build the headless plugin test" OFF)

set(cuboid_common common/CubeView.cpp common/Look.cpp)
set(cuboid_sender sender/SenderProcessor.cpp sender/SenderEditor.cpp sender/SenderVst3.cpp)
set(cuboid_composer composer/ComposerProcessor.cpp composer/ComposerEditor.cpp composer/EncodePanel.cpp composer/Take.cpp composer/Keyframes.cpp composer/Import.cpp)
# Corners are compared exactly on purpose. Per source, because JUCE's flags come after the target's.
if(NOT MSVC)
  set_source_files_properties(${cuboid_common} ${cuboid_sender} ${cuboid_composer} sender/SenderPlugin.cpp composer/ComposerPlugin.cpp test/HeadlessTest.cpp test/ImportTest.cpp
    PROPERTIES COMPILE_OPTIONS "-Wno-float-equal")
endif()

function(cuboid_setup target)
  target_compile_definitions(${target} PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
  target_link_libraries(${target}
    PRIVATE juce::juce_audio_utils cuboid_scene cuboid_bus
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endfunction()

juce_add_plugin(CuboidSender
  COMPANY_NAME Cuboid BUNDLE_ID com.cuboid.sender
  PLUGIN_MANUFACTURER_CODE Cubd PLUGIN_CODE Csnd
  FORMATS VST3 AU PRODUCT_NAME "Cuboid Sender"
  AU_MAIN_TYPE kAudioUnitType_Effect VST3_CATEGORIES Fx Spatial
  NEEDS_WEB_BROWSER FALSE NEEDS_CURL FALSE COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(CuboidSender PRIVATE ${cuboid_common} ${cuboid_sender} sender/SenderPlugin.cpp)
cuboid_setup(CuboidSender)

juce_add_plugin(CuboidComposer
  COMPANY_NAME Cuboid BUNDLE_ID com.cuboid.composer
  PLUGIN_MANUFACTURER_CODE Cubd PLUGIN_CODE Ccmp
  FORMATS VST3 AU Standalone PRODUCT_NAME "Cuboid Composer"
  AU_MAIN_TYPE kAudioUnitType_Effect VST3_CATEGORIES Fx Spatial
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "Only used when you choose an audio input."
  NEEDS_WEB_BROWSER FALSE NEEDS_CURL FALSE COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(CuboidComposer PRIVATE ${cuboid_common} ${cuboid_composer} composer/ComposerPlugin.cpp)
cuboid_setup(CuboidComposer)
target_link_libraries(CuboidComposer PRIVATE cuboid_render cuboid_formats cuboid_dee cuboid_import)

# JUCE writes moduleinfo.json into the VST3 after signing it, which breaks the seal, and does not sign the others.
if(APPLE)
  foreach(t CuboidSender_VST3 CuboidSender_AU CuboidComposer_VST3 CuboidComposer_AU CuboidComposer_Standalone)
    add_custom_command(TARGET ${t} POST_BUILD
      COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:${t}>" VERBATIM)
  endforeach()
endif()

if(CUBOID_BUILD_PLUGIN_TESTS)
  juce_add_console_app(cuboid_plugin_test PRODUCT_NAME "cuboid_plugin_test")
  target_sources(cuboid_plugin_test PRIVATE ${cuboid_common} ${cuboid_sender} ${cuboid_composer} test/HeadlessTest.cpp ${CUBOID_MANIFEST})
  cuboid_setup(cuboid_plugin_test)
  target_link_libraries(cuboid_plugin_test PRIVATE cuboid_render cuboid_formats cuboid_dee cuboid_import)
  juce_add_console_app(cuboid_import_test PRODUCT_NAME "cuboid_import_test")
  target_sources(cuboid_import_test PRIVATE ${cuboid_common} ${cuboid_sender} ${cuboid_composer} test/ImportTest.cpp ${CUBOID_MANIFEST})
  cuboid_setup(cuboid_import_test)
  target_link_libraries(cuboid_import_test PRIVATE cuboid_render cuboid_formats cuboid_dee cuboid_import)
endif()
