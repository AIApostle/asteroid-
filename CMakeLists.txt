cmake_minimum_required(VERSION 3.21)

project(Asteroid VERSION 0.1.0 LANGUAGES CXX)

option(ASTEROID_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

add_library(asteroid_common
    core/common/src/log.cpp
    core/common/src/json.cpp
)
target_include_directories(asteroid_common PUBLIC core/common/include)
target_compile_features(asteroid_common PUBLIC cxx_std_17)

add_library(asteroid_hardware_contracts
    services/hardware/src/capabilities.cpp
)
target_include_directories(asteroid_hardware_contracts PUBLIC services/hardware/include)
target_compile_features(asteroid_hardware_contracts PUBLIC cxx_std_17)

add_library(asteroid_safety
    services/safety/src/motion_validator.cpp
)
target_include_directories(asteroid_safety PUBLIC services/safety/include)
target_link_libraries(asteroid_safety PUBLIC asteroid_hardware_contracts)
target_compile_features(asteroid_safety PUBLIC cxx_std_17)

add_library(asteroid_skill_manifest
    runtime/skills/src/manifest.cpp
)
target_include_directories(asteroid_skill_manifest PUBLIC runtime/skills/include)
target_compile_features(asteroid_skill_manifest PUBLIC cxx_std_17)

add_library(asteroid_identity_policy
    core/security/src/identity_policy.cpp
)
target_include_directories(asteroid_identity_policy PUBLIC core/security/include)
target_compile_features(asteroid_identity_policy PUBLIC cxx_std_17)

add_library(asteroid_supervisor_config
    core/supervisor/service_config.cpp
)
target_include_directories(asteroid_supervisor_config PUBLIC core/supervisor/include)
target_compile_features(asteroid_supervisor_config PUBLIC cxx_std_17)

add_executable(asteroid_hello runtime/hello/main.cpp)
target_link_libraries(asteroid_hello PRIVATE asteroid_common)

install(TARGETS asteroid_hello
    RUNTIME DESTINATION data/asteroid/bin
)

# The simulator TCP adapter and probe are also available on the host so the
# same hardware contract can be inspected without booting the QNX guest.
add_library(asteroid_mujoco_adapter services/hardware/src/mujoco_tcp_adapter.cpp)
target_include_directories(asteroid_mujoco_adapter PUBLIC services/hardware/include)
target_link_libraries(asteroid_mujoco_adapter PUBLIC asteroid_hardware_contracts)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    target_link_libraries(asteroid_mujoco_adapter PUBLIC socket)
endif()

add_executable(asteroid_simulator_probe tools/simulator_probe.cpp)
target_link_libraries(asteroid_simulator_probe PRIVATE asteroid_mujoco_adapter)

if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    add_library(asteroid_qnx_ipc core/ipc/qnx/client_api.cpp)
    target_include_directories(asteroid_qnx_ipc PUBLIC core/ipc/include)
    target_link_libraries(asteroid_qnx_ipc PUBLIC asteroid_common)

    add_executable(asteroid_ipc_server core/ipc/qnx/server.cpp)
    target_include_directories(asteroid_ipc_server PRIVATE core/ipc/include)
    target_link_libraries(asteroid_ipc_server PRIVATE asteroid_common)

    add_executable(asteroid_ipc_client core/ipc/qnx/client.cpp)
    target_link_libraries(asteroid_ipc_client PRIVATE asteroid_qnx_ipc)

    add_executable(asteroid_supervisor core/supervisor/supervisor.cpp)
    target_include_directories(asteroid_supervisor PRIVATE core/security/include)
    target_link_libraries(asteroid_supervisor PRIVATE asteroid_qnx_ipc
                          asteroid_identity_policy asteroid_supervisor_config)

    add_executable(asteroid_guardian core/supervisor/guardian.cpp)
    target_link_libraries(asteroid_guardian PRIVATE asteroid_common)

    add_executable(asteroid_hardware_service services/hardware/qnx/hardware_service.cpp)
    target_include_directories(asteroid_hardware_service PRIVATE core/ipc/include)
    target_link_libraries(asteroid_hardware_service PRIVATE asteroid_mujoco_adapter
                          asteroid_common asteroid_identity_policy)
    target_include_directories(asteroid_hardware_service PRIVATE core/security/include)

    add_executable(asteroid_hardware_probe tools/hardware_probe.cpp)
    target_include_directories(asteroid_hardware_probe PRIVATE core/ipc/include)
    target_link_libraries(asteroid_hardware_probe PRIVATE asteroid_qnx_ipc
                          asteroid_hardware_contracts)

    add_executable(asteroid_safety_service services/safety/qnx/safety_service.cpp)
    target_include_directories(asteroid_safety_service PRIVATE core/ipc/include
                               services/hardware/include services/safety/include)
    target_link_libraries(asteroid_safety_service PRIVATE asteroid_qnx_ipc asteroid_safety
                          asteroid_common asteroid_identity_policy)
    target_include_directories(asteroid_safety_service PRIVATE core/security/include)

    add_executable(asteroid_safety_probe tools/safety_probe.cpp)
    target_include_directories(asteroid_safety_probe PRIVATE core/ipc/include
                               services/safety/include)
    target_link_libraries(asteroid_safety_probe PRIVATE asteroid_qnx_ipc)

    add_executable(asteroid_skill_manager runtime/skills/qnx/skill_manager.cpp)
    target_include_directories(asteroid_skill_manager PRIVATE core/ipc/include
                               services/hardware/include runtime/skills/include)
    target_link_libraries(asteroid_skill_manager PRIVATE asteroid_skill_manifest
                          asteroid_identity_policy asteroid_qnx_ipc asteroid_common)

    add_executable(asteroid_skillctl tools/skillctl.cpp)
    target_include_directories(asteroid_skillctl PRIVATE core/ipc/include)
    target_link_libraries(asteroid_skillctl PRIVATE asteroid_qnx_ipc)

    add_executable(asteroid_actionctl tools/actionctl.cpp)
    target_link_libraries(asteroid_actionctl PRIVATE asteroid_qnx_ipc asteroid_common)

    add_executable(asteroid_humanoid_wave_action
        examples/skills/humanoid-wave/humanoid_wave.cpp)
    target_compile_definitions(asteroid_humanoid_wave_action PRIVATE
        ASTEROID_BUILTIN_ACTION_SERVICE=1)
    target_include_directories(asteroid_humanoid_wave_action PRIVATE core/ipc/include
        services/hardware/include services/safety/include)
    target_link_libraries(asteroid_humanoid_wave_action PRIVATE asteroid_qnx_ipc
        asteroid_common)

    add_executable(asteroid_gripper_action
        examples/skills/gripper-set/gripper_set.cpp)
    target_compile_definitions(asteroid_gripper_action PRIVATE
        ASTEROID_BUILTIN_ACTION_SERVICE=1)
    target_include_directories(asteroid_gripper_action PRIVATE core/ipc/include
        core/common/include services/hardware/include services/safety/include)
    target_link_libraries(asteroid_gripper_action PRIVATE asteroid_qnx_ipc
        asteroid_common)

    add_executable(asteroid_status_skill examples/skills/status-skill/status_skill.cpp)
    target_include_directories(asteroid_status_skill PRIVATE core/ipc/include
                               core/common/include)
    target_link_libraries(asteroid_status_skill PRIVATE asteroid_common)
    set_target_properties(asteroid_status_skill PROPERTIES
        OUTPUT_NAME status-skill
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/packages/asteroid.status/bin")
    add_executable(asteroid_humanoid_wave_skill
        examples/skills/humanoid-wave/humanoid_wave.cpp)
    target_include_directories(asteroid_humanoid_wave_skill PRIVATE core/ipc/include
        services/hardware/include services/safety/include)
    target_link_libraries(asteroid_humanoid_wave_skill PRIVATE asteroid_qnx_ipc
        asteroid_common)
    set_target_properties(asteroid_humanoid_wave_skill PROPERTIES
        OUTPUT_NAME humanoid-wave
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/packages/asteroid.humanoid-wave/bin")
    add_executable(asteroid_gripper_set_skill examples/skills/gripper-set/gripper_set.cpp)
    target_include_directories(asteroid_gripper_set_skill PRIVATE core/ipc/include
        core/common/include services/hardware/include services/safety/include)
    target_link_libraries(asteroid_gripper_set_skill PRIVATE asteroid_qnx_ipc asteroid_common)
    set_target_properties(asteroid_gripper_set_skill PROPERTIES
        OUTPUT_NAME gripper-set
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/packages/asteroid.gripper-set/bin")
    set(STATUS_SKILL_MANIFEST
        "${CMAKE_BINARY_DIR}/packages/asteroid.status/skill.manifest")
    set(HUMANOID_WAVE_SKILL_MANIFEST
        "${CMAKE_BINARY_DIR}/packages/asteroid.humanoid-wave/skill.manifest")
    set(GRIPPER_SET_SKILL_MANIFEST
        "${CMAKE_BINARY_DIR}/packages/asteroid.gripper-set/skill.manifest")
    add_custom_command(OUTPUT "${STATUS_SKILL_MANIFEST}"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_BINARY_DIR}/packages/asteroid.status"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/examples/skills/status-skill/skill.manifest"
            "${STATUS_SKILL_MANIFEST}"
        DEPENDS "${CMAKE_SOURCE_DIR}/examples/skills/status-skill/skill.manifest"
        VERBATIM)
    add_custom_command(OUTPUT "${HUMANOID_WAVE_SKILL_MANIFEST}"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_BINARY_DIR}/packages/asteroid.humanoid-wave"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/examples/skills/humanoid-wave/skill.manifest"
            "${HUMANOID_WAVE_SKILL_MANIFEST}"
        DEPENDS "${CMAKE_SOURCE_DIR}/examples/skills/humanoid-wave/skill.manifest"
        VERBATIM)
    add_custom_command(OUTPUT "${GRIPPER_SET_SKILL_MANIFEST}"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_BINARY_DIR}/packages/asteroid.gripper-set"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/examples/skills/gripper-set/skill.manifest"
            "${GRIPPER_SET_SKILL_MANIFEST}"
        DEPENDS "${CMAKE_SOURCE_DIR}/examples/skills/gripper-set/skill.manifest"
        VERBATIM)
    add_custom_target(asteroid_skill_packages ALL DEPENDS
        "${STATUS_SKILL_MANIFEST}" "${HUMANOID_WAVE_SKILL_MANIFEST}"
        "${GRIPPER_SET_SKILL_MANIFEST}")
    add_dependencies(asteroid_status_skill asteroid_skill_packages)
    add_dependencies(asteroid_humanoid_wave_skill asteroid_skill_packages)
    add_dependencies(asteroid_gripper_set_skill asteroid_skill_packages)

    install(TARGETS asteroid_ipc_server asteroid_ipc_client asteroid_supervisor
            asteroid_guardian
            asteroid_simulator_probe asteroid_hardware_service asteroid_hardware_probe
            asteroid_safety_service asteroid_safety_probe asteroid_skill_manager
            asteroid_skillctl asteroid_actionctl asteroid_humanoid_wave_action
            asteroid_gripper_action
        RUNTIME DESTINATION data/asteroid/bin
    )
    install(DIRECTORY "${CMAKE_BINARY_DIR}/packages/asteroid.status"
        DESTINATION data/asteroid/packages
        USE_SOURCE_PERMISSIONS
    )
    install(DIRECTORY "${CMAKE_BINARY_DIR}/packages/asteroid.humanoid-wave"
        DESTINATION data/asteroid/packages
        USE_SOURCE_PERMISSIONS
    )
    install(DIRECTORY "${CMAKE_BINARY_DIR}/packages/asteroid.gripper-set"
        DESTINATION data/asteroid/packages
        USE_SOURCE_PERMISSIONS
    )
    install(PROGRAMS tools/scripts/qnx-ipc-smoke.sh
                    tools/scripts/qnx-guardian-smoke.sh
        DESTINATION data/asteroid/bin
    )
    install(FILES runtime/security/identities.conf
                  simulation/asteroidbot/safety_policy.conf
                  simulation/asteroidbot/robot_profile.json
        DESTINATION etc/asteroid
        PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    )
endif()

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_SYSTEM_NAME STREQUAL "QNX")
    add_executable(asteroid_hardware_contract_test tests/unit/hardware_contract_test.cpp)
    target_link_libraries(asteroid_hardware_contract_test PRIVATE asteroid_hardware_contracts)
    add_test(NAME hardware_contracts COMMAND asteroid_hardware_contract_test)

    add_executable(asteroid_safety_motion_test tests/unit/safety_motion_test.cpp)
    target_link_libraries(asteroid_safety_motion_test PRIVATE asteroid_safety)
    add_test(NAME safety_motion_validation COMMAND asteroid_safety_motion_test)

    add_executable(asteroid_supervisor_config_test
        tests/unit/supervisor_config_test.cpp)
    target_link_libraries(asteroid_supervisor_config_test PRIVATE
        asteroid_supervisor_config)
    add_test(NAME supervisor_config_validation
        COMMAND asteroid_supervisor_config_test)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(ASTEROID_BUILD_TARGETS asteroid_common asteroid_hardware_contracts asteroid_safety
                               asteroid_skill_manifest asteroid_identity_policy
                               asteroid_supervisor_config asteroid_hello
                               asteroid_mujoco_adapter asteroid_simulator_probe)
    if(TARGET asteroid_ipc_server)
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_mujoco_adapter asteroid_qnx_ipc
             asteroid_ipc_server asteroid_ipc_client asteroid_supervisor asteroid_guardian
             asteroid_simulator_probe
             asteroid_hardware_service asteroid_hardware_probe asteroid_safety_service
             asteroid_safety_probe)
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_actionctl
             asteroid_humanoid_wave_action asteroid_gripper_action)
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_skill_manager asteroid_skillctl
             asteroid_status_skill asteroid_humanoid_wave_skill asteroid_gripper_set_skill)
    endif()
    foreach(target IN LISTS ASTEROID_BUILD_TARGETS)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(ASTEROID_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endforeach()
endif()
