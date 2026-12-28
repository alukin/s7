# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

add_library(s7observe STATIC
    src/observe.cpp
    src/array_mailbox.cpp
    src/signal_statistics.cpp
    src/sweep_plan.cpp
    src/sweep_results.cpp
)

target_include_directories(s7observe PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(s7observe PUBLIC s7core PRIVATE Threads::Threads)
install(TARGETS s7observe EXPORT s7coreTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT s7sdk)
install(DIRECTORY include/s7 DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT s7sdk)

s7_add_test_executable(s7observe_smoke
    tests/observe_smoke.cpp
)

target_link_libraries(s7observe_smoke PRIVATE s7observe)

add_test(NAME s7observe_smoke COMMAND s7observe_smoke)

s7_add_test_executable(s7observe_array_mailbox_smoke tests/array_mailbox_smoke.cpp)
target_link_libraries(s7observe_array_mailbox_smoke PRIVATE s7observe Threads::Threads)
add_test(NAME s7observe_array_mailbox_smoke COMMAND s7observe_array_mailbox_smoke)
