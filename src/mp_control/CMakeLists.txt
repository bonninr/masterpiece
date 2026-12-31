add_library(mp_control STATIC Control.h Control.cpp MidiMap.h MidiMap.cpp DeviceProfile.h DeviceProfile.cpp
                              GrandOrgueMidi.h GrandOrgueMidi.cpp GrandOrgueCmb.h
                              GrandOrgueSettings.h GrandOrgueSettings.cpp
                              SwitchNetwork.h SwitchNetwork.cpp
                              OrganNetwork.h LegacyNetwork.h LegacyNetwork.cpp
                              EventNetwork.h EventNetwork.cpp
                              OrganTrial.h OrganTrial.cpp
                              TraceSimulator.h TraceSimulator.cpp
                              Combinations.h Combinations.cpp
                              StageSwitches.h StageSwitches.cpp
                              PlayerCombinations.h PlayerCombinations.cpp
                              PedalCoupling.h LoadingOrder.h LoadingOrder.cpp
                              LcdPanel.h LcdPanel.cpp
                              WindSolver.h WindSolver.cpp
                              ConsoleProfile.h ConsoleProfile.cpp)
target_include_directories(mp_control PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(mp_control PUBLIC cxx_std_20)
target_link_libraries(mp_control PUBLIC mp_core)
