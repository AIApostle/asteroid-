cmake_minimum_required(VERSION 3.21)

project(Asteroid VERSION 0.1.0 LANGUAGES CXX)

option(ASTEROID_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER
       "Build the MuJoCo-only adapter for QEMU test images" OFF)

add_library(asteroid_common
    core/common/src/log.cpp
    core/common/src/json.cpp
)
target_include_directories(asteroid_common PUBLIC core/common/include)
target_compile_features(asteroid_common PUBLIC cxx_std_17)

add_library(asteroid_hardware_contracts
    services/hardware/src/capabilities.cpp
    services/hardware/src/virtual_reference_adapter.cpp
)
target_include_directories(asteroid_hardware_contracts PUBLIC services/hardware/include)
target_compile_features(asteroid_hardware_contracts PUBLIC cxx_std_17)

add_library(asteroid_safety
    services/safety/src/motion_validator.cpp
)
target_include_directories(asteroid_safety PUBLIC services/safety/include)
target_link_libraries(asteroid_safety PUBLIC asteroid_hardware_contracts)
target_compile_features(asteroid_safety PUBLIC cxx_std_17)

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

if(ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER)
    add_library(asteroid_mujoco_test_adapter
        testing/mujoco/asteroidbot/adapter/mujoco_tcp_adapter.cpp)
    target_include_directories(asteroid_mujoco_test_adapter PUBLIC
        testing/mujoco/asteroidbot/adapter
        services/hardware/include)
    target_link_libraries(asteroid_mujoco_test_adapter PUBLIC
        asteroid_hardware_contracts)
    if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
        target_link_libraries(asteroid_mujoco_test_adapter PUBLIC socket)
    else()
        add_executable(asteroid_simulator_probe
            testing/mujoco/asteroidbot/simulator_probe.cpp)
        target_link_libraries(asteroid_simulator_probe PRIVATE
            asteroid_mujoco_test_adapter)
    endif()
