# mp_plughost: a headless host that loads the built plugin the way a DAW does
# and checks it (see PlugHost.cpp, CONTRIBUTING.md). Hosts the formats each
# platform's plugin is built in: VST3 and AU on macOS, VST3 and LV2 elsewhere.
juce_add_console_app(mp_plughost PRODUCT_NAME "mp_plughost")
target_sources(mp_plughost PRIVATE PlugHost.cpp)
target_compile_features(mp_plughost PRIVATE cxx_std_20)
if(APPLE)
  set(_mp_plughost_formats JUCE_PLUGINHOST_AU=1)
else()
  set(_mp_plughost_formats JUCE_PLUGINHOST_LV2=1)
endif()
target_compile_definitions(mp_plughost PRIVATE
  JUCE_PLUGINHOST_VST3=1 ${_mp_plughost_formats}
  # runDispatchLoopUntil: the plugin loads its organ on the message thread.
  JUCE_MODAL_LOOPS_PERMITTED=1)
# mp_core: the Test Sound organ (--test-sound).
target_link_libraries(mp_plughost PRIVATE mp_core
  juce::juce_audio_processors
  juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# JUCE's AU hosting shows AUGenericView, from CoreAudioKit, which
# juce_audio_processors does not link for a console app.
if(APPLE)
  target_link_libraries(mp_plughost PRIVATE "-framework CoreAudioKit")
endif()