endif()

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

    if(ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER)
        add_executable(asteroid_hardware_service
            testing/mujoco/asteroidbot/adapter/qnx_hardware_service.cpp)
        target_include_directories(asteroid_hardware_service PRIVATE
            core/ipc/include
            core/security/include
            testing/mujoco/asteroidbot/adapter)
        target_link_libraries(asteroid_hardware_service PRIVATE
            asteroid_mujoco_test_adapter
            asteroid_common
            asteroid_identity_policy)
    endif()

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

    add_executable(asteroid_virtual_hardware_service
        services/hardware/qnx/virtual_hardware_service.cpp)
    target_include_directories(asteroid_virtual_hardware_service PRIVATE
        core/ipc/include core/security/include services/hardware/include)
    target_link_libraries(asteroid_virtual_hardware_service PRIVATE asteroid_qnx_ipc
        asteroid_hardware_contracts asteroid_common asteroid_identity_policy)

    add_executable(asteroid_safety_probe tools/safety_probe.cpp)
    target_include_directories(asteroid_safety_probe PRIVATE core/ipc/include
                               services/safety/include)
    target_link_libraries(asteroid_safety_probe PRIVATE asteroid_qnx_ipc)

    add_executable(asteroid_actionctl tools/actionctl.cpp)
    target_link_libraries(asteroid_actionctl PRIVATE asteroid_qnx_ipc asteroid_common)

    add_executable(asteroid_observationctl tools/observationctl.cpp)
    target_include_directories(asteroid_observationctl PRIVATE
        services/hardware/include)
    target_link_libraries(asteroid_observationctl PRIVATE
        asteroid_qnx_ipc asteroid_common)

    add_executable(asteroid_humanoid_wave_action
        services/actions/humanoid_wave.cpp)
    target_include_directories(asteroid_humanoid_wave_action PRIVATE core/ipc/include
        services/hardware/include services/safety/include)
    target_link_libraries(asteroid_humanoid_wave_action PRIVATE asteroid_qnx_ipc
        asteroid_common)

    add_executable(asteroid_gripper_action
        services/actions/gripper_set.cpp)
    target_include_directories(asteroid_gripper_action PRIVATE core/ipc/include
        core/common/include services/hardware/include services/safety/include)
    target_link_libraries(asteroid_gripper_action PRIVATE asteroid_qnx_ipc
        asteroid_common)

    add_executable(asteroid_profile_motion_action
        services/actions/profile_motion.cpp)
    target_include_directories(asteroid_profile_motion_action PRIVATE core/ipc/include
        core/common/include services/hardware/include services/safety/include)
    target_link_libraries(asteroid_profile_motion_action PRIVATE asteroid_qnx_ipc
        asteroid_common)

    install(TARGETS asteroid_ipc_server asteroid_ipc_client asteroid_supervisor
            asteroid_guardian
            asteroid_hardware_probe
            asteroid_safety_service asteroid_safety_probe
            asteroid_virtual_hardware_service
            asteroid_actionctl asteroid_observationctl asteroid_humanoid_wave_action
            asteroid_gripper_action asteroid_profile_motion_action
        RUNTIME DESTINATION data/asteroid/bin
    )
    if(ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER)
        install(TARGETS asteroid_hardware_service
            RUNTIME DESTINATION data/asteroid/bin)
        install(FILES testing/mujoco/asteroidbot/robot_profile.json
                      testing/mujoco/asteroidbot/safety_policy.conf
            DESTINATION etc/asteroid
            PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
    endif()
    install(PROGRAMS tools/scripts/qnx-ipc-smoke.sh
                    tools/scripts/qnx-guardian-smoke.sh
        DESTINATION data/asteroid/bin
    )
    install(FILES runtime/security/identities.conf
        DESTINATION etc/asteroid
        PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
    )
endif()

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_SYSTEM_NAME STREQUAL "QNX")
    add_executable(asteroid_robot_profile_test tests/unit/robot_profile_test.cpp)
    target_link_libraries(asteroid_robot_profile_test PRIVATE asteroid_common)
    add_test(NAME robot_profile_validation COMMAND asteroid_robot_profile_test)

    add_executable(asteroid_hardware_contract_test tests/unit/hardware_contract_test.cpp)
    target_link_libraries(asteroid_hardware_contract_test PRIVATE asteroid_hardware_contracts)
    add_test(NAME hardware_contracts COMMAND asteroid_hardware_contract_test)

    add_executable(asteroid_virtual_reference_adapter_test
        tests/unit/virtual_reference_adapter_test.cpp)
    target_link_libraries(asteroid_virtual_reference_adapter_test PRIVATE
        asteroid_hardware_contracts)
    add_test(NAME virtual_reference_adapter
        COMMAND asteroid_virtual_reference_adapter_test)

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
    set(ASTEROID_BUILD_TARGETS
        asteroid_common
        asteroid_hardware_contracts
        asteroid_safety
        asteroid_identity_policy
        asteroid_supervisor_config
        asteroid_hello)
    if(TARGET asteroid_robot_profile_test)
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_robot_profile_test)
    endif()
    if(TARGET asteroid_virtual_reference_adapter_test)
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_virtual_reference_adapter_test)
    endif()
    if(ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER)
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_mujoco_test_adapter)
        if(TARGET asteroid_simulator_probe)
            list(APPEND ASTEROID_BUILD_TARGETS asteroid_simulator_probe)
        endif()
    endif()
    if(TARGET asteroid_ipc_server)
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_qnx_ipc
             asteroid_ipc_server asteroid_ipc_client asteroid_supervisor asteroid_guardian
             asteroid_hardware_probe asteroid_safety_service
             asteroid_safety_probe asteroid_virtual_hardware_service)
        if(TARGET asteroid_hardware_service)
            list(APPEND ASTEROID_BUILD_TARGETS asteroid_hardware_service)
        endif()
        list(APPEND ASTEROID_BUILD_TARGETS asteroid_actionctl
             asteroid_humanoid_wave_action asteroid_gripper_action
             asteroid_profile_motion_action)
    endif()
    foreach(target IN LISTS ASTEROID_BUILD_TARGETS)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(ASTEROID_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endforeach()
endif()
